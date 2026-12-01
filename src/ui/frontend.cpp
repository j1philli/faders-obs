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
// Tools → Faders' window inside OBS: parented to OBS's main window (so it follows OBS's theme
// and stays with OBS), created on first use, never registered as a dock.
#include "frontend.h"
#include "window.hpp"
#include "obs-backend.hpp"

#include <obs-frontend-api.h>

#include <QApplication>
#include <QPointer>
#include <QThread>
#include <QTimer>

namespace {
fdr_window_host host_copy;
const fdr_window_host *host;
QPointer<fdr::Window> window;
QPointer<fdr::ObsBackend> backend;
QPointer<QTimer> save_timer;

void save_now()
{
	if (window && host && host->set_state)
		host->set_state(window->saveState().toBase64().constData());
}
} // namespace

extern "C" bool fdr_window_init(const struct fdr_window_host *h)
{
	if (!qApp || !obs_frontend_get_main_window())
		return false;
	host_copy = *h;
	host = &host_copy;
	return true;
}

static fdr::Window *ensure_window()
{
	if (!host)
		return nullptr;
	if (!window) {
		auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
		backend = new fdr::ObsBackend(main);
		window = new fdr::Window(backend, main);
		const char *state = host->get_state ? host->get_state() : nullptr;
		if (state && *state)
			window->restoreState(QByteArray::fromBase64(QByteArray(state)));
		// Moving or resizing fires many events: remember the last one, half a second later.
		save_timer = new QTimer(window);
		save_timer->setSingleShot(true);
		save_timer->setInterval(500);
		QObject::connect(save_timer, &QTimer::timeout, save_now);
		QObject::connect(window, &fdr::Window::stateChanged, save_timer, qOverload<>(&QTimer::start));
	}
	return window;
}

static void raise(fdr::Window *w)
{
	if (w->isMinimized())
		w->showNormal(); // Tools → Faders brings back a minimized window
	w->show();
	w->raise();
	w->activateWindow();
}

extern "C" void fdr_window_show(void)
{
	if (fdr::Window *w = ensure_window()) {
		w->refresh();
		w->showLanes(); // Tools → Faders opens on the faders; Place your sources is a click away
		raise(w);
	}
}

extern "C" void fdr_window_show_review(void)
{
	if (fdr::Window *w = ensure_window()) {
		w->refresh();
		if (w->snapshot().newCount() > 0)
			w->showReview();
		raise(w);
	}
}

extern "C" void fdr_window_changed(void)
{
	// Only a window that exists reads the model; one opened later reads it then.
	if (backend && window && window->isVisible())
		backend->notify();
}

extern "C" void fdr_window_theme_changed(void)
{
	if (window)
		window->themeChanged();
}

extern "C" bool fdr_window_visible(void)
{
	return window && window->isVisible();
}

extern "C" void fdr_window_shutdown(void)
{
	// OBS quits on its UI thread; a script delivering a frontend event from another thread
	// (faders_frontend_event) must not delete widgets under Qt's feet.
	if (qApp && QThread::currentThread() != qApp->thread())
		return;
	if (window) {
		save_now();
		delete window.data();
	}
	delete backend.data();
	fdr::Window::uninstallAccessibility();
	host = nullptr;
}
