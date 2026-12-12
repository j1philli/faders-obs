/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of
 * the GNU General Public License as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "uplink.h"
#include "split.h"
#include "ws.h"
#include "logring.h"

#include <obs-module.h>
#include <util/platform.h>
#include <util/threading.h>
#include <util/bmem.h>
#include <util/dstr.h>
#include <opus/opus.h>
#include <pthread.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <limits.h>

#define SAMPLE_RATE 48000
#define FRAME_MS 20
#define FRAME_SAMPLES (SAMPLE_RATE * FRAME_MS / 1000) // 960
#define CHUNK_MS 500
#define FRAMES_PER_CHUNK (CHUNK_MS / FRAME_MS) // 25
// MAX_STEMS bounds the wire format and arrays; the mixer sets the actual count.
#define MAX_STEMS FDR_MAX_STEMS
#define FDR_MAX_TICK_FRAMES 1024 // AUDIO_OUTPUT_FRAMES: the mixer pushes one OBS audio tick at a time
// Every stem is stereo at the same bitrate, whatever it carries. Twitch serves ~160 kbps stereo
// AAC-LC; 128 kbps stereo Opus is at least as good, and is the default. The hub can raise it
// ({"type":"quality","kbps":N}) for channels whose plan includes more.
#define CHANNELS 2
#define OPUS_BITRATE 128000
#define MIN_BITRATE 64000
#define MAX_BITRATE 256000
#define MAX_PACKET 1500
#define BACKLOG_CHUNKS (60000 / CHUNK_MS)        // 60 s, replayed when a listener arrives
#define RING_SAMPLES (SAMPLE_RATE * 4 * CHANNELS) // 4 s per stem, interleaved; overflow drops the oldest audio
#define HEADER_BYTES 16
#define PROTOCOL_VERSION 1
#define PING_EVERY_NS 20000000000ULL    // heartbeat while connected
#define SILENCE_LIMIT_NS 60000000000ULL // nothing from the hub for this long: reconnect
// Stream-track check: silent means below -80 dBFS; "has sound" means above -60 dBFS.
#define STREAM_SOUND_PEAK 0.0001f
#define STEM_SOUND_PEAK 0.001f
#define STREAM_SILENT_NS 10000000000ULL
// A stem whose whole 500 ms chunk peaks below -60 dBFS is sent as "silent" (no Opus frames).
#define SILENT_STEM_PEAK 0.001f

struct ring {
	float buf[RING_SAMPLES];
	size_t head; // read position
	size_t len;
};

struct chunk {
	uint32_t seq;
	uint8_t *data;
	size_t len;
	uint32_t gen; // the stem layout it was encoded under
};

#define MAX_PENDING 8
struct pending_layout {
	int n, n_rest;
	char names[MAX_STEMS][FDR_STEM_NAME_MAX];
	char carriers[MAX_STEMS][FDR_STEM_NAME_MAX]; // current assignment names, independent of wire labels
	char ids[MAX_STEMS][8];
	enum fdr_platform platforms[MAX_STEMS];
	uint64_t from; // the first frame (pushed count) in this layout
	int map[MAX_STEMS]; // wire stem → this layout's stem carrying it, or -1 (silence)
};

struct fdr_uplink {
	char *server;
	char *key;

	pthread_mutex_t mu; // guards rings, ws state, status
	struct ring *rings[MAX_STEMS];
	// Every push writes every ring made so far (silence for a stem the layout doesn't have), so
	// they all hold the same stretch of time: a layout change never moves one stem against another,
	// or the stems against the chunks' clock (chunk N is played at N × 500 ms).
	int n_rings;
	uint64_t pushed;   // stereo frames pushed since the first layout (every ring alike)
	uint64_t consumed; // stereo frames the worker has taken out of them
	// The layouts the mixer switched to that the wire hasn't yet, each from the frame it starts at
	// (oldest first). The wire changes layout only between chunks: until then a new layout's audio
	// fills the chunk in progress using assignment names, platforms and roles.
	struct pending_layout pending[MAX_PENDING];
	int n_pending;
	int n_push, push_rest; // the newest layout: stems the mixer pushes, rest stems among them
	int n_stems; // stems on the wire (the chunk being encoded and the last list announced)
	char names[MAX_STEMS][FDR_STEM_NAME_MAX];
	char carriers[MAX_STEMS][FDR_STEM_NAME_MAX]; // current assignment names, independent of wire labels
	bool rest_last; // the last stem is "Everything else"
	// The split fader (PROTOCOL-SPLIT.md §2): each stem's platform, the split group's id, and how
	// many "Everything else" stems end the list (2 while split: Twitch's, then YouTube's).
	enum fdr_platform platforms[MAX_STEMS];
	char fader_ids[MAX_STEMS][8];
	int n_rest;

	OpusEncoder *enc[MAX_STEMS];
	int bitrate;      // what the encoders use (worker thread only)
	void (*update_available)(const char *version);
	int want_bitrate; // set from the hub's message (guarded by mu)
	int max_stems;    // from the hub's quality message; the mixer folds faders past it
	// The chunk being assembled: per stem, FRAMES_PER_CHUNK Opus packets.
	uint8_t packets[MAX_STEMS][FRAMES_PER_CHUNK][MAX_PACKET];
	int16_t packet_len[MAX_STEMS][FRAMES_PER_CHUNK];
	float chunk_peak[MAX_STEMS];
	int frames_in_chunk;
	bool chunk_failed;
	// Encoder worker scratch. Keep this off the thread stack and private to this uplink.
	float pcm[MAX_STEMS][FRAME_SAMPLES * CHANNELS];
	float in[MAX_STEMS][FRAME_SAMPLES * CHANNELS];
	uint32_t layout_gen; // bumped (locked) whenever the stem list changes; a chunk never mixes layouts
	uint32_t announced_gen; // the layout the hub was last told (valid while !stems_dirty)
	uint32_t chunk_gen;  // worker: the layout the chunk in progress was started with
	int chunk_stems;     // worker: stems in that layout

