#include "../../shared/obs-hook-config/capture-pacing.h"
#include <assert.h>
#include <stdio.h>

int main(void)
{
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
