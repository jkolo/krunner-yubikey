/*
 * SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include <QObject>
#include <memory>

// Forward declarations
namespace YubiKeyOath {
namespace Daemon {
    class OathService;
    class OathManagerObject;
    class RunnerService;
}
}

namespace YubiKeyOath {
namespace Daemon {
/**
 * @brief Puts the daemon together and offers it on D-Bus
 */
class OathDBusService : public QObject
{
    Q_OBJECT

public:
    explicit OathDBusService(QObject *parent = nullptr);
    ~OathDBusService() override;

private:
    /**
     * @brief Register D-Bus metatypes for OATH operations
     *
     * Registers all custom types used in D-Bus communication. This centralizes
     * type registration (instead of scattering it across main.cpp, proxy classes, etc.)
     *
     * Pattern: Static flag ensures registration happens only once.
     */
    static void registerDBusTypes();

    std::unique_ptr<OathService> m_service;
    // Declared last, because they use the service
    std::unique_ptr<OathManagerObject> m_manager;
    std::unique_ptr<RunnerService> m_runner;
};

} // namespace Daemon
} // namespace YubiKeyOath
