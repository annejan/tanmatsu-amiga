# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The badge side of the app: esp32ami's Amiga (core/esp32ami/components/amiga,
# patched from the submodule by tools/get-core.sh) on the Tanmatsu's panel,
# codec, keyboard and USB host, with the in-game menu. stats.c, keys.c,
# views.c, overlay.c, menu.c, settings.c, drawrate.c, gapfade.c, rofiles.c, akiko.c, cdtv.c, cdimage.c, fmv.c and
# startask.c are plain C and also built on the PC (hosttest/).
idf_component_register(
    SRCS
        port.c
        panel.c
        panel_refresh.c
        speaker.c
        gapfade.c
        usb_hid.c
        padmouse.c
        startask.c
        views.c
        overlay.c
        stats.c
        keys.c
        amenu.c
        settings.c
        drawrate.c
        rofiles.c
        sdlog.c
        crashlog.c
        prof.c
        akiko.c
        cdtv.c
        cdimage.c
        fmv.c
    INCLUDE_DIRS .
    REQUIRES amiga
    PRIV_REQUIRES
        badge-bsp
        bootloader_support
        esp_driver_gptimer
        esp_driver_i2s
        esp_driver_ppa
        esp_lcd
        esp_mm
        esp_system
        esp_timer
        fatfs
        freertos
        heap
        pax-gfx
        tpk_badge_hid
        tpk_menu
    LDFRAGMENTS linker.lf
)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Wno-unused-parameter)

# The BSP's registration of the panel driver's callbacks goes through
# panel_refresh.c, for the refresh signal of the flip.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_lcd_dpi_panel_register_event_callbacks")

# The user's disk images and ROMs are never written (rofiles.c): every
# fopen(), remove() and rename() of the program goes through the guard.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=fopen" "-Wl,--wrap=remove" "-Wl,--wrap=rename")
# rofiles.c is only reached through the wrapped symbols: keep it in the link
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,-u,__wrap_fopen")
if(NOT AMIGA_RELEASE)
    # crashlog.c keeps the registers of a crash for the next run
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")
endif()

# The MPEG decoder (pl_mpeg, in fmv.c) is the badge's limit for a Video CD's
# 25 pictures a second.
set_source_files_properties(fmv.c PROPERTIES COMPILE_OPTIONS "-O3")
