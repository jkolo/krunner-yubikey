/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef YUBIKEY_OATH_SECURE_LOGGING_H
#define YUBIKEY_OATH_SECURE_LOGGING_H

#include <QString>
#include <QByteArray>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Utility functions for secure logging without exposing sensitive data.
 *
 * SECURITY POLICY:
 * - NEVER log cryptographic keys, HMAC responses, or derived secrets
 * - NEVER log TOTP/HOTP codes in plaintext
 * - NEVER log complete APDU command/response bytes
 * - Use high-level descriptions instead of raw data
 */
namespace SecureLogging {

/**
 * @brief Returns APDU command description without raw bytes.
 * @param ins APDU instruction byte
 */
inline QString apduDescription(quint8 ins)
{
    switch (ins) {
    case 0xA4: return QStringLiteral("SELECT");
    case 0xA1: return QStringLiteral("LIST");
    case 0xA2: return QStringLiteral("CALCULATE");
    case 0xA5: return QStringLiteral("SEND_REMAINING");
    case 0xC0: return QStringLiteral("GET_RESPONSE");
    case 0x01: return QStringLiteral("PUT");
    case 0x02: return QStringLiteral("DELETE");
    case 0x03: return QStringLiteral("SET_CODE");
    case 0x04: return QStringLiteral("RESET");
    case 0xA3: return QStringLiteral("VALIDATE");
    default: return QStringLiteral("CMD_0x%1").arg(ins, 2, 16, QLatin1Char('0'));
    }
}

/**
 * @brief Returns safe APDU command info for logging.
 * Shows only the instruction. The length would tell the one of the secret in PUT.
 */
inline QString safeApduInfo(const QByteArray &command)
{
    if (command.length() < 4) {
        return QStringLiteral("[invalid APDU]");
    }
    if (command.sliced(1, 3) == QByteArray::fromHex("A40001")) {
        return QStringLiteral("CALCULATE_ALL");  // It has the same instruction as SELECT
    }
    return apduDescription(static_cast<quint8>(command[1]));
}

} // namespace SecureLogging
} // namespace Daemon
} // namespace YubiKeyOath

#endif // YUBIKEY_OATH_SECURE_LOGGING_H
