#include "../../shared/obs-hook-config/capture-pacing.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include "../../plugins/win-capture/pacing-trace.h"

/* Run the real reader with deterministic clocks and simulated textures. */
typedef int32_t LONG;
struct paced_shtex {
	volatile LONG busy[PACING_SLOTS], latest, ready, sync_failed, write_timeouts;
	uint32_t handles[PACING_SLOTS];
};
struct timed_shtex {
	struct paced_shtex base;
	struct pacing_stamp stamp[PACING_SLOTS];
};
struct traced_shtex {
	struct timed_shtex timed;
	uint64_t publish_ns[PACING_SLOTS];
};
struct game_capture {
	struct pacing_observation observation;
	bool trace_reads;
	struct paced_shtex *data;
	struct pacing_cursor pacing;
	uint32_t *texture, *paced_inputs[PACING_SLOTS];
};
static struct paced_shtex ring;
static uint64_t tick, now, publish_at;
static unsigned copied;
static LONG InterlockedExchange(volatile LONG *v, LONG value)
{
	LONG before = *v;
	*v = value;
	return before;
}
static LONG InterlockedCompareExchange(volatile LONG *v, LONG value, LONG expected)
{
	return *v == expected ? InterlockedExchange(v, value) : *v;
}
static LONG InterlockedIncrement(volatile LONG *v)
{
	return InterlockedExchange(v, *v + 1) + 1;
}
#include "../../shared/obs-hook-config/pacing-events.h"
static uint64_t available_key, acquired_key;
static int sync_error;
static int gs_texture_acquire_sync(uint32_t *tex, uint64_t key, uint32_t wait)
{
	assert(tex && !wait && !acquired_key && key);
	if (sync_error)
		return sync_error;
	if (key != available_key)
		return ETIMEDOUT;
	acquired_key = key;
	return 0;
}
static int gs_texture_release_sync(uint32_t *tex, uint64_t key)
{
	assert(tex && key == acquired_key);
	acquired_key = 0;
	return 0;
}
static void gs_copy_texture(uint32_t *dest, const uint32_t *src)
{
	if (ring.handles[0])
		assert(acquired_key == pacing_key(*src));
	copied++;
	*dest = *src;
}
static void gs_flush(void) {}
static void log_pacing(struct game_capture *gc) { (void)gc; }
static uint64_t obs_get_video_frame_time(void) { return tick; }
static uint64_t os_gettime_ns(void) { return now; }
static uint64_t interval = 16666667;
static uint64_t obs_get_frame_interval_ns(void) { return interval; }
static void YieldProcessor(void)
{
	now += 125;
	if (publish_at && now >= publish_at) {
		ring.latest++;
		publish_at = 0;
	}
}
#include "../../plugins/win-capture/paced-copy.h"

static void check_retry(void)
{
	uint32_t output = 0, slots[] = {4, 1, 2, 3};
	struct game_capture gc = { .data = &ring, .texture = &output,
				   .paced_inputs = {slots, slots+1, slots+2, slots+3} };
	ring.ready = 1;
	ring.latest = 2;
	tick = now = 1000000000;
	copy_paced_texture(&gc);
	assert(output == 1);
	copy_paced_texture(&gc);
	assert(output == 2 && !gc.pacing.pending_retry);

	/* A new frame between the tick and first render needs no wait. */
	copy_paced_texture(&gc);
	assert(gc.pacing.pending_retry);
	ring.latest = 3;
	retry_paced_texture(&gc);
	assert(!gc.pacing.pending_retry && gc.pacing.rescued == 1 && now == tick && output == 3);
	copy_paced_texture(&gc);
	publish_at = now + 300000;
	retry_paced_texture(&gc);
	assert(output == 4 && copied == 4 && gc.pacing.rescued == 2 && !gc.pacing.repeats);

	/* Avoid spinning on consecutive misses. Do not sample busy slots. */
	tick = now = tick + 16666667;
	copy_paced_texture(&gc);
	retry_paced_texture(&gc);
	assert(now == tick && gc.pacing.repeats == 1);
	ring.latest = 5;
	slots[1] = 5;
	ring.busy[1] = 1;
	copy_paced_texture(&gc);
	retry_paced_texture(&gc);
	assert(ring.busy[1] && copied == 4 && gc.pacing.repeats == 2);
	ring.busy[1] = 0;
	copy_paced_texture(&gc);
	assert(output == 5 && copied == 5 && !gc.pacing.skips);

	/* No render between ticks: account for the pending sample once. */
	tick = now = tick + 200000000;
	copy_paced_texture(&gc);
	copy_paced_texture(&gc);
	assert(gc.pacing.repeats == 3);
	retry_paced_texture(&gc);
	assert(now - tick == 500000 && gc.pacing.repeats == 4 && copied == 5);
	assert(!pacing_retry_deadline(tick, tick + 5000000, 16666667, 0));
	assert(!pacing_retry_deadline(tick, tick, 4000000, 0));
	puts("Late frame: recovered before draw and +300 us; pause, lock and wait budget passed");
}

