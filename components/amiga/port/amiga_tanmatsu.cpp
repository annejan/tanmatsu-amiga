// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Starts uae4all on its own task and gives it a way out.
//
// uae4all's own start menu (menu/menu_main.cpp) is not built: main/main.c
// chooses the disk image before the emulator starts, and run_mainMenu()
// below hands that choice over, with the settings the menu would have set.

#include "amiga_tanmatsu.h"

#include "crashlog.h"
#include "sdl12_tanmatsu.h"
#include "sdlog.h"
#include "usb_hid.h"

#include "bsp/device.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "esp_private/esp_clk.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

#include <SDL.h>

#include <dirent.h>
#include <strings.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

static const char TAG[] = "amiga";

// uae4all (main.cpp, disk.cpp, gui.cpp)
void real_main(int argc, char** argv);
extern char romfile[64];
extern char uae4all_image_file[128];
extern char uae4all_image_file2[128];
int uae4all_init_rom(const char* name);

// uae4all's text screen (menu/menu.cpp)
void text_draw_background();
void text_draw_window(int x, int y, int w, int h, const char* title);
void write_text(int x, int y, const char* str);
void write_text_inv(int x, int y, const char* str);
void text_flip(void);

// What menu/menu_main.cpp defines and the rest of uae4all reads.
int mainMenu_vpos      = 1;
int mainMenu_throttle  = 0;
int mainMenu_frameskip = -1;  // automatic, paced to 50 Hz
int mainMenu_sound     = -1;  // on
int mainMenu_autosave  = 0;
int mainMenu_usejoy    = 1;  // the joystick of port/sdl12_events.c, in port 2
int mainMenu_case      = 0;

static char chosen_rom[64];
static char chosen_df0[128];

// uae4all starts with the relative path "kick.rom" (main.cpp,
// default_prefs()) and reads that for its splash screen (menu/menu.cpp,
// init_text()), before run_mainMenu() can name another. The badge has no
// current folder, so every load of the ROM goes to the chosen one (linked
// with -Wl,--wrap=_Z16uae4all_init_romPKc).
extern "C" int __real__Z16uae4all_init_romPKc(const char* name);
extern "C" int __wrap__Z16uae4all_init_romPKc(const char* name)
{
    (void)name;
    const int res = __real__Z16uae4all_init_romPKc(chosen_rom);
    if (res != 0) {
        ESP_LOGE(TAG, "Cannot read the Kickstart ROM %s", chosen_rom);
    }
    return res;
}

// The menu on the power button (or F11): go on, another disk, reset, leave.
// Drawn with uae4all's own text functions (menu/menu.cpp); its font has
// letters, digits and # = . _ - ( ).

#define MENU_DISKS 64
#define MENU_NAME  81   // as NAME_MAX_LEN in main/main.c
#define MENU_ROWS  18

static volatile bool started;  // the emulation runs: the power button opens the menu
static volatile bool in_menu;

static char menu_disks[MENU_DISKS][MENU_NAME];
static int  menu_disk_count;

static bool has_ending(const char* name, const char* ending)
{
    const size_t n = strlen(name), e = strlen(ending);
    return n > e && strcasecmp(name + n - e, ending) == 0;
}

static int by_name(const void* a, const void* b)
{
    return strcasecmp((const char*)a, (const char*)b);
}

static void find_disks(void)
{
    menu_disk_count = 0;
    DIR* dir = opendir(AMIGA_DATA_DIR);
    if (dir == nullptr) {
        return;
    }
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr && menu_disk_count < MENU_DISKS) {
        const char* n = entry->d_name;
        if (n[0] != '.' && strlen(n) < MENU_NAME && (has_ending(n, ".adf") || has_ending(n, ".adz"))) {
            strcpy(menu_disks[menu_disk_count++], n);
        }
    }
    closedir(dir);
    qsort(menu_disks, menu_disk_count, MENU_NAME, by_name);
}

