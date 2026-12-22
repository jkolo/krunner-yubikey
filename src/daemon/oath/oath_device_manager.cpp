#include "oath_device_manager.h"
#include "yubikey_oath_device.h"
#include "nitrokey_oath_device.h"
#include "yk_oath_session.h"
#include "nitrokey_oath_session.h"
#include "../logging_categories.h"
#include "../infrastructure/pcsc_worker_pool.h"
#include "../infrastructure/device_reconnect_coordinator.h"
#include "../pcsc/card_transaction.h"
#include "../../shared/types/device_brand.h"
#include "../../shared/config/configuration_provider.h"

#include <QDebug>
#include <QMetaObject>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QThreadPool>

#include <algorithm>
#include <iterator>

extern "C" {
#include <winscard.h>
}

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

namespace {

std::unique_ptr<YkOathSession> createSession(DeviceBrand brand, SCARDHANDLE cardHandle, DWORD protocol)
{
    if (brand == DeviceBrand::Nitrokey) {
        return std::make_unique<NitrokeyOathSession>(cardHandle, protocol, QString());
    }
    return std::make_unique<YkOathSession>(cardHandle, protocol, QString());
}

/**
 * @brief Connects to the card in a reader and creates the device for it
 * @return Null if there is no card with an OATH application
 *
 * To be called by a worker: PC/SC does not answer while another application uses the card.
 */
std::unique_ptr<OathDevice> connectToDevice(const QString &readerName)
{
    SCARDCONTEXT context = 0;
    LONG result = SCardEstablishContext(SCARD_SCOPE_SYSTEM, nullptr, nullptr, &context);
    if (result != SCARD_S_SUCCESS) {
        qCWarning(OathDeviceManagerLog) << "Could not establish PC/SC context, error" << Qt::hex << result;
        return nullptr;
    }
    auto releaseContext = qScopeGuard([context] { SCardReleaseContext(context); });

    SCARDHANDLE cardHandle = 0;
    DWORD protocol = 0;
    result = SCardConnect(context, readerName.toUtf8().constData(), SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1,
                          &cardHandle, &protocol);
    if (result != SCARD_S_SUCCESS) {
        qCDebug(OathDeviceManagerLog) << "Could not connect to the card in" << readerName << "- error" << Qt::hex << result;
        return nullptr;
    }
    auto disconnectCard = qScopeGuard([cardHandle] { SCardDisconnect(cardHandle, SCARD_LEAVE_CARD); });

    // Other applications notice a new key as well. None of them may select its applet in between.
    const CardTransaction transaction(cardHandle, nullptr, true);
    if (!transaction.isValid()) {
        return nullptr;
    }

    // The name of the reader is enough to tell the brands apart, the SELECT response is more precise
    const auto session = createSession(detectBrand(readerName, Version(), false), cardHandle, protocol);
    QByteArray challenge;
    Version firmwareVersion;
    const auto selectResult = session->selectOathApplication(challenge, firmwareVersion);
    if (selectResult.isError() || session->deviceId().isEmpty()) {
        qCDebug(OathDeviceManagerLog) << "No OATH application on the card in" << readerName;
        return nullptr;
    }
    const DeviceBrand brand = detectBrand(readerName, firmwareVersion, session->selectSerialNumber() != 0);
    qCDebug(OathDeviceManagerLog) << "Found" << brandName(brand) << "device" << session->deviceId() << "in" << readerName;

    releaseContext.dismiss();
    disconnectCard.dismiss();
    if (brand == DeviceBrand::Nitrokey) {
        return std::make_unique<NitrokeyOathDevice>(session->deviceId(), readerName, cardHandle, protocol,
                                                    challenge, session->requiresPassword(), context);
    }
    return std::make_unique<YubiKeyOathDevice>(session->deviceId(), readerName, cardHandle, protocol,
                                               challenge, session->requiresPassword(), context);
}

} // namespace

OathDeviceManager::OathDeviceManager(QObject* parent)
    : QObject(parent)
    , m_readerMonitor(new CardReaderMonitor(this))
    , m_reconnectCoordinator(std::make_unique<DeviceReconnectCoordinator>(this))
{
    connect(m_readerMonitor, &CardReaderMonitor::cardInserted,
            this, &OathDeviceManager::onCardInserted);
    connect(m_readerMonitor, &CardReaderMonitor::cardRemoved,
            this, &OathDeviceManager::onCardRemoved);
    connect(m_readerMonitor, &CardReaderMonitor::pcscServiceLost,
            this, &OathDeviceManager::onPcscServiceLost);

    // Forward reconnect coordinator signals
    connect(m_reconnectCoordinator.get(), &DeviceReconnectCoordinator::reconnectStarted,
            this, &OathDeviceManager::reconnectStarted);
    connect(m_reconnectCoordinator.get(), &DeviceReconnectCoordinator::reconnectCompleted,
            this, &OathDeviceManager::reconnectCompleted);
}

