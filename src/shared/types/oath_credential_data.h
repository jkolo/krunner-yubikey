/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "../utils/base32.h"

#include <QString>
#include <QDebug>
#include <KLocalizedString>

#include <expected>

namespace YubiKeyOath {
namespace Shared {

/**
 * @brief OATH algorithm types
 */
enum class OathAlgorithm {
    SHA1 = 0x01,
    SHA256 = 0x02,
    SHA512 = 0x03,
};

/**
 * @brief OATH credential type
 */
enum class OathType {
    HOTP = 0x01,
    TOTP = 0x02,
};

/**
 * @brief Data for adding/updating OATH credential on YubiKey
 *
 * This structure contains all parameters needed for the PUT command
 * to add a new credential to YubiKey OATH application.
 */
struct OathCredentialData {
    QString name = {};              ///< Full credential name (issuer:account)
    QString issuer = {};            ///< Service issuer (e.g., "Google")
    QString account = {};           ///< Account/username (e.g., "user@example.com")
    QString secret = {};            ///< Base32-encoded secret key
    OathType type = OathType::TOTP; ///< TOTP or HOTP
    OathAlgorithm algorithm = OathAlgorithm::SHA1; ///< Hash algorithm
    int digits = 6;                 ///< Number of digits (6-8)
    int period = 30;                ///< TOTP period in seconds (default 30)
    quint32 counter = 0;            ///< HOTP initial counter value
    bool requireTouch = false;      ///< Require physical touch for code generation

    /**
     * @brief Validates credential data
     * @return Error message if invalid, empty string if valid
     */
    QString validate() const {
        if (name.isEmpty()) {
            return i18n("Credential name is required");
        }

        if (secret.isEmpty()) {
            return i18n("Secret is required");
        }

        if (decodeBase32(secret).isEmpty()) {
            return i18n("Secret must be valid Base32 (A-Z, 2-7)");
        }

        if (digits < 6 || digits > 8) {
            return i18n("Digits must be 6, 7, or 8");
        }

        if (type == OathType::TOTP && period <= 0) {
            return i18n("Period must be positive");
        }

        return {}; // Valid
    }

};

// QDebug operator for debug output
inline QDebug operator<<(QDebug debug, const OathCredentialData &data) {
    const QDebugStateSaver saver(debug);
    debug.nospace() << "OathCredentialData("
                    << "name=" << data.name
                    << ", issuer=" << data.issuer
                    << ", account=" << data.account
                    << ", type=" << (data.type == OathType::TOTP ? "TOTP" : "HOTP")
                    << ", algorithm=" << static_cast<int>(data.algorithm)
                    << ", digits=" << data.digits
                    << ", period=" << data.period
                    << ", counter=" << data.counter
                    << ", requireTouch=" << data.requireTouch
                    << ")";
    return debug;
}

/// @param name In upper or lower case
/// @return The algorithm, or a text for the user if there is none of this name
[[nodiscard]] inline std::expected<OathAlgorithm, QString> algorithmFromString(const QString &name)
{
    const QString upper = name.toUpper();
    if (upper == QLatin1StringView("SHA1")) {
        return OathAlgorithm::SHA1;
    }
    if (upper == QLatin1StringView("SHA256")) {
        return OathAlgorithm::SHA256;
    }
    if (upper == QLatin1StringView("SHA512")) {
        return OathAlgorithm::SHA512;
    }
    return std::unexpected(i18n("Invalid algorithm (must be SHA1, SHA256, or SHA512)"));
}

} // namespace Shared
} // namespace YubiKeyOath
