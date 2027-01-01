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

    title: texts.i18n("Rename Key")
    actionText: texts.i18n("Rename")
    actionIcon: "edit-rename-symbolic"
    canStart: name.text.trim().length > 0
    firstItem: name
    onStarted: key.devices.setName(key.path, name.text)

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    QQC2.TextField {
        id: name
        Layout.fillWidth: true
        maximumLength: 64
        Accessible.name: texts.i18n("Name:")
        onAccepted: dialog.start()
        Component.onCompleted: {
            text = dialog.key.name;
            selectAll();
        }
    }
}
