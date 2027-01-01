/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "credential_service.h"
#include "code_calculation.h"
#include "../actions/notifier.h"
#include "../oath/oath_device_manager.h"
#include "../oath/oath_protocol.h"
#include "../storage/oath_database.h"
#include "oath_settings.h"
#include "../logging_categories.h"
#include "device_registry.h"

#include <QMetaObject>
#include <QPromise>

#include <algorithm>
#include <chrono>
#include <memory>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

/// Leases the device as soon as its password is known, if it has one. Until then it would seem to be locked.
OathResult<DeviceLease> acquireDevice(OathDeviceManager &manager, const QString &deviceId)
{
    DeviceLease device = manager.acquireDevice(deviceId);
    if (!device) {
        return std::unexpected(OathError{.kind = OathError::Kind::CardGone});
    }
    if (device->state() < DeviceState::FetchingCredentials) {
        return std::unexpected(OathError{.kind = OathError::Kind::NotReady});
    }
    return device;
}

/// How long a key waits until somebody touches it
constexpr std::chrono::seconds TOUCH_TIME(15);

} // namespace

CredentialService::CredentialService(OathDeviceManager &devices, DeviceRegistry &registry, OathDatabase &database,
                                     const OathSettings &settings, Notifier &notifier)
    : m_devices(devices)
    , m_registry(registry)
    , m_database(database)
    , m_settings(settings)
    , m_notifier(notifier)
{
    connect(&m_devices, &OathDeviceManager::deviceDisconnected, this, &CredentialService::forgetCalculations);
    connect(&m_registry, &DeviceRegistry::deviceForgotten, this, &CredentialService::forgetCalculations);
    connect(&m_devices, &OathDeviceManager::credentialCacheFetchedForDevice, this, &CredentialService::onCredentialsRead);
    connect(&m_settings, &OathSettings::enableCredentialsCacheChanged, this, &CredentialService::applyCacheSetting);
    applyCacheSetting();  // The user can also switch the cache off while the daemon does not run
}

CredentialService::~CredentialService() = default;

void CredentialService::onCredentialsRead(const QString &deviceId, const OathResult<QList<OathCredential>> &credentials)
{
    forgetCodes(deviceId);
    if (credentials && m_settings.enableCredentialsCache()) {
        m_database.saveCredentials(deviceId, *credentials);
    }
}

void CredentialService::applyCacheSetting()
{
    if (!m_settings.enableCredentialsCache()) {
        m_database.removeCredentials();
        return;
    }
    const QStringList deviceIds = m_devices.getConnectedDeviceIds();
    for (const QString &deviceId : deviceIds) {
        if (const OathDevice *const device = m_devices.getDevice(deviceId); device && device->hasReadCredentials()) {
            m_database.saveCredentials(deviceId, device->credentials());
        }
    }
}

void CredentialService::forgetCodes(const QString &deviceId)
{
    m_codes.removeIf([&deviceId](const auto &entry) { return entry.key().first == deviceId; });
    for (const auto &[id, calculation] : std::as_const(m_calculations).asKeyValueRange()) {
        if (id.first == deviceId) {
            calculation->m_isCurrent = false;
        }
    }
}

void CredentialService::forgetCalculations(const QString &deviceId)
{
    forgetCodes(deviceId);
    m_calculations.removeIf([&deviceId](const auto &entry) { return entry.key().first == deviceId; });
}

void CredentialService::onTouchRequired(const QString &deviceId)
{
    for (const auto &[id, calculation] : std::as_const(m_calculations).asKeyValueRange()) {
        if (id.first == deviceId && !calculation->isWaitingForTouch()) {
            calculation->waitForTouch();
        }
    }
}

QList<OathCredential> CredentialService::getCredentials(const QString &deviceId)
{
    const OathDevice *const device = m_devices.getDevice(deviceId);
    if (device && device->hasReadCredentials()) {
        return device->credentials();
    }
    return m_settings.enableCredentialsCache() ? m_database.credentials(deviceId) : QList<OathCredential>();
}

QFuture<OathResult<QString>> CredentialService::addCredential(const QString &deviceId, OathCredentialData account,
                                                              OathDevice::IfExists ifExists, const std::stop_token &cancelled)
{
    if (account.type == OathType::TOTP && account.period != 30) {
        account.name = QStringLiteral("%1/%2").arg(account.period).arg(account.name);
    }
    const auto add = [account, ifExists, cancelled](OathDevice &device, const OathDevice::OnTouchRequired &onTouchRequired) {
        return device.addCredential(account, ifExists, cancelled, onTouchRequired);
    };
    return changeAccounts(deviceId, add).then([name = QString::fromUtf8(OathProtocol::storedName(account.name))](const OathResult<void> &added) {
        return added.transform([&name] { return name; });
    });
}

QFuture<OathResult<void>> CredentialService::deleteCredential(const QString &deviceId, const QString &credentialName)
{
    return changeAccounts(deviceId, [credentialName](OathDevice &device, const OathDevice::OnTouchRequired &onTouchRequired) {
        return device.deleteCredential(credentialName, onTouchRequired);
    });
}

