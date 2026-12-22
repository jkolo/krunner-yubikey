/*
 * SPDX-FileCopyrightText: 2026 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <QDBusMetaType>
#include <QDBusPendingReply>
#include <QFile>
#include <QTest>

#include <array>
#include <memory>
#include <thread>

#include "helpers/daemon_process.h"
#include "helpers/private_session.h"
#include "shared/types/yubikey_value_types.h"

#include <winscard.h>

using namespace YubiKeyOath::Shared;

namespace {

/// Another program that uses the key
class OtherProgram
{
public:
    OtherProgram()
    {
        SCardEstablishContext(SCARD_SCOPE_USER, nullptr, nullptr, &m_context);
        SCardConnect(m_context, "Yubico YubiKey OTP+FIDO+CCID 00 00", SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, &m_card, &m_protocol);
    }
    ~OtherProgram() { SCardReleaseContext(m_context); }
    Q_DISABLE_COPY_MOVE(OtherProgram)

    [[nodiscard]] bool canUseKey()
    {
        constexpr std::array<BYTE, 12> SELECT{0x00, 0xA4, 0x04, 0x00, 0x07, 0xA0, 0x00, 0x00, 0x05, 0x27, 0x21, 0x01};
        std::array<BYTE, MAX_BUFFER_SIZE> answer{};
        DWORD length = answer.size();
        return SCardTransmit(m_card, SCARD_PCI_T1, SELECT.data(), SELECT.size(), nullptr, answer.data(), &length) == SCARD_S_SUCCESS;
    }

    void disconnect(DWORD disposition) { SCardDisconnect(m_card, disposition); }

    /// If the key has no power any more, it cannot be used after that until somebody resets it
    void reconnect() { SCardReconnect(m_card, SCARD_SHARE_SHARED, SCARD_PROTOCOL_T1, SCARD_LEAVE_CARD, &m_protocol); }

private:
    SCARDCONTEXT m_context = 0;
    SCARDHANDLE m_card = 0;
    DWORD m_protocol = 0;
};

} // namespace

/**
 * @brief Checks the daemon with the real pcscd, while other programs use the key as well
 *
 * Run it with with_pcscd.sh.
 */
class CheckPcscd : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        if (!qEnvironmentVariableIsSet("UNPLUGGED")) {
            QSKIP("Run it with with_pcscd.sh");
        }
        qunsetenv("PCSCLITE_CSOCK_NAME");
        qputenv("LIBPCSCLITE_DELEGATE", "libpcsclite_real.so.1");
        qDBusRegisterMetaType<AddCredentialResult>();
        QVERIFY(m_session.start());
    }

    void init()
    {
        m_daemon = std::make_unique<DaemonProcess>();
        QVERIFY(m_daemon->start());
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
    }

    void testKeyIsPluggedInAgain()
    {
        QFile unplugged(qEnvironmentVariable("UNPLUGGED"));

        QVERIFY(unplugged.open(QIODevice::WriteOnly));
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Disconnected);

        QVERIFY(unplugged.remove());
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
    }

    void testOtherProgramDisconnects_data()
    {
        QTest::addColumn<uint>("disposition");
        QTest::addColumn<bool>("reconnects");
        QTest::newRow("and does nothing else") << uint(SCARD_LEAVE_CARD) << false;
        QTest::newRow("and resets the key") << uint(SCARD_RESET_CARD) << false;
        QTest::newRow("and turns the key off, like ykman") << uint(SCARD_UNPOWER_CARD) << false;
        QTest::newRow("and turns the key off while OpenSC uses it") << uint(SCARD_UNPOWER_CARD) << true;
    }

    void testOtherProgramDisconnects()
    {
        QFETCH(const uint, disposition);
        QFETCH(const bool, reconnects);
        OtherProgram openSc;
        OtherProgram ykman;

        ykman.disconnect(disposition);
        if (reconnects) {
            openSc.reconnect();
        }

        QCOMPARE(addCredential(), QStringLiteral("Success"));
        QVERIFY(OtherProgram().canUseKey());
    }

    void testOtherProgramDisconnectsDuringRequest_data()
    {
        testOtherProgramDisconnects_data();
    }

    void testOtherProgramDisconnectsDuringRequest()
    {
        QFETCH(const uint, disposition);
        QFETCH(const bool, reconnects);
        OtherProgram openSc;
        OtherProgram ykman;

        const std::jthread disconnecting([&] {
            ykman.disconnect(disposition);
            if (reconnects) {
                openSc.reconnect();
            }
        });
        QTest::qWait(200);

        QCOMPARE(addCredential(), QStringLiteral("Success"));
        QVERIFY(OtherProgram().canUseKey());
    }

    void testStartsWhenKeyIsTurnedOff()
    {
        m_daemon.reset();
        OtherProgram openSc;
        OtherProgram().disconnect(SCARD_UNPOWER_CARD);
        openSc.reconnect();
        QVERIFY(!openSc.canUseKey());

        init();

        QVERIFY(OtherProgram().canUseKey());
    }

private:
    QString addCredential()
    {
        QDBusPendingReply<AddCredentialResult> reply = DaemonProcess::addCredential(QString::number(++m_credentials));
        reply.waitForFinished();
        return reply.isError() ? reply.error().message() : reply.value().status;
    }

    PrivateSession m_session;
    std::unique_ptr<DaemonProcess> m_daemon;
    int m_credentials = 0;
};

QTEST_GUILESS_MAIN(CheckPcscd)
#include "check_pcscd.moc"
