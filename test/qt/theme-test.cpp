/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders in OBS's themes (src/ui/theme.cpp): Yami, Yami Grey and Yami Light, with the
// palettes OBS 32.2 sets for them (themes/Yami.obt, Yami_Grey.ovt, Yami_Light.ovt). Every colour
// the window derives reads against what it sits on (WCAG: text 4.5:1, body text 7:1, rings and
// meters 3:1), and switching theme while it's open restyles it and its Debug info dialog.
#include <QtTest/QtTest>
#include <QApplication>
#include <QLabel>
#include <QPushButton>

#include "fake-backend.hpp"
#include "ui/debug-dialog.hpp"
#include "ui/theme.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

namespace {
struct ObsTheme {
	const char *name;
	QColor window, base, text, button, highlight, highlightedText;
};
// OBS 32.2.2's palettes: --palette_window = bg_window, base = bg_base, highlight = primary,
// highlightedText = text, button = input_bg.
const ObsTheme THEMES[] = {
	{"Yami", QColor("#1D1F26"), QColor("#272A33"), QColor("#FFFFFF"), QColor("#3C404D"), QColor("#284CB8"), QColor("#FFFFFF")},
	{"Yami Grey", QColor(33, 33, 33), QColor(47, 47, 47), QColor("#FFFFFF"), QColor(67, 67, 67), QColor("#284CB8"), QColor("#FFFFFF")},
	{"Yami Light", QColor(211, 211, 211), QColor(229, 229, 229), QColor("#0A0A0A"), QColor(245, 245, 245), QColor(140, 181, 255), QColor("#0A0A0A")},
};

QPalette paletteOf(const ObsTheme &t)
{
	QPalette p;
	p.setColor(QPalette::Window, t.window);
	p.setColor(QPalette::WindowText, t.text);
	p.setColor(QPalette::Base, t.base);
	p.setColor(QPalette::Text, t.text);
	p.setColor(QPalette::Button, t.button);
	p.setColor(QPalette::ButtonText, t.text);
	p.setColor(QPalette::Highlight, t.highlight);
	p.setColor(QPalette::HighlightedText, t.highlightedText);
	return p;
}

double luminance(const QColor &c)
{
	auto ch = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
	return 0.2126 * ch(c.redF()) + 0.7152 * ch(c.greenF()) + 0.0722 * ch(c.blueF());
}
double contrast(const QColor &a, const QColor &b)
{
	const double x = luminance(a), y = luminance(b);
	return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
} // namespace

class ThemeTest : public QObject {
	Q_OBJECT

private slots:
	void everyColourReads_data()
	{
		QTest::addColumn<int>("theme");
		for (int i = 0; i < int(std::size(THEMES)); i++)
			QTest::newRow(THEMES[i].name) << i;
	}
	void everyColourReads()
	{
		QFETCH(int, theme);
		const fdr::Theme t = fdr::Theme::from(paletteOf(THEMES[theme]));
		struct Pair {
			const char *what;
			QColor fg, bg;
			double need;
		};
		const Pair pairs[] = {
			{"text on the window", t.text, t.win, 7},
			{"text on a lane", t.text, t.alt, 7},
			{"text on a chip", t.text, t.chip, 7},
			{"muted text on the window", t.muted, t.win, 4.5},
			{"muted text on a lane", t.muted, t.alt, 4.5},
			{"NEW on a lane", t.fresh, t.alt, 4.5},
			{"NEW on a chip", t.fresh, t.chip, 4.5},
			{"NEW (Upgrade…) on the window", t.fresh, t.win, 4.5},
			{"NEW on the banner", t.fresh, t.hiSoft, 4.5},
			{"a selected chip's text", t.hiText, t.hi, 4.5},
			{"the focus ring on the window", t.focus, t.win, 3},
			{"the focus ring on a chip", t.focus, t.chip, 3},
			{"the focus ring on a lane", t.focus, t.alt, 3},
			{"LIVE", QColor(Qt::white), t.live, 4.5},
			{"an error", t.err, t.win, 4.5},
			{"a meter (ok) on its track", t.ok, t.border, 3},
			{"a meter (loud) on its track", t.warn, t.border, 3},
			{"a meter (ok) on a lane", t.ok, t.alt, 3},
			{"the lock on a lane", t.lock, t.alt, 3},
		};
		QStringList low;
		static const char *const tones[] = {"neutral", "ok", "warning", "error", "info"};
		for (int i = 0; i < 5; i++) {
			for (const QColor &bg : {t.win, t.toneFill[i]}) {
				const double c = contrast(t.toneEdge[i], bg);
				if (c < 3)
					low << QStringLiteral("the %1 status dot or callout edge %2:1 on %3").arg(QString::fromLatin1(tones[i])).arg(c, 0, 'f', 2).arg(bg.name());
			}
		}
		for (const auto &p : pairs) {
			const double c = contrast(p.fg, p.bg);
			if (c < p.need)
				low << QStringLiteral("%1 %2:1 (needs %3:1: %4 on %5)").arg(QString::fromLatin1(p.what)).arg(c, 0, 'f', 2).arg(p.need).arg(p.fg.name(), p.bg.name());
		}
		QVERIFY2(low.isEmpty(), qPrintable(low.join(QStringLiteral("; "))));
	}