	uint32_t seq0; // stream clock: wall-clock based so a restarted OBS continues it
	uint32_t chunk_n;
	struct chunk backlog[BACKLOG_CHUNKS];
	int64_t last_sent_seq;
	uint32_t conn_gen; // bumped on every (re)connect and resume; stale flushes don't overwrite progress
	bool resume_pending; // listeners came back: the worker picks where to resume (resume_point)
	int64_t hub_last_seq; // the newest chunk the hub said it holds then (-1: none)
	bool stems_dirty;  // the hub must hear the stem list (connect, or the list changed)

	fdr_ws_t *ws;
	bool connected;
	int listeners;
	// Heartbeat: an idle connection (no listeners, nothing sent) can die silently behind a
	// NAT or proxy. The hub answers "ping" with "pong"; no reply for a while means reconnect.
	uint64_t last_rx_ns;
	uint64_t last_ping_ns;
	uint64_t next_connect_ns;
	uint64_t backoff_ns;

	uint64_t window_start_ns;
	size_t window_bytes;
	fdr_uplink_status status;

	// Stream-track check (fdr_uplink_watch_stream_track): the mixer taps the track and reports
	// its peak with every pushed tick. Times are os_gettime_ns.
	bool watching_stream;
	uint64_t watch_start_ns;
	uint64_t stream_heard_ns; // last time the streamed track had sound
	uint64_t stems_heard_ns;  // last time any Faders track had sound
	bool stream_status_dirty; // tell the hub (again): changed, or reconnected

	pthread_t thread;
	bool stopping;
	os_event_t *stop_event;
};

// "At least `ns` have passed since `since`". The audio and network threads stamp times after the
// worker took `now`, so a plain unsigned subtraction could wrap and read as "ages ago".
static inline bool elapsed(uint64_t now, uint64_t since, uint64_t ns)
{
	return now >= since && now - since >= ns;
}

static float peak_of(const float *s, size_t n)
{
	float peak = 0.0f;
	for (size_t i = 0; i < n; i++) {
		float v = s[i] < 0 ? -s[i] : s[i];
		if (v > peak)
			peak = v;
	}
	return peak;
}

// ── Audio thread: the mixer's stems go into per-stem rings ──────────────────────────────

// Copy at most two contiguous spans while holding the uplink lock. When full,
// keep the newest audio and advance the read position past overwritten samples.
static void ring_push(struct ring *r, const float *src, size_t n)
{
	if (!n)
		return;
	if (n >= RING_SAMPLES) {
		memcpy(r->buf, src + (n - RING_SAMPLES), sizeof(r->buf));
		r->head = 0;
		r->len = RING_SAMPLES;
		return;
	}
	size_t tail = (r->head + r->len) % RING_SAMPLES;
	size_t first = RING_SAMPLES - tail;
	if (first > n)
		first = n;
	memcpy(r->buf + tail, src, first * sizeof(float));
	if (first < n)
		memcpy(r->buf, src + first, (n - first) * sizeof(float));
	r->len += n;
	if (r->len > RING_SAMPLES) {
		r->head = (tail + n) % RING_SAMPLES;
		r->len = RING_SAMPLES;
	}
}

static void ring_pop(struct ring *r, float *dst, size_t n)
{
	if (!n)
		return;
	size_t first = RING_SAMPLES - r->head;
	if (first > n)
		first = n;
	memcpy(dst, r->buf + r->head, first * sizeof(float));
	if (first < n)
		memcpy(dst + first, r->buf, (n - first) * sizeof(float));
	r->head = (r->head + n) % RING_SAMPLES;
	r->len -= n;
}

// Locked. Which stem of `to` carries wire stem `s` (same role and name; the same platform, else
// Twitch's or YouTube's for an untagged one and back), or -1.
static int carrier(const struct fdr_uplink *u, int s, const struct pending_layout *to)
{
	int best = -1, best_score = 0;
	bool rest = s >= u->n_stems - u->n_rest;
	for (int j = 0; j < to->n; j++) {
		if ((j >= to->n - to->n_rest) != rest || astrcmpi(to->carriers[j], u->carriers[s]) != 0)
			continue;
		enum fdr_platform a = u->platforms[s], b = to->platforms[j];
		int score = a == b ? 3 : (a == FDR_PLATFORM_TWITCH || b == FDR_PLATFORM_TWITCH) && (a == FDR_PLATFORM_ALL || b == FDR_PLATFORM_ALL) ? 2 : (a == FDR_PLATFORM_ALL || b == FDR_PLATFORM_ALL) ? 1 : 0;
		if (score > best_score) {
			best = j;
			best_score = score;
		}
	}
	return best;
}

// Locked. Each pending layout's stems for the wire's.
static void map_pending(struct fdr_uplink *u)
{
	for (int p = 0; p < u->n_pending; p++)
		for (int s = 0; s < u->n_stems; s++)
			u->pending[p].map[s] = carrier(u, s, &u->pending[p]);
}

// The mixer hands over every stem for one tick at once, already aligned.
void fdr_uplink_push_tick(fdr_uplink_t *u, uint64_t ts, const float *const *stems, int n, size_t frames, float track_peak)
{
	UNUSED_PARAMETER(ts);
	if (!u)
		return;
	static float silence[FDR_MAX_TICK_FRAMES * CHANNELS];
	pthread_mutex_lock(&u->mu);
	if (u->n_push > 0 && n > 0 && frames <= FDR_MAX_TICK_FRAMES) {
		// Every tick goes in, so the stems keep time. A tick in a layout just replaced (the mixer
		// was changing) is put in as it is: its stems may be off for that tick, never its timing.
		size_t over = u->rings[0] && u->rings[0]->len + frames * CHANNELS > RING_SAMPLES ? u->rings[0]->len + frames * CHANNELS - RING_SAMPLES : 0;
		for (int s = 0; s < u->n_rings; s++)
			ring_push(u->rings[s], s < n ? stems[s] : silence, frames * CHANNELS);
		u->consumed += over / CHANNELS; // full rings drop their oldest audio (the worker is seconds behind)
		u->pushed += frames;
		if (u->watching_stream) {
			if (track_peak > STREAM_SOUND_PEAK)
				u->stream_heard_ns = os_gettime_ns();
			for (int s = 0; s < n && s < n - u->push_rest; s++)
				if (peak_of(stems[s], frames * CHANNELS) > STEM_SOUND_PEAK) {
					u->stems_heard_ns = os_gettime_ns();
					break;
				}
		}
	}
	pthread_mutex_unlock(&u->mu);
}

