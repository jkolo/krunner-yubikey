/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>
#include <QList>
#include <QMutex>
#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <type_traits>
#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "types/device_state.h"
#include "types/yubikey_value_types.h"
#include "shared/types/device_model.h"
#include "shared/utils/version.h"
#include "../oath_error.h"
#include "../utils/secure_memory.h"

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

// Forward declarations
class CardConnection;
class YkOathSession;

/**
 * @brief Abstract base class for OATH device implementations
 *
 * Base class for brand-specific OATH device implementations (YubiKey, Nitrokey, etc.)
 * Each device manages connection, authentication, and operations for a specific device.
 *
 * Single Responsibility Principle:
 * Each instance handles communication with ONE OATH device.
 * Methods do not require deviceId parameter - the instance represents a specific device.
 *
 * The OATH operations wait for the card, which can take long. The getters never wait for it.
 */
class OathDevice : public QObject
{
    Q_OBJECT

public:
    explicit OathDevice(QObject *parent = nullptr);
    /// Closes the connection to the card
    ~OathDevice() override;

    // Device information getters (pure virtual - must be implemented)
    virtual QString deviceId() const = 0;
    virtual QString readerName() const = 0;
    virtual Version firmwareVersion() const = 0;
    virtual DeviceModel deviceModel() const = 0;
    virtual quint32 serialNumber() const = 0;
    virtual quint8 formFactor() const = 0;
    virtual QList<OathCredential> credentials() const = 0;

    /// @return Whether credentials() come from the key. Before they are read for the first time, there are none.
    [[nodiscard]] bool hasReadCredentials() const { return m_hasReadCredentials; }

    /// @return Whether the key had a password when it was last used. Other programs can set and remove it.
    [[nodiscard]] bool requiresPassword() const { return m_passwordState != PasswordState::NotNeeded; }
    /// @return False if the user has to enter the password
    [[nodiscard]] bool hasValidPassword() const { return m_passwordState != PasswordState::Unknown; }

    // State management
    /**
     * @brief Gets current device state
     * @return Current state (Disconnected, Connecting, Authenticating, etc.)
     */
    Shared::DeviceState state() const;

    /// @return Why the state is Error, or nothing if it is another one
    std::optional<OathError> lastError() const;

    /**
     * @brief Sets device state and emits stateChanged signal
     * @param state New state to set
     *
     * Thread-safe setter that emits stateChanged() signal.
     * Can be called by services to update device state during initialization.
     */
    void setState(Shared::DeviceState state);

    void setErrorState(const OathError &error);

    /// What addCredential() does if the device already has a credential with this name
    enum class IfExists : uint8_t { Overwrite, Refuse };

    // OATH operations (implemented in base class using polymorphic m_session)
    [[nodiscard]] virtual OathResult<GenerateCodeResult> generateCode(const QString &name);
    /// Tries a password, and uses it from now on if the key accepts it. A key without a password accepts everything.
    [[nodiscard]] virtual OathResult<void> authenticateWithPassword(const QString &password);
    /**
     * @brief Writes a credential to the device
     * @param data Credential data
     * @param ifExists A YubiKey overwrites a credential of the same name without asking. To refuse
     *        that, the names are read from the device right before the write.
     * @param cancelled Checked last before the write, because the device can be busy for long
     * @return If the device did not answer, it may have the credential nevertheless.
     */
    [[nodiscard]] virtual OathResult<void> addCredential(const OathCredentialData &data,
                                                         IfExists ifExists = IfExists::Overwrite,
                                                         const std::stop_token &cancelled = {});
    [[nodiscard]] virtual OathResult<void> deleteCredential(const QString &name);
    /// @param newPassword is empty to remove the password
    [[nodiscard]] virtual OathResult<void> changePassword(const QString &oldPassword, const QString &newPassword);
    /// Sets the password that the operations use, without trying it
    virtual void setPassword(const QString &password);
    /// Reads the credentials in the background, then emits credentialCacheFetched()
    virtual void updateCredentialCacheAsync();
    [[nodiscard]] virtual OathResult<QList<OathCredential>> fetchCredentials();

