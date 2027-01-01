/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kcmutils as KCM
import org.kde.ki18n
import org.kde.kirigami as Kirigami

/// Everything from oath_settings.kcfg that is not meant for special cases only
Kirigami.FormLayout {
    id: options

    required property var settings

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    OptionCheckBox {
        settings: options.settings
        setting: "showNotifications"
        Kirigami.FormData.label: texts.i18n("Notifications:")
        text: texts.i18n("Show system notifications")
        explanation: texts.i18n("Display notifications for touch requests and copied codes")
    }

    OptionSeconds {
        settings: options.settings
        setting: "notificationExtraTime"
        from: 0
        to: 30
        Kirigami.FormData.label: texts.i18n("Extra notification time:")
        explanation: texts.i18n("Additional time to keep code notification visible after TOTP code expires")
    }

    OptionCheckBox {
        settings: options.settings
        setting: "showUsername"
        Kirigami.FormData.label: texts.i18n("Show username:")
        text: texts.i18n("Display username in credential names")
        explanation: texts.i18n("Show username in parentheses after issuer name")
    }

    OptionCheckBox {
        settings: options.settings
        setting: "showCode"
        Kirigami.FormData.label: texts.i18n("Show code:")
        text: texts.i18n("Display code if no touch required")
        explanation: texts.i18n("Show TOTP code in search results for credentials that don't require touch")
    }

    OptionCheckBox {
        settings: options.settings
        setting: "showDeviceName"
        Kirigami.FormData.label: texts.i18n("Show device name:")
        text: texts.i18n("Display device name")
        explanation: texts.i18n("Show the name of the device in credential display")
    }

    OptionCheckBox {
        settings: options.settings
        setting: "showDeviceNameOnlyWhenMultiple"
        extraEnabledConditions: options.settings.showDeviceName
        text: texts.i18n("Only when multiple devices connected")
        explanation: texts.i18n("Only show device name when more than one device is connected")
    }

    QQC2.ComboBox {
        id: primaryAction

        Kirigami.FormData.label: texts.i18n("Primary action:")
        model: [texts.i18n("Copy to clipboard"), texts.i18n("Type code")]
        currentIndex: options.settings.primaryAction
        onActivated: options.settings.primaryAction = currentIndex

        Accessible.name: Kirigami.FormData.label
        Accessible.description: explanation
        QQC2.ToolTip.text: explanation
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

        readonly property string explanation: texts.i18n("Default action when pressing Enter on a match")

        KCM.SettingStateBinding {
            configObject: options.settings
            settingName: "primaryAction"
        }
    }

    OptionSeconds {
        settings: options.settings
        setting: "touchTimeout"
        from: 0
        to: 60
        textForZero: texts.i18n("As long as the key waits")
        Kirigami.FormData.label: texts.i18n("Touch timeout:")
        explanation: texts.i18n("Maximum time to wait until you touch the key. With 0, the key decides, usually after 15 seconds.")
    }

    OptionCheckBox {
        settings: options.settings
        setting: "enableCredentialsCache"
        Kirigami.FormData.label: texts.i18n("Credentials cache:")
        text: texts.i18n("Keep data about available codes for searching")
        explanation: texts.i18n("Remember the accounts of a key, so that they can be found while it is not plugged in")
    }

    OptionSeconds {
        settings: options.settings
        setting: "deviceReconnectTimeout"
        extraEnabledConditions: options.settings.enableCredentialsCache
        from: 5
        to: 120
        Kirigami.FormData.label: texts.i18n("Reconnect timeout:")
        explanation: texts.i18n("Maximum time to wait until you plug in the key of the chosen account")
    }
}
