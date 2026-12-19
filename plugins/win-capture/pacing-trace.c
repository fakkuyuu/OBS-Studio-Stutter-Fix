// SPDX-License-Identifier: GPL-2.0-or-later
#include <windows.h>
#include <inttypes.h>
#include <stdio.h>
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/platform.h>

#include "pacing-trace.h"

struct trace_packet {
	uint64_t cts, fer, ferc, pir;
	int64_t pts, dts;
	int32_t num, den;
	size_t size, track;
	unsigned recording;
	bool keyframe;
};

enum row_type { FRAME, MISSED, PACKET, RAW, HOOK_EVENT };
struct trace_row {
	enum row_type type;
	union {
		struct trace_frame frame;
		struct trace_packet packet;
		struct trace_hook hook;
	};
};

/* Producers only copy a fixed-size record. Swap buffers before doing any I/O. */
struct trace_batch {
	unsigned count;
	struct trace_row rows[1024];
};

static struct trace_batch buffers[2];
static struct trace_batch *pending = &buffers[0];
static SRWLOCK trace_lock = SRWLOCK_INIT;
static volatile LONG enabled, dropped;
static HANDLE stop_event, writer;
static obs_output_t *recording_output;
static unsigned recording_id;
static bool registered;
static bool raw_attached;
static unsigned raw_width, raw_height;

static void enqueue(const struct trace_row *row)
{
	if (!InterlockedCompareExchange(&enabled, 0, 0))
		return;
	if (!TryAcquireSRWLockExclusive(&trace_lock)) {
		InterlockedIncrement(&dropped);
		return;
	}
	if (pending->count < _countof(pending->rows))
		pending->rows[pending->count++] = *row;
	else
		InterlockedIncrement(&dropped);
	ReleaseSRWLockExclusive(&trace_lock);
}

void pacing_trace_hook(const struct trace_hook *event)
{
	struct trace_row row = {.type = HOOK_EVENT};
	row.hook = *event;
	enqueue(&row);
}

void pacing_trace_frame(const struct trace_frame *frame, bool valid)
{
	struct trace_row row = {.type = valid ? FRAME : MISSED};
	row.frame = *frame;
	enqueue(&row);
}

static void packet_received(obs_output_t *output, struct encoder_packet *packet, struct encoder_packet_time *time,
			    void *param)
{
	(void)output;
	(void)param;
	if (packet->type != OBS_ENCODER_VIDEO)
		return;

	struct trace_row row = {.type = PACKET};
	row.packet = (struct trace_packet){
		.cts = time ? time->cts : 0,
		.fer = time ? time->fer : 0,
		.ferc = time ? time->ferc : 0,
		.pir = time ? time->pir : 0,
		.pts = packet->pts,
		.dts = packet->dts,
		.num = packet->timebase_num,
		.den = packet->timebase_den,
		.size = packet->size,
		.track = packet->track_idx,
		.recording = recording_id,
		.keyframe = packet->keyframe,
	};
	enqueue(&row);
}

/* The QSV fallback already consumes CPU NV12 on this system. Only sample the
 * existing Y plane when this raw path is running. Never request conversion. */
static void raw_video(void *param, struct video_data *frame)
{
	(void)param;
	if (!frame->data[0] || frame->linesize[0] < raw_width)
		return;
	uint32_t hash = 2166136261u;
	for (unsigned y = 1; y < 16; y++) {
		const uint8_t *line = frame->data[0] + (size_t)(raw_height * y / 16) * frame->linesize[0];
		for (unsigned x = 1; x < 32; x++)
			hash = (hash ^ line[raw_width * x / 32]) * 16777619u;
	}
	struct trace_row row = {.type = RAW};
	row.frame.cts = frame->timestamp;
	row.frame.game_hash = hash;
	enqueue(&row);
}

