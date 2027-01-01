/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <KCModule>
#include <KCModuleLoader>
#include <KPluginMetaData>
#include <KPluginModel>
#include <KRunner/RunnerManager>

#include <QAccessible>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QSettings>
#include <QStandardPaths>
#include <QTest>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <memory>

#include "fakes/fake_notifications.h"
#include "fakes/fake_wallet.h"
#include "fakes/old_daemon.h"
#include "helpers/daemon_process.h"
#include "helpers/private_session.h"

using YubiKeyOath::Shared::DeviceState;

namespace {

const QString NAME = QStringLiteral("YubiKey 5 NFC");  ///< of the key in fake_pcsc.cpp
const QString PASSWORD = QStringLiteral("password");
/// Only for a key that is plugged in
const QString COMES_BACK = QStringLiteral("It is still plugged in, so it will then be in the list again as a new key.");

} // namespace

/**
 * @brief The settings window, opened like KRunner does it and used like somebody who cannot see it
 *
 * The daemon is the finished one, in a process of its own.
 */
class TestKcm : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        qputenv("QT_QUICK_BACKEND", "software");
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.desktop");  // or else it depends on the desktop
    }

private Q_SLOTS:
    void initTestCase()
    {
        QVERIFY(m_session.start());
        QVERIFY(m_session.offer<FakeNotifications>());
        m_wallet = m_session.offer<FakeWallet>();
        QVERIFY(m_wallet);
        QAccessible::setActive(true);
        QCoreApplication::addLibraryPath(PLUGIN_DIR);
        m_file = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)).filePath("yubikey-oathrc");
    }

    void init()
    {
        QFile::remove(m_file);
        m_wallet->clear();
        // Also every mistake in the QML files
        QTest::failOnWarning(QRegularExpression("qrc:|QML|kcm|There is no"));
    }

    void cleanup()
    {
        m_window.reset();
        m_daemon.reset();
    }

    void testShowsDefaults()
    {
        openWindow();

        QCOMPARE(shownSettings(), DEFAULTS);
        QVERIFY(!isEnabled("Only when multiple devices connected"));
        QVERIFY(!isEnabled("Reconnect timeout:"));
        QVERIFY(!m_module->needsSave());
        QTRY_VERIFY(m_module->representsDefaults());
    }

    /// The file is one that version 2.6.0 has written
    void testShowsSettings()
    {
        writeFile("[General]\n"
                  "DeviceReconnectTimeout=120\n"
                  "EnableCredentialsCache=true\n"
                  "NotificationExtraTime=20\n"
                  "PrimaryAction=type\n"
                  "ShowCode=true\n"
                  "ShowDeviceName=true\n"
                  "ShowDeviceNameOnlyWhenMultiple=false\n"
                  "ShowNotifications=false\n"
                  "ShowUsername=false\n"
                  "TouchTimeout=0\n");

        openWindow();

        QCOMPARE(shownSettings(), CHANGED);
        QVERIFY(findText("As long as the key waits"));
        QVERIFY(!m_module->needsSave());
    }

    void testSavesSettings()
    {
        openWindow();

        for (const char *const option : {"Show system notifications", "Display username in credential names", "Display code if no touch required",
                                         "Display device name", "Only when multiple devices connected",
                                         "Keep data about available codes for searching"}) {
            press(QAccessible::CheckBox, option);
        }
        enterNumber("Reconnect timeout:", "120");
        enterNumber("Extra notification time:", "20");
        enterNumber("Touch timeout:", "0");
        focus(QAccessible::ComboBox, "Primary action:");
        QTest::keyClick(m_view, Qt::Key_Down);
        QCOMPARE(shownSettings(), CHANGED);
        QVERIFY(m_module->needsSave());
        m_module->save();

        QVERIFY(!m_module->needsSave());
        QCOMPARE(saved("DeviceReconnectTimeout"), "120");
        QCOMPARE(saved("EnableCredentialsCache"), "true");
        QCOMPARE(saved("NotificationExtraTime"), "20");
        QCOMPARE(saved("PrimaryAction"), "type");
        QCOMPARE(saved("ShowCode"), "true");
        QCOMPARE(saved("ShowDeviceName"), "true");
        QCOMPARE(saved("ShowDeviceNameOnlyWhenMultiple"), "false");
        QCOMPARE(saved("ShowNotifications"), "false");
        QCOMPARE(saved("ShowUsername"), "false");
        QCOMPARE(saved("TouchTimeout"), "0");
    }

    void testOffersOptionsOnlyIfTheyMatter()
    {
        writeFile("[General]\nShowDeviceName=true\n");
        openWindow();
        QVERIFY(isEnabled("Only when multiple devices connected"));
        QVERIFY(!isEnabled("Reconnect timeout:"));

        press(QAccessible::CheckBox, "Display device name");
        press(QAccessible::CheckBox, "Keep data about available codes for searching");

        QVERIFY(!isEnabled("Only when multiple devices connected"));
        QVERIFY(isEnabled("Reconnect timeout:"));

        m_module->defaults();

        QVERIFY(!isEnabled("Reconnect timeout:"));
    }

    void testGoesBackToDefaults()
    {
        writeFile("[General]\nPrimaryAction=type\nShowUsername=false\nTouchTimeout=30\n");
        openWindow();
        QVERIFY(!m_module->representsDefaults());
        enterNumber("Extra notification time:", "20");

        m_module->defaults();

        QCOMPARE(shownSettings(), DEFAULTS);
        QVERIFY(m_module->needsSave());
        QTRY_VERIFY(m_module->representsDefaults());

        enterNumber("Touch timeout:", "45");
        m_module->load();

        QCOMPARE(number("Touch timeout:"), "30");
    }

    /// Who has changed them by hand needs them, and the window does not show that they would get lost
    void testKeepsSettingsThatItDoesNotShow()
    {
        writeFile("[General]\nPcscRateLimitMs=50\nPersistPortalSession=false\nShowUsername=false\n");
        openWindow();

        m_module->defaults();
        QTRY_VERIFY(m_module->representsDefaults());
        m_module->save();

        QCOMPARE(saved("PcscRateLimitMs"), "50");
        QCOMPARE(saved("PersistPortalSession"), "false");
        QCOMPARE(saved("ShowUsername"), QString());
        QVERIFY(!m_module->needsSave());
    }

    void testChangesName()
    {
        openWindowWithKey();
        QVERIFY(find(QAccessible::ListItem, NAME));

        press(QAccessible::Button, "Rename…");
        QTRY_COMPARE(text("Name:"), NAME);
        QTRY_VERIFY(hasFocus("Name:"));
        enterText("  ");
        QVERIFY(!isEnabled("Rename"));
        enterText("Work");
        QTest::keyClick(m_view, Qt::Key_Return);

        QTRY_VERIFY(find(QAccessible::ListItem, "Work"));
        QTRY_VERIFY(!isDialogOpen());
        QVERIFY(m_window->isVisible());  // the key did not get to its button "OK"
        QTRY_VERIFY(hasFocus("Rename…"));
    }

    void testShowsNameAsItIs()
    {
        openWindowWithKey();

        press(QAccessible::Button, "Rename…");
        QTRY_VERIFY(hasFocus("Name:"));
        enterText("<b>Work</b>");
        QTest::keyClick(m_view, Qt::Key_Return);

        QTRY_VERIFY(find(QAccessible::ListItem, "<b>Work</b>"));
        // Screen readers get it from the item above
        const QQuickItem *const title = findText(m_view->rootObject(), "<b>Work</b>");
        QVERIFY(title);
        QCOMPARE(title->property("textFormat"), Qt::PlainText);
    }

    void testDialogCanBeCancelled()
    {
        openWindowWithKey();

        press(QAccessible::Button, "Rename…");
        QTRY_VERIFY(hasFocus("Name:"));
        enterText("Work");
        QTest::keyClick(m_view, Qt::Key_Escape);

        QTRY_VERIFY(!isDialogOpen());
        QVERIFY(m_window->isVisible());
        QVERIFY(find(QAccessible::ListItem, NAME));
    }

    void testEntersPassword()
    {
        openWindowWithKey(PASSWORD);
        QTRY_COMPARE(status(), "Password required");

        press(QAccessible::Button, "Enter Password…");
        QTRY_VERIFY(hasFocus("Password:"));
        QVERIFY(!isEnabled("OK"));
        enterText("other");
        QTest::keyClick(m_view, Qt::Key_Return);

        QTRY_VERIFY(findText("Wrong password"));
        QVERIFY(isDialogOpen());
        QTRY_VERIFY(hasFocus("Password:"));
        QTest::keyClicks(m_view, PASSWORD);  // in place of the wrong one
        press(QAccessible::Button, "OK");

        QTRY_COMPARE(status(), "Authorized");
        QTRY_VERIFY(!isDialogOpen());
        QVERIFY(!find(QAccessible::Button, "Enter Password…"));
        QTRY_VERIFY(hasUsableFocus());
        QCOMPARE(m_wallet->password("yubikey_1234567890abcdef"), PASSWORD);
    }

    /// The user has seen it in the dialog
    void testForgetsProblemWithDialog()
    {
        openWindowWithKey(PASSWORD);
        QTRY_VERIFY(find(QAccessible::Button, "Enter Password…"));
        press(QAccessible::Button, "Enter Password…");
        QTRY_VERIFY(hasFocus("Password:"));
        enterText("other");
        QTest::keyClick(m_view, Qt::Key_Return);
        QTRY_VERIFY(findText("Wrong password"));

        press(QAccessible::Button, "Cancel");

        QTRY_VERIFY(!isDialogOpen());
        QVERIFY(!findText("Wrong password"));
    }

    void testTellsThatPasswordWasNotSaved()
    {
        const int handle = m_wallet->validHandle;
        const auto openWallet = qScopeGuard([this, handle] { m_wallet->validHandle = handle; });
        m_wallet->validHandle = -1;
        openWindowWithKey(PASSWORD);
        QTRY_VERIFY(find(QAccessible::Button, "Enter Password…"));
        press(QAccessible::Button, "Enter Password…");
        QTRY_VERIFY(hasFocus("Password:"));

        enterText(PASSWORD);
        QTest::keyClick(m_view, Qt::Key_Return);

        QTRY_VERIFY(!isDialogOpen());
        const QString problem = "The device has accepted the password, but it could not be saved in KWallet";
        QTRY_VERIFY(findText(problem));
        QCOMPARE(status(), "Authorized");
        press(QAccessible::Button, "Close");
        QTRY_VERIFY(!findText(problem));
    }

    void testChangesPassword()
    {
        openWindowWithKey();

        press(QAccessible::Button, "Set Password…");
        QTRY_VERIFY(hasFocus("New password:"));
        QVERIFY(!find(QAccessible::EditableText, "Current password:"));
        enterText(PASSWORD);
        QTest::keyClick(m_view, Qt::Key_Tab);
        skipButtonInField("Confirm password:");
        enterText("other");
        QTRY_VERIFY(findText("Passwords do not match"));
        QVERIFY(!isEnabled("Set Password"));
        enterText(PASSWORD);
        QTRY_VERIFY(!findText("Passwords do not match"));
        press(QAccessible::Button, "Set Password");
        QTRY_COMPARE(status(), "Authorized");
        QTRY_VERIFY(!isDialogOpen());

        press(QAccessible::Button, "Change Password…");
        QTRY_VERIFY(hasFocus("Current password:"));
        enterText(PASSWORD);
        press(QAccessible::CheckBox, "Remove password protection");
        QVERIFY(!isEnabled("New password:"));
        press(QAccessible::Button, "Remove Password");

        QTRY_COMPARE(status(), "Connected");
        QTRY_VERIFY(!isDialogOpen());
    }

    void testForgetsKey()
    {
        openWindowWithKey();
        m_daemon->send("unplug");
        QTRY_COMPARE(status(), "Last seen: Just now");

        press(QAccessible::Button, "Forget…");
        QTRY_VERIFY(isDialogOpen());
        QTRY_VERIFY(hasFocus("Cancel"));
        QVERIFY(!findText(COMES_BACK));
        QTest::keyClick(m_view, Qt::Key_Space);
        QTRY_VERIFY(!isDialogOpen());
        QTest::qWait(50);
        QVERIFY(find(QAccessible::ListItem, NAME));

        press(QAccessible::Button, "Forget…");
        QTRY_VERIFY(hasFocus("Cancel"));
        press(QAccessible::Button, "Forget");

        QTRY_VERIFY(!find(QAccessible::ListItem, NAME));
        QTRY_VERIFY(!isDialogOpen());
        QVERIFY(findText("No keys yet"));
        QTRY_VERIFY(hasUsableFocus());
    }

    void testForgetsPluggedInKey()
    {
        openWindowWithKey();
        press(QAccessible::Button, "Rename…");
        QTRY_VERIFY(hasFocus("Name:"));
        enterText("My key");
        QTest::keyClick(m_view, Qt::Key_Return);
        QTRY_VERIFY(find(QAccessible::ListItem, "My key"));
        QTRY_VERIFY(!isDialogOpen());

        press(QAccessible::Button, "Forget…");
        QTRY_VERIFY(hasFocus("Cancel"));
        QVERIFY(findText(COMES_BACK));
        press(QAccessible::Button, "Forget");

        QTRY_VERIFY(find(QAccessible::ListItem, NAME));
        QVERIFY(!find(QAccessible::ListItem, "My key"));
        QTRY_VERIFY(!isDialogOpen());
        QTRY_VERIFY(hasUsableFocus());
    }

    /// It stays usable, because nothing waits for the key
    void testWorksWhileKeyIsInUse()
    {
        openWindowWithKey();
        QVERIFY(m_daemon->useKey());
        press(QAccessible::Button, "Set Password…");
        QTRY_VERIFY(hasFocus("New password:"));
        enterText(PASSWORD);
        QTest::keyClick(m_view, Qt::Key_Tab);
        skipButtonInField("Confirm password:");
        enterText(PASSWORD);

        QTest::keyClick(m_view, Qt::Key_Return);

        QTRY_VERIFY(!isEnabled("Set Password"));
        press(QAccessible::Button, "Cancel");
        QTRY_VERIFY(!isDialogOpen());
        QTRY_VERIFY(hasUsableFocus());
        QVERIFY(!isEnabled("Forget…"));
        press(QAccessible::CheckBox, "Show system notifications");
        QVERIFY(m_module->needsSave());
        m_daemon->send("release");
        QTRY_COMPARE(status(), "Authorized");
        QTRY_VERIFY(isEnabled("Forget…"));
    }

    /// The user could not see where the focus is, because the dialog is in front of it
    void testKeepsFocusInDialog()
    {
        openWindowWithKey();
        m_daemon->send("add other key");
        const QString otherName = NAME + " 2";
        QTRY_VERIFY(find(QAccessible::ListItem, otherName));
        QVERIFY(m_daemon->useKey());
        press(QAccessible::Button, "Set Password…");
        QTRY_VERIFY(hasFocus("New password:"));
        enterText(PASSWORD);
        QTest::keyClick(m_view, Qt::Key_Tab);
        skipButtonInField("Confirm password:");
        enterText(PASSWORD);
        QTest::keyClick(m_view, Qt::Key_Return);
        QTRY_VERIFY(!isEnabled("Set Password"));  // so there is no control with the focus now

        QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(
            DaemonProcess::SERVICE, "/pl/jkolo/yubikey/oath/devices/dev_fedcba0987654321", DaemonProcess::DEVICE, "Forget"));

        QTRY_VERIFY(!find(QAccessible::ListItem, otherName));
        QTest::qWait(300);
        const QQuickItem *item = m_view->quickWindow()->activeFocusItem();
        while (item && !item->inherits("QQuickOverlay")) {
            item = item->parentItem();
        }
        QVERIFY(item);
        m_daemon->send("release");
        QTRY_VERIFY(!isDialogOpen());
    }

    void testClosesDialogWithKey()
    {
        openWindowWithKey();
        press(QAccessible::Button, "Rename…");
        QTRY_VERIFY(hasFocus("Name:"));

        DaemonProcess::call("pl.jkolo.yubikey.oath.Device", "Forget", {});

        QTRY_VERIFY(!isDialogOpen());
    }

    void testTellsThatDaemonIsGone()
    {
        openWindowWithKey();
        press(QAccessible::Button, "Rename…");
        QTRY_VERIFY(hasFocus("Name:"));

        m_daemon.reset();

        QTRY_VERIFY(findText("The background service does not answer, so your keys are missing here."));
        QVERIFY(!find(QAccessible::ListItem, NAME));
        QTRY_VERIFY(hasUsableFocus());
        m_daemon = std::make_unique<DaemonProcess>();
        QVERIFY(m_daemon->start());
        QTRY_VERIFY(findText("No keys yet"));
        QVERIFY(!findText("The background service does not answer, so your keys are missing here."));
    }

    /// The daemon can take long, for example until the user has unlocked KWallet
    void testWaitsForDaemon()
    {
        auto *const daemon = m_session.offer<OldDaemon>();
        QVERIFY(daemon);
        const auto end = qScopeGuard(&OldDaemon::stop);
        daemon->isBusy = true;

        openWindow();

        QVERIFY(findText("Loading…"));
        QVERIFY(!findText("No keys yet"));
        daemon->isBusy = false;
        QTRY_VERIFY(find(QAccessible::ListItem, "Work"));
        QVERIFY(!findText("Loading…"));
    }

    /// After an update, until the user logs in again
    void testTellsAboutOldDaemon()
    {
        QVERIFY(m_session.offer<OldDaemon>());
        const auto end = qScopeGuard(&OldDaemon::stop);

        openWindow();

        QTRY_VERIFY(find(QAccessible::ListItem, "Work"));
        QTRY_VERIFY(findText("The background service is still the one from before the update. Log in again to change your keys here."));
        QVERIFY(!isEnabled("Rename…"));
        QVERIFY(!isEnabled("Forget…"));
    }

