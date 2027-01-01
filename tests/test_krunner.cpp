/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KRunner/AbstractRunnerTest>

#include <QIcon>
#include <QTest>

#include "fakes/fake_notifications.h"
#include "helpers/daemon_process.h"
#include "helpers/private_session.h"

using YubiKeyOath::Shared::DeviceState;

/// The finished daemon as KRunner finds and uses it
class TestKRunner : public KRunner::AbstractRunnerTest
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        m_notifications = m_session.offer<FakeNotifications>();
        QVERIFY(m_notifications);
        QVERIFY(m_daemon.start());
        initProperties();
        m_daemon.send("plug in");
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
    }

    void testDescribesItself()
    {
        const KPluginMetaData data = runner->metadata();

        QCOMPARE(data.pluginId(), "krunner_yubikey");  // as the favorites of the user know it
        QVERIFY(data.isEnabledByDefault());
        QCOMPARE(data.name(), "YubiKey OATH");
        QCOMPARE(data.version(), PROJECT_VERSION);
        QCOMPARE(data.value("X-KDE-ConfigModule"), "kf6/krunner/kcms/kcm_krunner_yubikey");
        QCOMPARE(runner->minLetterCount(), 2);
    }

    void testFindsAccount()
    {
        const QList<KRunner::QueryMatch> matches = launchQuery("github");

        QCOMPARE(matches.size(), 1);
        const KRunner::QueryMatch &match = matches.first();
        QCOMPARE(match.id(), "yubikey_1234567890abcdef_GitHub:user");
        QCOMPARE(match.text(), "GitHub (user)");
        QCOMPARE(match.subtext(), "YubiKey OATH TOTP/HOTP");
        QCOMPARE(match.iconName(), "yubikey-oath");
        QCOMPARE(match.relevance(), 1.0);
        QCOMPARE(match.categoryRelevance(), static_cast<qreal>(KRunner::QueryMatch::CategoryRelevance::Highest));
        QStringList actions;
        for (const KRunner::Action &action : match.actions()) {
            actions << action.id();
        }
        QCOMPARE(actions, QStringList({"type", "delete"}));
    }

    void testOffersToAddAccount()
    {
        const QList<KRunner::QueryMatch> matches = launchQuery("add");

        QCOMPARE(matches.size(), 1);
        QCOMPARE(matches.first().text(), "Add OATH to YubiKey 5 NFC");
        QVERIFY(matches.first().actions().isEmpty());
        QCOMPARE(launchQuery("address").size(), 0);
        QCOMPARE(launchQuery("a").size(), 0);
    }

    void testCopiesCode()
    {
        const QList<KRunner::QueryMatch> matches = launchQuery("github");
        QCOMPARE(matches.size(), 1);

        QVERIFY(manager->run(matches.first()));
        manager->matchSessionComplete();

        QTRY_COMPARE(m_notifications->open().size(), 1);
        QCOMPARE(m_notifications->open().first().title, "GitHub (user)");
        QCOMPARE(m_notifications->open().first().text, "755224 (copied)");
    }

private:
    PrivateSession m_session;
    DaemonProcess m_daemon;
    FakeNotifications *m_notifications = nullptr;
};

QTEST_MAIN(TestKRunner)
#include "test_krunner.moc"
