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
// The window's look (the c-refined mockups' tokens: c-refined/src/qt.css), worked out from the
// palette OBS's theme sets, so Yami, Grey and Light (and any other theme) carry over: the mockups'
// Yami colours are what this gives under Yami. Nothing here is a fixed colour except the status
// tones and LIVE.
#pragma once
#include <QColor>
#include <QPalette>
#include <QString>

namespace fdr {

struct Theme {
	bool dark = true;
	QColor win, base, alt, btn, text, text2, muted, border, border2, hi, hiSoft, hiText, focus, fresh, lock, chip, chipBorder, live, ok, warn, err;

	static Theme from(const QPalette &p);
	// The window's style sheet: frames, bars, lanes and tags, by object name.
	QString styleSheet() const;
};

} // namespace fdr
