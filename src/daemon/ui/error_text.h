/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>

namespace YubiKeyOath {
namespace Daemon {

struct OathError;

/// @return What the user reads about an error
QString errorText(const OathError &error);

} // namespace Daemon
} // namespace YubiKeyOath
