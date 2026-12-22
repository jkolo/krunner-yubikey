/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "yk_oath_session.h"
#include "nitrokey_secrets_oath_protocol.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief OATH session with a Nitrokey 3
 *
 * Differences from a YubiKey:
 * - It has no CALCULATE ALL.
 * - It answers 0x6982 instead of 0x6985 if nobody touched it in time.
 * - It tells its serial number in the answer to SELECT, and has no Management application.
 *
 * NOT thread-safe, like YkOathSession.
 */
class NitrokeyOathSession : public YkOathSession
{
    Q_OBJECT

public:
    /**
     * @brief Constructs OATH session for Nitrokey device
     * @param cardHandle PC/SC card handle (non-owning reference)
     * @param protocol PC/SC protocol (T=0 or T=1)
     * @param deviceId Device ID (hex string) for logging/debugging
     * @param parent Parent QObject
     *
     * IMPORTANT: Caller retains ownership of cardHandle.
     * NitrokeyOathSession will NOT disconnect or release the handle.
     */
    explicit NitrokeyOathSession(SCARDHANDLE cardHandle,
                                 DWORD protocol,
                                 const QString &deviceId,
                                 QObject *parent = nullptr);

    /**
     * @brief Destructor
     */
    ~NitrokeyOathSession() override;

    /**
     * @brief Lists the credentials without calculating any codes
     *
     * Without CALCULATE ALL, every code takes a command of its own, and some of them a touch.
     */
    Result<QList<OathCredential>> calculateAll() override;
};

} // namespace Daemon
} // namespace YubiKeyOath
