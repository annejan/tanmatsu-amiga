// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Amiga 500: brings up the badge, finds the Kickstart ROMs and disk images
// in /sd/amiga, and hands over to the port (components/port). It starts
// with the last choices (/sd/amiga/amiga500.cfg) when the user says so;
// else it asks for the Kickstart, the disks in DF0 and DF1 and the memory,
// with the last choices selected.

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "crashlog.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "port.h"
#include "sdlog.h"
#include "settings.h"
#include "views.h"

static char const TAG[] = "main";

#ifdef AMIGA_RELEASE
#define BUILD_NAME "release"
#else
#define BUILD_NAME "debug"
#endif

#define FOLDER       "/amiga"
#define MAX_FILES    PORT_MAX_FILES
#define NAME_MAX_LEN 81
#define LIST_ROWS    8

// The lists (in PSRAM: linker.lf of components/port)
static char s_roms[MAX_FILES][NAME_MAX_LEN];
static char s_rom_paths[MAX_FILES][NAME_MAX_LEN + 16];
static char s_disks[MAX_FILES + 1][NAME_MAX_LEN];  // [0]: "(none)" for the choosers
static char s_disk_paths[MAX_FILES][NAME_MAX_LEN + 16];
static char s_hds[MAX_FILES + 1][NAME_MAX_LEN];  // [0]: "(none)"
static char s_hd_paths[MAX_FILES][NAME_MAX_LEN + 16];
static char s_memory[PORT_MEMORY_COUNT][NAME_MAX_LEN];
static char s_start[2][NAME_MAX_LEN];
static char s_message[600];

// ---- Screens (before the port owns the panel) ----

static bool screen_begin(pax_buf_t* fb, size_t* h_res, size_t* v_res) {
    bsp_display_color_format_t format = 0;
    bsp_display_endianness_t   endian = 0;
    if (bsp_display_get_parameters(h_res, v_res, &format, &endian) != ESP_OK) {
        return false;
    }
    if (!pax_buf_init(fb, NULL, *h_res, *v_res, PAX_BUF_16_565RGB)) {
        return false;
    }
    pax_buf_reversed(fb, endian == BSP_DISPLAY_ENDIAN_BIG);
    switch (bsp_display_get_default_rotation()) {
        case BSP_DISPLAY_ROTATION_90:
            pax_buf_set_orientation(fb, PAX_O_ROT_CCW);
            break;
        case BSP_DISPLAY_ROTATION_180:
            pax_buf_set_orientation(fb, PAX_O_ROT_HALF);
            break;
        case BSP_DISPLAY_ROTATION_270:
            pax_buf_set_orientation(fb, PAX_O_ROT_CW);
            break;
        default:
            break;
    }
    pax_background(fb, 0xFF000000);
    pax_draw_text(fb, 0xFF4080FF, pax_font_sky_mono, 24, 48, 40, "Amiga 500 Plus");
    return true;
}

static void screen_end(pax_buf_t* fb, size_t h_res, size_t v_res, const char* footer) {
    pax_draw_text(fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, pax_buf_get_height(fb) - 56, footer);
    bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(fb));
    bsp_display_wait(UINT32_MAX);  // the driver copies after the call
    pax_buf_destroy(fb);
}

static void show_screen(const char* message, const char* footer) {
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, message);
        screen_end(&fb, h_res, v_res, footer);
    }
}

