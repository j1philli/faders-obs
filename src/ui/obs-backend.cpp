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
#include "obs-backend.hpp"

#include "../panel.h"

#include <util/bmem.h>

#include <vector>

namespace fdr {

Snapshot ObsBackend::snapshot()
{
	char *json = fdr_panel_snapshot();
	Snapshot s = Snapshot::fromJson(QByteArray(json));
	bfree(json);
	return s;
}

bool ObsBackend::move(const QString &uuid, const QString &value, QString *error)
{
	char e[512] = "";
	const bool ok = fdr_panel_move(uuid.toUtf8().constData(), value.toUtf8().constData(), e, sizeof(e));
	if (error)
		*error = QString::fromUtf8(e);
	return ok;
}

bool ObsBackend::setFaders(const QStringList &names, QString *error)
{
	std::vector<QByteArray> bytes;
	for (const auto &n : names)
		bytes.push_back(n.toUtf8());
	std::vector<const char *> ptrs;
	for (const auto &b : bytes)
		ptrs.push_back(b.constData());
	char e[512] = "";
	const bool ok = fdr_panel_set_faders(ptrs.data(), int(ptrs.size()), e, sizeof(e));
	if (error)
		*error = QString::fromUtf8(e);
	return ok;
}

bool ObsBackend::setSplit(const QString &fader, bool on, QString *error)
{
	char e[512] = "";
	const bool ok = fdr_panel_set_split(fader.toUtf8().constData(), on, e, sizeof(e));
	if (error)
		*error = QString::fromUtf8(e);
	return ok;
}

void ObsBackend::setYoutubeTrack(int track)
{
	fdr_panel_set_youtube_track(track);
}

void ObsBackend::setKey(const QString &key)
{
	fdr_panel_set_key(key.toUtf8().constData());
}

void ObsBackend::setEnabled(bool on)
{
	fdr_panel_set_enabled(on);
}

void ObsBackend::setOnlyLive(bool on)
{
	fdr_panel_set_only_live(on);
}

} // namespace fdr
