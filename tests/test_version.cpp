/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "shared/utils/version.h"

#include <QTest>

using YubiKeyOath::Shared::Version;

class TestVersion : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testOrder()
    {
        const QList<Version> versions{Version(), Version(0, 2, 1), Version(3, 4), Version(4, 2, 6), Version(4, 3, 1), Version(5, 1, 2)};
        for (qsizetype a = 0; a < versions.size(); ++a) {
            for (qsizetype b = 0; b < versions.size(); ++b) {
                QCOMPARE(versions.at(a) < versions.at(b), a < b);
                QCOMPARE(versions.at(a) <= versions.at(b), a <= b);
                QCOMPARE(versions.at(a) > versions.at(b), a > b);
                QCOMPARE(versions.at(a) >= versions.at(b), a >= b);
                QCOMPARE(versions.at(a) == versions.at(b), a == b);
                QCOMPARE(versions.at(a) != versions.at(b), a != b);
            }
        }
    }

    void testText()
    {
        QCOMPARE(Version(5, 4, 3).toString(), "5.4.3");
        QVERIFY(Version::fromString("5.4.3") == Version(5, 4, 3));
        for (const char *const wrong : {"", "5.4", "5.4.3.2", "5.4.x"}) {
            QVERIFY2(!Version::fromString(wrong).isValid(), wrong);
        }
        QVERIFY(Version(0, 0, 1).isValid());
    }
};

QTEST_GUILESS_MAIN(TestVersion)

#include "test_version.moc"
