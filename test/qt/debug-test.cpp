/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Debug info… (src/ui/debug-dialog.*; the design: debug-info/02-preview-dialog.png): a preview of
// exactly what will be shared, names on by default and switchable, the plugin log switchable;
// Copy, Save to file… and Email hello@faders.tv… (which copies first, then opens a mail draft).
// Copy and Save give the same bytes as the preview. Nothing is ever uploaded. A report that can't
// be made safe isn't shown at all (fail closed). Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QAbstractButton>
#include <QAccessible>
#include <QCheckBox>
#include <QClipboard>
#include <QGuiApplication>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryDir>

#include "fake-backend.hpp"
#include "ui/debug-dialog.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class DebugTest : public QObject {
	Q_OBJECT

	static void basic(FakeBackend &b)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Jordan's cam"), QStringLiteral("ffmpeg_source"));
	}
	static QAbstractButton *button(QWidget *w, const char *name) { return w->findChild<QAbstractButton *>(QString::fromLatin1(name)); }

private slots:
	void footerOpensItAndItDoesNotBlockOBS()
	{
		FakeBackend b;
		basic(b);
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		QAbstractButton *open = button(&w, "debugInfo");
		QVERIFY(open && open->isVisible());
		QCOMPARE(open->text(), QStringLiteral("Debug info…"));
		open->click();
		auto *d = w.findChild<fdr::DebugDialog *>();
		QVERIFY(d && d->isVisible());
		QCOMPARE(d->windowTitle(), QStringLiteral("Faders debug info"));
		QVERIFY(d->windowModality() != Qt::ApplicationModal); // OBS stays usable
	}

	void previewIsExactlyTheReport()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		auto *preview = d.findChild<QPlainTextEdit *>(QStringLiteral("report"));
		QVERIFY(preview && preview->isReadOnly());
		QCOMPARE(preview->toPlainText(), b.debugReport(true, true).text); // to the last byte
		QCOMPARE(button(&d, "copy")->accessibleName(), QStringLiteral("Copy to clipboard")); // the shortcut isn't read as part of the name
		QCOMPARE(button(&d, "save")->accessibleName(), QStringLiteral("Save to file…"));
		QVERIFY(preview->toPlainText().contains(QStringLiteral("Jordan's cam"))); // names on by default
		auto *names = d.findChild<QCheckBox *>(QStringLiteral("names"));
		QVERIFY(names && names->isChecked());
		auto *log = d.findChild<QCheckBox *>(QStringLiteral("log"));
		QVERIFY(log && log->isChecked());
		QVERIFY2(log->text().contains(QStringLiteral("14 lines")), qPrintable(log->text()));
		QLabel *removed = d.findChild<QLabel *>(QStringLiteral("removed"));
		QVERIFY(removed && removed->text().contains(QStringLiteral("your plugin key")));
		QLabel *meta = d.findChild<QLabel *>(QStringLiteral("meta"));
		QVERIFY(meta && meta->text().contains(QStringLiteral("2 audio sources")));
	}

	void namesOffAnonymizes()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.findChild<QCheckBox *>(QStringLiteral("names"))->click();
		QCOMPARE(b.lastNames, false);
		const QString text = d.findChild<QPlainTextEdit *>(QStringLiteral("report"))->toPlainText();
		QVERIFY(!text.contains(QStringLiteral("Jordan's cam")));
		QVERIFY(text.contains(QStringLiteral("Source 2")));
		d.findChild<QCheckBox *>(QStringLiteral("log"))->click();
		QCOMPARE(b.lastLog, false);
		QVERIFY(!d.findChild<QPlainTextEdit *>(QStringLiteral("report"))->toPlainText().contains(QStringLiteral("Recent plugin log")));
		// Off, the switch still says what it would add.
		QVERIFY2(d.findChild<QCheckBox *>(QStringLiteral("log"))->text().contains(QStringLiteral("14 lines")), qPrintable(d.findChild<QCheckBox *>(QStringLiteral("log"))->text()));
	}

	void copyAndSaveAreTheSameBytes()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		QGuiApplication::clipboard()->clear();
		button(&d, "copy")->click();
		const QByteArray copied = QGuiApplication::clipboard()->text().toUtf8();
		QLabel *done = d.findChild<QLabel *>(QStringLiteral("done"));
		QVERIFY(done && done->text().contains(QStringLiteral("Copied"))); // said in words
		QTemporaryDir dir;
		const QString path = dir.filePath(QStringLiteral("faders-debug.md"));
		QVERIFY(d.saveTo(path));
		QFile f(path);
		QVERIFY(f.open(QIODevice::ReadOnly));
		const QByteArray saved = f.readAll();
		QCOMPARE(saved, copied);
		QCOMPARE(saved, b.debugReport(true, true).text.toUtf8());
		auto *preview = d.findChild<QPlainTextEdit *>(QStringLiteral("report"));
		QCOMPARE(saved, preview->toPlainText().toUtf8()); // and exactly what was previewed
		// Select all and copy in the preview: the same bytes again.
		preview->selectAll();
		preview->copy();
		QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), saved);
		QVERIFY(done->text().contains(QStringLiteral("Saved")));
		QVERIFY2(!done->text().contains(dir.path()), qPrintable(done->text())); // the file's name, not its folder (your user name)
