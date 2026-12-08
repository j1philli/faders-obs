/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Show in Tools → Faders' Sources list (src/ui/palette.*): Sources (the default), Tracks (OBS's
// audio tracks 1–6, each opening to the sources ticked for it), or All, then the status filters
// (New, On faders, Everything else), which list sources. A track is shown, never moved: it can't
// be picked or dragged, and nothing is placed by track. A source under a track is that source.
// The choice of Sources, Tracks or All is kept with the window. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAbstractItemView>
#include <QComboBox>
#include <QLineEdit>
#include <QMimeData>
#include <QSignalSpy>
#include <QTreeView>

#include "fake-backend.hpp"
#include "ui/dragdrop.hpp"
#include "ui/palette.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class SourcesShowTest : public QObject {
	Q_OBJECT

	// Tracks: 1 = stream (Mic, Game Capture, Spotify, Alert Box), 2 = music (Spotify, BRB music),
	// 3 = Alert Box; 4–6 have nothing.
	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
		b.add(QStringLiteral("BRB music"), QStringLiteral("ffmpeg_source"), QString(), true);
		b.add(QStringLiteral("Alert Box"), QStringLiteral("browser_source"));
		b.byName(QStringLiteral("Spotify"))->tracks = 0x3;
		b.byName(QStringLiteral("BRB music"))->tracks = 0x2;
		b.byName(QStringLiteral("Alert Box"))->tracks = 0x5;
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static QComboBox *showBox(fdr::Window &w) { return w.sourcesPalette()->findChild<QComboBox *>(QStringLiteral("show")); }
	static bool choose(fdr::Window &w, const QString &startsWith)
	{
		QComboBox *c = showBox(w);
		for (int i = 0; i < c->count(); i++)
			if (c->itemText(i).startsWith(startsWith)) {
				c->setCurrentIndex(i);
				return true;
			}
		return false;
	}
	static QStringList column(fdr::Window &w, int col, int role = Qt::DisplayRole)
	{
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		QStringList out;
		for (int r = 0; r < m->rowCount(); r++)
			out << m->index(r, col).data(role).toString();
		return out;
	}
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}
	static QModelIndex track(fdr::Window &w, int t) { return w.sourcesPalette()->view()->model()->index(t - 1, 0); }
	static QStringList children(fdr::Window &w, int t)
	{
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		const QModelIndex parent = track(w, t);
		QStringList out;
		for (int r = 0; r < m->rowCount(parent); r++)
			out << m->index(r, 0, parent).data().toString();
		return out;
	}

