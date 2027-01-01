/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fake_kwin.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QFile>
#include <QPainter>

#include <csignal>

#include <fcntl.h>

#include <ZXing/CreateBarcode.h>
#include <ZXing/WriteBarcode.h>

void FakeKWin::setScreen(const QImage &picture)
{
    const QMutexLocker locker(&m_mutex);
    m_screen = picture;
}

QImage FakeKWin::screenWithQrCode(const QString &text)
{
    const ZXing::Image code = ZXing::WriteBarcodeToImage(
        ZXing::CreateBarcodeFromText(text.toStdString(), ZXing::BarcodeFormat::QRCode), ZXing::WriterOptions().scale(4));
    QImage screen(1280, 720, QImage::Format_RGBA8888_Premultiplied);
    screen.fill(Qt::darkBlue);
    QPainter(&screen).drawImage(300, 200, QImage(code.data(), code.width(), code.height(), code.rowStride(), QImage::Format_Grayscale8));
    return screen;
}

QVariantMap FakeKWin::CaptureWorkspace(const QVariantMap &, const QDBusUnixFileDescriptor &pipe)
{
    const QImage screen = [this] {
        const QMutexLocker locker(&m_mutex);
        return m_screen;
    }();
    if (screen.isNull()) {
        sendErrorReply(QStringLiteral("org.kde.KWin.ScreenShot2.Error.NoAuthorized"));
        return {};
    }
    setDelayedReply(true);
    const QMutexLocker locker(&answer);
    connection().send(message().createReply(QVariantMap{
        {QStringLiteral("type"), QStringLiteral("raw")},
        {QStringLiteral("format"), uint(screen.format())},
        {QStringLiteral("width"), uint(screen.width())},
        {QStringLiteral("height"), uint(screen.height())},
        {QStringLiteral("stride"), uint(screen.bytesPerLine())},
        {QStringLiteral("scale"), 1.0},
    }));

    std::signal(SIGPIPE, SIG_IGN);                 // the daemon may not want the picture any more
    ::fcntl(pipe.fileDescriptor(), F_SETFL, 0);  // no O_NONBLOCK: wait until the daemon has read enough
    QFile output;
    if (output.open(pipe.fileDescriptor(), QIODevice::WriteOnly | QIODevice::Unbuffered)) {
        constexpr qsizetype PART = 10'000;
        const auto picture = QByteArray::fromRawData(reinterpret_cast<const char *>(screen.constBits()), screen.sizeInBytes());
        output.write(picture.first(PART));
        const QMutexLocker rest(&restOfPicture);
        output.write(picture.sliced(PART));
    }
    return {};
}