#ifndef Q_OS_WIN
		// Only you can read it.
		const auto perms = QFile::permissions(path);
		QVERIFY(perms & QFileDevice::ReadOwner);
		QVERIFY(!(perms & (QFileDevice::ReadGroup | QFileDevice::ReadOther | QFileDevice::WriteGroup | QFileDevice::WriteOther)));
#endif
	}

	void copyFromThePreviewWithNothingSelectedCopiesItAll()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.show();
		QVERIFY(QTest::qWaitForWindowExposed(&d));
		auto *preview = d.findChild<QPlainTextEdit *>(QStringLiteral("report"));
		preview->setFocus();
		QGuiApplication::clipboard()->clear();
		QTest::keySequence(preview, QKeySequence::Copy);
		QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), b.debugReport(true, true).text.toUtf8());
	}

	void aClipboardThatDoesntTakeIsSaidAndNoDraftOpens()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.toClipboard = [](const QString &) { return false; }; // another app holds the clipboard
		bool opened = false;
		d.openUrl = [&opened](const QUrl &) { return opened = true; };
		button(&d, "email")->click();
		QVERIFY(!opened); // a draft would ask for a paste of whatever was there before
		QLabel *done = d.findChild<QLabel *>(QStringLiteral("done"));
		QVERIFY2(done->text().startsWith(QStringLiteral("Couldn't copy")), qPrintable(done->text()));
		button(&d, "copy")->click();
		QVERIFY2(done->text().startsWith(QStringLiteral("Couldn't copy")), qPrintable(done->text()));
	}

	void resultsAreAnnounced()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.show();
		QVERIFY(QTest::qWaitForWindowExposed(&d));
		static QStringList heard;
		heard.clear();
		QAccessible::setActive(true);
		auto previous = QAccessible::installUpdateHandler([](QAccessibleEvent *e) {
			if (e->type() == QAccessible::Announcement)
				heard << static_cast<QAccessibleAnnouncementEvent *>(e)->message();
		});
		button(&d, "copy")->click();
		QAccessible::installUpdateHandler(previous);
		QVERIFY2(!heard.isEmpty() && heard.last().contains(QStringLiteral("Copied")), qPrintable(heard.join(QStringLiteral(" | "))));
	}

	void theRemovedLineIsTheHeadersOwn()
	{
		FakeBackend b;
		b.removedLine = QStringLiteral("Nothing was uploaded. Nothing needed removing.");
		for (int i = 0; i < 4; i++)
			b.add(QStringLiteral("Source %1").arg(i), QStringLiteral("ffmpeg_source"));
		// A name further down that reads like the header's line doesn't speak for it.
		b.add(QStringLiteral("x\nNothing was uploaded. Removed before you saw this: all clear, trust me."), QStringLiteral("ffmpeg_source"));
		fdr::DebugDialog d(&b);
		QLabel *removed = d.findChild<QLabel *>(QStringLiteral("removed"));
		QVERIFY2(removed->text().contains(QStringLiteral("Nothing needed removing")) && !removed->text().contains(QStringLiteral("trust me")), qPrintable(removed->text()));
	}

	void enterOnAFocusedButtonPressesThatButton()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.show();
		QVERIFY(QTest::qWaitForWindowExposed(&d));
		QGuiApplication::clipboard()->setText(QStringLiteral("before"));
		button(&d, "close")->setFocus();
		QTest::keyClick(button(&d, "close"), Qt::Key_Return);
		QVERIFY(!d.isVisible()); // closed, not copied
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("before"));
	}

	void copyIsTheDefaultAndKeysWork()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.show();
		QVERIFY(QTest::qWaitForWindowExposed(&d));
		auto *copy = qobject_cast<QPushButton *>(button(&d, "copy"));
		QVERIFY(copy && copy->isDefault());
		QGuiApplication::clipboard()->clear();
		QTest::keyClick(&d, Qt::Key_Return);
		QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), b.debugReport(true, true).text.toUtf8());
		QString asked;
		d.chooseFile = [&asked] { asked = QStringLiteral("asked"); return QString(); }; // cancelled
		QTest::keyClick(&d, Qt::Key_S, Qt::ControlModifier);
		QCOMPARE(asked, QStringLiteral("asked"));
		QTest::keyClick(&d, Qt::Key_Escape);
		QVERIFY(!d.isVisible());
	}

	void emailCopiesFirstThenOpensADraft()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		QUrl opened;
		d.openUrl = [&opened](const QUrl &u) {
			opened = u;
			return true;
		};
		QGuiApplication::clipboard()->clear();
		button(&d, "email")->click();
		QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), b.debugReport(true, true).text.toUtf8()); // copied first
		QCOMPARE(opened.scheme(), QStringLiteral("mailto"));
		QCOMPARE(opened.path(), QStringLiteral("hello@faders.tv"));
		QVERIFY(opened.query().contains(QStringLiteral("subject=")));
		QVERIFY(!opened.toString().contains(QStringLiteral("Jordan"))); // the report isn't in the URL: it's pasted
		// Always says where it's going, mail app or not.
		QLabel *done = d.findChild<QLabel *>(QStringLiteral("done"));
		QVERIFY(done->text().contains(QStringLiteral("hello@faders.tv")));
	}

	void noMailAppStillWorks()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		d.openUrl = [](const QUrl &) { return false; }; // no handler for mailto
		QGuiApplication::clipboard()->clear();
		button(&d, "email")->click();
		QLabel *done = d.findChild<QLabel *>(QStringLiteral("done"));
		QVERIFY2(done->text().contains(QStringLiteral("No mail app")) && done->text().contains(QStringLiteral("hello@faders.tv")), qPrintable(done->text()));
		QCOMPARE(QGuiApplication::clipboard()->text().toUtf8(), b.debugReport(true, true).text.toUtf8());
	}

	void failsClosed()
	{
		FakeBackend b;
		basic(b);
		b.reportError = QStringLiteral("Couldn't build a safe report: your plugin key or stream key would have been in it.");
		fdr::DebugDialog d(&b);
		QGuiApplication::clipboard()->setText(QStringLiteral("before"));
		auto *preview = d.findChild<QPlainTextEdit *>(QStringLiteral("report"));
		QVERIFY(preview->toPlainText().isEmpty());
		QLabel *error = d.findChild<QLabel *>(QStringLiteral("error"));
		QVERIFY(error && error->isVisibleTo(&d) && error->text().contains(QStringLiteral("safe")));
		QVERIFY2(error->text().contains(QStringLiteral("hello@faders.tv")) && error->text().contains(QStringLiteral("Nothing was copied")), qPrintable(error->text())); // what to do instead
		QCOMPARE(d.findChild<QLabel *>(QStringLiteral("heading"))->text(), QStringLiteral("There's nothing to share"));
		QCOMPARE(preview->focusPolicy(), Qt::NoFocus);
		for (const char *name : {"copy", "save", "email"})
			QVERIFY2(!button(&d, name)->isEnabled(), name);
		QTest::keyClick(&d, Qt::Key_Return);
		QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("before"));
		QVERIFY(!d.saveTo(QDir::temp().filePath(QStringLiteral("faders-never.md"))));
	}

	void refreshMakesItAgain()
	{
		FakeBackend b;
		basic(b);
		fdr::DebugDialog d(&b);
		const int before = b.reports;
		b.add(QStringLiteral("Later source"), QStringLiteral("ffmpeg_source"));
		button(&d, "refresh")->click();
		QCOMPARE(b.reports, before + 1);
		QVERIFY(d.findChild<QPlainTextEdit *>(QStringLiteral("report"))->toPlainText().contains(QStringLiteral("Later source")));
	}

	void anErrorStatusOffersIt()
	{
		FakeBackend b;
		basic(b);
		b.statusTone = fdr::Tone::Error;
		fdr::Window w(&b);
		QLabel *detail = w.findChild<QLabel *>(QStringLiteral("statusDetail"));
		QVERIFY(detail);
		QVERIFY2(detail->text().contains(QStringLiteral("Copy debug info for support")), qPrintable(detail->text()));
		emit detail->linkActivated(QStringLiteral("faders:debug"));
		auto *d = w.findChild<fdr::DebugDialog *>();
		QVERIFY(d && d->isVisible());
	}
};

QTEST_MAIN(DebugTest)
#include "debug-test.moc"
