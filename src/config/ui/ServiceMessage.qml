/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import org.kde.ki18n
import org.kde.kirigami as Kirigami

/// Tells why the list of keys cannot be used
Kirigami.InlineMessage {
    id: message

    required property var devices

    position: Kirigami.InlineMessage.Position.Header
    visible: devices.isUnavailable || devices.isOutdated
    type: devices.isUnavailable ? Kirigami.MessageType.Error : Kirigami.MessageType.Warning
    text: devices.isUnavailable ? texts.i18n("The background service does not answer, so your keys are missing here.")
                                : texts.i18n("The background service is still the one from before the update. Log in again to change your keys here.")
    actions: Kirigami.Action {
        visible: message.devices.isUnavailable
        icon.name: "view-refresh-symbolic"
        text: texts.i18n("Try Again")
        onTriggered: message.devices.reload()
    }

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }
}
