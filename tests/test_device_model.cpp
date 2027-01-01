/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QFile>
#include <QTest>

#include "shared/types/device_model.h"
#include "shared/utils/version.h"

using namespace YubiKeyOath::Shared;

class TestDeviceModel : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testYubiKeys_data()
    {
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<int>("formFactor");
        QTest::addColumn<bool>("hasNfc");
        QTest::addColumn<QString>("name");
        QTest::addColumn<quint32>("code");
        const auto addRow = [](const char *what, const Version &firmware, int formFactor, bool hasNfc, const char *name, quint32 code) {
            QTest::newRow(what) << firmware << formFactor << hasNfc << QString::fromLatin1(name) << code;
        };

        // The databases of the users contain these codes, and default names come from the names
        addRow("5C NFC", Version(5, 4, 3), 3, true, "YubiKey 5C NFC", 0x01000AFF);
        addRow("5 NFC", Version(5, 1, 2), 1, true, "YubiKey 5 NFC", 0x010009FF);
        addRow("5 NFC that says nothing about itself", Version(5, 1, 2), 0, false, "YubiKey 5 NFC", 0x010009FF);
        addRow("NEO", Version(3, 4, 0), 0, true, "YubiKey NEO", 0x100009FE);
        addRow("NEO that says nothing about itself", Version(3, 0, 0), 0, false, "YubiKey NEO", 0x100009FE);
        addRow("4", Version(4, 3, 5), 0, false, "YubiKey 4", 0x110001FE);

        // yubikit 5.9.2 recognizes the same models
        addRow("5", Version(5, 4, 3), 1, false, "YubiKey 5", 0x010001FF);
        addRow("5C", Version(5, 4, 3), 3, false, "YubiKey 5C", 0x010002FF);
        addRow("5C that only says it has NFC", Version(5, 1, 2), 3, true, "YubiKey 5C", 0x010002FF);
        addRow("oldest 5C NFC", Version(5, 2, 4), 3, true, "YubiKey 5C NFC", 0x01000AFF);
        addRow("5 Nano that only says it has NFC", Version(5, 4, 3), 2, true, "YubiKey 5 Nano", 0x010101FF);
        addRow("5C Nano", Version(5, 4, 3), 4, false, "YubiKey 5C Nano", 0x010102FF);
        addRow("5Ci that only says it has NFC", Version(5, 4, 3), 5, true, "YubiKey 5Ci", 0x010206FF);
        addRow("5 NFC FIPS", Version(5, 4, 3), 0x81, true, "YubiKey 5 NFC FIPS", 0x020009FF);
        addRow("5C Nano FIPS", Version(5, 4, 3), 0x84, false, "YubiKey 5C Nano FIPS", 0x020102FF);
        addRow("4C", Version(4, 3, 5), 3, false, "YubiKey 4C", 0x110002FE);
        addRow("4 FIPS", Version(4, 4, 5), 0, false, "YubiKey 4 FIPS", 0x120001FE);
    }

    void testYubiKeys()
    {
        QFETCH(const Version, firmware);
        QFETCH(const int, formFactor);
        QFETCH(const bool, hasNfc);
        const DeviceModel model = DeviceModel::yubiKey(firmware, static_cast<quint8>(formFactor), hasNfc);
        QTEST(model.name(), "name");
        QTEST(model.code(), "code");
    }

    /// All keys that there can be, also those that nobody has thought of
    void testEveryYubiKey()
    {
        for (int version = 300; version < 580; version += 5) {
            for (int formFactor = 0; formFactor <= 0xFF; ++formFactor) {
                const Version firmware(version / 100, version / 10 % 10, version % 10);
                const DeviceModel model = DeviceModel::yubiKey(firmware, static_cast<quint8>(formFactor), formFactor % 3 != 0);
                QVERIFY(model.brand() == DeviceBrand::YubiKey);
                QVERIFY(DeviceModel(model.code()) == model);
                QVERIFY2(hasFile(model.iconName()), qPrintable(model.name()));
            }
        }
    }

    void testNitrokeys_data()
    {
        QTest::addColumn<quint32>("code");
        QTest::newRow("Nitrokey 3") << DeviceModel::nitrokey3().code();
        // What version 2.6.0 stored, depending on what it guessed
        QTest::newRow("3A") << 0x0100010FU;
        QTest::newRow("3A NFC") << 0x0100090FU;
        QTest::newRow("3C") << 0x0200020FU;
        QTest::newRow("3C NFC") << 0x02000A0FU;
    }

    void testNitrokeys()
    {
        QFETCH(const quint32, code);
        const DeviceModel model(code);
        QCOMPARE(model.code(), 0x83000000U);
        QVERIFY(model.brand() == DeviceBrand::Nitrokey);
        QCOMPARE(model.name(), "Nitrokey 3");
        QVERIFY(hasFile(model.iconName()));
    }

    void testUnknownModel_data()
    {
        QTest::addColumn<DeviceModel>("model");
        QTest::newRow("nothing known") << DeviceModel();
        QTest::newRow("firmware of the future") << DeviceModel::yubiKey(Version(6, 0, 0), 1, true);
        QTest::newRow("code of the future") << DeviceModel(0x050001FF);
    }

    void testUnknownModel()
    {
        QFETCH(const DeviceModel, model);
        QVERIFY(model.brand() == DeviceBrand::Unknown);
        QCOMPARE(model.name(), QString());
        QVERIFY(hasFile(model.iconName()));
    }

    void testIcons_data()
    {
        QTest::addColumn<DeviceModel>("model");
        QTest::addColumn<QString>("icon");
        const auto yubiKey = [](const Version &firmware, quint8 formFactor, bool hasNfc = false) {
            return DeviceModel::yubiKey(firmware, formFactor, hasNfc);
        };
        const Version five(5, 4, 3);
        QTest::newRow("5 NFC") << yubiKey(five, 1, true) << "yubikey-5-nfc";
        QTest::newRow("5C") << yubiKey(five, 3) << "yubikey-5c";
        QTest::newRow("5C NFC") << yubiKey(five, 3, true) << "yubikey-5c-nfc";
        QTest::newRow("5 Nano") << yubiKey(five, 2) << "yubikey-5-nano";
        QTest::newRow("5C Nano") << yubiKey(five, 4) << "yubikey-5c-nano";
        QTest::newRow("5Ci") << yubiKey(five, 5) << "yubikey-5ci";
        QTest::newRow("5C NFC FIPS") << yubiKey(five, 0x83, true) << "yubikey-5c-nfc";
        QTest::newRow("5 without NFC, which has no picture") << yubiKey(five, 1) << "yubikey-oath";
        QTest::newRow("4C Nano") << yubiKey(Version(4, 3, 5), 4) << "yubikey-4";
        QTest::newRow("4 FIPS") << yubiKey(Version(4, 4, 5), 0) << "yubikey-4";
        QTest::newRow("NEO") << yubiKey(Version(3, 4, 0), 0) << "yubikey-neo";
        QTest::newRow("Nitrokey 3") << DeviceModel::nitrokey3() << "nitrokey-3a";
        QTest::newRow("unknown") << DeviceModel() << "yubikey-oath";
    }

    void testIcons()
    {
        QFETCH(const DeviceModel, model);
        QTEST(model.iconName(), "icon");
    }

    void testCapabilities()
    {
        const QStringList neo{"FIDO U2F", "Yubico OTP", "OATH-HOTP", "OATH-TOTP", "PIV", "OpenPGP", "HMAC-SHA1"};
        QCOMPARE(DeviceModel::yubiKey(Version(3, 4, 0), 0, true).capabilities(), neo);
        QCOMPARE(DeviceModel::yubiKey(Version(5, 4, 3), 1, true).capabilities(), QStringList("FIDO2") + neo);
        QCOMPARE(DeviceModel::nitrokey3().capabilities(), QStringList({"FIDO2", "OATH-HOTP", "OATH-TOTP", "OpenPGP", "PIV"}));
        QCOMPARE(DeviceModel().capabilities(), QStringList());
    }

    void testLimits_data()
    {
        QTest::addColumn<DeviceModel>("model");
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<bool>("touch");
        QTest::addColumn<bool>("sha512");
        QTest::addColumn<bool>("mixesUpNames");
        const auto addYubiKey = [](const Version &firmware, bool touch, bool sha512, bool mixesUpNames) {
            QTest::addRow("YubiKey %s", qPrintable(firmware.toString()))
                << DeviceModel::yubiKey(firmware, 0, false) << firmware << touch << sha512 << mixesUpNames;
        };
        addYubiKey(Version(3, 4, 0), false, false, false);
        addYubiKey(Version(4, 0, 0), false, false, false);
        addYubiKey(Version(4, 0, 1), false, false, true);
        addYubiKey(Version(4, 2, 5), false, false, true);
        addYubiKey(Version(4, 2, 6), true, false, true);
        addYubiKey(Version(4, 3, 0), true, false, true);
        addYubiKey(Version(4, 3, 1), true, true, true);
        addYubiKey(Version(4, 3, 4), true, true, true);
        addYubiKey(Version(4, 3, 5), true, true, false);
        addYubiKey(Version(4, 4, 5), true, false, false);  // FIPS
        addYubiKey(Version(5, 0, 0), true, true, false);
        addYubiKey(Version(6, 0, 0), true, true, false);
        for (const Version &application : {Version(4, 3, 0), Version(4, 10, 0), Version(4, 14, 0)}) {
            QTest::addRow("Nitrokey %s", qPrintable(application.toString()))
                << DeviceModel::nitrokey3() << application << true << false << false;
        }
    }

    void testLimits()
    {
        QFETCH(const DeviceModel, model);
        QFETCH(const Version, firmware);
        QTEST(model.supportsTouch(firmware), "touch");
        QTEST(model.supportsSha512(firmware), "sha512");
        QTEST(model.overwritesLongerNames(firmware), "mixesUpNames");
    }

    /// The settings window does not offer a password to a key that cannot have one
    void testSupportsPassword()
    {
        QVERIFY(DeviceModel::yubiKey(Version(3, 4, 0), 0, false).supportsPassword());
        QVERIFY(DeviceModel().supportsPassword());
        QVERIFY(!DeviceModel::nitrokey3().supportsPassword());
    }

    void testNeedsTouch_data()
    {
        QTest::addColumn<DeviceModel>("model");
        QTest::addColumn<Version>("firmware");
        QTest::addColumn<bool>("toDelete");
        QTest::addColumn<bool>("toAdd");
        QTest::newRow("YubiKey") << DeviceModel::yubiKey(Version(5, 7, 0), 0, false) << Version(5, 7, 0) << false << false;
        QTest::newRow("unknown") << DeviceModel() << Version(5, 7, 0) << false << false;
        QTest::newRow("older Nitrokey") << DeviceModel::nitrokey3() << Version(4, 11, 0) << false << true;
        QTest::newRow("Nitrokey") << DeviceModel::nitrokey3() << Version(4, 12, 0) << true << true;
    }

    /// Nobody would touch the key without being asked
    void testNeedsTouch()
    {
        QFETCH(const DeviceModel, model);
        QFETCH(const Version, firmware);
        QTEST(model.needsTouchToDelete(firmware), "toDelete");
        QTEST(model.needsTouchToAdd(), "toAdd");
    }

private:
    static bool hasFile(const QString &icon)
    {
        static const QString FILES = QFINDTESTDATA("../icons/hicolor");
        return QFile::exists(FILES + "/64x64/devices/" + icon + ".png") || QFile::exists(FILES + "/scalable/devices/" + icon + ".svg");
    }
};

QTEST_GUILESS_MAIN(TestDeviceModel)
#include "test_device_model.moc"
