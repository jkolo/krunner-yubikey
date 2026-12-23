/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "yk_oath_session.h"
#include "extended_device_info_fetcher.h"
#include "oath_error_codes.h"
#include "../logging_categories.h"
#include "../pcsc/card_connection.h"
#include "../utils/secure_logging.h"
#include "../utils/password_derivation.h"

#include <KLocalizedString>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>
#include <QThread>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

QString toHex(quint16 statusWord)
{
    return QStringLiteral("%1").arg(statusWord, 4, 16, QLatin1Char('0'));
}

/// Far more than a key can store. Each part holds up to 256 bytes.
constexpr int MAX_PARTS = 256;

} // namespace

YkOathSession::YkOathSession(CardConnection &card, QString deviceId)
    : YkOathSession(card, std::move(deviceId), {.nextPartInstruction = 0xA5, .calculateExpectsData = false})
{
}

YkOathSession::YkOathSession(CardConnection &card, QString deviceId, const Dialect &dialect)
    : m_card(card)
    , m_deviceId(std::move(deviceId))
    , m_dialect(dialect)
{
    qCDebug(YubiKeyOathDeviceLog) << "YkOathSession created for device" << m_deviceId;
}

YkOathSession::~YkOathSession()
{
    qCDebug(YubiKeyOathDeviceLog) << "YkOathSession destroyed for device" << m_deviceId;
}

// =============================================================================
// PC/SC Communication
// =============================================================================

std::optional<ResponseApdu> YkOathSession::send(const CommandApdu &command)
{
    QByteArray bytes = command.toBytes();
    qCDebug(YubiKeyOathDeviceLog) << "Sending to device" << m_deviceId << SecureLogging::safeApduInfo(bytes);

    QByteArray data;
    for (int part = 0; part < MAX_PARTS; ++part) {
        if (const qint64 pause = m_sinceLastCommand.isValid() ? m_rateLimitMs - m_sinceLastCommand.elapsed() : 0; pause > 0) {
            QThread::msleep(pause);
        }
        const std::expected<QByteArray, LONG> answer = m_card.transmit(bytes);
        m_sinceLastCommand.start();
        if (!answer) {
            qCWarning(YubiKeyOathDeviceLog) << "No answer from device" << m_deviceId << "- PC/SC error" << Qt::hex << answer.error();
            return std::nullopt;
        }
        qCDebug(YubiKeyOathDeviceLog) << "APDU response:" << SecureLogging::safeByteInfo(*answer);
        const std::optional<ResponseApdu> response = ResponseApdu::fromBytes(*answer);
        if (!response) {
            return std::nullopt;
        }
        data += response->data;
        if (response->statusWord >> 8 != 0x61) {  // the lower byte would say how many bytes are left
            return ResponseApdu{.data = data, .statusWord = response->statusWord};
        }
        bytes = CommandApdu{.instruction = m_dialect.nextPartInstruction}.toBytes();
    }
    qCWarning(YubiKeyOathDeviceLog) << "The answer of device" << m_deviceId << "does not end";
    return std::nullopt;
}

// =============================================================================
// High-level OATH Operations
// =============================================================================

Result<void> YkOathSession::selectOathApplication(QByteArray &outChallenge, Version &outFirmwareVersion)
{
    qCDebug(YubiKeyOathDeviceLog) << "selectOathApplication() for device" << m_deviceId;

    const std::optional<ResponseApdu> response = send(OathProtocol::createSelectCommand());
    if (!response) {
        return Result<void>::error(i18n("Failed to select OATH application"));
    }
    const auto selected = response->isSuccess() ? OathProtocol::parseSelectResponse(response->data) : std::nullopt;
    if (!selected) {
        qCDebug(YubiKeyOathDeviceLog) << "SELECT failed:" << toHex(response->statusWord);
        return Result<void>::error(i18n("Failed to parse SELECT response"));
    }
    outChallenge = selected->challenge;
    outFirmwareVersion = selected->version;
    m_deviceId = selected->deviceId;
    m_firmwareVersion = selected->version;
    m_selectSerialNumber = selected->serialNumber;
    m_requiresPassword = !selected->challenge.isEmpty();

    qCDebug(YubiKeyOathDeviceLog) << "SELECT successful, device ID:" << m_deviceId
             << "firmware:" << m_firmwareVersion.toString()
             << "requiresPassword:" << m_requiresPassword
             << "serial:" << SecureLogging::maskSerial(m_selectSerialNumber);
    return Result<void>::success();
}

