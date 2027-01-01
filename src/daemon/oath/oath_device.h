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
#include "device_details.h"
#include "../oath_error.h"
#include "../utils/secure_memory.h"

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

// Forward declarations
class CardConnection;
class YkOathSession;

/**
 * @brief A key with an OATH application, for as long as it stays in its reader
 *
 * The OATH operations wait for the card, which can take long. The getters never wait for it.
 */
class OathDevice : public QObject
{
    Q_OBJECT

public:
    /**
     * @brief Connects to the key in a reader and asks it what it is
     * @param rateLimitMs see setRateLimitMs()
     * @return NotSupported for a card without an OATH application
     *
     * Waits for the card, which another application can use, so only a worker may call it.
     */
    static OathResult<std::unique_ptr<OathDevice>> open(const QString &readerName, int rateLimitMs = 0);

    /// Closes the connection to the card
    ~OathDevice() override;

    virtual QString deviceId() const { return m_deviceId; }
    virtual QString readerName() const;
    virtual Version firmwareVersion() const { return m_details.firmwareVersion; }
    virtual DeviceModel deviceModel() const { return m_details.model; }
    virtual quint32 serialNumber() const { return m_details.serialNumber; }
    virtual quint8 formFactor() const { return m_details.formFactor; }
    /// @return Whether the key has answered all questions about these details. Otherwise, some are only a guess.
    [[nodiscard]] bool hasCompleteDetails() const { return m_details.isComplete; }
    /// @return What was read from the key last
    virtual QList<OathCredential> credentials() const;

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

    // OATH operations
    /// Called in the same thread right before a command that the key only carries out after a touch
    using OnTouchRequired = std::function<void()>;
    /// @return Whether somebody still wants to have the code
    using OnCalculation = std::function<bool(const OathCredential &credential)>;
    /**
     * @brief Calculates a code
     * @param onCalculation Called in the same thread right before the key gets its command, because the key does not
     *        answer until somebody has touched it
     *
     * Works as soon as the credentials were read, because only they tell what this one needs.
     */
    [[nodiscard]] virtual OathResult<GenerateCodeResult> generateCode(const QString &name, const OnCalculation &onCalculation = {});
    /// Tries a password, and uses it from now on if the key accepts it. A key without a password accepts everything.
    [[nodiscard]] virtual OathResult<void> authenticateWithPassword(const QString &password);
    /**
     * @brief Writes a credential to the device
     * @param data Credential data
     * @param ifExists A YubiKey overwrites a credential of the same name without asking. To refuse
     *        that, the names are read from the device right before the write.
     * @param cancelled Checked last before the write, because the device can be busy for long
     * @param onTouchRequired See OnTouchRequired
     * @return If the device did not answer, it may have the credential nevertheless. An error if the device would
     *         overwrite a credential with another name than the given one, whatever ifExists says.
     */
    [[nodiscard]] virtual OathResult<void> addCredential(const OathCredentialData &data,
                                                         IfExists ifExists = IfExists::Overwrite,
                                                         const std::stop_token &cancelled = {},
                                                         const OnTouchRequired &onTouchRequired = {});
    [[nodiscard]] virtual OathResult<void> deleteCredential(const QString &name, const OnTouchRequired &onTouchRequired = {});
    /// @param newPassword is empty to remove the password
    [[nodiscard]] virtual OathResult<void> changePassword(const QString &oldPassword, const QString &newPassword);
    /**
     * @brief Suggests a password that was saved earlier. The next operation tries it.
     *
     * Does nothing if the key has accepted one in the meantime, because that is newer.
     */
    void suggestPassword(const QString &password);
    /// Reads the credentials in the background, then emits credentialCacheFetched()
    virtual void updateCredentialCacheAsync();
    [[nodiscard]] virtual OathResult<QList<OathCredential>> fetchCredentials();

    /// Sets the pause between two commands, which some readers need. 0 is full speed.
    void setRateLimitMs(int intervalMs);

    /// Returns an object that prevents the deletion of this device for as long as it exists
    using KeepAlive = std::function<std::shared_ptr<void>()>;

    /**
     * @brief Sets what updateCredentialCacheAsync() uses to keep the device alive while it works
     *
     * Without it, the device must not be deleted before credentialCacheFetched().
     */
    void setKeepAlive(KeepAlive keepAlive) { m_keepAlive = std::move(keepAlive); }

Q_SIGNALS:
    /// Another card is in the reader now, or the key has got another ID, because its OATH application was reset.
    /// Either way, nothing works any more with this object. PC/SC does not always tell when a card is replaced.
    void cardReplaced();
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
    /// For tests without a card, which replace everything that uses it
    explicit OathDevice(QObject *parent = nullptr);

    enum class PasswordState : quint8 {
        NotNeeded,  ///< The key has no password.
        Known,      ///< The key accepts our password, or has not been asked yet.
        Unknown,    ///< The user has to enter the password.
    };
    void setPasswordState(PasswordState state);

    std::atomic<bool> m_hasReadCredentials = false;

private:
    OathDevice(QString deviceId, DeviceDetails details, PasswordState passwordState,
               std::unique_ptr<CardConnection> card, std::unique_ptr<YkOathSession> session);

    /// Returns a copy, because another thread can set a new password at any time
    [[nodiscard]] SecureMemory::SecureString password() const;
    void setPassword(const QString &password);

    /**
     * @brief Unlocks the key and keeps other applications off it during an operation
     * @param enteredPassword The one that the user has just entered. Without it, the key gets password().
     * @param operation Returns an OathResult. It is only called if the key is still the same one.
     */
    template<class Operation>
    std::invoke_result_t<Operation> withCard(const std::optional<QString> &enteredPassword, Operation operation);

    const QString m_deviceId;
    const DeviceDetails m_details;

    // Locked during an operation, also while that waits for a touch or for another application.
    // OathDeviceManager::m_devicesMutex may be locked while holding it, but not the other way round.
    QMutex m_cardMutex;
    // Not to be used without a lock of m_cardMutex, except for the name of the reader and the rate limit
    const std::unique_ptr<CardConnection> m_card;
    const std::unique_ptr<YkOathSession> m_session;

    std::atomic<PasswordState> m_passwordState = PasswordState::NotNeeded;
    SecureMemory::SecureString m_password;
    mutable QMutex m_passwordMutex;  // Protects m_password

    // The credentials have a mutex of their own, because m_cardMutex can be locked for long
    QList<OathCredential> m_credentials;
    mutable QMutex m_credentialsMutex;
    std::atomic<bool> m_updateInProgress = false;
    KeepAlive m_keepAlive;

    Shared::DeviceState m_state = Shared::DeviceState::Disconnected;
    std::optional<OathError> m_lastError;
    mutable QMutex m_stateMutex;  // Protects m_state and m_lastError
};

} // namespace Daemon
} // namespace YubiKeyOath
