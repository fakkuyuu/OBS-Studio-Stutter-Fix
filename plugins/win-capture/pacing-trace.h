// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>

struct trace_frame {
	uint64_t cts, present;
	uint32_t source, frame, seq, early, clock_holds, read_timeouts;
	unsigned game_motion, program_motion;
	uint32_t game_hash, program_hash;
};

void pacing_trace_start(void);
void pacing_trace_stop(void);
void pacing_trace_frame(const struct trace_frame *frame, bool valid);
