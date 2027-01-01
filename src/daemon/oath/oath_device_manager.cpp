/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_device_manager.h"
#include "../logging_categories.h"
#include "../infrastructure/pcsc_worker_pool.h"
#include "oath_settings.h"

#include <QDebug>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <tuple>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

OathDeviceManager::OathDeviceManager(const OathSettings &settings)
    : m_readerMonitor(new CardReaderMonitor(this))
    , m_settings(settings)
{
    connect(&m_settings, &OathSettings::pcscRateLimitMsChanged, this, &OathDeviceManager::applyRateLimit);
    connect(m_readerMonitor, &CardReaderMonitor::cardInserted,
            this, &OathDeviceManager::onCardInserted);
    connect(m_readerMonitor, &CardReaderMonitor::cardRemoved,
            this, &OathDeviceManager::onCardRemoved);
    connect(m_readerMonitor, &CardReaderMonitor::pcscServiceLost,
            this, &OathDeviceManager::onPcscServiceLost);
    connect(m_readerMonitor, &CardReaderMonitor::firstLookDone, this, [this] {
        m_isStarting = false;
        Q_EMIT lookedForKeys();
    });
}

OathDeviceManager::~OathDeviceManager()
{
    cleanup();
}

void OathDeviceManager::startMonitoring()
{
    qCInfo(OathDeviceManagerLog) << "Starting to look for keys";
    m_readerMonitor->startMonitoring();
}

void OathDeviceManager::cleanup()
{
    m_readerMonitor->stopMonitoring();
    onPcscServiceLost();
    PcscWorkerPool::instance().waitForDone();
}

// ===== Keys that come and go =====

bool OathDeviceManager::isLookingForKeys() const
{
    return m_isStarting || std::ranges::any_of(m_cards, [](const auto &entry) {
        const Card &card = entry.second;
        return card.isConnecting && card.failures == 0;
    });
}

void OathDeviceManager::onCardInserted(const QString &readerName)
{
    if (const auto card = m_cards.find(readerName); card != m_cards.end() && card->second.isConnecting) {
        card->second.isReplaced = true;
    } else {
        connectToReader(readerName);
    }
}

void OathDeviceManager::onCardRemoved(const QString &readerName)
{
    const auto card = m_cards.find(readerName);
    if (card == m_cards.end()) {
        return;
    }
    if (card->second.isConnecting) {
        card->second.isGone = true;
        card->second.isReplaced = false;
        return;
    }

    const QString deviceId = card->second.deviceId;
    m_cards.erase(card);
    if (const OathDevice *const device = getDevice(deviceId); device && device->readerName() == readerName) {
        disconnectDevice(deviceId);
        connectAgain(deviceId);  // if it is in another reader as well
    }
}

void OathDeviceManager::onPcscServiceLost()
{
    std::erase_if(m_cards, [](const auto &entry) { return !entry.second.isConnecting; });
    for (auto &[readerName, card] : m_cards) {
        card.isGone = true;
        card.isReplaced = false;
    }
    const QStringList deviceIds = getConnectedDeviceIds();
    for (const QString &deviceId : deviceIds) {
        disconnectDevice(deviceId);
    }
}

void OathDeviceManager::connectToReader(const QString &readerName)
{
    qCDebug(OathDeviceManagerLog) << "Connecting to the card in" << readerName;
    Card &card = m_cards[readerName];
    card.isConnecting = true;
    card.pause.reset();
    PcscWorkerPool::instance().submit(readerName, [this, readerName, rateLimitMs = m_settings.pcscRateLimitMs()] {
        OathResult<std::unique_ptr<OathDevice>> device = OathDevice::open(readerName, rateLimitMs);
        if (device) {
            (*device)->moveToThread(thread());
        }
        QMetaObject::invokeMethod(this, [this, readerName, device = std::move(device)] mutable {
            onConnected(readerName, std::move(device));
        }, Qt::QueuedConnection);
    }, PcscOperationPriority::Normal);
}

void OathDeviceManager::connectAgain(const QString &deviceId)
{
    const auto card = std::ranges::find_if(m_cards, [&deviceId](const auto &entry) {
        return entry.second.deviceId == deviceId && !entry.second.isConnecting;
    });
    if (card != m_cards.end()) {
        connectToReader(card->first);
    }
}

