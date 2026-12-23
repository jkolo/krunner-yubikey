/*
 * SPDX-FileCopyrightText: 2025 YubiKey KRunner Plugin Contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#pragma once

#include "ui_oath_config.h"
#include "oath_settings.h"
#include <KCModule>
#include <QWidget>
#include <memory>

namespace YubiKeyOath {
namespace Config {

class OathDeviceListModel;

class OathConfigForm : public QWidget, public Ui::OathConfigForm
{
    Q_OBJECT

public:
    explicit OathConfigForm(QWidget *parent) : QWidget(parent) {
        setupUi(this);
    }
};

class OathConfig : public KCModule
{
    Q_OBJECT

public:
    explicit OathConfig(QObject *parent, const QVariantList &args);
    ~OathConfig() override;

public Q_SLOTS:
    void load() override;

private:
    OathConfigForm *m_ui;
    Shared::OathSettings m_settings;
    std::unique_ptr<OathDeviceListModel> m_deviceModel;
};
} // namespace Config
} // namespace YubiKeyOath
