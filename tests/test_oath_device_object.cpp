/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <KMessageWidget>
#include <QApplication>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingReply>
#include <QDBusServer>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMutex>
#include <QPushButton>
#include <QSemaphore>
#include <QTest>
#include <QThread>
#include <QThreadPool>

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <stop_token>
#include <thread>

#include "daemon/actions/oath_action_coordinator.h"
#include "daemon/config/daemon_configuration.h"
#include "daemon/dbus/credential_object_manager.h"
#include "daemon/dbus/oath_device_object.h"
#include "daemon/infrastructure/pcsc_worker_pool.h"
#include "daemon/notification/dbus_notification_manager.h"
#include "daemon/services/credential_service.h"
#include "daemon/services/device_lifecycle_service.h"
#include "daemon/services/oath_service.h"
#include "daemon/services/password_service.h"
#include "daemon/storage/secret_storage.h"
#include "daemon/ui/add_credential_dialog.h"
#include "daemon/utils/credential_id_encoder.h"
#include "mocks/mock_daemon_configuration.h"
#include "mocks/mock_oath_database.h"
#include "mocks/mock_oath_device.h"
#include "mocks/mock_oath_device_manager.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString DEVICE_ID = QStringLiteral("1234567890ABCDEF");
const QString DEVICE_PATH = QStringLiteral("/pl/jkolo/yubikey/oath/devices/12345678");
const QString CLIENT = QStringLiteral("test-client");
const QString NAME = QStringLiteral("GitHub:user");
const QString SECRET = QStringLiteral("JBSWY3DPEHPK3PXP");

const QString SAVED_NOTIFICATION = QStringLiteral("Credential 'GitHub:user' has been added successfully");

QStringList notifications;  ///< text of every desktop notification
std::function<bool()> checkPassword;  ///< what a worker does to save or change a password

} // namespace

// ============================================================================
// Link-time stand-ins for oath_service.cpp, credential_object_manager.cpp and
// dbus_notification_manager.cpp
//
// The real OathService reaches for PC/SC, KWallet and the desktop portal in its constructor.
// AddCredential only needs it for the device manager and to forward to CredentialService, which
// is the real one here. Notifications stay off the desktop of whoever runs this test.
// ============================================================================

namespace YubiKeyOath {
namespace Daemon {

OathService::OathService(QObject *parent)
    : QObject(parent)
    , m_deviceManager(std::make_unique<MockOathDeviceManager>())
    , m_database(std::make_unique<MockOathDatabase>())
{
    m_credentialService = std::make_unique<CredentialService>(m_deviceManager.get(), m_database.get(),
                                                              new MockDaemonConfiguration(this));

    // The daemon only has a D-Bus object for a key it knows
    m_database->addDevice(DEVICE_ID, QStringLiteral("Test key"), false);
}

OathService::~OathService() = default;

AddCredentialResult OathService::addCredential(const QString &deviceId, const QString &name,
                                               const QString &secret, const QString &type,
                                               const QString &algorithm, int digits, int period,
                                               int counter, bool requireTouch)
{
    return m_credentialService->addCredential(deviceId, name, secret, type, algorithm,
                                              digits, period, counter, requireTouch);
}

OathDevice *OathService::getDevice(const QString &deviceId) { return m_deviceManager->getDevice(deviceId); }
QList<DeviceInfo> OathService::listDevices() { return {}; }
QDateTime OathService::getDeviceLastSeen(const QString &) const { return {}; }
bool OathService::setDeviceName(const QString &, const QString &) { return false; }
bool OathService::savePassword(const QString &, const QString &) { return checkPassword(); }
bool OathService::changePassword(const QString &, const QString &, const QString &) { return checkPassword(); }
void OathService::forgetDevice(const QString &) {}
void OathService::onCredentialCacheFetched(const QString &, const QList<OathCredential> &) {}
void OathService::onReconnectStarted(const QString &) {}
void OathService::onReconnectCompleted(const QString &, bool) {}
void OathService::onConfigurationChanged() {}

CredentialObjectManager::CredentialObjectManager(QString deviceId, QString devicePath, OathService *service,
                                                 QDBusConnection connection, QObject *parent)
    : QObject(parent)
    , m_deviceId(std::move(deviceId))
    , m_devicePath(std::move(devicePath))
    , m_service(service)
    , m_connection(std::move(connection))
{
}

CredentialObjectManager::~CredentialObjectManager() = default;

OathCredentialObject *CredentialObjectManager::addCredential(const OathCredential &) { return nullptr; }
void CredentialObjectManager::removeCredential(const QString &) {}
OathCredentialObject *CredentialObjectManager::getCredential(const QString &) const { return nullptr; }
QStringList CredentialObjectManager::credentialPaths() const { return {}; }
void CredentialObjectManager::updateCredentials() {}
void CredentialObjectManager::removeAllCredentials() {}
QVariantMap CredentialObjectManager::getManagedObjects() const { return {}; }

DBusNotificationManager::DBusNotificationManager(QObject *parent)
    : QObject(parent)
{
}

DBusNotificationManager::~DBusNotificationManager() = default;

uint DBusNotificationManager::showNotification(const QString &, uint, const QString &, const QString &,
                                               const QString &body, const QStringList &, const QVariantMap &, int)
{
    notifications.append(body);
    return 1;
}

uint DBusNotificationManager::updateNotification(uint, const QString &, const QString &, const QVariantMap &, int) { return 0; }
void DBusNotificationManager::closeNotification(uint) {}
bool DBusNotificationManager::isAvailable() const { return true; }
void DBusNotificationManager::onActionInvoked(uint, const QString &) {}
void DBusNotificationManager::onNotificationClosed(uint, uint) {}

} // namespace Daemon
} // namespace YubiKeyOath

