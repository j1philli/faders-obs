/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A track on a fader (Josh, Dec 8: "just put the track onto the fader when we move it"): a track
// row in Sources → Tracks moves like a source (number key, Move to…, drag) and the TRACK goes on
// the fader. A source never placed and ticked for it plays there, live; a source's own placement
// wins; Undo takes the track off again. The fader's lane shows the track and the sources it brings.
// Against the stand-in plugin, which uses the plugin's own placement rules (src/placement.c).
#include <QtTest/QtTest>
#include <QAbstractItemView>
#include <QComboBox>
#include <QLabel>
#include <QMimeData>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/dragdrop.hpp"
#include "ui/lane.hpp"
#include "ui/palette.hpp"
#include "ui/review.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class TrackFaderTest : public QObject {
	Q_OBJECT

	// Track 3: Mic (placed on Voice), Spotify (never placed), BRB music (kept in Everything else).
	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("BRB music"), QStringLiteral("ffmpeg_source"), QString(), true);
		b.add(QStringLiteral("Cam mic"), QStringLiteral("ffmpeg_source"));
		b.byName(QStringLiteral("Mic"))->tracks = 0x5;
		b.byName(QStringLiteral("Spotify"))->tracks = 0x4;
		b.byName(QStringLiteral("BRB music"))->tracks = 0x4;
		b.byName(QStringLiteral("Cam mic"))->tracks = 0x1;
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}
	static void tracksView(fdr::Window &w)
	{
		QComboBox *c = w.sourcesPalette()->findChild<QComboBox *>(QStringLiteral("show"));
		c->setCurrentIndex(c->findText(QStringLiteral("Tracks")));
	}
	static QModelIndex track(fdr::Window &w, int t) { return w.sourcesPalette()->view()->model()->index(t - 1, 0); }
	static int laneOf(fdr::Window &w, const QString &uuid)
	{
		for (int i = 0; i < w.snapshot().faders.size(); i++)
			if (w.lane(i) && w.lane(i)->chip(uuid) && w.lane(i)->chip(uuid)->isVisibleTo(w.lane(i)))
				return i;
		return -1;
	}

