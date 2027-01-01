/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>

#include <map>
#include <memory>

#include "code_request.h"
#include "oath_error.h"

namespace YubiKeyOath {
namespace Daemon {

/// Carries out what the user wants to do with codes. A new wish for a key replaces the last one, which is still waiting.
class ActionController : public QObject
{
    Q_OBJECT

public:
    /// @param tools has to outlive this object
    explicit ActionController(const ActionTools &tools, QObject *parent = nullptr);

    /// Gets a code from the key to where the user wants it. That can take any length of time; finished() tells the end.
    void start(CodeRequest::Action action, const QString &deviceId, const QString &credentialName);

Q_SIGNALS:
    void finished(CodeRequest::Action action, const QString &deviceId, const QString &credentialName, const OathResult<void> &result);

private:
    void cancel(const QString &deviceId);

    ActionTools m_tools;
    std::map<QString, std::unique_ptr<CodeRequest>> m_requests;  ///< by device ID
};

} // namespace Daemon
} // namespace YubiKeyOath
