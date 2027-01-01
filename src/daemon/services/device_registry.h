/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QList>
#include <QObject>
#include <QString>

#include <optional>

#include "shared/types/yubikey_value_types.h"
#include "storage/oath_database.h"

namespace YubiKeyOath {
namespace Daemon {

class OathDevice;
class OathDeviceManager;
class PasswordService;

/**
 * @brief All keys that the daemon knows, whether they are plugged in or not
 *
 * Every key gets a record in the database when it is plugged in for the first time. The record changes when the key comes or
 * goes, and when the user wants that, but not because somebody asks for it.
 */
class DeviceRegistry : public QObject
{
    Q_OBJECT

public:
    /// The others have to outlive this object
    DeviceRegistry(OathDeviceManager &manager, OathDatabase &database, PasswordService &passwords);

    [[nodiscard]] QList<Shared::DeviceInfo> devices() const;
    /// @return What is known of this key, even if that is nothing but a name made from its ID
    [[nodiscard]] Shared::DeviceInfo device(const QString &deviceId) const;

    /// @return False if the name is empty or longer than 64 characters, or if it could not be stored
    bool rename(const QString &deviceId, const QString &name);

    /// Deletes everything that is known of a key. If it is plugged in, it comes back like one that was never seen before.
    void forget(const QString &deviceId);

Q_SIGNALS:
    /// A key was plugged in, and device() tells already what is known of it now
    void deviceConnected(const QString &deviceId);
    void deviceDisconnected(const QString &deviceId);
    /// Also for a key that was not plugged in
    void deviceForgotten(const QString &deviceId);

private:
    using Record = OathDatabase::DeviceRecord;

    void onDeviceConnected(const QString &deviceId);
    void onDeviceDisconnected(const QString &deviceId);
    void onPasswordStateChanged(const QString &deviceId);

    /// Stores what a connected key tells about itself, and gives it a better name if the user has not chosen one
    void updateRecord(const OathDevice &device);

    /// Version 2.6.0 took a key for another one after a reset. This only keeps the ID that was added last, because an old
    /// one never comes back.
    void forgetOldIds();
    /**
     * @brief Forgets the IDs that a key had before its OATH application was reset
     *
     * A reset gives the key a new ID, and deletes its accounts and its password. The key keeps the name that the
     * user has given it, and its serial number, by which it can be recognized.
     *
     * @param deviceId The ID that the key has now
     */
    void forgetOldIds(const QString &deviceId);

    [[nodiscard]] Shared::DeviceInfo describe(const QString &deviceId, const std::optional<Record> &record) const;
    /// @return For example "YubiKey 5C NFC - 12345678". Without a serial number, the second key of a model gets a " 2".
    [[nodiscard]] QString defaultName(const QString &deviceId, const Shared::DeviceModel &model, quint32 serialNumber) const;

    OathDeviceManager &m_manager;
    OathDatabase &m_database;
    PasswordService &m_passwords;
};

} // namespace Daemon
} // namespace YubiKeyOath
