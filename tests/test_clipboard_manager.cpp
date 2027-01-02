/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KSystemClipboard>

#include <QMimeData>
#include <QTest>

#include "daemon/clipboard/clipboard_manager.h"
#include "helpers/log_capture.h"

using namespace YubiKeyOath::Daemon;

class TestClipboardManager : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testCopies()
    {
        ClipboardManager clipboard;

        clipboard.copyToClipboard("123456", 0);

        QCOMPARE(content(), "123456");
        const QMimeData *const data = KSystemClipboard::instance()->mimeData(QClipboard::Clipboard);
        QCOMPARE(data->data("x-kde-passwordManagerHint"), "secret");
    }

    void testLogsNothingAboutText()
    {
        ClipboardManager clipboard;
        const auto logOfCopying = [&clipboard](const QString &text) {
            const LogCapture log;
            clipboard.copyToClipboard(text, 0);
            return log.messages();
        };

        const QStringList log = logOfCopying("123456");

        QVERIFY(!log.isEmpty());
        QCOMPARE(logOfCopying("12345678"), log);
    }

    void testClearsAfterTime()
    {
        ClipboardManager clipboard;

        clipboard.copyToClipboard("123456", 1);

        QTest::qWait(500);
        QCOMPARE(content(), "123456");
        QTRY_COMPARE(content(), QString());
    }

    void testKeepsWhatUserHasCopiedSince()
    {
        ClipboardManager clipboard;
        clipboard.copyToClipboard("123456", 1);

        auto *const data = new QMimeData;
        data->setText("text of the user");
        KSystemClipboard::instance()->setMimeData(data, QClipboard::Clipboard);

        QTest::qWait(1300);
        QCOMPARE(content(), "text of the user");
    }

    /// The time of an earlier text does not count any more
    void testKeepsNextText_data()
    {
        QTest::addColumn<int>("seconds");
        QTest::newRow("with a time of its own") << 2;
        QTest::newRow("for good") << 0;
    }

    void testKeepsNextText()
    {
        QFETCH(const int, seconds);
        ClipboardManager clipboard;
        clipboard.copyToClipboard("123456", 1);
        QTest::qWait(300);

        clipboard.copyToClipboard("654321", seconds);

        QTest::qWait(1200);
        QCOMPARE(content(), "654321");
        if (seconds > 0) {
            QTRY_COMPARE(content(), QString());
        }
    }

private:
    static QString content() { return KSystemClipboard::instance()->text(QClipboard::Clipboard); }
};

QTEST_MAIN(TestClipboardManager)
#include "test_clipboard_manager.moc"
