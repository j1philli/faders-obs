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
// What Tools → Faders' window talks to: the plugin (src/ui/obs-backend.cpp, through src/panel.h),
// or a stand-in in the tests (test/qt/fake-backend.hpp). Every change applies at once; there is
// nothing to save or cancel.
#pragma once
#include "model.hpp"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QVector>

namespace fdr {

// Debug info…: the report as the plugin built it (src/report.c via src/panel.h).
struct DebugReport {
	bool ok = false;
	QString text, error; // error: why there's no report (fail closed)
	int sources = 0, logLines = 0;
};

class Backend : public QObject {
	Q_OBJECT

public:
	using QObject::QObject;
	~Backend() override = default;

	virtual Snapshot snapshot() = 0;
	// value: "f:<fader>", "x:rest", "tw:<fader>", "yt:<fader>" (placement.h, split.h); uuid
	// "track:N" puts OBS's Track N on a fader ("f:") or takes it off ("x:rest"). A source moved out
	// of its track's box breaks the box, in this one call. False: refused, nothing changed, *error
	// says why. *undo (if given): what the move changed, for restore() (empty: nothing changed).
	virtual bool move(const QString &uuid, const QString &value, QString *error, QByteArray *undo = nullptr) = 0;
	// Clear all placements on a named fader as one move, keeping the fader and its settings.
	virtual bool clearFader(const QString &fader, QString *error, QByteArray *undo) = 0;
	// Undo: put back what a move changed (its *undo), as it was, unchecked.
	virtual bool restore(const QByteArray &undo, QString *error) = 0;
	// The whole fader list in order; a name changed in place keeps its sources.
	virtual bool setFaders(const QStringList &names, QString *error) = 0;
	virtual bool setSplit(const QString &fader, bool on, QString *error) = 0;
	virtual void setYoutubeTrack(int track) = 0;
	virtual void setKey(const QString &key) = 0;
	virtual void setEnabled(bool on) = 0;
	virtual void setOnlyLive(bool on) = 0;

	// Meters, polled 15–20 times a second while the window shows. Each fader's peak (linear) since
	// the last read then Everything else's; empty while nothing is sent. Never blocks.
	virtual QVector<float> laneLevels() = 0;
	// Meter exactly these sources (the chips on screen); none while the window is hidden.
	virtual void watchSources(const QStringList &uuids) = 0;
	// The watched sources' peaks since the last read.
	virtual QHash<QString, float> sourceLevels() = 0;
	// Debug info…: names on or off, the plugin log in or out. Never uploads anything.
	virtual DebugReport debugReport(bool names, bool withLog) = 0;

signals:
	// Something the window shows changed: read snapshot() again (the window coalesces).
	void changed();
};

} // namespace fdr
