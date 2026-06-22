/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "logging_categories.h"

namespace YubiKeyOath {
namespace Runner {

// KRunner-process categories use the pl.jkolo.yubikey.oath.runner.* prefix, distinct
// from the daemon's pl.jkolo.yubikey.oath.daemon.* (TASK-045). The orchestration and
// infrastructure categories previously declared here (NotificationOrchestrator, Touch,
// TextInput, DBusNotification) were dead duplicates of the daemon's after that code
// moved into the daemon — removed.
Q_LOGGING_CATEGORY(OathRunnerLog, "pl.jkolo.yubikey.oath.runner.main", QtWarningMsg)
Q_LOGGING_CATEGORY(MatchBuilderLog, "pl.jkolo.yubikey.oath.runner.match", QtWarningMsg)
Q_LOGGING_CATEGORY(ActionExecutorLog, "pl.jkolo.yubikey.oath.runner.action", QtWarningMsg)

} // namespace Runner
} // namespace YubiKeyOath
