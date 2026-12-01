/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Live meters in Tools → Faders (src/ui/): each lane shows its fader's level (what viewers get on
// that layer, from the plugin's own mixer), each chip on screen its source's level. Polled at
// 15–20 Hz while the window shows, never per audio callback; only chips on screen are metered;
// nothing is polled or metered while the window is hidden. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class MetersTest : public QObject {
	Q_OBJECT

	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Alert Box"), QStringLiteral("browser_source"), QString(), true);
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}

private slots:
	void lanesShowTheirFadersLevel()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {0.5f, 0.0f, 0.0f, 0.25f}; // Voice, Game, Music, Everything else
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(w.lane(0)->meterLevel() > 0.5);   // -6 dBFS: most of the bar
		QVERIFY(w.lane(0)->meterLevel() <= 1.0);
		QCOMPARE(w.lane(1)->meterLevel(), 0.0);
		QTRY_VERIFY(w.lane(-1)->meterLevel() > 0.3);  // Everything else has a meter too
		QVERIFY(w.lane(-1)->meterLevel() < w.lane(0)->meterLevel());
	}

	void metersFallWhenTheSoundStops()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {1.0f, 0.0f, 0.0f, 0.0f};
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(w.lane(0)->meterLevel() > 0.9);
		b.lanes = {0.0f, 0.0f, 0.0f, 0.0f};
		QTRY_VERIFY_WITH_TIMEOUT(w.lane(0)->meterLevel() < 0.05, 3000);
	}

	void notRunningMeansNoMeters()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {}; // the plugin isn't sending (offline, off, or no key)
		fdr::Window w(&b);
		show(w);
		QTest::qWait(200);
		QCOMPARE(w.lane(0)->meterLevel(), 0.0);
	}

	void chipsOnScreenAreMetered()
	{
		FakeBackend b;
		basic(b);
		b.sourcePeaks.insert(uuid(b, "Mic"), 0.8f);
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(b.watched.contains(uuid(b, "Mic")));
		QVERIFY(b.watched.contains(uuid(b, "Game Capture")));
		QVERIFY(!b.watched.contains(uuid(b, "Alert Box"))); // Everything else starts collapsed
		QTRY_VERIFY(w.lane(0)->chip(uuid(b, "Mic"))->meterLevel() > 0.5);
		QCOMPARE(w.lane(1)->chip(uuid(b, "Game Capture"))->meterLevel(), 0.0);
		w.lane(-1)->setExpanded(true);
		QTRY_VERIFY(b.watched.contains(uuid(b, "Alert Box")));
		w.lane(0)->setExpanded(false);
		QTRY_VERIFY(!b.watched.contains(uuid(b, "Mic")));
	}

	void chipsScrolledAwayAreNotMetered()
	{
		FakeBackend b;
		for (int i = 0; i < 6; i++)
			b.faders << QStringLiteral("Lane %1").arg(i);
		for (int i = 0; i < 90; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"), b.faders[i % b.faders.size()]);
		b.allowance = 0;
		fdr::Window w(&b);
		show(w);
		for (int i = 0; i < b.faders.size(); i++)
			w.lane(i)->showAllButton()->click(); // every chip laid out: more than fits
		QTRY_VERIFY(!b.watched.isEmpty());
		QVERIFY2(b.watched.size() < 90, qPrintable(QString::number(b.watched.size())));
		QVERIFY(b.watched.contains(uuid(b, "Source 0"))); // the first lane, at the top
		QScrollArea *scroll = w.findChild<QScrollArea *>(QStringLiteral("lanesScroll"));
		scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
		QTRY_VERIFY(!b.watched.contains(uuid(b, "Source 0")));
	}

	// ── Review fixes (Opus, Neon) ──────────────────────────────────────────────────────
	void whatComesIntoViewIsMetered()
	{
		FakeBackend b;
		for (int i = 0; i < 30; i++)
			b.add(QStringLiteral("Game %1").arg(i, 2, 10, QLatin1Char('0')), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(b.watched.contains(uuid(b, "Game 00")));
		QVERIFY(!b.watched.contains(uuid(b, "Game 20"))); // past the first 8: hidden
		w.lane(1)->showAllButton()->click();             // Show all 30
		QTRY_VERIFY(b.watched.contains(uuid(b, "Game 08")));
		QLineEdit *filter = w.lane(1)->filterField();
		filter->setText(QStringLiteral("Game 2"));
		QTRY_VERIFY(!b.watched.contains(uuid(b, "Game 00"))); // filtered out: not metered
		QVERIFY(b.watched.contains(uuid(b, "Game 21")));
		w.showReview();
		QTRY_VERIFY(b.watched.isEmpty()); // the lanes are out of view
		w.showLanes();
		QTRY_VERIFY(!b.watched.isEmpty());
	}

	void resizingChangesWhatsMetered()
	{
		FakeBackend b;
		for (int i = 0; i < 6; i++)
			b.faders << QStringLiteral("Lane %1").arg(i);
		for (int i = 0; i < 90; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"), b.faders[i % b.faders.size()]);
		b.allowance = 0;
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(!b.watched.isEmpty());
		const int small = int(b.watched.size());
		w.resize(w.width(), w.height() + 300);
		QTRY_VERIFY2(b.watched.size() > small, qPrintable(QStringLiteral("%1 → %2").arg(small).arg(b.watched.size())));
	}

	void minimizedMetersNothing()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {0.5f, 0.0f, 0.0f, 0.0f};
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(!b.watched.isEmpty());
		w.setWindowState(Qt::WindowMinimized);
		QTRY_VERIFY(b.watched.isEmpty());
		const int reads = b.levelReads;
		QTest::qWait(200);
		QCOMPARE(b.levelReads, reads);
		QCOMPARE(w.lane(0)->meterLevel(), 0.0); // no stale level when it comes back
		w.setWindowState(Qt::WindowNoState);
		QTRY_VERIFY(b.levelReads > reads);
	}

	void noBarWhereItWouldMislead()
	{
		FakeBackend b;
		basic(b);
		b.faders << QStringLiteral("Effects");
		b.allowance = 3; // Effects is locked: its audio is in Everything else
		b.plan = QStringLiteral("free");
		b.lanes = {};    // and nothing is being sent
		fdr::Window w(&b);
		show(w);
		QWidget *voice = w.lane(0)->findChild<QWidget *>(QStringLiteral("laneMeter"));
		QTRY_VERIFY(voice->isHidden()); // not sending: no bar, rather than a "silent" one
		b.lanes = {0.5f, 0.0f, 0.0f, 0.0f, 0.2f};
		QTRY_VERIFY(!voice->isHidden());
		QVERIFY(w.lane(3)->findChild<QWidget *>(QStringLiteral("laneMeter"))->isHidden()); // locked
		QVERIFY(!w.lane(-1)->findChild<QWidget *>(QStringLiteral("laneMeter"))->isHidden());
	}

	void theSplitLanesMeterSaysWhichSide()
	{
		FakeBackend b;
		basic(b);
		b.add(QStringLiteral("Music (Twitch)"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"), true, QStringLiteral("twitch"));
		b.splitFader = QStringLiteral("Music");
		b.lanes = {0.0f, 0.0f, 0.5f, 0.0f};
		fdr::Window w(&b);
		show(w);
		QWidget *meter = w.lane(2)->findChild<QWidget *>(QStringLiteral("laneMeter"));
		QVERIFY2(meter->accessibleName().contains(QStringLiteral("Twitch")), qPrintable(meter->accessibleName()));
	}

	void pollsAtMeterRateOnlyWhileShowing()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {0.1f, 0.1f, 0.1f, 0.1f};
		fdr::Window w(&b);
		show(w);
		QTest::qWait(100);
		b.levelReads = 0;
		QTest::qWait(1000);
		QVERIFY2(b.levelReads >= 12 && b.levelReads <= 22, qPrintable(QString::number(b.levelReads))); // 15–20 Hz
		w.hide();
		QTRY_VERIFY(b.watched.isEmpty()); // no source meters while hidden
		const int reads = b.levelReads;
		QTest::qWait(300);
		QCOMPARE(b.levelReads, reads); // and no polling
		w.show();
		QTRY_VERIFY(b.levelReads > reads);
		QTRY_VERIFY(!b.watched.isEmpty());
	}

	void levelsAreSpokenAsWords()
	{
		FakeBackend b;
		basic(b);
		b.lanes = {0.5f, 0.0f, 0.0f, 0.0f};
		fdr::Window w(&b);
		show(w);
		QTRY_VERIFY(w.lane(0)->meterLevel() > 0.5);
		// A meter isn't colour alone: its level has a name (and it's not announced as it moves).
		QWidget *meter = w.lane(0)->findChild<QWidget *>(QStringLiteral("laneMeter"));
		QVERIFY(meter);
		QVERIFY2(meter->accessibleName().contains(QStringLiteral("Voice")), qPrintable(meter->accessibleName()));
		// Its level in words, for a screen reader (in 6 dB steps, so it isn't re-read constantly).
		QVERIFY2(meter->accessibleDescription().contains(QStringLiteral("dB")), qPrintable(meter->accessibleDescription()));
		QVERIFY(meter->toolTip().contains(QStringLiteral("dB")));
		b.sourcePeaks.insert(uuid(b, "Mic"), 0.5f);
		QTRY_VERIFY(w.lane(0)->chip(uuid(b, "Mic"))->accessibleDescription().contains(QStringLiteral("dB")));
	}
};

QTEST_MAIN(MetersTest)
#include "meters-test.moc"
