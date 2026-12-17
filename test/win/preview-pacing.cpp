#include "../../libobs-d3d11/preview-pacing.hpp"
#include <assert.h>
#include <stdio.h>

int main()
{
	constexpr uint64_t dt = 16666666;
	uint64_t tick = 6000000000ULL;
	preview_wait_budget budget;
	assert(budget.take(tick, tick + 1000, dt));
	assert(!budget.take(tick, tick + 2000, dt));
	tick += dt;
	assert(!budget.take(tick, tick + dt - 1000000, dt));
	assert(!budget.take(tick, tick, 4000000));
	assert(!budget.take(tick, tick - 1, dt));
	assert(budget.take(tick, tick, dt));

	assert(!budget.defer_display(tick, tick + 2 * dt, dt, false));
	assert(!budget.defer_display(tick, tick - 1, dt, true));
	assert(!budget.defer_display(tick, tick + 2 * dt, 0, true));
	assert(!budget.defer_display(tick, tick + dt + dt * 2 / 3 - 1, dt, true));
	assert(budget.defer_display(tick, tick + dt + dt * 2 / 3, dt, true));
	assert(budget.defer_display(tick, tick + 2 * dt, dt, true));
	assert(!budget.defer_display(tick + dt, tick + 3 * dt, dt, true));
	assert(budget.defer_display(tick + 500000000, tick + 500000000 + 2 * dt, dt, true));

	preview_pacing p;
	for (int i = 0; i < 300; ++i) {
		assert(!p.check(tick, tick, dt));
		p.present(tick, tick + 300000, true);
		tick += dt;
	}
	assert(p.window.presented == 300 && !p.window.long_gaps && !p.window.tick_gaps);
	assert(p.check(tick + 1000, tick, dt));
	p.window = {};
	p.last_log = tick + 1000;
	tick += dt;
	p.check(tick, tick, dt);
	p.present(tick, tick + 1000, true);
	assert(p.window.long_gaps == 1 && p.window.tick_gaps == 0 && p.window.max_gap == dt * 2);
	tick += dt * 2;
	p.check(tick, tick, dt);
	p.present(tick, tick + 2000000, false);
	assert(p.window.tick_gaps == 1 && p.window.failed == 1 && p.window.max_present == 2000000);
	tick += 2000000000ULL;
	assert(!p.check(tick, tick, dt));
	p.present(tick, tick + 1000, true);
	assert(p.window.long_gaps == 0 && p.window.tick_gaps == 0);
	puts("Preview wait budget, cadence, timeouts, interval boundaries and reset passed");
}
