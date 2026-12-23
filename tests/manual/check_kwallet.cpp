/*
 * SPDX-FileCopyrightText: 2026 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QPasswordDigestor>
#include <QProcess>
#include <QTest>

#include <array>
#include <memory>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "helpers/child_process.h"
#include "helpers/daemon_process.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Shared;

/**
 * @brief Checks the daemon with the real KWallet, but with a new wallet
 *
 * As nobody can type a password here, the wallet gets opened like during the login (pam_kwallet). This may change with
 * every version of KWallet, so ctest does not run it.
 */
class CheckKWallet : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        for (QProcess *const process : {&m_ksecretd, &m_kwalletd}) {
            endWithParent(*process);
        }
        QVERIFY(openWallet());
        m_kwalletd.start(QStringLiteral("kwalletd6"), {});
        QTRY_VERIFY(isRunning("org.kde.kwalletd6"));
        m_wallet = std::make_unique<QDBusInterface>("org.kde.kwalletd6", "/modules/kwalletd6", "org.kde.KWallet");
    }

    void init()
    {
        startDaemon();
        QTRY_VERIFY(QDBusReply<bool>(savePassword(PASSWORD)).value());
        QVERIFY(isPasswordInWallet());
    }

    void cleanup()
    {
        m_wallet->call("removeFolder", handle(), FOLDER, APPLICATION);
    }

    void cleanupTestCase()
    {
        m_daemon.reset();
        for (QProcess *const process : {&m_kwalletd, &m_ksecretd}) {
            process->terminate();
            process->waitForFinished();
        }
    }

    void testUsesPasswordFromWallet()
    {
        startDaemon();

        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
        QVERIFY(DaemonProcess::hasValidPassword());
    }

    void testKeepsPasswordOnlyIfItIsRight()
    {
        m_wallet->call("removeFolder", handle(), FOLDER, APPLICATION);

        QCOMPARE(savePassword("wrong").errorName(), "pl.jkolo.yubikey.oath.Error.WrongPassword");

        QVERIFY(!isPasswordInWallet());
    }

    void testOpensWalletAgain()
    {
        closeWallet();
        startDaemon();
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);

        closeWallet();
        QCOMPARE(QDBusReply<bool>(savePassword(PASSWORD)).value(), true);
    }

    void testForgetsPassword()
    {
        closeWallet();

        DaemonProcess::call(DaemonProcess::DEVICE, "Forget", {});

        QTRY_VERIFY(!isPasswordInWallet());
    }

private:
    static bool isRunning(const QString &service)
    {
        return QDBusConnection::sessionBus().interface()->isServiceRegistered(service);
    }

    static bool writeFile(const QString &path, const QByteArray &content)
    {
        QFile file(path);
        return QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.write(content) == content.size();
    }

    /// Gives ksecretd what it needs to open the wallet: the key derived from the password, which is empty
    bool openWallet()
    {
        constexpr int KEY_SIZE = 56;
        const QByteArray salt(KEY_SIZE, 's');
        const QByteArray key = QPasswordDigestor::deriveKeyPbkdf2(QCryptographicHash::Sha512, QByteArray(), salt, 50'000, KEY_SIZE);
        const QByteArray socketPath = QFile::encodeName(qEnvironmentVariable("XDG_RUNTIME_DIR") + "/kwallet.socket");
        sockaddr_un address{.sun_family = AF_UNIX, .sun_path = {}};
        qstrncpy(address.sun_path, socketPath.constData(), sizeof(address.sun_path));
        const auto *const socketAddress = reinterpret_cast<const sockaddr *>(&address);
        const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
        std::array<int, 2> keyPipe{};
        if (!writeFile(qEnvironmentVariable("XDG_DATA_HOME") + "/kwalletd/kdewallet.salt", salt)
            || !writeFile(qEnvironmentVariable("XDG_CONFIG_HOME") + "/kwalletrc", "[Wallet]\nFirst Use=false\nLaunch Manager=false\n")
            || bind(listener, socketAddress, sizeof(address)) != 0 || listen(listener, 1) != 0
            || pipe(keyPipe.data()) != 0 || write(keyPipe[1], key.constData(), KEY_SIZE) != KEY_SIZE) {
            return false;
        }
        qputenv("PAM_KWALLET5_LOGIN", socketPath);
        m_ksecretd.start(QStringLiteral("ksecretd"),
                         {QStringLiteral("--pam-login"), QString::number(keyPipe[0]), QString::number(listener)});
        close(keyPipe[0]);
        close(keyPipe[1]);
        close(listener);

        // The end of the login sends the environment of the session
        const int environment = socket(AF_UNIX, SOCK_STREAM, 0);
        const QByteArray variables = "QT_QPA_PLATFORM=offscreen\n";
        const bool sent = m_ksecretd.waitForStarted() && ::connect(environment, socketAddress, sizeof(address)) == 0
            && write(environment, variables.constData(), variables.size()) == variables.size();
        close(environment);
        return sent && QTest::qWaitFor([] { return isRunning("org.freedesktop.secrets"); });
    }

    int handle() { return QDBusReply<int>(m_wallet->call("open", WALLET, qlonglong(0), APPLICATION)).value(); }

    /// KWallet does this too, after some time or when the screen gets locked
    void closeWallet() { m_wallet->call("close", WALLET, true); }

    bool isPasswordInWallet()
    {
        return QDBusReply<bool>(m_wallet->call("hasEntry", handle(), FOLDER, "yubikey_1234567890abcdef", APPLICATION)).value();
    }

    static QDBusMessage savePassword(const QString &password)
    {
        QDBusPendingCall call = DaemonProcess::call(DaemonProcess::DEVICE_SESSION, "SavePassword", {password});
        call.waitForFinished();
        return call.reply();
    }

    void startDaemon()
    {
        m_daemon.reset();
        QTRY_VERIFY(!isRunning(DaemonProcess::SERVICE));
        m_daemon = std::make_unique<DaemonProcess>();
        QVERIFY(m_daemon->start());
        m_daemon->send("plug in " + PASSWORD.toUtf8());
    }

    static inline const QString PASSWORD = QStringLiteral("a password only for this check");
    static inline const QString WALLET = QStringLiteral("kdewallet");
    static inline const QString FOLDER = QStringLiteral("YubiKey OATH Application");
    static inline const QString APPLICATION = QStringLiteral("check_kwallet");

    PrivateSession m_session;
    QProcess m_ksecretd;
    QProcess m_kwalletd;
    std::unique_ptr<QDBusInterface> m_wallet;
    std::unique_ptr<DaemonProcess> m_daemon;
};

QTEST_GUILESS_MAIN(CheckKWallet)
#include "check_kwallet.moc"
