/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A stand-in for the plugin behind Tools → Faders' window (src/ui/backend.hpp), for test/qt.
// It keeps sources, faders, the plan and the split fader in memory and checks every move with the
// plugin's own rules (src/placement.c, src/split.c, src/names.c), the way src/plugin-main.c does.
// What the real plugin does with the same calls is tested headless (test/panel.c).
#pragma once
#include "ui/backend.hpp"

#include <QHash>
#include <QJsonArray>
#include <QVector>

extern "C" {
#include "placement.h"
#include "split.h"
#include "names.h"
}

namespace fdr::test {

struct FakeSource {
	QString uuid, name, kind, kindName;
	QString fader;       // "" = Everything else
	QString platform;    // "twitch" / "youtube" / ""
	QStringList scenes;
	int tracks = 1; // the OBS tracks it's ticked for (bit 0 = Track 1)
	bool monitorOnly = false; // Audio Monitoring: Monitor Only (not in the stream)
	long long at = 0;         // when it was last placed (placement.h's clock; 0 = never)
	long long tickedAt[6] = {}; // when it was last ticked for each track (placement.h)
};

class FakeBackend : public Backend {
	Q_OBJECT

public:
	QVector<FakeSource> sources;
	QStringList faders{QStringLiteral("Voice"), QStringLiteral("Game"), QStringLiteral("Music")};
	QString plan = QStringLiteral("pro");
	Tone statusTone = Tone::Ok;
	int allowance = 4; // 0 = not known
	bool youtube = true;
	QString splitFader;
	int youtubeTrack = 0;
	int streamTrack = 1; // the track OBS streams
	QString trackFaders[6]; // OBS Track 1–6 → the fader it's on ("" = none): a track on a fader
	long long trackAt[6] = {}; // when each went on (placement.h's clock)
	long long clock = 0;       // the last stamp given
	QString key = QStringLiteral("fdr_test_key_123456");
	bool enabled = true, onlyLive = true;
	int moves = 0, refusals = 0, snapshots = 0, boxBreaks = 0, restores = 0;
	// Meters: each fader's peak then Everything else's (linear), each watched source's peak.
	QVector<float> lanes;
	QHash<QString, float> sourcePeaks;
	QStringList watched;
	int levelReads = 0;
	// The debug report: fails closed when reportError is set; names off leaves no source names.
	QString reportError;
	int reports = 0;
	bool lastNames = true, lastLog = true;
	QString removedLine = QStringLiteral("Nothing was uploaded. Removed before you saw this: your plugin key, 2 folder paths (your user name).");

	void add(const QString &name, const QString &kind = QStringLiteral("ffmpeg_source"), const QString &fader = QString(), const QString &platform = QString())
	{
		FakeSource s;
		s.uuid = QStringLiteral("uuid-%1").arg(sources.size() + 1);
		s.name = name;
		s.kind = kind;
		s.kindName = kind == QLatin1String("ffmpeg_source")           ? QStringLiteral("Media Source")
			     : kind == QLatin1String("browser_source")        ? QStringLiteral("Browser")
			     : kind == QLatin1String("coreaudio_input_capture") ? QStringLiteral("Audio Input Capture")
										: kind;
		s.fader = fader;
		s.platform = platform;
		s.scenes = {QStringLiteral("Gameplay")};
		sources.push_back(s);
	}
	FakeSource *byName(const QString &name)
	{
		for (auto &s : sources)
			if (s.name == name)
				return &s;
		return nullptr;
	}

	Snapshot snapshot() override;
	bool move(const QString &uuid, const QString &value, QString *error, QByteArray *undo = nullptr) override;
	bool clearFader(const QString &fader, QString *error, QByteArray *undo) override;
	bool restore(const QByteArray &undo, QString *error) override;
	bool moveTrack(int track, const QString &value, QString *error);
	int boxOf(const FakeSource &s) const;
	bool setFaders(const QStringList &names, QString *error) override;
	bool setSplit(const QString &fader, bool on, QString *error) override;
	void setYoutubeTrack(int track) override
	{
		youtubeTrack = track;
		emit changed();
	}
	void setKey(const QString &k) override
	{
		key = k;
		emit changed();
	}
	void setEnabled(bool on) override
	{
		enabled = on;
		emit changed();
	}
	void setOnlyLive(bool on) override
	{
		onlyLive = on;
		emit changed();
	}
	void notify() { emit changed(); }

private:
	struct Placed { // a source as placement.c sees it, and the bytes it points into
		QByteArray name;
		fdr_place_source src;
	};
	void placed(const FakeSource &s, Placed *out) const;
	void trackMap(fdr_track_map *map, QByteArray bytes[6]) const;
	void reconcileBoxes();
	void breakBox(int track, const FakeSource *leaving, long long at);
	// What the move being made changed, as plugin-main.c journals it for Undo.
	QJsonArray journal_;
	void journalSource(const FakeSource &s);
	void journalTrack(int t);

public:

	QVector<float> laneLevels() override
	{
		levelReads++;
		return lanes;
	}
	void watchSources(const QStringList &uuids) override { watched = uuids; }
	DebugReport debugReport(bool names, bool withLog) override
	{
		reports++;
		lastNames = names;
		lastLog = withLog;
		DebugReport r;
		if (!reportError.isEmpty()) {
			r.error = reportError;
			return r;
		}
		r.ok = true;
		r.sources = int(sources.size());
		r.logLines = 14; // what the switch adds, on or off
		QStringList lines{QStringLiteral("## Faders debug info"), QString(), removedLine, QString()};
		for (const auto &s : sources)
			lines << QStringLiteral("- %1: %2").arg(names ? s.name : QStringLiteral("Source %1").arg(&s - sources.data() + 1), s.fader.isEmpty() ? QStringLiteral("rest") : s.fader);
		if (withLog)
			lines << QString() << QStringLiteral("**Recent plugin log** (last 14 of 14, UTC)") << QStringLiteral("é ✓ ünïcode line");
		r.text = lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
		return r;
	}
	QHash<QString, float> sourceLevels() override
	{
		QHash<QString, float> out;
		for (const auto &u : watched)
			out.insert(u, sourcePeaks.value(u, 0.0f));
		return out;
	}
};

} // namespace fdr::test