OathDeviceManager::~OathDeviceManager()
{
    cleanup();
}

void OathDeviceManager::setConfiguration(Shared::ConfigurationProvider *config)
{
    m_config = config;
    qCDebug(OathDeviceManagerLog) << "Configuration provider set, pcscRateLimitMs:"
                                     << (m_config ? m_config->pcscRateLimitMs() : -1);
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
    QThreadPool::globalInstance()->waitForDone();
}

bool OathDeviceManager::hasConnectedDevices() const {
    QMutexLocker locker(&m_devicesMutex);  // NOLINT(misc-const-correctness)
    // Return true if ANY device is connected
    const bool anyConnected = !m_devices.empty();
    qCDebug(OathDeviceManagerLog) << "hasConnectedDevices() - connected devices:" << m_devices.size()
             << "returning:" << anyConnected;
    return anyConnected;
}

// ===== Keys that come and go =====

void OathDeviceManager::onCardInserted(const QString &readerName)
{
    if (const auto connecting = m_connecting.find(readerName); connecting != m_connecting.end()) {
        connecting->newCard = true;
        return;
    }
    connectToReader(readerName);
}

void OathDeviceManager::onCardRemoved(const QString &readerName)
{
    if (const auto connecting = m_connecting.find(readerName); connecting != m_connecting.end()) {
        *connecting = {.cardGone = true};
        return;
    }

    QString deviceId;
    {
        const QMutexLocker locker(&m_devicesMutex);
        const auto it = std::ranges::find_if(m_devices, [&readerName](const auto &entry) {
            return entry.second.device->readerName() == readerName;
        });
        if (it == m_devices.end()) {
            return;  // It was not an OATH device
        }
        deviceId = it->first;
    }
    disconnectDevice(deviceId);
}

void OathDeviceManager::onPcscServiceLost()
{
    for (Connecting &connecting : m_connecting) {
        connecting = {.cardGone = true};
    }
    const QStringList deviceIds = getConnectedDeviceIds();
    for (const QString &deviceId : deviceIds) {
        disconnectDevice(deviceId);
    }
}

void OathDeviceManager::connectToReader(const QString &readerName)
{
    qCDebug(OathDeviceManagerLog) << "Connecting to the card in" << readerName;
    m_connecting.insert(readerName, {});
    PcscWorkerPool::instance().submit(readerName, [this, readerName] {
        std::unique_ptr<OathDevice> device = connectToDevice(readerName);
        if (device) {
            device->moveToThread(thread());
        }
        QMetaObject::invokeMethod(this, [this, readerName, device = std::move(device)] mutable {
            onConnected(readerName, std::move(device));
        }, Qt::QueuedConnection);
    }, PcscOperationPriority::Normal);
}

void OathDeviceManager::onConnected(const QString &readerName, std::unique_ptr<OathDevice> device)
{
    const Connecting connecting = m_connecting.take(readerName);
    if (!connecting.cardGone) {
        if (device) {
            addDevice(std::move(device));
        }
    } else if (connecting.newCard) {
        connectToReader(readerName);
    }
}

