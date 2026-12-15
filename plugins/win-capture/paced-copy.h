// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

/* The producer may wrap or publish between choosing a slot and claiming
 * it. Verify its age under the slot lock before reading shared pixels. */
static bool try_paced_copy(struct game_capture *gc, uint32_t latest)
{
	struct paced_shtex *ring = gc->data;
	struct pacing_cursor *p = &gc->pacing;
	const uint32_t next = pacing_next(p, latest);
	if (p->started && next == p->shown)
		return false;
	const uint32_t slot = next % PACING_SLOTS;
	if (InterlockedCompareExchange(&ring->busy[slot], 1, 0))
		return false;

	const uint32_t now = (uint32_t)InterlockedCompareExchange(&ring->latest, 0, 0);
	bool valid = now - next < PACING_SLOTS && !InterlockedCompareExchange(&ring->sync_failed, 0, 0);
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
	if (try_paced_copy(gc, latest))
		p->rescued++;
	else
		pacing_record(p, p->early, p->shown);
}
