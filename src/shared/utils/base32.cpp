/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "base32.h"

namespace YubiKeyOath {
namespace Shared {

QByteArray decodeBase32(const QString &text)
{
    static constexpr QLatin1StringView alphabet("ABCDEFGHIJKLMNOPQRSTUVWXYZ234567");
    QByteArray bytes;
    quint32 buffer = 0;
    int bits = 0;
    for (const QChar character : text) {
        if (character.isSpace() || character == QLatin1Char('-') || character == QLatin1Char('=')) {
            continue;
        }
        const qsizetype value = alphabet.indexOf(character, 0, Qt::CaseInsensitive);
        if (value < 0) {
            return {};  // Not to be logged: it is a part of the secret
        }
        buffer = buffer << 5 | static_cast<quint32>(value);
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            bytes += static_cast<char>(buffer >> bits & 0xFF);
        }
    }
    return bytes;
}

} // namespace Shared
} // namespace YubiKeyOath
