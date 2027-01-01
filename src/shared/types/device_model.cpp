/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_model.h"
#include "../utils/version.h"

namespace YubiKeyOath {
namespace Shared {

namespace {

// Series
constexpr quint8 YUBIKEY_5 = 0x01;
constexpr quint8 YUBIKEY_5_FIPS = 0x02;
constexpr quint8 YUBIKEY_NEO = 0x10;
constexpr quint8 YUBIKEY_4 = 0x11;
constexpr quint8 YUBIKEY_4_FIPS = 0x12;

// Variants
constexpr quint8 STANDARD = 0x00;
constexpr quint8 NANO = 0x01;
constexpr quint8 DUAL_CONNECTOR = 0x02;

// Connectors
constexpr quint8 USB_A = 0x01;
constexpr quint8 USB_C = 0x02;
constexpr quint8 LIGHTNING = 0x04;
constexpr quint8 NFC = 0x08;

// Applications. The bits are in the order of the names in capabilities().
constexpr quint8 ALL_APPLICATIONS = 0xFF;
constexpr quint8 ALL_BUT_FIDO2 = 0xFE;

constexpr quint32 NITROKEY_3 = 0x83000000;

constexpr quint32 makeCode(quint32 series, quint32 variant, quint32 connectors, quint32 applications)
{
    return series << 24 | variant << 16 | connectors << 8 | applications;
}

/// @return One of the four bytes, counted from the left
constexpr quint8 byteOf(quint32 code, int index)
{
    return static_cast<quint8>(code >> (24 - (8 * index)));
}

} // namespace

DeviceModel::DeviceModel(quint32 code)
    // Version 2.6.0 and older guessed which Nitrokey 3 it was. The codes for that also stood for models
    // of the YubiKey 5, but no YubiKey has these applications.
    : m_code(byteOf(code, 3) == 0x0F ? NITROKEY_3 : code)
{
}

DeviceModel DeviceModel::yubiKey(const Version &firmware, quint8 formFactor, bool hasNfc)
{
    quint8 variant = STANDARD;
    quint8 connectors = USB_A;
    bool canHaveNfc = true;
    switch (formFactor & 0x0F) {
    case 2:
        variant = NANO;
        canHaveNfc = false;
        break;
    case 3:
        connectors = USB_C;
        canHaveNfc = firmware >= Version(5, 2, 4);
        break;
    case 4:
        variant = NANO;
        connectors = USB_C;
        canHaveNfc = false;
        break;
    case 5:
        variant = DUAL_CONNECTOR;
        connectors = USB_C | LIGHTNING;
        canHaveNfc = false;
        break;
    default:
        break;
    }
    const bool saysFips = (formFactor & 0x80) != 0;

    switch (firmware.major()) {
    case 3:
        return DeviceModel(makeCode(YUBIKEY_NEO, STANDARD, USB_A | NFC, ALL_BUT_FIDO2));
    case 4: {
        const bool isFips = saysFips || firmware.minor() == 4;
        return DeviceModel(makeCode(isFips ? YUBIKEY_4_FIPS : YUBIKEY_4, variant, connectors, ALL_BUT_FIDO2));
    }
    case 5:
        // A key that says nothing about itself is most likely a YubiKey 5 NFC
        if (canHaveNfc && (hasNfc || formFactor == 0)) {
            connectors |= NFC;
        }
        return DeviceModel(makeCode(saysFips ? YUBIKEY_5_FIPS : YUBIKEY_5, variant, connectors, ALL_APPLICATIONS));
    default:
        return {};
    }
}

DeviceModel DeviceModel::nitrokey3()
{
    return DeviceModel(NITROKEY_3);
}

DeviceBrand DeviceModel::brand() const
{
    if (m_code == NITROKEY_3) {
        return DeviceBrand::Nitrokey;
    }
    return name().isEmpty() ? DeviceBrand::Unknown : DeviceBrand::YubiKey;
}

QString DeviceModel::name() const
{
    if (m_code == NITROKEY_3) {
        return QStringLiteral("Nitrokey 3");
    }

    const quint8 series = byteOf(m_code, 0);
    QString name;
    switch (series) {
    case YUBIKEY_5:
    case YUBIKEY_5_FIPS:
        name = QStringLiteral("YubiKey 5");
        break;
    case YUBIKEY_4:
    case YUBIKEY_4_FIPS:
        name = QStringLiteral("YubiKey 4");
        break;
    case YUBIKEY_NEO:
        return QStringLiteral("YubiKey NEO");
    default:
        return {};
    }

    const quint8 variant = byteOf(m_code, 1);
    const quint8 connectors = byteOf(m_code, 2);
    if (variant == DUAL_CONNECTOR) {
        name += QStringLiteral("Ci");
    } else if (connectors & USB_C) {
        name += QLatin1Char('C');
    }
    if (connectors & NFC) {
        name += QStringLiteral(" NFC");
    }
    if (variant == NANO) {
        name += QStringLiteral(" Nano");
    }
    if (series == YUBIKEY_5_FIPS || series == YUBIKEY_4_FIPS) {
        name += QStringLiteral(" FIPS");
    }
    return name;
}

QString DeviceModel::iconName() const
{
    // The files are named after the models, but not every model has a picture of its own
    const QString icon = name().remove(QStringLiteral(" FIPS")).toLower().replace(QLatin1Char(' '), QLatin1Char('-'));
    if (icon.isEmpty() || icon == QStringLiteral("yubikey-5")) {
        return QStringLiteral("yubikey-oath");
    }
    if (icon.startsWith(QStringLiteral("yubikey-4"))) {
        return QStringLiteral("yubikey-4");
    }
    return icon == QStringLiteral("nitrokey-3") ? QStringLiteral("nitrokey-3a") : icon;
}

QStringList DeviceModel::capabilities() const
{
    if (m_code == NITROKEY_3) {
        return {
            QStringLiteral("FIDO2"), QStringLiteral("OATH-HOTP"), QStringLiteral("OATH-TOTP"), QStringLiteral("OpenPGP"),
            QStringLiteral("PIV"),
        };
    }
    const QStringList names{
        QStringLiteral("FIDO2"), QStringLiteral("FIDO U2F"), QStringLiteral("Yubico OTP"), QStringLiteral("OATH-HOTP"),
        QStringLiteral("OATH-TOTP"), QStringLiteral("PIV"), QStringLiteral("OpenPGP"), QStringLiteral("HMAC-SHA1"),
    };
    QStringList capabilities;
    quint32 applications = byteOf(m_code, 3);
    for (const QString &name : names) {
        if (applications & 1) {
            capabilities += name;
        }
        applications >>= 1;
    }
    return capabilities;
}

// The versions are the ones that ykman checks

bool DeviceModel::supportsTouch(const Version &firmware) const
{
    return m_code == NITROKEY_3 || firmware >= Version(4, 2, 6);
}

bool DeviceModel::tellsTouch(const Version &firmware) const
{
    return m_code != NITROKEY_3 || firmware >= Version(4, 11, 0);  // firmware 1.5 of the whole key
}

bool DeviceModel::needsTouchToDelete(const Version &firmware) const
{
    return m_code == NITROKEY_3 && firmware >= Version(4, 12, 0);
}

bool DeviceModel::needsTouchToAdd() const
{
    return m_code == NITROKEY_3;
}

bool DeviceModel::supportsPassword() const
{
    return m_code != NITROKEY_3;
}

bool DeviceModel::supportsSha512(const Version &firmware) const
{
    const bool isYubiKey4Fips = firmware.major() == 4 && firmware.minor() == 4;
    return m_code != NITROKEY_3 && firmware >= Version(4, 3, 1) && !isYubiKey4Fips;
}

bool DeviceModel::overwritesLongerNames(const Version &firmware) const
{
    // Nobody but ykman tells about this (_add_cred() in ykman/_cli/oath.py)
    return m_code != NITROKEY_3 && firmware > Version(4, 0, 0) && firmware < Version(4, 3, 5);
}

QString formFactorToString(quint8 formFactor)
{
    switch (formFactor) {
    case 1:
        return QStringLiteral("USB-A Keychain");
    case 2:
        return QStringLiteral("USB-A Nano");
    case 3:
        return QStringLiteral("USB-C Keychain");
    case 4:
        return QStringLiteral("USB-C Nano");
    case 5:
        return QStringLiteral("USB-C Lightning");
    default:
        return QStringLiteral("Unknown");
    }
}

} // namespace Shared
} // namespace YubiKeyOath
