/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QDBusUnixFileDescriptor>
#include <QImage>
#include <QObject>
#include <QSocketNotifier>
#include <QTimer>
#include <QVariantMap>

#include <memory>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Takes one picture of all screens, which KWin sends through a pipe
 *
 * Nothing waits for KWin. Who destroys this object does not want the picture any more.
 *
 * KWin only allows this to programs whose .desktop file asks for it with X-KDE-DBUS-Restricted-Interfaces.
 */
class ScreenshotCapturer : public QObject
{
    Q_OBJECT

public:
    explicit ScreenshotCapturer(QObject *parent = nullptr);

    /// captured() tells the end
    void capture();

Q_SIGNALS:
    /// @param picture Null if there is none. The log tells the reason.
    void captured(const QImage &picture);

private:
    /// @param description What KWin has answered: size and format of the picture that it is sending now
    void receive(const QVariantMap &description);
    void readPipe();
    void finish(const QImage &picture);

    QDBusUnixFileDescriptor m_pipe;  ///< The end to read from. This class closes it.
    std::unique_ptr<QSocketNotifier> m_moreToRead;
    QTimer m_timeout;

    QVariantMap m_description;
    QByteArray m_pixels;  ///< Has the size of the whole picture from the beginning
    qsizetype m_received = 0;
};

} // namespace Daemon
} // namespace YubiKeyOath