static void check_keyed(void)
{
	uint32_t output = 0, slots[PACING_SLOTS] = {0};
	struct game_capture gc = {.data = &ring, .texture = &output,
				  .paced_inputs = {slots, slots + 1, slots + 2, slots + 3}};
	ring = (struct paced_shtex){.ready = 1, .handles = {1}};
	assert(pacing_key(UINT32_MAX) != pacing_key(0));
	for (uint32_t n = 0; n < 3600; n++) {
		const uint32_t seq = UINT32_MAX - 100 + n;
		uint32_t *slot = &slots[seq % PACING_SLOTS];
		ring.latest = (LONG)(seq + 1);
		/* CPU metadata advances while the GPU still has the previous lap. */
		*slot = seq - PACING_SLOTS;
		available_key = pacing_key(*slot);
		const unsigned before = copied;
		const uint32_t last = output;
		copy_paced_texture(&gc);
		assert(output == last && copied == before && !acquired_key && !ring.sync_failed);
		*slot = seq;
		available_key = pacing_key(seq);
		if (gc.pacing.pending_retry)
			retry_paced_texture(&gc);
		else
			copy_paced_texture(&gc);
		assert(copied == before + 1 && output == seq && !acquired_key && !ring.busy[seq % PACING_SLOTS]);
	}
	assert(gc.pacing.read_timeouts == 3600 && !gc.pacing.skips && !gc.pacing.repeats);
	sync_error = -1;
	const uint32_t last = output;
	copy_paced_texture(&gc);
	assert(ring.sync_failed && output == last && !acquired_key);
	puts("DX11 keyed sync: rejected 3600 stale slots, recovered in order across wrap, failed closed on error");
}

/* Feed the production reader the Present timestamps of an independent
 * source. No frame numbers are inferred from OBS or from the output FPS. */
static void check_clock(unsigned fps, unsigned output_fps, unsigned jitter, unsigned minimum, unsigned maximum)
{
	struct timed_shtex t = {0};
	uint32_t slots[4] = {0}, out = 0;
	struct game_capture gc = {.data = &t.base, .texture = &out, .pacing = {.timed = true},
				  .paced_inputs = {slots, slots + 1, slots + 2, slots + 3}};
	ring = (struct paced_shtex){0};
	uint32_t seq = UINT32_MAX - 90;
	const uint64_t start = 60000000000ULL;
	uint64_t present = start;
	interval = 1000000000000ULL / output_fps;
	const uint64_t period = 1000000000000ULL / fps;
	const unsigned ticks = 18000;
	for (unsigned n = 0; n <= ticks; ++n) {
		tick = now = start + (n + 5ULL) * interval;
		while (present <= tick) {
			const uint32_t slot = ++seq % PACING_SLOTS;
			slots[slot] = seq;
			t.stamp[slot] = (struct pacing_stamp){.ns = present, .sequence = seq};
			t.base.latest = (LONG)seq;
			t.base.ready = 1;
			present += period;
			if (jitter)
				present = (seq & 1) ? present + jitter : present - jitter;
		}
		const uint32_t previous = out;
		const uint64_t last = gc.pacing.last_present;
		copy_paced_texture(&gc);
		if (gc.pacing.pending_retry)
			retry_paced_texture(&gc);
		assert(gc.pacing.started && gc.pacing.last_present >= last);
		assert(tick - gc.pacing.last_present < 4 * interval);
		if (n) {
			assert(out - previous <= 2);
			if (fps == 120000)
				assert(out - previous == 2);
		}
	}
	const struct pacing_cursor *p = &gc.pacing;
	printf("R5 %u -> %u mHz: %u intervals, %u repeats, %u skips, %u intentional holds\n", fps,
	       output_fps, p->ticks, p->repeats, p->skips, p->clock_holds);
	assert(p->ticks == ticks && p->skips == p->clock_skips);
	assert(p->repeats + p->skips >= minimum && p->repeats + p->skips <= maximum);
	if (fps > output_fps)
		assert(!p->repeats);
	if (fps < output_fps)
		assert(!p->skips);
}

