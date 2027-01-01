/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QFuture>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <stop_token>
#include <utility>

#include "infrastructure/pcsc_worker_pool.h"
#include "oath/oath_device.h"
#include "oath_error.h"
#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "types/yubikey_value_types.h"
#include "oath_settings.h"

namespace YubiKeyOath {
namespace Daemon {

// Forward declarations
class CodeCalculation;
class DeviceRegistry;
class Notifier;
class OathDatabase;
class OathDeviceManager;

/**
 * @brief Service responsible for credential operations on YubiKey devices
 *
 * Handles CRUD operations for OATH credentials:
 * - Retrieving credentials from connected/offline devices
 * - Generating TOTP/HOTP codes
 * - Adding new credentials
 * - Deleting credentials from devices
 * - Remembering the accounts of keys that are not plugged in, if the user wants that
 */
class CredentialService : public QObject
{
    Q_OBJECT

public:
    /// The others have to outlive this object, except for the notifier once nobody starts anything new
    CredentialService(OathDeviceManager &devices, DeviceRegistry &registry, OathDatabase &database, const Shared::OathSettings &settings,
                      Notifier &notifier);

    ~CredentialService() override;

    /// @return What the device had when it was last read. For that the cache must be enabled, unless the device is connected.
    QList<Shared::OathCredential> getCredentials(const QString &deviceId);

    /**
     * @brief Stores an account in the key
     * @param account A period other than 30 seconds becomes a part of its name, as with ykman
     * @param cancelled Has no effect any more once the key has got the command
     * @return The name that the key has for the account
     *
     * If the key waits for a touch, this asks the user for it.
     */
    [[nodiscard]] QFuture<OathResult<QString>> addCredential(const QString &deviceId, Shared::OathCredentialData account,
                                                             OathDevice::IfExists ifExists, const std::stop_token &cancelled = {});
    /// If the key waits for a touch, this asks the user for it
    [[nodiscard]] QFuture<OathResult<void>> deleteCredential(const QString &deviceId, const QString &credentialName);

    /**
     * @brief Gets a code from the key, or the last one again until it expires
     *
     * Returns at once. The key can take any length of time, because another application may use it. Who does not want to
     * wait any longer calls CodeCalculation::giveUp().
     *
     * @param priority Compared to everything else that waits for this key
     */
    [[nodiscard]] std::shared_ptr<CodeCalculation>
    calculateCode(const QString &deviceId, const QString &credentialName,
                  PcscOperationPriority priority = PcscOperationPriority::UserInteraction);

private:
    using Change = std::function<OathResult<void>(OathDevice &device, const OathDevice::OnTouchRequired &onTouchRequired)>;
    /// Runs in a worker
    QFuture<OathResult<void>> changeAccounts(const QString &deviceId, const Change &change);

    void onCredentialsRead(const QString &deviceId, const OathResult<QList<Shared::OathCredential>> &credentials);
    /// Stores the accounts of all keys that are plugged in, or deletes those of all keys
    void applyCacheSetting();

    /// The next account with this name can have another secret
    void forgetCodes(const QString &deviceId);
    /// The same for all accounts, because the next key with this ID is connected to anew
    void forgetCalculations(const QString &deviceId);
    /// The key does nothing else until somebody touches it
    void onTouchRequired(const QString &deviceId);

    using CodeId = std::pair<QString, QString>;  ///< ID of the device, name of the credential

    OathDeviceManager &m_devices;
    DeviceRegistry &m_registry;
    OathDatabase &m_database;
    const Shared::OathSettings &m_settings;
    Notifier &m_notifier;

    QHash<CodeId, Shared::GenerateCodeResult> m_codes;  ///< The last ones, as long as they can be used again
    QHash<CodeId, std::shared_ptr<CodeCalculation>> m_calculations;  ///< Those that others can still join
};

} // namespace Daemon
} // namespace YubiKeyOath
