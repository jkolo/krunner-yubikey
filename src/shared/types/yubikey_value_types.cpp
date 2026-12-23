/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "yubikey_value_types.h"

// AddCredentialResult marshaling
QDBusArgument &operator<<(QDBusArgument &arg, const YubiKeyOath::Shared::AddCredentialResult &result)
{
    arg.beginStructure();
    arg << result.status << result.message;
    arg.endStructure();
    return arg;
}

const QDBusArgument &operator>>(const QDBusArgument &arg, YubiKeyOath::Shared::AddCredentialResult &result)
{
    arg.beginStructure();
    arg >> result.status >> result.message;
    arg.endStructure();
    return arg;
}
