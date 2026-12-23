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

# The whole daemon except main(). Whoever links it chooses where the PC/SC functions come from: the
# daemon uses libpcsclite, the tests use virtual card readers and cannot reach a real key.
add_library(yubikey_oath_core STATIC
    ${ADAPTOR_SOURCES}
    actions/action_executor.cpp
    actions/oath_action_coordinator.cpp
    cache/credential_cache_searcher.cpp
    clipboard/clipboard_manager.cpp
    dbus/credential_object_manager.cpp
    dbus/oath_credential_object.cpp
    dbus/oath_device_object.cpp
    dbus/oath_manager_object.cpp
    infrastructure/pcsc_worker_pool.cpp
    input/modifier_key_checker.cpp
    input/portal_text_input.cpp
    input/text_input_factory.cpp
    input/x11_text_input.cpp
    logging_categories.cpp
    notification/dbus_notification_manager.cpp
    oath/extended_device_info_fetcher.cpp
    oath/management_protocol.cpp
    oath/nitrokey_model_detector.cpp
    oath/nitrokey_oath_device.cpp
    oath/nitrokey_oath_session.cpp
    oath/nitrokey_secrets_oath_protocol.cpp
    oath/oath_device.cpp
    oath/oath_device_manager.cpp
    oath/oath_protocol.cpp
    oath/yk_oath_protocol.cpp
    oath/yk_oath_session.cpp
    oath/yubikey_oath_device.cpp
    oath_dbus_service.cpp
    pcsc/card_connection.cpp
    pcsc/card_reader_monitor.cpp
    pcsc/card_transaction.cpp
    services/credential_service.cpp
    services/device_lifecycle_service.cpp
    services/oath_service.cpp
    services/password_service.cpp
    storage/oath_database.cpp
    storage/secret_storage.cpp
    storage/transaction_guard.cpp
    ui/add_credential_dialog.cpp
    ui/processing_overlay.cpp
    utils/credential_id_encoder.cpp
    utils/device_name_formatter.cpp
    utils/otpauth_uri_parser.cpp
    utils/qr_code_parser.cpp
    utils/screenshot_capturer.cpp
    utils/secure_memory.cpp
    workflows/notification_helper.cpp
    workflows/notification_orchestrator.cpp
    workflows/notification_utils.cpp
    workflows/reconnect_workflow_coordinator.cpp
    workflows/touch_handler.cpp
    workflows/touch_workflow_coordinator.cpp
)
target_include_directories(yubikey_oath_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${PCSCLITE_INCLUDE_DIRS}
    PRIVATE ${CMAKE_CURRENT_BINARY_DIR}
)
target_link_libraries(yubikey_oath_core
    PUBLIC
        yubikey_oath_shared
        KF6::ConfigCore
        KF6::Notifications
        KF6::Wallet
        KF6::WidgetsAddons
        Qt6::Concurrent
        Qt6::Sql
        Qt6::Widgets
    PRIVATE
        KF6::GuiAddons
        PkgConfig::LIBPORTAL_QT6
        PkgConfig::X11
        ZXing::ZXing
)
# ZXing-C++ throws exceptions
set_source_files_properties(utils/qr_code_parser.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)

add_executable(yubikey-oath-daemon main.cpp)
target_link_libraries(yubikey-oath-daemon PRIVATE yubikey_oath_core KF6::CoreAddons PkgConfig::PCSCLITE)

install(TARGETS yubikey-oath-daemon ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
install(FILES pl.jkolo.yubikey.oath.daemon.service DESTINATION ${KDE_INSTALL_DBUSSERVICEDIR})
install(FILES app-pl.jkolo.yubikey.oath.daemon.service DESTINATION ${KDE_INSTALL_SYSTEMDUSERUNITDIR})
install(FILES pl.jkolo.yubikey.oath.daemon.desktop DESTINATION ${KDE_INSTALL_APPDIR})
