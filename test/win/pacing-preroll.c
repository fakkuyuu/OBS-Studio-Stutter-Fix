// SPDX-License-Identifier: GPL-2.0-or-later
#include <assert.h>
#include <stdio.h>
#include "../../libobs/pacing-preroll.h"

int main(void)
{
	struct pacing_preroll p = {0};
	for (int i = 0; i < 120; i++)
		assert(pacing_start_packet(&p, i == 0, 50000000 + i * 16683, i < 60 ? (uint32_t)i : 59) == PACING_WAIT);
	assert(pacing_start_packet(&p, true, 52002000, 59) == PACING_READY);
	assert(p.dropped == 120 && p.skipped == 59);
	struct pacing_preroll q = {0};
	assert(pacing_start_packet(&q, true, 0, 0) == PACING_WAIT);
	assert(pacing_start_packet(&q, true, 500000, 0) == PACING_WAIT);
	assert(pacing_start_packet(&q, true, 1000000, 0) == PACING_READY);
	struct pacing_preroll r = {0};
	assert(pacing_start_packet(&r, true, 0, 0) == PACING_WAIT);
	assert(pacing_start_packet(&r, false, 1900000, 4) == PACING_WAIT);
	assert(pacing_start_packet(&r, true, 2000000, 4) == PACING_WAIT);
	assert(pacing_start_packet(&r, false, 3000000, 4) == PACING_WAIT);
	assert(pacing_start_packet(&r, true, 4000000, 4) == PACING_READY);
	struct pacing_preroll s = {0};
	assert(pacing_start_packet(&s, true, 0, 0) == PACING_WAIT);
	assert(pacing_start_packet(&s, false, 4500001, 0) == PACING_TIMEOUT);
	puts("PASS: 59.94, cold burst, early I-frame, additional GOP, timeout");
	return 0;
}