namespace {

/// Records how the key is used. Like a real one, it serves one request at a time.
class RecordingDevice : public MockOathDevice
{
public:
    using MockOathDevice::MockOathDevice;

    Result<void> addCredential(const OathCredentialData &data, IfExists ifExists,
                               const std::stop_token &cancelled) override
    {
        ++requests;
        usedOnGuiThread = QThread::currentThread() == qApp->thread();
        const QMutexLocker waitUntilFree(&busy);
        const Result<void> result = MockOathDevice::addCredential(data, ifExists, cancelled);
        if (result.isSuccess()) {
            ++writes;
            QMutexLocker(&writing).unlock();
        }
        return result;
    }

    std::atomic<int> requests = 0;
    std::atomic<int> writes = 0;
    std::atomic<bool> usedOnGuiThread = false;
    QMutex busy;     ///< locked by a test for as long as something else uses the key
    QMutex writing;  ///< locked by a test for as long as a write should take
};

using UserAction = void (*)(AddCredentialDialog *);

} // namespace

/**
 * @brief Tests OathDeviceObject::AddCredential and the dialog it opens
 *
 * KRunner sends an empty name and secret to make the daemon open the "add credential" dialog, also
 * for a key that is not plugged in. Widgets only work on the GUI thread, whereas anything that has
 * to wait for the key must stay off it. The calls go through a private peer-to-peer D-Bus
 * connection because the asynchronous path replies over D-Bus.
 */
class TestOathDeviceObject : public QObject
{
    Q_OBJECT

public:
    /// The dialog stays on top of all windows, so keep it off the desktop of whoever runs this test
    static void initMain() { qputenv("QT_QPA_PLATFORM", "offscreen"); }

private Q_SLOTS:
    void initTestCase() { qDBusRegisterMetaType<AddCredentialResult>(); }

    void init()
    {
        notifications.clear();
        m_service = std::make_unique<OathService>();
        m_server = std::make_unique<QDBusServer>();
        connect(m_server.get(), &QDBusServer::newConnection, this, [this](const QDBusConnection &connection) {
            m_object = std::make_unique<OathDeviceObject>(DEVICE_ID, DEVICE_PATH, m_service.get(), connection);
            m_object->registerObject();
        });
        QVERIFY(QDBusConnection::connectToPeer(m_server->address(), CLIENT).isConnected());
        QTRY_VERIFY(m_object);
    }

    void cleanup()
    {
        PcscWorkerPool::instance().waitForDone();
        QThreadPool::globalInstance()->waitForDone();
        delete openDialog();
        m_object.reset();
        QDBusConnection::disconnectFromPeer(CLIENT);
        m_server.reset();
        m_service.reset();
    }

    void testAddWithMissingDataOpensDialogOnGuiThread_data()
    {
        QTest::addColumn<bool>("connected");
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("secret");
        QTest::newRow("device connected") << true << QString() << QString();
        QTest::newRow("device offline") << false << QString() << QString();
        QTest::newRow("only secret missing") << true << NAME << QString();
        QTest::newRow("only name missing") << true << QString() << SECRET;
    }

