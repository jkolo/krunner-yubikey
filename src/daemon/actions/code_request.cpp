/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "code_request.h"

#include "clipboard/clipboard_manager.h"
#include "input/modifier_keys.h"
#include "logging_categories.h"
#include "notifier.h"
#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "oath_settings.h"
#include "services/code_calculation.h"
#include "services/credential_service.h"
#include "storage/oath_database.h"
#include "ui/account_label.h"
#include "ui/error_text.h"
#include "utils/device_name_formatter.h"

#include <KLocalizedString>

#include <QDateTime>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <utility>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

namespace {

/// @return How long a code stays in the clipboard, and its notification on the screen
std::chrono::seconds timeToUse(const GenerateCodeResult &code, const OathSettings &settings)
{
    // Long enough to use the code, short enough to not leave it there
    const qint64 validity = std::max(0LL, code.validUntil - QDateTime::currentSecsSinceEpoch());
    return std::clamp<std::chrono::seconds>(std::chrono::seconds(validity + settings.notificationExtraTime()), 10s, 300s);
}

} // namespace

CodeRequest::CodeRequest(const ActionTools &tools, Action action, QString deviceId, QString credentialName)
    : m_tools(tools)
    , m_action(action)
    , m_deviceId(std::move(deviceId))
    , m_credentialName(std::move(credentialName))
{
}

CodeRequest::~CodeRequest()
{
    m_typing.cancel();
    giveUpCalculation();
}

void CodeRequest::start()
{
    m_focusDeadline.setRemainingTime(m_tools.focusDelay);
    // For the notifications, which can come when the key is gone
    m_deviceName = DeviceNameFormatter::getDeviceDisplayName(m_deviceId, m_tools.database);
    if (const OathDevice *const device = m_tools.devices->getDevice(m_deviceId)) {
        m_model = device->deviceModel();
    } else if (const std::optional<OathDatabase::DeviceRecord> record = m_tools.database->getDevice(m_deviceId)) {
        m_model = DeviceModel(record->deviceModel);
    }
    m_accountName = m_credentialName;
    const QList<OathCredential> credentials = m_tools.credentials->getCredentials(m_deviceId);
    const auto credential = std::ranges::find(credentials, m_credentialName, &OathCredential::originalName);
    if (credential != credentials.cend()) {
        // As in the results of KRunner
        m_accountName = accountLabel(*credential, {}, m_deviceName, m_tools.devices->getConnectedDeviceIds().size(), *m_tools.settings);
    }

    // If the key is missing, this tells it, so nothing has to be checked before
    calculate();
}

void CodeRequest::cancel()
{
    finish(std::unexpected(OathError{.kind = OathError::Kind::Cancelled}));
}

QObject *CodeRequest::enterState()
{
    m_typing.cancel();
    giveUpCalculation();
    m_countdown.reset();
    m_limit.reset();
    m_scope = std::make_unique<QObject>();
    return m_scope.get();
}

void CodeRequest::limitState(std::chrono::milliseconds time, OathError::Kind error)
{
    m_limit = std::make_unique<QObject>();
    if (time > 0ms) {
        QTimer::singleShot(time, m_limit.get(), [this, error] { fail({.kind = error}); });
    }
}

void CodeRequest::giveUpCalculation()
{
    if (const std::shared_ptr<CodeCalculation> calculation = std::exchange(m_calculation, nullptr)) {
        calculation->giveUp();
    }
}

void CodeRequest::calculate()
{
    const QObject *const scope = enterState();
    m_touchDeadline = {};
    askKey();
    connect(m_calculation.get(), &CodeCalculation::begun, scope, [this] {
        m_keyDeadline.reset();
        m_limit.reset();
        if (!m_calculation->isWaitingForTouch()) {
            m_countdown.reset();  // It was about another account
        }
    });
    connect(m_calculation.get(), &CodeCalculation::touchRequired, scope, [this] { waitForTouch(); });
    limitState(m_tools.keyTimeout, OathError::Kind::CardBusy);
    if (m_calculation->isWaitingForTouch()) {
        waitForTouch();
    }
}

