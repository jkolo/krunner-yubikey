/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "extended_device_info_fetcher.h"
#include "yk_oath_session.h"  // For ExtendedDeviceInfo definition
#include "../logging_categories.h"
#include "../utils/secure_logging.h"

namespace YubiKeyOath {
namespace Daemon {

ExtendedDeviceInfoFetcher::ExtendedDeviceInfoFetcher(
    ApduSender sendApdu,
    QString deviceId,
    quint32 selectSerialNumber,
    const Version &firmwareVersion)
    : m_sendApdu(std::move(sendApdu))
    , m_deviceId(std::move(deviceId))
    , m_selectSerialNumber(selectSerialNumber)
    , m_firmwareVersion(firmwareVersion)
{
}

Result<ExtendedDeviceInfo> ExtendedDeviceInfoFetcher::fetch(const QString &readerName)
{
    qCDebug(YubiKeyOathDeviceLog) << "ExtendedDeviceInfoFetcher::fetch() for device" << m_deviceId;

    ExtendedDeviceInfo info;

    // Strategy 0: OATH SELECT TAG_SERIAL_NUMBER (0x8F) - Nitrokey 3, fastest (no extra APDU)
    // If serial is already available from SELECT, use it (Nitrokey 3 supports this)
    // YubiKeys don't send this tag, so they'll use fallback strategies below
    if (m_selectSerialNumber != 0) {
        info.serialNumber = m_selectSerialNumber;
        qCInfo(YubiKeyOathDeviceLog) << "Serial from OATH SELECT TAG_SERIAL_NUMBER (0x8F):"
                                     << SecureLogging::maskSerial(m_selectSerialNumber);
    }

    // Strategy 1: Try Management GET DEVICE INFO (YubiKey 4.1+)
    if (tryManagementApi(info)) {
        return Result<ExtendedDeviceInfo>::success(info);
    }

    // Early return for Nitrokey: If we have serial from Strategy #0, skip OTP/PIV
    // (those strategies ONLY provide serial number, which we already have)
    if (m_selectSerialNumber != 0) {
        if (!reselectOath()) {
            return Result<ExtendedDeviceInfo>::error(
                QStringLiteral("Failed to re-select OATH application"));
        }

        info.firmwareVersion = m_firmwareVersion;  // From SELECT
        info.deviceModel = detectYubiKeyModel(info.firmwareVersion);
        info.formFactor = 0;  // Unavailable (Nitrokey doesn't support Management API)

        qCInfo(YubiKeyOathDeviceLog) << "Using serial from TAG_SERIAL_NUMBER (Strategy #0):"
                                     << "serial=" << SecureLogging::maskSerial(info.serialNumber)
                                     << "firmware=" << info.firmwareVersion.toString()
                                     << "(skipping OTP/PIV fallbacks - not needed)";

        return Result<ExtendedDeviceInfo>::success(info);
    }

    // Strategy 2: Fallback to OTP GET_SERIAL (YubiKey NEO 3.x.x)
    if (tryOtpApi(readerName, info)) {
        return Result<ExtendedDeviceInfo>::success(info);
    }

    // Strategy 3: Fallback to PIV GET SERIAL (YubiKey NEO, 4, 5)
    if (tryPivApi(info)) {
        return Result<ExtendedDeviceInfo>::success(info);
    }

    // Strategy 4: Final fallback - use OATH SELECT data only
    if (tryOathSelectOnly(info)) {
        return Result<ExtendedDeviceInfo>::success(info);
    }

    return Result<ExtendedDeviceInfo>::error(
        QStringLiteral("Failed to get extended device info"));
}

bool ExtendedDeviceInfoFetcher::tryManagementApi(ExtendedDeviceInfo &info)
{
    qCDebug(YubiKeyOathDeviceLog) << "Attempting Management GET DEVICE INFO";

    const auto answer = ask(ManagementProtocol::createSelectCommand(), ManagementProtocol::createGetDeviceInfoCommand());
    ManagementDeviceInfo mgmtInfo;
    if (!answer || !ManagementProtocol::parseDeviceInfoResponse(*answer, mgmtInfo)) {
        qCDebug(YubiKeyOathDeviceLog) << "Management application not available";
        return false;
    }

    // Success! Got comprehensive device info
    // Only override serial if Management API returned non-zero value
    // (preserves serial from Strategy 0: TAG_SERIAL_NUMBER for Nitrokey)
    if (mgmtInfo.serialNumber != 0) {
        info.serialNumber = mgmtInfo.serialNumber;
    }
    info.firmwareVersion = mgmtInfo.firmwareVersion;
    info.formFactor = mgmtInfo.formFactor;

    // Derive device model from firmware, form factor, and NFC support
    info.deviceModel = detectYubiKeyModel(
        info.firmwareVersion, info.formFactor, mgmtInfo.nfcSupported);

    qCInfo(YubiKeyOathDeviceLog) << "Management GET DEVICE INFO succeeded:"
                                 << "serial=" << SecureLogging::maskSerial(info.serialNumber)
                                 << "firmware=" << info.firmwareVersion.toString()
                                 << "formFactor=" << info.formFactor
                                 << "nfcSupported=" << mgmtInfo.nfcSupported
                                 << "detectedModel=" << QString::number(info.deviceModel, 16);

    // CRITICAL: Re-select OATH application to restore session
    if (!reselectOath()) {
        qCWarning(YubiKeyOathDeviceLog) << "Failed to re-select OATH after Management";
        return false;
    }

    return true;
}

bool ExtendedDeviceInfoFetcher::tryOtpApi(const QString &readerName, ExtendedDeviceInfo &info)
{
    qCDebug(YubiKeyOathDeviceLog) << "Attempting OTP GET_SERIAL";

    const auto answer = ask(OathProtocol::createSelectOtpCommand(), OathProtocol::createOtpGetSerialCommand());
    const std::optional<quint32> serial = answer ? OathProtocol::parseSerialResponse(*answer) : std::nullopt;
    if (!serial) {
        qCDebug(YubiKeyOathDeviceLog) << "No serial number from the OTP application";
        (void)reselectOath();
        return false;
    }
    if (*serial != 0) {
        info.serialNumber = *serial;
    }

    // Parse reader name for NEO detection (Yubico method)
    const auto readerInfo = OathProtocol::parseReaderNameInfo(readerName);
    if (readerInfo.valid && readerInfo.isNEO) {
        // YubiKey NEO detected via reader name
        info.formFactor = readerInfo.formFactor;  // USB_A_KEYCHAIN (0x01)

        // Use firmware Version(3, 4, 0) as default for NEO
        // (OATH SELECT returns OATH app version 0.2.1, not device firmware)
        info.firmwareVersion = Version(3, 4, 0);

        // Detect model with NEO series (firmware 3.x.x → YubiKeyNEO)
        info.deviceModel = detectYubiKeyModel(info.firmwareVersion, info.formFactor);

        qCInfo(YubiKeyOathDeviceLog) << "OTP GET_SERIAL + reader name parsing succeeded:"
                                     << "serial=" << SecureLogging::maskSerial(info.serialNumber)
                                     << "model=NEO formFactor=" << info.formFactor
                                     << "firmware=" << info.firmwareVersion.toString();

        return true;
    }

    // Non-NEO device: get firmware from OATH SELECT
    const std::optional<Version> version = reselectOath();
    if (!version) {
        return false;
    }
    info.firmwareVersion = *version;

    // Derive device model from firmware only (no form factor available)
    info.formFactor = 0;  // Unavailable via OTP
    info.deviceModel = detectYubiKeyModel(info.firmwareVersion, info.formFactor);

    qCInfo(YubiKeyOathDeviceLog) << "OTP GET_SERIAL succeeded:"
                                 << "serial=" << SecureLogging::maskSerial(info.serialNumber)
                                 << "firmware=" << info.firmwareVersion.toString();

    return true;
}

bool ExtendedDeviceInfoFetcher::tryPivApi(ExtendedDeviceInfo &info)
{
    qCDebug(YubiKeyOathDeviceLog) << "Attempting PIV GET SERIAL";

    const auto answer = ask(OathProtocol::createSelectPivCommand(), OathProtocol::createPivGetSerialCommand());
    const std::optional<quint32> serial = answer ? OathProtocol::parseSerialResponse(*answer) : std::nullopt;
    const std::optional<Version> version = reselectOath();
    if (!serial || !version) {
        qCDebug(YubiKeyOathDeviceLog) << "No serial number from the PIV application";
        return false;
    }
    if (*serial != 0) {
        info.serialNumber = *serial;
    }
    info.firmwareVersion = *version;

    // Derive device model from firmware only (no form factor available)
    info.formFactor = 0;  // Unavailable via PIV
    info.deviceModel = detectYubiKeyModel(info.firmwareVersion);

    qCInfo(YubiKeyOathDeviceLog) << "PIV GET SERIAL succeeded:"
                                 << "serial=" << SecureLogging::maskSerial(info.serialNumber)
                                 << "firmware=" << info.firmwareVersion.toString();

    return true;
}

bool ExtendedDeviceInfoFetcher::tryOathSelectOnly(ExtendedDeviceInfo &info)
{
    qCDebug(YubiKeyOathDeviceLog) << "Using OATH SELECT data as final fallback";

    const std::optional<Version> version = reselectOath();
    if (!version) {
        return false;
    }
    const Version firmware = *version;

    info.serialNumber = 0;  // Unavailable (final fallback - no serial available)
    info.firmwareVersion = firmware;
    info.deviceModel = detectYubiKeyModel(firmware);
    info.formFactor = 0;  // Unavailable

    qCInfo(YubiKeyOathDeviceLog) << "Final fallback succeeded (no serial available):"
                                 << "firmware=" << info.firmwareVersion.toString();

    return true;
}

std::optional<QByteArray> ExtendedDeviceInfoFetcher::ask(const CommandApdu &select, const CommandApdu &command)
{
    const std::optional<ResponseApdu> selected = m_sendApdu(select);
    if (!selected || !selected->isSuccess()) {
        return std::nullopt;
    }
    const std::optional<ResponseApdu> answer = m_sendApdu(command);
    return answer && answer->isSuccess() ? std::optional(answer->data) : std::nullopt;
}

std::optional<Version> ExtendedDeviceInfoFetcher::reselectOath()
{
    const std::optional<ResponseApdu> answer = m_sendApdu(OathProtocol::createSelectCommand());
    const auto selected = answer && answer->isSuccess() ? OathProtocol::parseSelectResponse(answer->data) : std::nullopt;
    if (!selected) {
        qCWarning(YubiKeyOathDeviceLog) << "Failed to re-select OATH application";
        return std::nullopt;
    }
    return selected->version;
}

} // namespace Daemon
} // namespace YubiKeyOath
