// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Amiga (A500, A1200 or CD32): brings up the badge, finds the Kickstart ROMs, disk images
// and CDs in /sd/amiga, and hands over to the port (components/port). It starts
// with the last choices (/sd/amiga/amiga500.cfg) when the user says so;
// else it asks for the machine and memory, the Kickstart, and the disks in DF0 and DF1
// and the hard disk (on the CD32: the CD), with the last choices selected.

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "crashlog.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "port.h"
#include "sdlog.h"
#include "settings.h"
#include "startask.h"
#include "usb_hid.h"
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
static char s_cds[MAX_FILES + 1][NAME_MAX_LEN];  // [0]: "(none)"
static char s_cd_paths[MAX_FILES][NAME_MAX_LEN + 16];
static char s_memory[PORT_MEMORY_COUNT][NAME_MAX_LEN];
static char s_start[2][NAME_MAX_LEN];
static char s_message[600];

// ---- Screens (before the port owns the panel) ----

// The screens' picture: made once (768 KB of PSRAM), drawn again for each
// screen, given back before the port takes the panel (screens_done())
static pax_buf_t s_fb;
static bool      s_fb_made;

// The list on screen (show_list()); heading NULL: none
static struct {
    const char* heading;
    const void* names;
    const char* pad_footer;
    int         count, first, selected, top, rows;
} s_list;

// The USB gamepad and mouse on the screen that waits now (startask.h)
static startask_t s_ask;

static startask_act_t ask_look(void) {
    tpk_menu_usb_t usb;
    usb_hid_menu(&usb);
    return startask_look(&s_ask, &usb, (uint32_t)(esp_timer_get_time() / 1000));
}

static bool screen_begin(pax_buf_t* fb, size_t* h_res, size_t* v_res) {
    bsp_display_color_format_t format = 0;
    bsp_display_endianness_t   endian = 0;
    if (bsp_display_get_parameters(h_res, v_res, &format, &endian) != ESP_OK) {
        return false;
    }
    if (!s_fb_made) {
        // Made and turned once: show_list()'s quick path draws into it as it is
        if (!pax_buf_init(&s_fb, NULL, *h_res, *v_res, PAX_BUF_16_565RGB)) {
            return false;
        }
        pax_buf_reversed(&s_fb, endian == BSP_DISPLAY_ENDIAN_BIG);
        switch (bsp_display_get_default_rotation()) {
            case BSP_DISPLAY_ROTATION_90:
                pax_buf_set_orientation(&s_fb, PAX_O_ROT_CCW);
                break;
            case BSP_DISPLAY_ROTATION_180:
                pax_buf_set_orientation(&s_fb, PAX_O_ROT_HALF);
                break;
            case BSP_DISPLAY_ROTATION_270:
                pax_buf_set_orientation(&s_fb, PAX_O_ROT_CW);
                break;
            default:
                break;
        }
        s_fb_made = true;
    }
    *fb = s_fb;
    pax_background(fb, 0xFF000000);
    pax_draw_text(fb, 0xFF4080FF, pax_font_sky_mono, 24, 48, 40, "Amiga");
    return true;
}

// The second bottom line: the gamepad's buttons, while one is in (NULL: none)
static void pad_line(pax_buf_t* fb, const char* pad_footer) {
    const int y = pax_buf_get_height(fb) - 34;
    pax_simple_rect(fb, 0xFF000000, 40, y, pax_buf_get_width(fb) - 40, 20);
    if (pad_footer != NULL) {
        pax_draw_text(fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, y, pad_footer);
    }
}

static void screen_end(pax_buf_t* fb, size_t h_res, size_t v_res, const char* footer) {
    pax_draw_text(fb, 0xFFA0A0A0, pax_font_sky_mono, 16, 48, pax_buf_get_height(fb) - 56, footer);
    bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(fb));
    bsp_display_wait(UINT32_MAX);  // the driver copies after the call
}

static void screens_done(void) {
    s_list.heading = NULL;
    if (s_fb_made) {
        pax_buf_destroy(&s_fb);
        s_fb_made = false;
    }
}

