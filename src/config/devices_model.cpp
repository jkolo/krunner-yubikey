/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "devices_model.h"

#include "shared/types/device_state.h"

#include <KFormat>
#include <KLocalizedString>

#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QDateTime>
#include <QLocale>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <utility>

using namespace std::chrono_literals;
using YubiKeyOath::Shared::DeviceState;

namespace YubiKeyOath {
namespace Config {

namespace {

const QString SERVICE = QStringLiteral("pl.jkolo.yubikey.oath.daemon");
const QString MANAGER_PATH = QStringLiteral("/pl/jkolo/yubikey/oath");
const QString MANAGER = QStringLiteral("pl.jkolo.yubikey.oath.Manager");
const QString DEVICE = QStringLiteral("pl.jkolo.yubikey.oath.Device");
const QString DEVICE_SESSION = QStringLiteral("pl.jkolo.yubikey.oath.DeviceSession");
const QString OBJECT_MANAGER = QStringLiteral("org.freedesktop.DBus.ObjectManager");
const QString PROPERTIES = QStringLiteral("org.freedesktop.DBus.Properties");
const QString ERROR_PREFIX = QStringLiteral("pl.jkolo.yubikey.oath.Error.");

/// Manager.ApiVersion since which the daemon has everything that this window needs
constexpr uint NEEDED_API_VERSION = 1;

/// KWallet can ask the user for a password, and another program can use the key
constexpr int NO_TIMEOUT = std::numeric_limits<int>::max();

QDBusMessage call(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments = {})
{
    QDBusMessage message = QDBusMessage::createMethodCall(SERVICE, path, interface, method);
    message.setArguments(arguments);
    return message;
}

DeviceState stateOf(const QVariantMap &key)
{
    return static_cast<DeviceState>(key.value(QStringLiteral("State")).toUInt());
}

bool hasPassword(const QVariantMap &key)
{
    return key.value(QStringLiteral("RequiresPassword")).toBool();
}

bool needsPassword(const QVariantMap &key)
{
    return stateOf(key) == DeviceState::Ready && hasPassword(key) && !key.value(QStringLiteral("HasValidPassword")).toBool();
}

QString statusOf(const QVariantMap &key)
{
    switch (stateOf(key)) {
    case DeviceState::Disconnected: {
        const qint64 lastSeen = key.value(QStringLiteral("LastSeen")).toLongLong();
        return lastSeen == 0 ? i18n("Disconnected")
                             : i18n("Last seen: %1", KFormat().formatRelativeDateTime(QDateTime::fromMSecsSinceEpoch(lastSeen),
                                                                                      QLocale::ShortFormat));
    }
    case DeviceState::Connecting:
    case DeviceState::Authenticating:
    case DeviceState::FetchingCredentials:
        return i18n("Connecting…");
    case DeviceState::Ready:
        if (!hasPassword(key)) {
            return i18n("Connected");
        }
        return needsPassword(key) ? i18n("Password required") : i18n("Authorized");
    case DeviceState::Error:
        break;
    }
    const QString message = key.value(QStringLiteral("StateMessage")).toString();
    return message.isEmpty() ? i18n("Could not connect to the device") : message;
}

} // namespace

DevicesModel::DevicesModel(QDBusConnection connection, QObject *parent)
    : QAbstractListModel(parent)
    , m_connection(std::move(connection))
{
    qDBusRegisterMetaType<InterfacePropertiesMap>();
    qDBusRegisterMetaType<ManagedObjectMap>();

    // Before the first question, so that no change gets lost
    m_connection.connect(SERVICE, MANAGER_PATH, OBJECT_MANAGER, QStringLiteral("InterfacesAdded"),
                         this, SLOT(onInterfacesAdded(QDBusObjectPath,InterfacePropertiesMap)));
    m_connection.connect(SERVICE, MANAGER_PATH, OBJECT_MANAGER, QStringLiteral("InterfacesRemoved"),
                         this, SLOT(onInterfacesRemoved(QDBusObjectPath)));
    m_connection.connect(SERVICE, QString(), PROPERTIES, QStringLiteral("PropertiesChanged"),
                         this, SLOT(onPropertiesChanged(QString,QVariantMap,QStringList,QDBusMessage)));
    const auto *const watcher = new QDBusServiceWatcher(SERVICE, m_connection, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &newOwner) { onOwnerChanged(newOwner); });

