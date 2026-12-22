/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "types/oath_credential.h"
#include "types/oath_credential_data.h"
#include "oath_device.h"
#include "yk_oath_session.h"
#include "common/result.h"
#include "shared/types/device_model.h"

#include <QByteArray>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QString>
#include <memory>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief YubiKey-specific OATH device implementation
 *
 * Single Responsibility: Handles communication with ONE YubiKey OATH application.
 * Each instance manages connection, authentication, and operations for a specific device.
 *
 * YubiKey-specific behavior:
 * - Creates YkOathSession internally (CALCULATE_ALL without fallback)
 * - Serial number via Management/PIV APIs (not in SELECT response)
 * - Touch required status word: 0x6985
 *
 * This class encapsulates all state and operations for a single YubiKey device,
 * following the Single Responsibility Principle. Methods do not require deviceId
 * parameter as the instance itself represents a specific device.
 */
class YubiKeyOathDevice : public OathDevice
{
    Q_OBJECT

public:
    /**
     * @brief Constructs YubiKey OATH device instance
     *
     * @param deviceId Unique device identifier (from SELECT response)
     * @param card Connection to the key
     * @param requiresPassword Whether device requires password (from TAG_CHALLENGE presence in SELECT)
     * @param parent Parent QObject
     */
    YubiKeyOathDevice(const QString &deviceId,
                      std::unique_ptr<CardConnection> card,
                      bool requiresPassword,
                      QObject *parent = nullptr);

    // IOathDevice interface implementation - Device information getters
    /**
     * @brief Gets device ID (unique identifier)
     * @return Device ID as hex string
     */
    QString deviceId() const override { return m_deviceId; }

    /**
     * @brief Gets PC/SC reader name
     * @return Reader name
     */
    QString readerName() const override;

    /**
     * @brief Gets firmware version
     * @return Firmware version from TAG_VERSION (0x79)
     */
    Version firmwareVersion() const override { return m_firmwareVersion; }

    /**
     * @brief Gets device model
     * @return Device model with brand information
     */
    DeviceModel deviceModel() const override { return m_deviceModel; }

    /**
     * @brief Gets device serial number
     * @return Serial number (0 if unavailable)
     */
    quint32 serialNumber() const override { return m_serialNumber; }

    /**
     * @brief Gets password requirement status
     * @return true if device requires password (TAG_CHALLENGE present in SELECT), false otherwise
     */
    bool requiresPassword() const override { return m_requiresPassword; }

    /**
     * @brief Gets device form factor
     * @return Form factor code (0 if unavailable)
     */
    quint8 formFactor() const override { return m_formFactor; }

    /**
     * @brief Gets cached credentials
     * @return List of OATH credentials
     */
    QList<OathCredential> credentials() const override {
        const QMutexLocker locker(&m_credentialsMutex);
        return m_credentials;
    }
};

} // namespace Daemon
} // namespace YubiKeyOath
