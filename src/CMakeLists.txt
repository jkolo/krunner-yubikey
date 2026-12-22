# SPDX-FileCopyrightText: 2024 YubiKey KRunner Plugin Contributors
# SPDX-License-Identifier: GPL-2.0-or-later

# KRunner and System Settings load our plugins, so i18n() must not depend on the domain of the process
add_compile_definitions(TRANSLATION_DOMAIN="yubikey_oath")

add_subdirectory(shared)
add_subdirectory(daemon)
add_subdirectory(krunner)
add_subdirectory(config)
