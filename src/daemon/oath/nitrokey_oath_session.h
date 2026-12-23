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
 *   Before firmware 1.5, it did not do that either, and its salt was another one in every answer.
 * - If it has a PIN, it tells no salt at all.
 *
 * NOT thread-safe, like YkOathSession.
 */
class NitrokeyOathSession : public YkOathSession
{
public:
    /// @param card has to outlive the session
    explicit NitrokeyOathSession(CardConnection &card);

    /// @return Whether a Nitrokey with firmware before 1.5 can have answered so. A YubiKey 4 answers in the same way.
    [[nodiscard]] static bool canBeOld(const OathProtocol::SelectResponse &answer);

    /**
     * @brief Lists the credentials without calculating any codes
     *
     * Without CALCULATE ALL, every code takes a command of its own, and some of them a touch.
     */
    OathResult<QList<OathCredential>> calculateAll() override;
    OathResult<QStringList> storedNames() override;
    /// The version is the one of the OATH application, because no command tells that of the firmware
    OathResult<DeviceDetails> readDetails() override;

protected:
    /// @return The same for all keys with firmware before 1.5, because nothing in their answers tells them apart
    [[nodiscard]] QString idOf(const OathProtocol::SelectResponse &answer) const override;
};

} // namespace Daemon
} // namespace YubiKeyOath
