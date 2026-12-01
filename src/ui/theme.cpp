/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * This program is free software; you can redistribute it and/or modify it under the terms of
 * the GNU General Public License as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "theme.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace fdr {

namespace {
// a weighted toward b by t (0 = a, 1 = b).
QColor mix(const QColor &a, const QColor &b, double t)
{
	return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
				float(a.blueF() + (b.blueF() - a.blueF()) * t));
}
QString c(const QColor &q)
{
	return q.name(QColor::HexRgb);
}

// WCAG 2 relative luminance and contrast ratio.
double luminance(const QColor &q)
{
	auto ch = [](double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); };
	return 0.2126 * ch(q.redF()) + 0.7152 * ch(q.greenF()) + 0.0722 * ch(q.blueF());
}
double contrast(const QColor &a, const QColor &b)
{
	const double x = luminance(a), y = luminance(b);
	return (std::max(x, y) + 0.05) / (std::min(x, y) + 0.05);
}
// `fg`, moved toward white (dark themes) or black (light ones) only as far as it takes to read
// against every one of `on` at `need`:1. A theme's own colour where it already does.
QColor readable(QColor fg, std::initializer_list<QColor> on, double need, bool dark)
{
	const QColor to = dark ? QColor(Qt::white) : QColor(Qt::black);
	for (int step = 0; step < 40; step++) {
		double least = 21;
		for (const QColor &bg : on)
			least = std::min(least, contrast(fg, bg));
		if (least >= need)
			break;
		fg = mix(fg, to, 0.06);
	}
	return fg;
}
} // namespace

Theme Theme::from(const QPalette &p)
{
	Theme t;
	t.win = p.color(QPalette::Window);
	t.dark = t.win.lightness() < 128;
	t.base = p.color(QPalette::Base);
	t.text = p.color(QPalette::WindowText);
	t.btn = p.color(QPalette::Button);
	t.alt = t.dark ? mix(t.win, t.base, 0.45) : mix(t.win, t.base, 0.6);
	t.text2 = mix(t.text, t.win, 0.2);
	t.muted = mix(t.text, t.win, t.dark ? 0.45 : 0.4);
	t.border = mix(t.text, t.win, t.dark ? 0.82 : 0.75);
	t.border2 = mix(t.text, t.win, t.dark ? 0.75 : 0.62);
	t.hi = p.color(QPalette::Highlight);
	t.hiText = p.color(QPalette::HighlightedText);
	t.hiSoft = mix(t.win, t.hi, t.dark ? 0.2 : 0.16);
	t.focus = t.dark ? t.hi.lighter(135) : t.hi;
	t.fresh = t.dark ? mix(t.hi, QColor(Qt::white), 0.45) : t.hi.darker(110); // NEW
	t.lock = t.muted;
	t.chip = t.dark ? mix(t.alt, t.btn, 0.45) : t.base;
	t.chipBorder = t.dark ? mix(t.border2, t.text, 0.05) : t.border2;
	t.live = QColor(t.dark ? "#ff4d8d" : "#e0306f");
	t.ok = QColor(t.dark ? "#4cbe7a" : "#1d7a43");
	t.warn = QColor(t.dark ? "#e0a83a" : "#8a5700");
	t.err = QColor(t.dark ? "#ff5c6c" : "#c62833");
	// Every theme reads (test/qt/theme-test.cpp): text 4.5:1, rings, glyphs and meters 3:1, on
	// whatever each sits on. Light themes' pale highlight (Yami Light) would make a ring and NEW
	// you can't see, so those go darker until they read.
	t.muted = readable(t.muted, {t.win, t.alt}, 4.5, t.dark);
	t.lock = readable(t.lock, {t.win, t.alt}, 3, t.dark);
	t.focus = readable(t.focus, {t.win, t.alt, t.chip}, 3, t.dark);
	t.fresh = readable(t.fresh, {t.alt, t.chip}, 4.5, t.dark);
	t.err = readable(t.err, {t.win, t.alt}, 4.5, t.dark);
	t.ok = readable(t.ok, {t.alt}, 3, t.dark);
	t.warn = readable(t.warn, {t.alt}, 3, t.dark);
	t.live = readable(t.live, {QColor(Qt::white)}, 4.5, false); // white LIVE on it: darker
	return t;
}

QString Theme::styleSheet() const
{
	return QStringLiteral(
		       "#statusBar, #settingsPanel { border-bottom: 1px solid %1; }"
		       "#banner { background: %2; border-bottom: 1px solid %1; }"
		       "#feedbackBar { background: %2; border-bottom: 1px solid %1; }"
		       "#palette { border-right: 1px solid %1; }"
		       "QFrame#lane { border: 1px solid %3; border-radius: 4px; background: %4; }"
		       "QFrame#lane[locked=\"true\"], QFrame#lockedGroup { border: 1px dashed %3; border-radius: 4px; background: transparent; }"
		       "QFrame#lane[drop=\"true\"] { border: 2px dashed %5; background: %2; }"
		       "QFrame#slot { border: 1px solid %1; border-radius: 3px; background: transparent; }"
		       "#footer { border-top: 1px solid %1; }"
		       "QLabel#removed { background: %2; border-left: 3px solid %5; padding: 6px 10px; }"
		       "QLabel#error { background: %14; border-left: 3px solid %13; padding: 6px 10px; font-weight: bold; }"
		       "QLabel[hint=\"true\"] { color: %6; }"
		       "QPushButton[primary=\"true\"] QLabel { color: %9; }"
		       "QPushButton#refresh { text-decoration: underline; }"
		       "QPushButton[primary=\"true\"]:disabled { background: transparent; color: %6; border: 1px solid %1; }"
		       "QPushButton[primary=\"true\"] QLabel:disabled { color: %6; }"
		       "QLabel[muted=\"true\"] { color: %6; }"
		       "QLabel[tag=\"new\"] { color: %7; border: 1px solid %7; border-radius: 2px; padding: 0 3px; font-weight: bold; }"
		       "QLabel[tag=\"live\"] { color: white; background: %8; border-radius: 2px; padding: 0 3px; font-weight: bold; }"
		       "QPushButton[primary=\"true\"] { background: %5; color: %9; border: 1px solid %5; border-radius: 3px; padding: 2px 9px; }"
		       "QPushButton[flat=\"true\"], QToolButton[flat=\"true\"] { background: transparent; border: none; color: %10; padding: 0 4px; }"
		       "#confirmBar { background: %11; border-bottom: 1px solid %1; }"
		       "QPushButton#showAll { background: transparent; border: 1px solid %12; border-radius: 3px; padding: 1px 8px; color: %10; }"
		       "QToolButton#settingsToggle { padding: 1px 8px; }"
		       "QPushButton#upgrade { color: %7; text-decoration: underline; }"
		       "#reviewHeader { border-bottom: 1px solid %1; }"
		       "QFrame#reviewRow { border: 1px solid transparent; border-radius: 3px; }")
		.arg(c(border), c(hiSoft), c(border2), c(alt), c(hi), c(muted), c(fresh), c(live), c(hiText))
		.arg(c(text2), c(dark ? QColor("#1d3329") : QColor("#e5f5eb")), c(chipBorder))
		.arg(c(err), c(mix(win, err, dark ? 0.18 : 0.1)));
}

} // namespace fdr
