/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "helpers/log_capture.h"
#include "shared/utils/base32.h"

#include <QTest>

using YubiKeyOath::Shared::decodeBase32;

class TestBase32 : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testDecodes_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QByteArray>("bytes");
        // RFC 4648, section 10
        QTest::newRow("1 byte") << "MY======" << QByteArray("f");
        QTest::newRow("2 bytes") << "MZXQ====" << QByteArray("fo");
        QTest::newRow("3 bytes") << "MZXW6===" << QByteArray("foo");
        QTest::newRow("4 bytes") << "MZXW6YQ=" << QByteArray("foob");
        QTest::newRow("5 bytes") << "MZXW6YTB" << QByteArray("fooba");
        QTest::newRow("6 bytes") << "MZXW6YTBOI======" << QByteArray("foobar");
        // How services write it
        QTest::newRow("no padding") << "MZXW6YTBOI" << QByteArray("foobar");
        QTest::newRow("lower case") << "mzxw6ytboi" << QByteArray("foobar");
        QTest::newRow("spaces") << " MZXW 6YTB OI\n" << QByteArray("foobar");
        QTest::newRow("no-break spaces") << QStringLiteral("MZXW\u00A06YTB\u00A0OI") << QByteArray("foobar");
        QTest::newRow("hyphens") << "MZXW-6YTB-OI" << QByteArray("foobar");
    }

    void testDecodes()
    {
        QFETCH(const QString, text);

        QTEST(decodeBase32(text), "bytes");
    }

    void testRefuses_data()
    {
        QTest::addColumn<QString>("text");
        QTest::newRow("nothing") << "";
        QTest::newRow("only spaces") << "  ";
        QTest::newRow("other character") << "JBSW!3DP";
        QTest::newRow("digit that does not exist") << "JBSW13DP";
        QTest::newRow("letter that does not exist") << "JBSWŁ3DP";
    }

    void testRefuses()
    {
        QFETCH(const QString, text);
        const LogCapture log;

        QCOMPARE(decodeBase32(text), QByteArray());

        QCOMPARE(log.messages(), QStringList());  // it is a part of the secret
    }
};

QTEST_GUILESS_MAIN(TestBase32)

#include "test_base32.moc"
