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
#include "debug-dialog.hpp"

#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace fdr {

static const QString SUPPORT = QStringLiteral("hello@faders.tv");

namespace {
QLabel *muted(const QString &text, QWidget *parent)
{
	auto *l = new QLabel(text, parent);
	l->setProperty("muted", true);
	l->setWordWrap(true);
	return l;
}
QString keyHint(QKeySequence::StandardKey k)
{
	return QKeySequence(k).toString(QKeySequence::NativeText);
}
} // namespace

DebugDialog::DebugDialog(Backend *backend, QWidget *parent) : QDialog(parent), backend_(backend)
{
	setWindowTitle(QStringLiteral("Faders debug info"));
	setObjectName(QStringLiteral("debugDialog"));
	setWindowModality(Qt::NonModal); // OBS (and the Faders window) stay usable
	setAttribute(Qt::WA_DeleteOnClose, false);
	setMinimumSize(720, 560);
	chooseFile = [this] {
		const QString name = QStringLiteral("faders-debug-%1.md").arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd-HHmm")));
		return QFileDialog::getSaveFileName(this, QStringLiteral("Save debug info"), QDir::home().filePath(name), QStringLiteral("Markdown (*.md);;Text (*.txt)"));
	};
	openUrl = [](const QUrl &u) { return QDesktopServices::openUrl(u); };

	auto *v = new QVBoxLayout(this);
	v->setContentsMargins(16, 14, 16, 12);
	v->setSpacing(8);
	auto *heading = new QLabel(QStringLiteral("This is everything that will be shared"), this);
	QFont hf = heading->font();
	hf.setBold(true);
	if (hf.pointSizeF() > 0)
		hf.setPointSizeF(hf.pointSizeF() * 1.15);
	heading->setFont(hf);
	v->addWidget(heading);
	v->addWidget(muted(QStringLiteral("Nothing is sent automatically. Copy it or save it, then email it to %1 yourself.").arg(SUPPORT), this));

	auto *toggles = new QHBoxLayout;
	names_ = new QCheckBox(QStringLiteral("Include source and channel names"), this);
	names_->setObjectName(QStringLiteral("names"));
	names_->setChecked(true);
	names_->setToolTip(QStringLiteral("Off: sources, faders and your channel are numbered instead of named."));
	log_ = new QCheckBox(QStringLiteral("Include recent plugin log"), this);
	log_->setObjectName(QStringLiteral("log"));
	log_->setChecked(true);
	toggles->addWidget(names_);
	toggles->addSpacing(16);
	toggles->addWidget(log_);
	toggles->addStretch(1);
	v->addLayout(toggles);
	connect(names_, &QCheckBox::toggled, this, &DebugDialog::rebuild);
	connect(log_, &QCheckBox::toggled, this, &DebugDialog::rebuild);

	removed_ = new QLabel(this);
	removed_->setObjectName(QStringLiteral("removed"));
	removed_->setWordWrap(true);
	removed_->setTextFormat(Qt::RichText);
	removed_->setStyleSheet(QStringLiteral("QLabel#removed { border-left: 4px solid palette(highlight); padding: 6px 10px; }"));
	v->addWidget(removed_);
	error_ = new QLabel(this);
	error_->setObjectName(QStringLiteral("error"));
	error_->setWordWrap(true);
	error_->setStyleSheet(QStringLiteral("QLabel#error { border-left: 4px solid #d6303c; padding: 6px 10px; font-weight: bold; }"));
	error_->hide();
	v->addWidget(error_);

	text_ = new QPlainTextEdit(this);
	text_->setObjectName(QStringLiteral("report"));
	text_->setReadOnly(true);
	text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	text_->setAccessibleName(QStringLiteral("Debug report"));
	text_->setTabChangesFocus(true);
	text_->setLineWrapMode(QPlainTextEdit::WidgetWidth); // as the design: long lines wrap
	v->addWidget(text_, 1);

	auto *metaRow = new QHBoxLayout;
	meta_ = muted(QString(), this);
	meta_->setObjectName(QStringLiteral("meta"));
	metaRow->addWidget(meta_, 1);
	generated_ = muted(QString(), this);
	generated_->setWordWrap(false);
	metaRow->addWidget(generated_);
	auto *refresh = new QPushButton(QStringLiteral("Refresh"), this);
	refresh->setObjectName(QStringLiteral("refresh"));
	refresh->setFlat(true);
	refresh->setAutoDefault(false);
	connect(refresh, &QPushButton::clicked, this, &DebugDialog::rebuild);
	metaRow->addWidget(refresh);
	v->addLayout(metaRow);

	done_ = new QLabel(this);
	done_->setObjectName(QStringLiteral("done"));
	done_->setWordWrap(true);
	done_->setAccessibleName(QStringLiteral("What happened"));
	done_->hide();
	v->addWidget(done_);

	auto *buttons = new QHBoxLayout;
	save_ = new QPushButton(QStringLiteral("Save to file…  %1").arg(keyHint(QKeySequence::Save)), this);
	save_->setObjectName(QStringLiteral("save"));
	save_->setAutoDefault(false);
	connect(save_, &QPushButton::clicked, this, &DebugDialog::save);
	buttons->addWidget(save_);
	email_ = new QPushButton(QStringLiteral("Email %1…").arg(SUPPORT), this);
	email_->setObjectName(QStringLiteral("email"));
	email_->setAutoDefault(false);
	email_->setToolTip(QStringLiteral("Copies the report, then opens a draft to %1 in your mail app. Paste the report into it.").arg(SUPPORT));
	connect(email_, &QPushButton::clicked, this, &DebugDialog::email);
	buttons->addWidget(email_);
	buttons->addStretch(1);
	auto *close = new QPushButton(QStringLiteral("Close"), this);
	close->setObjectName(QStringLiteral("close"));
	close->setAutoDefault(false);
	connect(close, &QPushButton::clicked, this, &QDialog::reject);
	buttons->addWidget(close);
	copy_ = new QPushButton(QStringLiteral("Copy to clipboard  %1").arg(keyHint(QKeySequence::Copy)), this);
	copy_->setObjectName(QStringLiteral("copy"));
	copy_->setProperty("primary", true);
	copy_->setDefault(true); // Enter copies
	connect(copy_, &QPushButton::clicked, this, &DebugDialog::copy);
	buttons->addWidget(copy_);
	v->addLayout(buttons);
	auto *saveKey = new QShortcut(QKeySequence::Save, this);
	connect(saveKey, &QShortcut::activated, this, &DebugDialog::save);
	auto *copyKey = new QShortcut(QKeySequence::Copy, this);
	copyKey->setContext(Qt::WidgetWithChildrenShortcut);
	connect(copyKey, &QShortcut::activated, this, [this] {
		if (text_->hasFocus() && text_->textCursor().hasSelection())
			text_->copy(); // a selection in the preview copies just that
		else
			copy();
	});
	// Tab order (debug-info NOTE): switches → report → Refresh → Save → Email → Close → Copy.
	setTabOrder(names_, log_);
	setTabOrder(log_, text_);
	setTabOrder(text_, refresh);
	setTabOrder(refresh, save_);
	setTabOrder(save_, email_);
	setTabOrder(email_, close);
	setTabOrder(close, copy_);
	rebuild();
}

