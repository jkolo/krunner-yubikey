/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.ki18n
import org.kde.kirigami as Kirigami

KeyDialog {
    id: dialog

    property bool hadPassword: false  ///< when the dialog was opened

    title: hadPassword ? texts.i18n("Change Password") : texts.i18n("Set Password")
    actionText: removal.checked ? texts.i18n("Remove Password") : title
    actionIcon: removal.checked ? "edit-delete-remove-symbolic" : "dialog-ok-symbolic"
    canStart: (!hadPassword || oldPassword.text.length > 0)
        && (removal.checked || (newPassword.text.length > 0 && newPassword.text === confirmation.text))
    firstItem: hadPassword ? oldPassword : newPassword
    onStarted: key.devices.changePassword(key.path, oldPassword.text, removal.checked ? "" : newPassword.text)
    Component.onCompleted: hadPassword = key.hasPassword

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    QQC2.Label {
        Layout.fillWidth: true
        text: texts.i18n("The password protects the accounts on “%1” in every program. Without it, nobody can use them any more.",
                         dialog.key.name)
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }

    Kirigami.FormLayout {
        Layout.fillWidth: true

        PasswordInput {
            id: oldPassword
            visible: dialog.hadPassword
            label: texts.i18n("Current password:")
            Kirigami.FormData.label: label
            onAccepted: dialog.start()
        }

        QQC2.CheckBox {
            id: removal
            visible: dialog.hadPassword
            text: texts.i18n("Remove password protection")
        }

        PasswordInput {
            id: newPassword
            enabled: !removal.checked
            label: texts.i18n("New password:")
            Kirigami.FormData.label: label
            onAccepted: dialog.start()
        }

        PasswordInput {
            id: confirmation
            enabled: !removal.checked
            label: texts.i18n("Confirm password:")
            Kirigami.FormData.label: label
            onAccepted: dialog.start()
        }
    }

    Kirigami.InlineMessage {
        Layout.fillWidth: true
        visible: !removal.checked && confirmation.text.length > 0 && confirmation.text !== newPassword.text
        type: Kirigami.MessageType.Warning
        text: texts.i18n("Passwords do not match")
    }
}