QFuture<OathResult<void>> CredentialService::changeAccounts(const QString &deviceId, const Change &change)
{
    OathResult<DeviceLease> device = acquireDevice(m_devices, deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Cannot use device" << deviceId << "-" << device.error();
        return QtFuture::makeReadyValueFuture(OathResult<void>(std::unexpected(device.error())));
    }

    // Only the main thread may use what is inside
    const auto question = std::make_shared<std::unique_ptr<Countdown>>();
    const auto askForTouch = [this, question, model = (*device)->deviceModel(),
                              name = m_registry.device(deviceId).deviceName] {
        QMetaObject::invokeMethod(this, [this, question, model, name] {
            *question = m_notifier.askForTouch(name, model, TOUCH_TIME, false);  // nothing can stop the key any more
        }, Qt::QueuedConnection);
    };
    QPromise<OathResult<void>> promise;
    promise.start();
    QFuture<OathResult<void>> result = promise.future();
    const QString queue = (*device)->queue();
    PcscWorkerPool::instance().submit(queue, [this, device = *std::move(device), deviceId, change, askForTouch, question,
                                              promise = std::move(promise)] mutable {
        const OathResult<void> changed = change(*device.get(), askForTouch);
        if (changed) {
            m_devices.readCredentials(*device.get());
        } else {
            qCWarning(OathDaemonLog) << "CredentialService: Could not change the accounts of" << deviceId << "-" << changed.error();
        }
        QMetaObject::invokeMethod(this, [this, question, deviceId, isChanged = changed.has_value()] {
            *question = nullptr;
            if (isChanged) {
                forgetCodes(deviceId);
            }
        }, Qt::QueuedConnection);
        promise.addResult(changed);
        promise.finish();
    }, PcscOperationPriority::UserInteraction);
    return result;
}

std::shared_ptr<CodeCalculation> CredentialService::calculateCode(const QString &deviceId, const QString &credentialName,
                                                                  PcscOperationPriority priority)
{
    const CodeId id(deviceId, credentialName);
    if (const std::shared_ptr<CodeCalculation> running = m_calculations.value(id);
        running && running->m_stage != CodeCalculation::Stage::GivenUp) {
        ++running->m_interested;
        return running;
    }

    auto calculation = std::make_shared<CodeCalculation>();
    calculation->m_interested = 1;
    const auto finishLater = [this, calculation](const OathResult<GenerateCodeResult> &code) {
        QMetaObject::invokeMethod(this, [calculation, code] { calculation->finish(code); }, Qt::QueuedConnection);
    };
    // Until it expires, the key would only calculate the same code again
    if (const auto last = m_codes.constFind(id); last != m_codes.cend() && last->validUntil > QDateTime::currentSecsSinceEpoch()) {
        finishLater(*last);
        return calculation;
    }
    OathResult<DeviceLease> device = acquireDevice(m_devices, deviceId);
    if (!device) {
        qCWarning(OathDaemonLog) << "CredentialService: Cannot use device" << deviceId << "-" << device.error();
        finishLater(std::unexpected(device.error()));
        return calculation;
    }

    m_calculations.insert(id, calculation);
    connect(calculation.get(), &CodeCalculation::touchRequired, this, [this, deviceId] { onTouchRequired(deviceId); });
    const auto isBlinking = [&deviceId](const auto &entry) { return entry.first.first == deviceId && entry.second->isWaitingForTouch(); };
    if (std::ranges::any_of(std::as_const(m_calculations).asKeyValueRange(), isBlinking)) {
        calculation->waitForTouch();
    }
    const QString queue = (*device)->queue();
    PcscWorkerPool::instance().submit(queue, [this, device = *std::move(device), calculation, id] mutable {
        const auto onCalculation = [&calculation](const OathCredential &credential) {
            if (!calculation->tryEnter(CodeCalculation::Stage::Begun)) {
                return false;
            }
            QMetaObject::invokeMethod(calculation.get(), [calculation = calculation.get(), credential] { calculation->begin(credential); },
                                      Qt::QueuedConnection);
            return true;
        };
        // Do not even select the application for something that was given up while it was waiting
        const OathResult<GenerateCodeResult> code = calculation->m_stage == CodeCalculation::Stage::GivenUp
            ? std::unexpected(OathError{.kind = OathError::Kind::Cancelled})
            : device->generateCode(id.second, onCalculation);
        if (!code && code.error().kind != OathError::Kind::Cancelled) {
            qCWarning(OathDaemonLog) << "CredentialService: No code from device" << id.first << "-" << code.error();
        }
        if (!code && code.error().kind == OathError::Kind::NotReady) {
            m_devices.readCredentials(*device.get());  // Another program has removed the password that we did not know
        }
        // It has a timer, so it must not be destroyed in this thread
        QMetaObject::invokeMethod(this, [this, id, code, calculation = std::move(calculation)] {
            if (m_calculations.value(id) == calculation) {
                m_calculations.remove(id);
            }
            if (calculation->m_isCurrent && code && code->validUntil > 0) {  // A HOTP code can be used only once
                m_codes.insert(id, *code);
            }
            calculation->finish(code);
        }, Qt::QueuedConnection);
    }, priority);
    return calculation;
}

} // namespace Daemon
} // namespace YubiKeyOath
