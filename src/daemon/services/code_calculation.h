/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QTimer>

#include "oath_error.h"
#include "types/oath_credential.h"
#include "types/yubikey_value_types.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief A code that a key is calculating
 *
 * Everybody who wants the code of this account in the meantime gets the same object. So the key has to be touched only
 * once, and an account that counts its codes counts only one.
 */
class CodeCalculation : public QObject
{
    Q_OBJECT

public:
    /// @return Whether the key is blinking now
    [[nodiscard]] bool isWaitingForTouch() const { return m_isWaitingForTouch; }

Q_SIGNALS:
    void touchRequired();
    /// Always comes through the event loop, so nobody misses it who has just asked for the code
    void finished(const OathResult<Shared::GenerateCodeResult> &code);

private:
    friend class CredentialService;

    /// The key gets its command now
    void begin(const Shared::OathCredential &credential);
    void waitForTouch();
    void finish(const OathResult<Shared::GenerateCodeResult> &code);

    QTimer m_touchTimer;
    bool m_isWaitingForTouch = false;
};

} // namespace Daemon
} // namespace YubiKeyOath