private slots:
	void showOffersSourcesTracksAndAll()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QComboBox *c = showBox(w);
		QStringList items;
		for (int i = 0; i < c->count(); i++)
			if (!c->itemText(i).isEmpty())
				items << c->itemText(i);
		QCOMPARE(items, (QStringList{QStringLiteral("Sources (5)"), QStringLiteral("Tracks"), QStringLiteral("All"), QStringLiteral("New (2)"), QStringLiteral("On faders (2)"), QStringLiteral("Everything else (3)")}));
		QVERIFY(c->currentText().startsWith(QStringLiteral("Sources"))); // the list as it always was
		QCOMPARE(w.sourcesPalette()->visibleRows(), 5);
		QVERIFY2(!column(w, 0).join(QLatin1Char('|')).contains(QStringLiteral("Track")), qPrintable(column(w, 0).join(QLatin1Char('|'))));
		QCOMPARE(c->accessibleName(), QStringLiteral("Show"));
		QCOMPARE(c->itemData(3, Qt::AccessibleDescriptionRole).toString(), QStringLiteral("separator")); // the status filters, set apart
		// Picking Sources, Tracks or All tells the host to keep it.
		QSignalSpy kept(&w, &fdr::Window::stateChanged);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QVERIFY(kept.count() >= 1);
	}

	void tracksListsEachObsTrackAndOpensToItsSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 6);
		const QStringList names = column(w, 0);
		for (int t = 1; t <= 6; t++)
			QVERIFY2(names[t - 1].startsWith(QStringLiteral("Track %1").arg(t)), qPrintable(names.join(QLatin1Char('|'))));
		QVERIFY2(names[0].contains(QStringLiteral("stream")) && !names[1].contains(QStringLiteral("stream")), qPrintable(names.join(QLatin1Char('|'))));
		QVERIFY2(names[0].endsWith(QStringLiteral(" · 4 sources")) && names[1] == QStringLiteral("Track 2 · 2 sources") && names[2] == QStringLiteral("Track 3 · 1 source") &&
				 names[5] == QStringLiteral("Track 6 · no sources"),
			 qPrintable(names.join(QLatin1Char('|'))));
		QVERIFY(column(w, 1).join(QString()).isEmpty()); // the Fader column is for its sources
		// Its sources, under it, with where each one plays.
		QCOMPARE(children(w, 2), (QStringList{QStringLiteral("BRB music"), QStringLiteral("Spotify  NEW")}));
		QCOMPARE(children(w, 3), QStringList{QStringLiteral("Alert Box  NEW")});
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		QCOMPARE(m->index(0, 1, track(w, 2)).data().toString(), QStringLiteral("Everything else"));
		// For a screen reader: the count in the name, the sources in the description.
		QCOMPARE(track(w, 2).data(Qt::AccessibleTextRole).toString(), QStringLiteral("Track 2, 2 sources"));
		QCOMPARE(track(w, 2).data(Qt::AccessibleDescriptionRole).toString(), QStringLiteral("BRB music, Spotify"));
		QVERIFY(track(w, 1).data(Qt::AccessibleTextRole).toString().contains(QStringLiteral("the stream's track")));
		// An empty track is dimmed.
		QVERIFY(track(w, 6).data(Qt::ForegroundRole).isValid() && !track(w, 2).data(Qt::ForegroundRole).isValid());
		QCOMPARE(m->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Track and its sources"));
	}

	void everyTrackAndTheStreamsOne()
	{
		FakeBackend b;
		basic(b);
		b.byName(QStringLiteral("Mic"))->tracks = 0x31; // Track 1, 5 and 6
		b.streamTrack = 2;                            // OBS streams Track 2
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QCOMPARE(children(w, 4), QStringList());
		QCOMPARE(children(w, 5), QStringList{QStringLiteral("Mic")});
		QCOMPARE(children(w, 6), QStringList{QStringLiteral("Mic")});
		const QStringList names = column(w, 0);
		QVERIFY2(names[1].contains(QStringLiteral("stream")) && !names[0].contains(QStringLiteral("stream")), qPrintable(names.join(QLatin1Char('|'))));
	}

	void aTrackIsShownNeverMoved()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		for (int t = 1; t <= 6; t++)
			QVERIFY(!(m->flags(track(w, t)) & (Qt::ItemIsSelectable | Qt::ItemIsDragEnabled)));
		// The cursor on a track (type-ahead "track 2"), then a number key: nothing moves.
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->view()->setFocus();
		p->view()->setCurrentIndex(track(w, 2));
		QVERIFY(p->selectedUuids().isEmpty());
		QTest::keyClick(p->view(), Qt::Key_3);
		QVERIFY(!b.byName(QStringLiteral("Spotify"))->placed);
		QCOMPARE(b.byName(QStringLiteral("BRB music"))->fader, QString());
		QCOMPARE(b.moves, 0);
		// M on a track opens no menu: there's nothing picked to move.
		QTest::keyClick(p->view(), Qt::Key_M);
		QVERIFY(!QApplication::activePopupWidget());
	}

	void aSourceUnderATrackMovesLikeAnywhereElse()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->select({QStringLiteral("track:2/") + uuid(b, "Spotify")});
		QCOMPARE(p->selectedUuids(), QStringList{uuid(b, "Spotify")});
		p->view()->setFocus();
		QTest::keyClick(p->view(), Qt::Key_3);
		QCOMPARE(b.byName(QStringLiteral("Spotify"))->fader, QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("BRB music"))->fader, QString()); // only what was picked
		QVERIFY(w.undo());
		QVERIFY(!b.byName(QStringLiteral("Spotify"))->placed);
		// Picked under two tracks, it moves once.
		p->select({QStringLiteral("track:1/") + uuid(b, "Spotify"), QStringLiteral("track:2/") + uuid(b, "Spotify")});
		QCOMPARE(p->selectedUuids(), QStringList{uuid(b, "Spotify")});
		// A drag from under a track carries that source.
		QAbstractItemModel *m = p->view()->model();
		std::unique_ptr<QMimeData> mime(m->mimeData({m->index(1, 0, track(w, 2))}));
		QCOMPARE(fdr::sourcesFromMime(mime.get()), QStringList{uuid(b, "Spotify")});
		// Dragged from under two tracks at once, it's carried once.
		const QModelIndex under1 = m->index(m->rowCount(track(w, 1)) - 1, 0, track(w, 1)); // Spotify, last under Track 1
		QCOMPARE(under1.data().toString(), QStringLiteral("Spotify  NEW"));
		std::unique_ptr<QMimeData> both(m->mimeData({under1, m->index(1, 0, track(w, 2))}));
		QCOMPARE(fdr::sourcesFromMime(both.get()), QStringList{uuid(b, "Spotify")});
	}

	void whatsPickedAndOpenSurvivesARefresh()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		fdr::SourcesPalette *p = w.sourcesPalette();
		auto *view = qobject_cast<QTreeView *>(p->view());
		QVERIFY(view);
		view->expand(track(w, 2));
		p->select({QStringLiteral("track:2/") + uuid(b, "BRB music")});
		b.add(QStringLiteral("Later"), QStringLiteral("ffmpeg_source")); // anything in OBS changes
		w.refresh();
		QVERIFY(view->isExpanded(track(w, 2)));
		QCOMPARE(p->selectedUuids(), QStringList{uuid(b, "BRB music")});
		// In Sources too.
		QVERIFY(choose(w, QStringLiteral("Sources")));
		p->select({uuid(b, "Mic")});
		w.refresh();
		QCOMPARE(p->selectedUuids(), QStringList{uuid(b, "Mic")});
	}

	// Josh, Dec 8: in All, sources first, then the six tracks.
	void allListsSourcesThenTracks()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("All")));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 11);
		const QStringList names = column(w, 0);
		QVERIFY2(names[0].startsWith(QStringLiteral("Alert Box")) && names[4].startsWith(QStringLiteral("Spotify")) && names[5].startsWith(QStringLiteral("Track 1")) &&
				 names[10].startsWith(QStringLiteral("Track 6")),
			 qPrintable(names.join(QLatin1Char('|'))));
		QCOMPARE(w.sourcesPalette()->view()->model()->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Source or track"));
		// A track still opens to its sources there.
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		QCOMPARE(m->rowCount(m->index(6, 0)), 2); // Track 2: BRB music, Spotify
	}

	void theStatusFiltersListSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("New")));
		QCOMPARE(column(w, 0), (QStringList{QStringLiteral("Alert Box  NEW"), QStringLiteral("Spotify  NEW")}));
		QVERIFY(choose(w, QStringLiteral("Everything else")));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 3);
	}

	void searchFindsATrackByItsSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		w.sourcesPalette()->searchField()->setText(QStringLiteral("spotify"));
		QStringList names = column(w, 0);
		QCOMPARE(names.size(), 2);
		QVERIFY(names[0].startsWith(QStringLiteral("Track 1")) && names[1].startsWith(QStringLiteral("Track 2")));
		QCOMPARE(children(w, 2), QStringList{QStringLiteral("Spotify  NEW")}); // under it, just what was searched for
		w.sourcesPalette()->searchField()->setText(QStringLiteral("track 3"));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 1);
		QCOMPARE(children(w, 1), QStringList{QStringLiteral("Alert Box  NEW")}); // the only row now; its name matched, so all of its sources
	}

	void theYouTubeTrackIsMarkedOnlyWhileSplit()
	{
		FakeBackend b;
		basic(b);
		b.faders = {QStringLiteral("Voice"), QStringLiteral("Game"), QStringLiteral("Music")};
		b.splitFader = QStringLiteral("Music");
		b.youtubeTrack = 3;
		b.byName(QStringLiteral("Spotify"))->placed = true;
		b.byName(QStringLiteral("Spotify"))->fader = QStringLiteral("Music");
		b.byName(QStringLiteral("Spotify"))->platform = QStringLiteral("twitch");
		b.byName(QStringLiteral("Alert Box"))->placed = true;
		b.byName(QStringLiteral("Alert Box"))->fader = QStringLiteral("Music");
		b.byName(QStringLiteral("Alert Box"))->platform = QStringLiteral("youtube");
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QStringList names = column(w, 0);
		QVERIFY2(names[2].contains(QStringLiteral("YouTube")) && names[0].contains(QStringLiteral("Twitch")), qPrintable(names.join(QLatin1Char('|'))));
		b.plan = QStringLiteral("free"); // the split is off: no platform marks
		w.refresh();
		names = column(w, 0);
		QVERIFY2(!names.join(QLatin1Char('|')).contains(QStringLiteral("YouTube")) && names[0].contains(QStringLiteral("stream")), qPrintable(names.join(QLatin1Char('|'))));
	}

	void sourcesTracksOrAllIsKept()
	{
		FakeBackend b;
		basic(b);
		QByteArray state;
		{
			fdr::Window w(&b);
			show(w);
			QVERIFY(choose(w, QStringLiteral("Tracks")));
			// A status filter is for now: it doesn't replace Tracks as what's kept.
			QVERIFY(choose(w, QStringLiteral("New")));
			state = w.saveState();
		}
		{
			fdr::Window w(&b);
			w.restoreState(state);
			show(w);
			QVERIFY2(showBox(w)->currentText().startsWith(QStringLiteral("Tracks")), qPrintable(showBox(w)->currentText()));
			QCOMPARE(w.sourcesPalette()->visibleRows(), 6);
			QVERIFY(choose(w, QStringLiteral("Sources")));
			state = w.saveState();
		}
		{
			fdr::Window w(&b);
			w.restoreState(state);
			show(w);
			QVERIFY2(showBox(w)->currentText().startsWith(QStringLiteral("Sources")), qPrintable(showBox(w)->currentText()));
			QVERIFY(choose(w, QStringLiteral("All")));
			state = w.saveState();
		}
		{
			fdr::Window w(&b);
			w.restoreState(state);
			show(w);
			QCOMPARE(showBox(w)->currentText(), QStringLiteral("All"));
		}
		// Anything unreadable is Sources.
		fdr::Window w(&b);
		w.restoreState(QByteArray("not a state"));
		show(w);
		QVERIFY(showBox(w)->currentText().startsWith(QStringLiteral("Sources")));
	}
};

QTEST_MAIN(SourcesShowTest)
#include "sources-show-test.moc"
