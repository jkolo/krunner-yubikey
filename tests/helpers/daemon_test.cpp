/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "daemon_test.h"

#include <QApplication>
#include <QClipboard>
#include <QDBusConnection>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include <algorithm>

#include "daemon/oath/oath_device.h"
#include "daemon/oath_dbus_service.h"
#include "daemon/services/code_calculation.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "mocks/virtual_pcsc.h"
#include "shared/config/live_settings.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

QString databaseFile()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/krunner-yubikey/devices.db";
}

} // namespace

DaemonTest::DaemonTest() = default;
DaemonTest::~DaemonTest() = default;

void DaemonTest::initTestCase()
{
    QVERIFY(m_session.start());
    QVERIFY(QDBusConnection::connectToBus(m_session.busAddress(), "client").isConnected());
    m_notifications = m_session.offer<FakeNotifications>();
    QVERIFY(m_notifications);
    m_wallet = m_session.offer<FakeWallet>();
    QVERIFY(m_wallet);
    m_kwin = m_session.offer<FakeKWin>();
    QVERIFY(m_kwin);
}

void DaemonTest::init()
{
    QTest::failOnWarning(QRegularExpression("thread"));  // from Qt, about objects that are used in the wrong one
    VirtualPcsc::reset();
    QApplication::clipboard()->clear();
    m_notifications->clear();
    m_wallet->clear();
    m_kwin->setScreen({});
    QFile::remove(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + "/yubikey-oathrc");
    OathDatabase database;
    QVERIFY(database.initialize());
    const auto keys = database.getAllDevices();
    for (const auto &key : keys) {
        QVERIFY(database.removeDevice(key.deviceId));
    }
    startDaemon();
}

void DaemonTest::changeSettings(const std::function<void(OathSettings &)> &change)
{
    const LiveSettings settings;  // gets changes after the daemon, because the daemon has asked for them before
    OathSettings window;
    window.load();
    change(window);
    QVERIFY(window.save());
    QTRY_VERIFY(std::ranges::all_of(window.items(), [&settings](const auto *item) {
        return settings.findItem(item->name())->isEqual(item->property());
    }));
}

void DaemonTest::cleanup()
{
    m_wallet->unlock();  // or else the daemon would wait for it forever
    VirtualPcsc::setAnswerHook({});
    stopDaemon();
    if (QDir().rmdir(databaseFile())) {  // from restartWithoutDatabase()
        QVERIFY(QFile::rename(databaseFile() + ".away", databaseFile()));
    }
    m_key.reset();
    QCOMPARE(VirtualPcsc::misuse(), QStringList());
    QCOMPARE(VirtualPcsc::openHandles(), 0);
    QCOMPARE(VirtualPcsc::openContexts(), 0);
}

void DaemonTest::startDaemon()
{
    m_daemon = std::make_unique<OathDBusService>();
}

void DaemonTest::stopDaemon()
{
    m_daemon.reset();
}

void DaemonTest::restartWithoutDatabase()
{
    stopDaemon();
    QVERIFY(QFile::rename(databaseFile(), databaseFile() + ".away"));
    QVERIFY(QDir().mkdir(databaseFile()));
    startDaemon();
}

OathService *DaemonTest::service() const
{
    return m_daemon->findChild<OathService *>();
}

OathDevice *DaemonTest::device() const
{
    return service()->getDevice(KEY_ID);
}

void DaemonTest::connectKey(const QList<VirtualAccount> &accounts, const QString &password)
{
    m_key = std::make_shared<VirtualYubiKey>(KEY_ID);
    if (!password.isEmpty()) {
        m_key->setPassword(password);
        m_wallet->setPassword(QStringLiteral("yubikey_") + KEY_ID, password);
    }
    for (const VirtualAccount &account : accounts) {
        m_key->addAccount(account);
    }
    plugInKey();
    QTRY_VERIFY(isReady());
    for (const VirtualAccount &account : accounts) {
        QTRY_VERIFY(hasAccount(account.name));
    }
}

void DaemonTest::unplugKey()
{
    VirtualPcsc::unplug(READER);
    QTRY_VERIFY(!device());
}

void DaemonTest::plugInKey()
{
    VirtualPcsc::plugIn(READER, m_key);
}

bool DaemonTest::isReady() const
{
    const OathDevice *const key = device();
    return key && key->state() == DeviceState::Ready;
}

qsizetype DaemonTest::writes() const
{
    return m_key->commands(0x01).size();
}

bool DaemonTest::hasAccount(const QByteArray &name, const QString &keyId) const
{
    const QList<OathCredential> accounts = service()->getCredentialService()->getCredentials(keyId);
    return std::ranges::contains(accounts, QString::fromUtf8(name), &OathCredential::originalName);
}

OathResult<GenerateCodeResult> DaemonTest::calculateCode(const QByteArray &account, const QString &keyId) const
{
    const auto calculation = service()->getCredentialService()->calculateCode(keyId, QString::fromUtf8(account));
    QSignalSpy finished(calculation.get(), &CodeCalculation::finished);
    if (!finished.wait()) {
        qWarning("No answer from the key");
        return std::unexpected(OathError{OathError::Kind::Protocol});
    }
    return finished.first().first().value<OathResult<GenerateCodeResult>>();
}

QDBusMessage DaemonTest::message(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments)
{
    QDBusMessage call = QDBusMessage::createMethodCall(QDBusConnection::sessionBus().baseService(), path, interface, method);
    call.setArguments(arguments);
    return call;
}

QDBusPendingCall DaemonTest::call(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments)
{
    return QDBusConnection("client").asyncCall(message(path, interface, method, arguments));
}

QDBusPendingCall DaemonTest::callRunner(const QString &method, const QVariantList &arguments)
{
    return call(RUNNER_PATH, RUNNER, method, arguments);
}

QDBusPendingCall DaemonTest::choose(const QByteArray &account, const QString &action, const QString &keyId)
{
    return callRunner(QStringLiteral("Run"), {QStringLiteral("yubikey_%1_%2").arg(keyId, QString::fromUtf8(account)), action});
}

QVariant DaemonTest::property(const QString &interface, const QString &name, const QString &path)
{
    const QDBusPendingReply<QDBusVariant> value = call(path, PROPERTIES, "Get", {interface, name});
    return QTest::qWaitFor([&value] { return value.isFinished(); }) ? value.value().variant() : QVariant();
}

DeviceState DaemonTest::state(const QString &path)
{
    return static_cast<DeviceState>(property(DEVICE_SESSION, "State", path).toUInt());
}

HeldAnswers::HeldAnswers(const QByteArray &command)
{
    VirtualPcsc::setAnswerHook([state = m_state, start = command](const QByteArray &command, QByteArray &) {
        if (command.startsWith(start)) {
            state->held.release();
            state->free.acquire();
        }
    });
}

HeldAnswers::~HeldAnswers()
{
    stop();
    release();
}

void HeldAnswers::stop()
{
    VirtualPcsc::setAnswerHook({});
}
