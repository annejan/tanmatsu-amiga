// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Amiga for Tanmatsu: brings up the badge, finds the Kickstart ROMs and the
// disk images on the SD card, lets the player choose, and hands over to the
// emulator (components/amiga).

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
#include "sdlog.h"
#include "amiga_tanmatsu.h"

static char const TAG[] = "main";

// What the list on the panel holds: disk images, or Kickstart ROMs.
#define MAX_FILES 64
// uae4all keeps "<disk path>.asf" in 104 bytes (savestate.cpp): with
// "/sd/amiga/" in front, a name can have 89 characters. Longer ones are
// left out of the list.
#define NAME_MAX_LEN 81
#define LIST_ROWS 8

// Makes a picture as large as the panel, turned the way the panel is, with
// the title on it. Only used before the engine owns the display.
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
    pax_draw_text(fb, 0xFFFF8A00, pax_font_sky_mono, 24, 48, 40, "Amiga 500");
    return true;
}

// Puts the picture on the panel. The engine does not clear the panel, so
// the screen stays up until the game draws its first picture.
static void screen_end(pax_buf_t* fb, size_t h_res, size_t v_res, const char* footer) {
    pax_draw_text(fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, pax_buf_get_height(fb) - 56, footer);
    bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(fb));
    // The panel driver copies the picture after the call: wait for that
    // before the picture goes away.
    bsp_display_wait(UINT32_MAX);
    pax_buf_destroy(fb);
}

// Draws a screen with the title, a message and a footer.
static void show_screen(const char* message, const char* footer) {
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, message);
        screen_end(&fb, h_res, v_res, footer);
    }
}

// Draws a list of file names, with a mark at the one that Enter starts.
static void show_list(const char* heading, char names[][NAME_MAX_LEN], int count, int selected) {
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, heading);
        int first = selected - LIST_ROWS / 2;
        if (first > count - LIST_ROWS) first = count - LIST_ROWS;
        if (first < 0) first = 0;
        for (int i = first; i < count && i < first + LIST_ROWS; i++) {
            char line[NAME_MAX_LEN + 4];
            snprintf(line, sizeof(line), "%s %.44s", i == selected ? ">" : " ", names[i]);
            pax_draw_text(&fb, i == selected ? 0xFFFFFFFF : 0xFF909090, pax_font_sky_mono, 24, 48,
                          120 + 34 * (i - first), line);
        }
        screen_end(&fb, h_res, v_res, "Up and down to choose, Enter to start, Esc to leave");
    }
}

// Shows a message on the panel until a key is pressed, then returns to the
// launcher.
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press any key to return to the launcher");

    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        // A key that was down when the game stopped is released about now:
        // that is not an answer. Nor is a USB mouse, which the player may
        // still move: its buttons, its wheel and a quick move all come as
        // navigation keys. Every key of the badge and of a USB keyboard
        // sends a scancode when it goes down, and a mouse sends none.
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
        }
    }
    bsp_device_restart_to_launcher();
}

// The BSP owns the SD card. A card that was busy in the launcher a moment ago
// can need a second try.
static esp_err_t mount_sd_card(void) {
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = bsp_storage_mount(BSP_STORAGE_TYPE_SDCARD, AMIGA_SD_MOUNT);
        if (err == ESP_OK) {
            return ESP_OK;
        }
        ESP_LOGW(TAG, "SD mount attempt %d failed: %s", attempt + 1, esp_err_to_name(err));
        vTaskDelay(pdMS_TO_TICKS(300));
    }
    return err;
}

