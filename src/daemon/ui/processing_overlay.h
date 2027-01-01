/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <QTimer>
#include <QWidget>

class QLabel;

namespace YubiKeyOath {
namespace Daemon {

/// Covers a window and tells what it is busy with
class ProcessingOverlay : public QWidget
{
    Q_OBJECT

public:
    /// Covers the whole @p parent, but is hidden at first
    explicit ProcessingOverlay(QWidget *parent);

    /// @param message Without dots at its end, because there are moving ones below it
    void show(const QString &message);
    /// Shows another message, if the overlay is visible
    void updateStatus(const QString &message);
    void finish();

private:
    QLabel *const m_status;
    QLabel *const m_dots;
    QTimer m_animation;
};

} // namespace Daemon
} // namespace YubiKeyOath
