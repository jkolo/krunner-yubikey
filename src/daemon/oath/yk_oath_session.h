/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../oath_error.h"
#include "oath_protocol.h"
#include "shared/types/oath_credential.h"
#include "shared/types/oath_credential_data.h"
#include "shared/types/yubikey_model.h"
#include "shared/types/yubikey_value_types.h"
#include "shared/utils/version.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QList>
#include <QString>
#include <QStringList>
#include <QtClassHelperMacros>

#include <atomic>
#include <optional>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

class CardConnection;

/**
 * @brief Extended device information from Management/PIV APIs
 */
struct ExtendedDeviceInfo {
    Version firmwareVersion;    ///< Firmware version
    YubiKeyModel model{0};      ///< Device model (0xSSVVPPFF)
    YubiKeyModel deviceModel{0}; ///< Alias for model (for compatibility)
    quint32 serialNumber{0};    ///< Device serial number
    quint8 formFactor{0};       ///< Form factor code
};

/**
 * @brief Exchanges OATH commands and answers with a key
 *
 * Works as it is for a YubiKey. NitrokeyOathSession adapts it to a Nitrokey.
 *
 * Needs a CardTransaction, in which select() or unlock() come first. All methods wait for the key. NOT
 * thread-safe: the caller must take care that only one thread at a time uses the session.
 */
class YkOathSession
{
public:
    /// @param card has to outlive the session
    explicit YkOathSession(CardConnection &card);
    virtual ~YkOathSession() = default;
    Q_DISABLE_COPY_MOVE(YkOathSession)

    /// Selects the OATH application. This locks a key that has a password.
    OathResult<OathProtocol::SelectResponse> select();
    /// Selects the OATH application and unlocks the key if it has a password
    OathResult<void> unlock(const QString &password);
    /// @return Whether the key had a password when the application was selected
    [[nodiscard]] bool requiresPassword() const { return !m_selected.challenge.isEmpty(); }

    OathResult<GenerateCodeResult> calculateCode(const OathCredential &credential);
    /// @return The credentials, with all codes that the key calculates at once
    virtual OathResult<QList<OathCredential>> calculateAll();
    /// @return The names of everything on the key, also of entries that give no codes
    virtual OathResult<QStringList> storedNames();
    /// Overwrites a credential of the same name, unless the key refuses that
    OathResult<void> putCredential(const OathCredentialData &data);
    OathResult<void> deleteCredential(const QString &name);
    /// @param password is empty to remove the password
    OathResult<void> setPassword(const QString &password);

    /// Asks other applications of the key and selects the OATH application again
    std::optional<ExtendedDeviceInfo> getExtendedDeviceInfo(const QString &readerName);

    /// Some readers need a pause between two commands
    void setRateLimitMs(qint64 intervalMs) { m_rateLimitMs = intervalMs; }

protected:
    /// How the brands differ in the commands that both know
    struct Dialect {
        quint8 nextPartInstruction;   ///< asks for the next part of a long answer
        bool calculateExpectsData;    ///< see CommandApdu::expectsData
    };

    YkOathSession(CardConnection &card, const Dialect &dialect);

    /// Sends a command and collects all parts of the answer
    OathResult<ResponseApdu> send(const CommandApdu &command);
    /// @return The data that the key answers, or why it refuses the command
    OathResult<QByteArray> ask(const CommandApdu &command);
    /// @param parsed What was made of an answer, or nothing if it makes no sense
    template<class T>
    static OathResult<T> understood(std::optional<T> parsed);

    [[nodiscard]] const Version &version() const { return m_selected.version; }

private:
    [[nodiscard]] QByteArray deriveKey(const QString &password) const;

    CardConnection &m_card;
    const Dialect m_dialect;
    OathProtocol::SelectResponse m_selected;
    QElapsedTimer m_sinceLastCommand;
    std::atomic<qint64> m_rateLimitMs = 0;  ///< Another thread can change it.
};

template<class T>
OathResult<T> YkOathSession::understood(std::optional<T> parsed)
{
    if (!parsed) {
        return std::unexpected(OathError{.kind = OathError::Kind::Protocol, .code = ResponseApdu::SUCCESS});
    }
    return *std::move(parsed);
}

} // namespace Daemon
} // namespace YubiKeyOath