static void attach_raw(void)
{
	video_t *video = obs_get_video();
	if (!video || !video_output_active(video) || raw_attached)
		return;
	const struct video_output_info *info = video_output_get_info(video);
	if (!info || info->format != VIDEO_FORMAT_NV12)
		return;
	raw_width = info->width;
	raw_height = info->height;
	obs_add_raw_video_callback(NULL, raw_video, NULL);
	raw_attached = true;
	blog(LOG_INFO, "[R5.10 trace] existing raw NV12 %ux%u", raw_width, raw_height);
}

static void detach_output(void)
{
	if (raw_attached) {
		obs_remove_raw_video_callback(raw_video, NULL);
		raw_attached = false;
	}
	if (recording_output) {
		obs_output_remove_packet_callback(recording_output, packet_received, NULL);
		obs_output_release(recording_output);
		recording_output = NULL;
	}
}

static void recording_event(enum obs_frontend_event event, void *param)
{
	(void)param;
	if (event == OBS_FRONTEND_EVENT_RECORDING_STARTING || event == OBS_FRONTEND_EVENT_RECORDING_STARTED) {
		obs_output_t *current = obs_frontend_get_recording_output();
		if (current == recording_output && event == OBS_FRONTEND_EVENT_RECORDING_STARTED) {
			if (current)
				attach_raw();
			obs_output_release(current);
			return;
		}
		detach_output();
		if (event == OBS_FRONTEND_EVENT_RECORDING_STARTING || !recording_id)
			recording_id++;
		if (current) {
			recording_output = current;
			obs_output_add_packet_callback(current, packet_received, NULL);
			if (event == OBS_FRONTEND_EVENT_RECORDING_STARTED)
				attach_raw();
			blog(LOG_INFO, "[R5.10 trace] attached recording %u", recording_id);
		}
	} else if (event == OBS_FRONTEND_EVENT_RECORDING_STOPPED || event == OBS_FRONTEND_EVENT_EXIT) {
		detach_output();
	}
}

static const char *read_result(enum pacing_result result)
{
	switch (result) {
	case PACE_COPY: return "copy";
	case PACE_CLOCK_HOLD: return "clock_hold";
	case PACE_NO_NEW: return "no_new";
	case PACE_NO_PICK: return "no_pick";
	case PACE_BUSY: return "busy";
	case PACE_STALE: return "stale";
	case PACE_TIMEOUT: return "key_timeout";
	case PACE_SYNC_ERROR: return "sync_error";
	default: return "";
	}
}

/* Preserve the R5.10 and R5.15 column offsets. */
static void write_observation(FILE *file, const struct pacing_observation *o)
{
	if (!o || !o->early_ns) {
		fputs(",,,,,,,,,,,,,,\n", file);
		return;
	}
	fprintf(file, ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%s,%" PRIu64 ",%u,%" PRIu64 ",%u,%s,%" PRIu64 ",%u,,,\n",
		o->hook_ns, o->publish_ns, o->early_ns, read_result(o->early_result), o->retry_ns, o->retry_latest,
		o->final_poll_ns, o->final_latest, read_result(o->retry_result), o->acquired_ns, o->write_timeouts);
}

static void write_row(FILE *file, const struct trace_row *row)
{
	if (row->type == HOOK_EVENT) {
		const struct trace_hook *h = &row->hook;
		fprintf(file, "%s,%" PRIu64 ",%u,,%u", h->catchup ? "hook_catchup" : "hook_drop",
			h->cts, h->source, h->latest);
		/* Empty columns 5..24; hook_ns at 25. */
		fputs(",,,,,,,,,,,,,,,,,,,,,", file);
		fprintf(file, "%" PRIu64 ",,,,,,,,,,,%s,%" PRIu64 ",%u\n", h->ns, h->reason, h->gap_ns, h->lost);
	} else if (row->type == RAW) {
		fprintf(file, "raw,%" PRIu64 ",,,,,,,,,,,,,,,,,,,,,,,%08x", row->frame.cts, row->frame.game_hash);
		write_observation(file, NULL);
	} else if (row->type == PACKET) {
		const struct trace_packet *p = &row->packet;
		fprintf(file, "packet,%" PRIu64 ",,,,,,,,,,,,%u,%zu,%" PRId64 ",%" PRId64
			      ",%d,%d,%zu,%d,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",",
			p->cts, p->recording, p->track, p->pts, p->dts, p->num, p->den, p->size,
			p->keyframe, p->fer, p->ferc, p->pir);
		write_observation(file, NULL);
	} else {
		const struct trace_frame *f = &row->frame;
		fprintf(file, "%s,%" PRIu64 ",%u,%u,%u,%u,%" PRIu64 ",%u,%u,",
			row->type == FRAME ? "frame" : "miss", f->cts, f->source, f->frame, f->seq,
			f->early, f->present, f->clock_holds, f->read_timeouts);
		if (row->type == FRAME)
			fprintf(file, "%u,%u,%08x,%08x", f->game_motion, f->program_motion, f->game_hash, f->program_hash);
		else
			fputs(",,,", file);
		fputs(",,,,,,,,,,,,", file);
		write_observation(file, &f->read);
	}
}