	// A third-party theme between light and dark (a #787878 window): pushing lighter can't get
	// there, so the colours go the other way and still read, rather than washing out.
	void aMidGreyThemeStillReads()
	{
		const fdr::Theme t = fdr::Theme::from(paletteOf({"Mid grey", QColor("#787878"), QColor("#808080"), QColor("#000000"), QColor("#8a8a8a"), QColor("#2a5ad8"), QColor("#ffffff")}));
		QVERIFY2(contrast(t.muted, t.win) >= 4.5, qPrintable(t.muted.name()));
		QVERIFY2(contrast(t.err, t.win) >= 4.5, qPrintable(t.err.name()));
		QVERIFY2(contrast(t.focus, t.win) >= 3, qPrintable(t.focus.name()));
		QVERIFY2(contrast(t.ok, t.border) >= 3, qPrintable(t.ok.name()));
	}

	void switchingThemeRestylesTheOpenWindow()
	{
		FakeBackend b;
		b.add(QStringLiteral("Mic"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		b.plan = QStringLiteral("free"); // a locked fader: its lock glyph has to follow the theme
		b.allowance = 2;
		qApp->setPalette(paletteOf(THEMES[0]));
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		w.openDebugInfo();
		auto *d = w.findChild<fdr::DebugDialog *>();
		QVERIFY(d);
		const QString dark = fdr::Theme::from(paletteOf(THEMES[0])).muted.name();
		const QString light = fdr::Theme::from(paletteOf(THEMES[2])).muted.name();
		QVERIFY(w.styleSheet().contains(dark, Qt::CaseInsensitive));
		// OBS switches theme: a new application palette (and style sheet) while the window is open.
		qApp->setPalette(paletteOf(THEMES[2]));
		QTRY_VERIFY2(w.styleSheet().contains(light, Qt::CaseInsensitive), "the window kept the old theme's colours");
		QVERIFY(!w.styleSheet().contains(dark, Qt::CaseInsensitive));
		// The Debug info dialog follows (it's styled by the window).
		QCOMPARE(d->palette().color(QPalette::Window), THEMES[2].window);
		QVERIFY(d->styleSheet().isEmpty() && d->parentWidget() == &w); // styled by the window's sheet, not one of its own
		// A locked lane's lock glyph is redrawn in the new theme's colour.
		QLabel *lock = nullptr;
		for (QLabel *l : w.findChildren<QLabel *>(QStringLiteral("laneLock")))
			if (!l->pixmap().isNull())
				lock = l;
		QVERIFY(lock); // Music, past the Free plan's two
		{
			const QImage img = lock->pixmap().toImage();
			QColor seen;
			for (int y = 0; y < img.height() && !seen.isValid(); y++)
				for (int x = 0; x < img.width() && !seen.isValid(); x++)
					if (qAlpha(img.pixel(x, y)) == 255)
						seen = img.pixelColor(x, y);
			QVERIFY2(seen.isValid() && contrast(seen, THEMES[2].window) >= 3, qPrintable(seen.name()));
		}
		// And OBS's own "theme changed" (some themes change the style sheet, not the palette).
		w.setStyleSheet(QString());
		w.themeChanged();
		QVERIFY(w.styleSheet().contains(light, Qt::CaseInsensitive));
		qApp->setPalette(QPalette());
	}
};

QTEST_MAIN(ThemeTest)
#include "theme-test.moc"
