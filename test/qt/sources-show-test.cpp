/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Show in Tools → Faders' Sources list (src/ui/palette.*): Sources (the default), Tracks (OBS's
// audio tracks 1–6, each with the sources ticked for it), or All, then the status filters (New,
// On faders, Everything else), which list sources. A track is a way to pick its sources: moving
// it moves the sources on it now, once; nothing is ever placed by track. The choice of Sources,
// Tracks or All is kept with the window. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAbstractItemView>
#include <QComboBox>
#include <QLineEdit>
#include <QMimeData>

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
	static int rowOf(fdr::Window &w, const QString &text)
	{
		const QStringList names = column(w, 0);
		for (int r = 0; r < names.size(); r++)
			if (names[r].startsWith(text))
				return r;
		return -1;
	}
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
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
		QCOMPARE(items, (QStringList{QStringLiteral("Sources (5)"), QStringLiteral("Tracks (6)"), QStringLiteral("All (11)"), QStringLiteral("New (2)"), QStringLiteral("On faders (2)"),
					     QStringLiteral("Everything else (3)")}));
		QVERIFY(c->currentText().startsWith(QStringLiteral("Sources"))); // the list as it always was
		QCOMPARE(w.sourcesPalette()->visibleRows(), 5);
		QVERIFY2(!column(w, 0).join(QLatin1Char('|')).contains(QStringLiteral("Track")), qPrintable(column(w, 0).join(QLatin1Char('|'))));
		QCOMPARE(c->accessibleName(), QStringLiteral("Show sources, tracks or both"));
	}

	void tracksListsEachObsTrackWithItsSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 6);
		QStringList names = column(w, 0);
		for (int t = 1; t <= 6; t++)
			QVERIFY2(names[t - 1].startsWith(QStringLiteral("Track %1").arg(t)), qPrintable(names.join(QLatin1Char('|'))));
		QVERIFY2(names[0].contains(QStringLiteral("stream")), qPrintable(names[0])); // the one OBS streams
		const QStringList detail = column(w, 1);
		QCOMPARE(detail[0], QStringLiteral("4 sources"));
		QCOMPARE(detail[1], QStringLiteral("2 sources"));
		QCOMPARE(detail[2], QStringLiteral("1 source"));
		QCOMPARE(detail[5], QStringLiteral("no sources"));
		QAbstractItemModel *hm = w.sourcesPalette()->view()->model();
		QCOMPARE(hm->headerData(0, Qt::Horizontal).toString(), QStringLiteral("Track")); // the columns say what they are
		QCOMPARE(hm->headerData(1, Qt::Horizontal).toString(), QStringLiteral("Sources"));
		// A track with nothing on it can't be picked.
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		QVERIFY(!(m->flags(m->index(5, 0)) & Qt::ItemIsSelectable));
		QVERIFY(m->flags(m->index(1, 0)) & Qt::ItemIsSelectable);
		// Its sources, for a screen reader and the tooltip.
		QCOMPARE(m->index(1, 0).data(Qt::AccessibleTextRole).toString(), QStringLiteral("Track 2, 2 sources: BRB music, Spotify"));
		QVERIFY(m->index(1, 0).data(Qt::ToolTipRole).toString().contains(QStringLiteral("Spotify")));
	}

	void allListsTracksThenSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("All")));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 11);
		const QStringList names = column(w, 0);
		QVERIFY(names[5].startsWith(QStringLiteral("Track 6")) && names[6].startsWith(QStringLiteral("Alert Box")));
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
		w.sourcesPalette()->searchField()->setText(QStringLiteral("track 3"));
		QCOMPARE(w.sourcesPalette()->visibleRows(), 1);
	}

	void movingATrackMovesItsSourcesOnce()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		fdr::SourcesPalette *p = w.sourcesPalette();
		p->select({QStringLiteral("track:2")});
		QCOMPARE(p->selectedUuids(), (QStringList{uuid(b, "BRB music"), uuid(b, "Spotify")})); // its sources, now
		p->view()->setFocus();
		QTest::keyClick(p->view(), Qt::Key_3);
		QCOMPARE(b.byName(QStringLiteral("Spotify"))->fader, QStringLiteral("Music"));
		QCOMPARE(b.byName(QStringLiteral("BRB music"))->fader, QStringLiteral("Music"));
		QVERIFY(w.undo()); // one move, one Undo: Spotify is NEW again
		QVERIFY(!b.byName(QStringLiteral("Spotify"))->placed);
		// Nothing follows the track: a source ticked for Track 2 later stays where it is.
		b.add(QStringLiteral("Later"), QStringLiteral("ffmpeg_source"));
		b.byName(QStringLiteral("Later"))->tracks = 0x2;
		w.refresh();
		QVERIFY(!b.byName(QStringLiteral("Later"))->placed);
	}

	void dragFromATrackCarriesItsSources()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		QVERIFY(choose(w, QStringLiteral("Tracks")));
		QAbstractItemModel *m = w.sourcesPalette()->view()->model();
		std::unique_ptr<QMimeData> mime(m->mimeData({m->index(2, 0)}));
		QCOMPARE(fdr::sourcesFromMime(mime.get()), QStringList{uuid(b, "Alert Box")});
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
			state = w.saveState();
		}
		{
			fdr::Window w(&b);
			QVERIFY(w.restoreState(state));
			show(w);
			QVERIFY2(showBox(w)->currentText().startsWith(QStringLiteral("Tracks")), qPrintable(showBox(w)->currentText()));
			QCOMPARE(w.sourcesPalette()->visibleRows(), 6);
			// A status filter is for now, not kept: back to Sources next time.
			QVERIFY(choose(w, QStringLiteral("New")));
			state = w.saveState();
		}
		fdr::Window w(&b);
		QVERIFY(w.restoreState(state));
		show(w);
		QVERIFY2(showBox(w)->currentText().startsWith(QStringLiteral("Sources")), qPrintable(showBox(w)->currentText()));
	}
};

QTEST_MAIN(SourcesShowTest)
#include "sources-show-test.moc"
