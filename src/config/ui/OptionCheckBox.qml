/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import QtQuick.Controls as QQC2
import org.kde.kcmutils as KCM
import org.kde.kirigami as Kirigami

QQC2.CheckBox {
    id: box

    required property var settings
    /// As in oath_settings.kcfg
    required property string setting
    required property string explanation
    property alias extraEnabledConditions: state.extraEnabledConditions

    checked: settings[setting]
    onToggled: settings[setting] = checked

    Accessible.description: explanation
    QQC2.ToolTip.text: explanation
    QQC2.ToolTip.visible: hovered
    QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

    KCM.SettingStateBinding {
        id: state
        configObject: box.settings
        settingName: box.setting
    }
}
