/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QSemaphore>
#include <QtClassHelperMacros>

#include <atomic>
#include <memory>

#include "virtual_oath_device.h"

/// The user, for whose touch a key waits
class Finger
{
public:
    explicit Finger(VirtualOathDevice &key)
    {
        key.setTouch([state = m_state] {
            state->waiting.release();
            state->answers.acquire();
            return !state->isAway;
        });
    }
    ~Finger() { m_state->answers.release(1000); }  // or else the daemon could not stop
    Q_DISABLE_COPY_MOVE(Finger)

    /// @return How often a key has begun to wait
    [[nodiscard]] int timesAwaited() const { return m_state->waiting.available(); }
    void touch()
    {
        m_state->isAway = false;
        m_state->answers.release();
    }
    /// The key gives up after about 15 seconds
    void stayAway()
    {
        m_state->isAway = true;
        m_state->answers.release();
    }

private:
    struct State {
        QSemaphore waiting;
        QSemaphore answers;
        std::atomic<bool> isAway = false;
    };
    std::shared_ptr<State> m_state = std::make_shared<State>();
};
