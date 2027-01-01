/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <QStringList>

namespace YubiKeyOath {
namespace Shared {

class Version;

enum class DeviceBrand : quint8 {
    Unknown,
    YubiKey,
    Nitrokey,
};

/**
 * @brief Which kind of key it is
 *
 * This is nothing but a number, which also goes into the database and to the D-Bus clients:
 * 0xSSVVPPFF for the series, the variant, the connectors and the applications. A Nitrokey 3 does not
 * tell which one it is, so all of them have the same number.
 */
class DeviceModel
{
public:
    /// A model that is not known
    DeviceModel() = default;
    /// @param code What code() has returned, also if that was an older version of this program
    explicit DeviceModel(quint32 code);

    /**
     * @param firmware That of the key. The OATH application of a YubiKey NEO has another version.
     * @param formFactor What the key says about its shape, 0 if it says nothing
     * @param hasNfc What the key says about NFC, which is not true for all of them
     */
    static DeviceModel yubiKey(const Version &firmware, quint8 formFactor, bool hasNfc);
    static DeviceModel nitrokey3();

    [[nodiscard]] quint32 code() const { return m_code; }
    [[nodiscard]] DeviceBrand brand() const;
    /// @return For example "YubiKey 5C NFC", or nothing if the model is not known
    [[nodiscard]] QString name() const;
    /// @return One of the icons in icons/hicolor
    [[nodiscard]] QString iconName() const;
    /// @return The applications of the key, for example "OATH-TOTP"
    [[nodiscard]] QStringList capabilities() const;

    /// @return Whether an account can require a touch for each code
    [[nodiscard]] bool supportsTouch(const Version &firmware) const;
    /// @return Whether the key tells which of its accounts require a touch. Only the ones that count their codes are
    /// different: a YubiKey does not tell it for them.
    [[nodiscard]] bool tellsTouch(const Version &firmware) const;
    /// @return Whether somebody has to touch the key before it deletes an account
    [[nodiscard]] bool needsTouchToDelete(const Version &firmware) const;
    /// @return Whether somebody has to touch the key before it stores an account that requires a touch for its codes
    [[nodiscard]] bool needsTouchToAdd() const;
    /// @return Whether the OATH application can be protected with a password
    [[nodiscard]] bool supportsPassword() const;
    /// @return Whether the key can calculate codes with SHA-512
    [[nodiscard]] bool supportsSha512(const Version &firmware) const;
    /// @return Whether the key also overwrites accounts whose names only begin like the one of a new account
    [[nodiscard]] bool overwritesLongerNames(const Version &firmware) const;

    bool operator==(const DeviceModel &) const = default;

private:
    quint32 m_code = 0;
};

/// @param formFactor What a YubiKey says about its shape, without the flags in the upper half
QString formFactorToString(quint8 formFactor);

} // namespace Shared
} // namespace YubiKeyOath
