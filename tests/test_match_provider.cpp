/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>

#include "daemon/runner/match_provider.h"
#include "daemon/ui/account_label.h"
#include "oath_settings.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

OathCredential account(const QString &issuer, const QString &user, const QString &prefix = {})
{
    OathCredential credential;
    credential.issuer = issuer;
    credential.account = user;
    credential.originalName = prefix + (issuer.isEmpty() ? user : issuer + ":" + user);
    return credential;
}

RunnerKey key(const QList<OathCredential> &accounts = {}, DeviceState state = DeviceState::Ready)
{
    return {.id = "28b5c0b54ccb10db",
            .publicId = "20252879",
            .name = "My key",
            .model = DeviceModel::nitrokey3(),
            .state = state,
            .accounts = accounts};
}

QStringList texts(const RunnerMatches &matches)
{
    QStringList texts;
    for (const RunnerMatch &match : matches) {
        texts << match.text;
    }
    return texts;
}

QStringList actions(const RunnerMatch &match)
{
    // Without this property, KRunner offers all actions
    return match.properties.contains("actions") ? match.properties["actions"].toStringList() : QStringList{"all"};
}

} // namespace

class TestMatchProvider : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void testLabel_data();
    void testLabel();
    void testFindsAccount_data();
    void testFindsAccount();
    void testShowsAccount();
    void testShowsCode_data();
    void testShowsCode();
    void testOffersOtherActions();
    void testOffersToAddAccount_data();
    void testOffersToAddAccount();
    void testShowsWhereToAddAccount();
    void testAsksForPassword();
    void testNeedsTwoLetters();
    void testFindsTargetAgain_data();
    void testFindsTargetAgain();
    void testRefusesUnknownTarget_data();
    void testRefusesUnknownTarget();
};

void TestMatchProvider::testLabel_data()
{
    QTest::addColumn<QString>("issuer");
    QTest::addColumn<QString>("user");
    QTest::addColumn<QString>("addition");
    QTest::addColumn<bool>("showUsername");
    QTest::addColumn<bool>("showDeviceName");
    QTest::addColumn<bool>("onlyWhenMultiple");
    QTest::addColumn<int>("keys");
    QTest::addColumn<QString>("label");

    QTest::newRow("only the issuer") << "GitHub" << "alice" << "" << false << false << true << 1 << "GitHub";
    QTest::newRow("with the user") << "GitHub" << "alice" << "" << true << false << true << 1 << "GitHub (alice)";
    QTest::newRow("no user") << "GitHub" << "" << "" << true << false << true << 1 << "GitHub";
    QTest::newRow("no issuer") << "" << "alice" << "" << false << false << true << 1 << "alice";
    QTest::newRow("no issuer, with the user") << "" << "alice" << "" << true << false << true << 1 << "alice";
    QTest::newRow("with a code") << "GitHub" << "alice" << " - 123456" << true << false << true << 1 << "GitHub (alice) - 123456";
    QTest::newRow("one key, always named") << "GitHub" << "alice" << "" << false << true << false << 1 << "GitHub @ My key";
    QTest::newRow("one key, named if there are several") << "GitHub" << "alice" << "" << false << true << true << 1 << "GitHub";
    QTest::newRow("two keys, named if there are several") << "GitHub" << "alice" << "" << false << true << true << 2 << "GitHub @ My key";
    QTest::newRow("two keys, never named") << "GitHub" << "alice" << "" << false << false << true << 2 << "GitHub";
    QTest::newRow("everything") << "GitHub" << "alice" << " - 123456" << true << true << true << 2 << "GitHub (alice) - 123456 @ My key";
}

void TestMatchProvider::testLabel()
{
    QFETCH(QString, issuer);
    QFETCH(QString, user);
    QFETCH(QString, addition);
    QFETCH(bool, showUsername);
    QFETCH(bool, showDeviceName);
    QFETCH(bool, onlyWhenMultiple);
    QFETCH(int, keys);
    OathSettings settings;
    settings.setShowUsername(showUsername);
    settings.setShowDeviceName(showDeviceName);
    settings.setShowDeviceNameOnlyWhenMultiple(onlyWhenMultiple);

    QTEST(accountLabel(account(issuer, user), addition, "My key", keys, settings), "label");
}

void TestMatchProvider::testFindsAccount_data()
{
    QTest::addColumn<QString>("issuer");
    QTest::addColumn<QString>("user");
    QTest::addColumn<QString>("query");
    QTest::addColumn<double>("relevance");  // 0 if it is not found

    QTest::newRow("begin of the issuer") << "GitHub" << "alice" << "git" << 1.0;
    QTest::newRow("whole issuer") << "GitHub" << "alice" << "github" << 1.0;
    QTest::newRow("whole name") << "GitHub" << "alice" << "GitHub:alice" << 1.0;
    QTest::newRow("begin of the user") << "GitHub" << "alice" << "ali" << 0.8;
    QTest::newRow("within the issuer") << "GitHub" << "alice" << "hub" << 0.7;
    QTest::newRow("within the user") << "GitHub" << "alice" << "ice" << 0.7;
    QTest::newRow("other case") << "GitHub" << "alice" << "GIT" << 1.0;
    QTest::newRow("no issuer") << "" << "alice" << "ali" << 1.0;
    QTest::newRow("not at all") << "GitHub" << "alice" << "gitlab" << 0.0;
    QTest::newRow("another letter") << "Żabka" << "ewa" << "żab" << 1.0;
}