// Worker thread. Tells the hub about the streamed track's silence and the mixer's mismatch
// verdict whenever either changes (or the connection is new).
static void send_status(struct fdr_uplink *u, uint64_t now)
{
	pthread_mutex_lock(&u->mu);
	bool silent = u->watching_stream && elapsed(now, u->watch_start_ns, STREAM_SILENT_NS) &&
		      elapsed(now, u->stream_heard_ns, STREAM_SILENT_NS) && !elapsed(now, u->stems_heard_ns, STREAM_SILENT_NS);
	if (silent != u->status.stream_track_silent) {
		u->status.stream_track_silent = silent;
		u->stream_status_dirty = true;
		if (silent)
			fdr_log(LOG_WARNING, "Track %d, which OBS streams, is silent while the Faders layers have sound: viewers hear nothing and the extension can't sync. Tick Track %d for your sources in Edit → Advanced Audio Properties.", u->status.stream_track, u->status.stream_track);
		else
			fdr_log(LOG_INFO, "Track %d is no longer flagged as silent", u->status.stream_track);
	}
	bool send = u->stream_status_dirty && u->ws && u->connected && u->watching_stream;
	if (send)
		u->stream_status_dirty = false;
	struct dstr msg = {0};
	if (send)
		dstr_printf(&msg, "{\"type\":\"status\",\"streamAudio\":\"%s\",\"track\":%d", silent ? "silent" : "ok", u->status.stream_track);
	if (send && u->status.mix_mismatch[0]) {
		// The source's name, as the streamer typed it: a JSON string in valid UTF-8 (quotes and
		// backslashes escaped, controls dropped, and a character the copy cut short left out),
		// or the hub can't read the message at all.
		dstr_cat(&msg, ",\"mixMismatch\":\"");
		for (const char *c = u->status.mix_mismatch; *c;) {
			unsigned char b = (unsigned char)*c;
			size_t n = b < 0x80 ? 1 : (b & 0xe0) == 0xc0 ? 2 : (b & 0xf0) == 0xe0 ? 3 : (b & 0xf8) == 0xf0 ? 4 : 0;
			bool whole = n > 0;
			for (size_t i = 1; i < n && whole; i++)
				whole = ((unsigned char)c[i] & 0xc0) == 0x80;
			if (!whole) {
				c++;
				continue;
			}
			if (b == '"' || b == '\\')
				dstr_catf(&msg, "\\%c", b);
			else if (b >= 0x20)
				dstr_ncat(&msg, c, n);
			c += n;
		}
		dstr_cat(&msg, "\"");
	}
	if (send && u->status.split_track > 0) {
		char split[256];
		if (fdr_split_status_json(split, sizeof(split), u->status.split_track, u->status.split_warnings))
			dstr_cat(&msg, split);
	}
	if (send)
		dstr_cat(&msg, "}");
	pthread_mutex_unlock(&u->mu);
	if (send && !fdr_ws_send_text(u->ws, msg.array)) {
		pthread_mutex_lock(&u->mu);
		u->stream_status_dirty = true;
		pthread_mutex_unlock(&u->mu);
	}
	dstr_free(&msg);
}

// Worker thread. The stem list goes out on every (re)connect and whenever it changes, before
// any chunk with that layout (the hub forwards text in order).
static void send_stems(struct fdr_uplink *u)
{
	// The whole announcement is read under the lock, with the layout it describes: the mixer
	// can change the list at any moment, and a list that changed while this one was on its way
	// must still go out afterwards.
	pthread_mutex_lock(&u->mu);
	bool send = u->stems_dirty && u->ws && u->connected;
	int n = u->n_stems;
	uint32_t gen = u->layout_gen;
	struct fdr_stem_desc stems[MAX_STEMS];
	char names[MAX_STEMS][FDR_STEM_NAME_MAX], ids[MAX_STEMS][8];
	memcpy(names, u->names, sizeof(names));
	memcpy(ids, u->fader_ids, sizeof(ids));
	for (int s = 0; s < n; s++)
		stems[s] = (struct fdr_stem_desc){names[s], s >= n - u->n_rest, ids[s][0] ? ids[s] : NULL, u->platforms[s]};
	pthread_mutex_unlock(&u->mu);
	if (!send || n < 1)
		return;
	// Without a split this is exactly the message from before it (.protocol/fixtures/stems-off.json).
	char text[MAX_STEMS * (FDR_STEM_NAME_MAX * 2 + 96) + 64];
	struct dstr msg = {0};
	if (fdr_stems_json(text, sizeof(text), stems, n))
		dstr_copy(&msg, text);
	else
		return;
	bool ok = fdr_ws_send_text(u->ws, msg.array);
	dstr_free(&msg);
	if (ok) {
		pthread_mutex_lock(&u->mu);
		u->announced_gen = gen;
		if (u->layout_gen == gen)
			u->stems_dirty = false;
		pthread_mutex_unlock(&u->mu);
	}
}

// ── Network ─────────────────────────────────────────────────────────────────────────────

static void set_error(struct fdr_uplink *u, const char *msg)
{
	snprintf(u->status.last_error, sizeof(u->status.last_error), "%s", msg);
}

static void on_open(void *param)
{
	struct fdr_uplink *u = param;
	pthread_mutex_lock(&u->mu);
	u->connected = true;
	u->backoff_ns = 0;
	u->last_rx_ns = os_gettime_ns();
	u->last_ping_ns = u->last_rx_ns;
	u->last_sent_seq = -1; // the hub may have restarted: offer everything we still hold
	u->resume_pending = false;
	u->conn_gen++;
	u->status.last_error[0] = 0;
	u->status.failure[0] = 0;
	u->status.rejected_status = 0;
	u->status.ever_connected = true;
	u->status.layout_rejected = false;
	u->stream_status_dirty = true; // a (re)connected hub hasn't heard it
	u->stems_dirty = true;
	pthread_mutex_unlock(&u->mu);
	fdr_log(LOG_INFO, "connected to %s", u->server);
}

