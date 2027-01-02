/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

class KSystemClipboard;

namespace YubiKeyOath {
namespace Daemon {

/// Copies codes, which stay out of the history of the clipboard and can disappear by themselves
class ClipboardManager : public QObject
{
    Q_OBJECT

public:
    ClipboardManager();

    /// @param clearAfterSeconds is 0 if the text may stay
    void copyToClipboard(const QString &text, int clearAfterSeconds);

private:
    void clear();

    KSystemClipboard *m_clipboard;
    QTimer m_clearTimer{this};
    QString m_lastCopiedText;
};

} // namespace Daemon
} // namespace YubiKeyOath
