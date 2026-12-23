/*
 * SPDX-FileCopyrightText: 2024 Nitrokey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "nitrokey_oath_device.h"
#include "nitrokey_oath_session.h"
#include "nitrokey_model_detector.h"
#include "oath_protocol.h"
#include "../logging_categories.h"
#include "../pcsc/card_connection.h"

#include <QDebug>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

NitrokeyOathDevice::NitrokeyOathDevice(const QString &deviceId,
                                     std::unique_ptr<CardConnection> card,
                                     bool requiresPassword,
                                     QObject *parent)
    : OathDevice(parent)
{
    // Initialize base class protected members
    m_deviceId = deviceId;
    m_card = std::move(card);
    m_passwordState = requiresPassword ? PasswordState::Known : PasswordState::NotNeeded;

    // Initialize session after all members are set
    m_session = std::make_unique<NitrokeyOathSession>(*m_card);

    qCDebug(YubiKeyOathDeviceLog) << "Created for device" << m_deviceId
             << "reader:" << readerName();

    if (const auto selected = m_session->select()) {
        m_firmwareVersion = selected->version;
    }

    // Get extended device information (model, serial number, form factor)
    // Nitrokey uses SELECT command (0x79 tag) for firmware and serial
    const std::optional<ExtendedDeviceInfo> extInfo = m_session->getExtendedDeviceInfo(readerName());
    if (!extInfo) {
        qCWarning(YubiKeyOathDeviceLog) << "Failed to get extended device info";
        // Fallback to Nitrokey-specific model detection from reader name + firmware
        const Shared::DeviceModel detectedModel = detectNitrokeyModel(readerName(), m_firmwareVersion, 0);
        m_deviceModel = detectedModel;
        qCDebug(YubiKeyOathDeviceLog) << "Using Nitrokey model detection:"
                                       << detectedModel.modelString
                                       << "(" << QString::number(detectedModel.modelCode, 16) << ")";
    } else {
        // Use precise data from SELECT response
        if (extInfo->firmwareVersion.isValid()) {
            m_firmwareVersion = extInfo->firmwareVersion;
        }
        m_serialNumber = extInfo->serialNumber;

        // Detect model with serial number for better variant detection
        const Shared::DeviceModel detectedModel = detectNitrokeyModel(readerName(), m_firmwareVersion, m_serialNumber);
        m_deviceModel = detectedModel;
        m_formFactor = detectedModel.formFactor;

        qCDebug(YubiKeyOathDeviceLog) << "Nitrokey device info:"
                                       << "model=" << detectedModel.modelString
                                       << "(" << QString::number(detectedModel.modelCode, 16) << ")"
                                       << "serial=" << m_serialNumber
                                       << "formFactor=" << m_formFactor;
    }
}

QString NitrokeyOathDevice::readerName() const
{
    return m_card->readerName();
}

} // namespace Daemon
} // namespace YubiKeyOath
