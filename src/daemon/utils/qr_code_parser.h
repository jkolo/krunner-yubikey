/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <QImage>
#include <optional>

namespace YubiKeyOath {
namespace Daemon {

/**
 * @brief Parser for QR codes in images
 *
 * Uses ZXing library to decode QR codes from images (in-memory or from files).
 * Supports common image formats: PNG, JPG, BMP, etc.
 */
class QrCodeParser
{
public:
    QrCodeParser() = delete;

    /**
     * @brief Decodes QR code from in-memory image
     * @param image QImage to decode
     * @return Its text, or nothing if there is no readable QR code in the image
     *
     * Preferred method for security-sensitive screenshots (no disk I/O).
     * The decoded string is typically an otpauth:// URI but could be any text.
     * Use OtpauthUriParser to parse the result if it's an OATH URI.
     */
    [[nodiscard]] static std::optional<QString> parse(const QImage &image);
};

} // namespace Daemon
} // namespace YubiKeyOath
