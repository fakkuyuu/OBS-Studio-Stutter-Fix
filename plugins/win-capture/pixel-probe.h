// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <d3d11.h>
#include "pixel-pacing.h"
#include "pacing-trace.h"

#define PROBE_DEPTH 4

struct probe_surface {
	ID3D11Texture2D *stage[PROBE_DEPTH];
	DXGI_FORMAT format;
	unsigned bytes;
	bool rgb8;
	struct pixel_sample previous;
};

struct probe_stamp {
	struct trace_frame trace;
	uint64_t time_ns;
};

struct pixel_probe {
	struct probe_surface game, program;
	struct probe_stamp stamps[PROBE_DEPTH];
	struct pixel_history history;
	ID3D11Device *device;
	unsigned head, queued, samples, missed, game_holds, program_holds, both, logged;
	uint64_t rendered, submitted;
	uint32_t trace_id;
	bool failed;
};

static volatile LONG next_trace_id;

/* Hash only the bytes copied from already mapped patches. Ignore row padding. */
static uint32_t patch_hash(const struct probe_surface *s)
{
	uint32_t hash = 2166136261u;
	for (unsigned y = 0; y < PROBE_ROWS; y++) {
		for (unsigned x = 0; x < PROBE_WIDTH * s->bytes; x += 4) {
			uint32_t word;
			memcpy(&word, &s->previous.data[y][x], sizeof(word));
			hash = (hash ^ word) * 16777619u;
		}
	}
	return hash;
}

static void probe_clear(struct pixel_probe *p)
{
	/* Never wait for pending GPU copies at teardown or on a resize. */
	for (unsigned n = 0; n < p->queued; ++n) {
		unsigned slot = (p->head + PROBE_DEPTH - p->queued + n) % PROBE_DEPTH;
		pacing_trace_frame(&p->stamps[slot].trace, false);
	}
	for (unsigned i = 0; i < PROBE_DEPTH; i++) {
		ID3D11Texture2D *game = p->game.stage[i];
		ID3D11Texture2D *program = p->program.stage[i];
		if (game)
			game->lpVtbl->Release(game);
		if (program)
			program->lpVtbl->Release(program);
	}
	memset(p, 0, sizeof(*p));
}

static bool probe_init_surface(ID3D11Device *device, struct probe_surface *s, DXGI_FORMAT format)
{
	switch (format) {
	case DXGI_FORMAT_B8G8R8A8_TYPELESS:
	case DXGI_FORMAT_B8G8R8A8_UNORM:
	case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
	case DXGI_FORMAT_B8G8R8X8_TYPELESS:
	case DXGI_FORMAT_B8G8R8X8_UNORM:
	case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB:
	case DXGI_FORMAT_R8G8B8A8_TYPELESS:
	case DXGI_FORMAT_R8G8B8A8_UNORM:
	case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
		s->rgb8 = true;
		s->bytes = 4;
		break;
	case DXGI_FORMAT_R10G10B10A2_TYPELESS:
	case DXGI_FORMAT_R10G10B10A2_UNORM:
		s->bytes = 4;
		break;
	case DXGI_FORMAT_R16G16B16A16_TYPELESS:
	case DXGI_FORMAT_R16G16B16A16_FLOAT:
		s->bytes = 8;
		break;
	default:
		return false;
	}
	s->format = format;
	D3D11_TEXTURE2D_DESC desc = {0};
	desc.Width = PROBE_WIDTH;
	desc.Height = PROBE_ROWS;
	desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
	desc.Format = format;
	desc.Usage = D3D11_USAGE_STAGING;
	desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	for (unsigned i = 0; i < PROBE_DEPTH; i++)
		if (FAILED(device->lpVtbl->CreateTexture2D(device, &desc, NULL, &s->stage[i])))
			return false;
	return true;
}

static void probe_copy(ID3D11DeviceContext *ctx, ID3D11Texture2D *dest, ID3D11Texture2D *src,
		       const D3D11_TEXTURE2D_DESC *desc)
{
	for (unsigned i = 0; i < PROBE_PATCHES; i++) {
		const UINT x = desc->Width * (3 + i) / 8 - PROBE_WIDTH / 2;
		const UINT y = desc->Height * (1 + i) / 4 - PROBE_HEIGHT / 2;
		const D3D11_BOX box = {x, y, 0, x + PROBE_WIDTH, y + PROBE_HEIGHT, 1};
		ctx->lpVtbl->CopySubresourceRegion(ctx, (ID3D11Resource *)dest, 0, 0, i * PROBE_HEIGHT, 0,
						  (ID3D11Resource *)src, 0, &box);
	}
}

static bool probe_read(ID3D11DeviceContext *ctx, struct probe_surface *s, unsigned slot, unsigned *motion)
{
	ID3D11Resource *resource = (ID3D11Resource *)s->stage[slot];
	D3D11_MAPPED_SUBRESOURCE map;
	if (FAILED(ctx->lpVtbl->Map(ctx, resource, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map)))
		return false;

	struct pixel_sample sample;
	for (unsigned y = 0; y < PROBE_ROWS; y++)
		memcpy(sample.data[y], (const uint8_t *)map.pData + y * map.RowPitch, PROBE_WIDTH * s->bytes);
	ctx->lpVtbl->Unmap(ctx, resource, 0);
	*motion = pixel_motion(&sample, &s->previous, s->bytes, s->rgb8);
	for (unsigned y = 0; y < PROBE_ROWS; y++)
		memcpy(s->previous.data[y], sample.data[y], PROBE_WIDTH * s->bytes);
	return true;
}