void OathDeviceManager::onConnected(const QString &readerName, OathResult<std::unique_ptr<OathDevice>> device)
{
    Card &card = m_cards.at(readerName);
    card.isConnecting = false;
    if (card.isGone) {
        const bool isReplaced = card.isReplaced;
        m_cards.erase(readerName);
        if (isReplaced) {
            connectToReader(readerName);
        }
    } else if (device) {
        card.failures = 0;
        card.deviceId = (*device)->deviceId();
        addDevice(*std::move(device));
    } else if (device.error().kind == OathError::Kind::NotSupported) {
        qCDebug(OathDeviceManagerLog) << "No key in" << readerName << "but another card";
    } else {
        if (card.failures == 0) {
            qCWarning(OathDeviceManagerLog) << "Could not connect to the card in" << readerName << "-" << device.error();
        }
        tryAgainLater(card, [this, readerName] { connectToReader(readerName); });
    }
    Q_EMIT lookedForKeys();
}

void OathDeviceManager::tryAgainLater(Card &card, std::function<void()> attempt)
{
    const std::chrono::seconds pause = std::min(1s * (1 << std::min(card.failures, 5)), 30s);
    ++card.failures;
    card.pause = std::make_unique<QObject>();
    QTimer::singleShot(pause, card.pause.get(), std::move(attempt));
}

void OathDeviceManager::applyRateLimit()
{
    const QMutexLocker locker(&m_devicesMutex);
    for (const auto &[deviceId, managed] : m_devices) {
        managed.device->setRateLimitMs(m_settings.pcscRateLimitMs());
    }
}

void OathDeviceManager::addDevice(std::unique_ptr<OathDevice> newDevice)
{
    OathDevice *const device = newDevice.get();
    const QString deviceId = device->deviceId();
    device->setRateLimitMs(m_settings.pcscRateLimitMs());  // The user can have changed it since connectToReader()
    // The signals come from workers, so the device can be retired by now
    connect(device, &OathDevice::credentialCacheFetched,
            this, [this, device, deviceId](const OathResult<QList<OathCredential>> &credentials) {
        if (getDevice(deviceId) == device) {
            onCredentialsRead(*device, credentials);
        }
    });
    connect(device, &OathDevice::passwordStateChanged, this, [this, device, deviceId] {
        if (getDevice(deviceId) == device) {
            Q_EMIT passwordStateChanged(deviceId);
        }
    });
    connect(device, &OathDevice::cardReplaced, this, [this, device, deviceId] {
        if (getDevice(deviceId) == device) {
            const QString readerName = device->readerName();
            onCardRemoved(readerName);
            onCardInserted(readerName);
        }
    });

    disconnectDevice(deviceId);  // The same key in another reader
    {
        const QMutexLocker locker(&m_devicesMutex);
        m_devices[deviceId].device = std::move(newDevice);
    }
    qCInfo(OathDeviceManagerLog) << "Connected device" << deviceId << "in" << device->readerName();
    Q_EMIT deviceConnected(deviceId);
}

void OathDeviceManager::onCredentialsRead(OathDevice &device, const OathResult<QList<OathCredential>> &credentials)
{
    Card &card = m_cards.at(device.readerName());
    if (credentials || credentials.error().isAboutPassword()) {
        card.failures = 0;
        card.pause.reset();
    } else {
        tryAgainLater(card, [this, device = QPointer(&device)] {
            if (device) {
                readCredentials(*device);
            }
        });
    }
    Q_EMIT credentialCacheFetchedForDevice(device.deviceId(), credentials);
}

void OathDeviceManager::disconnectDevice(const QString &deviceId)
{
    if (retireDevice(deviceId)) {
        qCInfo(OathDeviceManagerLog) << "Disconnected device" << deviceId;
        Q_EMIT deviceDisconnected(deviceId);
    }
}

