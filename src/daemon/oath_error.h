/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDebug>
#include <QObject>

#include <expected>

namespace YubiKeyOath {
namespace Daemon {

/// Why something that needs a key has failed. errorText() makes a text for the user of it.
struct OathError
{
    Q_GADGET

public:
    /// D-Bus clients get the names of these as well, see errorName()
    enum class Kind : quint8 {
        CardGone,          ///< The key was unplugged, or PC/SC does not work
        CardBusy,          ///< Another application has the key for itself
        NotReady,          ///< The key was plugged in just now, and KWallet has not told its password yet
        PasswordRequired,  ///< The key has a password, but we do not know any
        WrongPassword,
        PasswordNotSaved,  ///< The key has accepted the password, but KWallet has not
        TouchTimeout,      ///< Nobody has touched the key in time
        NoSuchCredential,
        AlreadyExists,
        NameConflict,      ///< The key would overwrite a credential whose name only begins like the new one
        KeyFull,
        NotSupported,      ///< This key cannot do it
        InvalidData,       ///< The key does not accept the data of a credential
        Cancelled,
        Protocol,          ///< The answer of the key makes no sense. The code is its status word.
        Pcsc,              ///< Another error of PC/SC, which is the code
    };
    Q_ENUM(Kind)

    Kind kind = Kind::Protocol;
    quint32 code = 0;

    /// Whether only another password can help
    [[nodiscard]] bool isAboutPassword() const { return kind == Kind::PasswordRequired || kind == Kind::WrongPassword; }
    /// Whether it can help to put the key back into its port or onto its reader. It does not while another application uses it.
    [[nodiscard]] bool isAboutConnection() const { return kind == Kind::CardGone || kind == Kind::Pcsc; }

    bool operator==(const OathError &) const = default;
};

template<class T>
using OathResult = std::expected<T, OathError>;

QDebug operator<<(QDebug debug, const OathError &error);

/// @return The name of the error for D-Bus, such as pl.jkolo.yubikey.oath.Error.WrongPassword
QString errorName(const OathError &error);

} // namespace Daemon
} // namespace YubiKeyOath