    m_minute.callOnTimeout(this, [this] {
        for (const Key &key : std::as_const(m_keys)) {
            emitChanged(key);
        }
    });
    m_minute.start(1min);

    reload();
}

bool DevicesModel::isOutdated() const
{
    return m_state == State::Ready && m_apiVersion < NEEDED_API_VERSION;
}

int DevicesModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_keys.size());
}

QVariant DevicesModel::data(const QModelIndex &index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid)) {
        return {};
    }
    const Key &key = m_keys.at(index.row());
    const QVariantMap &properties = key.properties;
    switch (role) {
    case PathRole:
        return key.path;
    case Qt::DisplayRole:
    case NameRole:
        return properties.value(QStringLiteral("Name"));
    case IconNameRole:
        return properties.value(QStringLiteral("IconName"), QStringLiteral("yubikey-oath"));
    case StatusRole:
        return statusOf(properties);
    case IsConnectedRole:
        return stateOf(properties) != DeviceState::Disconnected;
    case NeedsPasswordRole:
        return needsPassword(properties);
    case HasPasswordRole:
        return hasPassword(properties);
    case CanChangePasswordRole:
        return stateOf(properties) == DeviceState::Ready && (hasPassword(properties) || properties.value(QStringLiteral("SupportsPassword")).toBool());
    case IsBusyRole:
        return key.isBusy;
    case ProblemRole:
        return key.problem;
    case IsWarningRole:
        return key.isWarning;
    default:
        return {};
    }
}

QHash<int, QByteArray> DevicesModel::roleNames() const
{
    return {
        {PathRole, "path"},
        {NameRole, "name"},
        {IconNameRole, "iconName"},
        {StatusRole, "status"},
        {IsConnectedRole, "isConnected"},
        {NeedsPasswordRole, "needsPassword"},
        {HasPasswordRole, "hasPassword"},
        {CanChangePasswordRole, "canChangePassword"},
        {IsBusyRole, "isBusy"},
        {ProblemRole, "problem"},
        {IsWarningRole, "isWarning"},
    };
}

void DevicesModel::reload()
{
    setState(State::Loading);
    m_connection.callWithCallback(call(MANAGER_PATH, PROPERTIES, QStringLiteral("GetAll"), {MANAGER}),
                                  this, SLOT(onManagerProperties(QVariantMap)), SLOT(onNoManagerProperties(QDBusError)), NO_TIMEOUT);
    m_connection.callWithCallback(call(MANAGER_PATH, OBJECT_MANAGER, QStringLiteral("GetManagedObjects")),
                                  this, SLOT(onObjects(ManagedObjectMap)), SLOT(onNoAnswer(QDBusError)), NO_TIMEOUT);
}

void DevicesModel::setName(const QString &path, const QString &name)
{
    const QString newName = name.trimmed();
    const auto check = [newName](Key &key) {
        if (key.properties.value(QStringLiteral("Name")) != newName) {
            key.problem = i18n("The name could not be changed");
        }
    };
    run(path, PROPERTIES, QStringLiteral("Set"),
        {DEVICE, QStringLiteral("Name"), QVariant::fromValue(QDBusVariant(newName))}, check);
}

void DevicesModel::forget(const QString &path)
{
    run(path, DEVICE, QStringLiteral("Forget"), {});
}

void DevicesModel::enterPassword(const QString &path, const QString &password)
{
    run(path, DEVICE_SESSION, QStringLiteral("SavePassword"), {password});
}

void DevicesModel::changePassword(const QString &path, const QString &oldPassword, const QString &newPassword)
{
    run(path, DEVICE, QStringLiteral("ChangePassword"), {oldPassword, newPassword});
}

void DevicesModel::dismissProblem(const QString &path)
{
    if (Key *const key = find(path)) {
        key->problem.clear();
        key->isWarning = false;
        emitChanged(*key);
    }
}