private slots:
	void aTrackRowGoesOntoTheFader()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		tracksView(w);
		fdr::SourcesPalette *p = w.sourcesPalette();
		QAbstractItemModel *m = p->view()->model();
		QVERIFY(m->flags(track(w, 3)) & Qt::ItemIsSelectable);
		QVERIFY(m->flags(track(w, 3)) & Qt::ItemIsDragEnabled);
		p->select({QStringLiteral("track:3")});
		QCOMPARE(p->selectedUuids(), QStringList{QStringLiteral("track:3")}); // the track itself, not its sources
		p->view()->setFocus();
		QTest::keyClick(p->view(), Qt::Key_3);
		QCOMPARE(b.trackFaders[2], QStringLiteral("Music"));
		// Spotify (never placed) plays on Music through it; Mic and BRB music keep their own places.
		QCOMPARE(laneOf(w, uuid(b, "Spotify")), 2);
		QCOMPARE(laneOf(w, uuid(b, "Mic")), 0);
		QCOMPARE(laneOf(w, uuid(b, "BRB music")), -1);
		QVERIFY(!b.byName(QStringLiteral("Spotify"))->placed); // nothing was written on the source
		// Music's lane shows the track and says what came with it.
		fdr::Chip *tc = w.lane(2)->chip(QStringLiteral("track:3"));
		QVERIFY(tc && tc->text().startsWith(QStringLiteral("Track 3")));
		QVERIFY2(w.lane(2)->chip(uuid(b, "Spotify"))->text().contains(QStringLiteral("Track 3")), qPrintable(w.lane(2)->chip(uuid(b, "Spotify"))->text()));
		QVERIFY(w.lane(2)->chip(uuid(b, "Spotify"))->accessibleName().contains(QStringLiteral("through Track 3")));
		// The Tracks list says where the track is; the confirmation names the track.
		QCOMPARE(track(w, 3).siblingAtColumn(1).data().toString(), QStringLiteral("3 Music"));
		QVERIFY2(w.findChild<QLabel *>(QStringLiteral("lastMove"))->text().contains(QStringLiteral("Track 3")), qPrintable(w.findChild<QLabel *>(QStringLiteral("lastMove"))->text()));
		// One Undo takes the track off: Spotify is back in Everything else, NEW.
		QVERIFY(w.undo());
		QCOMPARE(b.trackFaders[2], QString());
		QCOMPARE(laneOf(w, uuid(b, "Spotify")), -1);
		QVERIFY(!w.lane(2)->chip(QStringLiteral("track:3")));
	}

	void membershipIsLive()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		QCOMPARE(laneOf(w, uuid(b, "Cam mic")), -1);
		b.byName(QStringLiteral("Cam mic"))->tracks = 0x5; // ticked for Track 3 in OBS
		w.refresh();
		QCOMPARE(laneOf(w, uuid(b, "Cam mic")), 2);
		b.byName(QStringLiteral("Cam mic"))->tracks = 0x1; // and unticked
		w.refresh();
		QCOMPARE(laneOf(w, uuid(b, "Cam mic")), -1);
	}

	// OBS ticks every track for a new source, so a source a track brings stays NEW until the
	// streamer looks at it: counted, tagged, and Keep here pins it to that fader.
	void aSourceATrackBringsStaysNewUntilKept()
	{
		FakeBackend b;
		basic(b);
		b.trackFaders[2] = QStringLiteral("Music");
		fdr::Window w(&b);
		show(w);
		const fdr::Source *sp = w.snapshot().find(uuid(b, "Spotify"));
		QVERIFY(sp && sp->isNew() && sp->viaTrack == 3);
		QVERIFY(w.lane(2)->chip(uuid(b, "Spotify"))->isNew());
		QCOMPARE(w.snapshot().newCount(), 2); // Spotify (through Track 3) and Cam mic
		emit w.review()->keepRequested(uuid(b, "Spotify"));
		QVERIFY(b.byName(QStringLiteral("Spotify"))->placed);
		QCOMPARE(b.byName(QStringLiteral("Spotify"))->fader, QStringLiteral("Music")); // pinned where it plays
		QCOMPARE(laneOf(w, uuid(b, "Spotify")), 2);
		QVERIFY(!w.snapshot().find(uuid(b, "Spotify"))->isNew());
		// Pinned, it stays if the track moves on.
		QVERIFY(w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Game")));
		QCOMPARE(laneOf(w, uuid(b, "Spotify")), 2);
	}

	void dragAndTheChipsCross()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		tracksView(w);
		// A drag from a track row carries the track.
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		std::unique_ptr<QMimeData> mime(m->mimeData({track(w, 3)}));
		QCOMPARE(fdr::sourcesFromMime(mime.get()), QStringList{QStringLiteral("track:3")});
		QVERIFY(w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Game")));
		QCOMPARE(b.trackFaders[2], QStringLiteral("Game"));
		// ✕ on the track's chip takes it off the fader.
		fdr::Chip *tc = w.lane(1)->chip(QStringLiteral("track:3"));
		QVERIFY(tc);
		emit tc->removeRequested(QStringLiteral("track:3"));
		QCOMPARE(b.trackFaders[2], QString());
	}

	void notOntoALockedOrSplitFader()
	{
		FakeBackend b;
		basic(b);
		b.faders << QStringLiteral("Alerts") << QStringLiteral("Extra");
		b.allowance = 4; // Extra is locked
		fdr::Window w(&b);
		show(w);
		QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Extra")));
		QCOMPARE(b.trackFaders[2], QString());
		QVERIFY(w.findChild<QLabel *>(QStringLiteral("feedback"))->text().contains(QStringLiteral("plan")));
		b.splitFader = QStringLiteral("Music");
		w.refresh();
		QVERIFY(!w.moveSources({QStringLiteral("track:3")}, QStringLiteral("f:Music")));
		QVERIFY2(w.findChild<QLabel *>(QStringLiteral("feedback"))->text().contains(QStringLiteral("one source per platform")),
			 qPrintable(w.findChild<QLabel *>(QStringLiteral("feedback"))->text()));
	}

	void typingATrackNameDoesntMoveIt()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		tracksView(w);
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->view()->setFocus();
		// Type-ahead "track 3": the digit goes to the search, not to a move.
		QTest::keyClicks(p->view(), QStringLiteral("track"));
		QTest::keyClick(p->view(), Qt::Key_Space);
		QTest::keyClick(p->view(), Qt::Key_3);
		for (const auto &f : b.trackFaders)
			QVERIFY(f.isEmpty());
		QCOMPARE(b.moves, 0);
	}
};

QTEST_MAIN(TrackFaderTest)
#include "track-fader-test.moc"