void CodeRequest::askKey()
{
    giveUpCalculation();
    m_sinceKeyWasAsked.start();
    m_device = m_tools.devices->getDevice(m_deviceId);
    m_calculation = m_tools.credentials->calculateCode(m_deviceId, m_credentialName);
    connect(m_calculation.get(), &CodeCalculation::finished, m_scope.get(), [this](const OathResult<GenerateCodeResult> &code) {
        if (code) {
            deliver(*code);
        } else {
            onNoCode(code.error());
        }
    });
}

void CodeRequest::waitForTouch()
{
    // Still in the scope of calculate(), because the code comes after the touch
    const std::chrono::seconds timeout(m_tools.settings->touchTimeout());
    m_touchDeadline.setRemainingTime(timeout);
    limitState(timeout, OathError::Kind::TouchTimeout);
    if (m_countdown) {
        m_countdown->restart(timeout);  // The last touch was for another account
        return;
    }
    m_countdown = m_tools.notifier->askForTouch(m_deviceName, m_model, timeout);
    connect(m_countdown.get(), &Countdown::cancelled, m_scope.get(), [this] { cancel(); });
}

bool CodeRequest::canAskAgainForTouch() const
{
    // Who refuses at once does not wait for a touch. And nothing can stop a key that waits, so close to the end it would go
    // on blinking for a long time after the user was told that it was too late.
    return m_sinceKeyWasAsked.durationElapsed() >= 1s && m_touchDeadline.remainingTimeAsDuration() >= 3s;
}

void CodeRequest::onNoCode(const OathError &error)
{
    if (error.kind == OathError::Kind::TouchTimeout && canAskAgainForTouch()) {
        askKey();  // The user sees the same countdown as before
    } else if (error.isAboutConnection() || error.kind == OathError::Kind::NotReady) {
        waitForKey(error);
    } else {
        fail(error);
    }
}

void CodeRequest::waitForKey(const OathError &reason)
{
    if (!m_keyDeadline) {
        m_keyDeadline.emplace(std::chrono::seconds(m_tools.settings->deviceReconnectTimeout()));
    }
    const QDeadlineTimer deadline = *m_keyDeadline;
    const OathDevice *const device = m_tools.devices->getDevice(m_deviceId);
    const bool isUntried = device && (device != m_device || reason.kind == OathError::Kind::NotReady);
    if (isUntried && device->state() >= DeviceState::Ready && !deadline.hasExpired()) {
        calculate();  // The daemon has read the key before we were told that it was missing
        return;
    }

    const QObject *const scope = enterState();
    auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline.remainingTimeAsDuration());
    if (!device) {
        m_countdown = m_tools.notifier->askForKey(m_deviceName, m_model, std::chrono::ceil<std::chrono::seconds>(remaining));
        connect(m_countdown.get(), &Countdown::cancelled, scope, [this] { cancel(); });
    } else if (!isUntried) {
        // Either the daemon is about to notice that the key is gone, or nothing is going to change
        remaining = std::min<std::chrono::milliseconds>(remaining, 2s);
    }
    QTimer::singleShot(remaining, scope, [this, reason, isMissing = !device] {
        fail(reason, isMissing ? i18n("'%1' was not connected in time", m_deviceName) : errorText(reason));
    });

    connect(m_tools.devices, &OathDeviceManager::deviceConnected, scope, [this](const QString &deviceId) {
        if (deviceId == m_deviceId) {
            waitForKey({.kind = OathError::Kind::NotReady});
        }
    });
    connect(m_tools.devices, &OathDeviceManager::deviceDisconnected, scope, [this](const QString &deviceId) {
        if (deviceId == m_deviceId) {
            waitForKey({.kind = OathError::Kind::CardGone});
        }
    });
    connect(m_tools.devices, &OathDeviceManager::credentialCacheFetchedForDevice, scope,
            [this](const QString &deviceId, const OathResult<QList<OathCredential>> &credentials) {
        if (deviceId != m_deviceId) {
            return;
        }
        if (credentials) {
            calculate();
        } else {
            m_device = m_tools.devices->getDevice(m_deviceId);
            onNoCode(credentials.error());
        }
    });
}

