/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "apdu.h"

#include <QtEndian>

namespace YubiKeyOath {
namespace Daemon {

CommandApdu CommandApdu::select(const QByteArray &application)
{
    return {.instruction = 0xA4, .p1 = 0x04, .data = application};
}

QByteArray CommandApdu::toBytes() const
{
    Q_ASSERT(data.size() <= MAX_DATA);
    QByteArray bytes(1, '\0');  // class of commands without secure messaging
    bytes += static_cast<char>(instruction);
    bytes += static_cast<char>(p1);
    bytes += static_cast<char>(p2);
    if (!data.isEmpty()) {
        bytes += static_cast<char>(data.size());
        bytes += data;
    }
    if (data.isEmpty() || expectsData) {
        bytes += '\0';  // stands for 256 bytes, the longest answer
    }
    return bytes;
}

std::optional<ResponseApdu> ResponseApdu::fromBytes(const QByteArray &bytes)
{
    const qsizetype size = bytes.size() - 2;
    if (size < 0) {
        return std::nullopt;
    }
    return ResponseApdu{.data = bytes.first(size), .statusWord = qFromBigEndian<quint16>(bytes.sliced(size).constData())};
}

} // namespace Daemon
} // namespace YubiKeyOath
