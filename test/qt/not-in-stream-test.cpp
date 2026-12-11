/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// "How do we know what should be in Everything else?" (Josh, Dec 11). Everything else is the
// stream's track minus the faders, so a source the stream doesn't carry (not ticked for the
// stream's track, or Monitor Only) isn't in it, or anywhere viewers hear. The window lists every
// audio source, so it says so on the chip, in the Sources list and in the tooltip, with what to
// change in OBS. While a fader is split, YouTube's track counts too. And Everything else's line
// says what is in it besides sources: transition sounds (alerts are sources, listed like any).
// Against the stand-in plugin (test/qt/fake-backend).
#include <QtTest/QtTest>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class NotInStreamTest : public QObject {
	Q_OBJECT

	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Alert Box"), QStringLiteral("browser_source"));                   // NEW, on Track 1
		b.add(QStringLiteral("Desk mic"), QStringLiteral("coreaudio_input_capture"));           // NEW
		b.add(QStringLiteral("Headphones cue"), QStringLiteral("ffmpeg_source"), QString(), true); // kept in Everything else
		b.byName(QStringLiteral("Desk mic"))->tracks = 0x2;                                     // Track 2 only
		b.byName(QStringLiteral("Headphones cue"))->monitorOnly = true;
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}
	// The Sources list's Fader column for this source.
	static QString faderColumn(fdr::Window &w, const char *name)
	{
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		for (int r = 0; r < m->rowCount(); r++)
			if (m->index(r, 0).data().toString().startsWith(QString::fromUtf8(name)))
				return m->index(r, 1).data().toString();
		return QStringLiteral("(no row)");
	}

private slots:
	void offTheStreamsTrackIsSaid()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *desk = w.lane(-1)->chip(uuid(b, "Desk mic"));
		QVERIFY(desk);
		QVERIFY2(desk->text().contains(QStringLiteral("not in stream")), qPrintable(desk->text()));
		QVERIFY2(desk->accessibleName().contains(QStringLiteral("not in your stream: it isn't on Track 1")), qPrintable(desk->accessibleName()));
		QVERIFY2(desk->toolTip().contains(QStringLiteral("tick Track 1 in Advanced Audio Properties")), qPrintable(desk->toolTip()));
		QCOMPARE(faderColumn(w, "Desk mic"), QStringLiteral("Not in your stream · NEW"));
		// A source the stream carries says nothing of the kind.
		fdr::Chip *alerts = w.lane(-1)->chip(uuid(b, "Alert Box"));
		QCOMPARE(alerts->text(), QStringLiteral("Alert Box"));
		QVERIFY2(!alerts->accessibleName().contains(QStringLiteral("not in")), qPrintable(alerts->accessibleName()));
		QCOMPARE(faderColumn(w, "Alert Box"), QStringLiteral("Everything else · NEW"));
	}

	void monitorOnlyIsSaid()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *cue = w.lane(-1)->chip(uuid(b, "Headphones cue"));
		QVERIFY(cue);
		QVERIFY2(cue->text().contains(QStringLiteral("not in stream")), qPrintable(cue->text()));
		QVERIFY2(cue->accessibleName().contains(QStringLiteral("Monitor Only")), qPrintable(cue->accessibleName()));
		QVERIFY2(cue->toolTip().contains(QStringLiteral("Audio Monitoring")), qPrintable(cue->toolTip()));
		QCOMPARE(faderColumn(w, "Headphones cue"), QStringLiteral("Not in your stream"));
	}

	// Placed on a fader but off the stream's track: the mixer leaves it out (mixer.c), so viewers
	// don't hear it on that fader either.
	void onAFaderButOffTheTrackIsSaid()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("Mic"))->tracks = 0x2;
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		QVERIFY(mic);
		QVERIFY2(mic->text().contains(QStringLiteral("not in stream")), qPrintable(mic->text()));
		QVERIFY2(mic->accessibleName().contains(QStringLiteral("viewers don't hear it")), qPrintable(mic->accessibleName()));
		QVERIFY2(faderColumn(w, "Mic").contains(QStringLiteral("not in stream")), qPrintable(faderColumn(w, "Mic")));
	}

	// The track OBS streams is the plugin's to say (Settings → Output), not always Track 1.
	void itFollowsTheStreamsTrack()
	{
		FakeBackend b;
		basic(b);
		b.streamTrack = 2;
		fdr::Window w(&b);
		show(w);
		QCOMPARE(w.lane(-1)->chip(uuid(b, "Desk mic"))->text(), QStringLiteral("Desk mic"));
		fdr::Chip *alerts = w.lane(-1)->chip(uuid(b, "Alert Box"));
		QVERIFY2(alerts->accessibleName().contains(QStringLiteral("isn't on Track 2")), qPrintable(alerts->accessibleName()));
	}

	// While a fader is split, YouTube's track is streamed too (YouTube's own Everything else):
	// a source only on it is heard there.
	void youtubesTrackCountsWhileSplit()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Music (Twitch)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), true, QStringLiteral("twitch"));
		b.add(QStringLiteral("Music (YouTube)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), true, QStringLiteral("youtube"));
		b.byName(QStringLiteral("Music (YouTube)"))->tracks = 0x4;
		b.splitFader = QStringLiteral("Music");
		b.youtubeTrack = 3;
		b.byName(QStringLiteral("Desk mic"))->tracks = 0x4; // YouTube's track only
		fdr::Window w(&b);
		show(w);
		QVERIFY(w.snapshot().split.on);
		QCOMPARE(w.lane(-1)->chip(uuid(b, "Desk mic"))->text(), QStringLiteral("Desk mic"));
		QCOMPARE(w.lane(2)->slotFor(QStringLiteral("youtube"))->findChild<fdr::Chip *>()->text(), QStringLiteral("Music (YouTube)"));
		// Off both: still said.
		b.byName(QStringLiteral("Desk mic"))->tracks = 0x2;
		w.refresh();
		QVERIFY(w.lane(-1)->chip(uuid(b, "Desk mic"))->text().contains(QStringLiteral("not in stream")));
	}

	// The plugin hands it over as "monitor_only" (plugin-main.c; test/panel.c checks that side).
	void theSnapshotCarriesMonitorOnly()
	{
		const fdr::Snapshot s = fdr::Snapshot::fromJson(R"({"stream_track": 1, "sources": [
			{"uuid": "a", "name": "Cue", "lane": -1, "state": "rest", "tracks": 1, "monitor_only": true},
			{"uuid": "b", "name": "Mic", "lane": -1, "state": "rest", "tracks": 1}]})");
		QCOMPARE(s.sources.size(), 2);
		QVERIFY(s.sources[0].monitorOnly && !s.inStream(s.sources[0]));
		QVERIFY(!s.sources[1].monitorOnly && s.inStream(s.sources[1]));
	}

	void everythingElseSaysTransitionSounds()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		const QString line = w.lane(-1)->headerText();
		QVERIFY2(line.contains(QStringLiteral("plus transition sounds")), qPrintable(line));
		QVERIFY2(!line.contains(QStringLiteral("alerts")), qPrintable(line));
		// With a locked fader its sources are in there too.
		b.faders << QStringLiteral("Discord") << QStringLiteral("Chat");
		w.refresh();
		const QString locked = w.lane(-1)->headerText();
		QVERIFY2(locked.contains(QStringLiteral("plus transition sounds and the locked faders")), qPrintable(locked));
	}
};

QTEST_MAIN(NotInStreamTest)
#include "not-in-stream-test.moc"
