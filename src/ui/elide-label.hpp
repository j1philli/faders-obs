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
#pragma once
#include <QLabel>
#include <QPainter>

namespace fdr {

// A one-line label that shortens its text with "…" instead of pushing the lane wider.
class ElideLabel : public QLabel {
public:
	explicit ElideLabel(QWidget *parent, Qt::TextElideMode mode = Qt::ElideRight) : QLabel(parent), mode_(mode)
	{
		setTextFormat(Qt::PlainText);
	}

	// A source name or checkmark may use a taller fallback font. Reserve one line of
	// the UI font regardless of the current text, including an empty status line.
	QSize minimumSizeHint() const override { return QSize(0, fontMetrics().height()); }
	QSize sizeHint() const override { return QSize(QLabel::sizeHint().width(), fontMetrics().height()); }

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		p.setPen(palette().color(foregroundRole()));
		const QString shown = fontMetrics().elidedText(text(), mode_, contentsRect().width());
		p.drawText(contentsRect(), int(alignment()) | Qt::TextSingleLine, shown);
		setToolTip(shown == text() ? QString() : text());
	}

private:
	Qt::TextElideMode mode_;
};

} // namespace fdr
