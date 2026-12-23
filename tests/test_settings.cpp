/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

#include "shared/config/live_settings.h"

using namespace YubiKeyOath::Shared;

class TestSettings : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_file = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath("yubikey-oathrc");
        QFile::remove(m_file);
    }

    void testDefaults()
    {
        const LiveSettings settings;

        QCOMPARE(settings.showNotifications(), true);
        QCOMPARE(settings.notificationExtraTime(), 15);
        QCOMPARE(settings.showUsername(), true);
        QCOMPARE(settings.showCode(), false);
        QCOMPARE(settings.showDeviceName(), false);
        QCOMPARE(settings.showDeviceNameOnlyWhenMultiple(), true);
        QCOMPARE(settings.primaryAction(), int(OathSettings::EnumPrimaryAction::Copy));
        QCOMPARE(settings.touchTimeout(), 10);
        QCOMPARE(settings.enableCredentialsCache(), false);
        QCOMPARE(settings.deviceReconnectTimeout(), 30);
        QCOMPARE(settings.credentialSaveRateLimit(), 5000);
        QCOMPARE(settings.pcscRateLimitMs(), 0);
        QCOMPARE(settings.persistPortalSession(), true);
    }

    void testReadsFileOfVersion26()
    {
        writeFile("[General]\n"
                  "CredentialSaveRateLimit=1000\n"
                  "DeviceReconnectTimeout=120\n"
                  "EnableCredentialsCache=true\n"
                  "NotificationExtraTime=20\n"
                  "PcscRateLimitMs=50\n"
                  "PersistPortalSession=false\n"
                  "PrimaryAction=type\n"
                  "ShowCode=true\n"
                  "ShowDeviceName=true\n"
                  "ShowDeviceNameOnlyWhenMultiple=false\n"
                  "ShowNotifications=false\n"
                  "ShowUsername=false\n"
                  "TouchTimeout=30\n");

        const LiveSettings settings;

        QCOMPARE(settings.showNotifications(), false);
        QCOMPARE(settings.notificationExtraTime(), 20);
        QCOMPARE(settings.showUsername(), false);
        QCOMPARE(settings.showCode(), true);
        QCOMPARE(settings.showDeviceName(), true);
        QCOMPARE(settings.showDeviceNameOnlyWhenMultiple(), false);
        QCOMPARE(settings.primaryAction(), int(OathSettings::EnumPrimaryAction::Type));
        QCOMPARE(settings.touchTimeout(), 30);
        QCOMPARE(settings.enableCredentialsCache(), true);
        QCOMPARE(settings.deviceReconnectTimeout(), 120);
        QCOMPARE(settings.credentialSaveRateLimit(), 1000);
        QCOMPARE(settings.pcscRateLimitMs(), 50);
        QCOMPARE(settings.persistPortalSession(), false);
    }

    void testCorrectsNonsense()
    {
        writeFile("[General]\nPrimaryAction=launch\nTouchTimeout=-5\nPcscRateLimitMs=-1\nDeviceReconnectTimeout=100000\n");

        const LiveSettings settings;

        QCOMPARE(settings.primaryAction(), int(OathSettings::EnumPrimaryAction::Copy));
        QCOMPARE(settings.touchTimeout(), 0);
        QCOMPARE(settings.pcscRateLimitMs(), 0);
        QCOMPARE(settings.deviceReconnectTimeout(), 120);
    }

    void testFollowsFile_data()
    {
        QTest::addColumn<bool>("isLink");
        QTest::newRow("no file yet") << false;
        QTest::newRow("link to a file") << true;  // as in a repository with all settings of the user
    }

    /// The settings window replaces the file, an editor may write into it
    void testFollowsFile()
    {
        QFETCH(const bool, isLink);
        QTemporaryDir repository;
        if (isLink) {
            const QString target = repository.filePath("yubikey-oathrc");
            QVERIFY(QFile(target).open(QFile::WriteOnly));
            QVERIFY(QFile::link(target, m_file));
        }
        LiveSettings settings;
        QCOMPARE(settings.touchTimeout(), 10);

        for (const int timeout : {20, 21, 22}) {
            OathSettings window;
            window.load();
            window.setTouchTimeout(timeout);
            QVERIFY(window.save());
            QTRY_COMPARE(settings.touchTimeout(), timeout);
        }

        for (const int timeout : {30, 31, 32}) {
            writeFile("[General]\nTouchTimeout=" + QByteArray::number(timeout) + "\n");
            QTRY_COMPARE(settings.touchTimeout(), timeout);
        }
        QCOMPARE(QFileInfo(m_file).isSymLink(), isLink);

        QVERIFY(QFile::remove(m_file));
        QTRY_COMPARE(settings.touchTimeout(), 10);

        writeFile("[General]\nTouchTimeout=40\n");
        QTRY_COMPARE(settings.touchTimeout(), 40);
    }

private:
    void writeFile(const QByteArray &text) const
    {
        QFile file(m_file);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(text);
    }

    QString m_file;
};

QTEST_GUILESS_MAIN(TestSettings)

#include "test_settings.moc"
