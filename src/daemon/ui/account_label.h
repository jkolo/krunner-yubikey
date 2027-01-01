/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>

namespace YubiKeyOath {
namespace Shared {
class OathSettings;
struct OathCredential;
}

namespace Daemon {

/**
 * @brief The name of an account as the user wants to see it, for example "GitHub (alice) @ YubiKey 5C"
 * @param addition Comes after the account and before the key, such as " - 123456"
 * @param connectedKeys How many keys are plugged in. The name of the key may only be wanted if there are several.
 */
QString accountLabel(const Shared::OathCredential &account, const QString &addition, const QString &keyName, qsizetype connectedKeys,
                     const Shared::OathSettings &settings);

} // namespace Daemon
} // namespace YubiKeyOath
