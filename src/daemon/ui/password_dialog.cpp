/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "password_dialog.h"

#include "error_text.h"

#include <KLocalizedString>
#include <KPasswordLineEdit>

#include <QDialogButtonBox>
#include <QPushButton>

namespace YubiKeyOath {
namespace Daemon {

PasswordDialog::PasswordDialog(const QString &keyName)
{
    setWindowTitle(i18n("Password required"));
    setPrompt(i18n("<p>Enter the OATH password of '%1'. It will be saved in KWallet.</p>", keyName.toHtmlEscaped()));
}

bool PasswordDialog::checkPassword()
{
    if (!m_isChecking) {  // Somebody can press Enter twice
        setChecking(true);
        Q_EMIT entered(password());
    }
    return false;  // The key needs some time for its answer. Until then, the window stays open.
}

void PasswordDialog::showResult(const OathResult<void> &result)
{
    setChecking(false);
    if (result) {
        done(Accepted);
    } else {
        showErrorMessage(errorText(result.error()), result.error().kind == OathError::Kind::WrongPassword ? PasswordError : UnknownError);
    }
}

void PasswordDialog::setChecking(bool isChecking)
{
    m_isChecking = isChecking;
    buttonBox()->button(QDialogButtonBox::Ok)->setEnabled(!isChecking);
    auto *const field = findChild<KPasswordLineEdit *>();
    field->setEnabled(!isChecking);
    if (!isChecking) {
        field->setFocus();  // It has lost the focus when it was disabled
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
