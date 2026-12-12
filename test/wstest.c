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
// The transport's shutdown contract (ws.h): once fdr_ws_destroy() returns, no callback is running
// and none will start. The uplink frees itself right after destroying its socket, so a callback
// still in flight would be using freed memory.
//
// Against test/ws-flood.mjs (a server that never stops sending), each round connects, lets
// message callbacks run (each one lingers a few milliseconds, as a callback waiting for the
// uplink's lock does), destroys the socket and marks the owner dead at once. A callback that
// finds its owner dead, on entry or on its way out, broke the contract.
//   faders-wstest ws://127.0.0.1:18797 [rounds]
#include "../src/ws.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
static void pause_ms(unsigned ms) { Sleep(ms); }
#else
#include <unistd.h>
static void pause_ms(unsigned ms) { usleep(1000 * ms); }
#endif

struct owner {
	atomic_bool alive, opened, closed;
	atomic_int messages;
};

#ifdef __APPLE__
int test_outstanding_sockets(void);
static bool released(void)
{
	for (int i = 0; i < 500 && test_outstanding_sockets(); i++)
		pause_ms(10);
	int count = test_outstanding_sockets();
	printf("%s  %d socket allocations still retained after teardown\n", count ? "FAIL" : "PASS", count);
	return count == 0;
}
#else
static bool released(void) { return true; }
#endif

static atomic_int after_destroy; // callbacks that ran, or were still running, after destroy returned

static void touch(struct owner *o)
{
	if (!atomic_load(&o->alive))
		atomic_fetch_add(&after_destroy, 1);
}

static void on_open(void *param)
{
	touch(param);
	atomic_store(&((struct owner *)param)->opened, true);
}
static void on_text(void *param, const char *text)
{
	(void)text;
	struct owner *o = param;
	touch(o);
	atomic_fetch_add(&o->messages, 1);
	pause_ms(3);
	touch(o);
}
static void on_close(void *param, int http_status, const char *reason)
{
	if (getenv("WSTEST_DEBUG"))
		fprintf(stderr, "close: %d %s\n", http_status, reason);
	touch(param);
	atomic_store(&((struct owner *)param)->closed, true);
}

#ifdef _WIN32
static DWORD WINAPI fill_send_buffer(void *socket)
{
	static uint8_t data[512 * 1024];
	while (fdr_ws_send_binary(socket, data, sizeof(data))) {}
	return 0;
}
#endif

static int check_wait(const char *url, const fdr_ws_callbacks *cb, bool stall)
{
	static struct owner o;
	atomic_store(&o.alive, true);
	fdr_ws_t *ws = fdr_ws_connect(url, NULL, cb, &o);
	if (!ws)
		return 1;
	for (int i = 0; i < 500 && !atomic_load(&o.opened) && !atomic_load(&o.closed); i++)
		pause_ms(10);
	bool ok = atomic_load(&o.opened);
	if (ok && !stall) {
		// A silent peer sends nothing until we ask, well past the HTTP timeout.
		pause_ms(60000);
		ok = !atomic_load(&o.closed) && !atomic_load(&o.messages) && fdr_ws_send_text(ws, "ping");
		for (int i = 0; ok && i < 300 && !atomic_load(&o.messages); i++)
			pause_ms(10);
		ok = ok && atomic_load(&o.messages) == 1;
	}
#ifdef _WIN32
	HANDLE sender = NULL;
	if (ok && stall) {
		sender = CreateThread(NULL, 0, fill_send_buffer, ws, 0, NULL);
		ok = sender && WaitForSingleObject(sender, 750) == WAIT_TIMEOUT;
	}
	ULONGLONG start = GetTickCount64();
#endif
	fdr_ws_cancel(ws);
#ifdef _WIN32
	if (sender) {
		if (WaitForSingleObject(sender, 3000) != WAIT_OBJECT_0)
			return 1;
		CloseHandle(sender);
	}
#endif
	fdr_ws_destroy(ws);
	atomic_store(&o.alive, false);
#ifdef _WIN32
	ok = ok && GetTickCount64() - start < 3000;
#endif
	pause_ms(200);
	ok = released() && ok && !atomic_load(&after_destroy);
	printf("%s  %s\n", ok ? "PASS" : "FAIL", stall ? "cancel stalled send and receive" : "60 s idle, echo, cancel pending receive");
	return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: %s ws://host:port [rounds]\n", argv[0]);
		return 2;
	}
	int rounds = argc > 2 ? atoi(argv[2]) : 40;
	static const fdr_ws_callbacks cb = {on_open, on_text, on_close};
	if (argc > 2 && (!strcmp(argv[2], "idle") || !strcmp(argv[2], "stall")))
		return check_wait(argv[1], &cb, !strcmp(argv[2], "stall"));
	int received = 0, connected = 0;
	for (int r = 0; r < rounds; r++) {
		// Owners are never freed: a late callback is counted, not a crash.
		struct owner *o = calloc(1, sizeof(*o));
		atomic_store(&o->alive, true);
		fdr_ws_t *ws = fdr_ws_connect(argv[1], NULL, &cb, o);
		if (!ws) {
			fprintf(stderr, "connect failed\n");
			return 2;
		}
		for (int i = 0; i < 400 && atomic_load(&o->messages) < 3; i++)
			pause_ms(5);
		fdr_ws_send_text(ws, "ping");
		pause_ms((unsigned)(r % 7));
		if (r % 2)
			fdr_ws_cancel(ws); // land at different points of a callback
		fdr_ws_destroy(ws);
		atomic_store(&o->alive, false);
		if (atomic_load(&o->messages) > 0)
			connected++;
		received += atomic_load(&o->messages);
		pause_ms(20); // long enough for a callback that was in flight to finish
	}
	pause_ms(200);
	bool drained = released();
	int late = atomic_load(&after_destroy);
	bool ok = drained && late == 0 && connected == rounds;
	printf("%s  %d rounds, %d connected, %d messages, %d callback(s) ran after fdr_ws_destroy returned\n", ok ? "PASS" : "FAIL", rounds, connected, received, late);
	return ok ? 0 : 1;
}
