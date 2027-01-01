/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "account_label.h"

#include "oath_settings.h"
#include "types/oath_credential.h"

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

QString accountLabel(const OathCredential &account, const QString &addition, const QString &keyName, qsizetype connectedKeys,
                     const OathSettings &settings)
{
    QString label = account.issuer.isEmpty() ? account.account : account.issuer;
    if (settings.showUsername() && !account.issuer.isEmpty() && !account.account.isEmpty()) {
        label += QStringLiteral(" (%1)").arg(account.account);
    }
    label += addition;
    if (settings.showDeviceName() && !keyName.isEmpty() && (connectedKeys > 1 || !settings.showDeviceNameOnlyWhenMultiple())) {
        label += QStringLiteral(" @ %1").arg(keyName);
    }
    return label;
}

} // namespace Daemon
} // namespace YubiKeyOath