    /**
     * @brief Sets PC/SC rate limit for session APDU operations
     * @param intervalMs Minimum milliseconds between operations (0 = no delay)
     *
     * Forwards to internal session's setRateLimitMs().
     */
    void setSessionRateLimitMs(qint64 intervalMs);

    /// Returns an object that prevents the deletion of this device for as long as it exists
    using KeepAlive = std::function<std::shared_ptr<void>()>;

    /**
     * @brief Sets what updateCredentialCacheAsync() uses to keep the device alive while it works
     *
     * Without it, the device must not be deleted before credentialCacheFetched().
     */
    void setKeepAlive(KeepAlive keepAlive) { m_keepAlive = std::move(keepAlive); }

Q_SIGNALS:
    void touchRequired();
    /// @param credentials If they could not be read, credentials() are still the old ones.
    void credentialCacheFetched(const OathResult<QList<OathCredential>> &credentials);
    /// requiresPassword() or hasValidPassword() has changed
    void passwordStateChanged();

    /**
     * @brief Emitted when device state changes
     * @param newState New device state
     *
     * Allows tracking async initialization progress:
     * - Connecting → Authenticating → FetchingCredentials → Ready
     * - Any state → Error on failure
     */
    void stateChanged(Shared::DeviceState newState);

protected:
    enum class PasswordState : quint8 {
        NotNeeded,  ///< The key has no password.
        Known,      ///< The key accepts our password, or has not been asked yet.
        Unknown,    ///< The user has to enter the password.
    };
    void setPasswordState(PasswordState state);

    // Common member variables shared by all OATH device implementations
    // Moved from YubiKeyOathDevice and NitrokeyOathDevice to eliminate duplication

    // Device identification
    QString m_deviceId;

    // Not to be used without a lock of m_cardMutex, except for the name of its reader
    std::unique_ptr<CardConnection> m_card;

    // Device info from SELECT response
    Version m_firmwareVersion;
    DeviceModel m_deviceModel;
    quint32 m_serialNumber{0};
    quint8 m_formFactor{0};

    // Authentication state
    std::atomic<PasswordState> m_passwordState = PasswordState::NotNeeded;
    SecureMemory::SecureString m_password;  // Secure storage, auto-wiped on destruction
    mutable QMutex m_passwordMutex;  // Protects m_password

    // Credential cache. It has its own mutex, because m_cardMutex can be locked for long.
    QList<OathCredential> m_credentials;
    mutable QMutex m_credentialsMutex;
    std::atomic<bool> m_hasReadCredentials{false};
    std::atomic<bool> m_updateInProgress{false};
    KeepAlive m_keepAlive;

    // Device state machine
    Shared::DeviceState m_state{Shared::DeviceState::Disconnected};
    std::optional<OathError> m_lastError;
    mutable QMutex m_stateMutex;  // Protects m_state and m_lastError

    // Locked during an operation, also while that waits for a touch or for another application.
    // OathDeviceManager::m_devicesMutex may be locked while holding it, but not the other way round.
    QMutex m_cardMutex;

    // OATH session (polymorphic base type)
    // Each derived class provides brand-specific session implementation
    std::unique_ptr<YkOathSession> m_session;

private:
    /// Returns a copy, because another thread can set a new password at any time
    [[nodiscard]] SecureMemory::SecureString password() const;

    /**
     * @brief Unlocks the key and keeps other applications off it during an operation
     * @param enteredPassword The one that the user has just entered. Without it, the key gets password().
     * @param operation Returns an OathResult
     */
    template<class Operation>
    std::invoke_result_t<Operation> withCard(const std::optional<QString> &enteredPassword, Operation operation);
};

} // namespace Daemon
} // namespace YubiKeyOath
