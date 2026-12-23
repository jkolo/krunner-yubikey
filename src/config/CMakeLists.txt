# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

add_library(kcm_krunner_yubikey MODULE
    ../shared/ui/change_password_dialog.cpp
    ../shared/ui/change_password_dialog_helper.cpp
    ../shared/ui/logging_categories.cpp
    ../shared/ui/password_dialog.cpp
    ../shared/ui/password_dialog_helper.cpp
    device_card_layout.cpp
    device_card_painter.cpp
    device_delegate.cpp
    logging_categories.cpp
    oath_config.cpp
    oath_config_icon_resolver.cpp
    oath_device_list_model.cpp
    relative_time_formatter.cpp
)
ki18n_wrap_ui(kcm_krunner_yubikey oath_config.ui)
target_link_libraries(kcm_krunner_yubikey PRIVATE
    yubikey_dbus_client
    KF6::ConfigCore
    KF6::CoreAddons
    KF6::KCMUtils
    KF6::WidgetsAddons
    Qt6::Widgets
)

install(TARGETS kcm_krunner_yubikey DESTINATION ${KDE_INSTALL_QTPLUGINDIR})
