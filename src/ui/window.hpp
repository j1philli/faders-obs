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
// Tools → Faders: a window of its own (not a dock), parented to OBS's main window and never
// modal, so OBS stays usable and live while it's open. There is no OK or Cancel: every change
// applies as it's made, and Close only closes. It's never smaller than the design (the Sources
// palette beside a lane of chips); bigger is fine. Pure Qt: no OBS here (src/ui/frontend.cpp
// connects it to the plugin), so test/qt drives it on Qt's offscreen platform.
#pragma once
#include <QByteArray>
#include <QSize>
#include <QWidget>

class QPushButton;

namespace fdr {

class Window : public QWidget {
	Q_OBJECT

public:
	explicit Window(QWidget *parent = nullptr);

	// The smallest size that shows the whole design; also the minimum size.
	static QSize designSize();
	// Where it is and how big, to keep between runs (opaque bytes; restoreState takes them back
	// and puts the window on a screen that exists now). False: nothing usable, nothing changed.
	QByteArray saveState() const;
	bool restoreState(const QByteArray &state);

signals:
	// Moved, resized, shown or hidden: the host should remember saveState().
	void stateChanged();
	// The settings that aren't in this window yet (key, fader names, what's on each fader).
	void classicSettingsRequested();

protected:
	void moveEvent(QMoveEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	void showEvent(QShowEvent *event) override;
	void hideEvent(QHideEvent *event) override;

private:
	void keepOnScreen();
	QPushButton *close_ = nullptr;
};

} // namespace fdr
