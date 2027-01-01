/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "modifier_keys.h"

#include <KLazyLocalizedString>

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {

namespace {

const std::array LABELS{
    std::pair(Qt::Key_Shift, kli18nc("a key of the keyboard", "Shift")),
    std::pair(Qt::Key_Control, kli18nc("a key of the keyboard", "Ctrl")),
    std::pair(Qt::Key_Alt, kli18nc("a key of the keyboard", "Alt")),
    std::pair(Qt::Key_AltGr, kli18nc("a key of the keyboard", "AltGr")),
    std::pair(Qt::Key_Meta, kli18nc("a key of the keyboard", "Meta")),
};

} // namespace

QStringList ModifierKeys::pressedLabels() const
{
    const QList<Qt::Key> keys = pressed();
    QStringList labels;
    for (const auto &[key, label] : LABELS) {
        if (keys.contains(key)) {
            labels << label.toString();
        }
    }
    return labels;
}

DesktopModifierKeys::DesktopModifierKeys(QObject *parent)
    : ModifierKeys(parent)
{
    connect(&m_info, &KModifierKeyInfo::keyPressed, this, &ModifierKeys::changed);
}

QList<Qt::Key> DesktopModifierKeys::pressed() const
{
    QList<Qt::Key> keys;
    for (const auto &[key, label] : LABELS) {
        if (m_info.isKeyPressed(key)) {
            keys << key;
        }
    }
    return keys;
}

} // namespace Daemon
} // namespace YubiKeyOath
