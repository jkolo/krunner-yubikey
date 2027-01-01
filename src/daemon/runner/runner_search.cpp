/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "runner_search.h"

#include "actions/action_tools.h"
#include "dbus/oath_manager_object.h"
#include "oath/oath_device.h"
#include "oath/oath_device_manager.h"
#include "oath_settings.h"
#include "services/code_calculation.h"
#include "services/credential_service.h"

#include <QTimer>

#include <algorithm>
#include <chrono>

namespace YubiKeyOath {
namespace Daemon {
using namespace YubiKeyOath::Shared;
using namespace std::chrono_literals;

QList<RunnerKey> knownKeys(const ActionTools &tools)
{
    QList<RunnerKey> keys;
    const QList<DeviceInfo> infos = tools.keys();
    for (const DeviceInfo &info : infos) {
        keys << RunnerKey{
            .id = info._internalDeviceId,
            .publicId = OathManagerObject::publicId(info._internalDeviceId, info.serialNumber),
            .name = info.deviceName,
            .model = info.model,
            .state = info.state,
            .isLocked = info.isConnected() && !info.hasValidPassword,
            .accounts = tools.credentials->getCredentials(info._internalDeviceId),
        };
    }
    return keys;
}

RunnerSearch::RunnerSearch(const ActionTools &tools, QString query)
    : m_tools(tools)
    , m_query(std::move(query))
{
    update();
    const auto goOn = [this] {
        update();
        if (isComplete()) {
            Q_EMIT finished();
        }
    };
    connect(m_tools.devices, &OathDeviceManager::credentialCacheFetchedForDevice, this, goOn);
    connect(m_tools.devices, &OathDeviceManager::lookedForKeys, this, goOn);
    // Later, because the next key can be in the reader already, and the manager does not know it yet at this moment
    connect(m_tools.devices, &OathDeviceManager::deviceDisconnected, this, goOn, Qt::QueuedConnection);
    connect(m_tools.devices, &OathDeviceManager::deviceForgotten, this, goOn, Qt::QueuedConnection);
    QTimer::singleShot(1s, this, &RunnerSearch::finished);
}

RunnerSearch::~RunnerSearch()
{
    for (const std::shared_ptr<CodeCalculation> &calculation : m_calculations) {
        calculation->giveUp();
    }
}

bool RunnerSearch::isComplete() const
{
    return !m_waitsForKeys && m_missingCodes == 0;
}

void RunnerSearch::update()
{
    // First, because a worker can finish reading a key at any time. Then a signal is still to come.
    m_waitsForKeys = m_tools.devices->isLookingForKeys()
        || std::ranges::any_of(m_tools.devices->getConnectedDeviceIds(), [this](const QString &keyId) {
               const OathDevice *const key = m_tools.devices->getDevice(keyId);
               return key && isDeviceStateTransitional(key->state());
           });
    askForCodes();
}

RunnerMatches RunnerSearch::matches() const
{
    QList<RunnerKey> keys = knownKeys(m_tools);
    for (RunnerKey &key : keys) {
        for (OathCredential &account : key.accounts) {
            account.code = m_codes.value({key.id, account.originalName});  // The last one that was read can have expired
        }
    }
    return findMatches(m_query, keys, *m_tools.settings);
}

void RunnerSearch::askForCodes()
{
    if (!m_tools.settings->showCode() || m_query.size() < MIN_QUERY_LENGTH) {
        return;
    }
    const QStringList keyIds = m_tools.devices->getConnectedDeviceIds();
    for (const QString &keyId : keyIds) {
        const OathDevice *const key = m_tools.devices->getDevice(keyId);
        // Without being told, we would make the key wait for a touch that the user knows nothing of
        if (!key || key->state() != DeviceState::Ready || !key->hasValidPassword() || !key->deviceModel().tellsTouch(key->firmwareVersion())) {
            continue;
        }
        const QList<OathCredential> accounts = key->credentials();
        for (const OathCredential &account : accounts) {
            const AccountId id(keyId, account.originalName);
            // Each code of a HOTP account can be used only once
            if (account.type != OathType::TOTP || account.requiresTouch || !isFoundBy(account, m_query) || m_codes.contains(id)) {
                continue;
            }
            m_codes.insert(id, {});
            ++m_missingCodes;
            const std::shared_ptr<CodeCalculation> calculation =
                m_tools.credentials->calculateCode(keyId, account.originalName, PcscOperationPriority::Normal);
            m_calculations.push_back(calculation);
            connect(calculation.get(), &CodeCalculation::finished, this, [this, id](const OathResult<GenerateCodeResult> &code) {
                if (code) {
                    m_codes[id] = code->code;
                }
                --m_missingCodes;
                if (isComplete()) {
                    Q_EMIT finished();
                }
            });
        }
    }
}

} // namespace Daemon
} // namespace YubiKeyOath
