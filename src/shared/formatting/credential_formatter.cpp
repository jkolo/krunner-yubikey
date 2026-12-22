/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "credential_formatter.h"

namespace YubiKeyOath {
namespace Shared {

namespace CredentialFormatter {

QString formatDisplayName(const OathCredential &credential,
                          const FormatOptions &options)
{
    // Delegate to rich domain model method (Tell, Don't Ask principle)
    // This eliminates the anemic model anti-pattern where business logic
    // was scattered in utility classes instead of domain objects
    return credential.getDisplayName(options);
}

QString formatWithCode(const OathCredential &credential,
                       const QString &code,
                       bool requiresTouch,
                       const FormatOptions &options)
{
    // Delegate to rich domain model method (Tell, Don't Ask principle)
    return credential.getDisplayNameWithCode(code, requiresTouch, options);
}

} // namespace CredentialFormatter

} // namespace Shared
} // namespace YubiKeyOath
