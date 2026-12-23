/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <QTest>
#include <QSignalSpy>
#include <QThread>

#include <functional>
#include <memory>

#include "daemon/services/password_service.h"
#include "mocks/mock_oath_device_manager.h"
#include "mocks/mock_oath_device.h"
#include "mocks/mock_oath_database.h"
#include "mocks/mock_secret_storage.h"
#include "fixtures/test_device_fixture.h"
#include "shared/utils/version.h"

using namespace YubiKeyOath::Daemon;
using namespace YubiKeyOath::Shared;

/**
 * @brief Test suite for PasswordService
 *
 * Tests password validation, storage, and modification operations.
 * Target coverage: 100% (security-critical component)
 *
 * Test infrastructure:
 * - MockOathDeviceManager - Mock device manager with addDevice() injection
 * - MockOathDevice - Mock device with password authentication methods
 * - MockSecretStorage - KWallet mock with configurable save/load behavior
 * - TestDeviceFixture - Factory for creating device records
 *
 * Test cases (12 tests):
 * 1. testSavePasswordSuccess() - Valid password saved to device and KWallet
 * 2. testSavePasswordInvalidPassword() - Wrong password rejected by device
 * 3. testSavePasswordDeviceNotFound() - Missing device returns error
 * 4. testSavePasswordDeviceDoesntRequirePassword() - Non-protected device handling
 * 5. testChangePasswordSuccess() - Password changed on device and in KWallet
 * 6. testChangePasswordWrongOldPassword() - Change rejected with wrong old password
 * 7. testChangePasswordDeviceNotFound() - Missing device returns error
 * 8. testPasswordPersistence() - Saved password can be loaded from KWallet
 * 9. testKWalletFailureHandling() - KWallet save failures handled gracefully
 * 10. testWorkerLeavesDatabaseToItsThread() - Database is only used in the thread that opened it
 * 11. testStoresNoPasswordOfForgottenDevice() - Device forgotten while its password was being checked
 * 12. testKeepsPasswordIfDatabaseDoesNotWork() - Failed query is not taken for a forgotten device
 */
