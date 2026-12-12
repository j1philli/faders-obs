/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// A lane's menu on Free (Josh, Dec 9: "Make it a clickable upgrade option on the ui redesign that
// lands then in the portal to upgrade"): "Two sources: one per platform" is an upgrade offer for
// the plan that opens it there, and opens that plan's page in the portal: Pro (the pricing page's
// Go Pro, /portal/#upgrade) on an open fader or the fourth, Studio (Go Studio, /portal/#studio) on
// the fifth to eighth. Pro and Studio tick it as before; a plan not known yet (no key, never
// online) still greys it out and says why. Against the stand-in plugin, which uses the plugin's
// own split rules (src/split.c).
#include <QtTest/QtTest>
#include <QDesktopServices>
#include <QLabel>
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

	static const QString PRO_URL, STUDIO_URL;
	static const QString PLAIN;
	static const QString OFFER_PRO, OFFER_STUDIO;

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
			QCOMPARE(a->text(), OFFER_PRO);
			QVERIFY2(a->isEnabled(), "Free: the upgrade offer is clickable");
			QVERIFY2(!a->isCheckable(), "Free: an offer, not a box that won't tick");
			QVERIFY(a->toolTip().contains(QStringLiteral("portal")));
		}
		QAction *a = splitAction(w.lane(2)->laneMenu());
		a->trigger();
		QCOMPARE(urls.opened.size(), 1);
		QCOMPARE(urls.opened.first(), QUrl(PRO_URL));
		QVERIFY2(b.splitFader.isEmpty(), "Free: clicking it changes nothing in OBS");
		// Only the browser: no attempt to tick it, so no refusal either (Grok, #41 review).
		QLabel *feedback = w.findChild<QLabel *>(QStringLiteral("feedback"));
		QVERIFY(feedback);
		QVERIFY2(feedback->text().isEmpty(), qPrintable(feedback->text()));
	}

	// Pro with Music split, then Free (a downgrade): Music keeps its ticked box so it can be
	// unticked; the other faders get the offer (Grok, #41 review).
	void aSplitFaderOnFreeCanStillBeUnticked()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "free");
		b.splitFader = QStringLiteral("Music");
		fdr::Window w(&b);
		QAction *music = splitAction(w.lane(2)->laneMenu());
		QVERIFY(music);
		QCOMPARE(music->text(), PLAIN);
		QVERIFY(music->isCheckable());
		QVERIFY(music->isChecked());
		QVERIFY(music->isEnabled());
		QAction *voice = splitAction(w.lane(0)->laneMenu());
		QVERIFY(voice);
		QVERIFY2(!voice->isEnabled() || voice->text() == OFFER_PRO, qPrintable(voice->text()));
		splitAction(w.lane(2)->laneMenu())->trigger();
		QVERIFY2(b.splitFader.isEmpty(), "unticked");
		QVERIFY(urls.opened.isEmpty());
	}

	// Free opens three faders. The fourth is Pro's, the fifth to eighth Studio's: the offer names the
	// plan that opens that fader, and goes to its page.
	void freeOffersThePlanThatOpensALockedFader()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "free");
		b.faders = {QStringLiteral("Voice"), QStringLiteral("Game"), QStringLiteral("Music"), QStringLiteral("Discord"), QStringLiteral("Co-host")};
		fdr::Window w(&b);
		QAction *pro = splitAction(w.lane(3)->laneMenu());
		QVERIFY(pro);
		QCOMPARE(pro->text(), OFFER_PRO);
		QVERIFY(pro->isEnabled());
		pro->trigger();
		QAction *studio = splitAction(w.lane(4)->laneMenu());
		QVERIFY(studio);
		QCOMPARE(studio->text(), OFFER_STUDIO);
		QVERIFY(studio->isEnabled());
		QVERIFY(!studio->isCheckable());
		studio->trigger();
		QCOMPARE(urls.opened, (QList<QUrl>{QUrl(PRO_URL), QUrl(STUDIO_URL)}));
		QVERIFY(b.splitFader.isEmpty());
	}

	// A menu opened on Free, then the plan changes (bought in the portal while it was open): the
	// offer that's still on screen does nothing (Sol, #41 review).
	void anOfferLeftOpenAfterUpgradingDoesNothing()
	{
		UrlCatcher urls;
		FakeBackend b;
		basic(b, "free");
		fdr::Window w(&b);
		QAction *a = splitAction(w.lane(2)->laneMenu());
		QVERIFY(a);
		QCOMPARE(a->text(), OFFER_PRO);
		b.plan = QStringLiteral("pro");
		w.refresh();
		a->trigger();
		QVERIFY2(urls.opened.isEmpty(), "Pro now: no browser");
		QVERIFY(b.splitFader.isEmpty());
	}

	// The plugin's snapshot JSON as the window reads it: "split_upgrade" names the plan to offer.
	void theSnapshotCarriesThePlanToOffer()
	{
		const fdr::Snapshot s = fdr::Snapshot::fromJson(
			R"({"plan":"free","faders":[{"name":"Voice","split_gate":"Needs Pro or Studio","split_upgrade":"Pro"},)"
			R"({"name":"Co-host","locked":true,"unlock_plan":"Studio","split_gate":"Needs Pro or Studio","split_upgrade":"Studio"},)"
			R"({"name":"Music","split_gate":""}]})");
		QCOMPARE(s.faders.size(), 3);
		QCOMPARE(s.faders[0].splitUpgrade, QStringLiteral("Pro"));
		QCOMPARE(s.faders[1].splitUpgrade, QStringLiteral("Studio"));
		QVERIFY(s.faders[2].splitUpgrade.isEmpty());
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

const QString SplitUpgradeTest::PRO_URL = QStringLiteral("https://faders.tv/portal/#upgrade");
const QString SplitUpgradeTest::STUDIO_URL = QStringLiteral("https://faders.tv/portal/#studio");
const QString SplitUpgradeTest::PLAIN = QStringLiteral("Two sources: one per platform");
const QString SplitUpgradeTest::OFFER_PRO = QStringLiteral("Two sources: one per platform — Upgrade to Pro…");
const QString SplitUpgradeTest::OFFER_STUDIO = QStringLiteral("Two sources: one per platform — Upgrade to Studio…");

QTEST_MAIN(SplitUpgradeTest)
#include "split-upgrade-test.moc"
