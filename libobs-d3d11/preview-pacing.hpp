#pragma once

#include <stdint.h>

// Allow at most one short wait per OBS tick, shared by all windows.
// Reserve at least 3 ms for drawing and avoid waiting on very fast outputs.
struct preview_wait_budget {
	uint64_t used_tick = 0;
	uint64_t shed_tick = 0;

	// video_sleep duplicates the output at two periods. Only give up a
	// display update when readback already consumed most of that budget.
	// All windows share the decision. Never drop successive previews.
	bool defer_display(uint64_t tick, uint64_t now, uint64_t interval, bool readback)
	{
		if (!tick || !readback || !interval || now < tick)
			return false;
		if (shed_tick == tick)
			return true;
		if (now - tick < interval + interval * 2 / 3)
			return false;
		if (shed_tick && tick > shed_tick && tick - shed_tick < 500000000ULL)
			return false;
		shed_tick = tick;
		return true;
	}

	bool take(uint64_t tick, uint64_t now, uint64_t interval)
	{
		if (!tick || used_tick == tick || now < tick || interval < 8000000 ||
		    now - tick >= interval - 4000000)
			return false;
		used_tick = tick;
		return true;
	}
};

struct preview_window {
	uint32_t checks = 0;
	uint32_t not_ready = 0;
	uint32_t recovered = 0;
	uint32_t skipped = 0;
	uint32_t failed = 0;
	uint32_t presented = 0;
	uint32_t long_gaps = 0;
	uint32_t tick_gaps = 0;
	uint64_t max_gap = 0;
	uint64_t max_present = 0;
	uint64_t max_wait = 0;
};

struct preview_pacing {
	preview_window window;
	uint64_t last_log = 0;
	uint64_t last_present = 0;
	uint64_t last_tick = 0;
	uint64_t interval = 0;

	bool check(uint64_t now, uint64_t tick, uint64_t period)
	{
		// Don't count hidden windows or a video clock reset as stutter.
		if (!last_log || period != interval || tick < last_tick || tick - last_tick > 1000000000ULL) {
			*this = {};
			last_log = now;
			interval = period;
		}
		if (last_tick && period && tick - last_tick > period + period / 2)
			++window.tick_gaps;
		last_tick = tick;
		return now - last_log >= 5000000000ULL;
	}

	void present(uint64_t before, uint64_t after, bool success)
	{
		if (after - before > window.max_present)
			window.max_present = after - before;
		if (!success) {
			++window.failed;
			return;
		}
		if (last_present && interval) {
			const uint64_t gap = before - last_present;
			if (gap > window.max_gap)
				window.max_gap = gap;
			if (gap > interval + interval / 2)
				++window.long_gaps;
		}
		last_present = before;
		++window.presented;
	}
};