static bool file_exists(const char* path) {
    struct stat st;
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

static bool has_ending(const char* name, const char* ending) {
    const size_t n = strlen(name), e = strlen(ending);
    return n > e && strcasecmp(name + n - e, ending) == 0;
}

static int by_name(const void* a, const void* b) {
    return strcasecmp((const char*)a, (const char*)b);
}

// Fills names[] with the files in the data folder that have one of the
// endings, sorted. Returns how many.
static int find_files(char names[][NAME_MAX_LEN], const char* const* endings) {
    int  count = 0;
    DIR* dir   = opendir(AMIGA_DATA_DIR);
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

// Lets the player choose one of names[]. Returns its place, or -1 when the
// player wants to leave.
static int choose(const char* heading, char names[][NAME_MAX_LEN], int count) {
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) != ESP_OK) {
        return 0;
    }
    int selected = 0;
    show_list(heading, names, count, selected);
    // The key that started the app in the launcher is not an answer.
    vTaskDelay(pdMS_TO_TICKS(300));
    xQueueReset(queue);

    for (;;) {
        bsp_input_event_t event;
        if (xQueueReceive(queue, &event, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        // One key is several events. The navigation events have all the
        // keys of this menu, and the three space bars each have their own.
        if (event.type != INPUT_EVENT_TYPE_NAVIGATION || !event.args_navigation.state) {
            continue;
        }
        switch (event.args_navigation.key) {
            case BSP_INPUT_NAVIGATION_KEY_UP:
                selected = (selected + count - 1) % count;
                show_list(heading, names, count, selected);
                break;
            case BSP_INPUT_NAVIGATION_KEY_DOWN:
                selected = (selected + 1) % count;
                show_list(heading, names, count, selected);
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

static void leave(void) {
#ifndef AMIGA_RELEASE
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

void app_main(void) {
    const bool crashed = crashlog_pending();
#ifdef AMIGA_RELEASE
    // A release build keeps no crash report: after a crash, go back to the
    // launcher instead of starting the game again.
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
        ESP_LOGE(TAG, "Failed to initialize BSP: %s", esp_err_to_name(res));
        bsp_device_restart_to_launcher();
        return;
    }

    if (mount_sd_card() != ESP_OK) {
        fatal_message("No SD card found.\n\nPut a Kickstart ROM and disk images in\n" AMIGA_FOLDER " on the SD card.");
        return;
    }

    mkdir(AMIGA_DATA_DIR, 0777);
#ifndef AMIGA_RELEASE
    // The P4 has no serial console on the Tanmatsu: keep the log on the card.
    sdlog_start(AMIGA_DATA_DIR "/log.txt", AMIGA_DATA_DIR "/log.old.txt");
    // The emulator's own messages, on stdout and stderr. With picolibc, stderr
    // is a plain global pointer that shares one static stream with stdout,
    // and freopen() on that does not take: point them at a new stream
    // instead. sdlog keeps the console it saw at the start.
    // A run that only reports a crash keeps the crashed run's stdout.txt.
    FILE* game_log = crashed ? NULL : fopen(AMIGA_DATA_DIR "/stdout.txt", "w");
    if (game_log != NULL) {
        setvbuf(game_log, NULL, _IOLBF, 512);
        stderr = game_log;
        stdout = game_log;
    }
    ESP_LOGI(TAG, "Amiga for Tanmatsu starting");
    // A crash early in start-up must not take its own report with it: write
    // the previous one now, and get it onto the card.
    crashlog_report();
    crashlog_report_stall();
    sdlog_flush();
#endif

    if (crashed) {
        // This run only reports the crash of the previous one (crashlog.c).
#ifndef AMIGA_RELEASE
        sdlog_stop();
#endif
        bsp_device_restart_to_launcher();
        return;
    }

    // The Kickstart ROMs and the disk images on the card. Static: 64 names
    // of 96 bytes do not go on the main task's stack.
    static char roms[MAX_FILES][NAME_MAX_LEN];
    static char disks[MAX_FILES][NAME_MAX_LEN];
    static const char* const rom_endings[]  = {".rom", NULL};
    static const char* const disk_endings[] = {".adf", ".adz", NULL};
    const int rom_count  = find_files(roms, rom_endings);
    const int disk_count = find_files(disks, disk_endings);
    ESP_LOGI(TAG, "%d Kickstart ROM(s), %d disk image(s) in " AMIGA_DATA_DIR, rom_count, disk_count);
    if (rom_count == 0) {
        fatal_message("No Kickstart ROM found.\n\n"
                      "Copy a Kickstart ROM of an Amiga 500\n"
                      "(1.3 or 3.1, a file that ends in .rom)\n"
                      "and your disk images (.adf) to the\n"
                      "folder " AMIGA_FOLDER " on the SD card.");
        return;
    }

    // uae4all's text and splash pictures: it leaves without a word when one
    // is missing (menu/menu.cpp, init_text()).
    static const char* const data_files[] = {"text.bmp", "background.bmp", "window.bmp", "splash.bmp"};
    for (size_t i = 0; i < sizeof(data_files) / sizeof(data_files[0]); i++) {
        char path[64];
        snprintf(path, sizeof(path), AMIGA_DATA_DIR "/data/%s", data_files[i]);
        if (!file_exists(path)) {
            fatal_message("The emulator's own files are missing.\n\n"
                          "Copy the folder data of uae4all to\n" AMIGA_FOLDER "/data on the SD card.");
            return;
        }
    }

    int rom = 0;
    if (rom_count > 1) {
        // kick.rom is the default: first in the list.
        for (int i = 0; i < rom_count; i++) {
            if (strcasecmp(roms[i], "kick.rom") == 0 && i != 0) {
                char first[NAME_MAX_LEN];
                strcpy(first, roms[i]);
                memmove(roms[1], roms[0], (size_t)i * NAME_MAX_LEN);
                strcpy(roms[0], first);
            }
        }
        rom = choose("Which Kickstart?", roms, rom_count);
        if (rom < 0) {
            leave();
            return;
        }
    }
    int disk = -1;
    if (disk_count > 0) {
        disk = choose("Which disk in DF0?", disks, disk_count);
        if (disk < 0) {
            leave();
            return;
        }
    }

    // uae4all keeps the ROM's path in 64 bytes and a disk's in 128.
    static char rom_path[64];
    static char disk_path[128];
    if (snprintf(rom_path, sizeof(rom_path), AMIGA_DATA_DIR "/%s", roms[rom]) >= (int)sizeof(rom_path)) {
        fatal_message("The name of the Kickstart ROM is too long.\n\nMake it shorter, as kick.rom.");
        return;
    }
    if (disk >= 0) {
        snprintf(disk_path, sizeof(disk_path), AMIGA_DATA_DIR "/%s", disks[disk]);
    }

    show_screen("Starting...", "Leave with the power button");
    ESP_LOGI(TAG, "Starting with %s and %s", rom_path, disk >= 0 ? disk_path : "no disk");
#ifndef AMIGA_RELEASE
    sdlog_flush();
#endif
    amiga_tanmatsu_start(rom_path, disk >= 0 ? disk_path : NULL);
}
