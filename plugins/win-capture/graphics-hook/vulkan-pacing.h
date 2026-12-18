#pragma once

/* Each fence belongs to a command pool in the capture queue. Do not reset
 * that pool until its copy has retired. Frames may complete out of order
 * across queues, but OBS must see a contiguous sequence of completed copies. */
struct vk_pacing {
	struct paced_shtex *ring;
	struct pacing_gate gate;
	VkFence pending[PACING_SLOTS];
	uint32_t submitted;
	uint32_t published;
};

static inline void vk_pacing_poll(struct vk_pacing *p, VkDevice device, PFN_vkGetFenceStatus status)
{
	while (p->published != p->submitted) {
		const uint32_t next = p->published + 1;
		const uint32_t slot = next % PACING_SLOTS;
		if (status(device, p->pending[slot]) != VK_SUCCESS)
			break;
		p->pending[slot] = VK_NULL_HANDLE;
		p->published = next;
		paced_mark_publish(p->ring, next);
		InterlockedExchange(&p->ring->latest, (LONG)next);
		InterlockedExchange(&p->ring->busy[slot], 0);
		if (next == 2)
			InterlockedExchange(&p->ring->ready, 1);
	}
}

static inline bool vk_pacing_in_flight(const struct vk_pacing *p, VkFence fence)
{
	for (uint32_t i = 0; i < PACING_SLOTS; i++)
		if (p->pending[i] == fence)
			return true;
	return false;
}

static inline bool vk_pacing_reserve(struct vk_pacing *p, uint32_t *slot)
{
	*slot = (p->submitted + 1) % PACING_SLOTS;
	return !InterlockedCompareExchange(&p->ring->busy[*slot], 1, 0);
}

static inline void vk_pacing_finish(struct vk_pacing *p, uint32_t slot, VkFence fence, bool submitted)
{
	if (submitted) {
		p->pending[slot] = fence;
		p->submitted++;
	} else {
		InterlockedExchange(&p->ring->busy[slot], 0);
	}
}
