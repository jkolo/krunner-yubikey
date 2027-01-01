/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QApplication>
#include <QClipboard>
#include <QElapsedTimer>
#include <QScopeGuard>
#include <QTest>
#include <QTimer>

#include <chrono>
#include <memory>

#include "daemon/actions/action_controller.h"
#include "daemon/actions/notifier.h"
#include "daemon/clipboard/clipboard_manager.h"
#include "daemon/input/portal_keyboard.h"
#include "daemon/services/code_calculation.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/storage/oath_database.h"
#include "daemon/storage/secret_storage.h"
#include "daemon/ui/error_text.h"
#include "fakes/fake_portal.h"
#include "helpers/daemon_test.h"
#include "mocks/fake_modifier_keys.h"
#include "mocks/virtual_pcsc.h"
#include "shared/config/live_settings.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;
using Action = CodeRequest::Action;
using User = FakePortal::User;

namespace {

// The codes are from RFC 4226, for the count 0
const QString NAME = QStringLiteral("GitHub:user");
const QString CODE = QStringLiteral("755224");
const VirtualAccount ACCOUNT{.name = "GitHub:user", .type = OathType::HOTP};
const VirtualAccount OTHER_ACCOUNT{.name = "Mail:user", .secret = "another secret 12345", .type = OathType::HOTP};

struct Limits {
    std::chrono::milliseconds keyTimeout = 20s;
    std::chrono::milliseconds focusDelay = 0ms;
    std::chrono::milliseconds modifierKeysTimeout = 15s;
    std::chrono::milliseconds typingTimeout = 30s;
};

} // namespace

/// Codes that the desktop types for the user
class TestTyping : public DaemonTest
{
    Q_OBJECT

protected Q_SLOTS:
    void initTestCase()
    {
        DaemonTest::initTestCase();
        m_portal = m_session.offer<FakePortal>();
        QVERIFY(m_portal);
    }

    void init()
    {
        m_portal->clear();
        DaemonTest::init();
    }

