# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

add_library(krunner_yubikey MODULE
    ../shared/ui/logging_categories.cpp
    ../shared/ui/password_dialog.cpp
    ../shared/ui/password_dialog_helper.cpp
    actions/action_manager.cpp
    config/krunner_configuration.cpp
    logging_categories.cpp
    matching/match_builder.cpp
    oathrunner.cpp
)
target_link_libraries(krunner_yubikey PRIVATE
    yubikey_dbus_client
    KF6::ConfigCore
    KF6::Runner
    Qt6::Widgets
)

install(TARGETS krunner_yubikey DESTINATION ${KDE_INSTALL_QTPLUGINDIR}/kf6/krunner)
install(FILES ../shared/config/yubikey_oath.kcfg DESTINATION ${KDE_INSTALL_KCFGDIR})
install(FILES krunner_yubikey.notifyrc DESTINATION ${KDE_INSTALL_KNOTIFYRCDIR})
