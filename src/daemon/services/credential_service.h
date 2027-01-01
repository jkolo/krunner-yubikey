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
 *
 * Extracted from OathService to follow Single Responsibility Principle.
 */
class CredentialService : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Construct CredentialService
     * @param deviceManager Device manager for accessing YubiKey hardware
     * @param database Database for credential caching
     * @param config Configuration for the cache
     * @param notifier Asks the user to touch a key
     * @param parent Parent QObject
     */
    explicit CredentialService(OathDeviceManager *deviceManager,
                              OathDatabase *database,
                              const Shared::OathSettings *config,
                              Notifier *notifier,
                              QObject *parent = nullptr);

    ~CredentialService() override;

    /// @return What the device had when it was last read. For that the cache must be enabled, unless the device is connected.
    QList<Shared::OathCredential> getCredentials(const QString &deviceId);

    /// @return The credentials of all connected and all known devices
    QList<Shared::OathCredential> getCredentials();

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
     */
    [[nodiscard]] std::shared_ptr<CodeCalculation> calculateCode(const QString &deviceId, const QString &credentialName);

Q_SIGNALS:
    /**
     * @brief Emitted when credentials are updated for a device
     * @param deviceId Device ID
     */
    void credentialsUpdated(const QString &deviceId);

private:
    using Change = std::function<OathResult<void>(OathDevice &device, const OathDevice::OnTouchRequired &onTouchRequired)>;
    /// Runs in a worker
    QFuture<OathResult<void>> changeAccounts(const QString &deviceId, const Change &change);

    /// The next account with this name can have another secret
    void forgetCodes(const QString &deviceId);
    /// The same for all accounts, because the next key with this ID is connected to anew
    void forgetCalculations(const QString &deviceId);
    /// The key does nothing else until somebody touches it
    void onTouchRequired(const QString &deviceId);

    using CodeId = std::pair<QString, QString>;  ///< ID of the device, name of the credential

    OathDeviceManager *m_deviceManager;  // Not owned
    OathDatabase *m_database;            // Not owned
    const Shared::OathSettings *m_config;          // Not owned
    Notifier *m_notifier;                // Not owned

    QHash<CodeId, Shared::GenerateCodeResult> m_codes;  ///< The last ones, as long as they can be used again
    QHash<CodeId, std::shared_ptr<CodeCalculation>> m_calculations;  ///< Those that others can still join
};

} // namespace Daemon
} // namespace YubiKeyOath
