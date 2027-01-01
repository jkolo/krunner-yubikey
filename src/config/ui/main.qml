/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import org.kde.kcmutils as KCM
import org.kde.ki18n
import org.kde.kirigami as Kirigami

KCM.SimpleKCM {
    id: root

    readonly property var module: KCM.ConfigModule  // an OathKcm

    implicitWidth: Kirigami.Units.gridUnit * 42
    implicitHeight: Kirigami.Units.gridUnit * 32

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    header: ServiceMessage {
        devices: root.module.devices
    }

    ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        KeyList {
            devices: root.module.devices
            Layout.fillWidth: true
        }

        Kirigami.Heading {
            level: 2
            text: texts.i18n("Options")
        }

        Options {
            settings: root.module.settings
            Layout.fillWidth: true
        }
    }
}
