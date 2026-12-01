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
// A running peak shared between an audio thread (raises it) and the UI (takes and clears it),
// lock-free: the float's bits in a long (32 bits on Windows, 64 on macOS; a peak is never
// negative, so its sign bit is never set). 0 = nothing since the last take.
#pragma once
#include <stdint.h>
#include <string.h>
#include <util/threading.h>

static inline void fdr_peak_raise(volatile long *slot, float pk)
{
	if (!(pk > 0.0f)) // 0, or NaN
		return;
	uint32_t b32;
	memcpy(&b32, &pk, sizeof(b32));
	const long bits = (long)b32;
	long was;
	do {
		was = os_atomic_load_long(slot);
		uint32_t w32 = (uint32_t)was;
		float old;
		memcpy(&old, &w32, sizeof(old));
		if (was != 0 && old >= pk)
			return;
	} while (!os_atomic_compare_swap_long(slot, was, bits));
}

static inline float fdr_peak_take(volatile long *slot)
{
	uint32_t b32 = (uint32_t)os_atomic_exchange_long(slot, 0);
	float pk;
	memcpy(&pk, &b32, sizeof(pk));
	return pk;
}
