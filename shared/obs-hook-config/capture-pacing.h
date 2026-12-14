#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Four slots leave room for one frame of lead and a late tick. */
#define PACING_SLOTS 4
#define PACING_MAGIC 0x50414331u

struct pacing_cursor {
	uint32_t previous;
	uint32_t shown;
	bool started;
	uint32_t ticks;
	uint32_t latest_repeats;
	uint32_t latest_skips;
	uint32_t repeats;
	uint32_t skips;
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