static void on_text(void *param, const char *text)
{
	struct fdr_uplink *u = param;
	pthread_mutex_lock(&u->mu);
	u->last_rx_ns = os_gettime_ns();
	pthread_mutex_unlock(&u->mu);
	if (!strcmp(text, "pong"))
		return;
	// The hub sends {"type":"listeners","n":N}, {"type":"update","latest":"X.Y.Z"},
	// {"type":"quality","kbps":N,"maxStems":M,"splitMaxFaders":S} and {"type":"hello","channel":…,"plan":…,
	// "limit":N,"twitch":bool,"youtube":bool}. Parsed as JSON so a value is never mistaken for a key.
	obs_data_t *message = obs_data_create_from_json(text);
	if (!message)
		return;
	const char *type = obs_data_get_string(message, "type");
	if (!strcmp(type, "update")) {
		const char *latest = obs_data_get_string(message, "latest");
		size_t n = strspn(latest, "0123456789.");
		if (n > 0 && n == strlen(latest) && n < 24) {
			fdr_log(LOG_INFO, "update available: %s (this is %s)", latest, FDR_VERSION_STR);
			if (u->update_available)
				u->update_available(latest);
		}
	} else if (!strcmp(type, "stems-result")) {
		pthread_mutex_lock(&u->mu);
		u->status.layout_rejected = !obs_data_get_bool(message, "accepted");
		pthread_mutex_unlock(&u->mu);
	} else if (!strcmp(type, "quality")) {
		long long kbps = obs_data_get_int(message, "kbps");
		long long m = obs_data_get_int(message, "maxStems");
		pthread_mutex_lock(&u->mu);
		if (kbps >= MIN_BITRATE / 1000 && kbps <= MAX_BITRATE / 1000)
			u->want_bitrate = (int)kbps * 1000;
		if (m > 0) {
			u->max_stems = m > MAX_STEMS ? MAX_STEMS : (int)m;
			u->status.max_stems = u->max_stems;
		}
		// The most faders with which a split fader is allowed at this quality (absent: no limit).
		if (obs_data_has_user_value(message, "splitMaxFaders")) {
			long long s = obs_data_get_int(message, "splitMaxFaders");
			u->status.split_max_faders = s > 0 ? (s > MAX_STEMS ? MAX_STEMS : (int)s) : -1;
		} else {
			u->status.split_max_faders = 0;
		}
		pthread_mutex_unlock(&u->mu);
	} else if (!strcmp(type, "hello")) {
		bool twitch = obs_data_get_bool(message, "twitch"), youtube = obs_data_get_bool(message, "youtube");
		long long limit = obs_data_get_int(message, "limit");
		pthread_mutex_lock(&u->mu);
		snprintf(u->status.channel, sizeof(u->status.channel), "%s", obs_data_get_string(message, "channel"));
		snprintf(u->status.plan, sizeof(u->status.plan), "%s", obs_data_get_string(message, "plan"));
		snprintf(u->status.platforms, sizeof(u->status.platforms), "%s", twitch && youtube ? "twitch,youtube" : twitch ? "twitch" : youtube ? "youtube" : "");
		u->status.listener_limit = limit > 0 && limit <= INT_MAX ? (int)limit : 0;
		pthread_mutex_unlock(&u->mu);
	} else if (!strcmp(type, "listeners")) {
		long long n = obs_data_get_int(message, "n");
		// The newest chunk the hub holds (-1 or absent: none).
		long long held = obs_data_has_user_value(message, "lastSeq") ? obs_data_get_int(message, "lastSeq") : -1;
		if (n >= 0 && n <= INT_MAX) {
			int listeners = (int)n;
			pthread_mutex_lock(&u->mu);
			if ((u->listeners == 0) != (listeners == 0))
				fdr_log(LOG_INFO, "%d listener(s): %s uplink", listeners, listeners ? "resuming" : "pausing");
			if (u->listeners == 0 && listeners > 0) {
				// Send what the hub doesn't hold. While we were paused the hub object may have
				// hibernated and lost its 60 s ring: then it gets our whole backlog again, as on
				// connect, or a viewer arriving 10–30 s after the last one left gets too little
				// history for auto-sync to find a YouTube stream's delay. Otherwise only the
				// pause's chunks: re-sending the rest would hold up the live audio behind them.
				u->hub_last_seq = held < 0 || held > UINT32_MAX ? -1 : held;
				u->resume_pending = true;
				u->conn_gen++;
			}
			u->listeners = listeners;
			pthread_mutex_unlock(&u->mu);
		}
	}
	obs_data_release(message);
}

static void on_close(void *param, int http_status, const char *reason)
{
	struct fdr_uplink *u = param;
	pthread_mutex_lock(&u->mu);
	u->connected = false;
	u->listeners = 0;
	set_error(u, reason);
	snprintf(u->status.failure, sizeof(u->status.failure), "%s", reason);
	u->status.rejected_status = http_status;
	pthread_mutex_unlock(&u->mu);
	fdr_log(LOG_WARNING, "disconnected: %s", reason);
}

// Worker thread. Where to resume sending after a pause: after the newest chunk the hub holds, if
// that is one we made; otherwise (it holds none, or one from another stream clock) from the
// oldest we hold, as on connect.
static int64_t resume_point(const struct fdr_uplink *u, int64_t hub_last)
{
	if (hub_last < 0 || u->chunk_n == 0)
		return -1;
	int64_t newest = u->backlog[(u->chunk_n - 1) % BACKLOG_CHUNKS].seq;
	return hub_last <= newest ? hub_last : -1;
}

// Worker thread only. Sends backlog chunks the hub hasn't seen, if anyone is listening.
static void flush(struct fdr_uplink *u)
{
	pthread_mutex_lock(&u->mu);
	if (u->resume_pending) {
		u->resume_pending = false;
		u->last_sent_seq = resume_point(u, u->hub_last_seq);
	}
	bool can_send = u->ws && u->connected && u->listeners > 0 && !u->stems_dirty;
	int64_t last_sent = u->last_sent_seq; // on_open resets it from the network thread
	uint32_t gen = u->conn_gen;
	uint32_t layout = u->announced_gen;
	pthread_mutex_unlock(&u->mu);
	if (!can_send)
		return;
	unsigned long long sent = 0;
	// Oldest → newest.
	for (uint32_t i = 0; i < BACKLOG_CHUNKS; i++) {
		struct chunk *c = &u->backlog[(u->chunk_n + i) % BACKLOG_CHUNKS];
		if (!c->data || (int64_t)c->seq <= last_sent)
			continue;
		// Audio encoded under an earlier stem list would be played under the one just announced
		// (other names, other levels): it is never sent.
		if (c->gen != layout)
			continue;
		if (!fdr_ws_send_binary(u->ws, c->data, c->len))
			break; // not open / backed up: retry next tick
		last_sent = c->seq;
		u->window_bytes += c->len;
		sent++;
	}
	pthread_mutex_lock(&u->mu);
	u->status.chunks_sent += sent; // read by fdr_uplink_get_status on another thread
	if (u->conn_gen == gen)
		u->last_sent_seq = last_sent;
	pthread_mutex_unlock(&u->mu);
}

