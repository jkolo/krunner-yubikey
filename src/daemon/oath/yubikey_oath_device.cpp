/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "yubikey_oath_device.h"
#include "yk_oath_session.h"
#include "oath_protocol.h"
#include "../logging_categories.h"
#include "../pcsc/card_connection.h"
#include "shared/types/yubikey_model.h"

#include <QDebug>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

YubiKeyOathDevice::YubiKeyOathDevice(const QString &deviceId,
                                     std::unique_ptr<CardConnection> card,
                                     bool requiresPassword,
                                     QObject *parent)
    : OathDevice(parent)
{
    // Initialize base class protected members
    m_deviceId = deviceId;
    m_card = std::move(card);
    m_requiresPassword = requiresPassword;

    // Initialize session after all members are set
    m_session = std::make_unique<YkOathSession>(*m_card, deviceId);

    qCDebug(YubiKeyOathDeviceLog) << "Created for device" << m_deviceId
             << "reader:" << readerName();

    // Initialize OATH session immediately (following Yubico yubikey-manager pattern)
    // This ensures the session is active and ready for CALCULATE ALL without
    // executing SELECT before every request (major performance optimization)
    QByteArray sessionChallenge;
    const auto selectResult = m_session->selectOathApplication(sessionChallenge, m_firmwareVersion);
    if (selectResult.isError()) {
        qCWarning(YubiKeyOathDeviceLog) << "Failed to initialize OATH session:" << selectResult.error();
        // Continue anyway - session will retry on first operation if needed
    } else {
        qCDebug(YubiKeyOathDeviceLog) << "OATH session initialized successfully, firmware version:" << m_firmwareVersion.toString();
    }

    // Get extended device information (model, serial number, form factor)
    // This uses Management interface for YubiKey 4/5 or OTP GET_SERIAL + reader name for NEO
    const auto extResult = m_session->getExtendedDeviceInfo(readerName());
    if (extResult.isError()) {
        qCWarning(YubiKeyOathDeviceLog) << "Failed to get extended device info:" << extResult.error();
        // Fallback to firmware-based model detection
        const YubiKeyModel detectedModel = detectYubiKeyModel(m_firmwareVersion);
        m_deviceModel = toDeviceModel(detectedModel);
        qCDebug(YubiKeyOathDeviceLog) << "Using fallback model detection:" << m_deviceModel.modelString
                                       << "(" << QString::number(detectedModel, 16) << ")";
    } else {
        // Use precise data from Management/PIV interface
        const ExtendedDeviceInfo &extInfo = extResult.value();
        if (extInfo.firmwareVersion.isValid()) {
            m_firmwareVersion = extInfo.firmwareVersion;
        }
        m_deviceModel = toDeviceModel(extInfo.deviceModel);
        m_serialNumber = extInfo.serialNumber;
        m_formFactor = extInfo.formFactor;

        qCDebug(YubiKeyOathDeviceLog) << "Extended device info:"
                                       << "model=" << m_deviceModel.modelString
                                       << "(" << QString::number(m_deviceModel.modelCode, 16) << ")"
                                       << "serial=" << m_serialNumber
                                       << "formFactor=" << m_formFactor;
    }
}

QString YubiKeyOathDevice::readerName() const
{
    return m_card->readerName();
}

} // namespace Daemon
} // namespace YubiKeyOath
