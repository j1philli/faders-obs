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

#include <QAccessible>
#include <QCheckBox>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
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
// A button whose label ends in its shortcut, the shortcut quieter (as the design); screen readers
// get the label alone (the shortcut is announced by the platform).
QPushButton *hintButton(const QString &label, const QString &hint, QWidget *parent)
{
	auto *b = new QPushButton(parent);
	b->setAccessibleName(label);
	auto *h = new QHBoxLayout(b);
	h->setContentsMargins(12, 0, 12, 0);
	h->setSpacing(6);
	auto *text = new QLabel(label, b);
	auto *key = new QLabel(hint, b);
	key->setProperty("hint", true);
	QFont kf = key->font();
	if (kf.pointSizeF() > 0)
		kf.setPointSizeF(kf.pointSizeF() * 0.9);
	key->setFont(kf);
	for (QLabel *l : {text, key}) {
		l->setAttribute(Qt::WA_TransparentForMouseEvents);
		l->setAlignment(Qt::AlignCenter);
		h->addWidget(l);
	}
	b->setMinimumWidth(h->sizeHint().width() + 8);
	return b;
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
	toClipboard = [](const QString &text) {
		QClipboard *cb = QGuiApplication::clipboard();
		cb->setText(text);
		return cb->text() == text; // another app holding the clipboard can make it not take
	};

	auto *v = new QVBoxLayout(this);
	v->setContentsMargins(16, 14, 16, 12);
	v->setSpacing(8);
	heading_ = new QLabel(this);
	heading_->setObjectName(QStringLiteral("heading"));
	QFont hf = heading_->font();
	hf.setBold(true);
	if (hf.pointSizeF() > 0)
		hf.setPointSizeF(hf.pointSizeF() * 1.15);
	heading_->setFont(hf);
	v->addWidget(heading_);
	v->addWidget(muted(QStringLiteral("Nothing is sent automatically. Copy it or save it, then email it to %1 yourself.").arg(SUPPORT), this));

	auto *toggles = new QHBoxLayout;
	names_ = new QCheckBox(QStringLiteral("&Include source and channel names"), this);
	names_->setObjectName(QStringLiteral("names"));
	names_->setChecked(true);
	names_->setToolTip(QStringLiteral("Off: sources, faders and your channel are numbered instead of named."));
	log_ = new QCheckBox(QStringLiteral("Include recent plugin &log"), this);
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
	v->addWidget(removed_);
	error_ = new QLabel(this);
	error_->setObjectName(QStringLiteral("error"));
	error_->setWordWrap(true);
	error_->hide();
	v->addWidget(error_);

	text_ = new QPlainTextEdit(this);
	text_->setObjectName(QStringLiteral("report"));
	text_->setReadOnly(true);
	text_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	text_->setAccessibleName(QStringLiteral("Debug report"));
	text_->setTabChangesFocus(true);
	text_->setLineWrapMode(QPlainTextEdit::WidgetWidth); // as the design: long lines wrap
	text_->setPlaceholderText(QStringLiteral("No report: see above."));
	text_->installEventFilter(this); // ⌘C/Ctrl+C with nothing selected copies the whole report
	v->addWidget(text_, 1);

	auto *metaRow = new QHBoxLayout;
	meta_ = muted(QString(), this);
	meta_->setObjectName(QStringLiteral("meta"));
	metaRow->addWidget(meta_, 1);
	generated_ = muted(QString(), this);
	generated_->setWordWrap(false);
	metaRow->addWidget(generated_);
	refresh_ = new QPushButton(QStringLiteral("Refresh"), this);
	refresh_->setObjectName(QStringLiteral("refresh"));
	refresh_->setFlat(true);
	refresh_->setToolTip(QStringLiteral("Make the report again from what's true now."));
	connect(refresh_, &QPushButton::clicked, this, &DebugDialog::rebuild);
	metaRow->addWidget(refresh_);
	v->addLayout(metaRow);

	// The action bar, under a line (#footer). Enter on a focused button presses it (autoDefault);
	// anywhere else, Enter copies (the default button).
	auto *bar = new QFrame(this);
	bar->setObjectName(QStringLiteral("footer"));
	auto *buttons = new QHBoxLayout(bar);
	buttons->setContentsMargins(0, 10, 0, 0);
	save_ = hintButton(QStringLiteral("Save to file…"), keyHint(QKeySequence::Save), this);
	save_->setObjectName(QStringLiteral("save"));
	connect(save_, &QPushButton::clicked, this, &DebugDialog::save);
	buttons->addWidget(save_);
	email_ = new QPushButton(QStringLiteral("Email %1…").arg(SUPPORT), this);
	email_->setObjectName(QStringLiteral("email"));
	email_->setToolTip(QStringLiteral("Copies the report, then opens a draft to %1 in your mail app. Paste the report into it.").arg(SUPPORT));
	connect(email_, &QPushButton::clicked, this, &DebugDialog::email);
	buttons->addWidget(email_);
	// What Copy, Save or Email did, beside them (and announced): the address is always in it,
	// since a missing mail app may not say so.
	done_ = new QLabel(this);
	done_->setObjectName(QStringLiteral("done"));
	done_->setWordWrap(true);
	done_->hide();
	buttons->addWidget(done_, 1);
	buttons->addStretch(0);
	auto *close = new QPushButton(QStringLiteral("Close"), this);
	close->setObjectName(QStringLiteral("close"));
	connect(close, &QPushButton::clicked, this, &QDialog::reject);
	buttons->addWidget(close);
	copy_ = hintButton(QStringLiteral("Copy to clipboard"), keyHint(QKeySequence::Copy), this);
	copy_->setObjectName(QStringLiteral("copy"));
	copy_->setProperty("primary", true);
	copy_->setDefault(true); // Enter copies
	connect(copy_, &QPushButton::clicked, this, &DebugDialog::copy);
	buttons->addWidget(copy_);
	v->addWidget(bar);
	auto *saveKey = new QShortcut(QKeySequence::Save, this);
	connect(saveKey, &QShortcut::activated, this, &DebugDialog::save);
	auto *copyKey = new QShortcut(QKeySequence::Copy, this);
	copyKey->setContext(Qt::WidgetWithChildrenShortcut);
	connect(copyKey, &QShortcut::activated, this, &DebugDialog::copy);
	// Tab order (debug-info NOTE): switches → report → Refresh → Save → Email → Close → Copy.
	setTabOrder(names_, log_);
	setTabOrder(log_, text_);
	setTabOrder(text_, refresh_);
	setTabOrder(refresh_, save_);
	setTabOrder(save_, email_);
	setTabOrder(email_, close);
	setTabOrder(close, copy_);
	rebuild();
}