static void check_clock_edges(void)
{
	struct timed_shtex t = {0};
	struct pacing_cursor p = {.started = true, .shown = 8, .last_present = 100000000};
	const uint64_t step = 16666667;
	t.stamp[1] = (struct pacing_stamp){.sequence = 9, .ns = p.last_present + step};
	struct pacing_pick pick = {0};
	assert(!pick_game_frame(&t, &p, 9, p.last_present + step, step, &pick) && pick.hold);
	pick = (struct pacing_pick){0};
	t.base.busy[1] = 1;
	assert(!pick_game_frame(&t, &p, 9, p.last_present + 2 * step, step, &pick));
	assert(t.base.busy[1]);
	t.base.busy[1] = 0;
	t.stamp[1].sequence = 5;
	assert(!pick_game_frame(&t, &p, 9, p.last_present + 2 * step, step, &pick));
	t.stamp[1].sequence = 9;
	t.stamp[1].ns = p.last_present - 1;
	assert(!pick_game_frame(&t, &p, 9, p.last_present + 2 * step, step, &pick));
	/* A pause must not drain the stale backlog after resume. */
	t.stamp[1].ns = p.last_present + step;
	t.stamp[2] = (struct pacing_stamp){.sequence = 10, .ns = 5000000000ULL};
	assert(pick_game_frame(&t, &p, 10, 5000000000ULL + step, step, &pick));
	assert(pick.seq == 10 && !t.base.busy[2]);
}

static void check_hook_events(void)
{
	struct pacing_events q = {0};
	struct pacing_event e = {.ns = 4500000000000ULL, .gap_ns = 1000000, .latest = 13147, .reason = PACING_RATE};
	struct pacing_event out = {0};
	q.head = q.tail = -5;
	assert(!pacing_event_pop(&q, &out));
	for (uint32_t i = 0; i < PACING_EVENT_COUNT; i++) {
		e.latest = 13147 + i;
		pacing_event_push(&q, &e);
	}
	pacing_event_push(&q, &e);
	assert(q.lost == 1);
	for (uint32_t i = 0; i < PACING_EVENT_COUNT; i++) {
		assert(pacing_event_pop(&q, &out));
		assert(out.latest == 13147 + i && out.ns == e.ns && out.reason == PACING_RATE && out.gap_ns == 1000000);
	}
	q.writing = 1;
	pacing_event_push(&q, &e);
	assert(q.lost == 2 && !pacing_event_pop(&q, &out));
	puts("Hook event queue: FIFO, rollover, full queue and busy producer OK");
}

static void check_recovery(void)
{
	const uint64_t t = 4615158594400ULL;
	const uint64_t period = 8333333;
	for (uint64_t us = 1; us <= 8300; us++) {
		struct pacing_gate g = {0};
		assert(pacing_gate_ready(&g, t, period));
		const uint64_t late = t + 49912700;
		assert(pacing_gate_ready(&g, late, period));
		assert(!pacing_gate_ready(&g, late, period));
		assert(pacing_gate_ready(&g, late + 1000 * us, period));
		assert(g.recovered == (1000 * us < period / 2));
		assert(!pacing_gate_ready(&g, late + 1000 * us + 100, period));
		assert(pacing_gate_ready(&g, t + 66630000, period));
	}
	struct pacing_gate g = {0};
	assert(pacing_gate_ready(&g, t, period));
	assert(pacing_gate_ready(&g, t + 4 * period - 1, period));
	assert(!pacing_gate_ready(&g, t + 4 * period, period));
	assert(pacing_gate_ready(&g, t + 8 * period, period));
	assert(pacing_gate_ready(&g, t + 8 * period + 1, period) && g.recovered);
	assert(pacing_gate_ready(&g, t, period) && !g.catchup && !g.recovered);
	assert(!pacing_gate_ready(&g, t + 1000000, period));
	/* A normal-speed next Present consumes the allowance too. */
	assert(pacing_gate_ready(&g, t + 4 * period, period));
	assert(pacing_gate_ready(&g, t + 5 * period, period));
	assert(!pacing_gate_ready(&g, t + 5 * period + 100, period));
	puts("49.9127 ms gap: one fast follow-up, 8300 phases, expiry and clock reset OK");
}

