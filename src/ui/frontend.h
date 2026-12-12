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
// Tools → Faders' window, from C (src/ui/frontend.cpp). Every call is on OBS's UI thread.
#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// What the window needs from the plugin.
struct fdr_window_host {
	const char *(*get_state)(void);       // the window's saved place and size ("" = none)
	void (*set_state)(const char *state); // remember it (base64)
};

// Whether there's an OBS window to open it from: false in the headless test host (no Qt
// application, no OBS main window), where everything below does nothing.
bool fdr_window_init(const struct fdr_window_host *host);
// Show it, or bring it to the front if it's open. Created the first time.
void fdr_window_show(void);
// Show it on Place your sources (the first start: every source is NEW).
void fdr_window_show_review(void);
// Something it shows changed (sources, placements, status): it reads the model again, coalesced.
void fdr_window_changed(void);
// Whether it's showing (for the tests and the debug report).
bool fdr_window_visible(void);
// OBS changed theme (OBS_FRONTEND_EVENT_THEME_CHANGED): restyle the window if there is one.
void fdr_window_theme_changed(void);
// OBS is quitting: remember where it is, then delete it.
void fdr_window_shutdown(void);

#ifdef __cplusplus
}
#endif
