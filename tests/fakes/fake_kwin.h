/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusContext>
#include <QDBusUnixFileDescriptor>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QSemaphore>
#include <QString>
#include <QVariantMap>

/**
 * @brief Stands in for the screenshot service of KWin, which sends the picture through a pipe after it has answered
 *
 * PrivateSession::offer() calls the slots in another thread than the one of the test.
 */
class FakeKWin : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.kde.KWin.ScreenShot2")

public:
    static inline const QString SERVICE = QStringLiteral("org.kde.KWin");
    static inline const QString PATH = QStringLiteral("/org/kde/KWin/ScreenShot2");

    /// What is on the screen from now on. Without a picture, programs are not allowed to take one.
    void setScreen(const QImage &picture);
    static QImage screenWithQrCode(const QString &text);

    /// While locked, the service does not answer
    QMutex answer;
    /// While locked, only a part of the picture arrives
    QMutex restOfPicture;

public Q_SLOTS:
    // NOLINTNEXTLINE(readability-identifier-naming) - the name is the one of KWin
    QVariantMap CaptureWorkspace(const QVariantMap &options, const QDBusUnixFileDescriptor &pipe);

private:
    QMutex m_mutex;
    QImage m_screen;
};
