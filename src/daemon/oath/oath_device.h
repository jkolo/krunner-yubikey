/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>
#include <QList>
#include <QMutex>
#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>
#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "types/device_state.h"
#include "types/yubikey_value_types.h"
#include "common/result.h"
#include "shared/types/device_model.h"
#include "shared/utils/version.h"
#include "../utils/secure_memory.h"

// PC/SC forward declarations
#ifdef __APPLE__
#include <PCSC/winscard.h>
#include <PCSC/wintypes.h>
#else
#include <winscard.h>
#endif

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

// Forward declarations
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
 * The device owns its card handle and the PC/SC context of that handle. No other device may use the
 * same context: PC/SC locks it during every call, and a call can last until the user touches the key.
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
    virtual bool requiresPassword() const = 0;
    virtual quint8 formFactor() const = 0;
    virtual QList<OathCredential> credentials() const = 0;

    // State management
    /**
     * @brief Gets current device state
     * @return Current state (Disconnected, Connecting, Authenticating, etc.)
     */
    Shared::DeviceState state() const;

    /**
     * @brief Gets last error message (only valid when state == Error)
     * @return Error description or empty string if no error
     */
    QString lastError() const;

    /**
     * @brief Sets device state and emits stateChanged signal
     * @param state New state to set
     *
     * Thread-safe setter that emits stateChanged() signal.
     * Can be called by services to update device state during initialization.
     */
    void setState(Shared::DeviceState state);

    /**
     * @brief Sets device state to Error with error message
     * @param error Error description
     *
     * Convenience method for error states. Emits stateChanged(Error).
     */
    void setErrorState(const QString &error);

    /// What addCredential() does if the device already has a credential with this name
    enum class IfExists : uint8_t { Overwrite, Refuse };

    // OATH operations (implemented in base class using polymorphic m_session)
    virtual Result<GenerateCodeResult> generateCode(const QString &name);
    virtual Result<void> authenticateWithPassword(const QString &password);
    /**
     * @brief Writes a credential to the device
     * @param data Credential data
     * @param ifExists A YubiKey overwrites a credential of the same name without asking. To refuse
     *        that, the names are read from the device right before the write.
     * @param cancelled Checked last before the write, because the device can be busy for long
     * @return Success or error. If the device did not answer, it may have the credential nevertheless.
     */
    virtual Result<void> addCredential(const OathCredentialData &data,
                                       IfExists ifExists = IfExists::Overwrite,
                                       const std::stop_token &cancelled = {});
    virtual Result<void> deleteCredential(const QString &name);
    virtual Result<void> changePassword(const QString &oldPassword, const QString &newPassword);
    virtual void setPassword(const QString &password);
    [[nodiscard]] virtual bool hasPassword() const { return !password().isEmpty(); }
    virtual void updateCredentialCacheAsync(const QString &password = QString());
    virtual void cancelPendingOperation();
    virtual void onReconnectResult(bool success);
    virtual Result<void> reconnectCardHandle(const QString &readerName);
    virtual QList<OathCredential> fetchCredentialsSync(const QString &password = QString());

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
    void credentialCacheFetched(const QList<OathCredential> &credentials);
    void needsReconnect(const QString &deviceId, const QString &readerName, const QByteArray &command);

    /**
     * @brief Emitted when device state changes
     * @param newState New device state
     *
     * Allows tracking async initialization progress:
     * - Connecting → Authenticating → FetchingCredentials → Ready
     * - Any state → Error on failure
     */
    void stateChanged(Shared::DeviceState newState);

protected Q_SLOTS:
    /**
     * @brief Handles cardResetDetected signal from session
     * @param command APDU command that failed due to card reset
     *
     * Forwards the signal as needsReconnect with device information.
     */
    void onCardResetDetected(const QByteArray &command);

protected:
    /// Returns a copy, because another thread can set a new password at any time
    [[nodiscard]] SecureMemory::SecureString password() const;

    // Common member variables shared by all OATH device implementations
    // Moved from YubiKeyOathDevice and NitrokeyOathDevice to eliminate duplication

    // Device identification
    QString m_deviceId;
    QString m_readerName;

    // PC/SC handles (owned)
    SCARDHANDLE m_cardHandle{0};
    DWORD m_protocol{0};
    SCARDCONTEXT m_context{0};

    // Device info from SELECT response
    QByteArray m_challenge;
    Version m_firmwareVersion;
    DeviceModel m_deviceModel;
    quint32 m_serialNumber{0};
    quint8 m_formFactor{0};

    // Authentication state
    bool m_requiresPassword{false};
    SecureMemory::SecureString m_password;  // Secure storage, auto-wiped on destruction
    mutable QMutex m_passwordMutex;  // Protects m_password

    // Credential cache. It has its own mutex, because m_cardMutex can be locked for long.
    QList<OathCredential> m_credentials;
    mutable QMutex m_credentialsMutex;
    std::atomic<bool> m_updateInProgress{false};
    KeepAlive m_keepAlive;

    // Device state machine
    Shared::DeviceState m_state{Shared::DeviceState::Disconnected};
    QString m_lastError;
    mutable QMutex m_stateMutex;  // Protects m_state and m_lastError

    // Locked during an operation, also while that waits for a touch or for another application.
    // OathDeviceManager::m_devicesMutex may be locked while holding it, but not the other way round.
    QMutex m_cardMutex;

    // OATH session (polymorphic base type)
    // Each derived class provides brand-specific session implementation
    std::unique_ptr<YkOathSession> m_session;

    /**
     * @brief Factory method for creating temporary session during reconnect
     *
     * This is needed because reconnectCardHandle() creates a temporary session
     * to verify card connection, and each brand needs different session type.
     *
     * @param handle PC/SC card handle
     * @param protocol PC/SC protocol
     * @return Brand-specific session instance
     */
    virtual std::unique_ptr<YkOathSession> createTempSession(
        SCARDHANDLE handle,
        DWORD protocol) = 0;
};

} // namespace Daemon
} // namespace YubiKeyOath