    void testAddWithMissingDataOpensDialogOnGuiThread()
    {
        QFETCH(const bool, connected);
        QFETCH(const QString, name);
        QFETCH(const QString, secret);
        if (connected) {
            plugInReady(new MockOathDevice(DEVICE_ID));
        }

        const AddCredentialResult result = callAddCredential(name, secret);

        QCOMPARE(result.status, QStringLiteral("Interactive"));
        const AddCredentialDialog *const dialog = openDialog();
        QVERIFY(dialog);
        QVERIFY(dialog->isVisible());
        QVERIFY2(dialog->thread() == qApp->thread(), "The dialog was created outside the GUI thread");
    }

    void testDialogWritesOnceDeviceIsReady_data()
    {
        QTest::addColumn<bool>("pluggedInBeforeSubmitting");
        QTest::newRow("offline when submitted") << false;
        QTest::newRow("still initializing when submitted") << true;
    }

    /// A key that has just been plugged in cannot be written yet: its password is still being loaded
    void testDialogWritesOnceDeviceIsReady()
    {
        QFETCH(const bool, pluggedInBeforeSubmitting);
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        if (pluggedInBeforeSubmitting) {
            plugIn(device);
        }
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);
        if (!pluggedInBeforeSubmitting) {
            plugIn(device);
        }
        QThreadPool::globalInstance()->waitForDone();
        QCOMPARE(device->requests.load(), 0);

        makeReady(device);

