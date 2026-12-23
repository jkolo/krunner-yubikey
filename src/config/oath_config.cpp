/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "oath_config.h"
#include "logging_categories.h"
#include "dbus/oath_manager_proxy.h"
#include "oath_device_list_model.h"
#include "device_delegate.h"
#include "oath_config_icon_resolver.h"

#include <QWidget>
#include <QGridLayout>
#include <QVariantList>

namespace YubiKeyOath {
namespace Config {
using namespace YubiKeyOath::Shared;

OathConfig::OathConfig(QObject *parent, const QVariantList & /*args*/)
    : KCModule(qobject_cast<QWidget *>(parent))
    , m_ui(new OathConfigForm(widget()))
    , m_deviceModel(std::make_unique<OathDeviceListModel>(OathManagerProxy::instance(), nullptr))
{
    auto *layout = new QGridLayout(widget());
    layout->addWidget(m_ui, 0, 0);

    // Setup device list view with custom delegate
    if (m_ui->deviceListView) {
        qCDebug(OathConfigLog) << "OathConfig: Setting up device list view";

        // Create icon resolver adapter and delegate (delegate owns the resolver)
        auto *delegate = new DeviceDelegate(std::make_unique<OathConfigIconResolver>(), this);
        m_ui->deviceListView->setModel(m_deviceModel.get());
        m_ui->deviceListView->setItemDelegate(delegate);

        // Enable mouse tracking for hover effects
        m_ui->deviceListView->setMouseTracking(true);
        m_ui->deviceListView->viewport()->setMouseTracking(true);

        // Connect delegate signals to model methods
        connect(delegate, &DeviceDelegate::authorizeClicked,
                m_deviceModel.get(), &OathDeviceListModel::showPasswordDialog);
        connect(delegate, &DeviceDelegate::changePasswordClicked,
                m_deviceModel.get(), &OathDeviceListModel::showChangePasswordDialog);
        connect(delegate, &DeviceDelegate::forgetClicked,
                m_deviceModel.get(), &OathDeviceListModel::forgetDevice);

        // Connect name edit signal to start editing
        connect(delegate, &DeviceDelegate::nameEditRequested,
                this, [this](const QModelIndex &index) {
                    m_ui->deviceListView->edit(index);
                });

        qCDebug(OathConfigLog) << "OathConfig: Device list view configured successfully";
    } else {
        qCWarning(OathConfigLog) << "OathConfig: deviceListView is null!";
    }

    // Every option has a widget of the same name
    addConfig(&m_settings, m_ui);
}

OathConfig::~OathConfig()
{
    qCDebug(OathConfigLog) << "OathConfig: Destructor called";

    // Destroy device model BEFORE Qt destroys UI widget
    // This ensures QML doesn't access dangling pointers during widget destruction
    // unique_ptr has sole ownership (no Qt parent) so no double-deletion risk
    if (m_deviceModel) {
        qCDebug(OathConfigLog) << "OathConfig: Destroying device model";
        m_deviceModel.reset();
    }

    // Don't delete m_ui - it has widget() as Qt parent and will be deleted automatically
    // Manual deletion would cause double-free since Qt also deletes children
    qCDebug(OathConfigLog) << "OathConfig: Destructor complete (UI will be deleted by Qt parent)";
}

void OathConfig::load()
{
    m_settings.load();
    KCModule::load();
}

} // namespace Config
} // namespace YubiKeyOath

#include <KPluginFactory>

// Must use unqualified name for K_PLUGIN_CLASS - MOC doesn't support namespaced names
using YubiKeyOath::Config::OathConfig;
K_PLUGIN_CLASS(OathConfig)

#include "oath_config.moc"
