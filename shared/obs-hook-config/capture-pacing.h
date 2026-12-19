#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Four slots leave room for one frame of lead and a late tick. */
#define PACING_SLOTS 4
#define PACING_MAGIC 0x50414332u
#define PACING_TIME_MAGIC 0x50414335u
#define PACING_TRACE_MAGIC 0x50415431u
#define PACING_EVENT_MAGIC 0x50414536u

struct pacing_stamp {
	uint64_t ns;
	uint32_t sequence;
	uint32_t reserved;
};

/* Zero is reserved for the first acquisition of a new DXGI resource.
 * Widen before adding so UINT32_MAX and sequence zero stay distinct. */
static inline uint64_t pacing_key(uint32_t sequence)
{
	return (uint64_t)sequence + 1;
}

struct pacing_cursor {
	uint32_t previous;
	uint32_t shown;
	bool started;
	uint32_t ticks;
	uint32_t latest_repeats;
	uint32_t latest_skips;
	uint32_t repeats;
	uint32_t skips;
	uint32_t early;
	uint32_t rescued;
	uint32_t read_timeouts;
	bool pending_retry;
	bool timed;
	uint32_t clock_holds;
	uint32_t clock_skips;
	uint64_t last_present;
	uint64_t age_ns;
};

/* Sequence zero is valid after wrap. Consume in order while there is
 * headroom. When the producer pulls too far ahead, restore one frame of lead. */
static inline uint32_t pacing_next(struct pacing_cursor *cursor, uint32_t latest)
{
	if (!cursor->started)
		return latest - 1;

	const uint32_t pending = latest - cursor->shown;
	if (!pending)
		return latest;
	return pending >= PACING_SLOTS ? latest - 1 : cursor->shown + 1;
}

static inline void pacing_record(struct pacing_cursor *cursor, uint32_t latest, uint32_t shown)
{
	if (cursor->started) {
		const uint32_t arrived = latest - cursor->previous;
		const uint32_t advanced = shown - cursor->shown;
		cursor->ticks++;
		cursor->latest_repeats += arrived == 0;
		cursor->latest_skips += arrived ? arrived - 1 : 0;
		cursor->repeats += advanced == 0;
		cursor->skips += advanced ? advanced - 1 : 0;
	}
	cursor->previous = latest;
	cursor->shown = shown;
	cursor->started = true;
}

/* When a game stalls briefly then catches up, the normal 2x rate guard
 * can discard the second present. Allow a single shorter interval only
 * after a long one. Never accumulate credit across a pause. */
struct pacing_gate {
	uint64_t present_ns;
	uint64_t last;
	bool catchup;
	/* last is a rate limiter's phase, not necessarily the last real arrival. */
	uint64_t accepted_ns;
	uint64_t gap_ns;
	bool long_gap;
	bool recovered;
};

static inline bool pacing_gate_ready(struct pacing_gate *g, uint64_t now, uint64_t interval)
{
	g->recovered = false;
	if (!interval || !g->last || now < g->accepted_ns) {
		g->accepted_ns = now;
		g->long_gap = false;
		g->last = now;
		g->catchup = false;
		return true;
	}
	const uint64_t elapsed = now - g->last;
	if (elapsed < interval) {
		/* After a gap of two output periods (four half-periods), admit
		 * just the next distinct Present, even below the old half-interval
		 * floor. Smaller gaps retain the original guard. */
		if (!elapsed || !g->catchup || (!g->long_gap && elapsed < interval / 2))
			return false;
		g->recovered = elapsed < interval / 2;
		g->long_gap = false;
		g->last = now;
		g->catchup = false;
	} else {
		g->catchup = elapsed >= 2 * interval + interval / 2;
		g->long_gap = g->catchup && now - g->accepted_ns >= 4 * interval;
		g->last = elapsed > 2 * interval ? now : g->last + interval;
	}
	g->accepted_ns = now;
	return true;
}

/* One shared, bounded grace period for the graphics thread. Do not spin
 * repeatedly for paused games, slow sources, or when rendering runs late. */
static inline uint64_t pacing_retry_deadline(uint64_t tick, uint64_t now, uint64_t interval, uint64_t last_wait)
{
	if (interval < 8000000 || !tick || now < tick || now - tick >= interval / 4 ||
	    (last_wait && tick >= last_wait && tick - last_wait < 8 * interval))
		return 0;
	return now + 500000;
}