    void cleanup()
    {
        m_actions.reset();
        DaemonTest::cleanup();
    }

private Q_SLOTS:
    void testTypesCode()
    {
        connectKey({ACCOUNT});

        call(credentialPath(NAME), CREDENTIAL, "TypeCode", {true});

        QTRY_COMPARE(m_portal->typed(), CODE);
        QTest::qWait(200);
        QCOMPARE(QApplication::clipboard()->text(), QString());
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    /// The key works in the meantime
    void testTypesOnlyWhenKRunnerIsClosed()
    {
        connectKey({ACCOUNT});
        useOwnActions({.focusDelay = 500ms});

        QElapsedTimer timer;
        timer.start();
        m_actions->controller.start(Action::Type, KEY_ID, NAME);

        QTRY_COMPARE(m_key->account(ACCOUNT.name)->counter, 1U);
        QVERIFY2(timer.elapsed() < 400, qPrintable(QString::number(timer.elapsed())));
        QTRY_COMPARE(m_portal->typed(), CODE);
        QVERIFY2(timer.elapsed() >= 500, qPrintable(QString::number(timer.elapsed())));
    }

    /// Or else the desktop would ask for permission when the user logs in
    void testAsksForPermissionOnlyWhenItTypes()
    {
        connectKey({ACCOUNT});

        QTest::qWait(200);

        QCOMPARE(m_portal->timesAsked, 0);
    }

    void testCopiesCodeIfUserRefuses()
    {
        m_portal->user = User::Refuses;
        connectKey({ACCOUNT});

        call(credentialPath(NAME), CREDENTIAL, "TypeCode", {true});

        QTRY_COMPARE(QApplication::clipboard()->text(), CODE);
        QTRY_COMPARE(shownTexts(), QStringList("The desktop has no permission to type the code. The code is in the clipboard instead."));
        QCOMPARE(m_portal->typed(), QString());
    }

    /// The focus can be in another window by then
    void testTypesNothingAfterUserWantedAnotherCode()
    {
        m_portal->user = User::Hesitates;
        connectKey({ACCOUNT, OTHER_ACCOUNT});
        call(credentialPath(NAME), CREDENTIAL, "TypeCode", {true});
        QTRY_COMPARE(m_portal->timesAsked, 1);

        call(credentialPath(QString::fromUtf8(OTHER_ACCOUNT.name)), CREDENTIAL, "CopyToClipboard", {});
        QTRY_VERIFY(!QApplication::clipboard()->text().isEmpty());
        m_portal->decide(User::Permits);

        QTRY_COMPARE(m_portal->sessionsStarted, 1);
        QTest::qWait(200);
        QCOMPARE(m_portal->typed(), QString());
        QVERIFY(QApplication::clipboard()->text() != CODE);
    }

    void testDoesNotWaitForPermissionForever()
    {
        m_portal->user = User::Hesitates;
        connectKey({ACCOUNT});
        useOwnActions({.typingTimeout = 300ms});
        m_actions->controller.start(Action::Type, KEY_ID, NAME);
        QTRY_COMPARE(m_portal->timesAsked, 1);
        QCOMPARE(QApplication::clipboard()->text(), QString());

        QTRY_COMPARE(QApplication::clipboard()->text(), CODE);
        QTRY_COMPARE(shownTexts(), QStringList("The desktop could not type the code in time. The code is in the clipboard instead."));
        m_portal->decide(User::Permits);

        QTRY_COMPARE(m_portal->sessionsStarted, 1);
        QTest::qWait(200);
        QCOMPARE(m_portal->typed(), QString());
    }

    /// Whoever gets the code after a long time has the focus in another window
    void testDoesNotWaitForeverForKeyInUse()
    {
        connectKey({ACCOUNT});
        useOwnActions({.keyTimeout = 300ms});
        VirtualPcsc::setCardsInUse(true);
        const auto release = qScopeGuard([] { VirtualPcsc::setCardsInUse(false); });

        m_actions->controller.start(Action::Type, KEY_ID, NAME);

        QTRY_COMPARE(shownTexts(), QStringList{errorText({.kind = OathError::Kind::CardBusy})});
        VirtualPcsc::setCardsInUse(false);
        QTest::qWait(300);
        QCOMPARE(m_portal->typed(), QString());
        QCOMPARE(m_key->account(ACCOUNT.name)->counter, 0U);
    }

    void testWaitsUntilModifierKeysAreReleased()
    {
        connectKey({ACCOUNT});
        useOwnActions();
        m_actions->modifierKeys.press({Qt::Key_Shift, Qt::Key_Alt});

        m_actions->controller.start(Action::Type, KEY_ID, NAME);

        QTRY_COMPARE(shownTexts().size(), 1);
        QTRY_VERIFY2(shownTexts().first().contains("Pressed keys: Shift, Alt"), qPrintable(shownTexts().first()));
        m_actions->modifierKeys.press({Qt::Key_Alt});
        QTRY_VERIFY2(shownTexts().first().contains("Pressed keys: Alt"), qPrintable(shownTexts().first()));
        QCOMPARE(m_portal->typed(), QString());

        m_actions->modifierKeys.press({});

        QTRY_COMPARE(m_portal->typed(), CODE);
        QTRY_COMPARE(shownTexts(), QStringList());
        QCOMPARE(QApplication::clipboard()->text(), QString());
    }

    /// For example the Shift of Shift+Enter, which has started the action
    void testSaysNothingAboutKeysThatAreReleasedAtOnce()
    {
        connectKey({ACCOUNT});
        useOwnActions();
        m_actions->modifierKeys.press({Qt::Key_Shift});
        connect(m_actions->calculation().get(), &CodeCalculation::finished, this,
                [this] { QTimer::singleShot(0, this, [this] { m_actions->modifierKeys.press({}); }); });

        m_actions->controller.start(Action::Type, KEY_ID, NAME);

        QTRY_COMPARE(m_portal->typed(), CODE);
        QTest::qWait(200);
        QCOMPARE(m_notifications->texts(), QStringList());
    }

    void testCopiesCodeIfKeysAreHeldForTooLong()
    {
        connectKey({ACCOUNT});
        useOwnActions({.modifierKeysTimeout = 300ms});
        m_actions->modifierKeys.press({Qt::Key_Control});

        m_actions->controller.start(Action::Type, KEY_ID, NAME);

        QTRY_COMPARE(QApplication::clipboard()->text(), CODE);
        QTRY_COMPARE(shownTexts(), QStringList("Modifier keys were held down for too long. The code is in the clipboard instead."));
        m_actions->modifierKeys.press({});
        QTest::qWait(200);
        QCOMPARE(m_portal->typed(), QString());
    }

    void testCopiesWhileKeysAreHeld()
    {
        connectKey({ACCOUNT});
        useOwnActions();
        m_actions->modifierKeys.press({Qt::Key_Control});

        m_actions->controller.start(Action::Copy, KEY_ID, NAME);

        QTRY_COMPARE(QApplication::clipboard()->text(), CODE);
    }

private:
    /// Like those of the daemon, but the test holds the modifier keys
    struct OwnActions {
        OwnActions(OathService &service, const Limits &limits)
            : notifier(settings)
            , keyboard(storage)
            , credentials(*service.getCredentialService())
            , controller({.devices = service.getDeviceManager(),
                          .credentials = &credentials,
                          .database = &database,
                          .settings = &settings,
                          .notifier = &notifier,
                          .clipboard = &clipboard,
                          .keyboard = &keyboard,
                          .modifierKeys = &modifierKeys,
                          .keyTimeout = limits.keyTimeout,
                          .focusDelay = limits.focusDelay,
                          .modifierKeysTimeout = limits.modifierKeysTimeout,
                          .typingTimeout = limits.typingTimeout})
        {
        }

        /// The one that the next action joins
        std::shared_ptr<CodeCalculation> calculation() { return credentials.calculateCode(KEY_ID, NAME); }

        LiveSettings settings;
        OathDatabase database;
        SecretStorage storage;
        Notifier notifier;
        ClipboardManager clipboard;
        PortalKeyboard keyboard;
        FakeModifierKeys modifierKeys;
        CredentialService &credentials;
        ActionController controller;
    };

    void useOwnActions(const Limits &limits = {})
    {
        m_actions = std::make_unique<OwnActions>(*service(), limits);
        QVERIFY(m_actions->database.initialize());
    }

    QStringList shownTexts() const
    {
        QStringList texts;
        for (const FakeNotifications::Notification &notification : m_notifications->open()) {
            texts.append(notification.text);
        }
        return texts;
    }

    FakePortal *m_portal = nullptr;
    std::unique_ptr<OwnActions> m_actions;
};

QTEST_MAIN(TestTyping)
#include "test_typing.moc"