Result<GenerateCodeResult> YkOathSession::calculateCode(const OathCredential &credential)
{
    qCDebug(YubiKeyOathDeviceLog) << "calculateCode() for" << credential.originalName << "on device" << m_deviceId
                                   << "with period" << credential.period;

    const OathProtocol::TimeStep step = credential.isTotp ? OathProtocol::currentTimeStep(credential.period)
                                                          : OathProtocol::TimeStep();
    CommandApdu command = OathProtocol::createCalculateCommand(credential.originalName, step.challenge);
    command.expectsData = m_dialect.calculateExpectsData;
    const std::optional<ResponseApdu> response = send(command);
    if (!response) {
        return Result<GenerateCodeResult>::error(i18n("Failed to communicate with device"));
    }
    if (response->statusWord == OathProtocol::SW_CONDITIONS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Touch required (SW=6985)";
        return Result<GenerateCodeResult>::error(i18n("Touch required"));
    }
    // A Nitrokey also answers this if nobody touched it in time
    if (response->statusWord == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Password required for CALCULATE (SW=6982)";
        return Result<GenerateCodeResult>::error(OathErrorCodes::PASSWORD_REQUIRED);
    }
    const auto code = response->isSuccess() ? OathProtocol::parseCalculateResponse(response->data) : std::nullopt;
    if (!code) {
        qCDebug(YubiKeyOathDeviceLog) << "CALCULATE failed:" << toHex(response->statusWord);
        return Result<GenerateCodeResult>::error(i18n("Failed to parse TOTP code from response"));
    }
    return Result<GenerateCodeResult>::success({.code = *code, .validUntil = step.validUntil});
}

Result<QList<OathCredential>> YkOathSession::calculateAll()
{
    qCDebug(YubiKeyOathDeviceLog) << "calculateAll() for device" << m_deviceId;

    const OathProtocol::TimeStep step = OathProtocol::currentTimeStep(OathProtocol::DEFAULT_PERIOD);
    const std::optional<ResponseApdu> response = send(OathProtocol::createCalculateAllCommand(step.challenge));
    if (!response) {
        return Result<QList<OathCredential>>::error(i18n("Failed to calculate codes"));
    }
    if (response->statusWord == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Password required for CALCULATE ALL";
        return Result<QList<OathCredential>>::error(OathErrorCodes::PASSWORD_REQUIRED);
    }
    // Anything else is a failure as well, not a device without credentials
    auto credentials = response->isSuccess() ? OathProtocol::parseCalculateAllResponse(response->data, step.validUntil) : std::nullopt;
    if (!credentials) {
        qCWarning(YubiKeyOathDeviceLog) << "CALCULATE ALL failed:" << toHex(response->statusWord);
        return Result<QList<OathCredential>>::error(i18n("Failed to calculate codes"));
    }
    for (OathCredential &credential : *credentials) {
        credential.deviceId = m_deviceId;
    }
    qCDebug(YubiKeyOathDeviceLog) << "Calculated codes for" << credentials->size() << "credentials";
    return Result<QList<OathCredential>>::success(*credentials);
}

Result<QStringList> YkOathSession::storedNames()
{
    const Result<QList<OathCredential>> credentials = calculateAll();
    if (credentials.isError()) {
        return Result<QStringList>::error(credentials.error());
    }
    QStringList names;
    for (const OathCredential &credential : credentials.value()) {
        names.append(credential.originalName);
    }
    return Result<QStringList>::success(names);
}