// heading: one line; text: lines below it (or NULL), the list under those;
// footer: the keys
static void show_list(const char* heading, const char* text, char names[][NAME_MAX_LEN], int count, int selected,
                      const char* footer) {
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, heading);
        int top = 120;
        if (text != NULL) {
            pax_draw_text(&fb, 0xFFC0C0C0, pax_font_sky_mono, 16, 48, 110, text);
            top = 120 + (int)pax_text_size(pax_font_sky_mono, 16, text).y + 10;
        }
        const int rows  = (pax_buf_get_height(&fb) - 72 - top) / 34;
        int       first = selected - rows / 2;
        if (first > count - rows) first = count - rows;
        if (first < 0) first = 0;
        for (int i = first; i < count && i < first + rows; i++) {
            char line[NAME_MAX_LEN + 4];
            snprintf(line, sizeof(line), "%s %.40s", i == selected ? ">" : " ", names[i]);
            pax_draw_text(&fb, i == selected ? 0xFFFFFFFF : 0xFF909090, pax_font_sky_mono, 24, 48,
                          top + 34 * (i - first), line);
        }
        screen_end(&fb, h_res, v_res, footer);
    }
}

// A message until a key, then back to the launcher
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press any key to return to the launcher");
#ifndef AMIGA_RELEASE
    sdlog_flush();
#endif
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        // A key still down from before is released about now: not an answer
        vTaskDelay(pdMS_TO_TICKS(500));
        xQueueReset(queue);
        while (xQueueReceive(queue, &event, portMAX_DELAY) == pdTRUE) {
            if (event.type == INPUT_EVENT_TYPE_KEYBOARD) {
                break;
            }
            if (event.type == INPUT_EVENT_TYPE_SCANCODE &&
                (event.args_scancode.scancode & BSP_INPUT_SCANCODE_RELEASE_MODIFIER) == 0) {
                break;
            }
            if (event.type == INPUT_EVENT_TYPE_ACTION && event.args_action.state) {
                break;
            }
        }
    }
#ifndef AMIGA_RELEASE
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

