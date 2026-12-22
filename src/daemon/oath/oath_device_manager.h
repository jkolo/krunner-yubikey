/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

// Qt includes
#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>

// STL includes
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
    class ConfigurationProvider;       // Forward declaration
}
namespace Daemon {
    class DeviceReconnectCoordinator;  // Forward declaration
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
 * - Credential aggregation from multiple devices via getCredentials()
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
     * @brief Sets configuration provider for device settings
     * @param config Configuration provider (not owned, must outlive manager)
     *
     * Used to configure session rate limiting for newly created devices.
     * Must be called before startMonitoring() for settings to apply.
     */
    void setConfiguration(Shared::ConfigurationProvider *config);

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

    /**
     * @brief Checks if any devices are currently connected
     * @return true if at least one device is connected
     */
    bool hasConnectedDevices() const;

    // Credential operations
    /**
     * @brief Gets list of available OATH credentials from all connected devices
     * @return Aggregated list of credentials from all devices
     *
     * This is an aggregation method that collects credentials from all
     * connected devices. For device-specific operations, use getDevice(deviceId).
     */
    virtual QList<OathCredential> getCredentials();



    // Device query operations
    /**
     * @brief Gets list of all connected device IDs
     * @return List of device IDs for all currently connected YubiKeys
     */
    virtual QStringList getConnectedDeviceIds() const;

    /**
     * @brief Gets YubiKeyOathDevice instance for specific device
     * @param deviceId Device ID to get
     * @return Pointer to device instance or nullptr if not found/connected
     *
     * Use this method to access device-specific operations.
     * Virtual to allow mocking in tests.
     */
    virtual OathDevice* getDevice(const QString &deviceId);

    /**
     * @brief Gets device by ID or first available device if ID is empty
     * @param deviceId Device ID to get (empty = use first connected device)
     * @return Pointer to device instance or nullptr if no devices available
     *
     * Convenience method that implements the common pattern:
     * - If deviceId is not empty: returns getDevice(deviceId)
     * - If deviceId is empty: returns first connected device
     * - If no devices connected: returns nullptr
     *
     * This eliminates the repetitive pattern found throughout the codebase.
     * Virtual to allow mocking in tests.
     */
    virtual OathDevice* getDeviceOrFirst(const QString &deviceId);

    /**
     * @brief Acquires an RAII lease on a device, safe to use across thread boundaries (TASK-021)
     * @param deviceId Device ID to borrow
     * @return A valid DeviceLease, or an empty lease if the device is absent
     *
     * The device will not be destroyed until the returned lease (and any others) is released.
     * Capture the lease into a worker lambda for the WHOLE operation — not just the lookup — so the
     * device cannot be destroyed while a worker still uses it.
     * Virtual to allow mocking in tests.
     */
    virtual DeviceLease acquireDevice(const QString &deviceId);

    /**
     * @brief Releases a device lease (called by ~DeviceLease) — internal use
     */
    void releaseDevice(const OathDevice *device);

    /**
     * @brief Removes device from memory (called when device is forgotten)
     * @param deviceId Device ID to remove from memory
     *
     * This method clears the device from m_devices map, effectively
     * forgetting it from the daemon's runtime state. Used when a device
     * is removed from configuration/database via ForgetDevice().
     * If the key stays plugged in, it is connected to again after it was removed and came back.
     */
    virtual void removeDeviceFromMemory(const QString &deviceId);

    /**
     * @brief Asynchronously reconnects to YubiKey after card reset
     * @param deviceId Device ID to reconnect
     * @param device The device that needs it. If another one has taken its place, the reconnect fails.
     * @param readerName PC/SC reader name to reconnect to
     * @param command APDU command to retry after successful reconnect
     *
     * This method handles card reset (SCARD_W_RESET_CARD) by performing:
     * 1. Full disconnect of device (frees card handle)
     * 2. Exponential backoff retry: 100ms, 200ms, 400ms, 800ms, 1600ms, 3000ms
     * 3. Reconnect attempt on each timer tick
     * 4. Emits reconnectCompleted(deviceId, success) when done
     *
     * The exponential backoff allows external apps (like ykman) to release
     * the card before we retry connection.
     */
    void reconnectDeviceAsync(const QString &deviceId, const OathDevice *device,
                              const QString &readerName, const QByteArray &command);

Q_SIGNALS:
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
    void credentialCacheFetchedForDevice(const QString &deviceId, const QList<OathCredential> &credentials);

    /**
     * @brief Emitted when device reconnect starts
     * @param deviceId Device ID that is being reconnected
     *
     * This signal is emitted when reconnectDeviceAsync() begins reconnect attempt.
     * Used by OathService to show reconnect notification.
     */
    void reconnectStarted(const QString &deviceId);

    /**
     * @brief Emitted when device reconnect completes (success or failure)
     * @param deviceId Device ID that was reconnected
     * @param success true if reconnect succeeded, false otherwise
     *
     * This signal is emitted after reconnectDeviceAsync() completes.
     * Used to notify YubiKeyOathDevice::onReconnectResult() which forwards
     * to OathSession to unblock waiting sendApdu().
     */
    void reconnectCompleted(const QString &deviceId, bool success);

private Q_SLOTS:
    void onCardInserted(const QString &readerName);
    void onCardRemoved(const QString &readerName);
    void onPcscServiceLost();

private:
    void connectToReader(const QString &readerName);
    void onConnected(const QString &readerName, std::unique_ptr<OathDevice> device);
    void addDevice(std::unique_ptr<OathDevice> newDevice);
    void disconnectDevice(const QString &deviceId);

    /// @return False if there is no such device
    bool retireDevice(const QString &deviceId);
    void destroyRetiredDevices();

    // Member variables
    CardReaderMonitor *m_readerMonitor;
    Shared::ConfigurationProvider *m_config = nullptr;  ///< Configuration provider (not owned)

    /// What happened to a card while a worker connects to it
    struct Connecting {
        bool cardGone = false;  ///< It was removed, so the result is useless
        bool newCard = false;   ///< Then a card was inserted, maybe the same one
    };
    QHash<QString, Connecting> m_connecting;  ///< by reader name, one worker at most for each reader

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

    /// Protects m_devices and m_retiredDevices. Devices lock it during OATH operations, so none of
    /// these may be called while holding it.
    mutable QMutex m_devicesMutex;

    /// @return Null if the device is unknown. The caller must hold m_devicesMutex.
    ManagedDevice *findDevice(const OathDevice *device);

    // Reconnect coordinator (extracted from inline state management)
    std::unique_ptr<DeviceReconnectCoordinator> m_reconnectCoordinator;
};
} // namespace Daemon
} // namespace YubiKeyOath
