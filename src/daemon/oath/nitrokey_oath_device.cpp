/*
 * SPDX-FileCopyrightText: 2024 Nitrokey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "nitrokey_oath_device.h"
#include "nitrokey_oath_session.h"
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

    m_deviceModel = DeviceModel::nitrokey3();
    if (const std::optional<ExtendedDeviceInfo> extInfo = m_session->getExtendedDeviceInfo(readerName())) {
        m_serialNumber = extInfo->serialNumber;
    }
}

QString NitrokeyOathDevice::readerName() const
{
    return m_card->readerName();
}

} // namespace Daemon
} // namespace YubiKeyOath