static void maintain_connection(struct fdr_uplink *u, uint64_t now)
{
	pthread_mutex_lock(&u->mu);
	// Once stopping is set, the stopping thread owns the published socket.
	// Do not detach or destroy it while that thread cancels blocking I/O.
	if (u->stopping) {
		pthread_mutex_unlock(&u->mu);
		return;
	}
	bool open = u->ws && u->connected;
	bool ping_due = open && elapsed(now, u->last_ping_ns, PING_EVERY_NS);
	if (open && elapsed(now, u->last_rx_ns, SILENCE_LIMIT_NS)) {
		u->connected = false;
		u->listeners = 0;
		set_error(u, "no response from the server");
		snprintf(u->status.failure, sizeof(u->status.failure), "no response from the server");
		u->status.rejected_status = 0;
		fdr_log(LOG_WARNING, "no response from the server; reconnecting");
		open = ping_due = false;
	}
	if (ping_due)
		u->last_ping_ns = now;
	fdr_ws_t *dead = !u->connected && u->status.last_error[0] ? u->ws : NULL;
	if (dead)
		u->ws = NULL;
	// A key the hub doesn't know won't start working by itself: retry rarely (a new key restarts
	// the uplink straight away), in case the refusal was the hub's mistake.
	bool refused = u->status.rejected_status == 401 || u->status.rejected_status == 403;
	pthread_mutex_unlock(&u->mu);
	if (ping_due)
		fdr_ws_send_text(u->ws, "ping");
	if (dead) {
		fdr_ws_destroy(dead);
		// Back off 1 s → 30 s so a wrong key doesn't hammer the hub.
		u->backoff_ns = u->backoff_ns ? (u->backoff_ns * 2 > 30000000000ULL ? 30000000000ULL : u->backoff_ns * 2) : 1000000000ULL;
		u->next_connect_ns = now + (refused ? 300000000000ULL : u->backoff_ns);
	}
	if (!u->ws && now >= u->next_connect_ns) {
		static const fdr_ws_callbacks cb = {on_open, on_text, on_close};
		pthread_mutex_lock(&u->mu);
		u->status.last_error[0] = 0;
		pthread_mutex_unlock(&u->mu);
		fdr_ws_t *ws = fdr_ws_connect(u->server, u->key, &cb, u);
		pthread_mutex_lock(&u->mu);
		u->ws = ws;
		bool stopping = u->stopping;
		pthread_mutex_unlock(&u->mu);
		if (stopping)
			fdr_ws_cancel(ws);
		if (!u->ws) {
			pthread_mutex_lock(&u->mu);
			set_error(u, "could not start connection; check the server URL");
			snprintf(u->status.failure, sizeof(u->status.failure), "could not start connection; check the server URL");
			pthread_mutex_unlock(&u->mu);
			u->next_connect_ns = now + 5000000000ULL;
		}
	}
}

// ── Encoding ────────────────────────────────────────────────────────────────────────────

static void write_u16(uint8_t *p, uint16_t v) { p[0] = v & 0xff; p[1] = v >> 8; }
static void write_u32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xff; }
static void write_f64(uint8_t *p, double v) { memcpy(p, &v, 8); } // little-endian hosts only (arm64/x86)

static void finish_chunk(struct fdr_uplink *u)
{
	int n_stems = u->chunk_stems;
	size_t size = HEADER_BYTES;
	for (int s = 0; s < n_stems; s++) {
		size += 3;
		if (u->chunk_peak[s] < SILENT_STEM_PEAK)
			continue; // silent stem: no frames
		for (int f = 0; f < FRAMES_PER_CHUNK; f++)
			size += 2 + u->packet_len[s][f];
	}
	uint8_t *out = bmalloc(size);
	uint32_t seq = u->seq0 + u->chunk_n;
	out[0] = PROTOCOL_VERSION;
	out[1] = (uint8_t)n_stems;
	write_u32(out + 2, seq);
	write_f64(out + 6, (double)seq * CHUNK_MS);
	write_u16(out + 14, FRAME_MS);
	size_t off = HEADER_BYTES;
	for (int s = 0; s < n_stems; s++) {
		out[off] = (uint8_t)s;
		bool silent = u->chunk_peak[s] < SILENT_STEM_PEAK;
		write_u16(out + off + 1, silent ? 0 : FRAMES_PER_CHUNK);
		off += 3;
		if (silent)
			continue;
		for (int f = 0; f < FRAMES_PER_CHUNK; f++) {
			write_u16(out + off, (uint16_t)u->packet_len[s][f]);
			memcpy(out + off + 2, u->packets[s][f], u->packet_len[s][f]);
			off += 2 + u->packet_len[s][f];
		}
	}
	struct chunk *slot = &u->backlog[u->chunk_n % BACKLOG_CHUNKS];
	bfree(slot->data);
	*slot = (struct chunk){seq, out, size, u->chunk_gen};
	u->chunk_n++;
	u->frames_in_chunk = 0;
	memset(u->chunk_peak, 0, sizeof(u->chunk_peak));
}

