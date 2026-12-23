/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "management_protocol.h"
#include "tlv.h"
#include "../logging_categories.h"

#include <QMap>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

// Management Application Identifier
// A0 00 00 05 27 20 01 01
const QByteArray ManagementProtocol::MANAGEMENT_AID = QByteArray::fromHex("a000000527200101");

// =============================================================================
// Command Creation
// =============================================================================

CommandApdu ManagementProtocol::createSelectCommand()
{
    return CommandApdu::select(MANAGEMENT_AID);
}

CommandApdu ManagementProtocol::createGetDeviceInfoCommand()
{
    return {.instruction = INS_GET_DEVICE_INFO, .p1 = P1_GET_DEVICE_INFO};
}

// =============================================================================
// Response Parsing
// =============================================================================

bool ManagementProtocol::parseDeviceInfoResponse(const QByteArray &data,
                                                ManagementDeviceInfo &outInfo)
{
    // The first byte says how many bytes follow
    const auto fields = data.isEmpty() ? std::nullopt : parseTlvs(data.mid(1, static_cast<quint8>(data.front())));
    if (!fields || fields->isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "No TLV data in device info response";
        return false;
    }
    QMap<quint8, QByteArray> tlvMap;
    for (const Tlv &field : *fields) {
        tlvMap.insert(field.tag, field.value);
    }

    // Extract serial number (TAG_SERIAL = 0x02, 4 bytes big-endian)
    if (tlvMap.contains(TAG_SERIAL)) {
        QByteArray serialBytes = tlvMap[TAG_SERIAL];
        if (serialBytes.length() == 4) {
            outInfo.serialNumber = (static_cast<quint8>(serialBytes[0]) << 24) |
                                  (static_cast<quint8>(serialBytes[1]) << 16) |
                                  (static_cast<quint8>(serialBytes[2]) << 8) |
                                  (static_cast<quint8>(serialBytes[3]));
        } else {
            qCWarning(YubiKeyOathDeviceLog) << "Serial number has invalid length:"
                                            << serialBytes.length() << "(expected 4)";
        }
    }

    // Extract firmware version (TAG_FIRMWARE_VERSION = 0x05, 3+ bytes: major.minor.patch[.build])
    if (tlvMap.contains(TAG_FIRMWARE_VERSION)) {
        QByteArray fwBytes = tlvMap[TAG_FIRMWARE_VERSION];
        if (fwBytes.length() >= 3) {
            outInfo.firmwareVersion = Version(
                static_cast<quint8>(fwBytes[0]),  // major
                static_cast<quint8>(fwBytes[1]),  // minor
                static_cast<quint8>(fwBytes[2])   // patch
            );
            // Note: 4th byte (build/qualifier) is ignored if present
        } else {
            qCWarning(YubiKeyOathDeviceLog) << "Firmware version has invalid length:"
                                            << fwBytes.length() << "(expected at least 3)";
        }
    }

    // Extract form factor (TAG_FORM_FACTOR = 0x04, 1 byte)
    if (tlvMap.contains(TAG_FORM_FACTOR)) {
        QByteArray formBytes = tlvMap[TAG_FORM_FACTOR];
        if (formBytes.length() == 1) {
            outInfo.formFactor = static_cast<quint8>(formBytes[0]);
        }
    }

    // Extract USB capabilities (optional)
    if (tlvMap.contains(TAG_USB_SUPPORTED)) {
        QByteArray usbSupportedBytes = tlvMap[TAG_USB_SUPPORTED];
        if (usbSupportedBytes.length() == 1) {
            outInfo.usbSupported = static_cast<quint8>(usbSupportedBytes[0]);
        }
    }

    if (tlvMap.contains(TAG_USB_ENABLED)) {
        QByteArray usbEnabledBytes = tlvMap[TAG_USB_ENABLED];
        if (usbEnabledBytes.length() == 1) {
            outInfo.usbEnabled = static_cast<quint8>(usbEnabledBytes[0]);
        }
    }

    // Extract NFC capabilities (optional)
    // YubiKey 5 series uses 2-byte bitfield, older devices may use 1 byte
    if (tlvMap.contains(TAG_NFC_SUPPORTED)) {
        QByteArray nfcSupportedBytes = tlvMap[TAG_NFC_SUPPORTED];
        if (nfcSupportedBytes.length() == 2) {
            // YubiKey 5 series: 2 bytes big-endian
            outInfo.nfcSupported = (static_cast<quint8>(nfcSupportedBytes[0]) << 8) |
                                    static_cast<quint8>(nfcSupportedBytes[1]);
        } else if (nfcSupportedBytes.length() == 1) {
            // Older YubiKeys: 1 byte (fallback)
            outInfo.nfcSupported = static_cast<quint8>(nfcSupportedBytes[0]);
        }
    }

    if (tlvMap.contains(TAG_NFC_ENABLED)) {
        QByteArray nfcEnabledBytes = tlvMap[TAG_NFC_ENABLED];
        if (nfcEnabledBytes.length() == 2) {
            // YubiKey 5 series: 2 bytes big-endian
            outInfo.nfcEnabled = (static_cast<quint8>(nfcEnabledBytes[0]) << 8) |
                                  static_cast<quint8>(nfcEnabledBytes[1]);
        } else if (nfcEnabledBytes.length() == 1) {
            // Older YubiKeys: 1 byte (fallback)
            outInfo.nfcEnabled = static_cast<quint8>(nfcEnabledBytes[0]);
        }
    }

    // Extract config locked (optional)
    if (tlvMap.contains(TAG_CONFIG_LOCKED)) {
        QByteArray configLockedBytes = tlvMap[TAG_CONFIG_LOCKED];
        if (configLockedBytes.length() == 1) {
            outInfo.configLocked = (static_cast<quint8>(configLockedBytes[0]) != 0);
        }
    }

    // Extract device flags (optional, 2 bytes)
    if (tlvMap.contains(TAG_DEVICE_FLAGS)) {
        QByteArray flagsBytes = tlvMap[TAG_DEVICE_FLAGS];
        if (flagsBytes.length() == 2) {
            outInfo.deviceFlags = (static_cast<quint8>(flagsBytes[0]) << 8) |
                                 (static_cast<quint8>(flagsBytes[1]));
        }
    }

    // Extract auto-eject timeout (optional)
    if (tlvMap.contains(TAG_AUTO_EJECT_TIMEOUT)) {
        QByteArray timeoutBytes = tlvMap[TAG_AUTO_EJECT_TIMEOUT];
        if (timeoutBytes.length() == 1) {
            outInfo.autoEjectTimeout = static_cast<quint8>(timeoutBytes[0]);
        }
    }

    // Extract challenge-response timeout (optional)
    if (tlvMap.contains(TAG_CHALLENGE_RESPONSE_TIMEOUT)) {
        QByteArray timeoutBytes = tlvMap[TAG_CHALLENGE_RESPONSE_TIMEOUT];
        if (timeoutBytes.length() == 1) {
            outInfo.challengeResponseTimeout = static_cast<quint8>(timeoutBytes[0]);
        }
    }

    qCInfo(YubiKeyOathDeviceLog) << "Parsed device info:"
                                 << "serial=" << outInfo.serialNumber
                                 << "firmware=" << outInfo.firmwareVersion.toString()
                                 << "formFactor=" << outInfo.formFactor
                                 << "(" << formFactorToString(outInfo.formFactor) << ")";

    return true;
}

// =============================================================================
// Helper Functions
// =============================================================================

QString ManagementProtocol::formFactorToString(quint8 formFactor)
{
    switch (formFactor) {
    case FORM_FACTOR_USB_A_KEYCHAIN:
        return QStringLiteral("USB-A Keychain");
    case FORM_FACTOR_USB_A_NANO:
        return QStringLiteral("USB-A Nano");
    case FORM_FACTOR_USB_C_KEYCHAIN:
        return QStringLiteral("USB-C Keychain");
    case FORM_FACTOR_USB_C_NANO:
        return QStringLiteral("USB-C Nano");
    case FORM_FACTOR_USB_C_LIGHTNING:
        return QStringLiteral("USB-C Lightning");
    case FORM_FACTOR_USB_A_BIO_KEYCHAIN:
        return QStringLiteral("USB-A Bio Keychain");
    case FORM_FACTOR_USB_C_BIO_KEYCHAIN:
        return QStringLiteral("USB-C Bio Keychain");
    default:
        return QStringLiteral("Unknown (0x%1)").arg(formFactor, 2, 16, QLatin1Char('0'));
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
