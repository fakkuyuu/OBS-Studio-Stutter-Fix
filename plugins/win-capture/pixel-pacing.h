// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define PROBE_WIDTH 128u
#define PROBE_HEIGHT 4u
#define PROBE_PATCHES 3u
#define PROBE_ROWS (PROBE_HEIGHT * PROBE_PATCHES)

struct pixel_sample {
	uint8_t data[PROBE_ROWS][PROBE_WIDTH * 8];
};

/* Fraction of moving pixels in thousandths. Ignore alpha and small rounding
 * differences for 8-bit RGB. Packed 10-bit and half floats use exact pixels. */
static inline unsigned pixel_motion(const struct pixel_sample *a, const struct pixel_sample *b, unsigned bytes,
				    bool rgb8)
{
	unsigned moved = 0;
	for (unsigned y = 0; y < PROBE_ROWS; y++) {
		for (unsigned x = 0; x < PROBE_WIDTH * bytes; x += bytes) {
			const uint8_t *p = &a->data[y][x], *q = &b->data[y][x];
			if (rgb8) {
				for (unsigned c = 0; c < 3; c++) {
					const int diff = (int)p[c] - q[c];
					if (diff > 16 || diff < -16) {
						moved++;
						break;
					}
				}
			} else if (memcmp(p, q, bytes)) {
				moved++;
			}
		}
	}
	return moved * 1000 / (PROBE_WIDTH * PROBE_ROWS);
}

struct pixel_history {
	uint32_t frame, seq;
	unsigned game, program;
	bool valid, moving;
};

enum pixel_hold { HOLD_GAME = 1, HOLD_PROGRAM = 2 };

/* Allow small residual changes in a fast-moving scene. */
static inline bool pixel_stopped(unsigned previous, unsigned current)
{
	return previous >= 50 && (current <= 5 || (current <= 50 && current * 16 <= previous));
}

/* Only flag the edge from motion to stillness. A gap breaks the chain.
 * A game pause, menu or low-rate source is not necessarily a capture error. */
static inline unsigned pixel_edge(struct pixel_history *h, uint32_t frame, uint32_t seq, unsigned game,
				  unsigned program)
{
	const bool consecutive = h->valid && frame - h->frame == 1;
	unsigned flags = 0;
	if (consecutive && h->moving) {
		if (pixel_stopped(h->game, game))
			flags |= HOLD_GAME;
		if (pixel_stopped(h->program, program))
			flags |= HOLD_PROGRAM;
	}
	h->frame = frame;
	h->seq = seq;
	h->game = game;
	h->program = program;
	h->moving = consecutive;
	h->valid = true;
	return flags;
}
