/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "qr_code_parser.h"
#include "../logging_categories.h"
#include <QImage>
#include <ZXing/ReadBarcode.h>

namespace YubiKeyOath {
namespace Daemon {

std::optional<QString> QrCodeParser::parse(const QImage &image)
{
    // Check if image is valid
    if (image.isNull()) {
        return std::nullopt;
    }

    qCDebug(QrCodeParserLog) << "Processing in-memory image"
             << "size:" << image.width() << "x" << image.height()
             << "format:" << image.format();

    // Try with RGB first (better quality)
    const QImage rgbImage = image.convertToFormat(QImage::Format_RGB888);

    // Decode QR code using ZXing-C++
    const ZXing::ImageView zxingImage{
        rgbImage.bits(),
        rgbImage.width(),
        rgbImage.height(),
        ZXing::ImageFormat::RGB,
        static_cast<int>(rgbImage.bytesPerLine())
    };

    ZXing::ReaderOptions options;
    options.setFormats(ZXing::BarcodeFormat::QRCode);
    options.setTryHarder(true);
    options.setTryRotate(true);
    options.setTryInvert(true);

    auto result = ZXing::ReadBarcode(zxingImage, options);

    if (!result.isValid()) {
        qCDebug(QrCodeParserLog) << "Failed with RGB, trying grayscale...";

        // Try again with grayscale
        const QImage grayImage = image.convertToFormat(QImage::Format_Grayscale8);
        const ZXing::ImageView grayZxingImage{
            grayImage.bits(),
            grayImage.width(),
            grayImage.height(),
            ZXing::ImageFormat::Lum,
            static_cast<int>(grayImage.bytesPerLine())
        };

        result = ZXing::ReadBarcode(grayZxingImage, options);

        if (!result.isValid()) {
            return std::nullopt;
        }
    }

    qCDebug(QrCodeParserLog) << "Successfully decoded QR code";
    return QString::fromStdString(result.text());
}

} // namespace Daemon
} // namespace YubiKeyOath
