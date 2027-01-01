/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QLoggingCategory>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Qt Logging Categories for YubiKey OATH Daemon
 *
 * Control via environment:
 *   QT_LOGGING_RULES="pl.jkolo.yubikey.oath.daemon.*=true"
 */

// Daemon service
Q_DECLARE_LOGGING_CATEGORY(OathDaemonLog)

// OATH components
Q_DECLARE_LOGGING_CATEGORY(OathDeviceManagerLog)
Q_DECLARE_LOGGING_CATEGORY(YubiKeyOathDeviceLog)

// PC/SC components
Q_DECLARE_LOGGING_CATEGORY(YubiKeyPcscLog)
Q_DECLARE_LOGGING_CATEGORY(CardReaderMonitorLog)

// Storage components
Q_DECLARE_LOGGING_CATEGORY(SecretStorageLog)
Q_DECLARE_LOGGING_CATEGORY(OathDatabaseLog)

// What the user does with codes
Q_DECLARE_LOGGING_CATEGORY(ActionLog)
Q_DECLARE_LOGGING_CATEGORY(TextInputLog)

// Utility components
Q_DECLARE_LOGGING_CATEGORY(ScreenshotCaptureLog)
Q_DECLARE_LOGGING_CATEGORY(QrCodeParserLog)

} // namespace Daemon
} // namespace YubiKeyOath
