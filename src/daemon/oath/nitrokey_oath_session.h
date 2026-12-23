/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "yk_oath_session.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief OATH session with a Nitrokey 3
 *
 * Differences from a YubiKey:
 * - It has no CALCULATE ALL.
 * - It has no passwords.
 * - It also waits for a touch to delete a credential, or to add one that needs a touch.
 * - It has no Management application, but tells its serial number when the OATH application is selected.
 *
 * NOT thread-safe, like YkOathSession.
 */
class NitrokeyOathSession : public YkOathSession
{
public:
    /// @param card has to outlive the session
    explicit NitrokeyOathSession(CardConnection &card);

    /**
     * @brief Lists the credentials without calculating any codes
     *
     * Without CALCULATE ALL, every code takes a command of its own, and some of them a touch.
     */
    OathResult<QList<OathCredential>> calculateAll() override;
    OathResult<QStringList> storedNames() override;
    /// The version is the one of the OATH application, because no command tells that of the firmware
    OathResult<DeviceDetails> readDetails() override;
};

} // namespace Daemon
} // namespace YubiKeyOath
