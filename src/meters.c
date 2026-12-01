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
#include "meters.h"

#include <obs.h>
#include <util/bmem.h>
#include <util/threading.h>
#include <stdio.h>
#include <string.h>

struct meter {
	char uuid[64];
	obs_volmeter_t *vm;
	volatile long peak_bits; // float bits of the running peak (0 = nothing since the last take)
};

// Each meter lives at its own address (its volmeter's callback points at it), so a meter that's
// still wanted is kept as it is when the list changes.
static struct meter **meters;
static int n_meters;

static void on_levels(void *param, const float magnitude[MAX_AUDIO_CHANNELS], const float peak[MAX_AUDIO_CHANNELS], const float input_peak[MAX_AUDIO_CHANNELS])
{
	UNUSED_PARAMETER(magnitude);
	UNUSED_PARAMETER(input_peak);
	struct meter *m = param;
	float db = peak[0] > peak[1] ? peak[0] : peak[1];
	float pk = obs_db_to_mul(db); // -inf dB (silence) → 0
	uint32_t b32;
	memcpy(&b32, &pk, sizeof(b32));
	long bits = (long)b32, was;
	do {
		was = os_atomic_load_long(&m->peak_bits);
		uint32_t w32 = (uint32_t)was;
		float old;
		memcpy(&old, &w32, sizeof(old));
		if (was != 0 && old >= pk)
			return;
	} while (!os_atomic_compare_swap_long(&m->peak_bits, was, bits));
}

static void release(struct meter *m)
{
	obs_volmeter_remove_callback(m->vm, on_levels, m); // no callback runs after this returns
	obs_volmeter_detach_source(m->vm);
	obs_volmeter_destroy(m->vm);
}

static struct meter *create(const char *uuid)
{
	obs_source_t *src = obs_get_source_by_uuid(uuid);
	if (!src || obs_source_removed(src) || !(obs_source_get_output_flags(src) & OBS_SOURCE_AUDIO)) {
		obs_source_release(src);
		return NULL;
	}
	struct meter *m = bzalloc(sizeof(*m));
	snprintf(m->uuid, sizeof(m->uuid), "%s", uuid);
	m->vm = obs_volmeter_create(OBS_FADER_LOG);
	obs_volmeter_set_peak_meter_type(m->vm, SAMPLE_PEAK_METER); // cheap; true peak costs more
	obs_volmeter_add_callback(m->vm, on_levels, m);
	obs_volmeter_attach_source(m->vm, src);
	obs_source_release(src);
	return m;
}

void fdr_meters_watch(const char *const *uuids, int n)
{
	struct meter **next = n > 0 ? bzalloc(sizeof(*next) * (size_t)n) : NULL;
	int k = 0;
	for (int i = 0; i < n; i++) {
		if (!uuids[i] || !*uuids[i])
			continue;
		struct meter *m = NULL;
		for (int j = 0; j < n_meters && !m; j++)
			if (meters[j] && !strcmp(meters[j]->uuid, uuids[i])) {
				m = meters[j];
				meters[j] = NULL; // kept
			}
		if (!m)
			m = create(uuids[i]);
		if (m)
			next[k++] = m;
	}
	for (int j = 0; j < n_meters; j++)
		if (meters[j]) {
			release(meters[j]);
			bfree(meters[j]);
		}
	bfree(meters);
	meters = next;
	n_meters = k;
}

int fdr_meters_take(const char **uuids, float *peaks, int max)
{
	int n = n_meters < max ? n_meters : max;
	for (int i = 0; i < n; i++) {
		uint32_t b32 = (uint32_t)os_atomic_exchange_long(&meters[i]->peak_bits, 0);
		memcpy(&peaks[i], &b32, sizeof(float));
		uuids[i] = meters[i]->uuid;
	}
	return n;
}
