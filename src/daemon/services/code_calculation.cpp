/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "code_calculation.h"

#include <chrono>
#include <tuple>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

void CodeCalculation::giveUp()
{
    if (--m_interested == 0) {
        std::ignore = tryEnter(Stage::GivenUp);
    }
}

bool CodeCalculation::tryEnter(Stage stage)
{
    Stage expected = Stage::Waiting;
    return m_stage.compare_exchange_strong(expected, stage);
}

void CodeCalculation::begin(const OathCredential &credential)
{
    m_isWaitingForTouch = credential.requiresTouch;
    Q_EMIT begun();
    if (credential.requiresTouch) {
        waitForTouch();
    } else if (credential.type == OathType::HOTP) {
        // A YubiKey does not tell which of these accounts require a touch. It only takes longer to answer then.
        m_touchTimer.setSingleShot(true);
        connect(&m_touchTimer, &QTimer::timeout, this, &CodeCalculation::waitForTouch);
        m_touchTimer.start(500ms);
    }
}

void CodeCalculation::waitForTouch()
{
    m_isWaitingForTouch = true;
    Q_EMIT touchRequired();
}

void CodeCalculation::finish(const OathResult<GenerateCodeResult> &code)
{
    m_touchTimer.stop();
    m_isWaitingForTouch = false;
    Q_EMIT finished(code);
}

} // namespace Daemon
} // namespace YubiKeyOath