// The key that was pressed, or SDLK_UNKNOWN after 20 ms without one.
static SDLKey menu_key(void)
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_KEYDOWN) {
            return ev.key.keysym.sym;
        }
    }
    SDL_Delay(20);
    return SDLK_UNKNOWN;
}

// A list in a window. Returns the chosen row, or -1 for Esc.
static int menu_list(const char* title, const char* const* rows, int count, int selected)
{
    for (;;) {
        text_draw_background();
        text_draw_window(16, 16, 288, 216, title);
        int first = selected - MENU_ROWS / 2;
        if (first > count - MENU_ROWS) first = count - MENU_ROWS;
        if (first < 0) first = 0;
        for (int i = first; i < count && i < first + MENU_ROWS; i++) {
            char line[34];
            snprintf(line, sizeof(line), "%s", rows[i]);
            if (i == selected) {
                write_text_inv(4, 5 + (i - first), line);
            } else {
                write_text(4, 5 + (i - first), line);
            }
        }
        text_flip();
        switch (menu_key()) {
            case SDLK_UP: selected = (selected + count - 1) % count; break;
            case SDLK_DOWN: selected = (selected + 1) % count; break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SPACE: return selected;
            case SDLK_ESCAPE: return -1;
            default: break;
        }
    }
}

// Returns what uae4all's goMenu() (gui.cpp) expects of its start menu:
// 1 to go on, with the disk now named in uae4all_image_file; 2 to reset.
static int run_menu(void)
{
    static const char* const items[] = {"Back to the Amiga", "Another disk in DF0", "Reset the Amiga",
                                        "Leave to the launcher"};
    int result = 1;
    in_menu    = true;
    switch (menu_list("Amiga", items, 4, 0)) {
        case 1: {
            find_disks();
            if (menu_disk_count == 0) {
                break;
            }
            static const char* rows[MENU_DISKS];
            int current = 0;
            for (int i = 0; i < menu_disk_count; i++) {
                rows[i] = menu_disks[i];
                const char* slash = strrchr(uae4all_image_file, '/');
                if (slash != nullptr && strcmp(slash + 1, menu_disks[i]) == 0) {
                    current = i;
                }
            }
            const int chosen = menu_list("Disk in DF0", rows, menu_disk_count, current);
            if (chosen >= 0) {
                snprintf(uae4all_image_file, 128, AMIGA_DATA_DIR "/%s", menu_disks[chosen]);
                ESP_LOGI(TAG, "DF0: %s", uae4all_image_file);
            }
            break;
        }
        case 2:
            ESP_LOGI(TAG, "Reset");
            result = 2;
            break;
        case 3:
            amiga_tanmatsu_quit();
            break;
        default:
            break;
    }
    in_menu = false;
    return result;
}

// gui_init() calls this before the emulation starts, and goMenu() for the
// menu while it runs.
int run_mainMenu()
{
    if (started) {
        return run_menu();
    }
    strcpy(romfile, chosen_rom);
    strcpy(uae4all_image_file, chosen_df0);
    uae4all_image_file2[0] = '\0';
    ESP_LOGI(TAG, "Kickstart %s, DF0: %s", romfile, uae4all_image_file[0] ? uae4all_image_file : "(none)");
    started = true;
    return 1;
}

// The power button (port/sdl12_events.c): the menu. In the menu, before the
// emulation runs, or twice within a second and a half: leave.
extern "C" void amiga_tanmatsu_power(void)
{
    static int64_t last_us;
    const int64_t  now = esp_timer_get_time();
    if (!started || in_menu || (last_us != 0 && now - last_us < 1500000)) {
        amiga_tanmatsu_quit();
    }
    last_us = now;
    sdl12_tap_key(SDLK_F11, 150);
}

// Musashi's tables and uae4all's chipset state are static; the stack holds
// little more than the call chain. PSRAM is plenty.
#define EMU_STACK_SIZE (256 * 1024)

static TaskHandle_t emu_handle = nullptr;