void DebugDialog::rebuild()
{
	report_ = backend_->debugReport(names_->isChecked(), log_->isChecked());
	const bool ok = report_.ok;
	// Fail closed: nothing shown, nothing to copy, save or send.
	text_->setPlainText(ok ? (report_.text.endsWith(QLatin1Char('\n')) ? report_.text.chopped(1) : report_.text) : QString());
	error_->setText(ok ? QString() : (report_.error.isEmpty() ? QStringLiteral("Couldn't build a safe report.") : report_.error));
	error_->setVisible(!ok);
	copy_->setEnabled(ok);
	save_->setEnabled(ok);
	email_->setEnabled(ok);
	log_->setText(log_->isChecked() && ok ? QStringLiteral("Include recent plugin log (%1 line%2)").arg(report_.logLines).arg(report_.logLines == 1 ? QString() : QStringLiteral("s"))
					      : QStringLiteral("Include recent plugin log"));
	// "Removed before showing: …", from the report's own line.
	const QRegularExpression removedLine(QStringLiteral("Removed before you saw this: ([^\\n]*)\\."));
	const auto m = removedLine.match(report_.text);
	QString removed = m.hasMatch() ? m.captured(1).toHtmlEscaped().replace(QStringLiteral(", "), QStringLiteral(" · ")) : QStringLiteral("nothing needed removing");
	removed_->setText(QStringLiteral("<b>Removed before showing:</b> %1. Stream keys, tokens and web-address secrets are always removed.").arg(removed));
	removed_->setVisible(ok);
	const double kb = report_.text.toUtf8().size() / 1024.0;
	meta_->setText(ok ? QStringLiteral("%1 KB · %2 audio source%3 · read-only").arg(kb, 0, 'f', 1).arg(report_.sources).arg(report_.sources == 1 ? QString() : QStringLiteral("s")) : QString());
	const QDateTime now = QDateTime::currentDateTime();
	generated_->setText(QStringLiteral("Generated %1 (%2 UTC) ·").arg(now.toString(QStringLiteral("HH:mm:ss")), now.toUTC().toString(QStringLiteral("HH:mm:ss"))));
	done_->hide();
}

