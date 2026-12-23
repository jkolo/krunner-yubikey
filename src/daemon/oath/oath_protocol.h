/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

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

// Status words
inline constexpr quint16 SW_SECURITY_STATUS_NOT_SATISFIED = 0x6982;
inline constexpr quint16 SW_NAME_EXISTS = 0x6983;  ///< Nitrokey since firmware 1.6; a YubiKey overwrites
inline constexpr quint16 SW_NO_SUCH_OBJECT = 0x6984;
inline constexpr quint16 SW_CONDITIONS_NOT_SATISFIED = 0x6985;
inline constexpr quint16 SW_WRONG_DATA = 0x6A80;
inline constexpr quint16 SW_INSUFFICIENT_SPACE = 0x6A84;
inline constexpr quint16 SW_INS_NOT_SUPPORTED = 0x6D00;
inline constexpr quint16 SW_CLA_NOT_SUPPORTED = 0x6E00;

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

/// @return What a key stores of a name: at most 64 bytes in UTF-8, without a cut inside a letter
[[nodiscard]] QByteArray storedName(const QString &name);

/// @return The bytes of a secret, or none if it is not valid Base32 (RFC 4648). Padding can be missing.
[[nodiscard]] QByteArray decodeBase32(const QString &base32);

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
    QByteArray salt;           ///< goes into the key that is made from the password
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

/// @param validUntil End of the time step for which the codes were calculated
/// @return The credentials, with codes for those whose time steps have the default length
[[nodiscard]] std::optional<QList<OathCredential>> parseCalculateAllResponse(const QByteArray &data, qint64 validUntil);

/// @return The HMAC of our challenge
[[nodiscard]] std::optional<QByteArray> parseValidateResponse(const QByteArray &data);

/// @param value The number of digits, followed by four bytes from the HMAC (RFC 4226, 5.3)
[[nodiscard]] QString formatCode(const QByteArray &value);

// Serial number of a YubiKey

[[nodiscard]] CommandApdu createSelectOtpCommand();
[[nodiscard]] CommandApdu createOtpGetSerialCommand();
[[nodiscard]] CommandApdu createSelectPivCommand();
[[nodiscard]] CommandApdu createPivGetSerialCommand();
/// Parses the answer of both applications
[[nodiscard]] std::optional<quint32> parseSerialResponse(const QByteArray &data);

/**
 * @brief What the name of a card reader tells about the key in it
 *
 * The YubiKey NEO does not know the Management application, but its reader is called for example
 * "Yubico YubiKey NEO OTP+U2F+CCID (0003507404) 00 00".
 */
struct ReaderNameInfo {
    bool isNEO = false;
    quint32 serialNumber = 0;  ///< the ten digits in parentheses, 0 without them
    quint8 formFactor = 0;     ///< USB-A keychain for a NEO, because there were no others, otherwise 0
    bool valid = false;        ///< whether any of the above is known
};
[[nodiscard]] ReaderNameInfo parseReaderNameInfo(const QString &readerName);

} // namespace OathProtocol
} // namespace Daemon
} // namespace YubiKeyOath
