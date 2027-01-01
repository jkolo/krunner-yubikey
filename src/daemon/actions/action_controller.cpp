/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "action_controller.h"

#include "oath/oath_device_manager.h"

#include <utility>

namespace YubiKeyOath {
namespace Daemon {

ActionController::ActionController(const ActionTools &tools, QObject *parent)
    : QObject(parent)
    , m_tools(tools)
{
    connect(m_tools.devices, &OathDeviceManager::deviceForgotten, this, &ActionController::cancel);
}

void ActionController::cancel(const QString &deviceId)
{
    if (const auto request = m_requests.find(deviceId); request != m_requests.end()) {
        request->second->cancel();  // which removes it
    }
}

void ActionController::start(CodeRequest::Action action, const QString &deviceId, const QString &credentialName)
{
    cancel(deviceId);
    auto newRequest = std::make_unique<CodeRequest>(m_tools, action, deviceId, credentialName);
    CodeRequest *const request = newRequest.get();
    m_requests.emplace(deviceId, std::move(newRequest));
    connect(request, &CodeRequest::finished, this, [this, action, deviceId, credentialName](const OathResult<void> &result) {
        m_requests.extract(deviceId).mapped().release()->deleteLater();  // It is still running
        Q_EMIT finished(action, deviceId, credentialName, result);
    });
    request->start();
}

} // namespace Daemon
} // namespace YubiKeyOath
