# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-3.0-or-later

# All files in ui/ belong to the module, too
kcmutils_add_qml_kcm(kcm_krunner_yubikey
    SOURCES
        devices_model.cpp
        oath_kcm.cpp
    INSTALL_NAMESPACE kf6/krunner/kcms
    DISABLE_DESKTOP_FILE_GENERATION
)
target_link_libraries(kcm_krunner_yubikey PRIVATE
    yubikey_oath_shared
    KF6::CoreAddons
    KF6::KCMUtilsQuick
    Qt6::Qml
)
