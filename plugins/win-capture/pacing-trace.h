// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>

enum pacing_result {
	PACE_NONE,
	PACE_COPY,
	PACE_CLOCK_HOLD,
	PACE_NO_NEW,
	PACE_NO_PICK,
	PACE_BUSY,
	PACE_STALE,
	PACE_TIMEOUT,
	PACE_SYNC_ERROR,
};

/* CPU times on the same QPC timeline as cts. The hook pair is filled
 * only for a newly copied sequence. Never attribute old stamps to a hold. */
struct pacing_observation {
	uint64_t hook_ns, publish_ns, early_ns, retry_ns, final_poll_ns, acquired_ns;
	uint32_t retry_latest, final_latest, write_timeouts;
	enum pacing_result early_result, retry_result;
};

struct trace_frame {
	struct pacing_observation read;
	uint64_t cts, present;
	uint32_t source, frame, seq, early, clock_holds, read_timeouts;
	unsigned game_motion, program_motion;
	uint32_t game_hash, program_hash;
};

struct trace_hook {
	uint64_t cts, ns, gap_ns;
	uint32_t source, latest, lost;
	const char *reason;
	bool catchup;
};

void pacing_trace_hook(const struct trace_hook *event);
void pacing_trace_start(void);
void pacing_trace_stop(void);
void pacing_trace_frame(const struct trace_frame *frame, bool valid);
