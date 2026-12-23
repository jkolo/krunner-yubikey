/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QString>

namespace YubiKeyOath {
namespace Shared {

/**
 * Reads the secret of an account. Services show it in groups as well, so spaces and hyphens do not count, and padding
 * can be missing.
 * @return Nothing if the text is not valid Base32 (RFC 4648)
 */
[[nodiscard]] QByteArray decodeBase32(const QString &text);

} // namespace Shared
} // namespace YubiKeyOath
