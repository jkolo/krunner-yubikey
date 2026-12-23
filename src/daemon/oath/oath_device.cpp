/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_device.h"
#include "oath_protocol.h"
#include "yk_oath_session.h"
#include "../logging_categories.h"
#include "../pcsc/card_connection.h"
#include "../pcsc/card_transaction.h"
#include "shared/types/device_state.h"

#include <QMutexLocker>
#include <QtConcurrent>

#include <algorithm>

namespace YubiKeyOath {
namespace Daemon {

// Constructor and destructor must be in .cpp for Qt MOC to generate vtable
OathDevice::OathDevice(QObject *parent)
    : QObject(parent)
{
}

OathDevice::~OathDevice() = default;

// ============================================================================
// State Management Implementation
// ============================================================================

Shared::DeviceState OathDevice::state() const
{
    const QMutexLocker locker(&m_stateMutex);
    return m_state;
}

std::optional<OathError> OathDevice::lastError() const
{
    const QMutexLocker locker(&m_stateMutex);
    return m_lastError;
}

void OathDevice::setState(Shared::DeviceState state)
{
    Shared::DeviceState oldState = Shared::DeviceState::Disconnected;
    {
        const QMutexLocker locker(&m_stateMutex);
        if (m_state == state) {
            return;  // No change
        }
        oldState = m_state;
        m_state = state;
        m_lastError.reset();
    }

    // Log state transition
    qCInfo(YubiKeyOathDeviceLog) << "Device" << m_deviceId << "state:"
                                   << Shared::deviceStateToString(oldState) << "→"
                                   << Shared::deviceStateToString(state);

    // Emit signal outside of lock to avoid potential deadlocks
    Q_EMIT stateChanged(state);
}

void OathDevice::setErrorState(const OathError &error)
{
    {
        const QMutexLocker locker(&m_stateMutex);
        m_state = Shared::DeviceState::Error;
        m_lastError = error;
    }
    qCWarning(YubiKeyOathDeviceLog) << "Device" << m_deviceId << "does not work:" << error;

    // Emit signal outside of lock
    Q_EMIT stateChanged(Shared::DeviceState::Error);
}

// =============================================================================
// Password Management
// =============================================================================

void OathDevice::setPassword(const QString &password)
{
    const QMutexLocker locker(&m_passwordMutex);
    m_password = SecureMemory::SecureString(password);
}

SecureMemory::SecureString OathDevice::password() const
{
    const QMutexLocker locker(&m_passwordMutex);
    return SecureMemory::SecureString(m_password.data());
}

void OathDevice::setPasswordState(PasswordState state)
{
    if (m_passwordState.exchange(state) != state) {
        Q_EMIT passwordStateChanged();
    }
}

// =============================================================================
// OATH Operations - Common implementations using polymorphic m_session
// =============================================================================

template<class Operation>
std::invoke_result_t<Operation> OathDevice::withCard(const std::optional<QString> &enteredPassword, Operation operation)
{
    const QMutexLocker locker(&m_cardMutex);
    const CardTransaction transaction(*m_card);
    if (!transaction.begun()) {
        return std::unexpected(transaction.begun().error());
    }

    const SecureMemory::SecureString password = enteredPassword ? SecureMemory::SecureString(*enteredPassword) : this->password();
    const OathResult<void> unlocked = m_session->unlock(password.data());
    if (!unlocked) {
        // The user can have mistyped the password while we know the right one
        const bool knowsAnother = enteredPassword && m_passwordState == PasswordState::Known;
        if (unlocked.error().isAboutPassword() && !knowsAnother) {
            setPasswordState(PasswordState::Unknown);
        }
        return std::unexpected(unlocked.error());
    }
    if (enteredPassword && m_session->requiresPassword()) {
        setPassword(*enteredPassword);
    }
    setPasswordState(m_session->requiresPassword() ? PasswordState::Known : PasswordState::NotNeeded);
    return operation();
}

OathResult<GenerateCodeResult> OathDevice::generateCode(const QString &name)
{
    return withCard(std::nullopt, [this, &name] -> OathResult<GenerateCodeResult> {
        const QList<OathCredential> knownCredentials = credentials();
        const auto credential = std::ranges::find(knownCredentials, name, &OathCredential::originalName);
        if (credential == knownCredentials.end()) {
            return std::unexpected(OathError{.kind = OathError::Kind::NoSuchCredential});
        }
        if (credential->requiresTouch) {
            Q_EMIT touchRequired();  // before the key waits for it, because it does not answer until then
        }
        return m_session->calculateCode(*credential);
    });
}

OathResult<void> OathDevice::authenticateWithPassword(const QString &password)
{
    return withCard(password, [] -> OathResult<void> { return {}; });
}

OathResult<void> OathDevice::addCredential(const OathCredentialData &data, IfExists ifExists, const std::stop_token &cancelled)
{
    const OathResult<void> added = withCard(std::nullopt, [&] -> OathResult<void> {
        if (ifExists == IfExists::Refuse) {
            // Not credentials(), because another program can have changed them
            const OathResult<QStringList> storedNames = m_session->storedNames();
            if (!storedNames) {
                return std::unexpected(storedNames.error());
            }
            if (storedNames->contains(QString::fromUtf8(OathProtocol::storedName(data.name)))) {
                return std::unexpected(OathError{.kind = OathError::Kind::AlreadyExists});
            }
        }
        if (cancelled.stop_requested()) {
            return std::unexpected(OathError{.kind = OathError::Kind::Cancelled});
        }
        return m_session->putCredential(data);
    });
    if (added) {
        updateCredentialCacheAsync();
    }
    return added;
}

OathResult<void> OathDevice::deleteCredential(const QString &name)
{
    const OathResult<void> deleted = withCard(std::nullopt, [this, &name] { return m_session->deleteCredential(name); });
    if (deleted) {
        updateCredentialCacheAsync();
    }
    return deleted;
}

OathResult<void> OathDevice::changePassword(const QString &oldPassword, const QString &newPassword)
{
    return withCard(oldPassword, [this, &newPassword] {
        const OathResult<void> changed = m_session->setPassword(newPassword);
        if (changed) {
            setPassword(newPassword);
            setPasswordState(newPassword.isEmpty() ? PasswordState::NotNeeded : PasswordState::Known);
        }
        return changed;
    });
}

void OathDevice::updateCredentialCacheAsync()
{
    // Atomic test-and-set (TOCTOU-safe): if it was already true, a fetch is running.
    if (m_updateInProgress.exchange(true)) {
        return;
    }
    setState(Shared::DeviceState::FetchingCredentials);

    // The key can be removed while the worker waits for its answer
    const std::shared_ptr<void> keepAlive = m_keepAlive ? m_keepAlive() : nullptr;

    // Note: We don't store the QFuture because we communicate via signals/slots.
    // The m_updateInProgress flag tracks whether an update is running.
    [[maybe_unused]] const auto future = QtConcurrent::run([this, keepAlive] {
        const OathResult<QList<OathCredential>> fetched = fetchCredentials();

        // Before the Ready state, because whoever sees that state reads the list
        if (fetched) {
            const QMutexLocker locker(&m_credentialsMutex);
            m_credentials = *fetched;
            m_hasReadCredentials = true;
        }
        // A locked key is ready, too: it only waits for its password
        if (fetched || fetched.error().isAboutPassword()) {
            setState(Shared::DeviceState::Ready);
        } else {
            setErrorState(fetched.error());
        }
        m_updateInProgress = false;
        Q_EMIT credentialCacheFetched(fetched);
    });
}

OathResult<QList<OathCredential>> OathDevice::fetchCredentials()
{
    OathResult<QList<OathCredential>> credentials = withCard(std::nullopt, [this] { return m_session->calculateAll(); });
    if (credentials) {
        for (OathCredential &credential : *credentials) {
            credential.deviceId = m_deviceId;
        }
        qCDebug(YubiKeyOathDeviceLog) << "Device" << m_deviceId << "has" << credentials->size() << "credentials";
    }
    return credentials;
}

void OathDevice::setSessionRateLimitMs(qint64 intervalMs)
{
    if (m_session) {
        m_session->setRateLimitMs(intervalMs);
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
