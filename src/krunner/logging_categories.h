/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include <QLoggingCategory>

namespace YubiKeyOath {
namespace Runner {

/**
 * @brief Qt Logging Categories for KRunner YubiKey Plugin
 *
 * KRunner-process categories use the pl.jkolo.yubikey.oath.runner.* prefix
 * (the daemon uses pl.jkolo.yubikey.oath.daemon.*). Control via environment:
 *   QT_LOGGING_RULES="pl.jkolo.yubikey.oath.runner.*=true"
 */

// KRunner-process categories (TASK-045: dead daemon-duplicate categories removed)
Q_DECLARE_LOGGING_CATEGORY(OathRunnerLog)
Q_DECLARE_LOGGING_CATEGORY(MatchBuilderLog)
Q_DECLARE_LOGGING_CATEGORY(ActionExecutorLog)

} // namespace Runner
} // namespace YubiKeyOath