void OathDeviceManager::addDevice(std::unique_ptr<OathDevice> newDevice)
{
    OathDevice *const device = newDevice.get();
    const QString deviceId = device->deviceId();
    if (m_config) {
        device->setSessionRateLimitMs(m_config->pcscRateLimitMs());
    }

    device->setKeepAlive([this, device] -> std::shared_ptr<void> {
        const QMutexLocker locker(&m_devicesMutex);
        ++findDevice(device)->leases;  // may be retired already
        return std::make_shared<DeviceLease>(this, device);
    });
    connect(device, &OathDevice::credentialCacheFetched,
            this, [this, device, deviceId](const QList<OathCredential> &credentials) {
        // The signal comes from a worker, so the device can be retired by now
        if (getDevice(deviceId) == device) {
            Q_EMIT credentialCacheFetchedForDevice(deviceId, credentials);
        }
    });

    // Connect reconnect signals for card reset handling
    connect(device, &OathDevice::needsReconnect,
            this, [this, device](const QString &id, const QString &readerName, const QByteArray &command) {
        reconnectDeviceAsync(id, device, readerName, command);
    });
    connect(this, &OathDeviceManager::reconnectCompleted,
            device, [device, deviceId](const QString &reconnectedDeviceId, bool success) {
        // Only forward to this device if the reconnect was for this device
        if (reconnectedDeviceId == deviceId) {
            device->onReconnectResult(success);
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

QList<OathCredential> OathDeviceManager::getCredentials()
{
    const QMutexLocker locker(&m_devicesMutex);
    QList<OathCredential> credentials;
    for (const auto &[deviceId, managed] : m_devices) {
        credentials.append(managed.device->credentials());
    }
    return credentials;
}

QStringList OathDeviceManager::getConnectedDeviceIds() const {
    QMutexLocker locker(&m_devicesMutex);  // NOLINT(misc-const-correctness)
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

void OathDeviceManager::releaseDevice(const OathDevice *device)
{
    const QMutexLocker locker(&m_devicesMutex);
    ManagedDevice *const managed = findDevice(device);
    if (managed && --managed->leases == 0 && !m_retiredDevices.empty()) {
        QMetaObject::invokeMethod(this, &OathDeviceManager::destroyRetiredDevices, Qt::QueuedConnection);
    }
}

OathDeviceManager::ManagedDevice *OathDeviceManager::findDevice(const OathDevice *device)
{
    for (auto &[deviceId, managed] : m_devices) {
        if (managed.device.get() == device) {
            return &managed;
        }
    }
    const auto retired = std::ranges::find_if(m_retiredDevices, [device](const ManagedDevice &managed) {
        return managed.device.get() == device;
    });
    return retired != m_retiredDevices.end() ? &*retired : nullptr;
}

OathDevice* OathDeviceManager::getDevice(const QString &deviceId)
{
    QMutexLocker locker(&m_devicesMutex);  // NOLINT(misc-const-correctness)
    const auto it = m_devices.find(deviceId);
    if (it != m_devices.end()) {
        return it->second.device.get();
    }
    return nullptr;
}

OathDevice* OathDeviceManager::getDeviceOrFirst(const QString &deviceId)
{
    if (!deviceId.isEmpty()) {
        // Specific device requested
        return getDevice(deviceId);
    }

    // Get first available device
    const QStringList connectedIds = getConnectedDeviceIds();
    if (connectedIds.isEmpty()) {
        return nullptr;
    }

    return getDevice(connectedIds.first());
}

void OathDeviceManager::removeDeviceFromMemory(const QString &deviceId)
{
    qCDebug(OathDeviceManagerLog) << "removeDeviceFromMemory() called for device:" << deviceId;

    const bool wasConnected = retireDevice(deviceId);

    // CRITICAL: Make a local copy of deviceId before emitting signals
    // The deviceForgotten signal triggers D-Bus object deletion (OathManagerObject::removeDevice())
    // which may invalidate the deviceId reference if it points to the D-Bus object's member variable
    // Using the reference after object deletion would cause use-after-delete (segfault)
    const QString deviceIdCopy = deviceId;  // NOLINT(performance-unnecessary-copy-initialization) - Intentional copy to prevent use-after-delete

    // CRITICAL: ALWAYS emit deviceForgotten signal, even if device wasn't in cache
    // This is necessary because:
    // - D-Bus objects exist for BOTH connected AND disconnected devices
    // - deviceForgotten signal triggers D-Bus object removal via OathManagerObject::removeDevice()
    // - Disconnected devices need D-Bus cleanup too (they're not in cache but still in D-Bus tree)
    Q_EMIT deviceForgotten(deviceIdCopy);
    qCDebug(OathDeviceManagerLog) << "Emitted deviceForgotten signal for" << deviceIdCopy
                                      << (wasConnected ? "(was connected)" : "(was NOT connected)");
}

void OathDeviceManager::reconnectDeviceAsync(const QString &deviceId, const OathDevice *device,
                                             const QString &readerName, const QByteArray &command)
{
    qCDebug(OathDeviceManagerLog) << "reconnectDeviceAsync() called for device" << deviceId
             << "reader:" << readerName << "command length:" << command.length();

    // Set up reconnect function that will be called by the coordinator. It now runs on a
    // PcscWorkerPool worker (TASK-024), so it must hold a DeviceLease for the duration of
    // the blocking reconnect instead of using a raw getDevice() pointer (TASK-021).
    m_reconnectCoordinator->setReconnectFunction(
        [this, deviceId, device](const QString &reader) -> Result<void> {
            const DeviceLease lease = acquireDevice(deviceId);
            if (lease.get() != device) {  // removed, and maybe back as a new one
                qCWarning(OathDeviceManagerLog) << "Device" << deviceId << "no longer exists";
                return Result<void>::error(QStringLiteral("Device no longer exists"));
            }
            return lease->reconnectCardHandle(reader);
        });

    // Start reconnection (coordinator handles timing and signals)
    m_reconnectCoordinator->startReconnect(deviceId, readerName, command);
}

} // namespace Daemon
} // namespace YubiKeyOath