static DWORD WINAPI write_trace(void *data)
{
	FILE *file = data;
	bool stopping;
	do {
		stopping = WaitForSingleObject(stop_event, 250) != WAIT_TIMEOUT;
		AcquireSRWLockExclusive(&trace_lock);
		struct trace_batch *batch = pending;
		pending = batch == &buffers[0] ? &buffers[1] : &buffers[0];
		ReleaseSRWLockExclusive(&trace_lock);
		if (!batch->count)
			continue;
		for (unsigned i = 0; i < batch->count; i++)
			write_row(file, &batch->rows[i]);
		batch->count = 0;
		if (fflush(file) != 0 || ferror(file)) {
			InterlockedExchange(&enabled, 0);
			blog(LOG_WARNING, "[R5.10 trace] CSV write failed");
			break;
		}
	} while (!stopping);
	fclose(file);
	return 0;
}

void pacing_trace_start(void)
{
	SYSTEMTIME now;
	GetLocalTime(&now);
	char name[96];
	snprintf(name, sizeof(name), "R510-%04u%02u%02u-%02u%02u%02u-%lu.csv", now.wYear, now.wMonth,
		 now.wDay, now.wHour, now.wMinute, now.wSecond, GetCurrentProcessId());
	char *path = obs_module_config_path(name);
	FILE *file = path ? os_fopen(path, "wbx") : NULL;
	if (file) {
		fputs("kind,cts_ns,source,frame,seq,early_seq,present_ns,clock_holds,read_timeouts,"
		      "game_motion,program_motion,game_hash,program_hash,recording,track,pts,dts,"
		      "tb_num,tb_den,bytes,keyframe,fer_ns,ferc_ns,pir_ns,raw_y_hash,"
		      "hook_ns,publish_ns,early_ns,early_result,retry_ns,retry_seq,final_poll_ns,final_seq,"
		      "retry_result,acquired_ns,write_timeouts,hook_reason,hook_gap_ns,hook_lost\n", file);
		stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
		if (stop_event)
			writer = CreateThread(NULL, 0, write_trace, file, 0, NULL);
		if (!writer) {
			fclose(file);
			if (stop_event)
				CloseHandle(stop_event);
			stop_event = NULL;
		}
	}
	if (writer) {
		InterlockedExchange(&enabled, 1);
		obs_frontend_add_event_callback(recording_event, NULL);
		registered = true;
		blog(LOG_INFO, "[R5.10 trace] CSV %s", path);
	} else {
		blog(LOG_WARNING, "[R5.10 trace] failed to start CSV");
	}
	bfree(path);
}

void pacing_trace_stop(void)
{
	if (registered) {
		obs_frontend_remove_event_callback(recording_event, NULL);
		registered = false;
	}
	detach_output();
	if (writer) {
		InterlockedExchange(&enabled, 0);
		SetEvent(stop_event);
		WaitForSingleObject(writer, INFINITE);
		CloseHandle(writer);
		CloseHandle(stop_event);
		writer = stop_event = NULL;
		blog(LOG_INFO, "[R5.10 trace] dropped rows=%ld", dropped);
	}
}
