/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "yk_oath_session.h"
#include "../logging_categories.h"
#include "../pcsc/card_connection.h"
#include "../utils/password_derivation.h"
#include "../utils/secure_logging.h"

#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QRandomGenerator>

namespace YubiKeyOath {
namespace Daemon {

namespace {

/// Far more than a key can store. Each part holds up to 256 bytes.
constexpr int MAX_PARTS = 256;

constexpr int CHALLENGE_SIZE = 8;

QByteArray randomChallenge()
{
    QByteArray challenge(CHALLENGE_SIZE, Qt::Uninitialized);
    for (char &byte : challenge) {
        byte = static_cast<char>(QRandomGenerator::system()->bounded(256));
    }
    return challenge;
}

/// Proves that somebody knows the key without telling it
QByteArray hmac(const QByteArray &challenge, const QByteArray &key)
{
    return QMessageAuthenticationCode::hash(challenge, key, QCryptographicHash::Sha1);
}

} // namespace

YkOathSession::YkOathSession(CardConnection &card)
    : YkOathSession(card, {.nextPartInstruction = 0xA5, .calculateExpectsData = false})
{
}

YkOathSession::YkOathSession(CardConnection &card, const Dialect &dialect)
    : m_card(card)
    , m_dialect(dialect)
{
}

OathResult<ResponseApdu> YkOathSession::send(const CommandApdu &command)
{
    if (command.data.size() > CommandApdu::MAX_DATA) {
        return std::unexpected(OathError{.kind = OathError::Kind::InvalidData});
    }
    QByteArray bytes = command.toBytes();
    qCDebug(YubiKeyOathDeviceLog) << "Sending to device" << m_selected.deviceId << SecureLogging::safeApduInfo(bytes);

    QByteArray data;
    for (int part = 0; part < MAX_PARTS; ++part) {
        const OathResult<QByteArray> answer = m_card.transmit(bytes);
        if (!answer) {
            return std::unexpected(answer.error());
        }
        const std::optional<ResponseApdu> response = ResponseApdu::fromBytes(*answer);
        if (!response) {
            break;
        }
        data += response->data;
        if (response->statusWord >> 8 != 0x61) {  // the lower byte would say how many bytes are left
            return ResponseApdu{.data = data, .statusWord = response->statusWord};
        }
        bytes = CommandApdu{.instruction = m_dialect.nextPartInstruction}.toBytes();
    }
    qCWarning(YubiKeyOathDeviceLog) << "The answer of device" << m_selected.deviceId << "has no end";
    return std::unexpected(OathError{.kind = OathError::Kind::Protocol});
}

OathResult<QByteArray> YkOathSession::ask(const CommandApdu &command)
{
    const OathResult<ResponseApdu> response = send(command);
    if (!response) {
        return std::unexpected(response.error());
    }
    if (!response->isSuccess()) {
        const OathError error = OathProtocol::errorOf(command, response->statusWord);
        if (command.isSelect() && error.kind == OathError::Kind::NotSupported) {
            qCDebug(YubiKeyOathDeviceLog) << "The card has no OATH application";
        } else {
            qCWarning(YubiKeyOathDeviceLog) << "Device" << m_selected.deviceId << "refuses" << SecureLogging::safeApduInfo(command.toBytes())
                                            << "with" << Qt::hex << response->statusWord << "-" << error;
        }
        return std::unexpected(error);
    }
    return response->data;
}

OathResult<OathProtocol::SelectResponse> YkOathSession::select()
{
    return ask(OathProtocol::createSelectCommand())
        .and_then([](const QByteArray &answer) { return understood(OathProtocol::parseSelectResponse(answer)); })
        .transform([this](OathProtocol::SelectResponse selected) {
            selected.deviceId = idOf(selected);
            return m_selected = selected;
        });
}

OathResult<void> YkOathSession::unlock(const QString &password)
{
    if (!requiresPassword()) {
        return {};
    }
    if (password.isEmpty()) {
        return std::unexpected(OathError{.kind = OathError::Kind::PasswordRequired});
    }

    const QByteArray key = deriveKey(password);
    const QByteArray challenge = randomChallenge();
    const OathResult<QByteArray> answer = ask(OathProtocol::createValidateCommand(hmac(m_selected.challenge, key), challenge));
    if (!answer) {
        return std::unexpected(answer.error());
    }
    // The key has to know the password, too. Otherwise it could be another one that accepts any password.
    if (OathProtocol::parseValidateResponse(*answer) != hmac(challenge, key)) {
        qCWarning(YubiKeyOathDeviceLog) << "Device" << m_selected.deviceId << "did not prove that it knows the password";
        return std::unexpected(OathError{.kind = OathError::Kind::WrongPassword});
    }
    return {};
}

OathResult<GenerateCodeResult> YkOathSession::calculateCode(const OathCredential &credential)
{
    const OathProtocol::TimeStep step = credential.isTotp ? OathProtocol::currentTimeStep(credential.period)
                                                          : OathProtocol::TimeStep();
    CommandApdu command = OathProtocol::createCalculateCommand(credential.originalName, step.challenge);
    command.expectsData = m_dialect.calculateExpectsData;
    return ask(command)
        .and_then([](const QByteArray &answer) { return understood(OathProtocol::parseCalculateResponse(answer)); })
        .transform([&step](const QString &code) { return GenerateCodeResult{.code = code, .validUntil = step.validUntil}; });
}

OathResult<QList<OathCredential>> YkOathSession::calculateAll()
{
    const OathProtocol::TimeStep step = OathProtocol::currentTimeStep(OathProtocol::DEFAULT_PERIOD);
    return ask(OathProtocol::createCalculateAllCommand(step.challenge)).and_then([&step](const QByteArray &answer) {
        return understood(OathProtocol::parseCalculateAllResponse(answer, step.validUntil));
    });
}

OathResult<QStringList> YkOathSession::storedNames()
{
    return calculateAll().transform([](const QList<OathCredential> &credentials) {
        QStringList names;
        for (const OathCredential &credential : credentials) {
            names.append(credential.originalName);
        }
        return names;
    });
}

OathResult<void> YkOathSession::putCredential(const OathCredentialData &data)
{
    const std::optional<CommandApdu> command = OathProtocol::createPutCommand(data);
    if (!command) {
        return std::unexpected(OathError{.kind = OathError::Kind::InvalidData});
    }
    return ask(*command).transform([](const QByteArray &) {}).transform_error([this](const OathError &error) {
        // Some NEOs know no other word for a lack of space (ykman)
        const bool isNeo = m_selected.version < Version(3, 0, 0);
        const bool isFull = isNeo && error == OathError{.kind = OathError::Kind::Protocol, .code = 0x6F00};
        return isFull ? OathError{.kind = OathError::Kind::KeyFull} : error;
    });
}

OathResult<void> YkOathSession::deleteCredential(const QString &name)
{
    return ask(OathProtocol::createDeleteCommand(name)).transform([](const QByteArray &) {});
}

OathResult<void> YkOathSession::setPassword(const QString &password)
{
    CommandApdu command;
    if (password.isEmpty()) {
        command = OathProtocol::createRemoveCodeCommand();
    } else {
        const QByteArray key = deriveKey(password);
        const QByteArray challenge = randomChallenge();
        command = OathProtocol::createSetCodeCommand(key, challenge, hmac(challenge, key));
    }
    return ask(command).transform([](const QByteArray &) {});
}

QByteArray YkOathSession::deriveKey(const QString &password) const
{
    return PasswordDerivation::deriveKeyPbkdf2(password.toUtf8(), m_selected.salt, PasswordDerivation::OATH_PBKDF2_ITERATIONS,
                                               PasswordDerivation::OATH_DERIVED_KEY_LENGTH);
}

OathResult<DeviceDetails> YkOathSession::readDetails()
{
    return readYubiKeyDetails([this](const CommandApdu &command) { return send(command); }, m_selected.version);
}

} // namespace Daemon
} // namespace YubiKeyOath
