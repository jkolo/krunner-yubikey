/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include "shared/types/device_model.h"
#include "shared/types/yubikey_model.h"
#include "shared/utils/yubikey_icon_resolver.h"

using namespace YubiKeyOath::Shared;

namespace {

quint32 code(YubiKeySeries series, YubiKeyPorts ports, YubiKeyVariant variant = YubiKeyVariant::Standard)
{
    return static_cast<quint32>(series) << 24 | static_cast<quint32>(variant) << 16
        | static_cast<quint32>(ports.toInt()) << 8 | static_cast<quint32>(YubiKeyCapability::OATH_TOTP);
}

QString iconName(DeviceBrand brand, quint32 code, const QString &name = {})
{
    DeviceModel model;
    model.brand = brand;
    model.modelCode = code;
    model.modelString = name;
    return YubiKeyIconResolver::getIconName(model);
}

} // namespace

/**
 * @brief Tests the names of the icons, which have to be the ones of the files that get installed
 */
class TestYubiKeyIconResolver : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testYubiKeys_data()
    {
        QTest::addColumn<quint32>("model");
        QTest::addColumn<QString>("icon");
        using enum YubiKeySeries;
        using enum YubiKeyPort;
        using enum YubiKeyVariant;
        QTest::newRow("unknown") << 0U << "yubikey-oath";
        QTest::newRow("5 without NFC") << code(YubiKey5, USB_A) << "yubikey-oath";
        QTest::newRow("5 NFC") << code(YubiKey5, USB_A | NFC) << "yubikey-5-nfc";
        QTest::newRow("5C") << code(YubiKey5, USB_C) << "yubikey-5c";
        QTest::newRow("5C NFC") << code(YubiKey5, USB_C | NFC) << "yubikey-5c-nfc";
        QTest::newRow("5 Nano") << code(YubiKey5, USB_A, Nano) << "yubikey-5-nano";
        QTest::newRow("5C Nano") << code(YubiKey5, USB_C, Nano) << "yubikey-5c-nano";
        QTest::newRow("5Ci") << code(YubiKey5, USB_C | Lightning, DualConnector) << "yubikey-5ci";
        QTest::newRow("5 FIPS without NFC") << code(YubiKey5FIPS, USB_A) << "yubikey-oath";
        QTest::newRow("5 NFC FIPS") << code(YubiKey5FIPS, USB_A | NFC) << "yubikey-5-nfc";
        QTest::newRow("5C NFC FIPS") << code(YubiKey5FIPS, USB_C | NFC) << "yubikey-5c-nfc";
        QTest::newRow("4") << code(YubiKey4, USB_A) << "yubikey-4";
        QTest::newRow("4 FIPS") << code(YubiKey4FIPS, USB_A) << "yubikey-4";
        QTest::newRow("NEO") << code(YubiKeyNEO, USB_A | NFC) << "yubikey-neo";
        QTest::newRow("Bio") << code(YubiKeyBio, USB_A) << "yubikey-oath";
        QTest::newRow("Security Key") << code(SecurityKey, USB_A) << "yubikey-oath";
    }

    void testYubiKeys()
    {
        QFETCH(const quint32, model);
        QFETCH(const QString, icon);
        QCOMPARE(iconName(DeviceBrand::YubiKey, model), icon);
    }

    void testOtherBrands()
    {
        QCOMPARE(iconName(DeviceBrand::Unknown, 0), "yubikey-oath");
        QCOMPARE(iconName(DeviceBrand::Nitrokey, 0x02000A0F, "Nitrokey 3C"), "nitrokey-3c");
    }
};

QTEST_GUILESS_MAIN(TestYubiKeyIconResolver)
#include "test_yubikey_icon_resolver.moc"
