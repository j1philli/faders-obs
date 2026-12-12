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
// The window's Backend inside OBS: the plugin's panel API (src/panel.h). UI thread only.
#pragma once
#include "backend.hpp"

namespace fdr {

class ObsBackend : public Backend {
	Q_OBJECT

public:
	using Backend::Backend;
	Snapshot snapshot() override;
	bool move(const QString &uuid, const QString &value, QString *error, QByteArray *undo = nullptr) override;
	bool clearFader(const QString &fader, QString *error, QByteArray *undo) override;
	bool restore(const QByteArray &undo, QString *error) override;
	bool setFaders(const QStringList &names, QString *error) override;
	bool setSplit(const QString &fader, bool on, QString *error) override;
	void setYoutubeTrack(int track) override;
	void setKey(const QString &key) override;
	void setEnabled(bool on) override;
	void setOnlyLive(bool on) override;
	QVector<float> laneLevels() override;
	void watchSources(const QStringList &uuids) override;
	QHash<QString, float> sourceLevels() override;
	DebugReport debugReport(bool names, bool withLog) override;
	// The plugin says something changed (fdr_window_changed).
	void notify() { emit changed(); }

private:
	QVector<float> lastLevels_; // when the plugin is busy, the last reading stands
};

} // namespace fdr