// Locked, worker, between chunks: the layout of the audio at the next frame becomes the wire's
// (announced before the first chunk in it). True if it changed.
static bool switch_layout(struct fdr_uplink *u)
{
	int take = -1;
	for (int p = 0; p < u->n_pending; p++)
		if (u->pending[p].from <= u->consumed)
			take = p;
	if (take < 0)
		return false;
	const struct pending_layout *l = &u->pending[take];
	// The wire's own layout again (a change undone within one chunk): nothing to announce.
	bool same = l->n == u->n_stems && l->n_rest == u->n_rest;
	for (int s = 0; s < l->n && same; s++)
		same = !strcmp(l->names[s], u->names[s]) && !strcmp(l->ids[s], u->fader_ids[s]) && l->platforms[s] == u->platforms[s];
	if (same) {
		memmove(u->pending, u->pending + take + 1, sizeof(u->pending[0]) * (size_t)(u->n_pending - take - 1));
		u->n_pending -= take + 1;
		map_pending(u);
		return false;
	}
	u->n_stems = l->n;
	u->n_rest = l->n_rest;
	u->rest_last = l->n_rest > 0;
	for (int s = 0; s < l->n; s++) {
		memcpy(u->names[s], l->names[s], sizeof(u->names[s]));
		memcpy(u->carriers[s], l->carriers[s], sizeof(u->carriers[s]));
		memcpy(u->fader_ids[s], l->ids[s], sizeof(u->fader_ids[s]));
		u->platforms[s] = l->platforms[s];
	}
	u->status.stems = l->n;
	u->status.split = false;
	for (int s = 0; s < l->n; s++)
		u->status.split = u->status.split || l->ids[s][0];
	memmove(u->pending, u->pending + take + 1, sizeof(u->pending[0]) * (size_t)(u->n_pending - take - 1));
	u->n_pending -= take + 1;
	map_pending(u);
	u->layout_gen++;
	u->stems_dirty = true;
	return true;
}

static OpusEncoder *make_encoder(int bitrate)
{
	int err;
	OpusEncoder *e = opus_encoder_create(SAMPLE_RATE, CHANNELS, OPUS_APPLICATION_AUDIO, &err);
	if (!e)
		return NULL;
	if (err != OPUS_OK || opus_encoder_ctl(e, OPUS_SET_BITRATE(bitrate)) != OPUS_OK ||
	    opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(8)) != OPUS_OK) {
		opus_encoder_destroy(e);
		return NULL;
	}
	return e;
}

static void encoder_failure(struct fdr_uplink *u)
{
	pthread_mutex_lock(&u->mu);
	bool first = !u->status.encoder_failed;
	u->status.encoder_failed = true;
	pthread_mutex_unlock(&u->mu);
	if (first)
		fdr_log(LOG_ERROR, "Opus encoding failed; substituting one silent frame");
	u->chunk_failed = true;
}

// Encode every complete 20 ms frame that all stems have.
static void encode_ready(struct fdr_uplink *u)
{
	float (*pcm)[FRAME_SAMPLES * CHANNELS] = u->pcm;
	float (*in)[FRAME_SAMPLES * CHANNELS] = u->in;
	pthread_mutex_lock(&u->mu);
	int want = u->want_bitrate;
	pthread_mutex_unlock(&u->mu);
	if (want != u->bitrate) {
		for (int s = 0; s < MAX_STEMS; s++)
			if (u->enc[s] && opus_encoder_ctl(u->enc[s], OPUS_SET_BITRATE(want)) != OPUS_OK) {
				opus_encoder_destroy(u->enc[s]);
				u->enc[s] = NULL;
			}
		fdr_log(LOG_INFO, "audio quality: %d kbps per layer", want / 1000);
		u->bitrate = want;
	}
	for (;;) {
		pthread_mutex_lock(&u->mu);
		if (u->frames_in_chunk == 0) {
			bool due = false;
			for (int p = 0; p < u->n_pending; p++)
				due = due || u->pending[p].from <= u->consumed;
			if (due && u->n_stems > 0 && !u->stems_dirty) {
				// The chunks already made go out under the list they were made with first.
				pthread_mutex_unlock(&u->mu);
				flush(u);
				pthread_mutex_lock(&u->mu);
			}
			switch_layout(u);
		}
		int n_stems = u->n_stems;
		uint32_t gen = u->layout_gen;
		bool ready = n_stems > 0 && u->n_rings > 0 && u->rings[0]->len >= FRAME_SAMPLES * CHANNELS;
		if (ready) {
			for (int s = 0; s < u->n_rings; s++)
				ring_pop(u->rings[s], in[s], FRAME_SAMPLES * CHANNELS);
			// Each wire stem from the layout its audio was pushed in: frame by frame segments.
			uint64_t at = u->consumed;
			for (int i = 0; i < FRAME_SAMPLES;) {
				int seg = -1;
				uint64_t until = UINT64_MAX;
				for (int p = 0; p < u->n_pending; p++) {
					if (u->pending[p].from <= at + (uint64_t)i)
						seg = p;
					else if (u->pending[p].from < until)
						until = u->pending[p].from;
				}
				int end = until - at < (uint64_t)FRAME_SAMPLES ? (int)(until - at) : FRAME_SAMPLES;
				for (int s = 0; s < n_stems; s++) {
					int src = seg < 0 ? s : u->pending[seg].map[s];
					if (src >= 0 && src < u->n_rings)
						memcpy(pcm[s] + i * CHANNELS, in[src] + i * CHANNELS, sizeof(float) * (size_t)(end - i) * CHANNELS);
					else
						memset(pcm[s] + i * CHANNELS, 0, sizeof(float) * (size_t)(end - i) * CHANNELS);
				}
				i = end;
			}
			u->consumed += FRAME_SAMPLES;
		}
		pthread_mutex_unlock(&u->mu);
		if (!ready)
			return;
		if (u->chunk_gen != gen) {
			// A chunk has one layout; layouts change only between chunks (switch_layout).
			u->chunk_gen = gen;
			u->chunk_stems = n_stems;
			u->frames_in_chunk = 0;
			memset(u->chunk_peak, 0, sizeof(u->chunk_peak));
		}
		int f = u->frames_in_chunk;
		for (int s = 0; s < n_stems; s++) {
			if (!u->enc[s])
				u->enc[s] = make_encoder(u->bitrate);
			float peak = peak_of(pcm[s], FRAME_SAMPLES * CHANNELS);
			if (peak > u->chunk_peak[s])
				u->chunk_peak[s] = peak;
			int n = u->enc[s] ? opus_encode_float(u->enc[s], pcm[s], FRAME_SAMPLES, u->packets[s][f], MAX_PACKET) : -1;
			if (n <= 0) {
				if (u->enc[s])
					opus_encoder_destroy(u->enc[s]);
				u->enc[s] = NULL;
				encoder_failure(u);
				// The input is consumed. Preserve every other stem and the sample clock.
				static const uint8_t silence[] = {0xfc, 0xff, 0xfe}; // 20 ms stereo Opus
				memcpy(u->packets[s][f], silence, sizeof(silence));
				n = sizeof(silence);
			}
			u->packet_len[s][f] = (int16_t)n;
		}
		if (++u->frames_in_chunk == FRAMES_PER_CHUNK) {
			pthread_mutex_lock(&u->mu);
			u->status.encoder_failed = u->chunk_failed;
			u->chunk_failed = false;
			pthread_mutex_unlock(&u->mu);
			finish_chunk(u);
		}
	}
}