private:
    /// What is only there to read, and may have the same name as a control
    static inline const QList<QAccessible::Role> TEXTS{QAccessible::StaticText, QAccessible::Heading, QAccessible::Dialog};
    static inline const QVariantMap DEFAULTS{
        {"Reconnect timeout:", "30"},
        {"Keep data about available codes for searching", false},
        {"Extra notification time:", "15"},
        {"Primary action:", "Copy to clipboard"},
        {"Display code if no touch required", false},
        {"Display device name", false},
        {"Only when multiple devices connected", true},
        {"Show system notifications", true},
        {"Display username in credential names", true},
        {"Touch timeout:", "10"},
    };
    static inline const QVariantMap CHANGED{
        {"Reconnect timeout:", "120"},
        {"Keep data about available codes for searching", true},
        {"Extra notification time:", "20"},
        {"Primary action:", "Type code"},
        {"Display code if no touch required", true},
        {"Display device name", true},
        {"Only when multiple devices connected", false},
        {"Show system notifications", false},
        {"Display username in credential names", false},
        {"Touch timeout:", "0"},
    };

    void writeFile(const QByteArray &text) const
    {
        QFile file(m_file);
        QVERIFY(file.open(QFile::WriteOnly));
        file.write(text);
    }

    [[nodiscard]] QString saved(const QString &key) const
    {
        // KConfig writes the group "General" like every other, QSettings reads it as the one without a name
        return QSettings(m_file, QSettings::IniFormat).value(key).toString();
    }

    /// Shows the module in the same kind of window as PluginDelegate::configure() in kcmutils
    void openWindow()
    {
        KPluginModel runners;
        runners.addPlugins(KRunner::RunnerManager::runnerMetaDataList(), QString());
        const KPluginMetaData description = runners.findConfigForPluginId("krunner_yubikey");
        QVERIFY2(description.fileName().startsWith(PLUGIN_DIR), qPrintable(description.fileName()));

        m_window = std::make_unique<QDialog>();
        auto *const layout = new QVBoxLayout(m_window.get());
        m_module = KCModuleLoader::loadModule(description, m_window.get());
        layout->addWidget(m_module->widget());
        auto *const buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, m_window.get());
        connect(buttons, &QDialogButtonBox::accepted, m_window.get(), &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, m_window.get(), &QDialog::reject);
        layout->addWidget(buttons);
        m_module->load();
        m_window->show();
        m_window->activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(m_window.get()));
        m_view = m_module->widget()->findChild<QQuickWidget *>();
        QVERIFY(m_view);
        m_view->setFocus();
        QTRY_VERIFY(find(QAccessible::CheckBox, "Show system notifications"));
    }

    void openWindowWithKey(const QString &password = {})
    {
        m_daemon = std::make_unique<DaemonProcess>();
        QVERIFY(m_daemon->start());
        m_daemon->send(password.isEmpty() ? QByteArray("plug in") : "plug in " + password.toUtf8());
        QTRY_COMPARE(DaemonProcess::state(), DeviceState::Ready);
        openWindow();
        QTRY_VERIFY(find(QAccessible::ListItem, NAME));
    }

    /// Qt does not give away the names of password fields, only their descriptions
    [[nodiscard]] static QString nameOf(const QAccessibleInterface *item)
    {
        return item->text(item->state().passwordEdit ? QAccessible::Description : QAccessible::Name);
    }

    /// @return The first visible one that fits
    [[nodiscard]] QAccessibleInterface *find(const std::function<bool(QAccessibleInterface *)> &fits, QAccessibleInterface *parent = nullptr) const
    {
        if (!parent) {
            parent = QAccessible::queryAccessibleInterface(m_window.get());
        }
        for (int i = 0; i < parent->childCount(); ++i) {
            QAccessibleInterface *const child = parent->child(i);
            if (!child || child->state().invisible) {
                continue;
            }
            if (fits(child)) {
                return child;
            }
            if (QAccessibleInterface *const found = find(fits, child)) {
                return found;
            }
        }
        return nullptr;
    }

    [[nodiscard]] QAccessibleInterface *find(QAccessible::Role role, const QString &name) const
    {
        return find([role, &name](QAccessibleInterface *item) { return item->role() == role && nameOf(item) == name; });
    }

    /// @return An item that the user can reach with the keyboard
    [[nodiscard]] QAccessibleInterface *control(const QString &name) const
    {
        return find([&name](QAccessibleInterface *item) { return item->state().focusable && nameOf(item) == name; });
    }

    [[nodiscard]] bool findText(const QString &text) const
    {
        return find([&text](QAccessibleInterface *item) { return nameOf(item) == text; }) != nullptr;
    }

    /// @return What draws the text, even if screen readers do not get it
    [[nodiscard]] static const QQuickItem *findText(const QQuickItem *parent, const QString &text)
    {
        for (const QQuickItem *const child : parent->childItems()) {
            if (child->inherits("QQuickText") && child->property("text") == text) {
                return child;
            }
            if (const QQuickItem *const found = findText(child, text)) {
                return found;
            }
        }
        return nullptr;
    }

    [[nodiscard]] QString status() const
    {
        const QAccessibleInterface *const key = find([](QAccessibleInterface *item) { return item->role() == QAccessible::ListItem; });
        return key ? key->text(QAccessible::Description) : QString();
    }

    [[nodiscard]] bool isDialogOpen() const
    {
        return find([](QAccessibleInterface *item) { return item->role() == QAccessible::Dialog; }) != nullptr;
    }

    [[nodiscard]] bool isEnabled(const QString &name) const
    {
        const QAccessibleInterface *const item = find([&name](QAccessibleInterface *candidate) {
            return !TEXTS.contains(candidate->role()) && nameOf(candidate) == name;
        });
        if (!item) {
            qWarning("There is no \"%s\"", qPrintable(name));
        }
        return item && !item->state().disabled;
    }

    [[nodiscard]] bool hasFocus(const QString &name) const
    {
        const QAccessibleInterface *const item = control(name);
        const auto *const quickItem = item ? qobject_cast<QQuickItem *>(item->object()) : nullptr;
        return quickItem && quickItem->hasActiveFocus();
    }

    /// @return Whether somebody without a mouse can go on from here
    [[nodiscard]] bool hasUsableFocus() const
    {
        return find([](QAccessibleInterface *item) {
            const auto *const quickItem = qobject_cast<QQuickItem *>(item->object());
            return quickItem && quickItem->hasActiveFocus() && quickItem->activeFocusOnTab() && !item->state().disabled;
        }) != nullptr;
    }

    void press(QAccessible::Role role, const QString &name) const
    {
        QAccessibleInterface *const item = find(role, name);
        QVERIFY2(item, qPrintable("There is no " + name));
        QVERIFY2(!item->state().disabled, qPrintable(name + " cannot be used"));
        auto *const quickItem = qobject_cast<QQuickItem *>(item->object());
        if (quickItem && quickItem->activeFocusOnTab()) {
            quickItem->forceActiveFocus(Qt::MouseFocusReason);  // like a click
        }
        QAccessibleActionInterface *const actions = item->actionInterface();
        QVERIFY(actions);
        const QString toggle = QAccessibleActionInterface::toggleAction();
        actions->doAction(actions->actionNames().contains(toggle) ? toggle : QAccessibleActionInterface::pressAction());
    }

    void focus(QAccessible::Role role, const QString &name) const
    {
        QAccessibleInterface *const item = find(role, name);
        QVERIFY2(item, qPrintable("There is no " + name));
        auto *const quickItem = qobject_cast<QQuickItem *>(item->object());
        QVERIFY(quickItem);
        quickItem->forceActiveFocus(Qt::TabFocusReason);
    }

    /// Replaces what the field with the focus contains
    void enterText(const QString &text) const
    {
        QTest::keyClick(m_view, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClicks(m_view, text);
    }

    void enterNumber(const QString &name, const QString &text) const
    {
        focus(QAccessible::SpinBox, name);
        enterText(text);
        QTest::keyClick(m_view, Qt::Key_Tab);
    }

    [[nodiscard]] QString text(const QString &name) const
    {
        const QAccessibleInterface *const item = control(name);
        return item ? item->text(QAccessible::Value) : QString();
    }

    [[nodiscard]] QString number(const QString &name) const
    {
        const QAccessibleInterface *const item = find(QAccessible::SpinBox, name);
        return item && item->object() ? item->object()->property("displayText").toString() : QString();
    }

    /// Some fields contain a button that the user can reach with the keyboard
    void skipButtonInField(const QString &next) const
    {
        if (!hasFocus(next)) {
            QTest::keyClick(m_view, Qt::Key_Tab);
        }
        QVERIFY(hasFocus(next));
    }

    [[nodiscard]] QVariantMap shownSettings() const
    {
        QVariantMap settings;
        for (const QString &name : DEFAULTS.keys()) {
            if (const QAccessibleInterface *const box = find(QAccessible::CheckBox, name)) {
                settings.insert(name, static_cast<bool>(box->state().checked));
            } else if (const QAccessibleInterface *const list = find(QAccessible::ComboBox, name)) {
                settings.insert(name, list->object()->property("displayText"));
            } else if (find(QAccessible::SpinBox, name)) {
                settings.insert(name, number(name));
            }
        }
        return settings;
    }

    PrivateSession m_session;
    FakeWallet *m_wallet = nullptr;
    QString m_file;
    std::unique_ptr<DaemonProcess> m_daemon;
    std::unique_ptr<QDialog> m_window;
    KCModule *m_module = nullptr;  ///< belongs to the window
    QQuickWidget *m_view = nullptr;
};

QTEST_MAIN(TestKcm)

#include "test_kcm.moc"
