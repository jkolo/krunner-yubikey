/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "device_details.h"
#include "tlv.h"
#include "../logging_categories.h"

#include <QtEndian>

#include <algorithm>
#include <functional>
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

/// @return The data that the key answers, or nothing if it refuses the command or if the answer gets lost
using Question = std::function<std::optional<QByteArray>(const CommandApdu &command)>;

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
QList<Tlv> readManagementFields(const Question &ask)
{
    QList<Tlv> fields;
    const bool isSelected = ask(CommandApdu::select(QByteArray::fromHex("a000000527471117"))).has_value();
    for (quint8 page = 0; isSelected && page < MAX_PAGES; ++page) {
        // The first byte is the number of the others
        const QByteArray data = ask({.instruction = 0x1D, .p1 = page}).value_or(QByteArray());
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
OtpDetails readOtpDetails(const Question &ask)
{
    const std::optional<QByteArray> selected = ask(CommandApdu::select(QByteArray::fromHex("a0000005272001")));
    if (!selected) {
        return {};
    }
    const QByteArray serialNumber = ask({.instruction = 0x01, .p1 = 0x10}).value_or(QByteArray());
    return {.version = toVersion(*selected), .serialNumber = toSerialNumber(serialNumber)};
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
    bool isGone = false;

    const Question ask = [&](const CommandApdu &command) -> std::optional<QByteArray> {
        const OathResult<ResponseApdu> response = send(command);
        if (!response) {
            details.isComplete = false;
            isGone |= response.error().kind == OathError::Kind::CardGone;
            return std::nullopt;
        }
        return response->isSuccess() ? std::optional(response->data) : std::nullopt;
    };

    // Older keys do not know the command, and a NEO would not find its other applications after this SELECT
    if (oathVersion >= Version(4, 1, 0)) {
        const QList<Tlv> fields = readManagementFields(ask);
        const auto valueOf = [&fields](quint8 tag) { return findTlv(fields, tag).value_or(QByteArray()); };
        details.firmwareVersion = toVersion(valueOf(TAG_VERSION)).value_or(oathVersion);
        details.serialNumber = toSerialNumber(valueOf(TAG_SERIAL_NUMBER));
        const QByteArray shape = valueOf(TAG_FORM_FACTOR);
        formFactor = shape.isEmpty() ? 0 : static_cast<quint8>(shape.front());
        hasNfc = std::ranges::any_of(valueOf(TAG_NFC_SUPPORTED), [](char byte) { return byte != 0; });
    }

    if (details.serialNumber == 0) {
        const OtpDetails otp = readOtpDetails(ask);
        details.serialNumber = otp.serialNumber;
        if (isNeo && otp.version) {
            details.firmwareVersion = *otp.version;
        }
    }
    if (isGone) {
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }

    details.model = DeviceModel::yubiKey(details.firmwareVersion, formFactor, hasNfc);
    details.formFactor = formFactor & 0x0F;
    qCDebug(YubiKeyOathDeviceLog) << "The key is a" << details.model.name() << "with firmware" << details.firmwareVersion.toString()
                                  << "- form factor:" << formFactor << "NFC:" << hasNfc
                                  << "serial number known:" << (details.serialNumber != 0)
                                  << "answered everything:" << details.isComplete;
    return details;
}

} // namespace Daemon
} // namespace YubiKeyOath
