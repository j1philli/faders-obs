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
// Windows WebSocket transport on WinHTTP: system TLS and proxy settings, no bundled libraries.
// Connecting and receiving run on a dedicated thread so fdr_ws_connect never blocks the uplink.
#include "ws.h"

#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct fdr_ws {
	fdr_ws_callbacks cb;
	void *param;
	wchar_t *url;
	wchar_t *headers;

	CRITICAL_SECTION callback_lock; // gates callbacks into the uplink
	CRITICAL_SECTION send_lock;   // WinHTTP allows one send at a time
	HINTERNET session, connection, request, socket;
	HANDLE thread, stop, received, written;
	volatile LONG users; // caller and receive thread
	volatile LONG refs;  // users together, plus one per async WinHTTP context
	WINHTTP_WEB_SOCKET_STATUS read_status;
	char *input;
	void *output; // both buffers live until completion or HANDLE_CLOSING

	volatile LONG open;
	volatile LONG closed;    // on_close already delivered
	volatile LONG destroyed; // owner gone: deliver nothing
};

static wchar_t *widen(const char *s)
{
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	wchar_t *w = n ? malloc(n * sizeof(wchar_t)) : NULL;
	if (!w)
		return NULL;
	MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

// Last release can be a WinHTTP callback after the caller and worker left.
// The callback never enters the uplink or waits for another WinHTTP operation.
static void release(struct fdr_ws *ws)
{
	if (InterlockedDecrement(&ws->refs))
		return;
	if (ws->received)
		CloseHandle(ws->received);
	if (ws->written)
		CloseHandle(ws->written);
	if (ws->stop)
		CloseHandle(ws->stop);
	DeleteCriticalSection(&ws->callback_lock);
	DeleteCriticalSection(&ws->send_lock);
	free(ws->input);
	free(ws->output);
	free(ws->url);
	free(ws->headers);
	free(ws);
}

static void leave(struct fdr_ws *ws)
{
	// Neither side can start an operation once both users have left. Outstanding
	// async operations keep their buffers and events through HANDLE_CLOSING.
	if (InterlockedDecrement(&ws->users))
		return;
	HINTERNET handles[] = {ws->socket, ws->request, ws->connection, ws->session};
	for (int i = 0; i < 4; i++)
		if (handles[i])
			WinHttpCloseHandle(handles[i]);
	release(ws);
}

static void CALLBACK completed(HINTERNET handle, DWORD_PTR context, DWORD status, LPVOID info, DWORD size)
{
	(void)handle;
	struct fdr_ws *ws = (struct fdr_ws *)context;
	if (!ws)
		return;
	switch (status) {
	case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
		release(ws);
		break;
	case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
		SetEvent(ws->stop);
		break;
	case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
	case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
		SetEvent(ws->received);
		break;
	case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
		if (!info || size < sizeof(ws->read_status)) {
			SetEvent(ws->stop);
			break;
		}
		ws->read_status = *(WINHTTP_WEB_SOCKET_STATUS *)info;
		SetEvent(ws->received);
		break;
	case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
		SetEvent(ws->written);
		break;
	}
}

static bool wait_io(struct fdr_ws *ws, HANDLE event, DWORD timeout)
{
	HANDLE events[] = {ws->stop, event};
	return WaitForMultipleObjects(2, events, FALSE, timeout) == WAIT_OBJECT_0 + 1;
}

static void fire_close_status(struct fdr_ws *ws, int http_status, const char *reason)
{
	InterlockedExchange(&ws->open, 0);
	SetEvent(ws->stop);
	EnterCriticalSection(&ws->callback_lock);
	if (!InterlockedExchange(&ws->closed, 1) && !ws->destroyed && ws->cb.on_close)
		ws->cb.on_close(ws->param, http_status, reason);
	LeaveCriticalSection(&ws->callback_lock);
}

static DWORD WINAPI run(LPVOID param)
{
	struct fdr_ws *ws = param;
	char reason[160] = "connection failed";
	int rejected = 0; // the handshake's HTTP status when the server refused the upgrade

	URL_COMPONENTS uc = {sizeof(uc)};
	wchar_t host[256], path[2048];
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 2048;
	uc.dwExtraInfoLength = (DWORD)-1; // query string, appended to the path below
	if (!WinHttpCrackUrl(ws->url, 0, 0, &uc)) {
		snprintf(reason, sizeof(reason), "invalid server URL");
		goto done;
	}
	wchar_t target[4096];
	_snwprintf(target, 4096, L"%s%.*s", path, (int)uc.dwExtraInfoLength, uc.lpszExtraInfo ? uc.lpszExtraInfo : L"");
	target[4095] = 0;
	bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;

	wchar_t agent[64];
	_snwprintf(agent, 64, L"faders-obs/%hs", FDR_VERSION_STR);
	ws->session = WinHttpOpen(agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
	// Idle WebSockets have no receive deadline. Bound just the HTTP handshake
	// with our cancellable waits, independent of timeout inheritance on upgrade.
	if (!ws->session || !WinHttpSetTimeouts(ws->session, 10000, 10000, 10000, 0))
		goto done;
	if (WinHttpSetStatusCallback(ws->session, completed, WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
		goto done;
	ws->connection = WinHttpConnect(ws->session, host, uc.nPort, 0);
	if (!ws->connection)
		goto done;
	ws->request = WinHttpOpenRequest(ws->connection, L"GET", target, NULL, WINHTTP_NO_REFERER,
					 WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0);
	DWORD_PTR context = (DWORD_PTR)ws;
	if (!ws->request || !WinHttpSetOption(ws->request, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)))
		goto done;
	InterlockedIncrement(&ws->refs); // request
	if (!WinHttpSetOption(ws->request, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, NULL, 0))
		goto done;
	if (!WinHttpSendRequest(ws->request, ws->headers ? ws->headers : WINHTTP_NO_ADDITIONAL_HEADERS, (DWORD)-1L,
				WINHTTP_NO_REQUEST_DATA, 0, 0, context) || !wait_io(ws, ws->received, 10000) ||
	    !WinHttpReceiveResponse(ws->request, NULL) || !wait_io(ws, ws->received, 10000)) {
		snprintf(reason, sizeof(reason), "could not reach server");
		goto done;
	}

	DWORD status = 0, size = sizeof(status);
	WinHttpQueryHeaders(ws->request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
			    WINHTTP_NO_HEADER_INDEX);
	if (status != 101) {
		// e.g. 401 for a wrong key: same wording as the macOS transport.
		snprintf(reason, sizeof(reason), "server rejected connection (HTTP %lu)", status);
		rejected = status >= 400 && status < 600 ? (int)status : 0;
		goto done;
	}
	ws->socket = WinHttpWebSocketCompleteUpgrade(ws->request, context);
	if (!ws->socket)
		goto done;
	InterlockedIncrement(&ws->refs); // upgraded WebSocket

	EnterCriticalSection(&ws->callback_lock);
	if (!ws->destroyed) {
		InterlockedExchange(&ws->open, 1);
		if (ws->cb.on_open)
			ws->cb.on_open(ws->param);
	}
	LeaveCriticalSection(&ws->callback_lock);

	// The receive loop owns input between completions. On cancellation it
	// stays allocated until WinHTTP lets go of the WebSocket.
	size_t cap = 4096, len = 0;
	ws->input = malloc(cap);
	while (ws->input && !ws->destroyed) {
		if (len + 1024 > cap) {
			if (cap >= (1 << 20))
				break;
			char *next = realloc(ws->input, cap * 2);
			if (!next)
				break;
			ws->input = next;
			cap *= 2;
		}
		if (WinHttpWebSocketReceive(ws->socket, ws->input + len, (DWORD)(cap - len - 1), NULL, NULL) != NO_ERROR ||
		    !wait_io(ws, ws->received, INFINITE)) {
			snprintf(reason, sizeof(reason), "connection lost");
			break;
		}
		WINHTTP_WEB_SOCKET_BUFFER_TYPE type = ws->read_status.eBufferType;
		if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
			USHORT code = 0;
			DWORD rlen = 0;
			WinHttpWebSocketQueryCloseStatus(ws->socket, &code, NULL, 0, &rlen);
			snprintf(reason, sizeof(reason), "closed by server (%u)", code);
			break;
		}
		len += ws->read_status.dwBytesTransferred;
		if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) {
			ws->input[len] = 0;
			EnterCriticalSection(&ws->callback_lock);
			if (!ws->destroyed && ws->cb.on_text)
				ws->cb.on_text(ws->param, ws->input);
			LeaveCriticalSection(&ws->callback_lock);
			len = 0;
		} else if (type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
			len = 0; // not used by the protocol
		}
		// *_FRAGMENT_BUFFER_TYPE: keep accumulating.
	}

done:
	fire_close_status(ws, rejected, reason);
	leave(ws);
	return 0;
}

fdr_ws_t *fdr_ws_connect(const char *url, const char *bearer, const fdr_ws_callbacks *cb, void *param)
{
	// WinHTTP only cracks http(s):// URLs; the WebSocket upgrade happens on the request.
	char http_url[2048];
	if (!strncmp(url, "wss://", 6))
		snprintf(http_url, sizeof(http_url), "https://%s", url + 6);
	else if (!strncmp(url, "ws://", 5))
		snprintf(http_url, sizeof(http_url), "http://%s", url + 5);
	else
		return NULL;

	struct fdr_ws *ws = calloc(1, sizeof(*ws));
	if (!ws)
		return NULL;
	ws->cb = *cb;
	ws->param = param;
	ws->url = widen(http_url);
	if (bearer && *bearer) {
		char h[1024];
		snprintf(h, sizeof(h), "Authorization: Bearer %s\r\n", bearer);
		ws->headers = widen(h);
	}
	InitializeCriticalSection(&ws->callback_lock);
	InitializeCriticalSection(&ws->send_lock);
	ws->users = 2;
	ws->refs = 1;
	ws->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
	ws->received = CreateEventW(NULL, FALSE, FALSE, NULL);
	ws->written = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (ws->stop && ws->received && ws->written && ws->url && (!bearer || !*bearer || ws->headers))
		ws->thread = CreateThread(NULL, 0, run, ws, 0, NULL);
	if (!ws->thread) {
		release(ws);
		return NULL;
	}
	return ws;
}

static bool ws_send(fdr_ws_t *ws, WINHTTP_WEB_SOCKET_BUFFER_TYPE type, const void *data, size_t len)
{
	if (!ws || ws->destroyed || !ws->open || len > MAXDWORD)
		return false;
	EnterCriticalSection(&ws->send_lock);
	bool ok = false;
	if (!ws->destroyed && ws->open && !ws->output) {
		ws->output = malloc(len ? len : 1);
		if (ws->output) {
			memcpy(ws->output, data, len);
			ok = WinHttpWebSocketSend(ws->socket, type, ws->output, (DWORD)len) == NO_ERROR &&
			     wait_io(ws, ws->written, 10000);
			if (ok) {
				free(ws->output);
				ws->output = NULL;
			}
		}
	}
	LeaveCriticalSection(&ws->send_lock);
	if (!ok)
		fire_close_status(ws, 0, "send failed");
	return ok;
}

bool fdr_ws_send_binary(fdr_ws_t *ws, const uint8_t *data, size_t len)
{
	return ws_send(ws, WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE, data, len);
}

bool fdr_ws_send_text(fdr_ws_t *ws, const char *text)
{
	return ws_send(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, text, strlen(text));
}

void fdr_ws_cancel(fdr_ws_t *ws)
{
	if (!ws || InterlockedExchange(&ws->destroyed, 1))
		return;
	InterlockedExchange(&ws->open, 0);
	SetEvent(ws->stop); // wakes both send and receive without closing a handle under either call
}

void fdr_ws_destroy(fdr_ws_t *ws)
{
	if (!ws)
		return;
	fdr_ws_cancel(ws);
	// The uplink joins its sender before destroy. Drain callbacks, then bound
	// the worker wait. A late worker owns its state and cannot enter the owner.
	EnterCriticalSection(&ws->callback_lock);
	LeaveCriticalSection(&ws->callback_lock);
	WaitForSingleObject(ws->thread, 2000);
	CloseHandle(ws->thread);
	leave(ws);
}