static void check_gate(void)
{
	struct pacing_gate g = {0};
	const uint64_t period = 8333333;
	uint64_t t = 1000000000;
	assert(pacing_gate_ready(&g, t, period));
	assert(pacing_gate_ready(&g, t += 27000000, period));
	assert(!pacing_gate_ready(&g, t + 1000000, period));
	assert(pacing_gate_ready(&g, t += 6000000, period));
	assert(!pacing_gate_ready(&g, t + 6000000, period));
	unsigned accepted = 0;
	for (unsigned n = 0; n < 1000; n++) {
		t += 1000000;
		accepted += pacing_gate_ready(&g, t, period);
	}
	assert(accepted == 120);
	puts("Rate guard: 27 ms + 6 ms catch-up accepted, sustained 1000 fps limited to 120");
}

#include "../../plugins/win-capture/pixel-pacing.h"

static void check_pixel_pacing(void)
{
	struct pixel_sample dark = {0}, lit = {0};
	memset(&lit, 240, sizeof(lit));
	assert(pixel_motion(&dark, &lit, 4, true) == 1000);
	assert(pixel_motion(&dark, &lit, 8, false) == 1000);
	assert(pixel_motion(&lit, &lit, 4, true) == 0);
	memset(&lit, 5, sizeof(lit));
	lit.data[0][3] = 255;
	assert(pixel_motion(&dark, &lit, 4, true) == 0);

	/* Motion, hold, motion, hold while the sequence advances every tick. */
	assert(pixel_stopped(732, 9) && pixel_stopped(759, 31));
	assert(!pixel_stopped(750, 80) && !pixel_stopped(30, 0));
	struct pixel_history h = {0};
	assert(!pixel_edge(&h, 100, 200, 0, 0));
	assert(!pixel_edge(&h, 101, 201, 700, 800));
	assert(pixel_edge(&h, 102, 202, 0, 0) == (HOLD_GAME | HOLD_PROGRAM));
	assert(!pixel_edge(&h, 103, 203, 800, 700));
	assert(pixel_edge(&h, 104, 204, 1, 2) == (HOLD_GAME | HOLD_PROGRAM));
	assert(!pixel_edge(&h, 105, 205, 0, 0));
	assert(!pixel_edge(&h, 106, 206, 500, 500));
	assert(pixel_edge(&h, 107, 207, 500, 0) == HOLD_PROGRAM);
	assert(pixel_edge(&h, 108, 208, 0, 500) == HOLD_GAME);
	assert(!pixel_edge(&h, 110, 210, 600, 600));
	assert(!pixel_edge(&h, 111, 211, 0, 0));
	h.valid = false;
	assert(!pixel_edge(&h, UINT32_MAX - 1, 1, 0, 0));
	assert(!pixel_edge(&h, UINT32_MAX, 2, 800, 800));
	assert(pixel_edge(&h, 0, 3, 0, 0) == (HOLD_GAME | HOLD_PROGRAM));
	puts("Pixel pacing: two holds, independent stages, pause, gap and wrap passed");
}