bool OathDeviceManager::retireDevice(const QString &deviceId)
{
    {
        const QMutexLocker locker(&m_devicesMutex);
        const auto it = m_devices.find(deviceId);
        if (it == m_devices.end()) {
            return false;
        }
        it->second.device->disconnect();
        m_retiredDevices.push_back(std::move(it->second));
        m_devices.erase(it);
    }
    // Not at once, because callers in this thread may have a pointer to it
    QMetaObject::invokeMethod(this, &OathDeviceManager::destroyRetiredDevices, Qt::QueuedConnection);
    return true;
}

void OathDeviceManager::destroyRetiredDevices()
{
    std::vector<ManagedDevice> unused;
    {
        const QMutexLocker locker(&m_devicesMutex);
        const auto unleased = std::ranges::partition(m_retiredDevices, [](const ManagedDevice &retired) {
            return retired.leases > 0;
        });
        std::ranges::move(unleased, std::back_inserter(unused));
        m_retiredDevices.erase(unleased.begin(), unleased.end());
    }
    // The destructors run here, without the mutex
}

QStringList OathDeviceManager::getConnectedDeviceIds() const {
    const QMutexLocker locker(&m_devicesMutex);
    QStringList deviceIds;
    for (const auto &devicePair : m_devices) {
        deviceIds.append(devicePair.first);
    }
    return deviceIds;
}

// ===== DeviceLease (RAII) + lease/refcount machinery (TASK-021) =====

void DeviceLease::release()
{
    if (m_manager && m_device) {
        m_manager->releaseDevice(m_device);
    }
    m_manager = nullptr;
    m_device = nullptr;
}

DeviceLease::~DeviceLease()
{
    release();
}

DeviceLease &DeviceLease::operator=(DeviceLease &&other) noexcept
{
    if (this != &other) {
        release();
        m_manager = std::exchange(other.m_manager, nullptr);
        m_device = std::exchange(other.m_device, nullptr);
    }
    return *this;
}

DeviceLease OathDeviceManager::acquireDevice(const QString &deviceId)
{
    const QMutexLocker locker(&m_devicesMutex);
    const auto it = m_devices.find(deviceId);
    if (it == m_devices.end()) {
        return {};
    }
    ++it->second.leases;
    return {this, it->second.device.get()};
}

void OathDeviceManager::readCredentials(OathDevice &device)
{
    DeviceLease lease = acquireDevice(device.deviceId());
    if (lease.get() != &device || !device.announceReading()) {
        return;
    }
    // Without the accounts there are no codes, so the first time is urgent
    const auto priority = device.hasReadCredentials() ? PcscOperationPriority::Normal : PcscOperationPriority::UserInteraction;
    PcscWorkerPool::instance().submit(device.queue(), [lease = std::move(lease)] {
        std::ignore = lease->readCredentials();  // It sends the result as a signal
    }, priority);
}

void OathDeviceManager::releaseDevice(const OathDevice *device)
{
    const QMutexLocker locker(&m_devicesMutex);
    if (--findDevice(device).leases == 0 && !m_retiredDevices.empty()) {
        QMetaObject::invokeMethod(this, &OathDeviceManager::destroyRetiredDevices, Qt::QueuedConnection);
    }
}

OathDeviceManager::ManagedDevice &OathDeviceManager::findDevice(const OathDevice *device)
{
    for (auto &[deviceId, managed] : m_devices) {
        if (managed.device.get() == device) {
            return managed;
        }
    }
    const auto it = std::ranges::find_if(m_retiredDevices, [device](const ManagedDevice &retired) {
        return retired.device.get() == device;
    });
    Q_ASSERT(it != m_retiredDevices.end());
    return *it;
}

OathDevice* OathDeviceManager::getDevice(const QString &deviceId)
{
    const QMutexLocker locker(&m_devicesMutex);
    const auto it = m_devices.find(deviceId);
    if (it != m_devices.end()) {
        return it->second.device.get();
    }
    return nullptr;
}

void OathDeviceManager::forgetDevice(const QString &deviceId)
{
    retireDevice(deviceId);
}

void OathDeviceManager::forgetOldId(const QString &oldId, const QString &newId)
{
    retireDevice(oldId);
    for (auto &[readerName, card] : m_cards) {
        if (card.deviceId == oldId) {
            card.deviceId = newId;
        }
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
