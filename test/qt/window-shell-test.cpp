/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders' window, as a window (src/ui/window.hpp): no OBS, Qt's offscreen platform.
// It's a window, not a dock and not a dialog that blocks OBS; it has a Close button and nothing
// that looks like it could undo a change (no OK, Cancel or Apply); it's never smaller than the
// design; and it comes back where it was, on a screen.
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QPointer>
#include <QScreen>

#include "fake-backend.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class WindowShellTest : public QObject {
	Q_OBJECT

private:
	static QStringList buttonTexts(const QWidget &w)
	{
		QStringList texts;
		for (auto *b : w.findChildren<QAbstractButton *>())
			texts << b->text().remove('&');
		return texts;
	}

private slots:
	void offscreenTestEnvironment()
	{
		if (QGuiApplication::platformName() != QStringLiteral("offscreen"))
			QSKIP("Only the offscreen test runner sets up a virtual display");
		QCOMPARE(QGuiApplication::primaryScreen()->size(), QSize(1920, 1080));
		QVERIFY2(!QFontDatabase::families().isEmpty(), "No fonts available for text layout");
	}

	void isAWindowNotADock()
	{
		QWidget main;
		FakeBackend b;
		fdr::Window w(&b, &main);
		QCOMPARE(w.windowTitle(), QStringLiteral("Faders"));
		QVERIFY(w.isWindow());
		QVERIFY(!qobject_cast<QDockWidget *>(&w));
		QVERIFY(!w.parentWidget() || w.parentWidget() == &main);
		QVERIFY(main.findChildren<QDockWidget *>().isEmpty());
	}

	void doesNotBlockObs()
	{
		QWidget main;
		FakeBackend b;
		fdr::Window w(&b, &main);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		QCOMPARE(w.windowModality(), Qt::NonModal);
		QVERIFY(!QApplication::activeModalWidget());
		QVERIFY(main.isEnabled());
	}

	// Josh, Dec 1: "Close only / changes apply immediately".
	void closeIsTheOnlyWayOut()
	{
		FakeBackend b;
		fdr::Window w(&b);
		const QStringList texts = buttonTexts(w);
		QVERIFY2(texts.contains(QStringLiteral("Close")), qPrintable(texts.join(", ")));
		for (const char *banned : {"OK", "Cancel", "Apply", "Discard", "Save", "Defaults", "Reset"})
			QVERIFY2(!texts.contains(QString::fromLatin1(banned)), banned);
		for (auto *box : w.findChildren<QDialogButtonBox *>())
			for (auto *b : box->buttons()) {
				const auto role = box->buttonRole(b);
				QVERIFY2(role != QDialogButtonBox::AcceptRole && role != QDialogButtonBox::ApplyRole && role != QDialogButtonBox::ResetRole &&
						 role != QDialogButtonBox::DestructiveRole && role != QDialogButtonBox::RejectRole,
					 qPrintable(b->text()));
			}
	}

	void closeHidesAndKeepsTheWindow()
	{
		FakeBackend b;
		QPointer<fdr::Window> w = new fdr::Window(&b);
		w->show();
		QVERIFY(QTest::qWaitForWindowExposed(w.data()));
		QAbstractButton *close = nullptr;
		for (auto *b : w->findChildren<QAbstractButton *>())
			if (b->text().remove('&') == QStringLiteral("Close"))
				close = b;
		QVERIFY(close);
		QTest::mouseClick(close, Qt::LeftButton);
		QVERIFY(!w->isVisible());
		QVERIFY(!w.isNull()); // reopened by Tools → Faders, same window
		delete w.data();
	}

	// Josh, Dec 1: "don't degrade the design or ux just to make it resizable".
	void neverSmallerThanTheDesign()
	{
		FakeBackend b;
		fdr::Window w(&b);
		const QSize design = fdr::Window::designSize();
		QVERIFY(design.width() >= 880); // the Sources palette plus a lane of chips (c-refined-1)
		QVERIFY(design.height() >= 600);
		QVERIFY(w.minimumWidth() >= design.width());
		QVERIFY(w.minimumHeight() >= design.height());
		w.resize(300, 200);
		QVERIFY(w.width() >= design.width());
		QVERIFY(w.height() >= design.height());
	}

	void comesBackWhereItWas()
	{
		const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
		QByteArray saved;
		QRect was;
		{
			FakeBackend b;
		fdr::Window w(&b);
			w.show();
			QVERIFY(QTest::qWaitForWindowExposed(&w));
			w.setGeometry(QRect(avail.left() + 40, avail.top() + 60, fdr::Window::designSize().width() + 50, fdr::Window::designSize().height() + 30));
			QCoreApplication::processEvents();
			was = w.geometry();
			saved = w.saveState();
			QVERIFY(!saved.isEmpty());
		}
		FakeBackend b2;
		fdr::Window again(&b2);
		QVERIFY(again.restoreState(saved));
		again.show();
		QVERIFY(QTest::qWaitForWindowExposed(&again));
		QCOMPARE(again.geometry().size(), was.size());
		QCOMPARE(again.geometry().topLeft(), was.topLeft());
	}

	// A window saved on a monitor that's gone comes back on one that's there.
	void comesBackOnAScreen()
	{
		QByteArray saved;
		{
			FakeBackend b;
		fdr::Window w(&b);
			w.show();
			QVERIFY(QTest::qWaitForWindowExposed(&w));
			w.move(40000, 30000);
			QCoreApplication::processEvents();
			saved = w.saveState();
		}
		FakeBackend b2;
		fdr::Window again(&b2);
		again.restoreState(saved);
		again.show();
		QVERIFY(QTest::qWaitForWindowExposed(&again));
		bool on_a_screen = false;
		for (QScreen *s : QGuiApplication::screens())
			on_a_screen = on_a_screen || s->availableGeometry().contains(again.frameGeometry());
		QVERIFY2(on_a_screen, qPrintable(QStringLiteral("%1,%2").arg(again.x()).arg(again.y())));
	}

	// Mostly off the edge (a monitor arrangement changed): the whole window, title bar included,
	// comes back on the screen.
	void comesBackWholeWhenHalfOff()
	{
		const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
		QByteArray saved;
		{
			FakeBackend b;
			fdr::Window w(&b);
			w.show();
			QVERIFY(QTest::qWaitForWindowExposed(&w));
			w.move(avail.right() - 200, avail.top() - 40);
			QCoreApplication::processEvents();
			saved = w.saveState();
		}
		FakeBackend b2;
		fdr::Window again(&b2);
		again.restoreState(saved);
		again.show();
		QVERIFY(QTest::qWaitForWindowExposed(&again));
		QVERIFY2(avail.contains(again.frameGeometry()), qPrintable(QStringLiteral("%1,%2 %3x%4").arg(again.x()).arg(again.y()).arg(again.width()).arg(again.height())));
	}

	// A size saved smaller than the design (an older build, a hand-edited file) comes back at the design size.
	void undersizedStateComesBackAtTheDesign()
	{
		QWidget plain;
		plain.resize(400, 300);
		plain.move(50, 50);
		plain.show();
		QVERIFY(QTest::qWaitForWindowExposed(&plain));
		// The window's state: {"geometry": base64, "show": …} (sources-show-test has the rest).
		const QByteArray small = QStringLiteral("{\"geometry\":\"%1\"}").arg(QString::fromLatin1(plain.saveGeometry().toBase64())).toUtf8();
		FakeBackend b;
		fdr::Window w(&b);
		QVERIFY(w.restoreState(small));
		QVERIFY(w.width() >= fdr::Window::designSize().width());
		QVERIFY(w.height() >= fdr::Window::designSize().height());
	}

	void garbageStateIsIgnored()
	{
		FakeBackend b;
		fdr::Window w(&b);
		QVERIFY(!w.restoreState(QByteArray("not a geometry")));
		QVERIFY(!w.restoreState(QByteArray()));
		QVERIFY(w.width() >= fdr::Window::designSize().width());
	}

	// Moving or resizing it is remembered without a click: the host is told to save.
	void tellsTheHostToSave()
	{
		FakeBackend b;
		fdr::Window w(&b);
		QSignalSpy spy(&w, &fdr::Window::stateChanged);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		spy.clear();
		w.resize(w.width() + 20, w.height() + 20);
		QTRY_VERIFY(spy.count() > 0);
		spy.clear();
		w.move(w.x() + 30, w.y() + 30);
		QTRY_VERIFY(spy.count() > 0);
		spy.clear();
		w.hide();
		QVERIFY(spy.count() > 0);
	}
};

QTEST_MAIN(WindowShellTest)
#include "window-shell-test.moc"
