/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <compare>

namespace YubiKeyOath {
namespace Shared {

/// Version of a firmware or of an application on a key
class Version
{
public:
    constexpr Version() = default;
    constexpr explicit Version(int major, int minor = 0, int patch = 0)
        : m_major(major)
        , m_minor(minor)
        , m_patch(patch)
    {
    }

    [[nodiscard]] constexpr int major() const { return m_major; }
    [[nodiscard]] constexpr int minor() const { return m_minor; }
    [[nodiscard]] constexpr int patch() const { return m_patch; }
    /// 0.0.0 stands for a version that nobody knows
    [[nodiscard]] constexpr bool isValid() const { return *this != Version(); }

    /// @return For example "5.4.3"
    [[nodiscard]] QString toString() const;
    /// @return Not valid if the text looks different from what toString() returns
    [[nodiscard]] static Version fromString(const QString &text);

    friend constexpr auto operator<=>(const Version &, const Version &) = default;

private:
    int m_major = 0;
    int m_minor = 0;
    int m_patch = 0;
};

} // namespace Shared
} // namespace YubiKeyOath