static void *worker(void *param)
{
	struct fdr_uplink *u = param;
	os_set_thread_name("faders-uplink");
	while (os_event_timedwait(u->stop_event, 10) == ETIMEDOUT) {
		uint64_t now = os_gettime_ns();
		encode_ready(u);
		maintain_connection(u, now);
		send_stems(u);
		send_status(u, now);
		flush(u);
		if (now - u->window_start_ns >= 5000000000ULL) {
			pthread_mutex_lock(&u->mu);
			u->status.uplink_kbps = (int)(u->window_bytes * 8 * 1000000ULL / (now - u->window_start_ns));
			pthread_mutex_unlock(&u->mu);
			u->window_bytes = 0;
			u->window_start_ns = now;
		}
	}
	return NULL;
}

// ── Lifecycle ───────────────────────────────────────────────────────────────────────────

fdr_uplink_t *fdr_uplink_start(const fdr_uplink_config *cfg)
{
	if (!cfg->server || !*cfg->server || !cfg->key || !*cfg->key)
		return NULL;
	struct fdr_uplink *u = bzalloc(sizeof(*u));
	u->server = bstrdup(cfg->server);
	u->key = bstrdup(cfg->key);
	u->update_available = cfg->update_available;
	u->last_sent_seq = -1;
	u->seq0 = (uint32_t)((uint64_t)time(NULL) * 1000 / CHUNK_MS);
	u->window_start_ns = os_gettime_ns();
	if (pthread_mutex_init(&u->mu, NULL))
		goto failed;
	if (os_event_init(&u->stop_event, OS_EVENT_TYPE_MANUAL))
		goto failed_event;

	u->bitrate = u->want_bitrate = OPUS_BITRATE;
	u->max_stems = MAX_STEMS;
	u->chunk_gen = UINT32_MAX; // the first frame adopts the current layout
	u->n_stems = 0;            // stems arrive with fdr_uplink_set_stems; nothing is encoded before that
	u->status.running = true;
	if (pthread_create(&u->thread, NULL, worker, u)) {
		os_event_destroy(u->stop_event);
		goto failed_event;
	}
	fdr_log(LOG_INFO, "uplink started → %s", u->server);
	return u;
failed_event:
	pthread_mutex_destroy(&u->mu);
failed:
	fdr_log(LOG_ERROR, "could not start uplink worker");
	bfree(u->server);
	bfree(u->key);
	bfree(u);
	return NULL;
}

void fdr_uplink_set_stems(fdr_uplink_t *u, const char *const *names, int n, bool rest)
{
	struct fdr_stem_desc stems[MAX_STEMS];
	if (n > MAX_STEMS)
		n = MAX_STEMS;
	for (int s = 0; s < n; s++)
		stems[s] = (struct fdr_stem_desc){names[s], rest && s == n - 1, NULL, FDR_PLATFORM_ALL};
	fdr_uplink_set_layout(u, stems, n);
}

// Update the lookup keys of buffered layouts together. This also handles a second
// rename or a reorder before the first change has made it onto the wire.
void fdr_uplink_rename(fdr_uplink_t *u, const char *from, const char *to)
{
	if (!u)
		return;
	pthread_mutex_lock(&u->mu);
	for (int p = -1; p < u->n_pending; p++) {
		struct pending_layout *l = p < 0 ? NULL : &u->pending[p];
		char (*keys)[FDR_STEM_NAME_MAX] = l ? l->carriers : u->carriers;
		int n = l ? l->n - l->n_rest : u->n_stems - u->n_rest;
		for (int i = 0; i < n; i++)
			if (!astrcmpi(keys[i], from))
				snprintf(keys[i], FDR_STEM_NAME_MAX, "%s", to);
	}
	map_pending(u);
	pthread_mutex_unlock(&u->mu);
}

