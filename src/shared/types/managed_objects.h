/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QDBusObjectPath>
#include <QMap>
#include <QString>
#include <QVariantMap>

// Types of org.freedesktop.DBus.ObjectManager. QtDBus does not find them in a namespace.
using InterfacePropertiesMap = QMap<QString, QVariantMap>;               // a{sa{sv}}
using ManagedObjectMap = QMap<QDBusObjectPath, InterfacePropertiesMap>;  // a{oa{sa{sv}}}
