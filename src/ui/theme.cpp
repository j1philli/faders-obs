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