static void leave(void) {
#ifndef AMIGA_RELEASE
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

// ---- Files ----

static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount(BSP_STORAGE_TYPE_SDCARD, PORT_SD_MOUNT);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

static bool has_ending(const char* name, const char* ending) {
    const size_t n = strlen(name), e = strlen(ending);
    return n > e && strcasecmp(name + n - e, ending) == 0;
}

static int by_name(const void* a, const void* b) {
    return strcasecmp((const char*)a, (const char*)b);
}

static int find_files(char names[][NAME_MAX_LEN], const char* const* endings) {
    int  count = 0;
    DIR* dir   = opendir(PORT_DIR);
    if (dir == NULL) {
        return 0;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != NULL && count < MAX_FILES) {
        if (entry->d_name[0] == '.' || strlen(entry->d_name) >= NAME_MAX_LEN) {
            continue;
        }
        for (const char* const* e = endings; *e != NULL; e++) {
            if (has_ending(entry->d_name, *e)) {
                strcpy(names[count++], entry->d_name);
                break;
            }
        }
    }
    closedir(dir);
    qsort(names, count, NAME_MAX_LEN, by_name);
    return count;
}

// ---- The chooser ----

// The footers of the choosers: the last question starts the Amiga
static const char FOOT_NEXT[]  = "Up and down to choose, Enter to go on, Esc to leave";
static const char FOOT_START[] = "Up and down to choose, Enter to start, Esc to leave";

// The place of the chosen name, or -1 to leave. selected: the one to start on.
static int choose(const char* heading, const char* text, char names[][NAME_MAX_LEN], int count, int selected,
                  const char* footer) {
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) != ESP_OK) {
        return selected;
    }
    if (selected < 0 || selected >= count) {
        selected = 0;
    }
    show_list(heading, text, names, count, selected, footer);
    vTaskDelay(pdMS_TO_TICKS(300));  // the key that started the app is not an answer
    xQueueReset(queue);
    for (;;) {
        bsp_input_event_t event;
        if (xQueueReceive(queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (event.type == INPUT_EVENT_TYPE_ACTION && event.args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON &&
            event.args_action.state) {
            return -1;
        }
        if (event.type != INPUT_EVENT_TYPE_NAVIGATION || !event.args_navigation.state) {
            continue;
        }
        switch (event.args_navigation.key) {
            case BSP_INPUT_NAVIGATION_KEY_UP:
                selected = (selected + count - 1) % count;
                show_list(heading, text, names, count, selected, footer);
                break;
            case BSP_INPUT_NAVIGATION_KEY_DOWN:
                selected = (selected + 1) % count;
                show_list(heading, text, names, count, selected, footer);
                break;
            case BSP_INPUT_NAVIGATION_KEY_RETURN:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
            case BSP_INPUT_NAVIGATION_KEY_SPACE_R:
                return selected;
            case BSP_INPUT_NAVIGATION_KEY_ESC:
                return -1;
            default:
                break;
        }
    }
}

// The place of name in names, or -1
static int find_name(char names[][NAME_MAX_LEN], int count, const char* name) {
    for (int i = 0; name[0] != '\0' && i < count; i++) {
        if (strcasecmp(names[i], name) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_view(const char* name) {
    for (int v = 0; v < VIEW_COUNT; v++) {
        if (strcmp(view_info((view_t)v)->name, name) == 0) {
            return v;
        }
    }
    return VIEW_PAL;
}

void app_main(void) {
    const bool crashed = crashlog_pending();
#ifdef AMIGA_RELEASE
    // A release build keeps no crash report: after a crash, back to the launcher
    const esp_reset_reason_t reason = esp_reset_reason();
    if (reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || reason == ESP_RST_TASK_WDT || reason == ESP_RST_WDT) {
        bsp_device_restart_to_launcher();
        return;
    }
#endif
    esp_err_t res = nvs_flash_init();
    if (res == ESP_ERR_NVS_NO_FREE_PAGES || res == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    const bsp_configuration_t bsp_configuration = {
        .display =
            {
                .requested_color_format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB,
                .num_fbs                = 2,  // the PPA draws into one while the other is on screen
            },
    };
    res = bsp_device_initialize(&bsp_configuration);
    if (res != ESP_OK) {
        ESP_LOGE(TAG, "BSP: %s", esp_err_to_name(res));
        bsp_device_restart_to_launcher();
        return;
    }
    if (mount_sd_card() != ESP_OK) {
        fatal_message("No SD card found.\n\nPut a Kickstart ROM and disk images in\n" FOLDER " on the SD card.");
        return;
    }
    mkdir(PORT_DIR, 0777);
#ifndef AMIGA_RELEASE
    // No serial console on the Tanmatsu: the log goes to the card
    sdlog_start(PORT_LOG, PORT_LOG_OLD);
    ESP_LOGI(TAG, "Amiga 500 Plus " APP_VERSION " %s build starting", BUILD_NAME);
    crashlog_report();
    crashlog_report_stall();
    sdlog_flush();
#endif
    if (crashed) {
        leave();  // this run only reported the crash of the one before
        return;
    }

    static const char* const rom_endings[]  = {".rom", NULL};
    static const char* const disk_endings[] = {".adf", NULL};
    static const char* const hd_endings[]   = {".hdf", NULL};
    const int rom_count  = find_files(s_roms, rom_endings);
    const int disk_count = find_files(&s_disks[1], disk_endings);
    const int hd_count   = find_files(&s_hds[1], hd_endings);
    strcpy(s_disks[0], "(none)");
    strcpy(s_hds[0], "(none)");
    ESP_LOGI(TAG, "%d Kickstart ROM(s), %d disk image(s), %d hard disk(s) in " PORT_DIR, rom_count, disk_count,
             hd_count);
    if (rom_count == 0) {
        fatal_message("No Kickstart ROM found.\n\n"
                      "Copy a Kickstart ROM of an Amiga 500\n"
                      "(1.3 or 3.1, a file that ends in .rom)\n"
                      "and disk images (.adf) to the folder\n" FOLDER " on the SD card.");
        return;
    }

    // kick.rom first
    for (int i = 1; i < rom_count; i++) {
        if (strcasecmp(s_roms[i], "kick.rom") == 0) {
            char first[NAME_MAX_LEN];
            strcpy(first, s_roms[i]);
            memmove(s_roms[1], s_roms[0], (size_t)i * NAME_MAX_LEN);
            strcpy(s_roms[0], first);
        }
    }
    static const char* rom_ptrs[MAX_FILES];
    static const char* disk_ptrs[MAX_FILES];
    static const char* hd_ptrs[MAX_FILES];
    for (int i = 0; i < rom_count; i++) {
        snprintf(s_rom_paths[i], sizeof(s_rom_paths[i]), PORT_DIR "/%.80s", s_roms[i]);
        rom_ptrs[i] = s_rom_paths[i];
    }
    for (int i = 0; i < disk_count; i++) {
        snprintf(s_disk_paths[i], sizeof(s_disk_paths[i]), PORT_DIR "/%.80s", s_disks[i + 1]);
        disk_ptrs[i] = s_disk_paths[i];
    }
    for (int i = 0; i < hd_count; i++) {
        snprintf(s_hd_paths[i], sizeof(s_hd_paths[i]), PORT_DIR "/%.80s", s_hds[i + 1]);
        hd_ptrs[i] = s_hd_paths[i];
    }
    for (int i = 0; i < PORT_MEMORY_COUNT; i++) {
        snprintf(s_memory[i], sizeof(s_memory[i]), "%s", port_memory[i].name);
    }

    // The last choices, as far as their files are still there
    settings_t last;
    settings_defaults(&last);
    const bool had_settings = settings_load(&last, PORT_SETTINGS);
    int        rom          = find_name(s_roms, rom_count, last.kick);
    int        df0          = find_name(&s_disks[1], disk_count, last.df0);
    int        df1          = find_name(&s_disks[1], disk_count, last.df1);
    int        hd           = find_name(&s_hds[1], hd_count, last.hd);
    int        mem          = port_memory_find(last.chip_kb, last.slow_kb, last.fast_kb);
    if (mem < 0) {
        mem = 0;
    }
    ESP_LOGI(TAG, "last choices%s: kick %s, DF0 %s, DF1 %s, memory %d", had_settings ? "" : " (none)",
             last.kick[0] ? last.kick : "-", last.df0[0] ? last.df0 : "-", last.df1[0] ? last.df1 : "-", mem);

    // With last choices whose Kickstart is still there: start with them, or choose again
    bool ask_all = true;
    if (had_settings && rom >= 0) {
        snprintf(s_message, sizeof(s_message),
                 "Kickstart  %.40s\nDF0        %.40s\nDF1        %.40s\nHard disk  %.40s%s\nMemory     %s",
                 s_roms[rom], df0 >= 0 ? s_disks[df0 + 1] : "(none)", df1 >= 0 ? s_disks[df1 + 1] : "(none)",
                 hd >= 0 ? s_hds[hd + 1] : "(none)", hd >= 0 && !last.hd_write ? " (read only)" : "", s_memory[mem]);
        strcpy(s_start[0], "Start");
        strcpy(s_start[1], "Choose again");
        const int answer = choose("The last choices:", s_message, s_start, 2, 0, FOOT_NEXT);
        if (answer < 0) {
            leave();
            return;
        }
        ask_all = answer == 1;
        if (!ask_all && !port_check_kickstart(s_rom_paths[rom], s_message, sizeof(s_message))) {
            show_screen(s_message, "Choose another one in a moment");
            vTaskDelay(pdMS_TO_TICKS(3000));
            ask_all = true;
        }
    }

    if (ask_all) {
        for (;;) {
            if (rom_count > 1) {
                rom = choose("Which Kickstart?", NULL, s_roms, rom_count, rom >= 0 ? rom : 0, FOOT_NEXT);
            } else {
                rom = 0;
            }
            if (rom < 0) {
                leave();
                return;
            }
            if (port_check_kickstart(s_rom_paths[rom], s_message, sizeof(s_message))) {
                break;
            }
            if (rom_count == 1) {
                fatal_message(s_message);
                return;
            }
            show_screen(s_message, "Choose another one in a moment");
            vTaskDelay(pdMS_TO_TICKS(3000));
        }

        // DF0: the disks, then "(none)" at the end; DF1: "(none)" first
        df0 = df1 = -1;
        if (disk_count > 0) {
            static char df0_list[MAX_FILES + 1][NAME_MAX_LEN];
            memcpy(df0_list, &s_disks[1], (size_t)disk_count * NAME_MAX_LEN);
            strcpy(df0_list[disk_count], "(none)");
            const int last_df0 = find_name(&s_disks[1], disk_count, last.df0);
            const int last_df1 = find_name(&s_disks[1], disk_count, last.df1);
            const int d0       = choose("Which disk in DF0?", NULL, df0_list, disk_count + 1,
                                        last_df0 >= 0 ? last_df0 : had_settings && last.df0[0] == '\0' ? disk_count : 0,
                                        FOOT_NEXT);
            if (d0 < 0) {
                leave();
                return;
            }
            df0          = d0 < disk_count ? d0 : -1;
            const int d1 = choose("Which disk in DF1?", NULL, s_disks, disk_count + 1, last_df1 + 1, FOOT_NEXT);
            if (d1 < 0) {
                leave();
                return;
            }
            df1 = d1 - 1;
        }

        // The hard disk: "(none)" first (the menu can make a new one)
        hd = -1;
        if (hd_count > 0) {
            const int h = choose("Which hard disk?",
                                 "The Amiga writes to it at once, as to a real hard disk:\n"
                                 "keep a copy. No save states while it is in.",
                                 s_hds, hd_count + 1, find_name(&s_hds[1], hd_count, last.hd) + 1, FOOT_NEXT);
            if (h < 0) {
                leave();
                return;
            }
            hd = h - 1;
        }

        mem = choose("How much memory?", NULL, s_memory, PORT_MEMORY_COUNT, mem, FOOT_START);
        if (mem < 0) {
            leave();
            return;
        }
    }

    show_screen("Starting...\n\n"
                "Power button  the menu: disks, reset, Kickstart, memory,\n"
                "              view, draw, volume (logo+M, logo+Esc too)\n"
                "Power twice   back to the launcher\n\n"
                "Arrows        joystick and cursor    left space: fire\n"
                "logo+left/middle space: mouse buttons\n"
                "logo+left Alt, logo+right Alt: left and right Amiga\n"
                "logo+F1..F4: F7..F10  logo+Tab: Help  logo+Backspace: Del\n"
                "logo+right Shift: Caps Lock\n"
                "logo+N  next disk in DF0   logo+R  reset   logo+V  view\n"
                "logo+D  draw rate          logo+F  figures\n\n"
                "logo: the logo key (or Fn). Floppy disks are read only;\n"
                "a hard disk (.hdf) is written: keep a copy of it.",
                "Amiga 500 Plus " APP_VERSION);
    ESP_LOGI(TAG, "starting: %s, DF0 %s, DF1 %s, DH0 %s, %s", s_rom_paths[rom], df0 >= 0 ? s_disk_paths[df0] : "-",
             df1 >= 0 ? s_disk_paths[df1] : "-", hd >= 0 ? s_hd_paths[hd] : "-", port_memory[mem].name);
#ifndef AMIGA_RELEASE
    sdlog_flush();
#endif
    const port_config_t config = {
        .kicks      = rom_ptrs,
        .kick_count = rom_count,
        .kick       = rom,
        .disks      = disk_ptrs,
        .disk_count = disk_count,
        .df0        = df0,
        .df1        = df1,
        .hds        = hd_ptrs,
        .hd_count   = hd_count,
        .hd         = hd,
        .hd_write   = last.hd_write,
        .memory     = mem,
        .view       = find_view(last.view),
        .crt        = last.crt,
        .draw       = last.draw,
        .volume     = last.volume,
        .build      = BUILD_NAME,
    };
    port_run(&config, s_message, sizeof(s_message));
    fatal_message(s_message);
}
