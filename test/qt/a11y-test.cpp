/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders for screen readers and the keyboard (src/ui/): what a chip and a lane header are
// (a selectable list item; a button that opens and closes), what a move says out loud (Undo and
// refusals too), and a focus ring you can see. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAccessible>
#include <QAccessibleActionInterface>
#include <QAccessibleInterface>
#include <QLabel>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

namespace {
QStringList heard;
QList<QAccessible::AnnouncementPoliteness> politeness;
QList<QPair<QObject *, QAccessible::State>> stateChanges;
void listen(QAccessibleEvent *e)
{
	if (e->type() == QAccessible::Announcement) {
		auto *a = static_cast<QAccessibleAnnouncementEvent *>(e);
		heard << a->message();
		politeness << a->politeness();
	}
	if (e->type() == QAccessible::StateChanged)
		stateChanges << qMakePair(e->object(), static_cast<QAccessibleStateChangeEvent *>(e)->changedStates());
}
bool stateChanged(QObject *o, std::nullptr_t)
{
	for (const auto &c : stateChanges)
		if (c.first == o)
			return true;
	return false;
}
// Pixels that differ between two grabs of the same widget.
int differing(const QImage &a, const QImage &b)
{
	if (a.size() != b.size())
		return a.width() * a.height();
	int n = 0;
	for (int y = 0; y < a.height(); y++)
		for (int x = 0; x < a.width(); x++)
			n += a.pixel(x, y) != b.pixel(x, y);
	return n;
}
} // namespace

class A11yTest : public QObject {
	Q_OBJECT

	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Game Capture"), QStringLiteral("ffmpeg_source"), QStringLiteral("Game"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"));
	}
	static QString uuid(FakeBackend &b, const char *name) { return b.byName(QString::fromUtf8(name))->uuid; }
	static void show(fdr::Window &w)
	{
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
	}

private slots:
	void initTestCase()
	{
		QAccessible::setActive(true);
		QAccessible::installUpdateHandler(listen);
	}

	void aChipIsASelectableListItem()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		QVERIFY(mic);
		QAccessibleInterface *a = QAccessible::queryAccessibleInterface(mic);
		QVERIFY(a);
		QCOMPARE(a->role(), QAccessible::ListItem);
		QVERIFY(a->text(QAccessible::Name).startsWith(QStringLiteral("Mic")));
		QVERIFY(a->state().selectable);
		QVERIFY(a->state().focusable);
		QVERIFY(!a->state().selected);
		stateChanges.clear();
		mic->setSelected(true);
		QVERIFY(a->state().selected); // a state, not only words in the name
		QVERIFY(!stateChanges.isEmpty() && stateChanges.last().first == mic && stateChanges.last().second.selected); // and screen readers are told
		// Its actions: press selects it, the menu moves it.
		QAccessibleActionInterface *act = a->actionInterface();
		QVERIFY(act);
		QVERIFY(act->actionNames().contains(QAccessibleActionInterface::toggleAction()));
		QVERIFY(act->actionNames().contains(QAccessibleActionInterface::showMenuAction()));
		QVERIFY(act->actionNames().contains(QAccessibleActionInterface::pressAction())); // Windows' Invoke
		w.clearSelection();
		act->doAction(QAccessibleActionInterface::toggleAction());
		QCOMPARE(w.selectedChips(), QStringList{uuid(b, "Mic")});
		w.clearSelection();
		act->doAction(QAccessibleActionInterface::pressAction());
		QCOMPARE(w.selectedChips(), QStringList{uuid(b, "Mic")});
	}

	void aLaneHeaderOpensAndCloses()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		fdr::Lane *voice = w.lane(0);
		QAccessibleInterface *a = QAccessible::queryAccessibleInterface(voice->header());
		QVERIFY(a);
		QCOMPARE(a->role(), QAccessible::Button);
		QVERIFY2(a->text(QAccessible::Name).contains(QStringLiteral("Voice")), qPrintable(a->text(QAccessible::Name)));
		QVERIFY(a->state().expandable);
		QCOMPARE(bool(a->state().expanded), voice->expanded());
		QCOMPARE(bool(a->state().collapsed), !voice->expanded());
		const bool was = voice->expanded();
		QVERIFY(a->actionInterface());
		stateChanges.clear();
		a->actionInterface()->doAction(QAccessibleActionInterface::pressAction());
		QCOMPARE(voice->expanded(), !was);
		QCOMPARE(bool(a->state().expanded), !was);
		QVERIFY(stateChanged(voice->header(), nullptr)); // screen readers are told it opened or closed
	}

	void aMoveIsSaidOutLoud()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		heard.clear();
		QVERIFY(w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:Music")));
		QVERIFY2(!heard.isEmpty() && heard.last().contains(QStringLiteral("Spotify")) && heard.last().contains(QStringLiteral("Music")), qPrintable(heard.join(QStringLiteral(" | "))));
		QCOMPARE(heard.last(), w.findChild<QLabel *>(QStringLiteral("lastMove"))->text()); // what the bar says
		QCOMPARE(heard.size(), 1); // once
		QCOMPARE(politeness.last(), QAccessible::AnnouncementPoliteness::Polite);
		heard.clear();
		QVERIFY(w.undo());
		QVERIFY2(!heard.isEmpty() && heard.last().startsWith(QStringLiteral("Undone")), qPrintable(heard.join(QStringLiteral(" | "))));
		// A refused move says why.
		heard.clear();
		QVERIFY(!w.moveSources({uuid(b, "Spotify")}, QStringLiteral("f:No such fader")));
		QVERIFY2(!heard.isEmpty() && heard.last() == w.findChild<QLabel *>(QStringLiteral("feedback"))->text(), qPrintable(heard.join(QStringLiteral(" | "))));
		QCOMPARE(politeness.last(), QAccessible::AnnouncementPoliteness::Assertive);
		// Part moved, part refused: one announcement with both, so the refusal doesn't cut off the move.
		heard.clear();
		QVERIFY(!w.moveSources({uuid(b, "Spotify"), QStringLiteral("no-such-uuid")}, QStringLiteral("f:Music")));
		QVERIFY2(heard.size() == 1 && heard[0].contains(QStringLiteral("Spotify")) && heard[0].contains(QStringLiteral("Not moved")), qPrintable(heard.join(QStringLiteral(" | "))));
	}

	void focusHasARingYouCanSee()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		show(w);
		w.activateWindow();
		fdr::Chip *mic = w.lane(0)->chip(uuid(b, "Mic"));
		QWidget *header = w.lane(0)->header();
		for (QWidget *it : {static_cast<QWidget *>(mic), header}) {
			w.setFocus();
			QTest::qWait(10);
			const QImage before = it->grab().toImage();
			it->setFocus(Qt::TabFocusReason);
			QTRY_VERIFY(it->hasFocus());
			const QImage after = it->grab().toImage();
			// A ring all the way round: at least the widget's perimeter changes.
			QVERIFY2(differing(before, after) >= it->width() + it->height(), it->objectName().toLatin1());
		}
	}
};

QTEST_MAIN(A11yTest)
#include "a11y-test.moc"
