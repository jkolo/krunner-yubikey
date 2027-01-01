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

    title: texts.i18n("Forget Key?")
    dialogType: Kirigami.PromptDialog.Warning
    actionText: texts.i18n("Forget")
    actionIcon: "edit-delete-remove-symbolic"
    onOpened: standardButton(Kirigami.Dialog.Cancel).forceActiveFocus(Qt.TabFocusReason)
    onStarted: key.devices.forget(key.path)

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    QQC2.Label {
        Layout.fillWidth: true
        text: texts.i18n("This computer forgets the name and the password of “%1” and what accounts it has. The key itself stays as it is.",
                         dialog.key.name)
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }

    QQC2.Label {
        Layout.fillWidth: true
        visible: dialog.key.isConnected
        text: texts.i18n("It is still plugged in, so it will then be in the list again as a new key.")
        textFormat: Text.PlainText
        wrapMode: Text.Wrap
    }
}