static void probe_result(struct game_capture *gc, struct probe_stamp stamp, unsigned game, unsigned program)
{
	struct pixel_probe *p = gc->probe;
	struct pixel_history before = p->history;
	struct trace_frame *trace = &stamp.trace;
	trace->game_motion = game;
	trace->program_motion = program;
	trace->game_hash = patch_hash(&p->game);
	trace->program_hash = patch_hash(&p->program);
	pacing_trace_frame(trace, true);
	const unsigned flags = pixel_edge(&p->history, trace->frame, trace->seq, game, program);
	p->samples++;
	if (flags & HOLD_GAME)
		p->game_holds++;
	if (flags & HOLD_PROGRAM)
		p->program_holds++;
	if (flags == (HOLD_GAME | HOLD_PROGRAM))
		p->both++;

	const uint32_t step = trace->frame - before.frame;
	if ((flags || (before.valid && step > 1)) && p->logged < 12) {
		p->logged++;
		const uint64_t now = os_gettime_ns();
		info("Pixel pacing R4: frame=%u step=%u seq=%u advance=%u game=%u->%u program=%u->%u "
		     "hold=%u/%u age_ms=%.2f",
		     trace->frame, step, trace->seq, trace->seq - before.seq, before.game, game, before.program,
		     program, !!(flags & HOLD_GAME), !!(flags & HOLD_PROGRAM),
		     now >= stamp.time_ns ? (double)(now - stamp.time_ns) / 1000000.0 : 0.0);
	}
}

/* Only run after the main canvas has drawn this paced game. Both reads
 * refer to the same OBS frame, before scaling, encoding and transport.
 * No flush, blocking map, file writes or changes to displayed frames. */
static void probe_rendered(void *data)
{
	struct game_capture *gc = data;
	struct pixel_probe *p = gc->probe;
	if (!p || p->failed || !p->rendered || p->rendered == p->submitted ||
	    p->rendered != obs_get_video_frame_time())
		return;
	gs_texture_t *main_tex = obs_get_main_texture();
	if (!main_tex || main_tex != gs_get_render_target())
		return;
	p->submitted = p->rendered;

	ID3D11Texture2D *game = gs_texture_get_obj(gc->texture);
	ID3D11Texture2D *program = gs_texture_get_obj(main_tex);
	if (!game || !program)
		return;
	D3D11_TEXTURE2D_DESC g, m;
	game->lpVtbl->GetDesc(game, &g);
	program->lpVtbl->GetDesc(program, &m);
	if (g.Width < 2 * PROBE_WIDTH || m.Width < 2 * PROBE_WIDTH || g.Height < 2 * PROBE_HEIGHT ||
	    m.Height < 2 * PROBE_HEIGHT || g.SampleDesc.Count != 1 || m.SampleDesc.Count != 1)
		return;

	ID3D11Device *device = gs_get_device_obj();
	if (!device)
		return;
	if (p->device != device || g.Format != p->game.format || m.Format != p->program.format) {
		probe_clear(p);
		p->submitted = obs_get_video_frame_time();
		if (!probe_init_surface(device, &p->game, g.Format) ||
		    !probe_init_surface(device, &p->program, m.Format)) {
			probe_clear(p);
			p->failed = true;
			warn("Pixel pacing R4 unavailable: game format=%d program format=%d", (int)g.Format,
			     (int)m.Format);
			return;
		}
		p->device = device;
		p->trace_id = (uint32_t)InterlockedIncrement(&next_trace_id);
		info("R5.10 trace: source=%u game=%ux%u program=%ux%u", p->trace_id, g.Width, g.Height, m.Width, m.Height);
		info("Pixel pacing R4: active, game and program motion per thousand, 4-frame async readback");
	}

	ID3D11DeviceContext *ctx = NULL;
	device->lpVtbl->GetImmediateContext(device, &ctx);
	const unsigned i = p->head;
	if (p->queued == PROBE_DEPTH) {
		unsigned a, b;
		if (probe_read(ctx, &p->game, i, &a) && probe_read(ctx, &p->program, i, &b)) {
			probe_result(gc, p->stamps[i], a, b);
		} else {
			pacing_trace_frame(&p->stamps[i].trace, false);
			p->missed++;
			p->history.valid = false;
		}
	} else {
		p->queued++;
	}
	p->stamps[i].trace = (struct trace_frame){
		.read = gc->observation,
		.cts = p->submitted,
		.present = gc->pacing.last_present,
		.source = p->trace_id,
		.frame = obs_get_total_frames(),
		.seq = gc->pacing.shown,
		.early = gc->pacing.early,
		.clock_holds = gc->pacing.clock_holds,
		.read_timeouts = gc->pacing.read_timeouts,
	};
	p->stamps[i].time_ns = os_gettime_ns();
	probe_copy(ctx, p->game.stage[i], game, &g);
	probe_copy(ctx, p->program.stage[i], program, &m);
	ctx->lpVtbl->Release(ctx);
	p->head = (i + 1) % PROBE_DEPTH;
}