static void emu_task(void* arg)
{
    (void)arg;
    static char arg0[] = "uae4all";
    static char* argv[] = {arg0, nullptr};
    sdlog_flush();
    // A USB mouse moves the Amiga's pointer, not one on the 320x240
    // picture: without the grab the shim stops its motion at the edges.
    SDL_WM_GrabInput(SDL_GRAB_ON);
    real_main(1, argv);
    ESP_LOGI(TAG, "uae4all returned");
    amiga_tanmatsu_quit();
}

static void alloc_failed(size_t size, uint32_t caps, const char* function)
{
    ESP_LOGW(TAG, "Allocation of %u bytes (caps 0x%x) failed in %s; internal %u free (largest %u), PSRAM %u free",
             (unsigned)size, (unsigned)caps, function ? function : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

#ifndef AMIGA_RELEASE
// Every two seconds: is the emulator alive, and how much memory is left.
static void heartbeat_task(void* arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2000));
        ESP_LOGI(TAG, "alive: CPU %d MHz, internal %u free (largest %u), PSRAM %u free (largest %u), stack %u words left",
                 esp_clk_cpu_freq() / 1000000, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 emu_handle ? (unsigned)uxTaskGetStackHighWaterMark(emu_handle) : 0u);
        sdlog_sync();
        fflush(stdout);
        fsync(fileno(stdout));  // FAT writes a file's size only at fsync or close
    }
}
#endif

extern "C" void amiga_tanmatsu_start(const char* rom, const char* df0)
{
#if CONFIG_PM_ENABLE
    static esp_pm_lock_handle_t pm_lock;
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "amiga", &pm_lock) == ESP_OK) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    heap_caps_register_failed_alloc_callback(alloc_failed);
    snprintf(chosen_rom, sizeof(chosen_rom), "%s", rom);
    snprintf(chosen_df0, sizeof(chosen_df0), "%s", df0 ? df0 : "");

    if (xTaskCreatePinnedToCoreWithCaps(emu_task, "amiga", EMU_STACK_SIZE, nullptr, 5, &emu_handle, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        ESP_LOGE(TAG, "Could not start the emulator task");
    }
    usb_hid_start();
    crashlog_watch();
#ifndef AMIGA_RELEASE
    xTaskCreatePinnedToCore(heartbeat_task, "amiga-heartbeat", 3072, nullptr, 2, nullptr, 1);
#endif
}

extern "C" void amiga_tanmatsu_quit(void)
{
    ESP_LOGI(TAG, "Quitting to the launcher");
    usb_hid_stop();
    fflush(stdout);
    fflush(stderr);
    fsync(fileno(stdout));
    sdlog_stop();
    bsp_device_restart_to_launcher();
    for (;;) {
        vTaskDelay(portMAX_DELAY);
    }
}

extern "C" void amiga_tanmatsu_toggle_fps(void)
{
    // uae4all shows no frame rate of its own; the log has it every 5 s.
}

// uae4all calls exit() when it is done or gives up (linked with
// -Wl,--wrap=exit): back to the launcher.
extern "C" [[noreturn]] void __wrap_exit(int status)
{
    ESP_LOGI(TAG, "exit(%d)", status);
    amiga_tanmatsu_quit();
    for (;;) {
    }
}

// glue/m68k_intrf_musashi.cpp calls this once per emulated frame (50 a
// second on a real PAL Amiga): the emulation speed in the log every 5 s.
void glue_frame_hook(void)
{
#ifndef AMIGA_RELEASE
    static int64_t start;
    static int     frames;
    const int64_t  now = esp_timer_get_time();
    frames++;
    if (start == 0) {
        start = now;
    } else if (now - start >= 5000000) {
        const double fps = frames * 1e6 / (double)(now - start);
        ESP_LOGI(TAG, "%.1f emulated frames a second, %.0f%% of a PAL Amiga", fps, fps * 2.0);
        start  = now;
        frames = 0;
    }
#endif
}
