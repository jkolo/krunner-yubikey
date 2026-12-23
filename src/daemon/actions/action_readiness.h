/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "shared/types/device_state.h"

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Decides whether a user action (copy/type) should be deferred until the
 *        device reaches the Ready state, instead of being executed immediately.
 *
 * When a credential is activated while its device is offline or still
 * initializing, generating a code immediately fails silently (the device is not
 * in @c m_devices, or its credential cache is not yet populated). In those
 * states the action should instead be deferred: the daemon arms the reconnect
 * workflow (reconnect notification + wait) and executes the action once the
 * device becomes Ready and authenticated.
 *
 * Callers treat a missing device (offline) as @c DeviceState::Disconnected.
 *
 * @param state Current device state.
 * @return true if the action should wait for the device (Disconnected /
 *         Connecting / Authenticating / FetchingCredentials); false if it should
 *         run now (Ready) or surface an error (Error — waiting would not help,
 *         e.g. wrong password, so the real error must reach the user).
 */
[[nodiscard]] inline bool shouldDeferActionUntilReady(Shared::DeviceState state)
{
    switch (state) {
    case Shared::DeviceState::Ready:
    case Shared::DeviceState::Error:
        // Ready: run now. Error: don't wait — deviceConnectedAndAuthenticated
        // would never fire (e.g. wrong password), so surface the real error.
        return false;
    case Shared::DeviceState::Disconnected:
    case Shared::DeviceState::Connecting:
    case Shared::DeviceState::Authenticating:
    case Shared::DeviceState::FetchingCredentials:
        return true;
    }
    return true; // Unknown state — safe default: defer rather than fail silently.
}

} // namespace Daemon
} // namespace YubiKeyOath