Result<void> YkOathSession::authenticate(const QString &password, const QString &deviceId)
{
    qCDebug(YubiKeyOathDeviceLog) << "authenticate() for device" << m_deviceId;

// STEP 1: Execute SELECT to get fresh challenge from YubiKey
    // YubiKey does NOT maintain challenge state between VALIDATE commands
    qCDebug(YubiKeyOathDeviceLog) << "Executing SELECT to obtain fresh challenge";

    QByteArray freshChallenge;
    Version firmwareVersion;  // Not used in authentication flow
    auto selectResult = selectOathApplication(freshChallenge, firmwareVersion);
    if (selectResult.isError()) {
        qCDebug(YubiKeyOathDeviceLog) << "SELECT failed:" << selectResult.error();
        return selectResult;
    }

    if (freshChallenge.isEmpty()) {
        qCDebug(YubiKeyOathDeviceLog) << "No challenge in SELECT response";
        return Result<void>::error(i18n("No challenge received from YubiKey"));
    }

    qCDebug(YubiKeyOathDeviceLog) << "Fresh challenge obtained from SELECT";

    // STEP 2: Derive key from password using PBKDF2
    const QByteArray salt = QByteArray::fromHex(deviceId.toLatin1());
    const QByteArray key = PasswordDerivation::deriveKeyPbkdf2(
        password.toUtf8(),
        salt,
        PasswordDerivation::OATH_PBKDF2_ITERATIONS,
        PasswordDerivation::OATH_DERIVED_KEY_LENGTH
    );

    qCDebug(YubiKeyOathDeviceLog) << "Derived encryption key from password (PBKDF2)";

    // STEP 3: Calculate HMAC-SHA1 response using fresh challenge
    const QByteArray hmacResponse = QMessageAuthenticationCode::hash(
        freshChallenge,
        key,
        QCryptographicHash::Sha1
    );

    qCDebug(YubiKeyOathDeviceLog) << "Computed HMAC response for authentication";

    // STEP 4: Create and send VALIDATE command
    // Generate our challenge for mutual authentication
    QByteArray ourChallenge;
    for (int i = 0; i < 8; ++i) {
        ourChallenge.append(static_cast<char>(QRandomGenerator::global()->bounded(256)));
    }
    qCDebug(YubiKeyOathDeviceLog) << "Generated challenge for mutual authentication";

    const std::optional<ResponseApdu> response = send(OathProtocol::createValidateCommand(hmacResponse, ourChallenge));
    if (!response) {
        return Result<void>::error(i18n("Authentication failed - no response"));
    }

    // STEP 5: Check status word
    if (response->isSuccess()) {
        // STEP 6: The key has to know the password, too. Otherwise it could be another one that accepts any password.
        if (OathProtocol::parseValidateResponse(response->data)
            != QMessageAuthenticationCode::hash(ourChallenge, key, QCryptographicHash::Sha1)) {
            qCWarning(YubiKeyOathDeviceLog) << "The key did not prove that it knows the password";
            return Result<void>::error(i18n("Authentication failed"));
        }
        qCDebug(YubiKeyOathDeviceLog) << "Authentication successful";
        return Result<void>::success();
    }
    if (response->statusWord == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCDebug(YubiKeyOathDeviceLog) << "Wrong password";
        return Result<void>::error(i18n("Wrong password"));
    }

    qCDebug(YubiKeyOathDeviceLog) << "Authentication failed:" << toHex(response->statusWord);
    return Result<void>::error(i18n("Authentication failed"));
}

