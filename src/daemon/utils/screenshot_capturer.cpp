/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "screenshot_capturer.h"

#include "../logging_categories.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>

#include <span>
#include <fcntl.h>
#include <unistd.h>

namespace YubiKeyOath {
namespace Daemon {
using namespace std::chrono_literals;

ScreenshotCapturer::ScreenshotCapturer(QObject *parent)
    : QObject(parent)
{
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(30s);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        qCWarning(ScreenshotCaptureLog) << "KWin has not sent the whole picture in time";
        finish({});
    });
}

void ScreenshotCapturer::capture()
{
    std::array<int, 2> ends{};
    if (::pipe2(ends.data(), O_CLOEXEC | O_NONBLOCK) != 0) {
        qCWarning(ScreenshotCaptureLog) << "Could not create a pipe:" << std::strerror(errno);
        finish({});
        return;
    }
    m_pipe.giveFileDescriptor(ends[0]);
    QDBusUnixFileDescriptor output;
    output.giveFileDescriptor(ends[1]);

    QDBusMessage request = QDBusMessage::createMethodCall(QStringLiteral("org.kde.KWin"), QStringLiteral("/org/kde/KWin/ScreenShot2"),
                                                          QStringLiteral("org.kde.KWin.ScreenShot2"), QStringLiteral("CaptureWorkspace"));
    const QVariantMap options{{QStringLiteral("include-cursor"), false}, {QStringLiteral("native-resolution"), true}};
    request << options << QVariant::fromValue(output);

    auto *const answer = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(request), this);
    connect(answer, &QDBusPendingCallWatcher::finished, this, [this, answer] {
        const QDBusPendingReply<QVariantMap> reply = *answer;
        answer->deleteLater();
        if (reply.isError()) {
            qCWarning(ScreenshotCaptureLog) << "KWin takes no picture:" << reply.error();
            finish({});
        } else {
            receive(reply.value());
        }
    });
    m_timeout.start();
}

void ScreenshotCapturer::receive(const QVariantMap &description)
{
    m_description = description;
    const qsizetype size = description.value(QStringLiteral("stride")).toLongLong() * description.value(QStringLiteral("height")).toLongLong();
    if (size <= 0) {
        qCWarning(ScreenshotCaptureLog) << "KWin sends an empty picture:" << description;
        finish({});
        return;
    }
    m_pixels.resizeForOverwrite(size);
    m_moreToRead = std::make_unique<QSocketNotifier>(m_pipe.fileDescriptor(), QSocketNotifier::Read);
    connect(m_moreToRead.get(), &QSocketNotifier::activated, this, &ScreenshotCapturer::readPipe);
}

void ScreenshotCapturer::readPipe()
{
    while (m_received < m_pixels.size()) {
        const std::span<char> rest = std::span(m_pixels).subspan(m_received);
        const ssize_t count = ::read(m_pipe.fileDescriptor(), rest.data(), rest.size());
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
            return;  // the rest comes later
        }
        if (count <= 0) {
            qCWarning(ScreenshotCaptureLog) << "KWin has sent only" << m_received << "of" << m_pixels.size() << "bytes";
            finish({});
            return;
        }
        m_received += count;
    }

    const auto number = [this](const QString &key) { return m_description.value(key).toInt(); };
    const int format = number(QStringLiteral("format"));
    const bool isKnown = format > QImage::Format_Invalid && format < QImage::NImageFormats;
    const QImage picture(reinterpret_cast<const uchar *>(m_pixels.constData()), number(QStringLiteral("width")), number(QStringLiteral("height")),
                         number(QStringLiteral("stride")), isKnown ? static_cast<QImage::Format>(format) : QImage::Format_Invalid);
    if (picture.isNull()) {
        qCWarning(ScreenshotCaptureLog) << "Cannot read a picture like this:" << m_description;
    }
    finish(picture.copy());  // the original only borrows the bytes
}

void ScreenshotCapturer::finish(const QImage &picture)
{
    m_timeout.stop();
    if (m_moreToRead) {
        m_moreToRead->setEnabled(false);
    }
    m_pixels.clear();
    Q_EMIT captured(picture);
}

} // namespace Daemon
} // namespace YubiKeyOath
