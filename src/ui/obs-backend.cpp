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

bool ObsBackend::move(const QString &uuid, const QString &value, QString *error, QByteArray *undo)
{
	char e[512] = "";
	char *journal = nullptr;
	const bool ok = fdr_panel_move(uuid.toUtf8().constData(), value.toUtf8().constData(), e, sizeof(e), &journal);
	if (error)
		*error = QString::fromUtf8(e);
	if (undo)
		*undo = journal ? QByteArray(journal) : QByteArray();
	bfree(journal);
	return ok;
}

bool ObsBackend::clearFader(const QString &fader, QString *error, QByteArray *undo)
{
	char e[512] = "";
	char *journal = nullptr;
	const bool ok = fdr_panel_clear(fader.toUtf8().constData(), e, sizeof(e), &journal);
	*error = QString::fromUtf8(e);
	*undo = QByteArray(journal);
	bfree(journal);
	return ok;
}

bool ObsBackend::restore(const QByteArray &undo, QString *error)
{
	char e[512] = "";
	const bool ok = fdr_panel_restore(undo.constData(), e, sizeof(e));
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

QVector<float> ObsBackend::laneLevels()
{
	float lv[32];
	bool running = false;
	const int n = fdr_panel_levels(lv, 32, &running);
	if (n < 0)
		return lastLevels_; // busy: no new reading
	lastLevels_ = QVector<float>(lv, lv + n);
	return lastLevels_;
}

void ObsBackend::watchSources(const QStringList &uuids)
{
	std::vector<QByteArray> bytes;
	for (const auto &u : uuids)
		bytes.push_back(u.toUtf8());
	std::vector<const char *> ptrs;
	for (const auto &b : bytes)
		ptrs.push_back(b.constData());
	fdr_panel_watch(ptrs.data(), int(ptrs.size()));
}

DebugReport ObsBackend::debugReport(bool names, bool withLog)
{
	DebugReport r;
	char *text = nullptr;
	const char *error = nullptr;
	r.ok = fdr_panel_debug_report(names, withLog, &text, &error, &r.sources, &r.logLines);
	r.text = r.ok && text ? QString::fromUtf8(text) : QString();
	r.error = error ? QString::fromUtf8(error) : QString();
	bfree(text);
	return r;
}

QHash<QString, float> ObsBackend::sourceLevels()
{
	std::vector<const char *> uuids(1024);
	std::vector<float> peaks(1024);
	const int n = fdr_panel_source_levels(uuids.data(), peaks.data(), int(uuids.size()));
	QHash<QString, float> out;
	for (int i = 0; i < n; i++)
		out.insert(QString::fromUtf8(uuids[i]), peaks[i]);
	return out;
}

} // namespace fdr
