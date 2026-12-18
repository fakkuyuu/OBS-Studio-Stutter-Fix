// SPDX-License-Identifier: GPL-2.0-or-later
#include "../../shared/obs-hook-config/capture-pacing.h"
#include <assert.h>
#include <stdio.h>

/* Single-threaded simulation of fence and interlocked operations. */
typedef int32_t LONG;
typedef unsigned VkDevice;
typedef unsigned VkFence;
typedef int (*PFN_vkGetFenceStatus)(VkDevice, VkFence);
#define VK_NULL_HANDLE 0
#define VK_SUCCESS 0
struct paced_shtex {
	LONG busy[PACING_SLOTS];
	LONG latest, ready;
};
static LONG InterlockedExchange(LONG *p, LONG val)
{
	LONG old = *p;
	*p = val;
	return old;
}
static LONG InterlockedCompareExchange(LONG *p, LONG val, LONG expected)
{
	return *p == expected ? InterlockedExchange(p, val) : *p;
}
static unsigned marks;
static void paced_mark_publish(struct paced_shtex *ring, uint32_t seq)
{
	assert(ring->busy[seq % PACING_SLOTS] && (uint32_t)ring->latest != seq);
	marks++;
}
#include "../../plugins/win-capture/graphics-hook/vulkan-pacing.h"

static unsigned complete;
static int status(VkDevice device, VkFence fence)
{
	assert(device == 1 && fence >= 1 && fence <= PACING_SLOTS);
	return (complete & (1U << (fence - 1))) ? VK_SUCCESS : 1;
}

int main(void)
{
	struct paced_shtex ring = {0};
	struct vk_pacing p = {.ring = &ring};
	uint32_t slot;
	assert(vk_pacing_reserve(&p, &slot) && slot == 1);
	vk_pacing_finish(&p, slot, 1, false);
	assert(!ring.busy[1] && !p.submitted);
	for (unsigned i = 1; i <= PACING_SLOTS; ++i) {
		assert(vk_pacing_reserve(&p, &slot) && slot == i % PACING_SLOTS);
		vk_pacing_finish(&p, slot, i, true);
		assert(vk_pacing_in_flight(&p, i));
	}
	assert(!vk_pacing_reserve(&p, &slot));
	complete = 0xC;
	vk_pacing_poll(&p, 1, status);
	assert(!ring.latest && !ring.ready && !marks);
	complete |= 1;
	vk_pacing_poll(&p, 1, status);
	assert(ring.latest == 1 && !ring.ready && !vk_pacing_in_flight(&p, 1));
	complete |= 2;
	vk_pacing_poll(&p, 1, status);
	assert(marks == 4 && ring.latest == 4 && ring.ready && !vk_pacing_in_flight(&p, 4));
	ring.busy[1] = 1;
	assert(!vk_pacing_reserve(&p, &slot) && p.submitted == 4);
	ring.busy[1] = 0;
	p.submitted = p.published = UINT32_MAX - 1;
	for (unsigned i = 0; i < 3600; i++) {
		assert(vk_pacing_reserve(&p, &slot));
		vk_pacing_finish(&p, slot, 1, true);
		vk_pacing_poll(&p, 1, status);
		assert((uint32_t)ring.latest == i - 1 && !ring.busy[slot]);
	}
	puts("Vulkan: ordered retirement, failed submit, full ring, busy reader and sequence wrap passed");
	return 0;
}
