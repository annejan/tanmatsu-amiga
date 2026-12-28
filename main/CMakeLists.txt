# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
idf_component_register(
    SRCS "main.c"
    PRIV_REQUIRES
        badge-bsp
        esp_lcd
        esp_system
        fatfs
        nvs_flash
        pax-gfx
        port
        tpk_badge_hid
        tpk_menu
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter)