void TestMatchProvider::testFindsAccount()
{
    QFETCH(QString, issuer);
    QFETCH(QString, user);
    QFETCH(QString, query);
    QFETCH(double, relevance);
    const OathCredential credential = account(issuer, user);

    QCOMPARE(isFoundBy(credential, query), relevance > 0);
    const RunnerMatches matches = findMatches(query, {key({credential})}, OathSettings());
    QCOMPARE(matches.size(), relevance > 0 ? 1 : 0);
    if (relevance > 0) {
        QCOMPARE(matches.first().relevance, relevance);
    }

    // The period in front of the name is not what the user looks for
    if (!issuer.isEmpty() && relevance == 1.0 && query != "GitHub:alice") {
        QCOMPARE(findMatches(query, {key({account(issuer, user, "60/")})}, OathSettings()).first().relevance, 0.9);
    }
}

void TestMatchProvider::testShowsAccount()
{
    const RunnerMatches matches = findMatches("git", {key({account("GitHub", "alice")})}, OathSettings());

    QCOMPARE(matches.size(), 1);
    const RunnerMatch &match = matches.first();
    QCOMPARE(match.id, "yubikey_28b5c0b54ccb10db_GitHub:alice");  // KRunner remembers how often it was used
    QCOMPARE(match.text, "GitHub (alice)");
    QCOMPARE(match.iconName, "yubikey-oath");
    QCOMPARE(match.categoryRelevance, 100);
    QCOMPARE(match.properties["subtext"], "YubiKey OATH TOTP/HOTP");
}

void TestMatchProvider::testShowsCode_data()
{
    QTest::addColumn<bool>("showCode");
    QTest::addColumn<bool>("requiresTouch");
    QTest::addColumn<QString>("code");
    QTest::addColumn<QString>("text");

    QTest::newRow("code") << true << false << "123456" << "GitHub (alice) - 123456";
    QTest::newRow("not known yet") << true << false << "" << "GitHub (alice)";
    QTest::newRow("touch") << true << true << "" << "GitHub (alice) 👆";
    QTest::newRow("touch, but still known") << true << true << "123456" << "GitHub (alice) 👆";
    QTest::newRow("not wanted") << false << false << "123456" << "GitHub (alice)";
    QTest::newRow("not wanted, touch") << false << true << "" << "GitHub (alice)";
}

void TestMatchProvider::testShowsCode()
{
    QFETCH(bool, showCode);
    OathCredential credential = account("GitHub", "alice");
    credential.requiresTouch = *static_cast<bool *>(QTest::qData("requiresTouch", QMetaType::Bool));
    credential.code = *static_cast<QString *>(QTest::qData("code", QMetaType::QString));
    OathSettings settings;
    settings.setShowCode(showCode);

    const RunnerMatches matches = findMatches("git", {key({credential})}, settings);

    QCOMPARE(matches.size(), 1);
    QTEST(matches.first().text, "text");
}

void TestMatchProvider::testOffersOtherActions()
{
    const QList<RunnerKey> keys{key({account("GitHub", "alice")})};
    OathSettings settings;

    settings.setPrimaryAction(OathSettings::EnumPrimaryAction::Copy);
    QCOMPARE(actions(findMatches("git", keys, settings).value(0)), QStringList({"type", "delete"}));
    settings.setPrimaryAction(OathSettings::EnumPrimaryAction::Type);
    QCOMPARE(actions(findMatches("git", keys, settings).value(0)), QStringList({"copy", "delete"}));
}

void TestMatchProvider::testOffersToAddAccount_data()
{
    QTest::addColumn<QString>("query");
    QTest::addColumn<bool>("isOffered");

    QTest::newRow("add") << "add" << true;
    QTest::newRow("oath") << "oath" << true;
    QTest::newRow("totp") << "totp" << true;
    QTest::newRow("hotp") << "hotp" << true;
    QTest::newRow("other case") << "TOTP" << true;
    QTest::newRow("one of several words") << "add  GitHub" << true;
    QTest::newRow("last of several words") << "new totp" << true;
    QTest::newRow("address") << "address" << false;
    QTest::newRow("loathe") << "loathe" << false;
    QTest::newRow("begin of a keyword") << "tot" << false;
}

void TestMatchProvider::testOffersToAddAccount()
{
    QFETCH(QString, query);

    QTEST(texts(findMatches(query, {key()}, OathSettings())).contains("Add OATH to My key"), "isOffered");
}

