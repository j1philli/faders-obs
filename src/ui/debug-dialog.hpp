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
// Debug info… (debug-info/02-preview-dialog.png): exactly what will be shared, before it goes
// anywhere. Names on by default and switchable, the plugin log switchable; Copy (the default),
// Save to file… and Email hello@faders.tv… (copies first, then opens a mail draft to paste into).
// Nothing is ever uploaded. A report that couldn't be made safe isn't shown (fail closed). Copy,
// Save and the preview are the same bytes.
#pragma once
#include "backend.hpp"

#include <QDialog>
#include <QUrl>
#include <functional>

class QCheckBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace fdr {

class DebugDialog : public QDialog {
	Q_OBJECT

public:
	explicit DebugDialog(Backend *backend, QWidget *parent = nullptr);

	// Make the report again (the switches, Refresh).
	void rebuild();
	// Write the report as shown; false if there's none (fail closed) or the file can't be written.
	bool saveTo(const QString &path);
	// Swappable for the tests: where Save writes ("" = cancelled), how a mailto: link is opened,
	// and putting text on the clipboard (false if it didn't take: another app holding it).
	std::function<QString()> chooseFile;
	std::function<bool(const QUrl &)> openUrl;
	std::function<bool(const QString &)> toClipboard;

private:
	void copy();
	void save();
	void email();
	void say(const QString &text);
	bool eventFilter(QObject *watched, QEvent *event) override;

	Backend *backend_;
	DebugReport report_;
	QCheckBox *names_, *log_;
	QLabel *heading_, *removed_, *error_, *meta_, *generated_, *done_;
	QPlainTextEdit *text_;
	QPushButton *copy_, *save_, *email_, *refresh_;
};

} // namespace fdr
