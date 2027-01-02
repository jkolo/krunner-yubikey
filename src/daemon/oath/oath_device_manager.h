/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>

#include <functional>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

#include "types/oath_credential.h"
#include "oath_device.h"
#include "../pcsc/card_reader_monitor.h"

namespace YubiKeyOath {
namespace Shared {
    class OathSettings;
}
namespace Daemon {
    class OathDeviceManager;

/**
 * @brief Keeps an OathDevice alive while a worker uses it, even if the key is removed or forgotten in the meantime
 *
 * It comes from OathDeviceManager::acquireDevice() and has to be gone before the manager is.
 */
class DeviceLease {
public:
    DeviceLease() = default;
    DeviceLease(OathDeviceManager *manager, OathDevice *device)
        : m_manager(manager), m_device(device) {}
    ~DeviceLease();

    DeviceLease(const DeviceLease &) = delete;
    DeviceLease &operator=(const DeviceLease &) = delete;

    DeviceLease(DeviceLease &&other) noexcept
        : m_manager(std::exchange(other.m_manager, nullptr)), m_device(std::exchange(other.m_device, nullptr)) {}
    DeviceLease &operator=(DeviceLease &&other) noexcept;

    [[nodiscard]] OathDevice *operator->() const { return m_device; }
    [[nodiscard]] OathDevice *get() const { return m_device; }
    [[nodiscard]] explicit operator bool() const { return m_device != nullptr; }

private:
    void release();

    OathDeviceManager *m_manager = nullptr;
    OathDevice *m_device = nullptr;
};

/**
 * @brief The keys in the readers: connects to them, tries again if that fails, and notices when they are gone
 *
 * Threads: The manager lives in the main thread, and only that thread changes the set of devices. It
 * never talks to a card, because that can take long. Keys are connected to by PcscWorkerPool.
 *
 * Lifetime of devices: A key that comes back gets a new OathDevice, also if the old one is still in
 * use. The old one is retired: it can't be found any more, sends no signals, and is destroyed when
 * its last lease is released. In the main thread, the pointer from getDevice() stays valid until the
 * caller returns to an event loop or runs one. Everything else needs a lease from acquireDevice().
 */
class OathDeviceManager : public QObject
{
    Q_OBJECT

public:
    /// @param settings tell how long to pause between two commands. They have to outlive this object.
    explicit OathDeviceManager(const Shared::OathSettings &settings);

    /// Calls cleanup()
    ~OathDeviceManager() override;

    /**
     * @brief Starts to look for keys and to connect to them, also to those that are already there
     *
     * To be called when everybody who wants to know about keys is connected to the signals.
     */
    void startMonitoring();

    /**
     * @brief Stops to look for keys, disconnects all devices and waits until all workers have finished
     *
     * Workers use the devices, this manager and the services, so call it before any of them is destroyed.
     */
    void cleanup();

    QStringList getConnectedDeviceIds() const;

    /// @return nullptr if it is not connected
    OathDevice* getDevice(const QString &deviceId);

    /// @return Whether there may be a key that is not in getConnectedDeviceIds() yet. Without those that did not work at first.
    [[nodiscard]] bool isLookingForKeys() const;

    /**
     * @return An empty lease if the device is not connected
     *
     * A worker has to keep the lease for the whole operation, and not only until it has found the device.
     */
    DeviceLease acquireDevice(const QString &deviceId);

    /**
     * @brief Lets a worker read the accounts of a key again. credentialCacheFetchedForDevice() tells when it is done.
     *
     * Can be called in any thread. Nothing happens if the key was removed, even if it is back already: who connects to it
     * reads its accounts as well.
     */
    void readCredentials(OathDevice &device);

    /// Only for DeviceLease
    void releaseDevice(const OathDevice *device);

    /// Drops a key as if nobody had ever seen it. DeviceRegistry::deviceForgotten() tells the others.
    void forgetDevice(const QString &deviceId);

    /// The same for the old ID of a key that was reset. The key can still be in the reader in which it had that ID.
    void forgetOldId(const QString &oldId, const QString &newId);

    /// Connects to a key that is still in a reader, for example after forgetDevice()
    void connectAgain(const QString &deviceId);

Q_SIGNALS:
    /// The first look at the readers is over, or an attempt to connect to a card. isLookingForKeys() can have changed.
    void lookedForKeys();

    void deviceConnected(const QString &deviceId);

    /// The key is not in any reader any more
    void deviceDisconnected(const QString &deviceId);

    /// readCredentials() is over
    void credentialCacheFetchedForDevice(const QString &deviceId, const OathResult<QList<OathCredential>> &credentials);

    /// OathDevice::requiresPassword() or OathDevice::hasValidPassword() has changed
    void passwordStateChanged(const QString &deviceId);

private Q_SLOTS:
    void onCardInserted(const QString &readerName);
    void onCardRemoved(const QString &readerName);
    void onPcscServiceLost();

private:
    /// A card in a reader. One key can be in two: in a USB port and on an NFC reader. Then the latest one is used.
    struct Card {
        QString deviceId;  ///< Empty if it is not a key, or if nobody knows yet
        bool isConnecting = false;  ///< A worker connects to it. There is never more than one for each reader.
        bool isGone = false;        ///< It was removed in the meantime, so the result is useless
        bool isReplaced = false;    ///< Then a card was inserted, maybe the same one
        int failures = 0;           ///< How often it has not worked in a row
        std::unique_ptr<QObject> pause;  ///< Exists until the next attempt
    };

    void connectToReader(const QString &readerName);
    void onConnected(const QString &readerName, OathResult<std::unique_ptr<OathDevice>> device);
    void addDevice(std::unique_ptr<OathDevice> newDevice);
    void onCredentialsRead(OathDevice &device, const OathResult<QList<OathCredential>> &credentials);
    /// Waits longer each time
    void tryAgainLater(Card &card, std::function<void()> attempt);
    /// For readers that make mistakes at full speed
    void applyRateLimit();
    void disconnectDevice(const QString &deviceId);

    /// @return False if there is no such device
    bool retireDevice(const QString &deviceId);
    void destroyRetiredDevices();

    CardReaderMonitor *m_readerMonitor;
    const Shared::OathSettings &m_settings;
    bool m_isStarting = true;  ///< The monitor has not told yet which cards are there

    std::map<QString, Card> m_cards;  ///< by the name of the reader

    struct ManagedDevice {
        std::unique_ptr<OathDevice> device;
        int leases = 0;
    };
    std::unordered_map<QString, ManagedDevice> m_devices;  ///< by device ID. A QHash cannot hold a unique_ptr.
    std::vector<ManagedDevice> m_retiredDevices;

    mutable QMutex m_devicesMutex;  ///< Protects m_devices and m_retiredDevices

    /// Finds a device that is connected, retired or leased. The caller must hold m_devicesMutex.
    ManagedDevice &findDevice(const OathDevice *device);
};
} // namespace Daemon
} // namespace YubiKeyOath