void DebugDialog::copy()
{
	if (!report_.ok)
		return;
	QGuiApplication::clipboard()->setText(report_.text);
	say(QStringLiteral("✓ Copied. Paste it into an email to %1.").arg(SUPPORT));
}

bool DebugDialog::saveTo(const QString &path)
{
	if (!report_.ok || path.isEmpty())
		return false;
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		say(QStringLiteral("Couldn't save to %1: %2").arg(QDir::toNativeSeparators(path), f.errorString()));
		return false;
	}
	const QByteArray bytes = report_.text.toUtf8(); // the same bytes Copy puts on the clipboard
	const bool ok = f.write(bytes) == bytes.size();
	f.close();
	say(ok ? QStringLiteral("✓ Saved to %1").arg(QDir::toNativeSeparators(path)) : QStringLiteral("Couldn't save all of it to %1.").arg(QDir::toNativeSeparators(path)));
	return ok;
}

void DebugDialog::save()
{
	if (!report_.ok)
		return;
	const QString path = chooseFile ? chooseFile() : QString();
	if (!path.isEmpty())
		saveTo(path);
}

void DebugDialog::email()
{
	if (!report_.ok)
		return;
	// Copy first: the draft only says where to paste it (a report is too big for a mailto: link,
	// and the link would hand it to whatever app handles mailto).
	QGuiApplication::clipboard()->setText(report_.text);
	QUrl url(QStringLiteral("mailto:") + SUPPORT);
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("subject"), QStringLiteral("Faders debug info"));
	q.addQueryItem(QStringLiteral("body"), QStringLiteral("Paste your debug info here."));
	url.setQuery(q);
	const bool opened = openUrl && openUrl(url);
	// Said either way: a missing mail app may not report failure (macOS asks the user instead).
	say(opened ? QStringLiteral("✓ Copied, and a draft to %1 should open: paste the report into it. No mail app? Email it to %1 from wherever you write email.").arg(SUPPORT)
		   : QStringLiteral("✓ Copied. No mail app opened: email it to %1 from wherever you write email.").arg(SUPPORT));
}

void DebugDialog::say(const QString &text)
{
	done_->setText(text);
	done_->show();
}

} // namespace fdr
