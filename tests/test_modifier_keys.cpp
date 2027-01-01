/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include "daemon/input/modifier_keys.h"
#include "mocks/fake_modifier_keys.h"

using namespace YubiKeyOath::Daemon;

class TestModifierKeys : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testLabels()
    {
        FakeModifierKeys keys;
        QCOMPARE(keys.pressedLabels(), QStringList());

        keys.press({Qt::Key_Meta, Qt::Key_AltGr, Qt::Key_Shift, Qt::Key_Alt, Qt::Key_Control});

        QCOMPARE(keys.pressedLabels(), QStringList({"Shift", "Ctrl", "Alt", "AltGr", "Meta"}));
    }

    /// Or else nobody could type with such a desktop
    void testNothingIsPressedIfDesktopDoesNotTell()
    {
        const DesktopModifierKeys keys;
        QCOMPARE(keys.pressed(), QList<Qt::Key>());
    }
};

QTEST_MAIN(TestModifierKeys)
#include "test_modifier_keys.moc"