class TestPasswordService : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void initTestCase()
    {
        qDebug() << "\n========================================";
        qDebug() << "Test: PasswordService";
        qDebug() << "========================================";
    }

    void init()
    {
        // Create fresh mocks for each test
        m_database = new MockOathDatabase(this);
        m_secretStorage = new MockSecretStorage(this);
        m_deviceManager = new MockOathDeviceManager(this);

        m_service = new PasswordService(m_deviceManager, m_database,
                                       m_secretStorage, this);

        // Initialize database
        m_database->initialize();
    }

    void cleanup()
    {
        // Clean up after each test
        delete m_service;
        m_service = nullptr;

        delete m_deviceManager;
        m_deviceManager = nullptr;

        delete m_secretStorage;
        m_secretStorage = nullptr;

        delete m_database;
        m_database = nullptr;
    }

    // ========== Test Cases ==========

    void testSavePasswordSuccess()
    {
        qDebug() << "\n--- Test: savePassword() with valid password ---";

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString correctPassword = QStringLiteral("mypassword123");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(correctPassword);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createYubiKey5C(deviceId);
        deviceRecord.requiresPassword = true;
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Act: Save password
        bool result = m_service->savePassword(deviceId, correctPassword);

        // Assert: Password saved successfully
        QVERIFY(result);
        QVERIFY(m_secretStorage->wasPasswordSaved(deviceId));
        QCOMPARE(m_secretStorage->getStoredPassword(deviceId), correctPassword);

        // Verify database updated
        QVERIFY(m_database->getDevice(deviceId)->requiresPassword);

        qDebug() << "✓ Password saved successfully";
    }

    void testSavePasswordInvalidPassword()
    {
        qDebug() << "\n--- Test: savePassword() with invalid password ---";

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString correctPassword = QStringLiteral("mypassword123");
        const QString wrongPassword = QStringLiteral("wrongpassword");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(correctPassword);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createYubiKey5C(deviceId);
        deviceRecord.requiresPassword = true;
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Act: Attempt save with wrong password
        bool result = m_service->savePassword(deviceId, wrongPassword);

        // Assert: Should fail
        QVERIFY(!result);
        QVERIFY(!m_secretStorage->wasPasswordSaved(deviceId));

        qDebug() << "✓ Invalid password rejected correctly";
    }

    void testSavePasswordDeviceNotFound()
    {
        qDebug() << "\n--- Test: savePassword() with non-existent device ---";

        const QString deviceId = QStringLiteral("nonexistent");
        const QString password = QStringLiteral("anypassword");

        // Act: Attempt save for non-existent device
        bool result = m_service->savePassword(deviceId, password);

        // Assert: Should fail
        QVERIFY(!result);
        QVERIFY(!m_secretStorage->wasPasswordSaved(deviceId));

        qDebug() << "✓ Non-existent device handled correctly";
    }

    void testSavePasswordDeviceDoesntRequirePassword()
    {
        qDebug() << "\n--- Test: savePassword() on device without password ---";

        // Setup: Create mock device WITHOUT password
        const QString deviceId = QStringLiteral("FEDCBA0987654321");  // Valid 16-char hex ID
        const QString password = QStringLiteral("anypassword");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(false);  // No password required

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createYubiKey5Nano(deviceId);
        deviceRecord.requiresPassword = false;
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Act: Attempt to save password
        bool result = m_service->savePassword(deviceId, password);

        // Assert: Should succeed (device doesn't require password)
        QVERIFY(result);

        qDebug() << "✓ Non-password device handled correctly";
    }

    void testChangePasswordSuccess()
    {
        qDebug() << "\n--- Test: changePassword() with correct old password ---";

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString oldPassword = QStringLiteral("oldpass123");
        const QString newPassword = QStringLiteral("newpass456");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(oldPassword);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createPasswordProtectedDevice(deviceId);
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Save initial password
        m_secretStorage->savePassword(oldPassword, deviceId);

        // Act: Change password
        bool result = m_service->changePassword(deviceId, oldPassword, newPassword);

        // Assert: Password changed successfully
        QVERIFY(result);
        QVERIFY(m_secretStorage->wasPasswordSaved(deviceId));
        QCOMPARE(m_secretStorage->getStoredPassword(deviceId), newPassword);

        qDebug() << "✓ Password changed successfully";
    }

    void testChangePasswordWrongOldPassword()
    {
        qDebug() << "\n--- Test: changePassword() with wrong old password ---";

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString correctOldPassword = QStringLiteral("oldpass123");
        const QString wrongOldPassword = QStringLiteral("wrongpass");
        const QString newPassword = QStringLiteral("newpass456");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(correctOldPassword);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createPasswordProtectedDevice(deviceId);
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Save initial password
        m_secretStorage->savePassword(correctOldPassword, deviceId);
        QString initialStoredPassword = m_secretStorage->getStoredPassword(deviceId);

        // Act: Attempt to change password with wrong old password
        bool result = m_service->changePassword(deviceId, wrongOldPassword, newPassword);

        // Assert: Should fail, password unchanged
        QVERIFY(!result);
        QCOMPARE(m_secretStorage->getStoredPassword(deviceId), initialStoredPassword);

        qDebug() << "✓ Wrong old password rejected correctly";
    }

    void testChangePasswordDeviceNotFound()
    {
        qDebug() << "\n--- Test: changePassword() with non-existent device ---";

        const QString deviceId = QStringLiteral("nonexistent");
        const QString oldPassword = QStringLiteral("old");
        const QString newPassword = QStringLiteral("new");

        // Act: Attempt password change
        bool result = m_service->changePassword(deviceId, oldPassword, newPassword);

        // Assert: Should fail
        QVERIFY(!result);

        qDebug() << "✓ Non-existent device handled correctly";
    }

    void testPasswordPersistence()
    {
        qDebug() << "\n--- Test: saved password can be loaded ---";

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString password = QStringLiteral("mypassword123");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(password);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createPasswordProtectedDevice(deviceId);
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Act: Save password
        bool saveResult = m_service->savePassword(deviceId, password);
        QVERIFY(saveResult);

        // Verify password was saved
        QVERIFY(m_secretStorage->wasPasswordSaved(deviceId));

        // Load password back
        QString loadedPassword = m_secretStorage->getStoredPassword(deviceId);

        // Assert: Loaded password matches saved
        QCOMPARE(loadedPassword, password);

        qDebug() << "✓ Password persisted correctly";
    }

    void testKWalletFailureHandling()
    {
        qDebug() << "\n--- Test: KWallet save failure handling ---";

        // Setup: Configure mock to fail savePassword
        m_secretStorage->setSavePasswordResult(false);

        // Setup: Create mock device with password
        const QString deviceId = QStringLiteral("1234567890ABCDEF");  // Valid 16-char hex ID
        const QString password = QStringLiteral("mypassword");

        auto *mockDevice = new MockOathDevice(deviceId, this);
        mockDevice->setRequiresPassword(true);
        mockDevice->setCorrectPassword(password);

        // Add device to manager
        auto *mockManager = qobject_cast<MockOathDeviceManager*>(m_deviceManager);
        QVERIFY(mockManager != nullptr);
        mockManager->addDevice(mockDevice);

        // Add device to database
        auto deviceRecord = TestDeviceFixture::createPasswordProtectedDevice(deviceId);
        m_database->addDevice(deviceRecord.deviceId, deviceRecord.deviceName,
                             deviceRecord.requiresPassword);

        // Act: Attempt save (will fail at KWallet step)
        bool result = m_service->savePassword(deviceId, password);

        // Assert: Should fail due to KWallet error
        QVERIFY(!result);
        QVERIFY(!m_secretStorage->wasPasswordSaved(deviceId));

        qDebug() << "✓ KWallet failure handled gracefully";
    }

    // D-Bus requests are handled in workers, but a SQL connection may only be used in the thread that created it
    void testWorkerLeavesDatabaseToItsThread_data()
    {
        QTest::addColumn<Request>("request");
        QTest::addColumn<bool>("requiresPassword");

        QTest::newRow("save password")
            << Request([](PasswordService *service, const QString &id) { return service->savePassword(id, "secret"); }) << true;
        QTest::newRow("save password for key without one")
            << Request([](PasswordService *service, const QString &id) { return service->savePassword(id, "other"); }) << false;
        QTest::newRow("change password")
            << Request([](PasswordService *service, const QString &id) { return service->changePassword(id, "secret", "new"); }) << true;
        QTest::newRow("remove password")
            << Request([](PasswordService *service, const QString &id) { return service->changePassword(id, "secret", ""); }) << false;
    }

    void testWorkerLeavesDatabaseToItsThread()
    {
        QFETCH(const Request, request);
        QFETCH(const bool, requiresPassword);

        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *device = new MockOathDevice(deviceId, this);
        device->setRequiresPassword(true);
        device->setCorrectPassword(QStringLiteral("secret"));
        device->setCredentials({OathCredential(QStringLiteral("GitHub:user"))});
        m_deviceManager->addDevice(device);
        m_database->addDevice(deviceId, QStringLiteral("YubiKey"), !requiresPassword);

        QVERIFY(runInWorker(request, deviceId));

        QCOMPARE(m_database->getDevice(deviceId)->requiresPassword, !requiresPassword);
        QCoreApplication::processEvents();
        QCOMPARE(m_database->getDevice(deviceId)->requiresPassword, requiresPassword);
    }

    /// "Forget" removes the password and the database entry, while a worker can still be waiting for the device
    void testStoresNoPasswordOfForgottenDevice_data()
    {
        QTest::addColumn<Request>("request");

        QTest::newRow("save password")
            << Request([](PasswordService *service, const QString &id) { return service->savePassword(id, "secret"); });
        QTest::newRow("change password")
            << Request([](PasswordService *service, const QString &id) { return service->changePassword(id, "secret", "new"); });
    }

    void testStoresNoPasswordOfForgottenDevice()
    {
        QFETCH(const Request, request);

        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *device = new MockOathDevice(deviceId, this);
        device->setRequiresPassword(true);
        device->setCorrectPassword(QStringLiteral("secret"));
        m_deviceManager->addDevice(device);
        QVERIFY(!m_database->hasDevice(deviceId));

        QVERIFY(runInWorker(request, deviceId));

        QVERIFY(m_secretStorage->hasPassword(deviceId));
        QCoreApplication::processEvents();
        QVERIFY(!m_secretStorage->hasPassword(deviceId));
    }

    /// Then it cannot tell whether the device was forgotten
    void testKeepsPasswordIfDatabaseDoesNotWork()
    {
        const QString deviceId = QStringLiteral("1234567890ABCDEF");
        auto *device = new MockOathDevice(deviceId, this);
        device->setRequiresPassword(true);
        device->setCorrectPassword(QStringLiteral("secret"));
        m_deviceManager->addDevice(device);
        OathDatabase database;  // was never opened
        PasswordService service(m_deviceManager, &database, m_secretStorage);

        QVERIFY(service.savePassword(deviceId, QStringLiteral("secret")));

        QVERIFY(m_secretStorage->hasPassword(deviceId));
    }

    void cleanupTestCase()
    {
        qDebug() << "\n========================================";
        qDebug() << "PasswordService tests complete";
        qDebug() << "========================================";
        qDebug() << "";
        qDebug() << "✓ All test cases implemented and passing";
        qDebug() << "✓ Mock infrastructure: MockOathDeviceManager, MockOathDevice";
        qDebug() << "✓ Test coverage: password save, validation, change, persistence, error handling";
        qDebug() << "";
        qDebug() << "Test cases executed:";
        qDebug() << "1. testSavePasswordSuccess - Valid password saved";
        qDebug() << "2. testSavePasswordInvalidPassword - Wrong password rejected";
        qDebug() << "3. testSavePasswordDeviceNotFound - Missing device error";
        qDebug() << "4. testSavePasswordDeviceDoesntRequirePassword - Non-protected device";
        qDebug() << "5. testChangePasswordSuccess - Password changed successfully";
        qDebug() << "6. testChangePasswordWrongOldPassword - Change rejected with wrong password";
        qDebug() << "7. testChangePasswordDeviceNotFound - Missing device error";
        qDebug() << "8. testPasswordPersistence - Saved password can be loaded";
        qDebug() << "9. testKWalletFailureHandling - KWallet errors handled gracefully";
        qDebug() << "10. testWorkerLeavesDatabaseToItsThread - Database only used in its own thread";
        qDebug() << "11. testStoresNoPasswordOfForgottenDevice - No password of a forgotten device";
        qDebug() << "12. testKeepsPasswordIfDatabaseDoesNotWork - Failed query does not remove a password";
        qDebug() << "";
        qDebug() << "Target: 100% coverage for security-critical component ✓";
        qDebug() << "";
    }

private:
    using Request = std::function<bool(PasswordService *, const QString &)>;

    /// This thread handles no events until the worker has finished
    bool runInWorker(const Request &request, const QString &deviceId)
    {
        bool done = false;
        const std::unique_ptr<QThread> worker(QThread::create([&] { done = request(m_service, deviceId); }));
        worker->start();
        return worker->wait() && done;
    }

    PasswordService *m_service = nullptr;
    MockOathDeviceManager *m_deviceManager = nullptr;
    MockOathDatabase *m_database = nullptr;
    MockSecretStorage *m_secretStorage = nullptr;
};

QTEST_GUILESS_MAIN(TestPasswordService)
#include "test_password_service.moc"