        QTRY_VERIFY2(!openDialog(), "The dialog did not close, so the credential was not saved");
        QCOMPARE(device->writes.load(), 1);
        QVERIFY2(!device->usedOnGuiThread, "Waiting for the key would block the GUI thread");
        QCOMPARE(notifications, QStringList{SAVED_NOTIFICATION});
    }

    void testDialogKeepsWaitingIfDeviceIsUnplugged_data()
    {
        QTest::addColumn<bool>("pluggedInAgain");
        QTest::newRow("still unplugged") << false;
        QTest::newRow("plugged in again") << true;
    }

    /// The news that a key is ready can arrive after the key has been pulled out
    void testDialogKeepsWaitingIfDeviceIsUnplugged()
    {
        QFETCH(const bool, pluggedInAgain);
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);
        plugIn(new RecordingDevice(DEVICE_ID, this));
        deviceManager()->removeDevice(DEVICE_ID);
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        if (pluggedInAgain) {
            plugIn(device);
        }
        Q_EMIT m_service->getDeviceManager()->credentialCacheFetchedForDevice(DEVICE_ID, {});
        QThreadPool::globalInstance()->waitForDone();
        QCOMPARE(device->requests.load(), 0);

        plugInReady(device);

        QTRY_VERIFY2(!openDialog(), "The dialog did not close, so the credential was not saved");
        QCOMPARE(device->writes.load(), 1);
    }

    /// The credential has been read from the fields already, so a change would be lost without a word
    void testOnlyCancelIsUsableWhileWaiting()
    {
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);

        QTest::keyClick(dialog->windowHandle(), Qt::Key_Tab);

        QCOMPARE(dialog->focusWidget(), buttonBox(dialog)->button(QDialogButtonBox::Cancel));
    }

    void testClosingDialogCancelsWaitForDevice_data()
    {
        QTest::addColumn<UserAction>("close");
        QTest::newRow("Cancel button") << UserAction([](AddCredentialDialog *dialog) {
            const QPushButton *const cancel = buttonBox(dialog)->button(QDialogButtonBox::Cancel);
            // Click where the button is, so that anything on top of it gets the click instead
            QTest::mouseClick(dialog->windowHandle(), Qt::LeftButton, {}, cancel->mapTo(dialog, cancel->rect().center()));
        });
        QTest::newRow("Escape") << UserAction([](AddCredentialDialog *dialog) {
            QTest::keyClick(dialog->windowHandle(), Qt::Key_Escape);
        });
        QTest::newRow("window closed") << UserAction([](AddCredentialDialog *dialog) { dialog->close(); });
    }

    void testClosingDialogCancelsWaitForDevice()
    {
        QFETCH(const UserAction, close);
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        pressEnter(dialog);
        close(dialog);
        QTRY_VERIFY2(!openDialog(), "The dialog is still there and still holds the secret");

        auto *const device = new RecordingDevice(DEVICE_ID, this);
        plugInReady(device);

        QThreadPool::globalInstance()->waitForDone();
        QCOMPARE(device->requests.load(), 0);
    }

    void testClosingDialogCancelsWaitForBusyDevice()
    {
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        plugInReady(device);
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        QMutexLocker busy(&device->busy);
        pressEnter(dialog);
        QTRY_COMPARE(device->requests.load(), 1);
        dialog->close();

        busy.unlock();

        QThreadPool::globalInstance()->waitForDone();
        QCOMPARE(device->writes.load(), 0);
    }

    /// Then it is too late to cancel, so the user has to learn that the credential was saved
    void testClosingDialogDuringWriteStillReportsSuccess()
    {
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        plugInReady(device);
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        QMutexLocker writing(&device->writing);
        pressEnter(dialog);
        QTRY_COMPARE(device->writes.load(), 1);
        dialog->close();
        QTRY_VERIFY(!openDialog());

        writing.unlock();

        QTRY_COMPARE(notifications, QStringList{SAVED_NOTIFICATION});
    }

    void testDialogSavesOnlyOnce_data()
    {
        QTest::addColumn<UserAction>("submit");
        QTest::newRow("Enter twice in a text field") << UserAction([](AddCredentialDialog *dialog) {
            pressEnter(dialog);
            pressEnter(dialog);
        });
        QTest::newRow("Enter twice on the button") << UserAction([](AddCredentialDialog *dialog) {
            buttonBox(dialog)->button(QDialogButtonBox::Ok)->setFocus();
            pressEnter(dialog);
            pressEnter(dialog);
        });
        QTest::newRow("scan a QR code in between") << UserAction([](AddCredentialDialog *dialog) {
            QWidget *const field = dialog->focusWidget();
            pressEnter(dialog);
            scanButton(dialog)->setFocus();
            QTest::keyClick(dialog->windowHandle(), Qt::Key_Space);
            field->setFocus();
            pressEnter(dialog);
        });
    }

    /// While saving, an overlay keeps the mouse away from the dialog, but the keyboard still works
    void testDialogSavesOnlyOnce()
    {
        QFETCH(const UserAction, submit);
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        plugInReady(device);
        AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        QMutexLocker busy(&device->busy);

        submit(dialog);

        busy.unlock();
        QTRY_VERIFY(!openDialog());
        QThreadPool::globalInstance()->waitForDone();
        QCOMPARE(device->writes.load(), 1);
        QCOMPARE(device->requests.load(), 1);
    }

    void testDialogDoesNotOverwriteExistingCredential_data()
    {
        QTest::addColumn<int>("period");
        QTest::addColumn<QString>("nameOnKey");
        QTest::newRow("default period") << 30 << NAME;
        QTest::newRow("other period") << 60 << QStringLiteral("60/") + NAME;
    }

    void testDialogDoesNotOverwriteExistingCredential()
    {
        QFETCH(const int, period);
        QFETCH(const QString, nameOnKey);
        OathCredential existing;
        existing.originalName = nameOnKey;
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        device->setCredentials({existing});
        plugInReady(device);
        AddCredentialDialog *const dialog = openFilledDialog(period);
        QVERIFY(dialog);

        pressEnter(dialog);

        const auto *const message = dialog->findChild<KMessageWidget *>();
        QTRY_VERIFY2(message->text().contains(QStringLiteral("already exists")), qPrintable(message->text()));
        QCOMPARE(device->writes.load(), 0);

        // The dialog stays usable: typing goes to the first field, so another name can be tried
        QVERIFY(scanButton(dialog)->isEnabled());
        QTest::keyClick(dialog->windowHandle(), Qt::Key_2);
        pressEnter(dialog);
        QTRY_VERIFY(!openDialog());
        QCOMPARE(device->writes.load(), 1);
    }

    void testShowsOnlyFieldsOfChosenType()
    {
        plugInReady(new MockOathDevice(DEVICE_ID));
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);
        QCOMPARE(visibleLabels(dialog, {"Period:", "Initial Counter:"}), QStringList("Period:"));

        const QList<QComboBox *> lists = dialog->findChildren<QComboBox *>();
        for (QComboBox *const list : lists) {
            if (const int hotp = list->findText("HOTP", Qt::MatchStartsWith); hotp >= 0) {
                list->setCurrentIndex(hotp);
            }
        }

        QCOMPARE(visibleLabels(dialog, {"Period:", "Initial Counter:"}), QStringList("Initial Counter:"));
    }

    /// The overlay animates the dots itself
    void testWaitsWithoutDotsInText()
    {
        const AddCredentialDialog *const dialog = openFilledDialog();
        QVERIFY(dialog);

        pressEnter(dialog);

        QTRY_COMPARE(visibleLabels(dialog, {"Waiting for device connection", "Waiting for device connection..."}),
                     QStringList("Waiting for device connection"));
    }

    /// Unlike the dialog, such a call replaces a credential of the same name
    void testAddWithAllDataWritesToKeyOffGuiThread()
    {
        OathCredential existing;
        existing.originalName = NAME;
        auto *const device = new RecordingDevice(DEVICE_ID, this);
        device->setCredentials({existing});
        plugInReady(device);

        const AddCredentialResult result = callAddCredential(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(device->writes.load(), 1);
        QVERIFY2(!device->usedOnGuiThread, "Writing to the key blocked the GUI thread");
        QVERIFY(!openDialog());
    }

    void testAddWithAllDataFailsWhenDeviceIsOffline()
    {
        const AddCredentialResult result = callAddCredential(NAME, SECRET);

        QCOMPARE(result.status, QStringLiteral("Error"));
        QVERIFY(!openDialog());
    }

    void testAddReturnsPathOfCredential_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<int>("period");
        QTest::addColumn<QString>("nameOnKey");
        QTest::newRow("usual period") << NAME << 30 << NAME;
        QTest::newRow("other period") << NAME << 60 << QStringLiteral("60/GitHub:user");
        QTest::newRow("name too long for the key") << QString(70, QLatin1Char('x')) << 30 << QString(64, QLatin1Char('x'));
    }

    /// The daemon names the object after the credential that it finds on the key
    void testAddReturnsPathOfCredential()
    {
        QFETCH(const QString, name);
        QFETCH(const int, period);
        QFETCH(const QString, nameOnKey);
        plugInReady(new RecordingDevice(DEVICE_ID));

        const AddCredentialResult result = callAddCredential(name, SECRET, period);

        QCOMPARE(result.status, QStringLiteral("Success"));
        QCOMPARE(result.message, DEVICE_PATH + QStringLiteral("/credentials/") + CredentialIdEncoder::encode(nameOnKey));
    }

    void testObjectCanBeRemovedWhilePasswordIsChecked_data()
    {
        QTest::addColumn<QDBusMessage>("call");
        QTest::newRow("save")
            << (QDBusMessage::createMethodCall(QString(), DEVICE_PATH, QStringLiteral("pl.jkolo.yubikey.oath.DeviceSession"),
                                               QStringLiteral("SavePassword")) << QStringLiteral("password"));
        QTest::newRow("change")
            << (QDBusMessage::createMethodCall(QString(), DEVICE_PATH, QStringLiteral("pl.jkolo.yubikey.oath.Device"),
                                               QStringLiteral("ChangePassword")) << QString() << QStringLiteral("password"));
    }

    /// "Forget" deletes the object while a worker waits for the key
    void testObjectCanBeRemovedWhilePasswordIsChecked()
    {
        QFETCH(const QDBusMessage, call);
        plugInReady(new MockOathDevice(DEVICE_ID));
        QSemaphore started;
        QSemaphore keyAnswers;
        checkPassword = [&started, &keyAnswers] {
            started.release();
            keyAnswers.acquire();
            return true;
        };
        const QDBusPendingReply<bool> reply = QDBusConnection(CLIENT).asyncCall(call);
        QTRY_COMPARE(started.available(), 1);

        m_object.reset();
        keyAnswers.release();

        QTRY_VERIFY(reply.isFinished());
        QVERIFY(reply.value());
    }

    /// A worker can report a state at the moment when the key is unplugged
    void testIgnoresLateStateOfRemovedDevice()
    {
        auto *const device = new MockOathDevice(DEVICE_ID, this);
        plugInReady(device);
        m_object->connectToDevice();
        QCOMPARE(m_object->state(), static_cast<quint8>(DeviceState::Ready));

        std::jthread([device] { device->setState(DeviceState::FetchingCredentials); }).join();
        deviceManager()->removeDevice(DEVICE_ID);
        m_object->setState(static_cast<quint8>(DeviceState::Disconnected));

        QTest::qWait(50);
        QCOMPARE(m_object->state(), static_cast<quint8>(DeviceState::Disconnected));
    }

