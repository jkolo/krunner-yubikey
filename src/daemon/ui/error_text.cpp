/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "error_text.h"
#include "../oath_error.h"

#include <KLocalizedString>

namespace YubiKeyOath {
namespace Daemon {

QString errorText(const OathError &error)
{
    const QString code = QStringLiteral("%1").arg(error.code, 4, 16, QLatin1Char('0'));
    switch (error.kind) {
    case OathError::Kind::CardGone:
        return i18n("Device not found");
    case OathError::Kind::CardBusy:
        return i18n("Another application is using the device");
    case OathError::Kind::NotReady:
        return i18n("The device is not ready yet. Try again in a moment.");
    case OathError::Kind::PasswordRequired:
        return i18n("Enter the password of the device first");
    case OathError::Kind::WrongPassword:
        return i18n("Wrong password");
    case OathError::Kind::PasswordNotSaved:
        return i18n("The device has accepted the password, but it could not be saved in KWallet");
    case OathError::Kind::TouchTimeout:
        return i18n("The device was not touched in time");
    case OathError::Kind::NoSuchCredential:
        return i18n("Credential not found on the device");
    case OathError::Kind::AlreadyExists:
        return i18n("Credential with this name already exists on the device");
    case OathError::Kind::NameConflict:
        return i18n("This device would overwrite another credential whose name begins in the same way. Choose a different name.");
    case OathError::Kind::KeyFull:
        return i18n("No space left on the device");
    case OathError::Kind::NotSupported:
        return i18n("The device does not support this");
    case OathError::Kind::InvalidData:
        return i18n("The device does not accept this credential");
    case OathError::Kind::Cancelled:
        return i18n("Cancelled");
    case OathError::Kind::Protocol:
        return error.code == 0 ? i18n("Unexpected answer from the device")
                               : i18n("Unexpected answer from the device (0x%1)", code);
    case OathError::Kind::Pcsc:
        return i18n("Could not access the device (PC/SC error 0x%1)", code);
    }
    Q_UNREACHABLE_RETURN(QString());
}

} // namespace Daemon
} // namespace YubiKeyOath