Result<void> YkOathSession::putCredential(const OathCredentialData &data)
{
    qCDebug(YubiKeyOathDeviceLog) << "putCredential() for device" << m_deviceId
                                   << "credential:" << data.name;

    // Validate credential data
    const QString validationError = data.validate();
    if (!validationError.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Invalid credential data:" << validationError;
        return Result<void>::error(validationError);
    }

    const std::optional<CommandApdu> command = OathProtocol::createPutCommand(data);
    if (!command) {
        qCWarning(YubiKeyOathDeviceLog) << "The secret is not valid Base32";
        return Result<void>::error(i18n("Failed to encode credential data"));
    }
    const std::optional<ResponseApdu> response = send(*command);
    if (!response) {
        return Result<void>::error(i18n("No response from YubiKey"));
    }
    if (response->isSuccess()) {
        qCDebug(YubiKeyOathDeviceLog) << "Credential added successfully";
        return Result<void>::success();
    }
    const quint16 sw = response->statusWord;

    // Handle specific error cases
    if (sw == OathProtocol::SW_NAME_EXISTS) {
        qCWarning(YubiKeyOathDeviceLog) << "The key refuses to overwrite an entry";
        return Result<void>::error(i18n("Credential with this name already exists on the YubiKey"));
    }

    if (sw == OathProtocol::SW_INSUFFICIENT_SPACE) {
        qCWarning(YubiKeyOathDeviceLog) << "Insufficient space on YubiKey";
        return Result<void>::error(i18n("Insufficient space on YubiKey"));
    }

    if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCWarning(YubiKeyOathDeviceLog) << "Authentication required";
        return Result<void>::error(i18n("Authentication required - YubiKey is password protected"));
    }

    if (sw == OathProtocol::SW_WRONG_DATA) {
        qCWarning(YubiKeyOathDeviceLog) << "Wrong data format";
        return Result<void>::error(i18n("Invalid credential data format"));
    }

    // Unknown error
    qCWarning(YubiKeyOathDeviceLog) << "PUT failed with status word:" << QString::number(sw, 16);
    return Result<void>::error(i18n("Failed to add credential (error code: 0x%1)", toHex(sw)));
}

Result<void> YkOathSession::deleteCredential(const QString &name)
{
    qCDebug(YubiKeyOathDeviceLog) << "deleteCredential() for device" << m_deviceId
                                   << "credential:" << name;

    if (name.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Empty credential name";
        return Result<void>::error(i18n("Credential name cannot be empty"));
    }

    const std::optional<ResponseApdu> response = send(OathProtocol::createDeleteCommand(name));
    if (!response) {
        return Result<void>::error(i18n("No response from YubiKey"));
    }
    if (response->isSuccess()) {
        qCDebug(YubiKeyOathDeviceLog) << "Credential deleted successfully";
        return Result<void>::success();
    }
    const quint16 sw = response->statusWord;

    // Handle specific error cases
    if (sw == OathProtocol::SW_NO_SUCH_OBJECT) {
        qCWarning(YubiKeyOathDeviceLog) << "Credential not found";
        return Result<void>::error(i18n("Credential not found on YubiKey"));
    }

    if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        qCWarning(YubiKeyOathDeviceLog) << "Authentication required";
        return Result<void>::error(i18n("Authentication required - YubiKey is password protected"));
    }

    if (sw == OathProtocol::SW_WRONG_DATA) {
        qCWarning(YubiKeyOathDeviceLog) << "Wrong data format";
        return Result<void>::error(i18n("Invalid credential name format"));
    }

    // Unknown error
    qCWarning(YubiKeyOathDeviceLog) << "DELETE failed with status word:" << QString::number(sw, 16);
    return Result<void>::error(i18n("Failed to delete credential (error code: 0x%1)", toHex(sw)));
}

Result<void> YkOathSession::setPassword(const QString &newPassword, const QString &deviceId)
{
    qCDebug(YubiKeyOathDeviceLog) << "setPassword() for device" << m_deviceId;

    if (newPassword.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Empty new password";
        return Result<void>::error(i18n("Password cannot be empty"));
    }

    if (deviceId.isEmpty()) {
        qCWarning(YubiKeyOathDeviceLog) << "Empty device ID";
        return Result<void>::error(i18n("Device ID required for password derivation"));
    }

    // No SELECT here: the key would forget that changePassword() has unlocked it

    // Derive key from password using PBKDF2
    QByteArray const key = PasswordDerivation::deriveKeyPbkdf2(
        newPassword.toUtf8(),
        QByteArray::fromHex(deviceId.toUtf8()),
        PasswordDerivation::OATH_PBKDF2_ITERATIONS,
        PasswordDerivation::OATH_DERIVED_KEY_LENGTH
    );

    if (key.length() != 16) {
        qCWarning(YubiKeyOathDeviceLog) << "PBKDF2 failed to derive 16-byte key";
        return Result<void>::error(i18n("Failed to derive encryption key"));
    }

    // Generate random challenge for mutual authentication
    QByteArray challenge(8, Qt::Uninitialized);
    for (int i = 0; i < 8; ++i) {
        challenge[i] = static_cast<char>(QRandomGenerator::global()->bounded(256));
    }

    // Calculate HMAC-SHA1 response to our challenge
    QByteArray const response = QMessageAuthenticationCode::hash(
        challenge,
        key,
        QCryptographicHash::Sha1
    );

    const std::optional<ResponseApdu> answer = send(OathProtocol::createSetCodeCommand(key, challenge, response));
    if (!answer) {
        return Result<void>::error(i18n("No response from YubiKey"));
    }
    if (!answer->isSuccess()) {
        const quint16 sw = answer->statusWord;
        qCWarning(YubiKeyOathDeviceLog) << "SET_CODE failed:" << toHex(sw);
        if (sw == OathProtocol::SW_NO_SUCH_OBJECT) {
            return Result<void>::error(i18n("Password verification failed - wrong old password"));
        }
        if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
            return Result<void>::error(i18n("Authentication required - authenticate with old password first"));
        }
        return Result<void>::error(i18n("Failed to set password (error code: 0x%1)", toHex(sw)));
    }

    qCInfo(YubiKeyOathDeviceLog) << "Password set successfully on device" << m_deviceId;
    return Result<void>::success();
}