static void show_screen(const char* message, const char* footer) {
    s_list.heading  = NULL;  // (show_list() draws all again after this)
    pax_buf_t fb    = {0};
    size_t    h_res = 0, v_res = 0;
    if (screen_begin(&fb, &h_res, &v_res)) {
        pax_draw_text(&fb, 0xFFFFFFFF, pax_font_sky_mono, 16, 48, 80, message);
        screen_end(&fb, h_res, v_res, footer);
    }
}

// heading: one line; text: lines below it (or NULL), the list under those;
// footer: the keys; pad_footer: the gamepad's buttons, under it (NULL: no
// gamepad is in). Drawing all of it takes 200-700 ms on the badge (PAX's
// text in the rotated picture): when only the selection moved within the
// lines shown, only its old and its new line are drawn again, and the
// gamepad's line when a gamepad came or went.

static void list_line(pax_buf_t* fb, char names[][NAME_MAX_LEN], int i, int selected, int top, int first) {
    char line[NAME_MAX_LEN + 4];
    snprintf(line, sizeof(line), "%s %.40s", i == selected ? ">" : " ", names[i]);
    pax_draw_text(fb, i == selected ? 0xFFFFFFFF : 0xFF909090, pax_font_sky_mono, 24, 48, top + 34 * (i - first), line);
}

static void show_list(const char* heading, const char* text, char names[][NAME_MAX_LEN], int count, int selected,
                      const char* footer, const char* pad_footer) {
    pax_buf_t     fb    = {0};
    size_t        h_res = 0, v_res = 0;
    const int64_t t0    = esp_timer_get_time();
    if (s_fb_made && s_list.heading == heading && s_list.names == (const void*)names && s_list.count == count &&
        selected >= s_list.first && selected < s_list.first + s_list.rows) {
        // The same list, the selection still in sight: two lines
        bsp_display_color_format_t format = 0;
        bsp_display_endianness_t   endian = 0;
        if (bsp_display_get_parameters(&h_res, &v_res, &format, &endian) != ESP_OK) {
            return;
        }
        fb = s_fb;
        const int old = s_list.selected;
        for (int k = 0; k < 2; k++) {
            const int i = k == 0 ? old : selected;
            pax_simple_rect(&fb, 0xFF000000, 40, s_list.top + 34 * (i - s_list.first), pax_buf_get_width(&fb) - 40, 34);
            list_line(&fb, names, i, selected, s_list.top, s_list.first);
        }
        if (s_list.pad_footer != pad_footer) {
            pad_line(&fb, pad_footer);
            s_list.pad_footer = pad_footer;
        }
        bsp_display_blit(0, 0, h_res, v_res, pax_buf_get_pixels(&fb));
        bsp_display_wait(UINT32_MAX);
        s_list.selected = selected;
        ESP_LOGI(TAG, "list lines drawn in %lu ms", (unsigned long)((esp_timer_get_time() - t0) / 1000));
        return;
    }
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
            list_line(&fb, names, i, selected, top, first);
        }
        pad_line(&fb, pad_footer);
        screen_end(&fb, h_res, v_res, footer);
        s_list.heading    = heading;
        s_list.names      = names;
        s_list.pad_footer = pad_footer;
        s_list.count    = count;
        s_list.first    = first;
        s_list.selected = selected;
        s_list.top      = top;
        s_list.rows     = rows;
    }
    ESP_LOGI(TAG, "list drawn in %lu ms", (unsigned long)((esp_timer_get_time() - t0) / 1000));
}

// Back to the launcher, with the USB host stopped as the port stops it
static void to_launcher(void) {
    usb_hid_stop();
    vTaskDelay(pdMS_TO_TICKS(50));  // (the host's own tasks take it down: the time they have when the port leaves)
    bsp_device_restart_to_launcher();
}

