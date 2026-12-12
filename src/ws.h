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
// Minimal WebSocket client used by the uplink. One implementation per platform:
// ws-apple.m (NSURLSessionWebSocketTask) and ws-win.c (WinHTTP).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fdr_ws fdr_ws_t;

typedef struct fdr_ws_callbacks {
	void (*on_open)(void *param);
	void (*on_text)(void *param, const char *text);
	// Called once when the connection fails or closes. `reason` is human-readable (for the log);
	// `http_status` is the handshake's HTTP status when the server refused the upgrade (401 for a
	// key it doesn't know), else 0.
	void (*on_close)(void *param, int http_status, const char *reason);
} fdr_ws_callbacks;

// Starts connecting; callbacks fire on a background thread. `bearer` may be NULL.
fdr_ws_t *fdr_ws_connect(const char *url, const char *bearer, const fdr_ws_callbacks *cb, void *param);
// Queues a binary message. Returns false if the socket isn't open or too much is queued.
bool fdr_ws_send_binary(fdr_ws_t *ws, const uint8_t *data, size_t len);
// Queues a text message (heartbeats). Same return contract as fdr_ws_send_binary.
bool fdr_ws_send_text(fdr_ws_t *ws, const char *text);
// Interrupt blocking I/O before joining the sender. Safe during a send. Does not free.
void fdr_ws_cancel(fdr_ws_t *ws);
// Closes (if needed) and frees. No callbacks fire after this returns.
void fdr_ws_destroy(fdr_ws_t *ws);

#ifdef __cplusplus
}
#endif