void TestMatchProvider::testShowsWhereToAddAccount()
{
    RunnerKey other = key({}, DeviceState::Disconnected);
    other.publicId = "dev_0011223344556677";
    other.name = "Other key";

    const RunnerMatches matches = findMatches("totp", {key(), other}, OathSettings());

    QCOMPARE(texts(matches), QStringList({"Add OATH to My key", "Add OATH to Other key"}));
    QCOMPARE(matches[0].id, "add-oath-to-20252879");
    QCOMPARE(matches[0].iconName, DeviceModel::nitrokey3().iconName());
    QCOMPARE(matches[0].relevance, 1.0);
    QCOMPARE(matches[0].properties["subtext"], "Device is connected - ready to add");
    QCOMPARE(matches[1].id, "add-oath-to-dev_0011223344556677");
    QCOMPARE(matches[1].relevance, 0.8);
    QCOMPARE(matches[1].properties["subtext"], "Device offline - will wait for connection");
    for (const RunnerMatch &match : matches) {
        QCOMPARE(match.categoryRelevance, 50);
        QCOMPARE(actions(match), QStringList());
    }
}

void TestMatchProvider::testAsksForPassword()
{
    RunnerKey locked = key();
    locked.isLocked = true;

    const RunnerMatches matches = findMatches("git", {locked}, OathSettings());

    QCOMPARE(texts(matches), QStringList("YubiKey password required: My key"));
    QCOMPARE(matches[0].id, "yubikey_password_error_28b5c0b54ccb10db");
    QCOMPARE(matches[0].iconName, "yubikey-oath");
    QCOMPARE(matches[0].categoryRelevance, 100);
    QCOMPARE(matches[0].relevance, 1.0);
    QCOMPARE(matches[0].properties["subtext"], "Device: 28b5c0b5... - Click to enter password");
    QCOMPARE(actions(matches[0]), QStringList());

    // The password may still come from KWallet
    locked.state = DeviceState::Authenticating;
    QCOMPARE(texts(findMatches("git", {locked}, OathSettings())), QStringList());
    locked.state = DeviceState::Disconnected;
    QCOMPARE(texts(findMatches("git", {locked}, OathSettings())), QStringList());
}

void TestMatchProvider::testNeedsTwoLetters()
{
    RunnerKey locked = key({account("GitHub", "alice")});
    locked.isLocked = true;

    QCOMPARE(findMatches("g", {locked}, OathSettings()).size(), 0);
    QCOMPARE(findMatches("", {locked}, OathSettings()).size(), 0);
    QCOMPARE(findMatches("gi", {locked}, OathSettings()).size(), 2);
}

void TestMatchProvider::testFindsTargetAgain_data()
{
    QTest::addColumn<QString>("user");

    QTest::newRow("usual") << "alice";
    QTest::newRow("underscores") << "_alice_b_";
    QTest::newRow("colons and slashes") << "a:b/c:d";
    QTest::newRow("spaces and other letters") << "Łukasz 👆 Ż";
    QTest::newRow("longer than another name") << "alicealice";
    QTest::newRow("looks like the ID of a password") << "yubikey_password_error_28b5c0b54ccb10db";
}

void TestMatchProvider::testFindsTargetAgain()
{
    QFETCH(QString, user);
    const QList<OathCredential> accounts{account("add", "alice"), account("add", user, "60/")};
    RunnerKey first = key(accounts);
    RunnerKey second = key(accounts);
    second.id = "0011223344556677";
    second.publicId = "dev_0011223344556677";
    first.isLocked = second.isLocked = true;
    const QList<RunnerKey> keys{first, second};
    using Kind = RunnerTarget::Kind;

    QList<RunnerTarget> targets;
    const RunnerMatches matches = findMatches("add", keys, OathSettings());
    for (const RunnerMatch &match : matches) {
        // After the search, the key can have been unplugged
        const std::optional<RunnerTarget> target = findTarget(match.id, {key({}, DeviceState::Disconnected), second});
        QVERIFY(target);
        targets << *target;
    }

    QCOMPARE(targets.size(), 8);
    for (const RunnerKey &expected : keys) {
        QVERIFY(targets.contains(RunnerTarget{.kind = Kind::NewAccount, .keyId = expected.id}));
        QVERIFY(targets.contains(RunnerTarget{.kind = Kind::Password, .keyId = expected.id}));
        QVERIFY(targets.contains(RunnerTarget{.kind = Kind::Account, .keyId = expected.id, .accountName = "add:alice"}));
        QVERIFY(targets.contains(RunnerTarget{.kind = Kind::Account, .keyId = expected.id, .accountName = "60/add:" + user}));
    }
}

void TestMatchProvider::testRefusesUnknownTarget_data()
{
    QTest::addColumn<QString>("id");

    QTest::newRow("nothing") << "";
    QTest::newRow("another key") << "yubikey_0011223344556677_GitHub:alice";
    QTest::newRow("another key for an account") << "add-oath-to-1";
    QTest::newRow("another key for a password") << "yubikey_password_error_0011223344556677";
    QTest::newRow("no account") << "yubikey_28b5c0b54ccb10db_";
    QTest::newRow("something else") << "GitHub:alice";
}

void TestMatchProvider::testRefusesUnknownTarget()
{
    QFETCH(QString, id);

    QVERIFY(!findTarget(id, {key({account("GitHub", "alice")})}));
}

QTEST_GUILESS_MAIN(TestMatchProvider)
#include "test_match_provider.moc"