// A message until a key, a button of a gamepad or of a mouse, then back to
// the launcher
static void fatal_message(const char* message) {
    ESP_LOGE(TAG, "%s", message);
    show_screen(message, "Press a key or a gamepad button to return to the launcher");
#ifndef AMIGA_RELEASE
    sdlog_flush();
#endif
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event;
        // A key still down from before is released about now: not an answer
        vTaskDelay(pdMS_TO_TICKS(500));
        xQueueReset(queue);
        startask_open(&s_ask);
        for (;;) {
            if (xQueueReceive(queue, &event, pdMS_TO_TICKS(10)) != pdTRUE) {
                // No key: the gamepad and the mouse (what is down now is not a press)
                if (ask_look() != STARTASK_NONE) {
                    break;
                }
                continue;
            }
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
    to_launcher();
}

static void leave(void) {
#ifndef AMIGA_RELEASE
    sdlog_stop();
#endif
    to_launcher();
}

#ifdef AMIGA_TEST_LEAVE
// A test of the way out with nobody at the badge (make ... TEST=1 LEAVE=20):
// after so many seconds the power button's event goes into the input queue,
// and the question that waits takes it as it takes the button. A release
// build has no script and no log, so the launcher that answers again is the
// whole result.
static void test_leave_task(void* arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(AMIGA_TEST_LEAVE * 1000));
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) == ESP_OK) {
        bsp_input_event_t event = {.type = INPUT_EVENT_TYPE_ACTION};
        event.args_action.type  = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
        event.args_action.state = true;
        xQueueSend(queue, &event, 0);
    }
    vTaskDelete(NULL);
}
#endif

#ifdef AMIGA_TEST_STATE
// The save state test (make ... TEST=1 STATE=1; port.c) must leave whatever
// happens: after so long, a line in its file and the launcher.
#define STATE_TEST_WATCH_S 90
static void state_test_watch_task(void* arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(STATE_TEST_WATCH_S * 1000));
    port_state_test_note("watchdog: %d s, and the test had not left", STATE_TEST_WATCH_S);
    bsp_device_restart_to_launcher();
    vTaskDelete(NULL);
}
#endif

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

// The .iso files a .cue in the list names (its data track) are not discs of
// their own: out of the list
static int drop_cue_tracks(char names[][NAME_MAX_LEN], int count) {
    for (int c = 0; c < count; c++) {
        if (!has_ending(names[c], ".cue")) {
            continue;
        }
        char path[NAME_MAX_LEN + 16];
        snprintf(path, sizeof(path), PORT_DIR "/%.80s", names[c]);
        FILE* f = fopen(path, "r");
        char  line[256];
        while (f != NULL && fgets(line, sizeof(line), f) != NULL) {
            char* q = strchr(line, '"');
            char* e = q ? strchr(q + 1, '"') : NULL;
            if (strncasecmp(line + strspn(line, " \t"), "FILE", 4) != 0 || e == NULL) {
                continue;
            }
            *e = '\0';
            for (int i = 0; i < count; i++) {
                if (i != c && strcasecmp(names[i], q + 1) == 0) {
                    memmove(names[i], names[i + 1], (size_t)(count - i - 1) * NAME_MAX_LEN);
                    count--;
                    if (i < c) {
                        c--;
                    }
                    break;
                }
            }
        }
        if (f != NULL) {
            fclose(f);
        }
    }
    return count;
}

// ---- The chooser ----

// The footers of the choosers: the last question starts the Amiga
static const char FOOT_NEXT[]  = "Up and down to choose, Enter to go on, Esc to leave";
static const char FOOT_START[] = "Up and down to choose, Enter to start, Esc to leave";
// The line under them while a gamepad is in (60 letters fit the screen)
static const char PAD_NEXT[]  = "Gamepad: D-pad or stick, A or Start to go on, B to leave";
static const char PAD_START[] = "Gamepad: D-pad or stick, A or Start to start, B to leave";

