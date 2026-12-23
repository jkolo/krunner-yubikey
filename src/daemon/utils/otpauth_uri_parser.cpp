/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "otpauth_uri_parser.h"
#include <QUrl>
#include <QUrlQuery>
#include <QDebug>
#include <KLocalizedString>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;

std::expected<OathCredentialData, QString> OtpauthUriParser::parse(const QString &uri)
{
    // Parse URI
    const QUrl url(uri.trimmed());

    if (!url.isValid()) {
        return std::unexpected(i18n("Invalid URI format"));
    }

    // Check scheme
    if (url.scheme().toLower() != QStringLiteral("otpauth")) {
        return std::unexpected(i18n("URI must start with otpauth://"));
    }

    // Parse type (host in URL)
    const QString type = url.host().toLower();
    if (type != QStringLiteral("totp") && type != QStringLiteral("hotp")) {
        return std::unexpected(i18n("Type must be 'totp' or 'hotp'"));
    }

    // Parse label from path (remove leading /)
    QString label = url.path();
    if (label.startsWith(QLatin1Char('/'))) {
        label = label.mid(1);
    }

    if (label.isEmpty()) {
        return std::unexpected(i18n("Label (account name) is required"));
    }

    // Unlike in the label, a plus stands for a space here, as in web forms. QUrlQuery leaves that to its users.
    const QUrlQuery query(url.query(QUrl::FullyEncoded).replace(QLatin1Char('+'), QStringLiteral("%20")));
    const auto parameter = [&query](const QString &name) { return query.queryItemValue(name, QUrl::FullyDecoded); };

    // Extract secret (required)
    const QString secret = parameter(QStringLiteral("secret"));
    if (secret.isEmpty()) {
        return std::unexpected(i18n("Secret parameter is required"));
    }

    // Build credential data
    OathCredentialData data;
    data.secret = secret;
    data.type = (type == QStringLiteral("totp")) ? OathType::TOTP : OathType::HOTP;

    // Parse label into issuer and account
    // Format: "issuer:account" or just "account". The specification allows spaces before the account.
    const int colonPos = static_cast<int>(label.indexOf(QLatin1Char(':')));
    if (colonPos >= 0) {
        data.issuer = label.left(colonPos);
        data.account = label.mid(colonPos + 1).trimmed();
    } else {
        data.issuer = label;
        data.account = std::move(label);
    }

    // Override issuer if explicitly provided in query
    if (query.hasQueryItem(QStringLiteral("issuer"))) {
        const QString issuerParam = parameter(QStringLiteral("issuer"));
        if (!issuerParam.isEmpty()) {
            data.issuer = issuerParam;
        }
    }

    // Build full name
    data.name = data.issuer.isEmpty() ? data.account
                                      : data.issuer + QStringLiteral(":") + data.account;

    // Parse algorithm (optional, default SHA1)
    if (query.hasQueryItem(QStringLiteral("algorithm"))) {
        const QString algo = parameter(QStringLiteral("algorithm")).toUpper();
        if (algo == QStringLiteral("SHA1")) {
            data.algorithm = OathAlgorithm::SHA1;
        } else if (algo == QStringLiteral("SHA256")) {
            data.algorithm = OathAlgorithm::SHA256;
        } else if (algo == QStringLiteral("SHA512")) {
            data.algorithm = OathAlgorithm::SHA512;
        } else {
            return std::unexpected(i18n("Invalid algorithm (must be SHA1, SHA256, or SHA512)"));
        }
    } else {
        data.algorithm = OathAlgorithm::SHA1; // Default
    }

    // Parse digits (optional, default 6)
    if (query.hasQueryItem(QStringLiteral("digits"))) {
        bool ok = false;
        const int digits = parameter(QStringLiteral("digits")).toInt(&ok);
        if (!ok || digits < 6 || digits > 8) {
            return std::unexpected(i18n("Invalid digits (must be 6, 7, or 8)"));
        }
        data.digits = digits;
    } else {
        data.digits = 6; // Default
    }

    // Parse period for TOTP (optional, default 30)
    if (data.type == OathType::TOTP) {
        if (query.hasQueryItem(QStringLiteral("period"))) {
            bool ok = false;
            const int period = parameter(QStringLiteral("period")).toInt(&ok);
            if (!ok || period <= 0) {
                return std::unexpected(i18n("Invalid period (must be positive integer)"));
            }
            data.period = period;
        } else {
            data.period = 30; // Default
        }
    }

    // Parse counter for HOTP (required)
    if (data.type == OathType::HOTP) {
        if (!query.hasQueryItem(QStringLiteral("counter"))) {
            return std::unexpected(i18n("Counter parameter is required for HOTP"));
        }
        bool ok = false;
        const quint32 counter = parameter(QStringLiteral("counter")).toUInt(&ok);
        if (!ok) {
            return std::unexpected(i18n("Invalid counter value"));
        }
        data.counter = counter;
    }

    // Validate final data
    const QString validationError = data.validate();
    if (!validationError.isEmpty()) {
        return std::unexpected(validationError);
    }

    return data;
}

} // namespace Daemon
} // namespace YubiKeyOath
