/*
 * Faders OBS plugin
 * Copyright (C) 2026 Josh Phillips
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
// Tools → Faders on a 2× screen (QT_SCALE_FACTOR=2, set before Qt starts): the same layout in
// device-independent pixels, sharp glyphs (pixmaps made at the screen's ratio), chips that fit
// their names. Against the stand-in plugin.
#include <QtTest/QtTest>
#include <QLabel>

#include "fake-backend.hpp"
#include "ui/chip.hpp"
#include "ui/lane.hpp"
#include "ui/window.hpp"

using fdr::test::FakeBackend;

class HiDpiTest : public QObject {
	Q_OBJECT

private slots:
	void sharpAndTheSameSize()
	{
		FakeBackend b;
		b.plan = QStringLiteral("free"); // locked faders: the lock glyph shows
		b.allowance = 2;
		b.add(QStringLiteral("Microphone with a long name"), QStringLiteral("coreaudio_input_capture"), QStringLiteral("Voice"));
		fdr::Window w(&b);
		w.show();
		QVERIFY(QTest::qWaitForWindowExposed(&w));
		QCOMPARE(w.devicePixelRatioF(), 2.0);
		QVERIFY(w.width() >= fdr::Window::designSize().width()); // logical pixels, as at 1×
		QVERIFY(w.width() <= 2 * fdr::Window::designSize().width());
		// Glyph pixmaps at the screen's ratio, not upscaled.
		const auto labels = w.findChildren<QLabel *>();
		int checked = 0;
		for (QLabel *l : labels) {
			const QPixmap p = l->pixmap();
			if (p.isNull() || !l->isVisibleTo(&w))
				continue;
			QVERIFY2(p.devicePixelRatio() == 2.0, qPrintable(l->objectName()));
			checked++;
		}
		QVERIFY2(checked > 0, "no glyph pixmap to check");
		// A chip's grab is twice its size in device pixels, and its name fits.
		fdr::Chip *mic = w.lane(0)->chip(b.byName(QStringLiteral("Microphone with a long name"))->uuid);
		QVERIFY(mic);
		QCOMPARE(mic->grab().size(), mic->size() * 2);
		QVERIFY(mic->width() >= QFontMetrics(mic->font()).horizontalAdvance(QStringLiteral("Microphone with a long name")));
	}
};

int main(int argc, char **argv)
{
	qputenv("QT_SCALE_FACTOR", "2");
	QApplication app(argc, argv);
	HiDpiTest t;
	return QTest::qExec(&t, argc, argv);
}
#include "hidpi-test.moc"
