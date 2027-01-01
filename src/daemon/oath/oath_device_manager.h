/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

// Qt includes
#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>

// STL includes
#include <functional>
#include <map>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

// Local includes
#include "types/oath_credential.h"
#include "oath_device.h"
#include "../pcsc/card_reader_monitor.h"

namespace YubiKeyOath {
namespace Shared {
    class OathSettings;
}
namespace Daemon {
    class OathDeviceManager;           // Forward declaration (for DeviceLease)

/**
 * @brief RAII lease for an OathDevice borrowed from OathDeviceManager (TASK-021).
 *
 * While a lease is alive the manager will not destroy the underlying OathDevice, even if the key was
 * removed or "Forget"-ten mid-operation. This prevents the use-after-free where a worker thread uses
 * a device that the main thread already destroyed. Move-only; obtain via
 * OathDeviceManager::acquireDevice(), release before the manager is destroyed.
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
 * @brief Manages multiple OATH devices (YubiKey, Nitrokey) for TOTP/HOTP operations
 *
 * Responsibilities:
 * - Device hot-plug detection via CardReaderMonitor
 * - Device connection/disconnection lifecycle
 * - Device access via getDevice(deviceId) and acquireDevice(deviceId)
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
    /**
     * @brief Constructs OathDeviceManager instance
     * @param parent Parent QObject
     */
    explicit OathDeviceManager(QObject *parent = nullptr);

    /**
     * @brief Destructor. Calls cleanup().
     */
    ~OathDeviceManager() override;

    /**
     * @brief Sets the settings that devices need
     * @param config Settings (not owned, must outlive manager)
     *
     * Used for the pause between two commands.
     * Must be called before startMonitoring() for settings to apply.
     */
    void setConfiguration(const Shared::OathSettings *config);

    // Device lifecycle management
    /**
     * @brief Starts to look for keys and to connect to them, also to those that are already there
     *
     * Should be called AFTER D-Bus interface is fully initialized with all database objects.
     */
    void startMonitoring();

    /**
     * @brief Stops to look for keys, disconnects all devices and waits until all workers have finished
     *
     * Workers use the devices, this manager and the services, so call it before any of them is destroyed.
     */
    void cleanup();

    // Device query operations
    /**
     * @brief Gets list of all connected device IDs
     * @return List of device IDs for all currently connected YubiKeys
     */
    QStringList getConnectedDeviceIds() const;

    /**
     * @brief Gets YubiKeyOathDevice instance for specific device
     * @param deviceId Device ID to get
     * @return Pointer to device instance or nullptr if not found/connected
     *
     * Use this method to access device-specific operations.
     */
    OathDevice* getDevice(const QString &deviceId);

    /// @return Whether there may be a key that is not in getConnectedDeviceIds() yet. Without those that did not work at first.
    [[nodiscard]] bool isLookingForKeys() const;

    /**
     * @brief Acquires an RAII lease on a device, safe to use across thread boundaries (TASK-021)
     * @param deviceId Device ID to borrow
     * @return A valid DeviceLease, or an empty lease if the device is absent
     *
     * The device will not be destroyed until the returned lease (and any others) is released.
     * Capture the lease into a worker lambda for the WHOLE operation — not just the lookup — so the
     * device cannot be destroyed while a worker still uses it.
     */
    DeviceLease acquireDevice(const QString &deviceId);

    /**
     * @brief Lets a worker read the accounts of a key again. credentialCacheFetchedForDevice() tells when it is done.
     *
     * Can be called in any thread. Nothing happens if the key was removed, even if it is back already: who connects to it
     * reads its accounts as well.
     */
    void readCredentials(OathDevice &device);

    /**
     * @brief Releases a device lease (called by ~DeviceLease) — internal use
     */
    void releaseDevice(const OathDevice *device);

    /**
     * @brief Drops a key as if nobody had ever seen it
     *
     * Others know keys from the database as well, so deviceForgotten() also comes if the key is not connected.
     */
    void forgetDevice(const QString &deviceId);

    /// Connects to a key that is still in a reader, for example after forgetDevice()
    void connectAgain(const QString &deviceId);

Q_SIGNALS:
    /// The first look at the readers is over, or an attempt to connect to a card. isLookingForKeys() can have changed.
    void lookedForKeys();

    /**
     * @brief Emitted when a YubiKey device is connected
     * @param deviceId Device ID of the connected YubiKey
     */
    void deviceConnected(const QString &deviceId);

    /**
     * @brief Emitted when a YubiKey device is disconnected (physically removed)
     * @param deviceId Device ID of the disconnected YubiKey
     */
    void deviceDisconnected(const QString &deviceId);

    /**
     * @brief Emitted when a YubiKey device is forgotten (removed from config)
     * @param deviceId Device ID of the forgotten YubiKey
     */
    void deviceForgotten(const QString &deviceId);

    /**
     * @brief Emitted when asynchronous credential cache fetching completes for specific device
     * @param deviceId Device ID that was updated
     * @param credentials List of fetched credentials for this device
     */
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
    /// @return see OathDevice::setRateLimitMs()
    [[nodiscard]] int rateLimitMs() const;
    void disconnectDevice(const QString &deviceId);

    /// @return False if there is no such device
    bool retireDevice(const QString &deviceId);
    void destroyRetiredDevices();

    // Member variables
    CardReaderMonitor *m_readerMonitor;
    const Shared::OathSettings *m_config = nullptr;  ///< Not owned
    bool m_isStarting = true;  ///< The monitor has not told yet which cards are there

    std::map<QString, Card> m_cards;  ///< by the name of the reader

    // Use std::unordered_map for unique_ptr support (Qt containers don't support move-only types)
    struct QStringHash {
        std::size_t operator()(const QString &key) const noexcept {
            return qHash(key);
        }
    };
    struct ManagedDevice {
        std::unique_ptr<OathDevice> device;
        int leases = 0;
    };
    std::unordered_map<QString, ManagedDevice, QStringHash> m_devices;  ///< by device ID
    std::vector<ManagedDevice> m_retiredDevices;

    mutable QMutex m_devicesMutex;  ///< Protects m_devices and m_retiredDevices

    /// Finds a device that is connected, retired or leased. The caller must hold m_devicesMutex.
    ManagedDevice &findDevice(const OathDevice *device);
};
} // namespace Daemon
} // namespace YubiKeyOath
