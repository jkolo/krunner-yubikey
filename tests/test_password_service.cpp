/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>
#include <QThread>

#include <functional>
#include <memory>

#include "daemon/services/password_service.h"
#include "helpers/outcome.h"
#include "mocks/mock_oath_database.h"
#include "mocks/mock_oath_device.h"
#include "mocks/mock_oath_device_manager.h"
#include "mocks/mock_secret_storage.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

namespace {

const QString DEVICE_ID = QStringLiteral("1234567890ABCDEF");
const QString PASSWORD = QStringLiteral("secret");

/// The daemon calls the service like this in a worker
using Request = std::function<OathResult<void>(PasswordService &)>;

const Request SAVE = [](PasswordService &service) { return service.savePassword(DEVICE_ID, PASSWORD); };
const Request CHANGE = [](PasswordService &service) { return service.changePassword(DEVICE_ID, PASSWORD, "new"); };
const Request REMOVE = [](PasswordService &service) { return service.changePassword(DEVICE_ID, PASSWORD, ""); };

} // namespace

/**
 * @brief Tests how PasswordService uses the database, and what it does without a key
 *
 * test_password shows with the whole daemon what happens to the password.
 */
class TestPasswordService : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_database = std::make_unique<MockOathDatabase>();
        m_secretStorage = std::make_unique<MockSecretStorage>();
        m_deviceManager = std::make_unique<MockOathDeviceManager>();
        m_service = std::make_unique<PasswordService>(m_deviceManager.get(), m_database.get(), m_secretStorage.get());
    }

    void cleanup()
    {
        m_service.reset();
        m_deviceManager.reset();
        m_secretStorage.reset();
        m_database.reset();
    }

    void testNeedsKey_data()
    {
        QTest::addColumn<Request>("request");
        QTest::newRow("save") << SAVE;
        QTest::newRow("change") << CHANGE;
    }

    void testNeedsKey()
    {
        QFETCH(const Request, request);

        QCOMPARE(outcome(request(*m_service)), "CardGone");

        QVERIFY(!m_secretStorage->hasPassword(DEVICE_ID));
    }

    void testWorkerLeavesDatabaseToItsThread_data()
    {
        QTest::addColumn<bool>("hasPassword");
        QTest::addColumn<Request>("request");
        QTest::addColumn<bool>("hasPasswordAfterwards");
        QTest::newRow("save") << true << SAVE << true;
        QTest::newRow("save for key without one") << false << SAVE << false;
        QTest::newRow("change") << true << CHANGE << true;
        QTest::newRow("remove") << true << REMOVE << false;
    }

    /// A SQL connection may only be used in the thread that created it
    void testWorkerLeavesDatabaseToItsThread()
    {
        QFETCH(const bool, hasPassword);
        QFETCH(const Request, request);
        QFETCH(const bool, hasPasswordAfterwards);
        connectDevice(hasPassword);
        m_database->addDevice(DEVICE_ID, QStringLiteral("YubiKey"), !hasPasswordAfterwards);

        QCOMPARE(runInWorker(request), "success");

        QCOMPARE(m_database->getDevice(DEVICE_ID)->requiresPassword, !hasPasswordAfterwards);
        QCoreApplication::processEvents();
        QCOMPARE(m_database->getDevice(DEVICE_ID)->requiresPassword, hasPasswordAfterwards);
    }

    void testStoresNoPasswordOfForgottenDevice_data() { testNeedsKey_data(); }

    /// "Forget" removes the password and the database entry, while a worker can still be waiting for the device
    void testStoresNoPasswordOfForgottenDevice()
    {
        QFETCH(const Request, request);
        connectDevice(true);
        QVERIFY(!m_database->hasDevice(DEVICE_ID));

        QCOMPARE(runInWorker(request), "success");

        QVERIFY(m_secretStorage->hasPassword(DEVICE_ID));
        QCoreApplication::processEvents();
        QVERIFY(!m_secretStorage->hasPassword(DEVICE_ID));
    }

    /// Then it cannot tell whether the device was forgotten
    void testKeepsPasswordIfDatabaseDoesNotWork()
    {
        connectDevice(true);
        OathDatabase database;  // was never opened
        PasswordService service(m_deviceManager.get(), &database, m_secretStorage.get());

        QCOMPARE(outcome(SAVE(service)), "success");

        QVERIFY(m_secretStorage->hasPassword(DEVICE_ID));
    }

private:
    void connectDevice(bool hasPassword)
    {
        auto *const device = new MockOathDevice(DEVICE_ID);
        device->setRequiresPassword(hasPassword);
        device->setCorrectPassword(PASSWORD);
        m_deviceManager->addDevice(device);  // owns it from now on
    }

    /// This thread handles no events until the worker has finished
    QString runInWorker(const Request &request)
    {
        QString result;
        const std::unique_ptr<QThread> worker(QThread::create([&] { result = outcome(request(*m_service)); }));
        worker->start();
        worker->wait();
        return result;
    }

    std::unique_ptr<MockOathDatabase> m_database;
    std::unique_ptr<MockSecretStorage> m_secretStorage;
    std::unique_ptr<MockOathDeviceManager> m_deviceManager;
    std::unique_ptr<PasswordService> m_service;
};

QTEST_GUILESS_MAIN(TestPasswordService)
#include "test_password_service.moc"
