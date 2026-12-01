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
// Source meters for Tools → Faders' chips: an OBS volmeter (sample peak) for each source the
// window shows, none for the rest. The volmeter's callback runs on the source's audio thread and
// only keeps the running peak in an atomic; the window takes it 15–20 times a second. Everything
// here except the callback runs on OBS's UI thread.
#pragma once
#include <stdbool.h>

// Meter exactly these sources (uuids; sources that are gone are skipped); every other meter is
// released. n = 0 releases them all (window hidden, OBS quitting).
void fdr_meters_watch(const char *const *uuids, int n);
// Each metered source's peak (linear) since the last call; returns how many (≤ max).
int fdr_meters_take(const char **uuids, float *peaks, int max);