// The place of the chosen name, or -1 to leave. selected: the one to start on.
// By the badge's keys (and a USB keyboard's), by a USB gamepad or by a USB
// mouse: startask.h.
static int choose(const char* heading, const char* text, char names[][NAME_MAX_LEN], int count, int selected,
                  const char* footer) {
    QueueHandle_t queue = NULL;
    if (bsp_input_get_queue(&queue) != ESP_OK) {
        return selected;
    }
    if (selected < 0 || selected >= count) {
        selected = 0;
    }
    const char* const pad_footer = footer == FOOT_START ? PAD_START : PAD_NEXT;
    startask_open(&s_ask);
    bool pad_in = s_ask.pad;  // a gamepad is in: its line shows
    show_list(heading, text, names, count, selected, footer, pad_in ? pad_footer : NULL);
    vTaskDelay(pdMS_TO_TICKS(300));  // the key that started the app is not an answer
    xQueueReset(queue);
    bool moved = false;  // the selection moved since the last picture
    for (;;) {
        // A picture when no other key waits: a held key's repeats move the
        // line without one each
        if ((moved || pad_in != s_ask.pad) && uxQueueMessagesWaiting(queue) == 0) {
            pad_in = s_ask.pad;
            show_list(heading, text, names, count, selected, footer, pad_in ? pad_footer : NULL);
            moved = false;
        }
        bsp_input_event_t event;
        if (xQueueReceive(queue, &event, pdMS_TO_TICKS(10)) != pdTRUE) {
            // No key: the gamepad and the mouse. A direction that is held
            // stops at the end of the list; a new press goes round.
            switch (ask_look()) {
                case STARTASK_UP:
                    if (selected > 0 || !s_ask.repeated) {
                        selected = (selected + count - 1) % count;
                        moved    = true;
                    }
                    break;
                case STARTASK_DOWN:
                    if (selected < count - 1 || !s_ask.repeated) {
                        selected = (selected + 1) % count;
                        moved    = true;
                    }
                    break;
                case STARTASK_CHOOSE:
                    return selected;
                case STARTASK_BACK:
                    return -1;
                default:
                    break;
            }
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
                moved    = true;
                break;
            case BSP_INPUT_NAVIGATION_KEY_DOWN:
                selected = (selected + 1) % count;
                moved    = true;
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

// The badge's time zone, which the launcher keeps in NVS. Without it every
// time is UTC: the day and time on a save state's row, and the times of the
// files on the card (FAT keeps local time, and stat() reads it back as local
// time, so both must run with the zone). The clock itself is the system's,
// which the launcher set from the badge's clock: it is right at the start.
static char s_zone[64];

static void set_time_zone(void) {
    nvs_handle_t nvs;
    if (nvs_open("system", NVS_READONLY, &nvs) == ESP_OK) {
        size_t size = sizeof(s_zone);
        if (nvs_get_str(nvs, "tz", s_zone, &size) != ESP_OK) {
            s_zone[0] = '\0';
        }
        nvs_close(nvs);
    }
    if (s_zone[0] != '\0') {
        setenv("TZ", s_zone, 1);
        tzset();
    }
}

void app_main(void) {
    // Never run, only there: it moves the end of the code off a 64 KB page edge. The bootloader does not map a last
    // page that holds at most 0x20 bytes, and the release build of 73c9e8e hung before app_main() for its last 28.
    // tools/check-page-tail.py stops a build that ends so again: change the size here.
#ifdef __riscv  // (not in the test on the PC, hosttest/starttest.c)
    __asm__ volatile("j 1f\n.space 128\n1:");
#endif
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
    set_time_zone();  // (before the first file is written)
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
    // The USB host before the first screen: a gamepad, a mouse or a USB
    // keyboard answers the questions like the badge's keys. It takes its
    // memory here, before the card and before the Amiga, in every run.
    usb_hid_start();
#ifdef AMIGA_TEST_LEAVE
    xTaskCreate(test_leave_task, "test-leave", 2048, NULL, 5, NULL);
#endif
    if (mount_sd_card() != ESP_OK) {
        fatal_message("No SD card found.\n\nPut a Kickstart ROM and disk images in\n" FOLDER " on the SD card.");
        return;
    }
    mkdir(PORT_DIR, 0777);
    mkdir(PORT_OWN, 0777);  // (a test build's own folder; else the same one)
#ifdef AMIGA_TEST_STATE
    {
        const time_t now = time(NULL);
        struct tm    tm;
        localtime_r(&now, &tm);
        port_state_test_note("save state test: Amiga " APP_VERSION ", %s build, %04d-%02d-%02d %02d:%02d:%02d",
                             BUILD_NAME, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min,
                             tm.tm_sec);
        xTaskCreate(state_test_watch_task, "state-watch", 6144, NULL, 5, NULL);
        usb_hid_cost_t usb;
        if (usb_hid_cost(&usb)) {
            port_state_test_note("USB host: started in %d ms before the card; it took %d bytes of internal memory "
                                 "and %d of PSRAM, free after it %d and %d",
                                 usb.ms, usb.internal, usb.psram, usb.internal_free, usb.psram_free);
        } else {
            port_state_test_note("USB host: it did not start");
        }
    }
#endif
#ifndef AMIGA_RELEASE
    // No serial console on the Tanmatsu: the log goes to the card
    sdlog_start(PORT_LOG, PORT_LOG_OLD);
    ESP_LOGI(TAG, "Amiga " APP_VERSION " %s build starting", BUILD_NAME);
    {
        const time_t now = time(NULL);
        struct tm    tm;
        localtime_r(&now, &tm);
        ESP_LOGI(TAG, "clock: %04d-%02d-%02d %02d:%02d:%02d, time zone %s", tm.tm_year + 1900, tm.tm_mon + 1,
                 tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, s_zone[0] != '\0' ? s_zone : "not set: UTC");
    }
    {
        usb_hid_cost_t usb;
        if (usb_hid_cost(&usb)) {
            ESP_LOGI(TAG, "USB host: started in %d ms before the card; it took %d bytes of internal memory and %d of "
                          "PSRAM, free after it %d and %d",
                     usb.ms, usb.internal, usb.psram, usb.internal_free, usb.psram_free);
        } else {
            ESP_LOGW(TAG, "USB host: it did not start");
        }
    }
    crashlog_report();
    crashlog_report_stall();
    sdlog_flush();
#endif
    if (crashed) {
        leave();  // this run only reported the crash of the one before
        return;
    }

    static const char* const rom_endings[]  = {".rom", NULL};
    static const char* const disk_endings[] = {".adf", ".adz", ".dms", NULL};
    static const char* const hd_endings[]   = {".hdf", NULL};
    static const char* const cd_endings[]   = {".cue", ".iso", NULL};
    int       rom_count  = find_files(s_roms, rom_endings);
    const int cd_count   = drop_cue_tracks(&s_cds[1], find_files(&s_cds[1], cd_endings));
    strcpy(s_cds[0], "(none)");
    // The CD32's extended ROM and its FMV card's are not Kickstarts to choose:
    // the first of each is the CD32's
    for (int i = 0; i < rom_count;) {
        char path[NAME_MAX_LEN + 16];
        snprintf(path, sizeof(path), PORT_DIR "/%.80s", s_roms[i]);
        if (port_is_cd32_fmv(path)) {
            static bool have_fmv;
            if (!have_fmv) {
                port_set_cd32_fmv(path);
                have_fmv = true;
                ESP_LOGI(TAG, "the CD32's FMV ROM: %s", path);
            }
            memmove(s_roms[i], s_roms[i + 1], (size_t)(rom_count - i - 1) * NAME_MAX_LEN);
            rom_count--;
        } else if (port_is_cdtv_ext(path)) {
            static bool have_cdtv;
            if (!have_cdtv) {
                port_set_cdtv_ext(path);
                have_cdtv = true;
                ESP_LOGI(TAG, "the CDTV's extended ROM: %s", path);
            }
            memmove(s_roms[i], s_roms[i + 1], (size_t)(rom_count - i - 1) * NAME_MAX_LEN);
            rom_count--;
        } else if (port_is_cd32_ext(path)) {
            static bool have_ext;
            if (!have_ext) {
                port_set_cd32_ext(path);
                have_ext = true;
                ESP_LOGI(TAG, "the CD32's extended ROM: %s", path);
            }
            memmove(s_roms[i], s_roms[i + 1], (size_t)(rom_count - i - 1) * NAME_MAX_LEN);
            rom_count--;
        } else {
            i++;
        }
    }
    const int disk_count = find_files(&s_disks[1], disk_endings);
    const int hd_count   = find_files(&s_hds[1], hd_endings);
    strcpy(s_disks[0], "(none)");
    strcpy(s_hds[0], "(none)");
    ESP_LOGI(TAG, "%d Kickstart ROM(s), %d disk image(s), %d hard disk(s), %d CD(s) in " PORT_DIR, rom_count,
             disk_count, hd_count, cd_count);
    if (rom_count == 0) {
        fatal_message("No Kickstart ROM found.\n\n"
                      "Copy a Kickstart ROM of an Amiga 500\n"
                      "or 1200 (1.3 or 3.1, a file that ends in .rom)\n"
                      "and disk images (.adf .adz .dms) to the folder\n" FOLDER " on the SD card.");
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
    static const char* cd_ptrs[MAX_FILES];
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
#ifdef AMIGA_TEST_STATE
    // The save state test: the choices are those of the state it will load
    // (port.c), with no sound
    const bool had_settings = port_state_test_choices(&last);
    last.volume             = 0;
#else
    const bool had_settings = settings_load(&last, PORT_SETTINGS);
#endif
    int        rom          = find_name(s_roms, rom_count, last.kick);
    int        df0          = find_name(&s_disks[1], disk_count, last.df0);
    int        df1          = find_name(&s_disks[1], disk_count, last.df1);
    int        hd           = find_name(&s_hds[1], hd_count, last.hd);
    int        cd           = find_name(&s_cds[1], cd_count, last.cd);
    int        mem          = port_memory_find(last.model, last.chip_kb, last.slow_kb, last.fast_kb);
    if (mem < 0) {
        mem = 0;
    }
#ifdef AMIGA_TEST_STATE
    // (the load then says that slot 1 is empty: its name is the disk's)
    if (had_settings && last.df0[0] != '\0' && df0 < 0) {
        port_state_test_note("the state's disk in DF0 is not in " PORT_DIR ": %s", last.df0);
    }
    if (had_settings && last.cd[0] != '\0' && cd < 0) {
        port_state_test_note("the state's CD is not in " PORT_DIR ": %s", last.cd);
    }
#endif
    ESP_LOGI(TAG, "last choices%s: kick %s, DF0 %s, DF1 %s, memory %d", had_settings ? "" : " (none)",
             last.kick[0] ? last.kick : "-", last.df0[0] ? last.df0 : "-", last.df1[0] ? last.df1 : "-", mem);

    // With last choices whose Kickstart is still there: start with them, or choose again
    bool ask_all = true;
    if (had_settings && rom >= 0) {
        if (port_model_cd(port_memory[mem].model)) {
            snprintf(s_message, sizeof(s_message), "Machine    %s\nKickstart  %.40s\nCD         %.40s", s_memory[mem],
                     s_roms[rom], cd >= 0 ? s_cds[cd + 1] : "(none)");
        } else {
            snprintf(s_message, sizeof(s_message),
                     "Machine    %s\nKickstart  %.40s\nDF0        %.40s\nDF1        %.40s\nHard disk  %.40s%s",
                     s_memory[mem], s_roms[rom], df0 >= 0 ? s_disks[df0 + 1] : "(none)",
                     df1 >= 0 ? s_disks[df1 + 1] : "(none)", hd >= 0 ? s_hds[hd + 1] : "(none)",
                     hd >= 0 && !last.hd_write ? " (read only)" : "");
        }
        strcpy(s_start[0], "Start");
        strcpy(s_start[1], "Choose again");
#ifdef AMIGA_TEST_STATE
        const int answer = 0;  // (the state test: nobody is asked)
#elif !defined(AMIGA_RELEASE)
        // (debug builds: an autorun file starts with them, nobody asked; port.c)
        struct stat auto_st;
        const int   answer = stat(PORT_OWN "/autorun", &auto_st) == 0
                                 ? 0
                                 : choose("The last choices:", s_message, s_start, 2, 0, FOOT_NEXT);
#else
        const int answer = choose("The last choices:", s_message, s_start, 2, 0, FOOT_NEXT);
#endif
        if (answer < 0) {
            leave();
            return;
        }
        ask_all = answer == 1;
        if (!ask_all && (!port_check_kickstart(s_rom_paths[rom], s_message, sizeof(s_message)) ||
                         !port_memory_fits(mem, s_message, sizeof(s_message)))) {
            show_screen(s_message, "Choose again in a moment");
            vTaskDelay(pdMS_TO_TICKS(3000));
            ask_all = true;
        }
    }

#ifdef AMIGA_TEST_STATE
    if (ask_all) {
        // (the questions would wait for a player)
        port_state_test_note("cannot start: %s", !had_settings ? "no state to take the choices from (the line above)"
                                                 : rom < 0     ? "the state's Kickstart is not in " PORT_DIR
                                                               : s_message);
        leave();
        return;
    }
#endif
    if (ask_all) {
        // The machine first, then its Kickstart, then the CD (the CD32) or
        // the disks and the hard disk
        bool cd32_kick;
        for (;;) {
            mem = choose("Which Amiga, and how much memory?", NULL, s_memory, PORT_MEMORY_COUNT, mem, FOOT_NEXT);
            if (mem < 0) {
                leave();
                return;
            }
            cd32_kick = port_model_cd(port_memory[mem].model);  // (the CD32 or the CDTV)
            const bool floppies = !cd32_kick && (disk_count > 0 || hd_count > 0);
            const bool last_step = !floppies && !(cd32_kick && cd_count > 0);
            // A Kickstart this machine runs on (an A1200 ROM only on the
            // A1200, an A500 one only on the A500): asked again until one fits
            bool fits = false;
            // (the list starts on the last one, or else on the first that fits)
            if (rom_count > 1 && !(rom >= 0 && port_check_kickstart(s_rom_paths[rom], s_message, sizeof(s_message)) &&
                                   port_memory_fits(mem, s_message, sizeof(s_message)))) {
                for (int i = 0; i < rom_count; i++) {
                    if (port_check_kickstart(s_rom_paths[i], s_message, sizeof(s_message)) &&
                        port_memory_fits(mem, s_message, sizeof(s_message))) {
                        rom = i;
                        break;
                    }
                }
            }
            for (;;) {
                if (rom_count > 1) {
                    rom = choose("Which Kickstart?", NULL, s_roms, rom_count, rom >= 0 ? rom : 0,
                                 last_step ? FOOT_START : FOOT_NEXT);
                } else {
                    rom = 0;
                }
                if (rom < 0) {
                    leave();
                    return;
                }
                fits = port_check_kickstart(s_rom_paths[rom], s_message, sizeof(s_message)) &&
                       port_memory_fits(mem, s_message, sizeof(s_message));
                if (fits || rom_count == 1) {
                    break;
                }
                show_screen(s_message, "Choose another one in a moment");
                vTaskDelay(pdMS_TO_TICKS(3000));
            }
            if (fits) {
                break;
            }
            // The only Kickstart does not fit: another machine
            show_screen(s_message, "Choose another machine in a moment");
            vTaskDelay(pdMS_TO_TICKS(3000));
        }

        // The CD32: a CD, no floppy or hard disks
        df0 = df1 = -1;
        hd        = -1;
        if (cd32_kick) {
            cd = -1;
            if (cd_count > 0) {
                const int c = choose("Which CD?", NULL, s_cds, cd_count + 1, find_name(&s_cds[1], cd_count, last.cd) + 1,
                                     FOOT_START);
                if (c < 0) {
                    leave();
                    return;
                }
                cd = c - 1;
            }
        }

        // DF0: the disks, then "(none)" at the end; DF1: "(none)" first
        if (disk_count > 0 && !cd32_kick) {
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
            const int d1 = choose("Which disk in DF1?", NULL, s_disks, disk_count + 1, last_df1 + 1,
                                  hd_count > 0 ? FOOT_NEXT : FOOT_START);
            if (d1 < 0) {
                leave();
                return;
            }
            df1 = d1 - 1;
        }

        // The hard disk: "(none)" first (the menu can make a new one)
        if (hd_count > 0 && !cd32_kick) {
            const int h = choose("Which hard disk?",
                                 "The Amiga writes to it at once, as to a real hard disk:\n"
                                 "keep a copy. No save states while it is in.",
                                 s_hds, hd_count + 1, find_name(&s_hds[1], hd_count, last.hd) + 1, FOOT_START);
            if (h < 0) {
                leave();
                return;
            }
            hd = h - 1;
        }
    }

    show_screen("Starting...\n\n"
                "Power button  the menu: disks, reset, Kickstart, machine,\n"
                "              view, draw, volume (logo+M, logo+Esc too)\n"
                "Power twice   back to the launcher\n\n"
                "Arrows        joystick and cursor    left space: fire\n"
                "logo+left/middle space: mouse buttons\n"
                "logo+left Alt, logo+right Alt: left and right Amiga\n"
                "logo+F1..F4: F7..F10  logo+Tab: Help  logo+Backspace: Del\n"
                "logo+right Shift: Caps Lock\n"
                "logo+N  next disk in DF0   logo+R  reset   logo+V  view\n"
                "logo+D  draw rate          logo+F  figures\n\n"
                "logo: the logo key (or Fn). Floppy disks are read only\n"
                "unless FD writes is on (menu); a hard disk (.hdf) is\n"
                "written: keep a copy of it.",
                "Amiga " APP_VERSION);
    const bool on_cd32 = port_model_cd(port_memory[mem].model);
    if (on_cd32) {
        df0 = df1 = hd = -1;
    }
    for (int i = 0; i < cd_count; i++) {
        snprintf(s_cd_paths[i], sizeof(s_cd_paths[i]), PORT_DIR "/%.80s", s_cds[i + 1]);
        cd_ptrs[i] = s_cd_paths[i];
    }
    ESP_LOGI(TAG, "starting: %s, DF0 %s, DF1 %s, DH0 %s, CD %s, %s", s_rom_paths[rom],
             df0 >= 0 ? s_disk_paths[df0] : "-", df1 >= 0 ? s_disk_paths[df1] : "-", hd >= 0 ? s_hd_paths[hd] : "-",
             on_cd32 && cd >= 0 ? s_cd_paths[cd] : "-", port_memory[mem].name);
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
#ifdef AMIGA_TEST_STATE
        .hd_write   = false,  // (the state test: the Amiga writes to no disk)
        .fd_write   = false,
#else
        .hd_write   = last.hd_write,
        .fd_write   = last.fd_write,
#endif
        .port1_joy  = last.port1_joy,
        .cds        = cd_ptrs,
        .cd_count   = cd_count,
        .cd         = on_cd32 ? cd : -1,
        .memory     = mem,
        .view       = find_view(last.view),
        .crt        = last.crt,
        .draw       = last.draw,
        .volume     = last.volume,
        .build      = BUILD_NAME,
    };
    screens_done();  // the port draws on the panel itself
    // A button that answered the last question is not the Amiga's fire
    // button until it was let go
    usb_hid_menu_closed();
#if !defined(AMIGA_RELEASE) || defined(AMIGA_TEST_STATE)
    // What the Amiga finds, with the USB host and what is plugged in served
    {
        const unsigned internal = (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        const unsigned psram    = (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
        const unsigned largest  = (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        ESP_LOGI(TAG, "before the Amiga starts: internal memory %u free, PSRAM %u free, largest block %u", internal,
                 psram, largest);
#ifdef AMIGA_TEST_STATE
        port_state_test_note("before the Amiga starts: internal memory %u free, PSRAM %u free, largest block %u",
                             internal, psram, largest);
#endif
    }
#endif
    port_run(&config, s_message, sizeof(s_message));
    fatal_message(s_message);
}
