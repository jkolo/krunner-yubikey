/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QString>
#include <QList>
#include <QDebug>
#include "oath_credential_data.h"

namespace YubiKeyOath {
namespace Shared {

/**
 * @brief An account on a key, as its list of accounts tells it
 */
struct OathCredential {
    QString originalName;      ///< Full name as stored in the key WITH period if non-standard ([period/]issuer:account)
    QString issuer;            ///< Service issuer
    QString account;           ///< Account/username
    QString code;              ///< Generated TOTP/HOTP code
    qint64 validUntil = 0;     ///< Code validity timestamp
    bool requiresTouch = false; ///< Whether credential requires physical touch
    bool isTotp = true;        ///< Whether this is TOTP (true) or HOTP (false)
    QString deviceId;          ///< Device ID (for multi-device support, not serialized)

    int digits = 6;            ///< Number of digits (6-8)
    int period = 30;           ///< TOTP period in seconds
    OathAlgorithm algorithm = OathAlgorithm::SHA1;   ///< Hash algorithm
    OathType type = OathType::TOTP;                  ///< Credential type
};

// QDebug operator for debug output
inline QDebug operator<<(QDebug debug, const OathCredential &cred) {
    const QDebugStateSaver saver(debug);
    debug.nospace() << "OathCredential(" << cred.originalName << ")";
    return debug;
}

} // namespace Shared
} // namespace YubiKeyOath
