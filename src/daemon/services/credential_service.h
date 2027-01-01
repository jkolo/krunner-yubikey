/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QList>
#include <QHash>
#include <memory>
#include <stop_token>
#include <utility>
#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "types/yubikey_value_types.h"
#include "oath_settings.h"

namespace YubiKeyOath {
namespace Daemon {

// Forward declarations
class CodeCalculation;
class DeviceLease;
class Notifier;
class OathDatabase;
class OathDeviceManager;

/**
 * @brief Service responsible for credential operations on YubiKey devices
 *
 * Handles CRUD operations for OATH credentials:
 * - Retrieving credentials from connected/offline devices
 * - Generating TOTP/HOTP codes
 * - Adding new credentials (interactive dialog and automatic modes)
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
     * @param notifier Tells the user when a credential was added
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
     * @brief Tells whether addCredential() opens a dialog instead of writing to the device
     * @param deviceId Device ID
     * @param name Credential name
     * @param secret Base32-encoded secret
     * @return true if any of them is missing, so the user has to provide it
     *
     * Such a call creates widgets and must therefore be made on the GUI thread.
     */
    [[nodiscard]] static bool needsInteractiveMode(const QString &deviceId,
                                                   const QString &name,
                                                   const QString &secret);

    /**
     * @brief Adds OATH credential to device
     * @param deviceId Device ID
     * @param name Credential name
     * @param secret Base32-encoded secret
     * @param type "TOTP" or "HOTP"
     * @param algorithm "SHA1", "SHA256", or "SHA512"
     * @param digits 6-8
     * @param period TOTP period (seconds)
     * @param counter HOTP counter
     * @param requireTouch Require physical touch
     * @return AddCredentialResult with status and message
     *
     * Returns immediately:
     * - status="Success": Credential added, message is the name that the device stores for it
     * - status="Interactive": Dialog shown asynchronously (non-blocking)
     * - status="Error": Error occurred with message
     */
    Shared::AddCredentialResult addCredential(const QString &deviceId,
                                              const QString &name,
                                              const QString &secret,
                                              const QString &type,
                                              const QString &algorithm,
                                              int digits,
                                              int period,
                                              int counter,
                                              bool requireTouch);

    /**
     * @brief Gets a code from the key, or the last one again if the user still has enough time for it
     *
     * Returns at once. The key can take any length of time, because another application may use it. Who does not want to
     * wait any longer calls CodeCalculation::giveUp().
     */
    [[nodiscard]] std::shared_ptr<CodeCalculation> calculateCode(const QString &deviceId, const QString &credentialName);

    /**
     * @brief Deletes credential asynchronously
     * @param deviceId Device ID
     * @param credentialName Full credential name
     *
     * Returns immediately. Result emitted via credentialDeleted signal.
     * Non-blocking - uses worker pool for PC/SC operations.
     */
    void deleteCredentialAsync(const QString &deviceId, const QString &credentialName);

Q_SIGNALS:
    /**
     * @brief Emitted when credentials are updated for a device
     * @param deviceId Device ID
     */
    void credentialsUpdated(const QString &deviceId);

    /**
     * @brief Emitted when async credential deletion completes
     * @param deviceId Device ID
     * @param credentialName Credential name
     * @param success true if deleted successfully
     * @param error Error message (empty if success)
     */
    void credentialDeleted(const QString &deviceId,
                          const QString &credentialName,
                          bool success,
                          const QString &error);

private:
    /**
     * @brief Shows add credential dialog asynchronously (non-blocking)
     * @param deviceId Preselected device ID
     * @param initialData Initial credential data
     *
     * Dialog is shown in background, doesn't block D-Bus call.
     * On accept: adds credential and emits credentialsUpdated signal.
     * On reject: dialog is closed and deleted, and a save that has not started writing is cancelled.
     */
    void showAddCredentialDialogAsync(const QString &deviceId,
                                      const Shared::OathCredentialData &initialData);

    /**
     * @brief Gets list of all known devices (connected and disconnected)
     * @return List of device info with isConnected flag
     */
    QList<Shared::DeviceInfo> getAvailableDevices();

    /**
     * @brief Saves credential to device asynchronously with QFutureWatcher
     * @param device Device to save credential to; not released before the save is over
     * @param data Credential data to save
     * @param dialog Dialog to show result in, unless it has been closed by then
     * @param cancelled Cancels the save if the write has not started yet
     *
     * Runs addCredential in background thread, handles result on UI thread.
     * Fails if the device already has a credential with this name.
     * Shows notification on success if enabled.
     * Extracted from showAddCredentialDialogAsync to reduce duplication.
     */
    void saveCredentialToDeviceAsync(DeviceLease device,
                                     const Shared::OathCredentialData &data,
                                     const QPointer<class AddCredentialDialog> &dialog,
                                     const std::stop_token &cancelled);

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

    // Active add credential dialogs (kept alive until user closes or save completes)
    QList<class AddCredentialDialog*> m_activeDialogs;

    QHash<CodeId, Shared::GenerateCodeResult> m_codes;  ///< The last ones, as long as they can be used again
    QHash<CodeId, std::shared_ptr<CodeCalculation>> m_calculations;  ///< Those that others can still join
};

} // namespace Daemon
} // namespace YubiKeyOath
