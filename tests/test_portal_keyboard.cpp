/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QSignalSpy>
#include <QTest>

#include <memory>

#include "daemon/input/portal_keyboard.h"
#include "daemon/storage/secret_storage.h"
#include "fakes/fake_portal.h"
#include "fakes/fake_wallet.h"
#include "helpers/private_session.h"

using namespace YubiKeyOath::Daemon;
using Problem = PortalKeyboard::Problem;
using User = FakePortal::User;

namespace {

const QString CODE = QStringLiteral("755224");
const QString NEXT_CODE = QStringLiteral("287082");
const QString WALLET_ENTRY = QStringLiteral("yubikey_portal_restore_token");
const QString TOKEN = QStringLiteral("token of an earlier session");

QString outcome(const QFuture<PortalKeyboard::Result> &typing)
{
    if (!typing.isFinished()) {
        return QStringLiteral("not finished");
    }
    if (typing.isCanceled()) {
        return QStringLiteral("canceled");
    }
    const PortalKeyboard::Result result = typing.result();
    if (result) {
        return QStringLiteral("typed");
    }
    return result.error() == Problem::Refused ? QStringLiteral("refused") : QStringLiteral("failed");
}

} // namespace

class TestPortalKeyboard : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_bus.start());
        m_portal = m_bus.offer<FakePortal>();
        m_wallet = m_bus.offer<FakeWallet>();
        QVERIFY(m_portal);
        QVERIFY(m_wallet);
    }

    void init()
    {
        m_portal->clear();
        m_wallet->clear();
        m_wallet->setPassword(QStringLiteral("yubikey_other"), QStringLiteral("so that the folder exists"));
        startKeyboard();
    }

    void cleanup()
    {
        m_wallet->unlock();
        m_keyboard.reset();
        m_secretStorage.reset();
        QVERIFY2(!m_portal->isAnyKeyPressed(), "A key is still pressed");
        QCOMPARE(m_portal->usedAgain(), QStringList());
    }

    void testTypesAfterPermission()
    {
        m_portal->user = User::Hesitates;
        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(m_portal->timesAsked, 1);
        QCOMPARE(outcome(typing), QStringLiteral("not finished"));

        m_portal->decide(User::Permits);
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QCOMPARE(m_portal->typed(), CODE);
    }

    void testAsksOnlyOnce()
    {
        const auto first = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(first), QStringLiteral("typed"));
        const auto second = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(second), QStringLiteral("typed"));

        QCOMPARE(m_portal->typed(), CODE + NEXT_CODE);
        QCOMPARE(m_portal->timesAsked, 1);
        QCOMPARE(m_portal->sessionsStarted, 1);
    }

    void testRemembersPermission()
    {
        const auto first = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(first), QStringLiteral("typed"));
        QTRY_VERIFY(!m_wallet->password(WALLET_ENTRY).isEmpty());

        startKeyboard();  // after the next login
        const auto second = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(second), QStringLiteral("typed"));
        QCOMPARE(m_portal->timesAsked, 1);
    }

    void testAsksNobodyBeforehand_data()
    {
        QTest::addColumn<bool>("isPermitted");
        QTest::addColumn<int>("sessions");
        QTest::newRow("permitted earlier") << true << 1;
        QTest::newRow("never used before") << false << 0;
    }

    void testAsksNobodyBeforehand()
    {
        QFETCH(const bool, isPermitted);
        QFETCH(const int, sessions);
        if (isPermitted) {
            m_portal->addToken(TOKEN);
            m_wallet->setPassword(WALLET_ENTRY, TOKEN);
        }
        const int timesOpened = m_wallet->timesOpened;
        m_keyboard->prepare();
        QTRY_VERIFY(m_wallet->timesOpened > timesOpened);
        QTest::qWait(200);
        m_keyboard->prepare();
        QTest::qWait(200);
        QCOMPARE(m_portal->sessionsStarted, sessions);
        QCOMPARE(m_portal->timesAsked, 0);

        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QCOMPARE(m_portal->sessionsStarted, 1);
    }

    /// Nobody was asked for the wallet beforehand, so it is not known whether there is a permission in it
    void testFindsPermissionLater_data()
    {
        QTest::addColumn<bool>("isOpenedForOthers");
        QTest::newRow("the user opens the wallet for it") << false;
        QTest::newRow("another program has opened the wallet") << true;
    }

    void testFindsPermissionLater()
    {
        QFETCH(const bool, isOpenedForOthers);
        m_portal->addToken(TOKEN);
        m_wallet->setPassword(WALLET_ENTRY, TOKEN);
        m_wallet->stayClosed();
        const int timesOpened = m_wallet->timesOpened;
        m_keyboard->prepare();
        QTRY_VERIFY(m_wallet->timesOpened > timesOpened);
        QTest::qWait(100);
        QCOMPARE(m_portal->sessionsStarted, 0);

        if (isOpenedForOthers) {
            m_wallet->openForOthers();
            m_keyboard->prepare();  // for the next key
            QTRY_COMPARE(m_portal->sessionsStarted, 1);
        } else {
            m_wallet->validHandle = 1;
        }

        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QCOMPARE(m_portal->timesAsked, 0);
    }

    void testTypesWhilePreparing()
    {
        m_wallet->lock();
        m_keyboard->prepare();
        const auto typing = m_keyboard->type(CODE);
        QTest::qWait(100);
        QCOMPARE(outcome(typing), QStringLiteral("not finished"));  // and the event loop runs
        m_wallet->unlock();
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QCOMPARE(m_portal->sessionsStarted, 1);
    }

    void testTellsProblems_data()
    {
        QTest::addColumn<bool>("isBroken");
        QTest::addColumn<QString>("problem");
        QTest::newRow("the user refuses") << false << QStringLiteral("refused");
        QTest::newRow("the portal has a problem") << true << QStringLiteral("failed");
    }

    void testTellsProblems()
    {
        QFETCH(const bool, isBroken);
        QFETCH(const QString, problem);
        m_portal->user = User::Refuses;
        m_portal->isBroken = isBroken;
        const auto first = m_keyboard->type(CODE);
        const auto second = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(first), problem);
        QTRY_COMPARE(outcome(second), problem);
        QCOMPARE(m_portal->typed(), QString());

        m_portal->user = User::Permits;
        m_portal->isBroken = false;
        const auto third = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(third), QStringLiteral("typed"));
        QCOMPARE(m_portal->typed(), CODE);
    }

    void testDoesNotNagAfterRefusal()
    {
        m_wallet->setPassword(WALLET_ENTRY, TOKEN);  // but the permission has been revoked in the system settings
        m_portal->user = User::Refuses;
        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(typing), QStringLiteral("refused"));
        QTRY_COMPARE(m_wallet->password(WALLET_ENTRY), QString());

        startKeyboard();
        m_keyboard->prepare();
        QTest::qWait(200);
        QCOMPARE(m_portal->timesAsked, 1);
    }

    void testSessionEnds_data()
    {
        QTest::addColumn<bool>("isAnnounced");
        QTest::newRow("the user ends it") << true;
        QTest::newRow("nobody tells") << false;
    }

    void testSessionEnds()
    {
        QFETCH(const bool, isAnnounced);
        const auto first = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(first), QStringLiteral("typed"));
        m_portal->endSessions(isAnnounced);
        QTest::qWait(isAnnounced ? 100 : 0);

        const auto second = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(second), QStringLiteral("typed"));
        QCOMPARE(m_portal->typed(), CODE + NEXT_CODE);
        QCOMPARE(m_portal->timesAsked, 1);
    }

    void testCanceledTextIsNotTyped()
    {
        m_portal->user = User::Hesitates;
        auto first = m_keyboard->type(CODE);
        const auto second = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(m_portal->timesAsked, 1);
        first.cancel();
        m_portal->decide(User::Permits);
        QTRY_COMPARE(outcome(second), QStringLiteral("typed"));
        QCOMPARE(m_portal->typed(), NEXT_CODE);
    }

    void testCanceledTextIsNotTypedToTheEnd()
    {
        auto typing = m_keyboard->type(CODE);
        auto cancel = connect(m_portal, &FakePortal::characterTyped, this, [&typing] { typing.cancel(); });
        QTRY_COMPARE(outcome(typing), QStringLiteral("canceled"));
        disconnect(cancel);
        QTest::qWait(100);
        QVERIFY2(m_portal->typed().size() < CODE.size(), qPrintable(m_portal->typed()));

        const auto next = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(next), QStringLiteral("typed"));
        QVERIFY(m_portal->typed().endsWith(NEXT_CODE));
    }

    void testDoesNotAskForCanceledText()
    {
        m_wallet->lock();
        auto typing = m_keyboard->type(CODE);
        QTest::qWait(100);
        typing.cancel();
        m_wallet->unlock();
        QTest::qWait(300);
        QCOMPARE(m_portal->timesAsked, 0);
    }

    /// For example if the portal has crashed while nobody has typed anything
    void testPreparedSessionEnds()
    {
        m_portal->addToken(TOKEN);
        m_wallet->setPassword(WALLET_ENTRY, TOKEN);
        m_keyboard->prepare();
        QTRY_COMPARE(m_portal->sessionsStarted, 1);
        QTest::qWait(100);
        m_portal->endSessions(false);

        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QCOMPARE(m_portal->typed(), CODE);
    }

    void testClosesSession()
    {
        m_keyboard->setPersistent(false);
        const auto typing = m_keyboard->type(CODE);
        QTRY_COMPARE(outcome(typing), QStringLiteral("typed"));
        QTRY_COMPARE(m_portal->openSessions(), 0);

        const auto next = m_keyboard->type(NEXT_CODE);
        QTRY_COMPARE(outcome(next), QStringLiteral("typed"));
        QCOMPARE(m_portal->timesAsked, 1);
        QCOMPARE(m_portal->sessionsStarted, 2);
    }

private:
    void startKeyboard()
    {
        m_keyboard.reset();
        m_secretStorage = std::make_unique<SecretStorage>();
        m_keyboard = std::make_unique<PortalKeyboard>(*m_secretStorage);
    }

    PrivateSession m_bus;
    FakePortal *m_portal = nullptr;
    FakeWallet *m_wallet = nullptr;
    std::unique_ptr<SecretStorage> m_secretStorage;
    std::unique_ptr<PortalKeyboard> m_keyboard;
};

QTEST_MAIN(TestPortalKeyboard)
#include "test_portal_keyboard.moc"
