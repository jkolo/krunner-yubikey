/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "shared/types/oath_credential_data.h"
#include "shared/utils/version.h"

#include <QByteArray>
#include <QList>
#include <QMutex>

#include <expected>
#include <functional>
#include <optional>

/// An account as a key stores it
struct VirtualAccount {
    QByteArray name;  ///< keys know no periods: "60/GitHub:user" is nothing but a name to them
    QByteArray secret = "12345678901234567890";  ///< the one of the examples in RFC 4226 and RFC 6238
    YubiKeyOath::Shared::OathType type = YubiKeyOath::Shared::OathType::TOTP;
    YubiKeyOath::Shared::OathAlgorithm algorithm = YubiKeyOath::Shared::OathAlgorithm::SHA1;
    int digits = 6;
    bool touch = false;
    quint32 counter = 0;  ///< HOTP: number of the next code
};

/**
 * @brief A key with the OATH application, as seen through a card reader
 *
 * Answers with the same bytes as real keys do. It was written from Yubico's specification
 * (https://developers.yubico.com/OATH/YKOATH_Protocol.html), yubikit 5.8.0 and the source code of
 * Nitrokey 3 (trussed-secrets-app, apdu-dispatch). It does not use the protocol code of the daemon,
 * because then a mistake in there would be on both sides and no test could find it.
 *
 * Can be used from any thread. Like a real key, it works on one command at a time.
 */
class VirtualOathDevice
{
public:
    virtual ~VirtualOathDevice() = default;

    /// @return The answer including its status word
    QByteArray processApdu(const QByteArray &apdu);

    /// What an application does to a card when it resets it: nothing is selected or unlocked any more
    void reset();

    /// Replaces an account of the same name
    void addAccount(const VirtualAccount &account);
    [[nodiscard]] std::optional<VirtualAccount> account(const QByteArray &name) const;

    /// @return All commands with this instruction byte that the key has received
    [[nodiscard]] QList<QByteArray> commands(quint8 instruction) const;

    /// @param waitForTouch Called while the key blinks, returns whether it was touched in time.
    ///                     Without it, the key is touched at once.
    void setTouch(std::function<bool()> waitForTouch);

    /// Keys use the protocol T=1, but many other cards only know T=0.
    [[nodiscard]] virtual bool usesT1() const { return true; }

protected:
    using Locker = QMutexLocker<QMutex>;

    struct Command {
        quint8 instruction = 0;
        quint8 p1 = 0;
        quint8 p2 = 0;
        QByteArray data = {};
        qsizetype expected = 0;  ///< longest answer that the sender takes, 0 if it did not say
    };

    /// Data, or the status word of an error
    using Answer = std::expected<QByteArray, quint16>;

    /// Reads the data of a command field by field
    class Fields
    {
    public:
        explicit Fields(const QByteArray &data) : m_rest(data) {}

        /// @return The value of the next field, unless it has another tag
        std::optional<QByteArray> take(quint8 tag);
        /// The same for a field without a length
        std::optional<quint8> takeByte(quint8 tag);
        [[nodiscard]] bool atEnd() const { return m_rest.isEmpty(); }

    private:
        QByteArray m_rest;
    };

    /// Carries out a command. Tests can override it to disturb the key.
    virtual QByteArray execute(const Command &command) = 0;

    static QByteArray field(quint8 tag, const QByteArray &value);
    static QByteArray versionField(const YubiKeyOath::Shared::Version &version);
    static QByteArray statusWord(quint16 value);
    static quint8 typeAndAlgorithm(const VirtualAccount &account);

    /// Reads what PUT has to store, without checking whether the key can work with it
    static std::optional<VirtualAccount> readAccount(const QByteArray &data);

    /// The digits and four bytes of the HMAC, from which the daemon makes the code (RFC 4226, 5.3).
    /// A HOTP account moves on to its next code.
    static QByteArray calculate(VirtualAccount &account, const QByteArray &challenge);

    /// @return Nullptr if there is no such account
    VirtualAccount *find(const QByteArray &name);

    /// Waits for a touch, during which the state of the key can be read
    bool isTouched(Locker &locker);

    /// Sends the first part of the data and keeps the rest until it is asked for
    QByteArray sendPart(const QByteArray &data, qsizetype limit);

    mutable QMutex m_mutex;  ///< protects everything below
    QList<VirtualAccount> m_accounts;
    bool m_selected = false;
    bool m_unlocked = false;
    QByteArray m_unsent;

private:
    QList<QByteArray> m_commands;
    std::function<bool()> m_waitForTouch;
    QMutex m_executing;  ///< locked as long as the key works on a command
};
