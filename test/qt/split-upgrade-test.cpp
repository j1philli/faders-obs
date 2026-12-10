/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A lane's menu on Free (Josh, Dec 9: "Make it a clickable upgrade option on the ui redesign that
// lands then in the portal to upgrade"): "Two sources: one per platform" is an upgrade offer that
// opens the portal's upgrade page in the browser. Pro and Studio tick it as before; a plan not
// known yet (no key, never online) still greys it out and says why. Against the stand-in plugin,
// which uses the plugin's own split rules (src/split.c).
#include <QtTest/QtTest>
#include <QDesktopServices>
#include <QMenu>

#include "fake-backend.hpp"
#include "ui/lane.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

// Catches what the window opens instead of a browser.
class UrlCatcher : public QObject {
	Q_OBJECT
public:
	QList<QUrl> opened;
	UrlCatcher()
	{
		QDesktopServices::setUrlHandler(QStringLiteral("https"), this, "open");
		QDesktopServices::setUrlHandler(QStringLiteral("http"), this, "open");
	}
	~UrlCatcher() override
	{
		QDesktopServices::unsetUrlHandler(QStringLiteral("https"));
		QDesktopServices::unsetUrlHandler(QStringLiteral("http"));
	}
public slots:
	void open(const QUrl &u) { opened << u; }
};

class SplitUpgradeTest : public QObject {
	Q_OBJECT

	static const QString UPGRADE_URL;
	static const QString PLAIN;
	static const QString OFFER;

	static void basic(FakeBackend &b, const char *plan)
	{
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.add(QStringLiteral("Spotify"), QStringLiteral("ffmpeg_source"), QStringLiteral("Music"));
		b.plan = QString::fromUtf8(plan);
		b.allowance = 3;
		b.youtube = true;
	}
	static QAction *splitAction(QMenu *m)
	{
		for (QAction *a : m->actions())
			if (a->text().startsWith(QStringLiteral("Two sources")))
				return a;
		return nullptr;
	}

private slots:
	void freeOffersTheUpgrade()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "free");
		fdr::Window w(&b);
		for (int lane = 0; lane < 3; lane++) {
			QAction *a = splitAction(w.lane(lane)->laneMenu());
			QVERIFY(a);
			QCOMPARE(a->text(), OFFER);
			QVERIFY2(a->isEnabled(), "Free: the upgrade offer is clickable");
			QVERIFY2(!a->isCheckable(), "Free: an offer, not a box that won't tick");
			QVERIFY(a->toolTip().contains(QStringLiteral("portal")));
		}
		QAction *a = splitAction(w.lane(2)->laneMenu());
		a->trigger();
		QCOMPARE(urls.opened.size(), 1);
		QCOMPARE(urls.opened.first(), QUrl(UPGRADE_URL));
		QVERIFY2(b.splitFader.isEmpty(), "Free: clicking it changes nothing in OBS");
	}

	void freeOffersItOnALockedFaderToo()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "free");
		b.allowance = 2; // Music (the third) is past Free's faders
		fdr::Window w(&b);
		QAction *a = splitAction(w.lane(2)->laneMenu());
		QVERIFY(a);
		QCOMPARE(a->text(), OFFER);
		QVERIFY(a->isEnabled());
		a->trigger();
		QCOMPARE(urls.opened.size(), 1);
		QCOMPARE(urls.opened.first(), QUrl(UPGRADE_URL));
	}

	void proAndStudioTickAsBefore_data()
	{
		QTest::addColumn<QString>("plan");
		QTest::newRow("pro") << QStringLiteral("pro");
		QTest::newRow("studio") << QStringLiteral("studio");
	}
	void proAndStudioTickAsBefore()
	{
		QFETCH(QString, plan);
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "pro");
		b.plan = plan;
		fdr::Window w(&b);
		QAction *a = splitAction(w.lane(2)->laneMenu());
		QVERIFY(a);
		QCOMPARE(a->text(), PLAIN);
		QVERIFY(a->isEnabled());
		QVERIFY(a->isCheckable());
		QVERIFY(!a->isChecked());
		a->trigger();
		QCOMPARE(b.splitFader, QStringLiteral("Music"));
		QVERIFY2(urls.opened.isEmpty(), "Pro and Studio: no browser");
	}

	void unknownPlanStillSaysWhy()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "");
		fdr::Window w(&b);
		QAction *a = splitAction(w.lane(2)->laneMenu());
		QVERIFY(a);
		QCOMPARE(a->text(), PLAIN + QStringLiteral(" (Needs Pro or Studio)"));
		QVERIFY(!a->isEnabled());
		QVERIFY(urls.opened.isEmpty());
	}

	void proWithoutYoutubeStillSaysWhy()
	{
		FakeBackend b;
		basic(b, "pro");
		b.youtube = false;
		fdr::Window w(&b);
		QAction *a = splitAction(w.lane(2)->laneMenu());
		QVERIFY(a);
		QCOMPARE(a->text(), PLAIN + QStringLiteral(" (Connect YouTube to use this)"));
		QVERIFY(!a->isEnabled());
	}
};

const QString SplitUpgradeTest::UPGRADE_URL = QStringLiteral("https://faders.tv/portal/#upgrade");
const QString SplitUpgradeTest::PLAIN = QStringLiteral("Two sources: one per platform");
const QString SplitUpgradeTest::OFFER = QStringLiteral("Two sources: one per platform — Upgrade to Pro or Studio…");

QTEST_MAIN(SplitUpgradeTest)
#include "split-upgrade-test.moc"
