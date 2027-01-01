/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "fake_window_system.h"

#include <KWindowSystem>

#include <QWindow>

#include <utility>

namespace {

QString currentToken;
QList<FakeWindowSystem::Activation> allActivations;

} // namespace

QList<FakeWindowSystem::Activation> FakeWindowSystem::activations()
{
    return allActivations;
}

void FakeWindowSystem::clear()
{
    allActivations.clear();
}

void KWindowSystem::setCurrentXdgActivationToken(const QString &token)
{
    currentToken = token;
}

void KWindowSystem::activateWindow(QWindow *window, long)
{
    allActivations << FakeWindowSystem::Activation{.window = window->title(), .token = std::exchange(currentToken, {})};
}
