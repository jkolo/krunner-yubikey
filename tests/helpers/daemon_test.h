/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QByteArray>
#include <QDBusMessage>
#include <QDBusPendingCall>
#include <QObject>
#include <QSemaphore>
#include <QString>
#include <QVariantList>

#include <functional>
#include <memory>

#include "fakes/fake_kwin.h"
#include "fakes/fake_notifications.h"
#include "fakes/fake_wallet.h"
#include "helpers/private_session.h"
#include "daemon/actions/action_tools.h"
#include "daemon/oath_error.h"
#include "mocks/virtual_yubikey.h"
#include "oath_settings.h"
#include "shared/types/device_state.h"
#include "shared/types/yubikey_value_types.h"

namespace YubiKeyOath::Daemon {
class OathDBusService;
class OathDevice;
}

/**
 * @brief Base class for tests of the whole daemon except main()
 *
 * Each test function starts with a running daemon that knows no key yet. The daemon has a message bus of its own, with
 * stand-ins for the parts of the desktop that it needs. It runs in the thread of the test, so nothing may block that
 * thread while it waits for an answer.
 */
class DaemonTest : public QObject
{
    Q_OBJECT

protected:
    PrivateSession m_session;  // Declared first: everything else uses its message bus

public:
    ~DaemonTest() override;

protected:
    static inline const QString KEY_ID = QStringLiteral("1234567890abcdef");
    static inline const QString NITROKEY_ID = QStringLiteral("00000000218a715f");  ///< of every VirtualNitrokey: its serial number
    static inline const QString READER = QStringLiteral("Yubico YubiKey OTP+FIDO+CCID 00 00");
    static inline const QString NITROKEY_READER = QStringLiteral("Nitrokey Nitrokey 3 [CCID/ICCD Interface] 00 00");
    static inline const QString DEVICE_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/dev_") + KEY_ID;
    static inline const QString NITROKEY_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/562721119");

    static inline const QString DEVICE = QStringLiteral("pl.jkolo.yubikey.oath.Device");
    static inline const QString DEVICE_SESSION = QStringLiteral("pl.jkolo.yubikey.oath.DeviceSession");
    static inline const QString RUNNER_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/runner");
    static inline const QString RUNNER = QStringLiteral("org.kde.krunner1");
    static inline const QString PROPERTIES = QStringLiteral("org.freedesktop.DBus.Properties");

    DaemonTest();

    void startDaemon();
    void stopDaemon();
    /// As if the file could not be opened
    void restartWithoutDatabase();
    [[nodiscard]] YubiKeyOath::Daemon::ActionTools tools() const;
    /// @return nullptr if the key is not plugged in
    [[nodiscard]] YubiKeyOath::Daemon::OathDevice *device() const;

    /// Plugs in a new key and waits until the daemon has read these accounts. KWallet knows the password.
    void connectKey(const QList<VirtualAccount> &accounts = {{.name = "GitHub:user"}}, const QString &password = {});
    /// Pulls the key out and waits until the daemon has noticed. It still knows the key then.
    void unplugKey();
    /// Plugs in the same key again, without waiting
    void plugInKey();
    /// @return Whether the daemon has read the accounts of the key
    [[nodiscard]] bool isReady() const;
    /// @return How often something was written to the key
    [[nodiscard]] qsizetype writes() const;

    /// Changes settings like the settings window does, and waits until the daemon knows them
    static void changeSettings(const std::function<void(YubiKeyOath::Shared::OathSettings &)> &change);

    /// @return Whether KRunner can offer this account now. The key may be unplugged.
    [[nodiscard]] bool hasAccount(const QByteArray &name, const QString &keyId = KEY_ID) const;
    /// Gets a code without any action for the user, and waits for it
    [[nodiscard]] YubiKeyOath::Daemon::OathResult<YubiKeyOath::Shared::GenerateCodeResult>
    calculateCode(const QByteArray &account, const QString &keyId = KEY_ID) const;

    static QDBusMessage message(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments);
    /// Sends the call from another connection, like a client of the daemon
    static QDBusPendingCall call(const QString &path, const QString &interface, const QString &method, const QVariantList &arguments);
    /// Calls the daemon like KRunner
    static QDBusPendingCall callRunner(const QString &method, const QVariantList &arguments = {});
    /// The user chooses this account in KRunner
    /// @param action "copy", "type", "delete", or nothing for the primary one
    static QDBusPendingCall choose(const QByteArray &account, const QString &action = {}, const QString &keyId = KEY_ID);
    /// @return Value of a property as clients see it
    static QVariant property(const QString &interface, const QString &name, const QString &path = DEVICE_PATH);
    static YubiKeyOath::Shared::DeviceState state(const QString &path = DEVICE_PATH);

    std::shared_ptr<VirtualYubiKey> m_key;
    FakeNotifications *m_notifications = nullptr;
    FakeWallet *m_wallet = nullptr;
    FakeKWin *m_kwin = nullptr;

protected Q_SLOTS:
    // QtTest calls these
    void initTestCase();
    void init();
    void cleanup();

private:
    std::unique_ptr<YubiKeyOath::Daemon::OathDBusService> m_daemon;
};

/// Keeps back answers of the keys, so that a test can do something in the meantime
class HeldAnswers
{
public:
    /// @param command How the commands begin whose answers are concerned
    explicit HeldAnswers(const QByteArray &command = {});
    ~HeldAnswers();
    Q_DISABLE_COPY_MOVE(HeldAnswers)

    /// @return How many answers were kept back until now
    [[nodiscard]] int count() const { return m_state->held.available(); }
    /// Keeps back no more answers, only those that it has already
    static void stop();
    /// Lets the daemon have answers, also the ones that a key gives later
    void release(int answers = 1000) { m_state->free.release(answers); }

private:
    struct State {
        QSemaphore held;
        QSemaphore free;
    };
    std::shared_ptr<State> m_state = std::make_shared<State>();
};
