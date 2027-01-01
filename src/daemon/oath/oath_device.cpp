/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_device.h"
#include "nitrokey_oath_session.h"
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

namespace {

/// Recognizes a Nitrokey on an NFC reader. Otherwise, the name of its reader tells what it is.
/// @param selected The first answer of the key in this session
OathResult<bool> isNitrokey(const OathProtocol::SelectResponse &selected, YkOathSession &session)
{
    if (selected.serialNumber != 0) {
        return true;  // YubiKeys do not tell it here
    }
    if (!NitrokeyOathSession::canBeOld(selected)) {
        return false;
    }
    // Unlike a YubiKey 4, it makes up another salt for every answer, or tells none if it has a PIN
    return session.select().transform([&selected](const OathProtocol::SelectResponse &selectedAgain) {
        return selectedAgain.salt.isEmpty() || selectedAgain.salt != selected.salt;
    });
}

/// Selects the OATH application of a key
/// @return The kind of session that fits the key
OathResult<std::unique_ptr<YkOathSession>> startSession(CardConnection &card)
{
    if (!card.readerName().contains(QStringLiteral("nitrokey"), Qt::CaseInsensitive)) {
        auto session = std::make_unique<YkOathSession>(card);
        const OathResult<bool> needsOther = session->select().and_then(
            [&session](const OathProtocol::SelectResponse &selected) { return isNitrokey(selected, *session); });
        if (!needsOther) {
            return std::unexpected(needsOther.error());
        }
        if (!*needsOther) {
            return session;
        }
    }
    auto session = std::make_unique<NitrokeyOathSession>(card);
    if (const OathResult<OathProtocol::SelectResponse> selected = session->select(); !selected) {
        return std::unexpected(selected.error());
    }
    return session;
}

} // namespace

OathResult<std::unique_ptr<OathDevice>> OathDevice::open(const QString &readerName, int rateLimitMs)
{
    OathResult<std::unique_ptr<CardConnection>> card = CardConnection::open(readerName);
    if (!card) {
        return std::unexpected(card.error());
    }
    (*card)->setRateLimitMs(rateLimitMs);
    // Other applications notice a new key as well. None of them may select its applet in between.
    const CardTransaction transaction(**card);
    if (!transaction.begun()) {
        return std::unexpected(transaction.begun().error());
    }

    OathResult<std::unique_ptr<YkOathSession>> session = startSession(**card);
    if (!session) {
        return std::unexpected(session.error());
    }
    const QString deviceId = (*session)->selected().deviceId;
    if (deviceId.isEmpty()) {  // Nothing would tell this key apart from others
        return std::unexpected(OathError{.kind = OathError::Kind::Protocol, .code = ResponseApdu::SUCCESS});
    }
    const PasswordState passwordState = (*session)->requiresPassword() ? PasswordState::Known : PasswordState::NotNeeded;

    const OathResult<DeviceDetails> details = (*session)->readDetails();
    if (!details) {
        return std::unexpected(details.error());
    }
    // Everything that can fail comes before, because the device takes the connection that the transaction still uses
    return std::unique_ptr<OathDevice>(
        new OathDevice(deviceId, *details, passwordState, *std::move(card), *std::move(session)));
}

OathDevice::OathDevice(QObject *parent)
    : QObject(parent)
{
}

OathDevice::OathDevice(QString deviceId, DeviceDetails details, PasswordState passwordState,
                       std::unique_ptr<CardConnection> card, std::unique_ptr<YkOathSession> session)
    : m_deviceId(std::move(deviceId))
    , m_details(details)
    , m_card(std::move(card))
    , m_session(std::move(session))
    , m_passwordState(passwordState)
{
}

OathDevice::~OathDevice() = default;

QString OathDevice::readerName() const
{
    return m_card->readerName();
}

QList<OathCredential> OathDevice::credentials() const
{
    const QMutexLocker locker(&m_credentialsMutex);
    return m_credentials;
}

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

void OathDevice::suggestPassword(const QString &password)
{
    const QMutexLocker locker(&m_passwordMutex);
    if (m_password.data().isEmpty()) {
        m_password = SecureMemory::SecureString(password);
    }
}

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
// OATH Operations
// =============================================================================

