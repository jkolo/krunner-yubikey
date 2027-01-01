/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kcmutils as KCM
import org.kde.ki18n
import org.kde.kirigami as Kirigami

RowLayout {
    id: option

    required property var settings
    /// As in oath_settings.kcfg
    required property string setting
    required property string explanation
    property string textForZero
    property alias from: box.from
    property alias to: box.to
    property alias extraEnabledConditions: state.extraEnabledConditions

    spacing: Kirigami.Units.smallSpacing
    Kirigami.FormData.buddyFor: box

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    QQC2.SpinBox {
        id: box

        onValueModified: option.settings[option.setting] = value

        Accessible.name: option.Kirigami.FormData.label
        Accessible.description: option.explanation
        QQC2.ToolTip.text: option.explanation
        QQC2.ToolTip.visible: hovered
        QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

        KCM.SettingStateBinding {
            id: state
            configObject: option.settings
            settingName: option.setting
        }
    }

    // Unlike a binding in the box itself, this one still works after the user has typed a number
    Binding {
        target: box
        property: "value"
        value: option.settings[option.setting]
    }

    QQC2.Label {
        enabled: box.enabled
        text: box.value === 0 && option.textForZero.length > 0 ? option.textForZero : texts.i18nc("unit: seconds", "s")
    }
}