void DevicesModel::run(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments,
                       const std::function<void(Key &)> &check)
{
    Key *const key = find(path);
    if (!key || key->isBusy || isOutdated()) {
        return;
    }
    key->isBusy = true;
    dismissProblem(path);

    const auto *const reply = new QDBusPendingCallWatcher(m_connection.asyncCall(call(path, interface, method, arguments), NO_TIMEOUT), this);
    connect(reply, &QDBusPendingCallWatcher::finished, this, [this, path, check](QDBusPendingCallWatcher *answer) {
        answer->deleteLater();
        Key *const changed = find(path);
        if (!changed) {
            return;
        }
        changed->isBusy = false;
        if (const QDBusError error = answer->error(); error.isValid()) {
            changed->problem = error.name().startsWith(ERROR_PREFIX)
                ? error.message() : i18n("The background service reports a problem: %1", error.message());
            changed->isWarning = error.name() == ERROR_PREFIX + QStringLiteral("PasswordNotSaved");
        } else if (check) {
            check(*changed);
        }
        emitChanged(*changed);
        Q_EMIT finished(path, changed->problem.isEmpty() || changed->isWarning);
    });
}

void DevicesModel::onManagerProperties(const QVariantMap &properties)
{
    m_apiVersion = properties.value(QStringLiteral("ApiVersion")).toUInt();
}

void DevicesModel::onNoManagerProperties(const QDBusError & /*error*/)
{
    m_apiVersion = 0;
}

void DevicesModel::onObjects(const ManagedObjectMap &objects)
{
    QList<Key> keys;
    for (const auto &[path, interfaces] : objects.asKeyValueRange()) {
        if (interfaces.contains(DEVICE)) {
            keys.append(keyOf(path, interfaces));
        }
    }
    setKeys(keys);
    setState(State::Ready);
}

void DevicesModel::onNoAnswer(const QDBusError & /*error*/)
{
    setKeys({});
    setState(State::Unavailable);
}

void DevicesModel::onInterfacesAdded(const QDBusObjectPath &path, const InterfacePropertiesMap &interfaces)
{
    if (m_state != State::Ready || !interfaces.contains(DEVICE)) {
        return;  // while it is loading, the answer will contain the key
    }
    if (Key *const known = find(path.path())) {
        known->properties = keyOf(path, interfaces).properties;
        emitChanged(*known);
        return;
    }
    beginInsertRows({}, rowCount(), rowCount());
    m_keys.append(keyOf(path, interfaces));
    endInsertRows();
}

void DevicesModel::onInterfacesRemoved(const QDBusObjectPath &path)
{
    if (const Key *const key = find(path.path())) {
        const int row = static_cast<int>(std::distance(m_keys.constData(), key));
        beginRemoveRows({}, row, row);
        m_keys.removeAt(row);
        endRemoveRows();
    }
}

void DevicesModel::onPropertiesChanged(const QString & /*interface*/, const QVariantMap &changed, const QStringList & /*invalidated*/,
                                       const QDBusMessage &signal)
{
    if (Key *const key = find(signal.path())) {
        key->properties.insert(changed);
        emitChanged(*key);
    }
}

void DevicesModel::onOwnerChanged(const QString &newOwner)
{
    if (newOwner.isEmpty()) {
        setKeys({});
        setState(State::Unavailable);
    } else if (m_state != State::Loading) {  // or else it is our own question that has started the daemon
        reload();
    }
}

void DevicesModel::setState(State state)
{
    m_state = state;
    Q_EMIT stateChanged();
}

void DevicesModel::setKeys(const QList<Key> &keys)
{
    beginResetModel();
    m_keys = keys;
    endResetModel();
}

DevicesModel::Key DevicesModel::keyOf(const QDBusObjectPath &path, const InterfacePropertiesMap &interfaces)
{
    Key key;
    key.path = path.path();
    key.properties = interfaces.value(DEVICE);
    key.properties.insert(interfaces.value(DEVICE_SESSION));
    return key;
}

DevicesModel::Key *DevicesModel::find(const QString &path)
{
    const auto key = std::ranges::find(m_keys, path, &Key::path);
    return key == m_keys.end() ? nullptr : &*key;
}

void DevicesModel::emitChanged(const Key &key)
{
    const QModelIndex changed = index(static_cast<int>(std::distance(m_keys.constData(), &key)));
    Q_EMIT dataChanged(changed, changed);
}

} // namespace Config
} // namespace YubiKeyOath
