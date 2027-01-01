# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

ecm_setup_version(PROJECT VARIABLE_PREFIX YUBIKEY_OATH VERSION_HEADER yubikey_oath_version.h)

qt_add_dbus_adaptor(ADAPTOR_SOURCES dbus/pl.jkolo.yubikey.oath.Manager.xml
    dbus/oath_manager_object.h YubiKeyOath::Daemon::OathManagerObject)
qt_add_dbus_adaptor(ADAPTOR_SOURCES dbus/pl.jkolo.yubikey.oath.Device.xml
    dbus/oath_device_object.h YubiKeyOath::Daemon::OathDeviceObject)
qt_add_dbus_adaptor(ADAPTOR_SOURCES dbus/pl.jkolo.yubikey.oath.DeviceSession.xml
    dbus/oath_device_object.h YubiKeyOath::Daemon::OathDeviceObject)
qt_add_dbus_adaptor(ADAPTOR_SOURCES dbus/pl.jkolo.yubikey.oath.Credential.xml
    dbus/oath_credential_object.h YubiKeyOath::Daemon::OathCredentialObject)
qt_add_dbus_adaptor(ADAPTOR_SOURCES dbus/org.kde.krunner1.xml
    runner/runner_service.h YubiKeyOath::Daemon::RunnerService)

# The whole daemon except main(). Whoever links it chooses where the PC/SC functions come from: the
# daemon uses libpcsclite, the tests use virtual card readers and cannot reach a real key.
add_library(yubikey_oath_core STATIC
    ${ADAPTOR_SOURCES}
    actions/action_controller.cpp
    actions/code_request.cpp
    actions/notifier.cpp
    clipboard/clipboard_manager.cpp
    dbus/credential_object_manager.cpp
    dbus/oath_credential_object.cpp
    dbus/oath_device_object.cpp
    dbus/oath_manager_object.cpp
    infrastructure/pcsc_worker_pool.cpp
    input/modifier_keys.cpp
    input/portal_keyboard.cpp
    input/portal_session.cpp
    logging_categories.cpp
    oath/apdu.cpp
    oath/device_details.cpp
    oath/nitrokey_oath_session.cpp
    oath/oath_device.cpp
    oath/oath_device_manager.cpp
    oath/oath_protocol.cpp
    oath/tlv.cpp
    oath/yk_oath_session.cpp
    oath_dbus_service.cpp
    oath_error.cpp
    pcsc/card_connection.cpp
    pcsc/card_reader_monitor.cpp
    runner/match_provider.cpp
    runner/runner_search.cpp
    runner/runner_service.cpp
    services/code_calculation.cpp
    services/credential_service.cpp
    services/device_lifecycle_service.cpp
    services/oath_service.cpp
    services/password_service.cpp
    storage/oath_database.cpp
    storage/secret_storage.cpp
    storage/transaction_guard.cpp
    ui/account_label.cpp
    ui/add_credential_dialog.cpp
    ui/error_text.cpp
    ui/key_dialogs.cpp
    ui/password_dialog.cpp
    ui/processing_overlay.cpp
    utils/credential_id_encoder.cpp
    utils/device_name_formatter.cpp
    utils/otpauth_uri_parser.cpp
    utils/qr_code_parser.cpp
    utils/screenshot_capturer.cpp
    utils/secure_memory.cpp
)
target_include_directories(yubikey_oath_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PCSCLITE_INCLUDE_DIRS}
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
)
target_link_libraries(yubikey_oath_core
    PUBLIC
        yubikey_oath_shared
        KF6::ConfigCore
        KF6::GuiAddons
        KF6::Notifications
        KF6::Wallet
        KF6::WidgetsAddons
        KF6::WindowSystem
        Qt6::Concurrent
        Qt6::Sql
        Qt6::Widgets
    PRIVATE
        ZXing::ZXing
)
# ZXing-C++ throws exceptions
set_source_files_properties(utils/qr_code_parser.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)

add_executable(yubikey-oath-daemon main.cpp)
target_link_libraries(yubikey-oath-daemon PRIVATE yubikey_oath_core KF6::CoreAddons PkgConfig::PCSCLITE)

install(TARGETS yubikey-oath-daemon ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
configure_file(runner/pl.jkolo.yubikey.oath.runner.desktop.in pl.jkolo.yubikey.oath.runner.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/pl.jkolo.yubikey.oath.runner.desktop DESTINATION ${KDE_INSTALL_DATADIR}/krunner/dbusplugins)
install(FILES krunner_yubikey.notifyrc DESTINATION ${KDE_INSTALL_KNOTIFYRCDIR})
install(FILES pl.jkolo.yubikey.oath.daemon.service DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
install(FILES app-pl.jkolo.yubikey.oath.daemon.service DESTINATION ${KDE_INSTALL_SYSTEMDUSERUNITDIR})
install(FILES pl.jkolo.yubikey.oath.daemon.desktop DESTINATION ${KDE_INSTALL_APPDIR})
