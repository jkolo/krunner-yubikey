/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "action_controller.h"

#include <utility>

namespace YubiKeyOath {
namespace Daemon {

ActionController::ActionController(const ActionTools &tools, QObject *parent)
    : QObject(parent)
    , m_tools(tools)
{
}

void ActionController::start(CodeRequest::Action action, const QString &deviceId, const QString &credentialName)
{
    if (const auto last = m_requests.find(deviceId); last != m_requests.end()) {
        last->second->cancel();  // which removes it
    }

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
