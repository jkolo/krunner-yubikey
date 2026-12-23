/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_details.h"
#include "tlv.h"
#include "../logging_categories.h"

#include <QtEndian>

#include <algorithm>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

// The commands and fields are the ones that yubikit uses (management.py, yubiotp.py)

namespace {

/// More than any key has. There are two since firmware 5.7.
constexpr quint8 MAX_PAGES = 16;

constexpr quint8 TAG_SERIAL_NUMBER = 0x02;
constexpr quint8 TAG_FORM_FACTOR = 0x04;
constexpr quint8 TAG_VERSION = 0x05;
constexpr quint8 TAG_NFC_SUPPORTED = 0x0D;
constexpr quint8 TAG_MORE_PAGES = 0x10;

/// @return The data that the key answers, or nothing if it refuses the command
OathResult<std::optional<QByteArray>> ask(const CommandSender &send, const CommandApdu &command)
{
    return send(command).transform([](const ResponseApdu &response) {
        return response.isSuccess() ? std::optional(response.data) : std::nullopt;
    });
}

quint32 toSerialNumber(const QByteArray &bytes)
{
    return std::cmp_equal(bytes.size(), sizeof(quint32)) ? qFromBigEndian<quint32>(bytes.constData()) : 0;
}

std::optional<Version> toVersion(const QByteArray &bytes)
{
    if (bytes.size() < 3) {
        return std::nullopt;
    }
    const auto number = [&bytes](qsizetype index) { return static_cast<quint8>(bytes.at(index)); };
    return Version(number(0), number(1), number(2));
}

/// @return What the Management application tells, or nothing if it is disabled or too old for that
OathResult<QList<Tlv>> readManagementFields(const CommandSender &send)
{
    const auto selected = ask(send, CommandApdu::select(QByteArray::fromHex("a000000527471117")));
    if (!selected) {
        return std::unexpected(selected.error());
    }

    QList<Tlv> fields;
    for (quint8 page = 0; *selected && page < MAX_PAGES; ++page) {
        const auto answer = ask(send, {.instruction = 0x1D, .p1 = page});
        if (!answer) {
            return std::unexpected(answer.error());
        }
        // The first byte is the number of the others
        const QByteArray data = answer->value_or(QByteArray());
        const auto fieldsOfPage = !data.isEmpty() && data.size() - 1 == static_cast<quint8>(data.front())
            ? parseTlvs(data.sliced(1)) : std::nullopt;
        if (!fieldsOfPage) {
            break;
        }
        fields += *fieldsOfPage;
        if (findTlv(*fieldsOfPage, TAG_MORE_PAGES) != QByteArray::fromHex("01")) {
            break;
        }
    }
    return fields;
}

struct OtpDetails {
    std::optional<Version> version;
    quint32 serialNumber = 0;
};

/// @return Nothing but zeros if the OTP application is disabled
OathResult<OtpDetails> readOtpDetails(const CommandSender &send)
{
    const auto selected = ask(send, CommandApdu::select(QByteArray::fromHex("a0000005272001")));
    if (!selected) {
        return std::unexpected(selected.error());
    }
    if (!*selected) {
        return OtpDetails();
    }
    const auto serialNumber = ask(send, {.instruction = 0x01, .p1 = 0x10});
    if (!serialNumber) {
        return std::unexpected(serialNumber.error());
    }
    return OtpDetails{.version = toVersion(**selected), .serialNumber = toSerialNumber(serialNumber->value_or(QByteArray()))};
}

} // namespace

OathResult<DeviceDetails> readYubiKeyDetails(const CommandSender &send, const Version &oathVersion)
{
    // The OATH application of a NEO has a version of its own
    const bool isNeo = oathVersion < Version(3, 0, 0);
    DeviceDetails details;
    details.firmwareVersion = isNeo ? Version(3, 0, 0) : oathVersion;
    quint8 formFactor = 0;
    bool hasNfc = false;

    // Older keys do not know the command, and a NEO would not find its other applications after this SELECT
    if (oathVersion >= Version(4, 1, 0)) {
        const OathResult<QList<Tlv>> fields = readManagementFields(send);
        if (!fields) {
            return std::unexpected(fields.error());
        }
        const auto valueOf = [&fields](quint8 tag) { return findTlv(*fields, tag).value_or(QByteArray()); };
        details.firmwareVersion = toVersion(valueOf(TAG_VERSION)).value_or(oathVersion);
        details.serialNumber = toSerialNumber(valueOf(TAG_SERIAL_NUMBER));
        const QByteArray shape = valueOf(TAG_FORM_FACTOR);
        formFactor = shape.isEmpty() ? 0 : static_cast<quint8>(shape.front());
        hasNfc = std::ranges::any_of(valueOf(TAG_NFC_SUPPORTED), [](char byte) { return byte != 0; });
    }

    if (details.serialNumber == 0) {
        const OathResult<OtpDetails> otp = readOtpDetails(send);
        if (!otp) {
            return std::unexpected(otp.error());
        }
        details.serialNumber = otp->serialNumber;
        if (isNeo && otp->version) {
            details.firmwareVersion = *otp->version;
        }
    }

    details.model = DeviceModel::yubiKey(details.firmwareVersion, formFactor, hasNfc);
    details.formFactor = formFactor & 0x0F;
    qCDebug(YubiKeyOathDeviceLog) << "The key is a" << details.model.name() << "with firmware" << details.firmwareVersion.toString()
                                  << "- form factor:" << formFactor << "NFC:" << hasNfc
                                  << "serial number known:" << (details.serialNumber != 0);
    return details;
}

} // namespace Daemon
} // namespace YubiKeyOath
