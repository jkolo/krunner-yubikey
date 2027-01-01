/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"
#include "apdu.h"
#include "shared/types/oath_credential.h"
#include "shared/types/oath_credential_data.h"
#include "shared/utils/version.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Commands and answers of the OATH application
 *
 * YubiKeys follow https://developers.yubico.com/OATH/YKOATH_Protocol.html. The secrets application of a
 * Nitrokey 3 (https://github.com/Nitrokey/trussed-secrets-app) speaks the same protocol with a few
 * differences, which are noted here.
 *
 * These functions only convert data. YkOathSession exchanges it with the key.
 */
namespace OathProtocol {

using namespace YubiKeyOath::Shared;

/// Length of a TOTP time step in seconds if the name of the credential does not say otherwise
inline constexpr int DEFAULT_PERIOD = 30;

/// What the key calculates a code for
struct TimeStep {
    QByteArray challenge;   ///< empty for HOTP, because the key counts these codes itself
    qint64 validUntil = 0;  ///< Unix time when the next TOTP code follows, 0 for HOTP
};

/**
 * @brief Gets the current time step of TOTP (RFC 6238)
 * @param period Length of a time step in seconds
 *
 * A code is as old as its challenge. The key can answer much later, because it waits for a touch.
 */
[[nodiscard]] TimeStep currentTimeStep(int period);

/// @return The name that tells the period, too, because a key only stores the name. Also if the period is the usual one, but
/// the name would be taken for one with a period, such as "24/7 Support".
[[nodiscard]] QString nameWithPeriod(const QString &name, int period);

/// @return What a key stores of a name: at most 64 bytes in UTF-8, without a cut inside a letter
[[nodiscard]] QByteArray storedName(const QString &name);

// Commands

[[nodiscard]] CommandApdu createSelectCommand();

/// Lists the credentials without codes. From version 4.11.0 of its application on (firmware 1.5), a
/// Nitrokey can add the properties to each of them. Older versions ignore the wish.
[[nodiscard]] CommandApdu createListCommand(bool withProperties = false);

/// @param challenge The one of a TimeStep
[[nodiscard]] CommandApdu createCalculateCommand(const QString &name, const QByteArray &challenge);

/// Lists the credentials with the codes of all that need no touch. A Nitrokey does not know this command.
[[nodiscard]] CommandApdu createCalculateAllCommand(const QByteArray &challenge);

/// Unlocks the key
/// @param response Proof for the key that we know the password: HMAC of the challenge from SELECT
/// @param challenge The key has to answer with its HMAC
[[nodiscard]] CommandApdu createValidateCommand(const QByteArray &response, const QByteArray &challenge);

/// @return Nothing if the secret is not valid
[[nodiscard]] std::optional<CommandApdu> createPutCommand(const OathCredentialData &data);
[[nodiscard]] CommandApdu createDeleteCommand(const QString &name);

/// Sets the password
/// @param key Made from the password
/// @param response HMAC of the challenge, which shows that the key has arrived correctly
[[nodiscard]] CommandApdu createSetCodeCommand(const QByteArray &key, const QByteArray &challenge, const QByteArray &response);
[[nodiscard]] CommandApdu createRemoveCodeCommand();

// Answers. The functions return nothing if the data is incomplete.

struct SelectResponse {
    QString deviceId;          ///< in hex: the serial number if it is in here, otherwise the salt
    QByteArray salt;           ///< goes into the key that is made from the password. A Nitrokey with a PIN sends none.
    QByteArray challenge;      ///< for VALIDATE. If the key has no password, there is none.
    Version version;           ///< of the OATH application. For a YubiKey, it is the one of the firmware.
    quint32 serialNumber = 0;  ///< 0 for a YubiKey, which does not tell it in here
};
[[nodiscard]] std::optional<SelectResponse> parseSelectResponse(const QByteArray &data);

/// @return The credentials that give codes. A Nitrokey also lists others, such as saved passwords.
[[nodiscard]] std::optional<QList<OathCredential>> parseListResponse(const QByteArray &data, bool withProperties = false);
/// @return The names of all entries without properties
[[nodiscard]] std::optional<QStringList> parseListedNames(const QByteArray &data);

[[nodiscard]] std::optional<QString> parseCalculateResponse(const QByteArray &data);

/// @return The credentials without their codes, which the key has calculated as if all periods were the default one
[[nodiscard]] std::optional<QList<OathCredential>> parseCalculateAllResponse(const QByteArray &data);

/// @return The HMAC of our challenge
[[nodiscard]] std::optional<QByteArray> parseValidateResponse(const QByteArray &data);

/// @param value The number of digits, followed by four bytes from the HMAC (RFC 4226, 5.3)
[[nodiscard]] QString formatCode(const QByteArray &value);

/// @return Why a key has refused a command. It must not have been locked, except for SELECT and VALIDATE.
[[nodiscard]] OathError errorOf(const CommandApdu &command, quint16 statusWord);

} // namespace OathProtocol
} // namespace Daemon
} // namespace YubiKeyOath
