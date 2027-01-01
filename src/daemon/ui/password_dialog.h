/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <KPasswordDialog>

#include "oath_error.h"

namespace YubiKeyOath {
namespace Daemon {

/// Asks for the password of a key and stays open until the key has accepted one
class PasswordDialog : public KPasswordDialog
{
    Q_OBJECT

public:
    explicit PasswordDialog(const QString &keyName);

    /// Closes the window, or lets the user try again
    void showResult(const OathResult<void> &result);

Q_SIGNALS:
    /// The user can enter nothing more until showResult()
    void entered(const QString &password);

protected:
    bool checkPassword() override;

private:
    void setChecking(bool isChecking);

    bool m_isChecking = false;
};

} // namespace Daemon
} // namespace YubiKeyOath