void DebugDialog::rebuild()
{
	report_ = backend_->debugReport(names_->isChecked(), log_->isChecked());
	const bool ok = report_.ok;
	// Fail closed: nothing shown, nothing to copy, save or send, and what to do instead.
	heading_->setText(ok ? QStringLiteral("This is everything that will be shared") : QStringLiteral("There's nothing to share"));
	text_->setPlainText(ok ? report_.text : QString()); // as it is, final newline and all: Copy and Save are these bytes
	text_->setFocusPolicy(ok ? Qt::StrongFocus : Qt::NoFocus);
	const QString why = report_.error.isEmpty() ? QStringLiteral("Couldn't build a safe report.") : report_.error;
	error_->setText(ok ? QString()
			   : QStringLiteral("%1 Nothing was copied, saved or sent. Try Refresh, or email %2 and say what you were doing.").arg(why, SUPPORT));
	error_->setVisible(!ok);
	copy_->setEnabled(ok);
	save_->setEnabled(ok);
	email_->setEnabled(ok);
	// The count is what the switch adds, ticked or not.
	log_->setText(report_.logLines > 0 ? QStringLiteral("Include recent plugin &log (%1 line%2)").arg(report_.logLines).arg(report_.logLines == 1 ? QString() : QStringLiteral("s"))
					   : QStringLiteral("Include recent plugin &log"));
	// "Removed before showing: …", from the report's own header line (the first lines; never
	// from a name or log line further down).
	QString removed;
	const QStringList head = report_.text.left(1024).split(QLatin1Char('\n')).mid(0, 6);
	const QString prefix = QStringLiteral("Nothing was uploaded. Removed before you saw this: ");
	for (const QString &line : head)
		if (line.startsWith(prefix) && line.endsWith(QLatin1Char('.')))
			removed = line.mid(prefix.size(), line.size() - prefix.size() - 1);
	removed_->setText(removed.isEmpty() ? QStringLiteral("<b>Nothing needed removing.</b> Stream keys, tokens and web-address secrets are always removed.")
					    : QStringLiteral("<b>Removed before showing:</b> %1. Stream keys, tokens and web-address secrets are always removed.")
						      .arg(removed.toHtmlEscaped().replace(QStringLiteral(", "), QStringLiteral(" · "))));
	removed_->setVisible(ok);
	const double kb = report_.text.toUtf8().size() / 1024.0;
	meta_->setText(ok ? QStringLiteral("%1 KB · %2 audio source%3 · read-only").arg(kb, 0, 'f', 1).arg(report_.sources).arg(report_.sources == 1 ? QString() : QStringLiteral("s")) : QString());
	const QDateTime now = QDateTime::currentDateTime();
	generated_->setText(QStringLiteral("Generated %1 %2 (%3 UTC) ·")
				    .arg(now.toString(QStringLiteral("HH:mm:ss")), now.timeZoneAbbreviation(), now.toUTC().toString(QStringLiteral("HH:mm:ss"))));
	generated_->setVisible(ok);
	done_->hide();
}

