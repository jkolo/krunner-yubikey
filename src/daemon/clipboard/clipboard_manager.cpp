/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "clipboard_manager.h"

#include "logging_categories.h"

#include <KSystemClipboard>

#include <QMimeData>

#include <chrono>

namespace YubiKeyOath {
namespace Daemon {

ClipboardManager::ClipboardManager()
    : m_clipboard(KSystemClipboard::instance())
{
    m_clearTimer.setSingleShot(true);
    connect(&m_clearTimer, &QTimer::timeout, this, &ClipboardManager::clear);
}

void ClipboardManager::copyToClipboard(const QString &text, int clearAfterSeconds)
{
    auto *const data = new QMimeData;
    data->setText(text);
    data->setData(QStringLiteral("x-kde-passwordManagerHint"), QByteArrayLiteral("secret"));  // Klipper then forgets it
    m_clipboard->setMimeData(data, QClipboard::Clipboard);
    m_lastCopiedText = text;

    if (m_clipboard->text(QClipboard::Clipboard) == text) {
        qCDebug(OathDaemonLog) << "ClipboardManager: Copied. Auto-clear:" << clearAfterSeconds << "seconds";
    } else {
        qCWarning(OathDaemonLog) << "ClipboardManager: The clipboard does not contain the text";
    }

    if (clearAfterSeconds > 0) {
        m_clearTimer.start(std::chrono::seconds(clearAfterSeconds));
    } else {
        m_clearTimer.stop();
    }
}

void ClipboardManager::clear()
{
    const bool isStillThere = m_clipboard->text(QClipboard::Clipboard) == m_lastCopiedText;
    if (isStillThere) {
        m_clipboard->clear(QClipboard::Clipboard);
    }
    qCDebug(OathDaemonLog) << "ClipboardManager: Time is up. The text was still there:" << isStillThere;
    m_lastCopiedText.clear();
}

} // namespace Daemon
} // namespace YubiKeyOath