static void check_observation(void)
{
	uint32_t output = 0, slots[] = {4, 1, 2, 3};
	struct traced_shtex trace = {0};
	struct paced_shtex *r = &trace.timed.base;
	struct game_capture gc = {.data = r, .trace_reads = true, .texture = &output,
				  .paced_inputs = {slots, slots + 1, slots + 2, slots + 3}};
	const struct pacing_observation *o = &gc.observation;
	r->ready = 1;
	r->latest = 2;
	r->write_timeouts = 7;
	tick = 90000000000ULL;
	now = tick + 6000000;
	for (unsigned i = 1; i <= 3; i++) {
		trace.timed.stamp[i] = (struct pacing_stamp){.sequence = i, .ns = tick + i};
		trace.publish_ns[i] = tick + i + 100;
	}
	copy_paced_texture(&gc);
	assert(output == 1 && !gc.pacing.timed && o->early_result == PACE_COPY && o->hook_ns == tick + 1);
	assert(o->publish_ns == tick + 101 && o->early_ns == now && o->acquired_ns == now);
	assert(o->write_timeouts == 7 && o->final_latest == 2 && !o->retry_ns);
	copy_paced_texture(&gc);
	assert(output == 2 && o->publish_ns == tick + 102);
	copy_paced_texture(&gc);
	now += 30000;
	retry_paced_texture(&gc);
	assert(o->early_result == PACE_NO_NEW && o->retry_result == PACE_NO_NEW && !o->publish_ns);
	assert(o->final_poll_ns == now && o->retry_latest == 2 && !o->hook_ns && !o->acquired_ns);
	r->latest = 3;
	r->busy[3] = 1;
	copy_paced_texture(&gc);
	r->busy[3] = 0;
	retry_paced_texture(&gc);
	assert(output == 3 && o->early_result == PACE_BUSY && o->retry_result == PACE_COPY);
	assert(o->publish_ns == tick + 103 && o->final_latest == 3);
	r->latest = 4;
	r->handles[0] = 1;
	sync_error = 0;
	available_key = 0;
	copy_paced_texture(&gc);
	assert(o->early_result == PACE_TIMEOUT && !o->publish_ns);
	available_key = pacing_key(4);
	trace.timed.stamp[0].sequence = 0;
	trace.publish_ns[0] = 123;
	retry_paced_texture(&gc);
	assert(output == 4 && o->retry_result == PACE_COPY && !o->publish_ns);
	puts("Trace: sequential handoff, actual poll, hold, busy, key timeout and stale stamp passed");
}

int main(void)
{
	check_observation();
	copied = 0;
	check_pixel_pacing();
	check_retry();
	check_keyed();
	check_clock_edges();
	check_clock(60000, 60000, 2000000, 0, 0);
	check_clock(59940, 59940, 2000000, 0, 0);
	check_clock(60000, 60000, 6000000, 0, 0);
	check_clock(60000, 59940, 2000000, 17, 19);
	check_clock(59940, 60000, 2000000, 17, 19);
	check_clock(120000, 60000, 0, 18000, 18000);
	check_clock(30000, 60000, 0, 8999, 9001);
	check_gate();
	check_recovery();
	check_hook_events();
	struct pacing_cursor p = {0};
	uint32_t latest = UINT32_MAX - 500;
	for (uint32_t tick = 0; tick < 3601; ++tick) {
		/* A present falls just after one sample and before the next.
		 * Cross the sequence wrap as part of the same run. */
		if (tick)
			latest += tick % 60 == 30 ? 0 : tick % 60 == 31 ? 2 : 1;
		uint32_t next = pacing_next(&p, latest);
		assert(!p.started || next == p.shown + 1);
		pacing_record(&p, latest, next);
	}
	assert(p.ticks == 3600 && p.latest_repeats == 60 && p.latest_skips == 60);
	assert(p.repeats == 0 && p.skips == 0);
	printf("3600 intervals, latest-only 60/60 repeat/skip, buffered 0/0\n");

	/* A sustained stall must hold the last good frame, not replay old data. */
	for (unsigned i = 0; i < 5; ++i)
		pacing_record(&p, latest, pacing_next(&p, latest));
	assert(p.shown == latest && p.repeats == 4);
	latest += 12;
	pacing_record(&p, latest, pacing_next(&p, latest));
	assert(p.shown == latest - 1 && p.skips == 10);
	for (unsigned i = 0; i < 600; ++i) {
		latest += 2;
		pacing_record(&p, latest, pacing_next(&p, latest));
		assert(latest - p.shown <= 2);
	}
	return 0;
}
