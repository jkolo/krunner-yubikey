/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.ki18n

KeyDialog {
    id: dialog

    title: texts.i18n("Enter Password")
    actionText: texts.i18n("OK")
    actionIcon: "dialog-ok-symbolic"
    canStart: password.text.length > 0
    firstItem: password
    onStarted: key.devices.enterPassword(key.path, password.text)

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    QQC2.Label {
        Layout.fillWidth: true
        text: texts.i18n("The accounts on “%1” are protected with a password. It will be saved in KWallet.", dialog.key.name)
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }

    PasswordInput {
        id: password
        Layout.fillWidth: true
        label: texts.i18n("Password:")
        onAccepted: dialog.start()
    }
}
