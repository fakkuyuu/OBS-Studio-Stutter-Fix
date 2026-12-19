// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct pacing_preroll {
	bool active;
	uint32_t dropped;
	uint32_t skipped;
	int64_t first_us;
	int64_t last_skip_us;
};

enum pacing_start { PACING_WAIT, PACING_READY, PACING_TIMEOUT };

/* Use encoder media time, not wall time. A late burst of stale frames after
 * initialisation must not qualify just because the driver blocked for 1s. */
static inline enum pacing_start pacing_start_packet(struct pacing_preroll *p, bool key, int64_t dts_us,
						   uint32_t skipped)
{
	if (!p->dropped) {
		p->first_us = dts_us;
		p->last_skip_us = dts_us;
	}
	if (p->skipped != skipped) {
		p->last_skip_us = dts_us;
		p->skipped = skipped;
	}
	int64_t elapsed = dts_us - p->first_us;
	/* Allow fractional rates and slightly early GOP boundaries. If the
	 * first GOP is still overloaded, try one more. Never start on a delta. */
	if (key && elapsed >= 900000 && (dts_us - p->last_skip_us >= 200000 || elapsed >= 3800000))
		return PACING_READY;
	if (elapsed > 4500000 || p->dropped >= 4096)
		return PACING_TIMEOUT;
	p->dropped++;
	return PACING_WAIT;
}
