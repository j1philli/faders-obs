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
// One source in a lane: its name and a ✕ that sends it to Everything else (on a fader's lane); or a
// track's label at the top of its box ("Track 3", ✕ takes the track off). Right-click, M, Shift+F10 or the Menu key open Move to….
// Painted by hand (hundreds of these stay cheap); colours come from the palette, so they follow
// OBS's theme.
#pragma once
#include <QWidget>

class QAccessibleInterface;

namespace fdr {

// For QAccessible::installFactory (Window does it): a chip as a selectable list item.
QAccessibleInterface *chipAccessible(const QString &className, QObject *object);

class Chip : public QWidget {
	Q_OBJECT

public:
	Chip(const QString &uuid, QWidget *parent = nullptr);

	QString uuid() const { return uuid_; }
	QString text() const { return text_; }
	bool isSelected() const { return selected_; }
	bool heading() const { return uuid_.startsWith(QLatin1String("track:")); } // a track's box label
	// Its source's level (0…1 on the meter scale), as a thin line along its bottom edge.
	double meterLevel() const { return meter_; }
	void setMeterLevel(double level);
	void setSelected(bool on);
	// Its name, whether ✕ is offered and where it plays (for the spoken name).
	void set(const QString &text, bool removable, const QString &where);
	// Mark the part of the name a lane filter matched ("" = none).
	void setHighlight(const QString &match);

	QSize sizeHint() const override;
	QSize minimumSizeHint() const override { return sizeHint(); }

signals:
	void menuRequested(const QString &uuid, const QPoint &globalPos);
	void removeRequested(const QString &uuid);
	// A click (Ctrl/⌘ toggles, Shift selects a range), Space, or an arrow (dx, dy; Shift extends).
	void clicked(const QString &uuid, Qt::KeyboardModifiers modifiers);
	void toggleRequested(const QString &uuid);
	void navigate(const QString &uuid, int dx, int dy, bool extend);
	void selectAllRequested(const QString &uuid);
	// Pressed and moved far enough: the window starts a drag.
	void dragRequested(const QString &uuid);

protected:
	void paintEvent(QPaintEvent *) override;
	void mousePressEvent(QMouseEvent *) override;
	void mouseReleaseEvent(QMouseEvent *) override;
	void mouseMoveEvent(QMouseEvent *) override;
	void keyPressEvent(QKeyEvent *) override;
	void contextMenuEvent(QContextMenuEvent *) override;
	void enterEvent(QEnterEvent *) override;
	void leaveEvent(QEvent *) override;
	void changeEvent(QEvent *) override;

private:
	QRect removeRect() const;
	void updateAccessibleName();

	QString uuid_, text_, where_, match_;
	bool removable_ = false, hover_ = false, pressedRemove_ = false, selected_ = false;
	QPoint pressPos_;
	bool pressed_ = false;
	double meter_ = 0;
	QString meterWords_;
};

} // namespace fdr