template<class Operation>
std::invoke_result_t<Operation> OathDevice::withCard(const std::optional<QString> &enteredPassword, Operation operation)
{
    const QMutexLocker locker(&m_cardMutex);
    const CardTransaction transaction(*m_card);
    if (!transaction.begun()) {
        return std::unexpected(transaction.begun().error());
    }

    const OathResult<OathProtocol::SelectResponse> selected = m_session->select();
    const bool isReplaced = selected ? selected->deviceId != m_deviceId : selected.error().kind == OathError::Kind::NotSupported;
    if (isReplaced) {
        qCWarning(YubiKeyOathDeviceLog) << "Another card is now in the reader of device" << m_deviceId;
        Q_EMIT cardReplaced();
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }
    if (!selected) {
        return std::unexpected(selected.error());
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

OathResult<GenerateCodeResult> OathDevice::generateCode(const QString &name, const OnCalculation &onCalculation)
{
    OathResult<GenerateCodeResult> code = withCard(std::nullopt, [this, &name, &onCalculation] -> OathResult<GenerateCodeResult> {
        if (!hasReadCredentials()) {
            return std::unexpected(lastError().value_or(OathError{.kind = OathError::Kind::NotReady}));
        }
        const QList<OathCredential> knownCredentials = credentials();
        const auto credential = std::ranges::find(knownCredentials, name, &OathCredential::originalName);
        if (credential == knownCredentials.end()) {
            return std::unexpected(OathError{.kind = OathError::Kind::NoSuchCredential});
        }
        if (onCalculation && !onCalculation(*credential)) {
            return std::unexpected(OathError{.kind = OathError::Kind::Cancelled});
        }
        return m_session->calculateCode(*credential);
    });
    if (!code && code.error().kind == OathError::Kind::NotReady) {
        updateCredentialCacheAsync();  // Another program has removed the password that we did not know
    }
    return code;
}

OathResult<void> OathDevice::authenticateWithPassword(const QString &password)
{
    return withCard(password, [] -> OathResult<void> { return {}; });
}

OathResult<void> OathDevice::addCredential(const OathCredentialData &data, IfExists ifExists, const std::stop_token &cancelled,
                                           const OnTouchRequired &onTouchRequired)
{
    // A Nitrokey would store an account with SHA-512 without a word and then never calculate a code for it
    const DeviceModel model = deviceModel();
    if ((data.algorithm == OathAlgorithm::SHA512 && !model.supportsSha512(firmwareVersion()))
        || (data.requireTouch && !model.supportsTouch(firmwareVersion()))) {
        return std::unexpected(OathError{.kind = OathError::Kind::NotSupported});
    }

    // If the name has to be cut off, the user cannot know that it is taken
    const QString name = QString::fromUtf8(OathProtocol::storedName(data.name));
    const bool mayOverwrite = ifExists == IfExists::Overwrite && name == data.name;
    const bool endangersOthers = model.overwritesLongerNames(firmwareVersion());

    const OathResult<void> added = withCard(std::nullopt, [&] -> OathResult<void> {
        if (!mayOverwrite || endangersOthers) {
            // Not credentials(), because another program can have changed them
            const OathResult<QStringList> storedNames = m_session->storedNames();
            if (!storedNames) {
                return std::unexpected(storedNames.error());
            }
            if (!mayOverwrite && storedNames->contains(name)) {
                return std::unexpected(OathError{.kind = OathError::Kind::AlreadyExists});
            }
            const auto beginsWithName = [&name](const QString &other) { return other != name && other.startsWith(name); };
            if (endangersOthers && std::ranges::any_of(*storedNames, beginsWithName)) {
                return std::unexpected(OathError{.kind = OathError::Kind::NameConflict});
            }
        }
        if (cancelled.stop_requested()) {
            return std::unexpected(OathError{.kind = OathError::Kind::Cancelled});
        }
        if (onTouchRequired && data.requireTouch && model.needsTouchToAdd()) {
            onTouchRequired();
        }
        return m_session->putCredential(data);
    });
    if (added) {
        updateCredentialCacheAsync();
    }
    return added;
}

OathResult<void> OathDevice::deleteCredential(const QString &name, const OnTouchRequired &onTouchRequired)
{
    const bool needsTouch = deviceModel().needsTouchToDelete(firmwareVersion());
    const OathResult<void> deleted = withCard(std::nullopt, [&] {
        if (onTouchRequired && needsTouch) {
            onTouchRequired();
        }
        return m_session->deleteCredential(name);
    });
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

void OathDevice::setRateLimitMs(int intervalMs)
{
    if (m_card) {
        m_card->setRateLimitMs(intervalMs);
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
