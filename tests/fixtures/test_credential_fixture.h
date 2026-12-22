/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#pragma once

#include "../../src/shared/types/oath_credential.h"
#include <QString>

using namespace YubiKeyOath::Shared;

/**
 * @brief Creates the accounts that the tests of the services work with
 */
class TestCredentialFixture {
public:
    /// @param name "issuer:account" or only the account
    static OathCredential createTotpCredential(const QString &name)
    {
        OathCredential cred;
        cred.originalName = name;
        cred.type = OathType::TOTP;
        cred.deviceId = QStringLiteral("test-device");
        cred.issuer = name.contains(QLatin1Char(':')) ? name.section(QLatin1Char(':'), 0, 0) : QString();
        cred.account = name.section(QLatin1Char(':'), cred.issuer.isEmpty() ? 0 : 1);
        return cred;
    }

    static OathCredential createTouchCredential(const QString &name)
    {
        OathCredential cred = createTotpCredential(name);
        cred.requiresTouch = true;
        return cred;
    }

    static OathCredential createCredentialForDevice(const QString &deviceId, const QString &name)
    {
        OathCredential cred = createTotpCredential(name);
        cred.deviceId = deviceId;
        return cred;
    }
};
