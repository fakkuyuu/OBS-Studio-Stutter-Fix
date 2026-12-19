// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#define PACING_EVENT_COUNT 32u

enum pacing_reason {
	PACING_RATE,
	PACING_LIMIT,
	PACING_BUSY_SLOT,
	PACING_KEY_TIMEOUT,
	PACING_SYNC_FAILED,
	PACING_RESOURCE,
	PACING_IN_FLIGHT,
	PACING_RESET,
	PACING_BEGIN,
	PACING_END,
	PACING_SUBMIT,
	PACING_CATCHUP,
};

struct pacing_event {
	uint64_t ns;
	uint64_t gap_ns;
	uint32_t latest;
	uint32_t reason;
};

struct pacing_events {
	volatile LONG writing, head, tail, lost;
	struct pacing_event entries[PACING_EVENT_COUNT];
};

/* Never wait for the capture consumer. Serialise concurrent producers
 * with a single try, and surface overflow instead of blocking Present. */
static inline void pacing_event_push(struct pacing_events *q, const struct pacing_event *event)
{
	if (InterlockedCompareExchange(&q->writing, 1, 0)) {
		InterlockedIncrement(&q->lost);
		return;
	}
	const uint32_t head = (uint32_t)q->head;
	const uint32_t tail = (uint32_t)InterlockedCompareExchange(&q->tail, 0, 0);
	if (head - tail < PACING_EVENT_COUNT) {
		q->entries[head % PACING_EVENT_COUNT] = *event;
		InterlockedExchange(&q->head, (LONG)(head + 1));
	} else {
		InterlockedIncrement(&q->lost);
	}
	InterlockedExchange(&q->writing, 0);
}

/* Only the OBS graphics thread consumes entries. */
static inline bool pacing_event_pop(struct pacing_events *q, struct pacing_event *event)
{
	const uint32_t tail = (uint32_t)q->tail;
	if (tail == (uint32_t)InterlockedCompareExchange(&q->head, 0, 0))
		return false;
	*event = q->entries[tail % PACING_EVENT_COUNT];
	InterlockedExchange(&q->tail, (LONG)(tail + 1));
	return true;
}