private:
    MockOathDeviceManager *deviceManager() const
    {
        return static_cast<MockOathDeviceManager *>(m_service->getDeviceManager());
    }

    void plugIn(MockOathDevice *device)
    {
        device->setState(DeviceState::Authenticating);
        deviceManager()->addDevice(device);
        // The mock hides this signal behind its own, but the daemon listens to the real one
        Q_EMIT m_service->getDeviceManager()->deviceConnected(DEVICE_ID);
    }

    /// What the daemon reports once it has loaded the password and read the credentials
    void makeReady(MockOathDevice *device)
    {
        device->setState(DeviceState::Ready);
        Q_EMIT m_service->getDeviceManager()->credentialCacheFetchedForDevice(DEVICE_ID, {});
    }

    void plugInReady(MockOathDevice *device)
    {
        plugIn(device);
        makeReady(device);
    }

    /// Calls AddCredential the way KRunner does: parameters left out here have their default values
    static AddCredentialResult callAddCredential(const QString &name, const QString &secret, int period = 0)
    {
        QDBusMessage call = QDBusMessage::createMethodCall(QString(), DEVICE_PATH,
                                                           QStringLiteral("pl.jkolo.yubikey.oath.Device"),
                                                           QStringLiteral("AddCredential"));
        call << name << secret << QString() << QString() << 0 << period << 0 << false;

        // The object under test lives on this thread, so wait with the event loop running
        const QDBusPendingReply<AddCredentialResult> reply = QDBusConnection(CLIENT).asyncCall(call);
        if (!QTest::qWaitFor([&reply] { return reply.isFinished(); }, 30'000)) {  // D-Bus itself waits 25 s
            return AddCredentialResult(QStringLiteral("No reply"));
        }
        return reply.isError() ? AddCredentialResult(reply.error().message()) : reply.value();
    }

    static AddCredentialDialog *openDialog()
    {
        const QWidgetList widgets = QApplication::topLevelWidgets();
        for (QWidget *widget : widgets) {
            if (auto *dialog = qobject_cast<AddCredentialDialog *>(widget)) {
                return dialog;
            }
        }
        return nullptr;
    }

    /// Opens the dialog and types the secret, which leaves the keyboard focus in that field
    static AddCredentialDialog *openFilledDialog(int period = 0)
    {
        callAddCredential(NAME, QString(), period);
        AddCredentialDialog *const dialog = openDialog();
        if (!dialog || !QTest::qWaitForWindowActive(dialog)) {
            return nullptr;
        }
        const QList<QLineEdit *> fields = dialog->findChildren<QLineEdit *>();
        const auto secret = std::ranges::find(fields, QLineEdit::Password, &QLineEdit::echoMode);
        if (secret == fields.end()) {
            return nullptr;
        }
        QTest::mouseClick(*secret, Qt::LeftButton);
        QTest::keyClicks(*secret, SECRET);
        return dialog;
    }

    static QDialogButtonBox *buttonBox(const AddCredentialDialog *dialog)
    {
        return dialog->findChild<QDialogButtonBox *>();
    }

    static QPushButton *scanButton(const AddCredentialDialog *dialog)
    {
        const QList<QPushButton *> buttons = dialog->findChildren<QPushButton *>();
        return *std::ranges::find_if(buttons, [](const QPushButton *button) {
            return button->text().contains(QStringLiteral("QR"));
        });
    }

    /// Which of the texts can be seen in the dialog
    static QStringList visibleLabels(const AddCredentialDialog *dialog, QStringList texts)
    {
        const QList<QLabel *> labels = dialog->findChildren<QLabel *>();
        texts.removeIf([&labels](const QString &text) {
            return std::ranges::none_of(labels, [&text](const QLabel *label) {
                return label->isVisible() && label->text() == text;
            });
        });
        return texts;
    }

    static void pressEnter(const AddCredentialDialog *dialog)
    {
        QTest::keyClick(dialog->windowHandle(), Qt::Key_Return);
    }

    std::unique_ptr<OathService> m_service;
    std::unique_ptr<QDBusServer> m_server;
    std::unique_ptr<OathDeviceObject> m_object;
};

QTEST_MAIN(TestOathDeviceObject)
#include "test_oath_device_object.moc"
