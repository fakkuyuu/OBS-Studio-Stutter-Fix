// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

/* R5 uses the game's Present timeline. Resample that timeline at OBS
 * output ticks, without changing the audio clock or the encoder cadence.
 * Keep 1.5 output periods of history, comparable to R4.9's one-frame lead
 * plus the fractional phase between the two clocks. */
struct pacing_pick {
	uint32_t seq;
	uint64_t ns;
	uint64_t distance;
	bool hold;
};

static inline bool pick_game_frame(struct timed_shtex *timed, const struct pacing_cursor *p, uint32_t latest,
				   uint64_t tick, uint64_t period, struct pacing_pick *pick)
{
	struct paced_shtex *ring = &timed->base;
	if (!period || tick < period * 2)
		return false;

	const uint64_t target = tick - period - period / 2;
	const uint64_t margin = period * 3 / 4;
	const uint32_t pending = p->started ? latest - p->shown : PACING_SLOTS;
	const uint32_t count = pending < PACING_SLOTS ? pending : PACING_SLOTS;
	uint64_t newer = 0;
	bool early = false;
	for (uint32_t n = 0; n < count; ++n) {
		const uint32_t seq = latest - n;
		const uint32_t slot = seq % PACING_SLOTS;
		/* A 32-bit hook can also supply these timestamps. Read them
		 * under the slot lock and verify again when taking the pixels. */
		if (InterlockedCompareExchange(&ring->busy[slot], 1, 0))
			continue;
		const struct pacing_stamp stamp = timed->stamp[slot];
		InterlockedExchange(&ring->busy[slot], 0);
		if (!stamp.ns || stamp.sequence != seq || stamp.ns <= p->last_present)
			continue;
		if (stamp.ns > target + margin) {
			early = true;
			newer = stamp.ns;
			continue;
		}

		const uint64_t distance = stamp.ns > target ? stamp.ns - target : target - stamp.ns;
		/* Keep the next consecutive frame through small phase errors.
		 * Measure the span of TWO intervals. A single short interval
		 * between jittered frames does not imply a faster source.
		 * For faster games choose the nearest sample without this bias. */
		const bool consecutive = p->started && seq == p->shown + 1 && distance <= margin &&
					 (!newer || newer - p->last_present >= 2 * margin);
		if (consecutive || !pick->ns || distance <= pick->distance) {
			pick->seq = seq;
			pick->ns = stamp.ns;
			pick->distance = distance;
		}
		newer = stamp.ns;
	}
	pick->hold = early && !pick->ns;
	return pick->ns != 0;
}

/* The producer may wrap or publish between choosing a slot and claiming
 * it. Verify its age under the slot lock before reading shared pixels. */
static bool try_paced_copy(struct game_capture *gc, uint32_t latest)
{
	struct paced_shtex *ring = gc->data;
	struct pacing_cursor *p = &gc->pacing;
	struct pacing_pick pick = {0};
	uint32_t next;
	if (p->timed) {
		if (!pick_game_frame((struct timed_shtex *)ring, p, latest, obs_get_video_frame_time(),
				     obs_get_frame_interval_ns(), &pick)) {
			if (pick.hold && p->started) {
				/* The game has already supplied a future frame. Keep it
				 * for the next output tick instead of spinning for more. */
				p->clock_holds++;
				pacing_record(p, p->early, p->shown);
				return true;
			}
			return false;
		}
		next = pick.seq;
	} else {
		next = pacing_next(p, latest);
	}
	if (p->started && next == p->shown)
		return false;
	const uint32_t slot = next % PACING_SLOTS;
	if (InterlockedCompareExchange(&ring->busy[slot], 1, 0))
		return false;

	const uint32_t now = (uint32_t)InterlockedCompareExchange(&ring->latest, 0, 0);
	bool valid = now - next < PACING_SLOTS && !InterlockedCompareExchange(&ring->sync_failed, 0, 0);
	if (valid && p->timed) {
		const struct pacing_stamp *stamp = &((struct timed_shtex *)ring)->stamp[slot];
		valid = stamp->sequence == next && stamp->ns == pick.ns;
	}
	const bool keyed = ring->handles[0] != 0;
	if (valid && keyed) {
		const int result = gs_texture_acquire_sync(gc->paced_inputs[slot], pacing_key(next), 0);
		if (result == ETIMEDOUT)
			p->read_timeouts++;
		else if (result)
			InterlockedExchange(&ring->sync_failed, 1);
		valid = result == 0;
	}
	if (valid) {
		gs_copy_texture(gc->texture, gc->paced_inputs[slot]);
		gs_flush();
		/* Return the same key. The producer alone advances the generation. */
		if (keyed && gs_texture_release_sync(gc->paced_inputs[slot], pacing_key(next))) {
			InterlockedExchange(&ring->sync_failed, 1);
			valid = false;
		}
	}
	InterlockedExchange(&ring->busy[slot], 0);
	if (valid && p->timed) {
		if (p->started)
			p->clock_skips += next - p->shown - 1;
		p->last_present = pick.ns;
		p->age_ns = obs_get_video_frame_time() - pick.ns;
	}
	if (valid)
		pacing_record(p, p->early, next);
	return valid;
}

static void copy_paced_texture(struct game_capture *gc)
{
	struct paced_shtex *ring = gc->data;
	struct pacing_cursor *p = &gc->pacing;
	if (!ring || !InterlockedCompareExchange(&ring->ready, 0, 0))
		return;

	/* A hidden or culled source may have had a tick but no draw. */
	if (p->pending_retry) {
		p->pending_retry = false;
		pacing_record(p, p->early, p->shown);
	}
	if (p->ticks && !(p->ticks % 600))
		log_pacing(gc);

	p->early = (uint32_t)InterlockedCompareExchange(&ring->latest, 0, 0);
	if (!try_paced_copy(gc, p->early) && p->started)
		p->pending_retry = true;
}

/* One last chance before OBS samples the source for output. The first
 * draw consumes the retry so previews and other views share its result. */
static void retry_paced_texture(struct game_capture *gc)
{
	/* Serialized by the graphics context, including multiple sources. */
	static uint64_t last_wait;
	struct pacing_cursor *p = &gc->pacing;
	struct paced_shtex *ring = gc->data;
	p->pending_retry = false;
	if (!ring)
		return;

	uint32_t latest = (uint32_t)InterlockedCompareExchange(&ring->latest, 0, 0);
	if (latest == p->shown && p->started) {
		const uint64_t tick = obs_get_video_frame_time();
		const uint64_t deadline =
			pacing_retry_deadline(tick, os_gettime_ns(), obs_get_frame_interval_ns(), last_wait);
		if (deadline) {
			last_wait = tick;
			do {
				for (int i = 0; i < 8; ++i)
					YieldProcessor();
				/* Only poll the volatile hint here. try_paced_copy
				 * acquires the slot and verifies the sequence again. */
				latest = (uint32_t)ring->latest;
			} while (latest == p->shown && os_gettime_ns() < deadline);
		}
	}
	const uint32_t before = p->shown;
	if (!try_paced_copy(gc, latest))
		pacing_record(p, p->early, p->shown);
	else if (p->shown != before)
		p->rescued++;
}