void CodeRequest::deliver(const GenerateCodeResult &code)
{
    if (m_action == Action::Type) {
        waitForFocus(code);
        return;
    }
    copy(code);
    m_tools.notifier->showCode(m_accountName, code, m_model, timeToUse(code, *m_tools.settings));
    finish({});
}

void CodeRequest::waitForFocus(const GenerateCodeResult &code)
{
    if (m_focusDeadline.hasExpired()) {
        waitForModifierKeys(code);
        return;
    }
    const QObject *const scope = enterState();
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(m_focusDeadline.remainingTimeAsDuration());
    QTimer::singleShot(remaining, Qt::PreciseTimer, scope, [this, code] { waitForModifierKeys(code); });
}

void CodeRequest::waitForModifierKeys(const GenerateCodeResult &code)
{
    if (m_tools.modifierKeys->pressed().isEmpty()) {
        type(code);
        return;
    }
    const QObject *const scope = enterState();
    connect(m_tools.modifierKeys, &ModifierKeys::changed, scope, [this, code] {
        if (m_tools.modifierKeys->pressed().isEmpty()) {
            type(code);
        } else {
            showPressedKeys();
        }
    });
    QTimer::singleShot(50ms, scope, [this] {  // Who has just pressed Shift+Enter releases Shift at once
        m_countdown = m_tools.notifier->askToReleaseKeys(std::chrono::ceil<std::chrono::seconds>(m_tools.modifierKeysTimeout));
        showPressedKeys();
    });
    QTimer::singleShot(m_tools.modifierKeysTimeout, scope, [this, code] { copyInstead(code, i18n("Modifier keys were held down for too long")); });
}

void CodeRequest::showPressedKeys()
{
    if (m_countdown) {
        m_countdown->setDetails(i18n("Pressed keys: %1", m_tools.modifierKeys->pressedLabels().join(QStringLiteral(", "))));
    }
}

void CodeRequest::type(const GenerateCodeResult &code)
{
    QObject *const scope = enterState();
    m_typing = m_tools.keyboard->type(code.code);
    m_typing.then(scope, [this, code](const PortalKeyboard::Result &result) {
        if (result) {
            finish({});
        } else {
            copyInstead(code, result.error() == PortalKeyboard::Problem::Refused ? i18n("The desktop has no permission to type the code")
                                                                                 : i18n("The desktop could not type the code"));
        }
    });
    QTimer::singleShot(m_tools.typingTimeout, scope, [this, code] { copyInstead(code, i18n("The desktop could not type the code in time")); });
}

void CodeRequest::copy(const GenerateCodeResult &code)
{
    m_tools.clipboard->copyToClipboard(code.code, static_cast<int>(timeToUse(code, *m_tools.settings).count()));
}

void CodeRequest::copyInstead(const GenerateCodeResult &code, const QString &reason)
{
    qCWarning(ActionLog) << "CodeRequest: The code is copied instead of typed:" << reason;
    copy(code);
    m_tools.notifier->showProblem(m_accountName, i18nc("%1 is why it could not be typed", "%1. The code is in the clipboard instead.", reason));
    finish({});
}

void CodeRequest::fail(const OathError &error)
{
    fail(error, errorText(error));
}

void CodeRequest::fail(const OathError &error, const QString &text)
{
    qCWarning(ActionLog) << "CodeRequest: No code from device" << m_deviceId << "-" << error;
    m_tools.notifier->showProblem(m_accountName, text);
    finish(std::unexpected(error));
}

void CodeRequest::finish(const OathResult<void> &result)
{
    m_typing.cancel();
    giveUpCalculation();
    m_countdown.reset();
    m_limit.reset();
    m_scope.reset();
    Q_EMIT finished(result);
}

} // namespace Daemon
} // namespace YubiKeyOath
