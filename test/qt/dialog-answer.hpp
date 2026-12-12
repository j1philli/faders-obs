/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Answers the next modal dialog as a person would: notes its text, clicks the button named. Made
// before the call that opens the dialog; gone (with its timers) at the end of its scope.
#pragma once
#include <QAbstractButton>
#include <QApplication>
#include <QDialog>
#include <QLabel>
#include <QTimer>
#include <memory>

namespace fdr::test {

class DialogAnswer {
public:
	QString text;
	bool shown = false;
	explicit DialogAnswer(const QString &button) : button_(button) { later(0); }

private:
	void later(int ms)
	{
		QTimer::singleShot(ms, context_.get(), [this] { answer(); });
	}
	void answer()
	{
		QWidget *w = QApplication::activeModalWidget();
		if (!w) {
			if (++tries_ < 50)
				later(10);
			return;
		}
		shown = true;
		for (QLabel *l : w->findChildren<QLabel *>())
			text += l->text() + QLatin1Char('\n');
		for (QAbstractButton *b : w->findChildren<QAbstractButton *>())
			if (b->text().remove(QLatin1Char('&')) == button_) {
				b->click();
				return;
			}
		if (auto *d = qobject_cast<QDialog *>(w))
			d->reject();
	}

	QString button_;
	int tries_ = 0;
	std::unique_ptr<QObject> context_ = std::make_unique<QObject>();
};

} // namespace fdr::test