bool DebugDialog::eventFilter(QObject *watched, QEvent *event)
{
	// The preview with nothing selected: ⌘C/Ctrl+C copies the whole report (the text box would
	// take the key and copy nothing). A selection copies just that, as text boxes do.
	if (watched == text_ && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
		auto *k = static_cast<QKeyEvent *>(event);
		if (k->matches(QKeySequence::Copy) && !text_->textCursor().hasSelection()) {
			if (event->type() == QEvent::KeyPress)
				copy();
			event->accept();
			return true;
		}
	}
	return QDialog::eventFilter(watched, event);
}

void DebugDialog::copy()
{
	if (!report_.ok)
		return;
	if (!toClipboard || !toClipboard(report_.text)) {
		say(QStringLiteral("Couldn't copy: another app may be using the clipboard. Try again, or Save to file…"));
		return;
	}
	say(QStringLiteral("✓ Copied. Paste it into an email to %1.").arg(SUPPORT));
}

bool DebugDialog::saveTo(const QString &path)
{
	if (!report_.ok || path.isEmpty())
		return false;
	const QString name = QFileInfo(path).fileName(); // not the folder: it holds your user name
	QFile f(path);
	// Only you can read it (a new file; an old one is narrowed too). Windows: as its folder allows.
	const auto mine = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate, mine)) {
		say(QStringLiteral("Couldn't save %1: %2").arg(name, f.errorString()));
		return false;
	}
	f.setPermissions(mine);
	const QByteArray bytes = report_.text.toUtf8(); // the bytes Copy puts on the clipboard, and the preview shows
	const bool ok = f.write(bytes) == bytes.size();
	f.close();
	say(ok ? QStringLiteral("✓ Saved as %1. Attach it to an email to %2.").arg(name, SUPPORT) : QStringLiteral("Couldn't save all of %1.").arg(name));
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
	// and the link would hand it to whatever app handles mailto). Not copied, no draft: it would
	// ask for a paste of whatever was on the clipboard before.
	if (!toClipboard || !toClipboard(report_.text)) {
		say(QStringLiteral("Couldn't copy: another app may be using the clipboard. Try again, or Save to file…"));
		return;
	}
	QUrl url(QStringLiteral("mailto:") + SUPPORT);
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("subject"), QStringLiteral("Faders debug info"));
	q.addQueryItem(QStringLiteral("body"), QStringLiteral("Paste your debug info here."));
	url.setQuery(q);
	const bool opened = openUrl && openUrl(url);
	// Said either way: a missing mail app may not report failure (macOS asks the user instead).
	say(opened ? QStringLiteral("✓ Copied. Paste it into the draft, or into any email to %1.").arg(SUPPORT)
		   : QStringLiteral("✓ Copied. No mail app opened: paste it into an email to %1.").arg(SUPPORT));
}

void DebugDialog::say(const QString &text)
{
	done_->setText(text);
	done_->show();
	// Spoken as it is (debug-info NOTE: "✓ Copied" is announced as text).
	QAccessibleAnnouncementEvent ev(done_, text);
	QAccessible::updateAccessibility(&ev);
}

} // namespace fdr
