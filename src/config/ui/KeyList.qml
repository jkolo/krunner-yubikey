/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.ki18n
import org.kde.kirigami as Kirigami

/// The keys that the daemon knows, whether they are plugged in or not
ColumnLayout {
    id: list

    required property var devices

    spacing: Kirigami.Units.smallSpacing

    Timer {
        id: focusCheck

        /// The focus moves to what comes after it
        property Item start: list

        function startAt(item: Item) {
            start = item;
            restart();
        }

        interval: Kirigami.Units.shortDuration  // A dialog that disappears with its key gives the focus away in several steps
        onTriggered: {
            const item = list.Window.activeFocusItem;
            for (let parent = item; parent; parent = parent.parent) {
                if (parent === list.QQC2.Overlay.overlay) {
                    return;  // A dialog looks after its own controls
                }
            }
            // Who has no mouse could not go on from a control that is gone or disabled
            if (item && !(item.visible && item.enabled && (item.activeFocusOnTab || item instanceof TextInput))) {
                (start ?? list).nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason);
            }
        }
    }

    KI18nContext {
        id: texts
        translationDomain: "yubikey_oath"
    }

    Kirigami.Heading {
        id: heading

        level: 2
        text: texts.i18n("Security Keys")
    }

    ColumnLayout {
        spacing: list.spacing
        Accessible.role: Accessible.List
        Accessible.name: heading.text

        Repeater {
            id: keys

            model: list.devices
            onItemRemoved: focusCheck.startAt(list)

            KeyDelegate {
                id: key

                devices: list.devices
                onControlsChanged: focusCheck.startAt(key)
                Layout.fillWidth: true
            }
        }
    }

    Kirigami.LoadingPlaceholder {
        visible: !list.devices.isReady && !list.devices.isUnavailable
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.largeSpacing
    }

    Kirigami.PlaceholderMessage {
        visible: keys.count === 0 && list.devices.isReady
        icon.name: "yubikey-oath"
        text: texts.i18n("No keys yet")
        explanation: texts.i18n("Plug in a YubiKey or a Nitrokey.")
        Layout.fillWidth: true
        Layout.margins: Kirigami.Units.largeSpacing
    }
}