Result<void> YkOathSession::removePassword()
{
    qCDebug(YubiKeyOathDeviceLog) << "removePassword() for device" << m_deviceId;

    // No SELECT here: the key would forget that changePassword() has unlocked it
    const std::optional<ResponseApdu> response = send(OathProtocol::createRemoveCodeCommand());
    if (!response) {
        return Result<void>::error(i18n("No response from YubiKey"));
    }
    if (response->isSuccess()) {
        qCInfo(YubiKeyOathDeviceLog) << "Password removed successfully from device" << m_deviceId;
        return Result<void>::success();
    }
    const quint16 sw = response->statusWord;
    qCWarning(YubiKeyOathDeviceLog) << "REMOVE_CODE failed:" << toHex(sw);
    if (sw == OathProtocol::SW_SECURITY_STATUS_NOT_SATISFIED) {
        return Result<void>::error(i18n("Authentication required - authenticate with current password first"));
    }
    return Result<void>::error(i18n("Failed to remove password (error code: 0x%1)", toHex(sw)));
}

Result<void> YkOathSession::changePassword(const QString &oldPassword,
                                         const QString &newPassword,
                                         const QString &deviceId)
{
    qCDebug(YubiKeyOathDeviceLog) << "changePassword() for device" << m_deviceId;

    // If old password provided, authenticate first
    if (!oldPassword.isEmpty()) {
        const auto authResult = authenticate(oldPassword, deviceId);
        if (authResult.isError()) {
            qCWarning(YubiKeyOathDeviceLog) << "Authentication with old password failed:" << authResult.error();
            return Result<void>::error(i18n("Wrong current password: %1", authResult.error()));
        }
        qCDebug(YubiKeyOathDeviceLog) << "Authenticated successfully with old password";
    } else {
        qCDebug(YubiKeyOathDeviceLog) << "No old password provided - skipping authentication (device has no password)";
    }

    // If new password is empty, remove password
    if (newPassword.isEmpty()) {
        qCDebug(YubiKeyOathDeviceLog) << "New password is empty - removing password";
        return removePassword();
    }

    // Otherwise, set new password
    return setPassword(newPassword, deviceId);
}

Result<ExtendedDeviceInfo> YkOathSession::getExtendedDeviceInfo(const QString &readerName)
{
    qCDebug(YubiKeyOathDeviceLog) << "getExtendedDeviceInfo() for device" << m_deviceId;

    ExtendedDeviceInfoFetcher fetcher([this](const CommandApdu &command) { return send(command); },
                                      m_deviceId, m_selectSerialNumber, m_firmwareVersion);
    return fetcher.fetch(readerName);
}

void YkOathSession::setRateLimitMs(qint64 intervalMs)
{
    m_rateLimitMs = intervalMs;
    qCDebug(YubiKeyOathDeviceLog) << "PC/SC rate limit set to" << intervalMs << "ms for device" << m_deviceId;
}

} // namespace Daemon
} // namespace YubiKeyOath