void fdr_uplink_set_layout(fdr_uplink_t *u, const struct fdr_stem_desc *stems, int n)
{
	if (!u)
		return;
	if (n < 1)
		n = 1;
	if (n > MAX_STEMS)
		n = MAX_STEMS;
	// "Everything else" stems end the list: one, or two while split.
	int n_rest = 0;
	while (n_rest < n && stems[n - 1 - n_rest].rest)
		n_rest++;
	bool rest = n_rest > 0;
	bool split = false;
	for (int i = 0; i < n; i++)
		split = split || (stems[i].fader && *stems[i].fader);
	// Ring count grows monotonically. Allocate outside the audio lock, then publish
	// under the lock. Only the encoder worker touches Opus or its current bitrate.
	struct ring *new_rings[MAX_STEMS] = {0};
	pthread_mutex_lock(&u->mu);
	int have_rings = u->n_rings;
	pthread_mutex_unlock(&u->mu);
	for (int s = have_rings; s < n; s++)
		new_rings[s] = bzalloc(sizeof(struct ring));
	pthread_mutex_lock(&u->mu);
	struct pending_layout next = {.n = n, .n_rest = n_rest, .from = u->pushed};
	for (int s = 0; s < n; s++) {
		snprintf(next.names[s], sizeof(next.names[s]), "%s", stems[s].name ? stems[s].name : "");
		snprintf(next.ids[s], sizeof(next.ids[s]), "%s", stems[s].fader ? stems[s].fader : "");
		memcpy(next.carriers[s], next.names[s], sizeof(next.names[s]));
		next.platforms[s] = stems[s].platform;
	}
	// The same list again (any settings change re-applies it) changes nothing.
	bool changed;
	if (u->n_pending) {
		const struct pending_layout *last = &u->pending[u->n_pending - 1];
		changed = last->n != n || last->n_rest != n_rest || memcmp(last->names, next.names, sizeof(next.names)) || memcmp(last->ids, next.ids, sizeof(next.ids)) ||
			  memcmp(last->platforms, next.platforms, sizeof(next.platforms));
	} else {
		changed = u->n_stems != n || u->n_rest != n_rest;
		for (int s = 0; s < n && !changed; s++)
			changed = strcmp(u->names[s], next.names[s]) || strcmp(u->fader_ids[s], next.ids[s]) || u->platforms[s] != next.platforms[s];
	}
	if (changed) {
		for (int s = 0; s < n; s++) {
			if (new_rings[s] && !u->rings[s]) {
				// A new ring starts with as much silence as the others hold, so it keeps their time.
				static const float zero[1024] = {0};
				size_t have = u->n_rings && u->rings[0] ? u->rings[0]->len : 0;
				for (size_t done = 0; done < have; done += 1024)
					ring_push(new_rings[s], zero, have - done < 1024 ? have - done : 1024);
				u->rings[s] = new_rings[s];
				new_rings[s] = NULL;
			}
		}
		if (n > u->n_rings)
			u->n_rings = n;
		// Two changes with no audio between them: only the second one ever plays.
		if (u->n_pending && u->pending[u->n_pending - 1].from == u->pushed)
			u->n_pending--;
		if (u->n_pending == MAX_PENDING)
			u->n_pending--; // (eight changes within one chunk) the newest replaces the last
		u->pending[u->n_pending++] = next;
		map_pending(u);
		u->n_push = n;
		u->push_rest = n_rest;
	}
	pthread_mutex_unlock(&u->mu);
	for (int s = 0; s < MAX_STEMS; s++) {
		if (new_rings[s])
			bfree(new_rings[s]);
	}
	if (changed)
		fdr_log(LOG_INFO, "stems: %d layer(s)%s%s", n, rest ? " incl. Everything else" : "", split ? ", one fader split per platform" : "");
}

void fdr_uplink_set_split_status(fdr_uplink_t *u, int youtube_track, unsigned warnings)
{
	if (!u)
		return;
	pthread_mutex_lock(&u->mu);
	if (youtube_track < 0 || youtube_track > 6)
		youtube_track = 0;
	if (!youtube_track)
		warnings = 0;
	if (u->status.split_track != youtube_track || u->status.split_warnings != warnings) {
		u->status.split_track = youtube_track;
		u->status.split_warnings = warnings;
		u->stream_status_dirty = true;
	}
	pthread_mutex_unlock(&u->mu);
}

void fdr_uplink_set_mismatch(fdr_uplink_t *u, const char *source_name)
{
	if (!u)
		return;
	pthread_mutex_lock(&u->mu);
	const char *now = source_name ? source_name : "";
	if (strcmp(u->status.mix_mismatch, now) != 0) {
		snprintf(u->status.mix_mismatch, sizeof(u->status.mix_mismatch), "%s", now);
		u->stream_status_dirty = true;
	}
	pthread_mutex_unlock(&u->mu);
}

void fdr_uplink_set_duplicate(fdr_uplink_t *u, const char *source_name)
{
	if (!u)
		return;
	pthread_mutex_lock(&u->mu);
	snprintf(u->status.mix_duplicate, sizeof(u->status.mix_duplicate), "%s", source_name ? source_name : "");
	pthread_mutex_unlock(&u->mu);
}

int fdr_uplink_max_stems(fdr_uplink_t *u)
{
	if (!u)
		return MAX_STEMS;
	pthread_mutex_lock(&u->mu);
	int m = u->max_stems;
	pthread_mutex_unlock(&u->mu);
	return m;
}

void fdr_uplink_stop(fdr_uplink_t *u)
{
	if (!u)
		return;
	fdr_uplink_watch_stream_track(u, 0);
	os_event_signal(u->stop_event);
	pthread_mutex_lock(&u->mu);
	u->stopping = true;
	fdr_ws_t *ws = u->ws;
	pthread_mutex_unlock(&u->mu);
	fdr_ws_cancel(ws);
	pthread_join(u->thread, NULL);
	fdr_ws_destroy(u->ws);
	for (int s = 0; s < MAX_STEMS; s++) {
		if (u->enc[s])
			opus_encoder_destroy(u->enc[s]);
		bfree(u->rings[s]);
	}
	for (int i = 0; i < BACKLOG_CHUNKS; i++)
		bfree(u->backlog[i].data);
	os_event_destroy(u->stop_event);
	pthread_mutex_destroy(&u->mu);
	bfree(u->server);
	bfree(u->key);
	bfree(u);
	fdr_log(LOG_INFO, "uplink stopped");
}

void fdr_uplink_get_status(fdr_uplink_t *u, fdr_uplink_status *out)
{
	if (!u) {
		memset(out, 0, sizeof(*out));
		return;
	}
	pthread_mutex_lock(&u->mu);
	*out = u->status;
	out->connected = u->connected;
	out->listeners = u->listeners;
	out->stems = u->n_stems;
	pthread_mutex_unlock(&u->mu);
}

void fdr_uplink_watch_stream_track(fdr_uplink_t *u, int track)
{
	if (!u)
		return;
	if (u->watching_stream) {
		pthread_mutex_lock(&u->mu);
		u->watching_stream = false;
		u->status.stream_track = 0;
		u->status.stream_track_silent = false;
		u->status.mix_mismatch[0] = 0;
		u->status.mix_duplicate[0] = 0;
		pthread_mutex_unlock(&u->mu);
	}
	if (track < 1 || track > 6)
		return;
	uint64_t now = os_gettime_ns();
	pthread_mutex_lock(&u->mu);
	u->watching_stream = true;
	u->watch_start_ns = now;
	u->stream_heard_ns = now;
	u->stems_heard_ns = 0;
	u->status.stream_track = track;
	u->stream_status_dirty = true;
	pthread_mutex_unlock(&u->mu);
	fdr_log(LOG_INFO, "streamed track is Track %d: silence check on, Everything else measured against it", track);
}
