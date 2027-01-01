/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QTimer>

#include <atomic>

#include "oath_error.h"
#include "types/oath_credential.h"
#include "types/yubikey_value_types.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief A code that a key is calculating
 *
 * Everybody who wants the code of this account in the meantime gets the same object. So the key has to be touched only
 * once, and an account that counts its codes counts only one. Use it in the main thread.
 */
class CodeCalculation : public QObject
{
    Q_OBJECT

public:
    /// @return Whether the key is blinking now. That can also be for another account, which is before this one.
    [[nodiscard]] bool isWaitingForTouch() const { return m_isWaitingForTouch; }

    /// To be called by who has asked for the code and does not want it any more. Without anybody who wants it, the key
    /// does not calculate it, unless it has already begun.
    void giveUp();

Q_SIGNALS:
    /// The key gets its command now. Until then it was busy with something else.
    void begun();
    void touchRequired();
    /// Always comes through the event loop, so nobody misses it who has just asked for the code
    void finished(const OathResult<Shared::GenerateCodeResult> &code);

private:
    friend class CredentialService;

    enum class Stage : quint8 { Waiting, Begun, GivenUp };

    /// Can be called in every thread
    /// @return Whether it was still waiting. Otherwise somebody was faster, and nothing changes.
    [[nodiscard]] bool tryEnter(Stage stage);

    /// The key gets its command now
    void begin(const Shared::OathCredential &credential);
    void waitForTouch();
    void finish(const OathResult<Shared::GenerateCodeResult> &code);

    QTimer m_touchTimer;
    std::atomic<Stage> m_stage = Stage::Waiting;
    int m_interested = 0;  ///< How many want to have the code
    bool m_isWaitingForTouch = false;
    bool m_isCurrent = true;  ///< Others can get the same code later
};

} // namespace Daemon
} // namespace YubiKeyOath
