// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See port.h. The tasks:
//
//   ami-emu   core 1, priority 10   amiga_run_frame(), paced by the sound
//                                   ring as upstream does (two frames ahead
//                                   of the codec), by the timer when there
//                                   is no sound or the codec stops taking it;
//                                   between two frames: what the keys and
//                                   the menu ask (a disk, a reset, a restart,
//                                   a save state saved or loaded) and the
//                                   pause while the menu is open
//   ami-pres  core 0, priority 5    draws the view, the PPA puts it on the
//                                   panel; skips pictures that did not change;
//                                   draws every frame, every 2nd or every 4th
//                                   (auto: as the emulation task decides with
//                                   drawrate.c after each frame)
//   ami-snd   core 0, priority 8    speaker.c
//   caller    core 0, priority 6    keys, the menu, USB mouse and pad, the
//                                   measured line
//
// The emulation task is the only one of this app on core 1; the USB host's
// tasks (badge_hid) and the debug build's log writer and stall watch are on
// core 0 too.

#include "prof.h"
#include "port.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "akiko.h"
#include "cdtv.h"
#include "cdimage.h"
#include "fmv.h"
#include "amiga.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "crashlog.h"
#include "drawrate.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "keys.h"
#include "amenu.h"
#include "overlay.h"
#include "panel.h"
#include "rofiles.h"
#include "sdlog.h"
#include "settings.h"
#include "speaker.h"
#include "stats.h"
#include "tpk_menu.h"
#include "tpk_menu_port.h"
#include "usb_hid.h"
#include "views.h"

static char const TAG[] = "port";

// keys.c knows the BSP's scancodes by number (it is plain C, for the host test)
_Static_assert(KEYS_SC_FN == BSP_INPUT_SCANCODE_FN, "Fn scancode");
_Static_assert(KEYS_SC_SPACE == BSP_INPUT_SCANCODE_SPACE, "space scancode");
_Static_assert(KEYS_SC_RELEASE == BSP_INPUT_SCANCODE_RELEASE_MODIFIER, "release bit");
_Static_assert(KEYS_SC_LOGO == BSP_INPUT_SCANCODE_ESCAPED_LEFTMETA, "logo key scancode");
// The menu's picture fits the panel at factor 1
_Static_assert(TPK_MENU_W <= VIEW_PANEL_W && TPK_MENU_H <= VIEW_PANEL_H, "menu size");

#define ROM_MAX         (512 * 1024)
#define CHIP_MAX_KB     2048
#define SLOW_MAX_KB     512
#define FAST_MAX_KB     8192
#define SOUND_AHEAD     (AMIGA_AUDIO_HZ / 25)  // frames of sound to keep waiting: two video frames
#define SOUND_STALL_US  1000000                // the codec took nothing this long: pace by the timer
#define LINE_US         5000000                // the measured line
#define ROWS_US         1000000                // the figures on screen
#define NOTICE_US       3000000
#define PICFAIL_SLEEP   pdMS_TO_TICKS(20)
#define STOP_WAIT_MS    1000                   // the emulation and the presenter stop for the menu
#define ANSWER_WAIT_MS  10000                  // a disk or a restart done by the emulation task

const port_memory_t port_memory[PORT_MEMORY_COUNT] = {
    {"A500: 512 KB chip + 512 KB slow", 500, 512, 512, 0},
    {"A500: 1 MB chip (ECS Agnus)", 500, 1024, 0, 0},
    {"A500: 1 MB chip + 512 KB slow (ECS Agnus)", 500, 1024, 512, 0},
    {"A500: 512 KB chip + 512 KB slow + 2 MB fast", 500, 512, 512, 2048},
    {"A500: 1 MB chip + 512 KB slow + 4 MB fast", 500, 1024, 512, 4096},
    {"A500 Plus: 2 MB chip (A501+)", 500, 2048, 0, 0},
    {"A500 Plus: 2 MB chip + 4 MB fast", 500, 2048, 0, 4096},
    {"A1200: 2 MB chip (68EC020, AGA)", 1200, 2048, 0, 0},
    {"A1200: 2 MB chip + 4 MB fast", 1200, 2048, 0, 4096},
    {"A1200: 2 MB chip + 8 MB fast", 1200, 2048, 0, 8192},
    {"CD32: 2 MB chip (68EC020, AGA, CD)", 32, 2048, 0, 0},
    {"CDTV: 1 MB chip (68000, CD)", PORT_MODEL_CDTV, 1024, 0, 0},
};

// A choice in at most 33 characters, for the notice: "A1200 2M chip+8M fast"
static const char* memory_short(int memory) {
    static char          text[48];
    const port_memory_t* m = &port_memory[memory];
    int                  n = m->model == 1200 ? snprintf(text, sizeof(text), "A1200 ")
                             : m->model == 32 ? snprintf(text, sizeof(text), "CD32 ")
                             : m->model == PORT_MODEL_CDTV ? snprintf(text, sizeof(text), "CDTV ")
                                              : 0;
    n += m->chip_kb >= 1024
             ? snprintf(text + n, sizeof(text) - n, "%luM chip", (unsigned long)m->chip_kb / 1024)
             : snprintf(text + n, sizeof(text) - n, "%luK chip", (unsigned long)m->chip_kb);
    if (m->slow_kb) {
        n += snprintf(text + n, sizeof(text) - n, "+%luK slow", (unsigned long)m->slow_kb);
    }
    if (m->fast_kb) {
        snprintf(text + n, sizeof(text) - n, "+%luM fast", (unsigned long)m->fast_kb / 1024);
    }
    return text;
}

int port_memory_find(int model, int chip_kb, int slow_kb, int fast_kb) {
    for (int i = 0; i < PORT_MEMORY_COUNT; i++) {
        if (port_memory[i].model == model && (int)port_memory[i].chip_kb == chip_kb &&
            (int)port_memory[i].slow_kb == slow_kb &&
            (int)port_memory[i].fast_kb == fast_kb) {
            return i;
        }
    }
    return -1;
}

static amiga_config_t s_cfg;
static uint8_t*       s_kick;  // the Kickstart in use, as dumped
static uint8_t*       s_load;  // a Kickstart being checked
static uint8_t*       s_rom;   // the machine's working copy
static uint8_t*       s_slow;  // the trapdoor RAM's buffer (used when the memory choice has it)
static uint8_t*       s_fast;  // the fast RAM board's buffer (allocated by the first choice with fast RAM)
static uint32_t       s_rom_size;
static int            s_ks_major, s_ks_minor;

// The configuration, and what the user has chosen since
static const port_config_t* s_conf;
static int                  s_df[2];
static int                  s_kick_index;
static int                  s_memory;

// What the presenter is asked to do
static volatile view_t   s_view = VIEW_PAL;
static bool              s_crt  = true;  // amiga_set_crt_colours()
static volatile int      s_draw = DRAW_AUTO;  // the setting: DRAW_AUTO, 1, 2, 4
static volatile int      s_draw_now = 1;      // the rate in use (auto: drawrate.c's)
static volatile int      s_auto_now = 1;      // what auto uses now (with a fixed rate: 1, where auto starts)
static volatile bool     s_redraw;  // draw the next picture even if it is the same
static volatile bool     s_quit;
static volatile bool     s_sound;          // the speaker runs
static volatile bool     s_timer_pacing;
static volatile uint32_t s_frames;
static volatile uint32_t s_built;  // frames with a picture (amiga_build_picture()), ever

static TaskHandle_t  s_emu_task, s_pres_task;
static volatile bool s_emu_done, s_pres_done;

// The menu stops the emulation task at a frame boundary (s_pause, answered
// by s_paused) and the presenter (s_hold, answered by s_held)
static volatile bool s_pause, s_paused;
static volatile bool s_hold, s_held;

// What the emulation task does between two frames, for the keys (Fn+N)
// and the menu: the floppy code is not safe to call while
// amiga_run_frame() runs (eject sets the drive's image to NULL, insert
// reads the new one into the same buffer), and a restart replaces the
// whole machine. The caller's task fills in the request and sets s_req;
// the emulation task does it, sets s_answer and clears s_req.
typedef enum { REQ_NONE, REQ_INSERT, REQ_EJECT, REQ_RESET, REQ_RESTART, REQ_SAVE, REQ_LOAD, REQ_HD, REQ_FD_WRITE, REQ_CD } req_t;
enum { ANSWER_NONE, ANSWER_OK, ANSWER_FAILED };
static int  s_req = REQ_NONE;
static int  s_answer;
static int  s_req_drive, s_req_index, s_req_kick, s_req_memory;
static char s_req_message[64];  // why a restart, a save or a load failed (for the menu's note line)

// The counters (stats.h): the tasks add to them under the lock
static portMUX_TYPE     s_mux = portMUX_INITIALIZER_UNLOCKED;
static stats_counters_t s_cnt;

// The text box: drawn by the caller's task, copied by the presenter
static overlay_t*        s_box;
static SemaphoreHandle_t s_box_lock;
static volatile bool     s_box_shown;

// The source picture and a line for super-hires frames; the menu's picture
static uint16_t* s_src;
static uint16_t  s_tmp[AMIGA_SCREEN_WIDTH * 2];
static uint16_t* s_menu_pic;
#ifndef AMIGA_RELEASE
// (debug builds, for a test's pictures: what is on the panel now)
static volatile bool s_in_menu;           // the menu's picture, not the Amiga's
#endif
#if !defined(AMIGA_RELEASE) || defined(AMIGA_TEST_STATE)
// (for a test's pictures too, and for the save state test's)
static volatile int  s_shown_w, s_shown_h;  // the Amiga's in s_src; 0: none, or the FMV card's YUV
#endif

// ---- Names ----

static const char* base_name(const char* path) {
    const char* slash = path ? strrchr(path, '/') : NULL;
    return slash ? slash + 1 : (path ? path : "-");
}

static const char* disk_name(int index) {
    return index >= 0 && index < s_conf->disk_count ? base_name(s_conf->disks[index]) : "";
}

// The hard disks: the config's, and those the menu made in this run
#define HD_MAX (PORT_MAX_FILES + PORT_NEW_HDS)
static char        s_hd_path[HD_MAX][96];
static const char* s_hd_names[HD_MAX];
static int         s_hd_count;
static int         s_hd = -1;           // index into s_hd_path, -1: none
static bool        s_hd_write = true;   // the Amiga may write to it

static const char* hd_name(int index) {
    return index >= 0 && index < s_hd_count ? s_hd_names[index] : "";
}

// Hard disk `index` into DH0: (-1: none), writable as s_hd_write says
// (the emulation task, or before the first frame). The Amiga sees it at
// its next start: Kickstart mounts the disk while it boots.
static bool insert_hd(int index) {
    amiga_hd_eject(0);  // (closes the image: what was written is on the card)
    if (index < 0) {
        ESP_LOGI(TAG, "DH0: none");
        return true;
    }
    rofiles_hdf_writable(s_hd_write);
    if (!amiga_hd_insert(0, s_hd_path[index])) {
        ESP_LOGW(TAG, "DH0: cannot use %s", s_hd_path[index]);
        return false;
    }
    ESP_LOGI(TAG, "DH0: %s (%s)", s_hd_path[index], amiga_hd_write_protected(0) ? "write protected" : "written");
    return true;
}

// A new blank hard disk of mb MB in PORT_DIR (the caller's task, the
// Amiga standing still). Its index, or -1.
static int new_hd(int mb) {
    if (s_hd_count >= HD_MAX) {
        return -1;
    }
    char path[96];
    for (int k = 1; k < 100; k++) {
        struct stat st;
        if (k == 1) {
            snprintf(path, sizeof(path), PORT_DIR "/harddisk-%dmb.hdf", mb);
        } else {
            snprintf(path, sizeof(path), PORT_DIR "/harddisk-%dmb-%d.hdf", mb, k);
        }
        if (stat(path, &st) != 0) {
            break;
        }
    }
    const int64_t t0 = esp_timer_get_time();
    rofiles_hdf_writable(true);  // (a new file: also when the Amiga may not write to its disks)
    // Whole cylinders of 16 heads x 63 sectors (esp32ami's geometry)
    const bool ok = amiga_hd_create(path, (uint32_t)mb * 1048576u / 516096u * 516096u);
    rofiles_hdf_writable(s_hd_write);
    ESP_LOGI(TAG, "new hard disk %s: %s, %lld ms", path, ok ? "made" : "FAILED",
             (long long)((esp_timer_get_time() - t0) / 1000));
    if (!ok) {
        return -1;
    }
    snprintf(s_hd_path[s_hd_count], sizeof(s_hd_path[0]), "%s", path);
    s_hd_names[s_hd_count] = base_name(s_hd_path[s_hd_count]);
    return s_hd_count++;
}

// ---- The Kickstart ----

// Why the last check failed, short enough for the menu's note line (48
// columns); the long message goes to the start screen
static char s_kick_why[64];

// Reads and checks a Kickstart into s_load; on success it becomes the one
// in use (s_kick). The machine's working copy (s_rom) is not touched, so a
// failure changes nothing.
bool port_check_kickstart(const char* path, char* message, size_t len) {
    // Each buffer that is not there yet: one that failed before is tried again
    if (s_kick == NULL) {
        s_kick = heap_caps_aligned_alloc(16, ROM_MAX, MALLOC_CAP_SPIRAM);
    }
    if (s_load == NULL) {
        s_load = heap_caps_aligned_alloc(16, ROM_MAX, MALLOC_CAP_SPIRAM);
    }
    if (s_kick == NULL || s_load == NULL) {
        snprintf(message, len, "No memory for the Kickstart.");
        snprintf(s_kick_why, sizeof(s_kick_why), "No memory for the Kickstart.");
        return false;
    }
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        snprintf(message, len, "Cannot open %s.", base_name(path));
        snprintf(s_kick_why, sizeof(s_kick_why), "Cannot open the Kickstart file.");
        return false;
    }
    size_t n    = fread(s_load, 1, ROM_MAX, f);
    int    more = fgetc(f);
    fclose(f);
    if ((n != 256 * 1024 && n != 512 * 1024) || more != EOF) {
        snprintf(message, len, "%s is not a Kickstart:\nit must be 256 or 512 KB.", base_name(path));
        snprintf(s_kick_why, sizeof(s_kick_why), "Not a Kickstart: not 256 or 512 KB.");
        return false;
    }
    int major = 0, minor = 0;
    if (!amiga_kickstart_version(s_load, (uint32_t)n, &major, &minor)) {
        snprintf(message, len, "%s is not a Kickstart ROM\n(or an encrypted one).", base_name(path));
        snprintf(s_kick_why, sizeof(s_kick_why), "Not a Kickstart ROM (or an encrypted one).");
        return false;
    }
    // The CD32's extended ROM has a Kickstart's header and sum too
    if (n == 512 * 1024 && s_load[4] == 0x00 && s_load[5] == 0xF8 && s_load[6] == 0x00 && s_load[7] == 0x02) {
        snprintf(message, len, "%s is the CD32's extended ROM,\nnot a Kickstart.", base_name(path));
        snprintf(s_kick_why, sizeof(s_kick_why), "The CD32's extended ROM: not a Kickstart.");
        return false;
    }
    // The A4000's 3.1 (40.70) needs a machine this app is not
    if (major == 40 && minor == 70) {
        snprintf(message, len, "Kickstart %d.%d is for an A4000.\n\nThis app is an A500, an A1200 or a CD32.", major,
                 minor);
        snprintf(s_kick_why, sizeof(s_kick_why), "Kickstart %d.%d: an A4000's.", major, minor);
        return false;
    }
    // The A3000's and the A4000's 3.0 and 3.1 have the A1200's numbers
    // (39.106, 40.68): their "A3000 bonus" or "A4000 bonus" module tells them
    // apart (they need a 68030 or 68040 and the hardware of those Amigas)
    for (int b = 0; b < 2; b++) {
        const char* bonus = b ? "A4000 bonus" : "A3000 bonus";
        if (memmem(s_load, n, bonus, strlen(bonus))) {
            snprintf(message, len, "Kickstart %d.%d is for an %.5s.\n\nThis app is an A500, an A1200 or a CD32.", major,
                     minor, bonus);
            snprintf(s_kick_why, sizeof(s_kick_why), "Kickstart %d.%d: an %.5s's.", major, minor, bonus);
            return false;
        }
    }
    memcpy(s_kick, s_load, n);
    s_rom_size = (uint32_t)n;
    s_ks_major = major;
    s_ks_minor = minor;
    return true;
}

// The A1200's own ROMs (3.0 39.106, 3.1 40.68) need its 68EC020 and AGA;
// the A500's (1.x, 2.0x, 3.1 40.63) do not know the A1200's Gayle and AGA.
// Kickstart 3.1.4 and 3.2 (45 and up) have the same numbers for both: the
// one on the card is taken at its word.
static bool a1200_rom(int major, int minor) {
    return (major == 39 && minor == 106) || (major == 40 && minor == 68);
}

// ---- The CD32's extended ROM ----

static char     s_ext_path[112];
static uint8_t* s_ext;      // as dumped
static uint8_t* s_ext_rom;  // the machine's working copy

bool port_is_cd32_ext(const char* path) {
    uint8_t h[8];
    FILE*   f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h) && fseek(f, 0, SEEK_END) == 0 && ftell(f) == 512 * 1024;
    fclose(f);
    return ok && h[0] == 0x11 && h[1] == 0x14 && h[4] == 0x00 && h[5] == 0xF8 && h[6] == 0x00 && h[7] == 0x02;
}

void port_set_cd32_ext(const char* path) {
    snprintf(s_ext_path, sizeof(s_ext_path), "%s", path ? path : "");
}

// The extended ROM into s_ext (once)
static bool load_cd32_ext(void) {
    if (s_ext && s_ext_rom) {
        return true;
    }
    if (!s_ext_path[0]) {
        return false;
    }
    s_ext     = s_ext ? s_ext : heap_caps_aligned_alloc(16, 512 * 1024, MALLOC_CAP_SPIRAM);
    s_ext_rom = s_ext_rom ? s_ext_rom : heap_caps_aligned_alloc(16, 512 * 1024, MALLOC_CAP_SPIRAM);
    FILE* f   = s_ext && s_ext_rom ? fopen(s_ext_path, "rb") : NULL;
    bool  ok  = f && fread(s_ext, 1, 512 * 1024, f) == 512 * 1024;
    if (f) {
        fclose(f);
    }
    if (!ok) {
        ESP_LOGE(TAG, "the CD32's extended ROM: cannot read %s", s_ext_path);
        free(s_ext);
        free(s_ext_rom);
        s_ext = s_ext_rom = NULL;
    }
    return ok;
}

// ---- The CDTV's extended ROM ----

static char          s_cdtv_path[112];
static uint8_t*      s_cdtv_rom;    // as dumped, 256 KB
static volatile bool s_cdtv_on;     // the machine is the CDTV: its drive reads on the emulator's task
static char          s_cd[256];     // (the disc in the drive: below)

bool port_is_cdtv_ext(const char* path) {
    uint8_t h[8];
    FILE*   f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h) && fseek(f, 0, SEEK_END) == 0 && ftell(f) == 256 * 1024;
    fclose(f);
    // (a 256 KB ROM whose start jumps into $F00000-$F3FFFF)
    return ok && h[0] == 0x11 && h[1] == 0x11 && h[2] == 0x4E && h[3] == 0xF9 && h[4] == 0x00 && h[5] == 0xF0;
}

void port_set_cdtv_ext(const char* path) {
    snprintf(s_cdtv_path, sizeof(s_cdtv_path), "%s", path ? path : "");
}

static bool load_cdtv_ext(void) {
    if (s_cdtv_rom) {
        return true;
    }
    if (!s_cdtv_path[0]) {
        return false;
    }
    s_cdtv_rom = heap_caps_malloc(256 * 1024, MALLOC_CAP_SPIRAM);
    FILE* f    = s_cdtv_rom ? fopen(s_cdtv_path, "rb") : NULL;
    bool  ok   = f && fread(s_cdtv_rom, 1, 256 * 1024, f) == 256 * 1024;
    if (f) {
        fclose(f);
    }
    if (!ok) {
        ESP_LOGE(TAG, "the CDTV's extended ROM: cannot read %s", s_cdtv_path);
        free(s_cdtv_rom);
        s_cdtv_rom = NULL;
    }
    return ok;
}

// ---- The CD32's FMV card ----
//
// With its ROM on the card (256 KB; main.c finds it) the CD32 has the card:
// it plays Video CDs and the MPEG clips of CD32 discs. The decoder
// (fmv_service()) runs on core 0, below the presenter. s_fmv_lock: not while
// the card starts or stops.

static char              s_fmv_path[112];
static uint8_t*          s_fmv_rom;
static SemaphoreHandle_t s_fmv_lock;

bool port_is_cd32_fmv(const char* path) {
    uint8_t h[4];
    FILE*   f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    bool ok = fread(h, 1, sizeof(h), f) == sizeof(h) && fseek(f, 0, SEEK_END) == 0 && ftell(f) == 256 * 1024;
    fclose(f);
    // (a Zorro II board with a boot ROM and 1 MB: its type's two nibbles)
    return ok && h[0] == 0xD0 && h[2] == 0x50;
}

void port_set_cd32_fmv(const char* path) {
    snprintf(s_fmv_path, sizeof(s_fmv_path), "%s", path ? path : "");
}

static void fmv_task(void* arg) {
#ifndef AMIGA_RELEASE
    int64_t  log_at = esp_timer_get_time();
    uint32_t n = 0, sum_us = 0, max_us = 0, was[8] = {0};
#endif
    while (!s_quit) {
        xSemaphoreTake(s_fmv_lock, portMAX_DELAY);
#ifndef AMIGA_RELEASE
        const int64_t t0 = esp_timer_get_time();
#endif
        const int done = fmv_service();
        xSemaphoreGive(s_fmv_lock);
#ifndef AMIGA_RELEASE
        // (debug builds) every 5 s with pictures: how long the decoder takes
        const int64_t t1 = esp_timer_get_time();
        if (done == 1) {
            const uint32_t us  = (uint32_t)(t1 - t0);
            n                 += 1;
            sum_us            += us;
            max_us             = us > max_us ? us : max_us;
        }
        if (t1 - log_at >= 5000000) {
            uint32_t c[8];
            fmv_counts(c);
            if (n) {
                ESP_LOGI(TAG,
                         "FMV: %lu pictures decoded in 5 s, %lu us each, longest %lu; shown %lu, late %lu, B skipped %lu, "
                         "dropped %lu, sound dry %lu; in the 5 s: sound decode %lu ms, colours %lu ms",
                         (unsigned long)n, (unsigned long)(sum_us / n), (unsigned long)max_us,
                         (unsigned long)(c[1] - was[1]), (unsigned long)(c[2] - was[2]), (unsigned long)(c[4] - was[4]),
                         (unsigned long)(c[7] - was[7]), (unsigned long)(c[3] - was[3]),
                         (unsigned long)((c[5] - was[5]) / 1000),
                         (unsigned long)((c[6] - was[6]) / 1000));
            }
            memcpy(was, c, sizeof(was));
            log_at = t1;
            n = sum_us = max_us = 0;
        }
#endif
        if (done == 0) {
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    vTaskDelete(NULL);
}

// The sound's frames, as they come: before the pictures and the presenter
// (a frame takes 3 ms to decode and lasts 26)
static volatile bool s_fmv_tasks;

static void fmv_sound_task(void* arg) {
    while (!s_quit) {
        if (s_fmv_tasks) {
            fmv_sound_service();
        }
        vTaskDelay(pdMS_TO_TICKS(4));
    }
    vTaskDelete(NULL);
}

// The card for a CD32 (with its ROM on the card), none for another machine.
static void vcd_arm(void);

// The hooks for the core, NULL for no card.
static const amiga_fmv_t* fmv_card(bool cd32) {
    static bool task;
    if (s_fmv_lock == NULL) {
        s_fmv_lock = xSemaphoreCreateMutex();
    }
    if (s_fmv_lock == NULL) {
        return NULL;
    }
    if (cd32 && s_fmv_path[0] && s_fmv_rom == NULL) {
        s_fmv_rom = heap_caps_malloc(256 * 1024, MALLOC_CAP_SPIRAM);
        FILE* f   = s_fmv_rom ? fopen(s_fmv_path, "rb") : NULL;
        bool  ok  = f && fread(s_fmv_rom, 1, 256 * 1024, f) == 256 * 1024;
        if (f) {
            fclose(f);
        }
        if (!ok) {
            ESP_LOGE(TAG, "the CD32's FMV ROM: cannot read %s", s_fmv_path);
            free(s_fmv_rom);
            s_fmv_rom     = NULL;
            s_fmv_path[0] = 0;
        }
    }
    xSemaphoreTake(s_fmv_lock, portMAX_DELAY);
    bool ok = false;
    if (cd32 && s_fmv_rom) {
        ok = fmv_start(s_fmv_rom);
        if (!ok) {
            ESP_LOGE(TAG, "no memory for the CD32's FMV card");
        }
    } else {
        fmv_off();
    }
    xSemaphoreGive(s_fmv_lock);
    if (ok && !task) {
        // (both or none: without them the emulator's lines decode)
        task = xTaskCreatePinnedToCore(fmv_sound_task, "ami-fmvs", 8192, NULL, 7, NULL, 0) == pdPASS &&
               xTaskCreatePinnedToCore(fmv_task, "ami-fmv", 16384, NULL, 4, NULL, 0) == pdPASS;
        s_fmv_tasks = task;
        fmv_async(task);
    }
    if (ok) {
        ESP_LOGI(TAG, "the CD32 has its FMV card (%s)", s_fmv_path);
    }
    return ok ? fmv_hooks() : NULL;
}

bool port_memory_fits(int memory, char* message, size_t len) {
    // The CD32's Kickstart (40.60) only on the CD32, which needs it and its extended ROM
    const bool cd32_rom = s_ks_major == 40 && s_ks_minor == 60;
    if (port_memory[memory].model == 32 || cd32_rom) {
        if (port_memory[memory].model != 32) {
            snprintf(message, len, "KS 40.60 is the CD32's: choose the CD32.");
            return false;
        }
        if (!cd32_rom) {
            snprintf(message, len, "KS %d.%d is not the CD32's: it needs 40.60.", s_ks_major, s_ks_minor);
            return false;
        }
        if (!s_ext_path[0]) {
            snprintf(message, len, "The CD32 needs its extended ROM too\n(512 KB, a .rom file in " PORT_DIR ").");
            return false;
        }
        return true;
    }
    if (port_memory[memory].model == PORT_MODEL_CDTV) {
        if (a1200_rom(s_ks_major, s_ks_minor)) {
            snprintf(message, len, "KS %d.%d is the A1200's: the CDTV needs an A500's (34.5).", s_ks_major,
                     s_ks_minor);
            return false;
        }
        if (!s_cdtv_path[0]) {
            snprintf(message, len, "The CDTV needs its extended ROM too\n(256 KB, a .rom file in " PORT_DIR ").");
            return false;
        }
        return true;
    }
    const bool a1200 = port_memory[memory].model == 1200;
    if (s_ks_major >= 45 || a1200 == a1200_rom(s_ks_major, s_ks_minor)) {
        return true;
    }
    if (a1200) {
        snprintf(message, len, "KS %d.%d is an A500's: an A1200 needs 39.106 or 40.68.", s_ks_major, s_ks_minor);
    } else {
        snprintf(message, len, "KS %d.%d is the A1200's: choose an A1200.", s_ks_major, s_ks_minor);
    }
    return false;
}

// Another machine in the menu, and the Kickstart in use is not its: the
// first Kickstart on the card that fits it, now in use (-1: none fits)
static int kick_for(int memory) {
    char why[160];
    for (int i = 0; i < s_conf->kick_count; i++) {
        if (i != s_kick_index && port_check_kickstart(s_conf->kicks[i], why, sizeof(why)) &&
            port_memory_fits(memory, why, sizeof(why))) {
            ESP_LOGI(TAG, "restart: %s fits the machine", base_name(s_conf->kicks[i]));
            return i;
        }
    }
    return -1;
}

// ---- Disks: read only, unless "FD writes" is on ----

static bool s_fd_write;  // the Amiga may write to .adf disks (rofiles_adf_writable())

// Port 1: a joystick on the badge's keys (patch 49), or the mouse. The
// menu changes it; the input loop then gives both ports their bits again.
static bool          s_port1_joy;
static volatile bool s_ports_changed;

// With "FD writes" off the image goes in only when the drive reports it
// write protected: the link's guard (rofiles.c) refuses to open an image
// for writing, so esp32ami opens it read-only and protects the disk.
// Anything else is taken out again. With it on, an .adf, .adz or .dms opens
// writable; esp32ami keeps the written tracks in memory, and
// flush_floppies() and an eject write them to the file (a .adz or .dms
// packed again as a whole, patches 52 and 53).
static bool insert_disk(int drive, const char* path) {
    if (!amiga_floppy_insert(drive, path)) {
        ESP_LOGW(TAG, "DF%d: cannot use %s", drive, path);
        return false;
    }
    const bool protect = amiga_floppy_write_protected(drive);
    if (!protect && !s_fd_write) {
        ESP_LOGE(TAG, "DF%d: %s is writable, taken out", drive, path);
        amiga_floppy_eject(drive);
        return false;
    }
    ESP_LOGI(TAG, "DF%d: %s (%s)", drive, path, protect ? "write protected" : "written");
    return true;
}

// ---- .adz and .dms disks: packed again in a task of their own (patches 52, 53) ----
//
// Packing a whole .adz again takes about 1.4 s; in the emulation task the
// Amiga stood still for that long. The flush now gives adz_writer() a copy
// of the image, and the task "ami-adz" (core 0, low priority) packs and
// writes it while the Amiga runs on. Each request from the menu, and
// leaving, first waits for it (adz_wait()), so a disk that goes in again
// is never read from the old file.

typedef struct {
    char     path[256];
    uint8_t* image;  // ami_malloc_big(): freed here
    uint32_t size;
} adz_job_t;

static QueueHandle_t s_adz_queue;
static int           s_adz_busy;  // jobs queued or being written

static void adz_task(void* arg) {
    (void)arg;
    adz_job_t job;
    for (;;) {
        if (xQueueReceive(s_adz_queue, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        const int64_t t0 = esp_timer_get_time();
        const bool    ok = amiga_adz_write(job.path, job.image, job.size);
        free(job.image);
        if (ok) {
            ESP_LOGI(TAG, "%s packed and written, %lld ms", job.path, (long long)((esp_timer_get_time() - t0) / 1000));
        } else {
            ESP_LOGE(TAG, "%s: cannot write it", job.path);
        }
        __atomic_sub_fetch(&s_adz_busy, 1, __ATOMIC_RELEASE);
    }
}

// The core's writer (the emulation task, from amiga_floppy_flush())
static void adz_writer(const char* path, uint8_t* image, uint32_t size) {
    adz_job_t job = {.image = image, .size = size};
    snprintf(job.path, sizeof(job.path), "%s", path);
    __atomic_add_fetch(&s_adz_busy, 1, __ATOMIC_ACQ_REL);
    if (xQueueSend(s_adz_queue, &job, portMAX_DELAY) != pdTRUE) {
        __atomic_sub_fetch(&s_adz_busy, 1, __ATOMIC_RELEASE);
        if (!amiga_adz_write(path, image, size)) {
            ESP_LOGE(TAG, "%s: cannot write it", path);
        }
        free(image);
    }
}

static void adz_start(void) {
    if (s_adz_queue != NULL) {
        return;
    }
    // The stack in internal RAM: this task writes to the card. The ROM's
    // deflater needs more than 6 KB of it (a stack fault on the badge).
    s_adz_queue = xQueueCreate(4, sizeof(adz_job_t));
    if (s_adz_queue == NULL || xTaskCreatePinnedToCore(adz_task, "ami-adz", 16384, NULL, 1, NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "no task for .adz disks: they are written at once");
        return;  // without the writer the flush packs them itself
    }
    amiga_floppy_adz_writer(adz_writer);
}

// Until every .adz given to the task is on the card (at most 10 s)
static void adz_wait(void) {
    for (int i = 0; i < 1000 && __atomic_load_n(&s_adz_busy, __ATOMIC_ACQUIRE) > 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// The written tracks to the card once a disk has had some for 2 s (the
// emulation task, between two frames; as esp32ami's own main.c does). True
// when it wrote.
static bool flush_floppies(int hz) {
    static int dirty_frames;
    if (!amiga_floppy_dirty()) {
        dirty_frames = 0;
        return false;
    }
    if (++dirty_frames < 2 * hz) {
        return false;
    }
    dirty_frames     = 0;
    const int64_t t0 = esp_timer_get_time();
    amiga_floppy_flush();
    ESP_LOGI(TAG, "floppy tracks written to the card, %lld ms", (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

// ---- The machine ----

static void* psram_alloc(size_t n);

// The memory of the translated 68EC020 code given back (jit.c): only on the
// emulation task between two frames, or while none runs
void jit_release(void);
// What a larger arena leaves free in one piece (jit.c)
extern size_t jit_keep;

#ifndef AMIGA_RELEASE
// (debug builds) the translator's counters since the start (jit.c, patch 44)
void jit_counts(unsigned long c[6]);
#endif

#ifndef AMIGA_RELEASE
// (debug builds, a test) the 68EC020 without its translator when the file
// PORT_DIR "/nojit" is on the card: mem.c's switch, read at each start
extern bool amiga_jit;
#endif

// Sets s_cfg up for memory choice `memory` and the Kickstart in s_kick,
// and (again) starts the machine. The disks stay in their drives.
static SemaphoreHandle_t s_cd_lock;  // (the CD's reader: below)
static void              cd_reader_start(void);

static bool start_machine(int memory) {
    const port_memory_t* m = &port_memory[memory];
    // The translated code goes with the old machine: its arena (up to 6 MB)
    // is given back first, for the new one's fast RAM, extended ROM or FMV
    // card. The next one is as large as there is room for then. (Here no
    // frame runs: the emulation task between two, or before it starts)
    jit_release();
    // Fast RAM only when a choice has it: then FAST_MAX_KB once, kept for
    // later restarts. Without it the machine has no fast RAM board.
    if (m->fast_kb && !s_fast) {
        s_fast = psram_alloc(FAST_MAX_KB * 1024);
        if (!s_fast) {
            ESP_LOGE(TAG, "no memory for %lu KB of fast RAM", (unsigned long)FAST_MAX_KB);
            return false;
        }
    }
    // Without that board yet: its room stays free in one piece, with 1 MB
    // more for what is taken after the translator's arena (the disc's
    // buffers), so the menu can still change to a machine that has it
    jit_keep = s_fast ? 0 : (FAST_MAX_KB + 1024) * 1024;
    // The CD32: an A1200 with Akiko and the extended ROM
    const bool cd32 = m->model == 32;
    if (cd32 && !load_cd32_ext()) {
        return false;
    }
    // The CDTV: an A500 with its DMAC, its extended ROM and its disc
    const bool cdtv = m->model == PORT_MODEL_CDTV;
    if (cdtv && !load_cdtv_ext()) {
        return false;
    }
    s_cfg.cdtv = cdtv ? cdtv_hooks(s_cdtv_rom) : NULL;
    if (cdtv && s_cfg.cdtv == NULL) {
        return false;
    }
    if (cdtv) {
        if (s_cd_lock != NULL) {
            xSemaphoreTake(s_cd_lock, portMAX_DELAY);  // (not while the reader reads)
        }
        cdtv_insert(s_cd[0] ? s_cd : NULL);
        if (s_cd_lock != NULL) {
            xSemaphoreGive(s_cd_lock);
        }
        cd_reader_start();  // (the CDTV's sectors read ahead on core 0)
    }
    s_cdtv_on              = cdtv;
    s_cfg.extension        = cd32 ? s_ext : NULL;
    s_cfg.ext_rom          = cd32 ? s_ext_rom : NULL;
    s_cfg.akiko            = cd32 ? akiko_hooks() : NULL;
    s_cfg.fmv              = fmv_card(cd32);
    vcd_arm();
    usb_hid_cd32(cd32);
    s_cfg.model            = m->model == 1200 || cd32 ? AMIGA_A1200 : AMIGA_A500;
    s_cfg.ecs              = m->chip_kb > 512;  // 1 MB of chip RAM needs the ECS Agnus (the A1200: AGA; the CDTV's 8372A)
    s_cfg.chip_size        = m->chip_kb * 1024;
    s_cfg.slow_size        = m->slow_kb * 1024;
    s_cfg.slow             = m->slow_kb ? s_slow : NULL;
    s_cfg.fast_size        = m->fast_kb * 1024;
    s_cfg.fast             = m->fast_kb ? s_fast : NULL;
    s_cfg.kickstart        = s_kick;
    s_cfg.kickstart_size   = s_rom_size;
    s_cfg.rom              = s_rom;
#ifndef AMIGA_RELEASE
    struct stat nojit;
    amiga_jit = stat(PORT_DIR "/nojit", &nojit) != 0;
    if (!amiga_jit) {
        ESP_LOGW(TAG, "test: the 68EC020 without its translator (" PORT_DIR "/nojit)");
    }
#endif
    if (!amiga_init(&s_cfg)) {
        return false;
    }
    s_memory = memory;
    ESP_LOGI(TAG, "Amiga: Kickstart %d.%d, %s", s_ks_major, s_ks_minor, m->name);
    return true;
}

// ---- Save states ----
//
// A file in PORT_STATES for each slot of the disk in DF0: (its name
// without the ending, "no-disk" for none): the port's header, then the
// core's state (amiga_state_save(): the whole machine, the disks by name
// and hash). Saved and loaded by the emulation task between two frames;
// the disk images are only read. Loading starts the Amiga again first
// when the state needs another Kickstart or memory.

#define STATE_MAGIC   "A500STAT"
#define STATE_VERSION 3   // (1: the core's state of version 2 in one piece; 2: no cd; both still loaded)
#define STATE_RAM_ALIGN 4096

typedef struct {
    char     magic[8];
    uint32_t version;
    uint32_t core_len;    // the core's state (all of it, its RAM too)
    uint32_t memory;      // port_memory[]
    char     kick[256];   // the Kickstart's file
    char     df[2][256];  // the disks' files ("": none; the core's state has them too)
    // Version 2: the core's head right after this header, then zeros up to
    // ram_at (a multiple of STATE_RAM_ALIGN), then the RAM (amiga_state_ram()),
    // written from and read into the Amiga's memory: no buffer for it
    uint32_t ram_at;
    // Version 3: the CD32's disc ("": none, or not a CD32)
    char cd[256];
} port_state_t;
#define STATE_HEADER_V1 offsetof(port_state_t, ram_at)
#define STATE_HEADER_V2 offsetof(port_state_t, cd)

static uint8_t* s_state;  // the file's bytes (PSRAM, kept)
static char     s_cd[256]; // the CD32's disc in the drive ("": none)
static int      s_cd_index = -1;  // its index in the card's CD images, -1: none

// A Video CD in the drive with the FMV card on: its player shows a black
// screen until the pad's play button. A notice says so every 30 seconds
// until the card decodes a picture.
#define VCD_HINT_FRAMES 1500
static volatile bool     s_vcd;
static volatile uint32_t s_vcd_from;    // the frame of the last notice (or of the disc)
static uint32_t          s_vcd_pictures;  // the card's pictures decoded then

static void vcd_arm(void) {
    uint32_t c[8] = {0};
    const bool on = s_cfg.fmv != NULL && s_cd_index >= 0 && cd_tracks() > 0 && cd_track(1)->mode2;
    if (on) {
        fmv_counts(c);
    }
    s_vcd_pictures = c[0];
    s_vcd_from     = s_frames;
    s_vcd          = on;
}

static void notice(const char* format, ...) __attribute__((format(printf, 1, 2)));

static void vcd_hint(void) {
    if (!s_vcd || s_frames - s_vcd_from < VCD_HINT_FRAMES) {
        return;
    }
    uint32_t c[8];
    fmv_counts(c);
    if (c[0] != s_vcd_pictures) {
        s_vcd = false;  // a picture played: the player is known
        return;
    }
    s_vcd_from = s_frames;
    notice("Video CD: press play (Return)");
}
static size_t   s_state_cap;

// Aligned to PSRAM's cache line (128 bytes: the P4's L2 line is 64 or
// 128): the SD card's DMA then reads and writes
// the file's whole sectors straight from and to it, many in one command.
// Unaligned, the SD driver copies each 512-byte sector through its own
// small buffer, one command a sector: seconds for a state.
static bool state_buffer(size_t n) {
    if (n <= s_state_cap) {
        return true;
    }
    const size_t align = 128;
    n                  = (n + align - 1) / align * align;
    heap_caps_free(s_state);
    s_state     = heap_caps_aligned_alloc(align, n, MALLOC_CAP_SPIRAM);
    if (s_state == NULL) {
        // The translated code's arena may hold the room (between two frames)
        jit_release();
        s_state = heap_caps_aligned_alloc(align, n, MALLOC_CAP_SPIRAM);
    }
    s_state_cap = s_state ? n : 0;
    return s_state != NULL;
}

// The whole of buf to or from a file, with read() and write(): no stdio
// buffer between, so FATFS gets the whole length at once
static bool file_io(int fd, uint8_t* buf, size_t n, bool out) {
    while (n > 0) {
        const ssize_t r = out ? write(fd, buf, n) : read(fd, buf, n);
        if (r <= 0) {
            return false;
        }
        buf += r;
        n -= (size_t)r;
    }
    return true;
}

// The file of slot `slot` for the disk now in DF0 (the CD32: its CD):
static void state_path(int slot, char* path, size_t len) {
    char        name[64];
    const char* disk = s_df[0] >= 0 ? disk_name(s_df[0]) : "no-disk";
    if (port_model_cd(port_memory[s_memory].model)) {
        disk = s_cd[0] ? base_name(s_cd) : "no-cd";
    }
    snprintf(name, sizeof(name), "%.63s", disk);
    char* dot = strrchr(name, '.');
    if (dot != NULL && dot != name) {
        *dot = '\0';
    }
    snprintf(path, len, PORT_STATES "/%s-%d.ast", name, slot + 1);
}

static int disk_index(const char* path) {
    for (int i = 0; path != NULL && i < s_conf->disk_count; i++) {
        if (strcmp(s_conf->disks[i], path) == 0) {
            return i;
        }
    }
    return -1;
}

static bool save_state(int slot, char* why, size_t len) {
    const int64_t t0   = esp_timer_get_time();
    const size_t  core = amiga_state_size();
    if (core == 0) {
        snprintf(why, len, "This Amiga cannot be saved.");
        return false;
    }
    if (!state_buffer(sizeof(port_state_t) + core + STATE_RAM_ALIGN)) {
        snprintf(why, len, "No memory for the state.");
        return false;
    }
    port_state_t h;
    memset(&h, 0, sizeof(h));
    memcpy(h.magic, STATE_MAGIC, sizeof(h.magic));
    h.version = STATE_VERSION;
    h.memory  = (uint32_t)s_memory;
    snprintf(h.kick, sizeof(h.kick), "%s", s_conf->kicks[s_kick_index]);
    for (int d = 0; d < 2; d++) {
        snprintf(h.df[d], sizeof(h.df[d]), "%s", amiga_floppy_path(d) ? amiga_floppy_path(d) : "");
    }
    if (port_model_cd(port_memory[s_memory].model)) {
        snprintf(h.cd, sizeof(h.cd), "%s", s_cd);
    }
    const size_t head = amiga_state_save(s_state + sizeof(h), s_state_cap - sizeof(h) - STATE_RAM_ALIGN);
    if (head == 0) {
        snprintf(why, len, "The Amiga could not be saved.");
        return false;
    }
    amiga_state_ram_t ram[3];
    const int         parts = amiga_state_ram(ram);
    size_t            ram_n = 0;
    for (int i = 0; i < parts; i++) {
        ram_n += ram[i].len;
    }
    h.ram_at   = (uint32_t)((sizeof(h) + head + STATE_RAM_ALIGN - 1) / STATE_RAM_ALIGN * STATE_RAM_ALIGN);
    h.core_len = (uint32_t)(head + ram_n);
    memcpy(s_state, &h, sizeof(h));
    memset(s_state + sizeof(h) + head, 0, h.ram_at - sizeof(h) - head);
    const int64_t t1 = esp_timer_get_time();
    // A new file first, then in the old one's place: a failed write keeps the old state
    char path[160], part[168];
    state_path(slot, path, sizeof(path));
    snprintf(part, sizeof(part), "%s.new", path);
    mkdir(PORT_OWN, 0777);
    mkdir(PORT_STATES, 0777);
    const int fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool      ok = fd >= 0 && file_io(fd, s_state, h.ram_at, true);
    for (int i = 0; ok && i < parts; i++) {
        ok = file_io(fd, ram[i].p, ram[i].len, true);
    }
    if (fd >= 0 && close(fd) != 0) {
        ok = false;
    }
    if (ok) {
        remove(path);
        ok = rename(part, path) == 0;
    }
    if (!ok) {
        remove(part);
        snprintf(why, len, "Cannot write the SD card.");
        return false;
    }
    ESP_LOGI(TAG, "state saved: %s, %u bytes (head %u; state %lu ms, file %lu ms)", path,
             (unsigned)(h.ram_at + ram_n), (unsigned)head, (unsigned long)((t1 - t0) / 1000),
             (unsigned long)((esp_timer_get_time() - t1) / 1000));
    return true;
}

// The RAM of a state, from its file after the head (amiga_state_load())
static bool read_ram(void* p, size_t n, void* ctx) {
    return file_io(*(int*)ctx, p, n, false);
}

static bool load_state(int slot, char* why, size_t len) {
    const int64_t t0 = esp_timer_get_time();
    char          path[160];
    state_path(slot, path, sizeof(path));
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size < (off_t)sizeof(port_state_t)) {
        snprintf(why, len, "Slot %d is empty.", slot + 1);
        return false;
    }
    const size_t n = (size_t)st.st_size;
    // The header, then all before the RAM (version 1: the whole file)
    port_state_t h;
    memset(&h, 0, sizeof(h));
    const int fd = open(path, O_RDONLY);
    bool      ok = fd >= 0 && file_io(fd, (uint8_t*)&h, STATE_HEADER_V1, false) &&
              memcmp(h.magic, STATE_MAGIC, sizeof(h.magic)) == 0;
    size_t at   = STATE_HEADER_V1;  // the core's state in the file
    size_t head = 0;                // what goes into the buffer
    if (ok && h.version == 1) {
        ok   = h.core_len == n - at;
        head = n;
    } else if (ok && (h.version == 2 || h.version == STATE_VERSION)) {
        const size_t hl = h.version == 2 ? STATE_HEADER_V2 : sizeof(h);
        ok   = file_io(fd, (uint8_t*)&h + at, hl - at, false) && h.ram_at >= hl && h.ram_at <= n &&
             h.core_len >= n - h.ram_at;
        at   = hl;
        head = h.ram_at;
    } else {
        ok = false;
    }
    if (ok && !state_buffer(head)) {
        close(fd);
        snprintf(why, len, "No memory for the state.");
        return false;
    }
    ok = ok && lseek(fd, 0, SEEK_SET) == 0 && file_io(fd, s_state, head, false);
    if (fd >= 0) {
        close(fd);
    }
    // (version 2: the core's head and its length; the RAM is read later)
    const uint8_t* core     = s_state + at;
    size_t         core_len = h.version == 1 ? h.core_len : 0;
    if (ok && h.version >= 2) {
        core_len = amiga_state_head(core, head - at, h.core_len);
        ok       = core_len > 0 && core_len <= head - at && h.core_len - core_len == n - h.ram_at;
    }
    amiga_state_machine_t m;
    if (!ok || !amiga_state_machine(core, core_len, &m)) {
        snprintf(why, len, "Slot %d: not a state of this version.", slot + 1);
        return false;
    }
    // (a version that is still read, an older layout: before the machine is
    // set up for it, so the Amiga runs on)
    if (amiga_state_older(core, core_len)) {
        snprintf(why, len, "Slot %d: a state of an older version.", slot + 1);
        return false;
    }
    // The machine it needs, and its disks, before anything changes (the
    // CD32: the A1200 with the extended ROM)
    int memory = port_memory_find(m.ext ? 32 : m.model == AMIGA_A1200 ? 1200 : 500, (int)(m.chip_size / 1024),
                                  (int)(m.slow_size / 1024), (int)(m.fast_size / 1024));
    // (the CDTV has the memory of an A500 with 1 MB chip: the choice the
    // state was saved with says which, when it has the same memory)
    if (memory >= 0 && h.memory < PORT_MEMORY_COUNT && port_memory[h.memory].model == PORT_MODEL_CDTV &&
        port_memory[h.memory].chip_kb == port_memory[memory].chip_kb &&
        port_memory[h.memory].slow_kb == port_memory[memory].slow_kb &&
        port_memory[h.memory].fast_kb == port_memory[memory].fast_kb && !m.ext && m.model != AMIGA_A1200) {
        memory = (int)h.memory;
    }
    int       kick   = -1;
    for (int i = 0; i < s_conf->kick_count; i++) {
        if (strcmp(s_conf->kicks[i], h.kick) == 0) {
            kick = i;
        }
    }
    if (memory < 0 || kick < 0) {
        snprintf(why, len, "Its Kickstart %u.%u is not on the card.", m.kick_major, m.kick_minor);
        return false;
    }
    for (int d = 0; d < 2; d++) {
        struct stat ds;
        h.df[d][sizeof(h.df[d]) - 1] = '\0';
        if (h.df[d][0] && stat(h.df[d], &ds) != 0) {
            snprintf(why, len, "DF%d: %.24s is not on the card.", d, base_name(h.df[d]));
            return false;
        }
    }
    // The CD32's or the CDTV's disc: the one in its drive now (this run's)
    h.cd[sizeof(h.cd) - 1] = '\0';
    if ((m.ext || port_memory[memory].model == PORT_MODEL_CDTV) && strcmp(h.cd, s_cd) != 0) {
        snprintf(why, len, "It needs the CD %.36s.", h.cd[0] ? base_name(h.cd) : "(none)");
        return false;
    }
    if (kick != s_kick_index || memory != s_memory) {
        char msg[160];
        if (kick != s_kick_index && !port_check_kickstart(s_conf->kicks[kick], msg, sizeof(msg))) {
            snprintf(why, len, "%s", s_kick_why);
            return false;
        }
        if (!start_machine(memory)) {
            snprintf(why, len, "The Amiga could not be set up.");
            return false;
        }
        s_kick_index = kick;
    }
    char core_why[96];
    snprintf(core_why, sizeof(core_why), "Cannot read the SD card.");
    // (version 2: the RAM from the file, straight into the Amiga's memory)
    int rfd = h.version == 1 ? -1 : open(path, O_RDONLY);
    ok      = (h.version == 1 || (rfd >= 0 && lseek(rfd, (off_t)h.ram_at, SEEK_SET) == (off_t)h.ram_at)) &&
         amiga_state_load(core, core_len, h.core_len, read_ram, &rfd, core_why, sizeof(core_why));
    if (rfd >= 0) {
        close(rfd);
    }
    if (!ok) {
        snprintf(why, len, "%.56s", core_why);
        return false;
    }
    for (int d = 0; d < 2; d++) {
        s_df[d] = disk_index(amiga_floppy_path(d));
    }
    ESP_LOGI(TAG, "state loaded: %s, %u bytes, %lu ms", path, (unsigned)n,
             (unsigned long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

// ---- The CD32's disc ----

// The CD's reader (akiko_service()) on core 0: what the drive will want,
// ahead, so the SD card's time is not the emulator's. s_cd_lock: not while
// the disc changes.
static void cd_task(void* arg) {
    while (!s_quit) {
        xSemaphoreTake(s_cd_lock, portMAX_DELAY);
        const int read = s_cdtv_on ? cdtv_service() : akiko_service();
        xSemaphoreGive(s_cd_lock);
        if (read == 0) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    vTaskDelete(NULL);
}

// Once, with the first disc: without the task the emulator's lines read
static void cd_reader_start(void) {
    static bool started;
    if (started) {
        return;
    }
    started   = true;
    s_cd_lock = xSemaphoreCreateMutex();
    if (s_cd_lock == NULL) {
        return;
    }
    akiko_async(true);
    cdtv_async(true);
    if (xTaskCreatePinnedToCore(cd_task, "ami-cd", 4096, NULL, 6, NULL, 0) != pdPASS) {
        akiko_async(false);
        cdtv_async(false);
    }
}

// Disc `index` of the card's CD images into the CD32's drive (-1: none),
// while it runs (akiko_change())
static bool change_cd(int index) {
    const char* path = index >= 0 && index < s_conf->cd_count ? s_conf->cds[index] : NULL;
    if (path != NULL) {
        cd_reader_start();
    }
    if (s_cd_lock != NULL) {
        xSemaphoreTake(s_cd_lock, portMAX_DELAY);
    }
    const bool ok = s_cdtv_on ? cdtv_change(path) : akiko_change(path);
    if (s_cd_lock != NULL) {
        xSemaphoreGive(s_cd_lock);
    }
    s_cd_index = ok && path != NULL ? index : -1;
    snprintf(s_cd, sizeof(s_cd), "%s", s_cd_index >= 0 ? path : "");
    vcd_arm();
    if (s_cd_index >= 0) {
        ESP_LOGI(TAG, "CD: %s", path);
    } else if (path != NULL) {
        ESP_LOGW(TAG, "CD: cannot use %s", path);
    } else {
        ESP_LOGI(TAG, "CD: none");
    }
    return ok;
}

// What the keys and the menu asked (emulation task, between two frames).
// True when it did something.
static bool serve(void) {
    const int req = __atomic_load_n(&s_req, __ATOMIC_ACQUIRE);
    if (req == REQ_NONE) {
        return false;
    }
    // What the Amiga wrote to the card first, an .adz too: a request may put
    // the same disk in again, or read it (a state's load)
    amiga_floppy_flush();
    adz_wait();
    bool ok = true;
    switch (req) {
        case REQ_INSERT:
            // insert_disk() takes the old disk out first (amiga_floppy_insert)
            ok = insert_disk(s_req_drive, s_conf->disks[s_req_index]);
            break;
        case REQ_EJECT:
            amiga_floppy_eject(s_req_drive);
            ESP_LOGI(TAG, "DF%d: empty", s_req_drive);
            break;
        case REQ_RESET:
            amiga_reset();
            break;
        case REQ_CD:
            ok = change_cd(s_req_index);
            break;
        case REQ_RESTART: {
            // The menu shows the short reason (s_kick_why); the long one goes to the log
            const char* path = s_conf->kicks[s_req_kick];
            char        why[160];
            ok = s_req_kick == s_kick_index || port_check_kickstart(path, why, sizeof(why));
            if (!ok) {
                ESP_LOGW(TAG, "restart: %s", why);
                snprintf(s_req_message, sizeof(s_req_message), "%s", s_kick_why);
            } else if (!port_memory_fits(s_req_memory, why, sizeof(why)) &&
                       (s_req_kick != s_kick_index || (s_req_kick = kick_for(s_req_memory)) < 0)) {
                // The Kickstart is not this machine's (and for another
                // machine with the same Kickstart, no other one on the card
                // is): the one before back (port_check_kickstart() has put
                // the new one in its place)
                ESP_LOGW(TAG, "restart: %s", why);
                snprintf(s_req_message, sizeof(s_req_message), "%.63s", why);
                char old[160];
                port_check_kickstart(s_conf->kicks[s_kick_index], old, sizeof(old));
                s_req_kick = s_kick_index;
                ok = false;
            } else {
                ok = start_machine(s_req_memory);
                if (!ok) {
                    snprintf(s_req_message, sizeof(s_req_message), "The Amiga could not be set up.");
                    // (the Kickstart before back, as above)
                    char old[160];
                    port_check_kickstart(s_conf->kicks[s_kick_index], old, sizeof(old));
                }
            }
            if (ok) {
                s_kick_index = s_req_kick;
            }
            break;
        }
        case REQ_HD:
            // Hard disk s_req_index (-1: none); s_req_kick 1: and the Amiga
            // starts again (else only opened again, writable or not)
            ok = insert_hd(s_req_index);
            if (!ok) {
                snprintf(s_req_message, sizeof(s_req_message), "Cannot use %.36s", hd_name(s_req_index));
                insert_hd(s_hd);  // the one before
            } else if (s_req_kick && !start_machine(s_memory)) {
                snprintf(s_req_message, sizeof(s_req_message), "The Amiga could not be set up.");
                ok = false;
            }
            break;
        case REQ_FD_WRITE:
            // What was written to the card first (while the guard still lets
            // it), then the disks in again: writable or protected as asked
            amiga_floppy_flush();
            s_fd_write = s_req_index != 0;
            rofiles_adf_writable(s_fd_write);
            for (int d = 0; d < 2; d++) {
                if (s_df[d] >= 0 && !insert_disk(d, s_conf->disks[s_df[d]])) {
                    s_df[d] = -1;
                    ok      = false;
                }
            }
            if (!ok) {
                snprintf(s_req_message, sizeof(s_req_message), "A disk could not go in again.");
            }
            break;
        case REQ_SAVE:
            ok = save_state(s_req_index, s_req_message, sizeof(s_req_message));
            break;
        case REQ_LOAD:
            ok = load_state(s_req_index, s_req_message, sizeof(s_req_message));
            break;
        default:
            break;
    }
    __atomic_store_n(&s_answer, ok ? ANSWER_OK : ANSWER_FAILED, __ATOMIC_RELEASE);
    __atomic_store_n(&s_req, REQ_NONE, __ATOMIC_RELEASE);
    return true;
}

// ---- The emulation task (core 1) ----

static void emu_task(void* arg) {
    (void)arg;
    const int      hz       = amiga_screen_hz() > 0 ? amiga_screen_hz() : 50;
    const int      a_frame  = AMIGA_AUDIO_HZ / hz;
    const uint32_t period   = 1000000 / hz;  // a frame of real time, us
    int64_t        next     = esp_timer_get_time();
    uint32_t       taken    = speaker_taken();
    int64_t        taken_at = next;
    draw_auto_t    autodraw;  // the draw rate auto (drawrate.h)
    draw_auto_init(&autodraw, period);
    int            unbuilt  = 0;  // frames since the last with a picture
#ifndef AMIGA_RELEASE
    prof_start();
#endif

    while (!s_quit) {
        if (serve() || flush_floppies(hz)) {
            next = esp_timer_get_time();  // that took a while: no catching up
        }
        if (s_pause) {
            // The menu: stand still between two frames until it closes,
            // and do what it asks meanwhile. What was written to a floppy
            // goes to the card first: the badge may be switched off now.
            amiga_floppy_flush();
            s_paused = true;
#ifndef AMIGA_RELEASE
            prof_pause(true);
#endif
            while (s_pause && !s_quit) {
                serve();
                crashlog_progress();  // the stall watch: standing still on purpose
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            s_paused = false;
#ifndef AMIGA_RELEASE
            prof_pause(false);
#endif
            next     = esp_timer_get_time();
            taken    = speaker_taken();
            taken_at = next;
            draw_auto_restart(&autodraw);  // the time it stood still does not count
            continue;
        }
        // A picture only in the frames the presenter shows: every s_draw_now-th
        // (the others skip the planes' words and the line records, patch 45)
        const bool build = unbuilt + 1 >= s_draw_now;
        amiga_build_picture(build);
        const int64_t t0 = esp_timer_get_time();
        amiga_run_frame();
        unbuilt = build ? 0 : unbuilt + 1;
        const int64_t  t1      = esp_timer_get_time();
        const uint32_t us      = (uint32_t)(t1 - t0);
        const uint32_t pending = (uint32_t)amiga_audio_pending();
        const bool     by_ring = s_sound && !s_timer_pacing;
        // Behind real time: less than a frame of sound left (with no sound:
        // the frame took longer than a frame of real time)
        const bool     late    = by_ring ? pending < (uint32_t)a_frame : us > period;
        const int      draw    = s_draw;
        int            div     = draw;
        bool           chosen  = false;  // auto changed the rate (drawchg=)
        if (draw == DRAW_AUTO) {
            const int before = autodraw.div;
            div              = draw_auto_frame(&autodraw, us, late);
            chosen           = div != before;
        } else {
            draw_auto_init(&autodraw, period);  // auto starts at every frame
        }
        portENTER_CRITICAL(&s_mux);
        s_cnt.frames++;
        s_cnt.emu_us += us;
        if (us > s_cnt.frame_max_us) {
            s_cnt.frame_max_us = us;
        }
        if (by_ring) {
            if (late) {
                s_cnt.under++;
            }
            if (pending < s_cnt.sndbuf_min) {
                s_cnt.sndbuf_min = pending;
            }
        }
        s_cnt.draw_changes += chosen ? 1 : 0;
        s_draw_now = div;
        s_auto_now = autodraw.div;
        s_frames = s_cnt.frames;
        s_built += build ? 1 : 0;
        portEXIT_CRITICAL(&s_mux);
        xTaskNotifyGive(s_pres_task);
        crashlog_progress();

        if (s_sound) {
            // The speaker's I2S clock sets the pace: stay two frames ahead of it.
            // When the codec takes nothing for SOUND_STALL_US (measured with
            // esp_timer, not in ticks), the timer takes over until it moves again.
            for (;;) {
                const int64_t  now   = esp_timer_get_time();
                const uint32_t t_now = speaker_taken();
                if (t_now != taken) {
                    taken    = t_now;
                    taken_at = now;
                }
                s_timer_pacing = now - taken_at > SOUND_STALL_US;
                if (s_timer_pacing || s_quit || s_pause || amiga_audio_pending() <= SOUND_AHEAD) {
                    break;
                }
                vTaskDelay(1);
            }
            if (!s_timer_pacing) {
                next = esp_timer_get_time();
                continue;
            }
        }
        next += 1000000 / hz;
        const int64_t now = esp_timer_get_time();
        if (next > now) {
            vTaskDelay(pdMS_TO_TICKS((next - now) / 1000));
        } else if (now - next > 100000) {
            next = now;  // too far behind: no catching up
        }
    }
    s_emu_done = true;
    vTaskDelete(NULL);
}

// ---- The presenter (core 0) ----

static void pres_task(void* arg) {
    (void)arg;
    uint32_t last_sig = 0, last_frame = 0, drawn_built = 0;
    while (!s_quit) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
        if (s_hold) {
            // The menu has the panel
            s_held   = true;
            last_sig = 0;
            continue;
        }
        s_held                = false;
        const uint32_t frame  = s_frames;
        const bool     redraw = s_redraw;
        if (frame == last_frame && !redraw) {
            continue;
        }
        last_frame = frame;
        // Each new picture (the emulation makes one every s_draw_now-th frame)
        const uint32_t built = s_built;
        if (built == drawn_built && !redraw) {
            continue;
        }
        drawn_built        = built;
        // (the FMV card's picture is part of it: fmv_picture() is 0 without one)
        const bool     fmv = fmv_shows();
        const uint32_t sig = amiga_screen_signature() ^ (fmv_picture() * 0x9E3779B1u);
        if (sig == last_sig && !redraw) {
            portENTER_CRITICAL(&s_mux);
            s_cnt.same++;
            portEXIT_CRITICAL(&s_mux);
            continue;
        }
        s_redraw                 = false;
        const view_t       view  = s_view;
        const bool         box   = s_box_shown;
        // Under a video that covers the view (every line the card's): its
        // rows as the decoder made them, for the PPA to make the colours
        // of (lores wide: the card's picture is 352)
        const view_info_t* vi    = view_info(view);
        const bool         video = fmv && !box && vi->lores_ok && vi->repeat == 1 &&
                                   fmv_covers(vi->y0, vi->ystep, vi->lines);
        const bool         lores = video || (!box && vi->lores_ok && amiga_screen_lores());
        view_layout_t      layout;
        view_layout(view, lores, &layout);

        const int64_t t0 = esp_timer_get_time();
        if (video) {
            fmv_rows_yuv(vi->y0, vi->ystep, vi->lines, vi->x0 / 2, vi->w / 2, (uint8_t*)s_src);
        } else {
            view_render(view, lores, amiga_screen_width(),
                        fmv ? (lores ? fmv_line_lores : fmv_line)
                            : (lores ? amiga_render_line_rgb565_lores : amiga_render_line_rgb565),
                        s_src, s_tmp);
        }
        if (box && xSemaphoreTake(s_box_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
            overlay_put(s_box, s_src, layout.src_w, layout.src_h, 8, 4);
            xSemaphoreGive(s_box_lock);
        }
        const int64_t t1 = esp_timer_get_time();
        panel_times_t times;
        esp_err_t     res = video ? panel_present_yuv((const uint8_t*)s_src, &layout, &times)
                                  : panel_present(s_src, &layout, &times);
#if !defined(AMIGA_RELEASE) || defined(AMIGA_TEST_STATE)
        s_shown_w = video ? 0 : layout.src_w;
        s_shown_h = video ? 0 : layout.src_h;
#endif
        portENTER_CRITICAL(&s_mux);
        s_cnt.render_us += (uint64_t)(t1 - t0);
        if (res == ESP_OK) {
            s_cnt.pics++;
            s_cnt.pics_lores += lores ? 1 : 0;
            s_cnt.ppa_us += (uint64_t)times.ppa_us;
            s_cnt.blit_us += (uint64_t)times.blit_us;
            s_cnt.flipwait_us += (uint64_t)times.flipwait_us;
        } else {
            s_cnt.failed++;
        }
        portEXIT_CRITICAL(&s_mux);
        if (res != ESP_OK) {
            // A refused picture: sleep, so the keyboard's task and the power
            // button still get the core
            last_sig = 0;
            vTaskDelay(PICFAIL_SLEEP);
            continue;
        }
        last_sig = sig;
        // One tick for the lower tasks on core 0 on every picture
        vTaskDelay(1);
    }
    // The emulation task notifies this one after each frame, also after the
    // last: end only when it has ended. Else it writes into this task's
    // freed control block, and the heap's check stops the app in the idle
    // task, before leave() has written the disks' last tracks.
    while (!s_emu_done) {
        vTaskDelay(1);
    }
    s_pres_done = true;
    vTaskDelete(NULL);
}

// ---- The text box ----

static bool    s_stats_on;
static char    s_notice[OVERLAY_COLS + 1];
static int64_t s_notice_until;
static char    s_rows[OVERLAY_ROWS][OVERLAY_COLS + 1];
static int     s_row_count;

static void box_update(void) {
    const char* lines[OVERLAY_ROWS];
    int         n = 0;
    if (s_notice[0]) {
        lines[n++] = s_notice;
    }
    for (int i = 0; s_stats_on && i < s_row_count && n < OVERLAY_ROWS; i++) {
        lines[n++] = s_rows[i];
    }
    xSemaphoreTake(s_box_lock, portMAX_DELAY);
    overlay_draw(s_box, lines, n);
    xSemaphoreGive(s_box_lock);
    s_box_shown = n > 0;
    s_redraw    = true;
}

static void notice(const char* format, ...) __attribute__((format(printf, 1, 2)));
static void notice(const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(s_notice, sizeof(s_notice), format, args);
    va_end(args);
    ESP_LOGI(TAG, "notice: %s", s_notice);
    s_notice_until = esp_timer_get_time() + NOTICE_US;
    box_update();
}

// ---- The measurement ----

static stats_counters_t s_line_from, s_rows_from;
static int64_t          s_next_line, s_next_rows;

static void snapshot(stats_counters_t* c) {
    portENTER_CRITICAL(&s_mux);
    *c = s_cnt;
    portEXIT_CRITICAL(&s_mux);
    c->snd_short = speaker_short();  // the speaker's own count (short= in the line)
    c->t_us      = esp_timer_get_time();
    if (c->sndbuf_min == UINT32_MAX) {
        c->sndbuf_min = 0;  // no frame paced by the sound in the period
    }
}

static void reset_period(void) {
    portENTER_CRITICAL(&s_mux);
    s_cnt.frame_max_us = 0;
    s_cnt.sndbuf_min   = UINT32_MAX;
    portEXIT_CRITICAL(&s_mux);
}

// A new period for the line and the rows from now (after the menu: the
// time the Amiga stood still is not measured)
static void restart_periods(void) {
    reset_period();
    snapshot(&s_line_from);
    s_rows_from = s_line_from;
    s_next_line = s_line_from.t_us + LINE_US;
    s_next_rows = s_line_from.t_us + ROWS_US;
}

static int stack_left(TaskHandle_t t) {
    return t ? (int)uxTaskGetStackHighWaterMark(t) : -1;
}

static void state(stats_state_t* s) {
    memset(s, 0, sizeof(*s));
    s->hz           = amiga_screen_hz();
    s->draw         = s_draw_now;
    s->draw_auto    = s_draw == DRAW_AUTO;
    s->view         = view_info(s_view)->name;
    s->timer_pacing = !s_sound || s_timer_pacing;
    s->int_free     = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    // Not heap_caps_get_largest_free_block() (or _get_info()): those walk
    // every block of the heap with interrupts off, and the panel's refresh
    // interrupt then comes late (Fallout: 15 to 27 ms, blue blinks). The
    // free size and the minimum are kept counts.
    s->int_min      = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    s->psram_free   = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s->stk_emu      = s_emu_done ? -1 : stack_left(s_emu_task);
    s->stk_pres     = s_pres_done ? -1 : stack_left(s_pres_task);
    s->stk_snd      = speaker_stack_left();
    s->stk_keys     = stack_left(xTaskGetCurrentTaskHandle());
    s->stk_usb      = stack_left(xTaskGetHandle("usb_events"));
    s->stk_hid      = stack_left(xTaskGetHandle("hid_events"));
    s->stk_log      = stack_left(xTaskGetHandle("ami-log"));
    s->stk_watch    = stack_left(xTaskGetHandle("ami-watch"));
    s->stk_adz      = stack_left(xTaskGetHandle("ami-adz"));
    amiga_status_t st;
    amiga_get_status(&st);
    s->pc     = st.pc;
    s->halted = st.halted;
    amiga_floppy_status_t fl;
    amiga_floppy_status(&fl);
    s->df0_reads = fl.reads[0];
}

// The run's header line, written before its first line of figures, and
// again after a restart or a disk change (make_header())
static char s_header[400];
static bool s_header_written;

static void make_header(void) {
    snprintf(s_header, sizeof(s_header),
             "# amiga500 " APP_VERSION " %s kick=%s ks=%d.%d chip=%lu slow=%lu fast=%lu ecs=%d df0=%s df1=%s hd=%s%s "
             "sound=%d hz=%d",
             s_conf->build, base_name(s_conf->kicks[s_kick_index]), s_ks_major, s_ks_minor,
             (unsigned long)port_memory[s_memory].chip_kb, (unsigned long)port_memory[s_memory].slow_kb,
             (unsigned long)port_memory[s_memory].fast_kb, s_cfg.ecs,
             s_df[0] >= 0 ? disk_name(s_df[0]) : "-", s_df[1] >= 0 ? disk_name(s_df[1]) : "-",
             s_hd >= 0 ? hd_name(s_hd) : "-", s_hd >= 0 && !s_hd_write ? "(ro)" : "", s_sound, amiga_screen_hz());
    s_header_written = false;
    ESP_LOGI(TAG, "%s", s_header);
}

// The figures' file stays open: opening it in append mode walks its
// clusters to the end (13 ms for 130 KB on the badge, more as it grows),
// and each open and close also writes its folder entry. fflush() and
// fsync() after each line keep the line on the card if the app crashes.
static FILE* s_figures;

// Opened at the start in the debug build, before the Amiga runs: the
// first open of a file that has grown (145 KB) took 343 ms on the badge
static void open_figures(void) {
    if (s_figures == NULL) {
        s_figures = fopen(PORT_FIGURES, "a");
    }
}

static void append_figures(const char* line) {
    open_figures();
    if (s_figures == NULL) {
        return;
    }
    if (!s_header_written) {
        s_header_written = true;
        fputs(s_header, s_figures);
        fputc('\n', s_figures);
    }
    fputs(line, s_figures);
    fputc('\n', s_figures);
    if (fflush(s_figures) != 0 || fsync(fileno(s_figures)) != 0) {
        // (a card error: open it again next time)
        fclose(s_figures);
        s_figures = NULL;
    }
}

static void close_figures(void) {
    if (s_figures != NULL) {
        fclose(s_figures);
        s_figures = NULL;
    }
}

// The figures on screen, on or off: the figures since the last line at
// once, then each second's
static void set_figures(bool on) {
    s_stats_on = on;
    stats_counters_t now_cnt;
    stats_state_t    st;
    snapshot(&now_cnt);
    state(&st);
    s_row_count = stats_rows(s_rows, &s_line_from, &now_cnt, &st);
    s_rows_from = now_cnt;
    s_next_rows = now_cnt.t_us + ROWS_US;
    box_update();
}

// The figures' line every LINE_US: always in the debug build, in the
// release build only while the figures are on screen
static void measure(int64_t now) {
    if (s_stats_on && now >= s_next_rows) {
        stats_counters_t now_cnt;
        stats_state_t    st;
        snapshot(&now_cnt);
        state(&st);
        s_row_count = stats_rows(s_rows, &s_rows_from, &now_cnt, &st);
        s_rows_from = now_cnt;
        s_next_rows = now + ROWS_US;
        box_update();
    }
    if (now >= s_next_line) {
        stats_counters_t now_cnt;
        stats_state_t    st;
        char             line[640];
        snapshot(&now_cnt);
        state(&st);
        stats_line(line, sizeof(line), &s_line_from, &now_cnt, &st);
#ifdef AMIGA_RELEASE
        if (s_stats_on) {
            append_figures(line);
        }
#else
        // The 68EC020's translator in this period: translations, flushes,
        // drops, blocks run, kills, links
        if (port_memory[s_memory].model != 500 && amiga_jit) {
            static unsigned long last[6];
            unsigned long        c[6];
            jit_counts(c);
            const size_t n = strlen(line);
            snprintf(line + n, sizeof(line) - n, " jit=%lu/%lu/%lu/%lu/%lu/%lu", c[0] - last[0], c[1] - last[1],
                     c[2] - last[2], c[3] - last[3], c[4] - last[4], c[5] - last[5]);
            memcpy(last, c, sizeof(last));
        }
        append_figures(line);
        if (cd_is_open() && s_cdtv_on) {
            int      cmd, lsn;
            unsigned errs, misses, waits;
            cdtv_debug(&cmd, &lsn, &errs, &misses, &waits);
            const size_t n = strlen(line);
            snprintf(line + n, sizeof(line) - n, " cdtv=%02X/%d cderr=%u/%d miss=%u dmawait=%u", cmd, lsn, errs,
                     cd_errno(), misses, waits);
        } else if (cd_is_open()) {
            int      dw, aw;
            unsigned errs;
            akiko_debug(&dw, &aw, &errs);
            const size_t n = strlen(line);
            snprintf(line + n, sizeof(line) - n, " cd=%d/%d cderr=%u/%d", dw, aw, errs, cd_errno());
        }
        ESP_LOGI(TAG, "%s", line);
#endif
        reset_period();
        s_line_from = now_cnt;
        s_next_line += LINE_US;
        if (s_next_line <= now) {
            s_next_line = now + LINE_US;
        }
    }
}

// ---- The last choices ----

static void save_settings(void) {
#ifndef AMIGA_TEST_STATE
    // (the state test starts with a state's choices at volume 0: there the
    // test folder's own choices stay as they are)
    settings_t s;
    settings_defaults(&s);
    snprintf(s.kick, sizeof(s.kick), "%s", base_name(s_conf->kicks[s_kick_index]));
    snprintf(s.df0, sizeof(s.df0), "%s", disk_name(s_df[0]));
    snprintf(s.df1, sizeof(s.df1), "%s", disk_name(s_df[1]));
    snprintf(s.hd, sizeof(s.hd), "%s", hd_name(s_hd));
    s.hd_write = s_hd_write;
    s.fd_write = s_fd_write;
    s.port1_joy = s_port1_joy;
    snprintf(s.cd, sizeof(s.cd), "%.80s", s_cd[0] ? base_name(s_cd) : "");
    s.model   = port_memory[s_memory].model;
    s.chip_kb = (int)port_memory[s_memory].chip_kb;
    s.slow_kb = (int)port_memory[s_memory].slow_kb;
    s.fast_kb = (int)port_memory[s_memory].fast_kb;
    snprintf(s.view, sizeof(s.view), "%s", view_info(s_view)->name);
    s.crt    = s_crt;
    s.draw   = s_draw;
    s.volume = speaker_get_volume();
    if (!settings_save(&s, PORT_SETTINGS)) {
        ESP_LOGW(TAG, "cannot write %s", PORT_SETTINGS);
    }
#endif
}

// ---- Leaving ----

static void leave(void) {
    ESP_LOGI(TAG, "back to the launcher");
#ifndef AMIGA_RELEASE
    sdlog_flush();  // (a crash from here on must not look like one at the last synced line)
#endif
    save_settings();
    s_quit = true;
    for (int i = 0; i < 100 && !(s_emu_done && s_pres_done); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    speaker_stop();
    usb_hid_stop();
    if (s_emu_done) {
        cdtv_nvram_flush();    // the CDTV's bookmarks, if they changed
        amiga_floppy_flush();  // the written tracks to the .adf (the emulation task has stopped)
        amiga_hd_eject(0);     // closes the image
    }
    adz_wait();  // a .adz still being packed
    close_figures();
#ifndef AMIGA_RELEASE
    prof_dump();
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

// ---- Requests to the emulation task ----

static bool ask(req_t req, int drive, int index, int kick, int memory);
static int  answer(void);

#ifndef AMIGA_RELEASE
// Debug builds: the file "autorun" in the app's own folder (/sd/amiga; a
// test build's: /sd/amiga-test) runs the Amiga without keys, for tests on
// the badge with nobody there. Lines "save <slot> <frame>", "load <slot>
// <frame>", "play <frame>" (the CD32 pad's play button, for 10 frames),
// "fire <frame>" (the joystick's fire button in port 2, for 10 frames),
// "up", "down", "left" or "right <frame>" (the joystick, the same way),
// "machine <choice> <frame>" (a restart as port_memory[choice], from 0) and
// "leave <frame>" (slots 1-3; frames of this run), in order.
// The start (main.c) takes the last choices without asking.
//
// One more line, "keys <steps>", is a player by script, from the moment the
// Amiga runs: the menu's test. The steps have commas between them:
//   800        wait that many milliseconds
//   power esc up down left right enter back home end f1
//              that key: a press and its release 60 ms later, put into the
//              board support's queue as its own task does
//   down*3000  the key held that long
//   =x         the letter or digit x
//   shot       the picture to "shot-<a, b, ...>.raw" in the app's own folder
//              (a line "width height", then RGB565): the menu's while it
//              shows, else the Amiga's as the presenter drew it last
// It has no gamepad and no mouse: those are USB reports, and nothing here
// can make one. A test build takes the file away when it has read it.
#define AUTORUN_STEPS 16
static struct {
    char     kind;  // 's', 'l', 'q', 'p', 'f', 'j' (slot: the joystick's bits), 'm' (slot: the machine)
    int      slot;
    uint32_t frame;
} s_auto[AUTORUN_STEPS];
static int     s_auto_n, s_auto_at;
static bool    s_auto_busy;
static uint32_t s_auto_pad_until, s_auto_fire_until;
static int64_t s_auto_t0;

static struct {
    char steps[700];
    int  shots;
} s_player;

static void player_shot(void) {
    char path[64];
    snprintf(path, sizeof(path), PORT_OWN "/shot-%c.raw", 'a' + s_player.shots++ % 26);
    const bool      menu = s_in_menu;
    const uint16_t* pic  = menu ? s_menu_pic : s_src;
    const int       w    = menu ? TPK_MENU_W : s_shown_w;
    const int       h    = menu ? TPK_MENU_H : s_shown_h;
    FILE*           f    = w > 0 && h > 0 ? fopen(path, "wb") : NULL;
    bool            ok   = f != NULL;
    if (ok) {
        ok = fprintf(f, "%d %d\n", w, h) > 0 && fwrite(pic, 2, (size_t)w * h, f) == (size_t)w * h;
        ok = fclose(f) == 0 && ok;
    }
    ESP_LOGI(TAG, "player: picture %s of %s, %d x %d, at frame %lu: %s", path, menu ? "the menu" : "the Amiga", w, h,
             (unsigned long)s_frames, ok ? "written" : "NOT written");
}

static void player_press(const char* name, int hold_ms) {
    static const struct {
        const char*                name;
        bsp_input_navigation_key_t key;
    } keys[] = {
        {"esc", BSP_INPUT_NAVIGATION_KEY_ESC},        {"up", BSP_INPUT_NAVIGATION_KEY_UP},
        {"down", BSP_INPUT_NAVIGATION_KEY_DOWN},      {"left", BSP_INPUT_NAVIGATION_KEY_LEFT},
        {"right", BSP_INPUT_NAVIGATION_KEY_RIGHT},    {"enter", BSP_INPUT_NAVIGATION_KEY_RETURN},
        {"back", BSP_INPUT_NAVIGATION_KEY_BACKSPACE}, {"home", BSP_INPUT_NAVIGATION_KEY_HOME},
        {"end", BSP_INPUT_NAVIGATION_KEY_END},        {"f1", BSP_INPUT_NAVIGATION_KEY_F1},
    };
    bsp_input_event_t event = {0};
    if (strcmp(name, "power") == 0) {
        event.type             = INPUT_EVENT_TYPE_ACTION;
        event.args_action.type = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    } else if (name[0] == '=') {
        event.type                  = INPUT_EVENT_TYPE_KEYBOARD;
        event.args_keyboard.ascii   = name[1];
        event.args_keyboard.utf8[0] = name[1];
        bsp_input_inject_event(&event);
        return;
    } else {
        event.type = INPUT_EVENT_TYPE_NAVIGATION;
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
            if (strcmp(name, keys[i].name) == 0) {
                event.args_navigation.key = keys[i].key;
            }
        }
        if (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_NONE) {
            ESP_LOGW(TAG, "player: no key \"%s\"", name);
            return;
        }
    }
    for (int down = 1; down >= 0; down--) {
        if (event.type == INPUT_EVENT_TYPE_ACTION) {
            event.args_action.state = down;
        } else {
            event.args_navigation.state = down;
        }
        bsp_input_inject_event(&event);
        if (down) {
            vTaskDelay(pdMS_TO_TICKS(hold_ms));
        }
    }
}

static void player_task(void* arg) {
    (void)arg;
    while (s_frames == 0) {
        vTaskDelay(pdMS_TO_TICKS(20));  // the steps count from the Amiga's first frame
    }
    for (const char* c = s_player.steps; *c != '\0';) {
        char         word[24];
        const size_t n = strcspn(c, ",");
        snprintf(word, sizeof(word), "%.*s", (int)(n < sizeof(word) - 1 ? n : sizeof(word) - 1), c);
        c          += n + (c[n] == ',');
        char* star  = strchr(word, '*');
        if (star != NULL) {
            *star = '\0';
        }
        if (word[0] >= '0' && word[0] <= '9') {
            vTaskDelay(pdMS_TO_TICKS(atoi(word)));
        } else if (strcmp(word, "shot") == 0) {
            vTaskDelay(pdMS_TO_TICKS(150));  // what the step before did is on the panel by then
            player_shot();
        } else {
            player_press(word, star != NULL ? atoi(star + 1) : 60);
            vTaskDelay(pdMS_TO_TICKS(60));
        }
    }
    ESP_LOGI(TAG, "player: the steps are done at frame %lu%s", (unsigned long)s_frames,
             s_in_menu ? ", inside the menu" : "");
    // Steps that end inside the menu would hold the test for ever
    for (int i = 0; i < 5 && s_in_menu; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (s_in_menu) {
            player_press("power", 60);
        }
    }
    vTaskDelete(NULL);
}

static void autorun_read(void) {
    FILE* f = fopen(PORT_OWN "/autorun", "r");
    if (f == NULL) {
        return;
    }
    static char line[sizeof(s_player.steps) + 5];  // "keys " and the steps
    while (s_auto_n < AUTORUN_STEPS && fgets(line, sizeof(line), f)) {
        char     word[8];
        int      slot  = 1;
        unsigned frame = 0;
        if (strncmp(line, "keys ", 5) == 0) {
            line[strcspn(line, "\r\n")] = '\0';
            snprintf(s_player.steps, sizeof(s_player.steps), "%s", line + 5);
            continue;
        }
        if (sscanf(line, "%7s %d %u", word, &slot, &frame) == 3 && (word[0] == 's' || word[0] == 'l')) {
            s_auto[s_auto_n++] = (typeof(s_auto[0])){word[0], slot - 1, frame};
        } else if (sscanf(line, "%7s %d %u", word, &slot, &frame) == 3 && strcmp(word, "machine") == 0) {
            if (slot >= 0 && slot < PORT_MEMORY_COUNT) {
                s_auto[s_auto_n++] = (typeof(s_auto[0])){'m', slot, frame};
            }
        } else if (sscanf(line, "%7s %u", word, &frame) == 2 && strcmp(word, "leave") == 0) {
            s_auto[s_auto_n++] = (typeof(s_auto[0])){'q', 0, frame};
        } else if (sscanf(line, "%7s %u", word, &frame) == 2 && strcmp(word, "play") == 0) {
            s_auto[s_auto_n++] = (typeof(s_auto[0])){'p', 0, frame};
        } else if (sscanf(line, "%7s %u", word, &frame) == 2 && strcmp(word, "fire") == 0) {
            s_auto[s_auto_n++] = (typeof(s_auto[0])){'f', 0, frame};
        } else if (sscanf(line, "%7s %u", word, &frame) == 2) {
            const int bits = !strcmp(word, "up")     ? AMIGA_JOY_UP
                             : !strcmp(word, "down")  ? AMIGA_JOY_DOWN
                             : !strcmp(word, "left")  ? AMIGA_JOY_LEFT
                             : !strcmp(word, "right") ? AMIGA_JOY_RIGHT
                                                      : 0;
            if (bits) {
                s_auto[s_auto_n++] = (typeof(s_auto[0])){'j', bits, frame};
            }
        }
    }
    fclose(f);
#ifdef AMIGA_TEST
    remove(PORT_OWN "/autorun");  // the test build is the one a player gets next
#endif
    ESP_LOGI(TAG, "autorun: %d steps%s", s_auto_n, s_player.steps[0] ? ", and a player's keys" : "");
    if (s_player.steps[0] != '\0' &&
        xTaskCreatePinnedToCore(player_task, "ami-player", 6144, NULL, 2, NULL, 0) != pdPASS) {
        ESP_LOGW(TAG, "player: no task");
    }
}

static void autorun_log(const char* what) {
    ESP_LOGI(TAG, "autorun: %s at frame %lu; PSRAM free %u, largest %u", what, (unsigned long)s_frames,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

// One step when its frame has come; true while it waits for an answer
static bool autorun_step(void) {
    if (s_auto_busy) {
        const int a = answer();
        if (a == ANSWER_NONE) {
            return true;
        }
        s_auto_busy = false;
        char what[160];
        const char kind = s_auto[s_auto_at].kind;
        snprintf(what, sizeof(what), "%s %d %s in %lu ms%s%s",
                 kind == 'm' ? "machine" : kind == 's' ? "save slot" : "load slot",
                 s_auto[s_auto_at].slot + (kind == 'm' ? 0 : 1), a == ANSWER_OK ? "OK" : "FAILED",
                 (unsigned long)((esp_timer_get_time() - s_auto_t0) / 1000), a == ANSWER_OK ? "" : ": ",
                 a == ANSWER_OK ? "" : s_req_message);
        autorun_log(what);
        s_auto_at++;
        return false;
    }
    if (s_auto_pad_until && s_frames >= s_auto_pad_until) {
        s_auto_pad_until = 0;
        amiga_cd32_pad(0);
    }
    if (s_auto_fire_until && s_frames >= s_auto_fire_until) {
        s_auto_fire_until = 0;
        amiga_joystick(0);
    }
    if (s_auto_at >= s_auto_n || s_frames < s_auto[s_auto_at].frame) {
        return false;
    }
    if (s_auto[s_auto_at].kind == 'f' || s_auto[s_auto_at].kind == 'j') {
        autorun_log(s_auto[s_auto_at].kind == 'f' ? "fire" : "joystick");
        amiga_joystick(s_auto[s_auto_at].kind == 'f' ? AMIGA_JOY_FIRE : (uint8_t)s_auto[s_auto_at].slot);
        s_auto_fire_until = s_frames + 10;
        s_auto_at++;
        return false;
    }
    if (s_auto[s_auto_at].kind == 'p') {
        autorun_log("play");
        amiga_cd32_pad(AMIGA_CD32_PLAY);
        s_auto_pad_until = s_frames + 10;
        s_auto_at++;
        return false;
    }
    if (s_auto[s_auto_at].kind == 'q') {
        autorun_log("leave");
        leave();
        return false;
    }
    s_auto_t0 = esp_timer_get_time();
    if (s_auto[s_auto_at].kind == 'm' ? ask(REQ_RESTART, 0, 0, s_kick_index, s_auto[s_auto_at].slot)
                                      : ask(s_auto[s_auto_at].kind == 's' ? REQ_SAVE : REQ_LOAD, 0,
                                            s_auto[s_auto_at].slot, 0, 0)) {
        s_auto_busy = true;
    }
    return s_auto_busy;
}
#endif

// Asks; false when one is still open (then nothing is changed: the
// emulation task may still read the open one's fields)
static bool ask(req_t req, int drive, int index, int kick, int memory) {
    if (__atomic_load_n(&s_req, __ATOMIC_ACQUIRE) != REQ_NONE) {
        return false;
    }
    __atomic_store_n(&s_answer, ANSWER_NONE, __ATOMIC_RELEASE);
    s_req_drive  = drive;
    s_req_index  = index;
    s_req_kick   = kick;
    s_req_memory = memory;
    __atomic_store_n(&s_req, req, __ATOMIC_RELEASE);
    return true;
}

// The answer (ANSWER_*), and ANSWER_NONE until there is one
static int answer(void) {
    return __atomic_exchange_n(&s_answer, ANSWER_NONE, __ATOMIC_ACQ_REL);
}

// Waits for the answer to the open request (the menu: the Amiga stands still)
static int wait_answer(void) {
    for (int ms = 0; ms < ANSWER_WAIT_MS; ms += 5) {
        int a = answer();
        if (a != ANSWER_NONE) {
            return a;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return ANSWER_NONE;
}

#ifdef AMIGA_TEST_STATE
// ---- The save state test (make build ... RELEASE=1 TEST=1 STATE=1) ----
//
// A build for a badge with nobody there. Each start takes one of the states
// in PORT_STATES (here /sd/amiga-test/state-test: copies of states that a
// released version wrote, "<disk>-<slot>.ast"), by name, the next one at
// each start (PORT_STATE_NEXT counts). It starts with the machine, the
// Kickstart and the disks of that state, loads it as the menu's Load row
// does, lets the Amiga run for five seconds, writes what it found to
// PORT_STATE_TEST and the Amiga's picture to state-test-<number>.raw, and
// leaves. One start for each state, because the machines differ and a
// player loads a state after a start too. It writes no choices and no
// state, and the Amiga cannot write to a disk (main.c): the files in
// /sd/amiga stay as they are. Never a build for a player.

#define STATE_TEST_MAX 32  // states in the folder

static int s_state_test_slot;    // the slot of this start's state: 0 is slot 1
static int s_state_test_number;  // this start's state, from 1; 0: none
static int s_state_test_count;   // the states in the folder

// Which state this start takes, from 0: the number in PORT_STATE_NEXT
static int state_test_index(void) {
    static int index = -1;
    if (index < 0) {
        index   = 0;
        FILE* f = fopen(PORT_STATE_NEXT, "r");
        if (f != NULL) {
            if (fscanf(f, "%d", &index) != 1 || index < 0) {
                index = 0;
            }
            fclose(f);
        }
    }
    return index;
}

// The first start of a round (no PORT_STATE_NEXT, or 0 in it: the badge's
// file tools can write a file and cannot take one away) begins the file
// anew; the others add to it, after an empty line.
void port_state_test_note(const char* fmt, ...) {
    static bool again;
    const bool  first = !again && state_test_index() == 0;
    FILE*       f     = fopen(PORT_STATE_TEST, first ? "w" : "a");
    if (f == NULL) {
        return;
    }
    if (!again && !first) {
        fputc('\n', f);
    }
    again = true;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

static int state_test_by_name(const void* a, const void* b) {
    return strcmp((const char*)a, (const char*)b);
}

bool port_state_test_choices(settings_t* last) {
    // The folder's states by name: "<disk>-<slot>.ast"
    static char names[STATE_TEST_MAX][96];
    int         found = 0;
    DIR*        dir   = opendir(PORT_STATES);
    for (struct dirent* e; dir != NULL && (e = readdir(dir)) != NULL;) {
        const size_t n = strlen(e->d_name);
        if (n > 6 && n < sizeof(names[0]) && found < STATE_TEST_MAX && strcasecmp(e->d_name + n - 4, ".ast") == 0 &&
            e->d_name[n - 6] == '-' && e->d_name[n - 5] >= '1' && e->d_name[n - 5] < '1' + AMENU_SLOTS) {
            snprintf(names[found++], sizeof(names[0]), "%.95s", e->d_name);
        }
    }
    if (dir != NULL) {
        closedir(dir);
    }
    if (found == 0) {
        port_state_test_note("no state: %s " PORT_STATES,
                             dir != NULL ? "no file whose name ends in -1.ast to -4.ast in" : "cannot open the folder");
        return false;
    }
    qsort(names, (size_t)found, sizeof(names[0]), state_test_by_name);
    const int index = state_test_index();
    if (index >= found) {
        port_state_test_note("no state: all %d of " PORT_STATES " are done. To begin again put 0 in " PORT_STATE_NEXT
                             " (or take that file away).",
                             found);
        return false;
    }
    // The next start takes the next state, whatever this one does
    FILE* next = fopen(PORT_STATE_NEXT, "w");
    if (next != NULL) {
        fprintf(next, "%d\n", index + 1);
        fclose(next);
    }
    const char* name    = names[index];
    s_state_test_number = index + 1;
    s_state_test_count  = found;
    s_state_test_slot   = name[strlen(name) - 5] - '1';
    char path[160];
    snprintf(path, sizeof(path), PORT_STATES "/%.95s", name);
    port_state_t h;
    memset(&h, 0, sizeof(h));
    struct stat  st  = {0};
    FILE*        f   = fopen(path, "rb");
    const size_t got = f != NULL ? fread(&h, 1, sizeof(h), f) : 0;
    if (f != NULL) {
        fclose(f);
    }
    if (stat(path, &st) != 0 || got < STATE_HEADER_V1 || memcmp(h.magic, STATE_MAGIC, sizeof(h.magic)) != 0) {
        port_state_test_note("no state: %s (%d of %d) does not begin as a state does%s", path, index + 1, found,
                             next != NULL ? "" : "; " PORT_STATE_NEXT " could NOT be written");
        return false;
    }
    // (versions 1 and 2 have no CD's name: there the file goes on with other things)
    if (h.version < 3) {
        h.cd[0] = '\0';
    }
    h.kick[sizeof(h.kick) - 1] = h.df[0][sizeof(h.df[0]) - 1] = h.df[1][sizeof(h.df[1]) - 1] = '\0';
    h.cd[sizeof(h.cd) - 1]                                                                   = '\0';
    const bool known = h.memory < PORT_MEMORY_COUNT;
    port_state_test_note("state %d of %d: %s, %ld bytes, version %u%s", index + 1, found, path, (long)st.st_size,
                         (unsigned)h.version, next != NULL ? "" : "; " PORT_STATE_NEXT " could NOT be written");
    port_state_test_note("state: machine %u (%s), Kickstart %s, DF0 %s, DF1 %s, CD %s", (unsigned)h.memory,
                         known ? port_memory[h.memory].name : "not a machine of this version", h.kick,
                         h.df[0][0] ? h.df[0] : "(none)", h.df[1][0] ? h.df[1] : "(none)", h.cd[0] ? h.cd : "(none)");
    snprintf(last->kick, sizeof(last->kick), "%.80s", base_name(h.kick));
    snprintf(last->df0, sizeof(last->df0), "%.80s", h.df[0][0] ? base_name(h.df[0]) : "");
    snprintf(last->df1, sizeof(last->df1), "%.80s", h.df[1][0] ? base_name(h.df[1]) : "");
    snprintf(last->cd, sizeof(last->cd), "%.80s", h.cd[0] ? base_name(h.cd) : "");
    last->hd[0] = '\0';
    if (known) {
        last->model   = port_memory[h.memory].model;
        last->chip_kb = (int)port_memory[h.memory].chip_kb;
        last->slow_kb = (int)port_memory[h.memory].slow_kb;
        last->fast_kb = (int)port_memory[h.memory].fast_kb;
    }
    return true;
}

#define STATE_TEST_START 150  // frames before the load: the Amiga runs
#define STATE_TEST_AFTER 250  // frames after it: five seconds

// One step; true while it waits for the emulation task's answer
static bool state_test_step(void) {
    static int      phase;
    static uint32_t at;
    static int64_t  t0;
    if (phase == 0 && s_frames >= STATE_TEST_START) {
        // (the line first: its write must not share the card with the load)
        char        path[160];
        struct stat st = {0};
        state_path(s_state_test_slot, path, sizeof(path));
        const bool there = stat(path, &st) == 0;
        port_state_test_note("load: slot %d asked at frame %lu: %s, %ld bytes%s", s_state_test_slot + 1,
                             (unsigned long)s_frames, path, (long)st.st_size, there ? "" : " (NOT there)");
        phase = 1;
        return false;
    }
    if (phase == 1) {
        t0 = esp_timer_get_time();
        if (ask(REQ_LOAD, 0, s_state_test_slot, 0, 0)) {
            phase = 2;
        }
        return phase == 2;
    }
    if (phase == 2) {
        const int a = answer();
        if (a == ANSWER_NONE) {
            return true;
        }
        at = s_frames;
        port_state_test_note("load: slot %d %s in %lu ms%s%s", s_state_test_slot + 1,
                             a == ANSWER_OK ? "OK" : "FAILED", (unsigned long)((esp_timer_get_time() - t0) / 1000),
                             a == ANSWER_OK ? "" : ": ", a == ANSWER_OK ? "" : s_req_message);
        phase = a == ANSWER_OK ? 3 : 4;
        return false;
    }
    if (phase == 3 && s_frames >= at + STATE_TEST_AFTER) {
        amiga_status_t status;
        amiga_get_status(&status);
        const int w = s_shown_w, h = s_shown_h;
        char      shot[96];
        snprintf(shot, sizeof(shot), PORT_STATE_SHOT, s_state_test_number);
        FILE*     f  = w > 0 && h > 0 ? fopen(shot, "wb") : NULL;
        bool      ok = f != NULL;
        if (ok) {
            ok = fprintf(f, "%d %d\n", w, h) > 0 && fwrite(s_src, 2, (size_t)w * h, f) == (size_t)w * h;
            ok = fclose(f) == 0 && ok;
        }
        port_state_test_note("after: %lu frames since the load, PC %06lx, the 68000 %s; picture %d x %d %s: %s",
                             (unsigned long)(s_frames - at), (unsigned long)status.pc,
                             status.halted ? "HALTED" : "runs", w, h, ok ? "written" : "NOT written", shot);
        port_state_test_note("memory with the Amiga running: internal %u free (least %u), PSRAM %u free",
                             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        phase = 4;
        return false;
    }
    if (phase == 4) {
        phase = 5;
        port_state_test_note(s_state_test_number == s_state_test_count ? "leaving; that was the last of %d states"
                                                                       : "leaving; %d states in the folder",
                             s_state_test_count);
        leave();
    }
    return false;
}
#endif

// ---- The menu ----
//
// The common menu of the emulators (the port kit's tpk_menu) with the
// Amiga's rows (amenu.c). The Amiga stands still while it shows: between
// two frames, sound silent, the presenter held. What the menu asks of the
// Amiga goes to the emulation task as a request (ask()), as before.

static amenu_host_t  s_host;
static const char*   s_disk_names[PORT_MAX_FILES];
static const char*   s_cd_names[PORT_MAX_FILES];
static const char*   s_kick_names[PORT_MAX_FILES];
static const char*   s_memory_names[PORT_MEMORY_COUNT];
static const char*   s_view_names[VIEW_COUNT];
static QueueHandle_t s_menu_queue;  // the BSP's queue, while the menu shows
static keys_t*       s_menu_keys;
static char          s_host_why[80];  // why the Amiga did not do what the menu asked

static bool wait_flag(volatile bool* flag) {
    for (int ms = 0; ms < STOP_WAIT_MS && !*flag; ms += 2) {
        if (flag == &s_held) {
            xTaskNotifyGive(s_pres_task);
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return *flag;
}

static bool power_pressed(const bsp_input_event_t* e) {
    return e->type == INPUT_EVENT_TYPE_ACTION && e->args_action.type == BSP_INPUT_ACTION_TYPE_POWER_BUTTON &&
           e->args_action.state;
}

// While the menu has the keys: Fn and the logo key still go to keys.c, so
// Fn is right when the menu closes (Fn+M opens it, Fn may still be down)
static void follow_fn(keys_t* keys, const bsp_input_event_t* e) {
    if (e->type != INPUT_EVENT_TYPE_SCANCODE) {
        return;
    }
    const uint32_t sc   = (uint32_t)e->args_scancode.scancode;
    const uint32_t code = sc & ~(uint32_t)KEYS_SC_RELEASE;
    if (code == KEYS_SC_FN || code == KEYS_SC_LOGO) {
        keys_out_t out;
        keys_scancode(keys, sc, &out);  // (Fn makes no Amiga key)
    }
}

// The menu's four doors to the badge (tpk_menu_port.h; CONFIG_TPK_MENU_BADGE
// is off): the app has its own, because Fn and the logo key must still
// reach keys.c while the menu has the queue.
bool tpk_menu_port_event(bsp_input_event_t* event) {
    if (s_menu_queue == NULL || xQueueReceive(s_menu_queue, event, 0) != pdTRUE) {
        return false;
    }
    follow_fn(s_menu_keys, event);
    return true;
}

void tpk_menu_port_usb(tpk_menu_usb_t* usb) {
    usb_hid_menu(usb);
}

uint32_t tpk_menu_port_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void tpk_menu_port_wait(void) {
    vTaskDelay(pdMS_TO_TICKS(10));
}

// The menu's pictures go to the panel as they are, at factor 1. One picture
// is enough: panel_present() copies it and comes back when that is done.
static uint16_t* menu_picture(void) {
    return s_menu_pic;
}

static void menu_show(const uint16_t* pic) {
    static const view_layout_t layout = {
        .src_w   = TPK_MENU_W,
        .src_h   = TPK_MENU_H,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .out_w   = TPK_MENU_W,
        .out_h   = TPK_MENU_H,
        .out_x   = (VIEW_PANEL_W - TPK_MENU_W) / 2,
        .out_y   = (VIEW_PANEL_H - TPK_MENU_H) / 2,
    };
    panel_times_t times;
    if (panel_present(pic, &layout, &times) != ESP_OK) {
        ESP_LOGW(TAG, "the menu could not be shown");
    }
}

static tpk_menu_config_t s_menu_config = {
    .machine = "Amiga",
    .picture = menu_picture,
    .show    = menu_show,
    .volume  = amenu_volume_key,
    // (no accent and no mark: the common blue of all emulators)
};

// The menu's record, as the Amiga is now
static void host_sync(void) {
    amenu_host_t* h = &s_host;
    h->df[0]        = s_df[0];
    h->df[1]        = s_df[1];
    h->fd_write     = s_fd_write;
    h->hd           = s_hd;
    h->hd_count     = s_hd_count;  // (with the ones made in this run)
    h->hd_write     = s_hd_write;
    h->kick         = s_kick_index;
    h->memory       = s_memory;
    h->port1_joy    = s_port1_joy;
    h->view         = s_view;
    h->crt          = s_crt;
    h->draw         = s_draw;
    h->draw_now     = s_auto_now;  // shown when the menu chooses auto
    h->volume       = speaker_get_volume();
    h->figures      = s_stats_on;
    h->cd_machine   = port_model_cd(port_memory[s_memory].model);  // (a CD row in the disk's place)
    h->cd           = s_cd_index;
}

// What the emulation task answered. NULL: it is done.
static const char* host_said(int got) {
    host_sync();
    if (got == ANSWER_OK) {
        return NULL;
    }
    ESP_LOGW(TAG, "menu: not done: %s", got == ANSWER_FAILED && s_req_message[0] ? s_req_message : "no answer");
    if (got == ANSWER_FAILED && s_req_message[0]) {
        // (a line of the menu: the first line of the reason, and no full stop)
        snprintf(s_host_why, sizeof(s_host_why), "%.*s", (int)strcspn(s_req_message, "\n"), s_req_message);
        const size_t n = strlen(s_host_why);
        if (n > 0 && s_host_why[n - 1] == '.') {
            s_host_why[n - 1] = '\0';
        }
        return s_host_why;
    }
    return "The Amiga does not answer";
}

// What a save state slot of the disk in DF0: holds: "27 Dec 14:32"
static bool host_slot_text(int slot, char* text, size_t size) {
    static const char* const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char        path[160];
    struct stat st;
    state_path(slot, path, sizeof(path));
    if (stat(path, &st) != 0) {
        return false;
    }
    struct tm tm;
    localtime_r(&st.st_mtime, &tm);
    if (tm.tm_year >= 120 && tm.tm_mon >= 0 && tm.tm_mon < 12) {
        snprintf(text, size, "%d %s %02d:%02d", tm.tm_mday, months[tm.tm_mon], tm.tm_hour, tm.tm_min);
    } else {
        snprintf(text, size, "saved");  // (the clock was not set)
    }
    return true;
}

static const char* save_or_load(int slot, bool save) {
    const int64_t t0  = esp_timer_get_time();
    const int     got = ask(save ? REQ_SAVE : REQ_LOAD, 0, slot, 0, 0) ? wait_answer() : ANSWER_NONE;
    const int     ds  = (int)((esp_timer_get_time() - t0 + 50000) / 100000);  // tenths of a second
    // (a load may have started the Amiga again before it failed, and puts
    // its own disks back in)
    const char* why = host_said(got);
    if (why == NULL) {
        if (!save) {
            make_header();
        }
        snprintf(s_host.toast, sizeof(s_host.toast), "%s slot %d (%d.%d s)", save ? "Saved in" : "Loaded", slot + 1,
                 ds / 10, ds % 10);
    }
    return why;
}

static const char* host_save(int slot) {
    return save_or_load(slot, true);
}

static const char* host_load(int slot) {
    return save_or_load(slot, false);
}

static const char* host_disk(int drive, int index) {
    const bool insert = index >= 0;
    const int  got    = ask(insert ? REQ_INSERT : REQ_EJECT, drive, index, 0, 0) ? wait_answer() : ANSWER_NONE;
    if (got == ANSWER_NONE) {
        return host_said(got);
    }
    // (insert_disk() took the old disk out before it failed)
    s_df[drive] = got == ANSWER_OK && insert ? index : -1;
    make_header();
    host_sync();
    if (got != ANSWER_OK) {
        snprintf(s_host_why, sizeof(s_host_why), "DF%d: cannot use %.50s", drive, disk_name(index));
        return s_host_why;
    }
    if (insert) {
        snprintf(s_host.toast, sizeof(s_host.toast), "DF%d: %.40s", drive, disk_name(index));
    } else {
        snprintf(s_host.toast, sizeof(s_host.toast), "DF%d: empty", drive);
    }
    return NULL;
}

static const char* host_cd(int index) {
    const int got = ask(REQ_CD, 0, index, 0, 0) ? wait_answer() : ANSWER_NONE;
    if (got == ANSWER_NONE) {
        return host_said(got);
    }
    make_header();
    host_sync();  // (the states are the CD's)
    if (got != ANSWER_OK) {
        snprintf(s_host_why, sizeof(s_host_why), "CD: cannot use %.50s",
                 index >= 0 ? base_name(s_conf->cds[index]) : "none");
        return s_host_why;
    }
    save_settings();
    snprintf(s_host.toast, sizeof(s_host.toast), "CD: %.40s", s_cd_index >= 0 ? base_name(s_cd) : "none");
    return NULL;
}

static const char* host_restart(int kick, int memory) {
    const char* why = host_said(ask(REQ_RESTART, 0, 0, kick, memory) ? wait_answer() : ANSWER_NONE);
    if (why == NULL) {
        make_header();
        snprintf(s_host.toast, sizeof(s_host.toast), "KS %d.%d, %s", s_ks_major, s_ks_minor, memory_short(s_memory));
    }
    return why;
}

static const char* host_hard_disk(int index, int new_mb) {
    if (new_mb > 0) {
        index = new_hd(new_mb);
        host_sync();
        if (index < 0) {
            return "Cannot make a hard disk on the card";
        }
    }
    const int got = ask(REQ_HD, 0, index, 1, 0) ? wait_answer() : ANSWER_NONE;
    if (got == ANSWER_OK) {
        s_hd = index;
        make_header();
        if (s_hd >= 0) {
            snprintf(s_host.toast, sizeof(s_host.toast), "DH0: %.36s%s", hd_name(s_hd), s_hd_write ? "" : " (ro)");
        } else {
            snprintf(s_host.toast, sizeof(s_host.toast), "no hard disk");
        }
    }
    return host_said(got);
}

static const char* host_reset(void) {
    if (!ask(REQ_RESET, 0, 0, 0, 0) || wait_answer() != ANSWER_OK) {
        return "The Amiga does not answer";
    }
    snprintf(s_host.toast, sizeof(s_host.toast), "reset");
    return NULL;
}

// Other game: this disk into DF0: (or this CD into its drive), and the
// Amiga starts again
static const char* host_other(int index) {
    const bool  cd  = port_model_cd(port_memory[s_memory].model);
    const char* why = NULL;
    if (cd && index != s_cd_index) {
        why = host_cd(index);
    } else if (!cd && index != s_df[0]) {
        why = host_disk(0, index);
    }
    if (why != NULL) {
        return why;
    }
    char into[sizeof(s_host.toast)];
    snprintf(into, sizeof(into), "%s", s_host.toast);  // "DF0: <the disk>"
    why = host_reset();
    if (why == NULL && into[0]) {
        snprintf(s_host.toast, sizeof(s_host.toast), "%s", into);
    }
    return why;
}

static const char* host_set(amenu_set_t what) {
    const amenu_host_t* h = &s_host;
    ESP_LOGI(TAG, "menu: set %d (volume %d, view %d, port 1 %s, draw %d)", (int)what, h->volume, h->view,
             h->port1_joy ? "joystick" : "mouse", h->draw);
    switch (what) {
        case AMENU_SET_VOLUME:
            speaker_set_volume(h->volume);
            break;
        case AMENU_SET_VIEW:
            s_view = (view_t)h->view;
            break;
        case AMENU_SET_PORT1:
            s_port1_joy = h->port1_joy;
            amiga_port1_joystick(s_port1_joy);
            amiga_joystick1(0);
            s_ports_changed = true;
            break;
        case AMENU_SET_FD_WRITE:
            // (the disks go in again, writable or not)
            return host_said(ask(REQ_FD_WRITE, 0, h->fd_write ? 1 : 0, 0, 0) ? wait_answer() : ANSWER_NONE);
        case AMENU_SET_HD_WRITE:
            s_hd_write = h->hd_write;
            rofiles_hdf_writable(s_hd_write);
            if (s_hd < 0) {
                break;  // for the next hard disk
            }
            // The image opened again, writable or not: the Amiga sees the
            // write protection at its next write
            return host_said(ask(REQ_HD, 0, s_hd, 0, 0) ? wait_answer() : ANSWER_NONE);
        case AMENU_SET_COLOURS:
            // The presenter is held (s_held) while the menu shows
            if (s_held) {
                s_crt = h->crt;
                amiga_set_crt_colours(s_crt);
            } else {
                host_sync();
            }
            break;
        case AMENU_SET_DRAW:
            s_draw = h->draw;
            break;
        case AMENU_SET_FIGURES:
            set_figures(h->figures);
            break;
    }
    return NULL;
}

// The menu: the Amiga stands still until it closes. `by`: what opened it.
// Returns after "Back to the game"; "Leave" does not return.
static void run_menu(QueueHandle_t queue, keys_t* keys, tpk_device_t by) {
    ESP_LOGI(TAG, "menu");
    s_pause = true;
    if (!wait_flag(&s_paused)) {
        ESP_LOGW(TAG, "the emulation did not stop for the menu");
    }
    speaker_pause(true);
    s_hold = true;
    if (!wait_flag(&s_held)) {
        ESP_LOGW(TAG, "the presenter did not stop for the menu");
    }
    // The menu takes the keys: let go of all on the Amiga first
    uint8_t   codes[32];
    const int n = keys_release_all(keys, codes, (int)sizeof(codes));
    for (int i = 0; i < n; i++) {
        amiga_key(codes[i], false);
    }
    amiga_joystick(0);
    amiga_joystick1(0);  // (the keys' joystick in port 1, and the CD32 pad's buttons on the keys)
    amiga_cd32_pad(0);
    amiga_mouse(0, 0, 0);

    // What came while the Amiga stopped (or while the app started) was meant
    // for the Amiga, not for the menu: a second press of the power button
    // must not close the menu before it is seen
    if (queue != NULL) {
        bsp_input_event_t event;
        while (xQueueReceive(queue, &event, 0) == pdTRUE) {
            follow_fn(keys, &event);
        }
    }

    host_sync();
    s_menu_queue = queue;
    s_menu_keys  = keys;
    tpk_menu_device(by);
#ifndef AMIGA_RELEASE
    s_in_menu = true;
#endif
    const amenu_did_t did = amenu_run(&s_host);
    s_menu_queue          = NULL;
#ifndef AMIGA_RELEASE
    s_in_menu = false;
#endif
    if (did == AMENU_LEAVE) {
        leave();
        return;
    }

    save_settings();
    usb_hid_menu_closed();
    if (s_host.toast[0]) {
        notice("%s", s_host.toast);
    }
    s_hold = false;
    speaker_pause(false);
    s_pause  = false;
    s_redraw = true;  // the Amiga's picture again at once
    xTaskNotifyGive(s_pres_task);
    restart_periods();
    ESP_LOGI(TAG, "menu closed%s%s", s_host.toast[0] ? ": " : "", s_host.toast);
}

// ---- Running ----

static void* psram_alloc(size_t n) {
    // (128: the cache line; a state's RAM then goes to the SD card by DMA in place)
    return heap_caps_aligned_calloc(128, 1, n, MALLOC_CAP_SPIRAM);
}


void port_run(const port_config_t* c, char* message, size_t len) {
    s_conf       = c;
    s_kick_index = c->kick;
    s_df[0]      = c->df0;
    s_df[1]      = c->df1;
    if (s_rom_size == 0 && !port_check_kickstart(c->kicks[c->kick], message, len)) {
        return;
    }
    // The CD32's NVRAM and disc (kept over its restarts); the CD's reader
    // on core 0, so the SD card's time is not the emulator's
    akiko_nvram_file(PORT_CD32_NVRAM);
    cdtv_nvram_file(PORT_CDTV_NVRAM);
    const char* cd = c->cd >= 0 && c->cd < c->cd_count ? c->cds[c->cd] : NULL;
    if (cd != NULL && port_memory[c->memory].model == PORT_MODEL_CDTV) {
        // (start_machine() puts it in the CDTV's drive)
        snprintf(s_cd, sizeof(s_cd), "%s", cd);
        s_cd_index = c->cd;
    } else if (cd != NULL && !akiko_insert(cd)) {
        ESP_LOGW(TAG, "CD: cannot use %s", cd);
    } else if (cd != NULL) {
        snprintf(s_cd, sizeof(s_cd), "%s", cd);
        s_cd_index = c->cd;
        cd_reader_start();
    }
    // The most memory of each kind once: a restart from the menu takes
    // what it needs of it (start_machine())
    s_cfg.chip          = psram_alloc(CHIP_MAX_KB * 1024);
    s_slow              = psram_alloc(SLOW_MAX_KB * 1024);
    s_rom               = heap_caps_aligned_alloc(16, ROM_MAX, MALLOC_CAP_SPIRAM);
    s_cfg.opcode_tables = heap_caps_malloc(AMIGA_OPCODE_TABLES_SIZE, MALLOC_CAP_SPIRAM);
    s_cfg.picture       = heap_caps_calloc(1, amiga_picture_size(), MALLOC_CAP_SPIRAM);
    s_box               = heap_caps_calloc(1, sizeof(overlay_t), MALLOC_CAP_SPIRAM);
    s_box_lock          = xSemaphoreCreateMutex();
    s_src               = panel_alloc_source();
    s_menu_pic          = panel_alloc_picture(TPK_MENU_W, TPK_MENU_H);
    if (!s_cfg.chip || !s_slow || !s_rom || !s_cfg.opcode_tables || !s_cfg.picture || !s_box || !s_box_lock ||
        !s_src || !s_menu_pic) {
        snprintf(message, len, "Not enough memory for the Amiga.");
        return;
    }
    esp_err_t res = panel_init();
    if (res != ESP_OK) {
        snprintf(message, len, "The panel cannot be used:\n%s", esp_err_to_name(res));
        return;
    }
    if (!start_machine(c->memory)) {
        snprintf(message, len, "The Amiga could not be set up\nwith %s.", base_name(c->kicks[c->kick]));
        return;
    }
    s_cnt.sndbuf_min = UINT32_MAX;

    s_port1_joy = c->port1_joy;
    amiga_port1_joystick(s_port1_joy);

    // Disks before the first frame
    adz_start();
    s_fd_write = c->fd_write;
    rofiles_adf_writable(s_fd_write);
    for (int d = 0; d < 2; d++) {
        if (s_df[d] >= 0 && !insert_disk(d, c->disks[s_df[d]])) {
            notice("DF%d: cannot use %.30s", d, disk_name(s_df[d]));
            s_df[d] = -1;
        }
    }
    for (int i = 0; i < c->hd_count && i < PORT_MAX_FILES; i++) {
        snprintf(s_hd_path[i], sizeof(s_hd_path[0]), "%s", c->hds[i]);
        s_hd_names[i] = base_name(s_hd_path[i]);
        s_hd_count    = i + 1;
    }
    s_hd_write = c->hd_write;
    s_hd       = c->hd >= 0 && c->hd < s_hd_count ? c->hd : -1;
    if (!insert_hd(s_hd)) {
        notice("DH0: cannot use %.30s", hd_name(s_hd));
        s_hd = -1;
    }

    s_view = c->view >= 0 && c->view < VIEW_COUNT ? (view_t)c->view : VIEW_PAL;
    s_crt  = c->crt;
    amiga_set_crt_colours(s_crt);  // (the presenter starts below)
    s_draw = c->draw == 1 || c->draw == 2 || c->draw == 4 ? c->draw : DRAW_AUTO;
    speaker_set_volume(c->volume);
    save_settings();  // what the user chose at the start
#ifndef AMIGA_RELEASE
    open_figures();  // (the release build writes figures only while they are shown)
#endif
    s_sound = speaker_start() == ESP_OK;
    amiga_audio_enable(s_sound);
    if (!s_sound) {
        ESP_LOGW(TAG, "no sound: paced by the timer");
    }

    // The menu's lists
    for (int i = 0; i < c->disk_count && i < PORT_MAX_FILES; i++) {
        s_disk_names[i] = base_name(c->disks[i]);
    }
    for (int i = 0; i < c->kick_count && i < PORT_MAX_FILES; i++) {
        s_kick_names[i] = base_name(c->kicks[i]);
    }
    for (int i = 0; i < c->cd_count && i < PORT_MAX_FILES; i++) {
        s_cd_names[i] = base_name(c->cds[i]);
    }
    for (int i = 0; i < PORT_MEMORY_COUNT; i++) {
        s_memory_names[i] = port_memory[i].name;
    }
    for (int i = 0; i < VIEW_COUNT; i++) {
        s_view_names[i] = view_info((view_t)i)->name;
    }
    s_host = (amenu_host_t){
        .disks        = s_disk_names,
        .disk_count   = c->disk_count < PORT_MAX_FILES ? c->disk_count : PORT_MAX_FILES,
        .hds          = s_hd_names,
        .kicks        = s_kick_names,
        .kick_count   = c->kick_count < PORT_MAX_FILES ? c->kick_count : PORT_MAX_FILES,
        .memories     = s_memory_names,
        .memory_count = PORT_MEMORY_COUNT,
        .views        = s_view_names,
        .view_count   = VIEW_COUNT,
        .cds          = s_cd_names,
        .cd_count     = c->cd_count < PORT_MAX_FILES ? c->cd_count : PORT_MAX_FILES,
        .slot_text    = host_slot_text,
        .save         = host_save,
        .load         = host_load,
        .disk         = host_disk,
        .cd_in        = host_cd,
        .restart      = host_restart,
        .hard_disk    = host_hard_disk,
        .reset        = host_reset,
        .other        = host_other,
        .set          = host_set,
    };
    amenu_keys(&s_menu_config.keys, &s_menu_config.key_count);
    tpk_menu_init(&s_menu_config);

    // The header of this run in the figures' file
    make_header();

    // The picture task (priority 5) keeps core 0 busy, and the emulation
    // task core 1. The BSP reads the keyboard and the power button in a task
    // of priority 0 on either core, and this task reads its queue at 1: both
    // would wait for a gap. Both go above the picture task; they block on a
    // semaphore and a queue, so they take only what the keys need.
    {
        // FreeRTOS keeps the first configMAX_TASK_NAME_LEN - 1 characters
        static const char full[] = "Tanmatsu coprocessor interrupt task";
        char              name[configMAX_TASK_NAME_LEN];
        const size_t      keep = sizeof(full) - 1 < sizeof(name) - 1 ? sizeof(full) - 1 : sizeof(name) - 1;
        memcpy(name, full, keep);
        name[keep] = '\0';
        TaskHandle_t coprocessor = xTaskGetHandle(name);
        if (coprocessor != NULL) {
            vTaskPrioritySet(coprocessor, 7);
        } else {
            ESP_LOGW(TAG, "no coprocessor task \"%s\": keys may lag", name);
        }
        // (the timer task too, which is at 1: what the BSP and the USB host
        // do by a timer must not wait for a gap either)
        vTaskPrioritySet(xTimerGetTimerDaemonTaskHandle(), 7);
        vTaskPrioritySet(NULL, 6);
    }
    if (xTaskCreatePinnedToCore(pres_task, "ami-pres", 8192, NULL, 5, &s_pres_task, 0) != pdPASS ||
        xTaskCreatePinnedToCore(emu_task, "ami-emu", 12288, NULL, 10, &s_emu_task, 1) != pdPASS) {
        snprintf(message, len, "The Amiga's tasks could not start.");
        return;
    }
    usb_hid_start();
#ifndef AMIGA_RELEASE
    crashlog_watch();
#endif

    QueueHandle_t queue = NULL;
    bsp_input_get_queue(&queue);
    keys_t keys;
    keys_init(&keys);
    uint8_t usb_joy = 0, usb_buttons = 0, pad_buttons = 0;
    // The CD32 pad on the badge's keys: middle space blue, right space
    // yellow, Tab green, the Shift keys the shoulders, Return play
    uint8_t kb_cd32 = 0, kb_blue = 0, usb_cd32 = 0;
    bool    disk_wanted = false;  // Fn+N, not asked yet (another request was open)
    bool    disk_busy   = false;  // Fn+N asked the emulation task, not answered yet
    int     disk_next   = -1;
    bool    menu_wanted = false;  // the power button, Fn+M or Fn+Esc; the pad's Home, the mouse's wheel
    tpk_device_t menu_by = TPK_KEYS;  // which of them: the menu's bottom line shows its keys

    restart_periods();
#ifndef AMIGA_RELEASE
    autorun_read();
#endif

    for (;;) {
        bsp_input_event_t event;
        keys_out_t        out = {0};
        bool              got = queue != NULL && xQueueReceive(queue, &event, pdMS_TO_TICKS(10)) == pdTRUE;
        if (queue == NULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        const bool cd32 = port_memory[s_memory].model == 32;
        bool       pad_changed = false;
        if (got) {
            switch (event.type) {
                case INPUT_EVENT_TYPE_SCANCODE: {
                    const uint32_t sc = (uint32_t)event.args_scancode.scancode;
                    if (cd32 && (sc & 0xFF00) == 0) {
                        const uint32_t code = sc & 0x7F;
                        const uint8_t  bit  = code == 0x2A   ? AMIGA_CD32_REVERSE
                                              : code == 0x36 ? AMIGA_CD32_FORWARD
                                              : code == 0x1C ? AMIGA_CD32_PLAY
                                              : code == 0x0F ? AMIGA_CD32_GREEN
                                                             : 0;
                        if (bit) {
                            kb_cd32     = (sc & 0x80) ? (uint8_t)(kb_cd32 & ~bit) : (uint8_t)(kb_cd32 | bit);
                            pad_changed = true;
                        }
                    }
                    keys_scancode(&keys, sc, &out);
                    break;
                }
                case INPUT_EVENT_TYPE_NAVIGATION: {
                    const bool d = event.args_navigation.state;
                    if (cd32 && event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_SPACE_M) {
                        kb_blue         = d ? AMIGA_JOY_FIRE2 : 0;
                        out.joy_changed = true;
                        break;
                    }
                    if (cd32 && event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_SPACE_R) {
                        kb_cd32     = d ? (uint8_t)(kb_cd32 | AMIGA_CD32_YELLOW) : (uint8_t)(kb_cd32 & ~AMIGA_CD32_YELLOW);
                        pad_changed = true;
                        break;
                    }
                    switch (event.args_navigation.key) {
                        case BSP_INPUT_NAVIGATION_KEY_SPACE_L: keys_navigation(&keys, KEYS_NAV_SPACE_L, d, &out); break;
                        case BSP_INPUT_NAVIGATION_KEY_SPACE_M: keys_navigation(&keys, KEYS_NAV_SPACE_M, d, &out); break;
                        case BSP_INPUT_NAVIGATION_KEY_SPACE_R: keys_navigation(&keys, KEYS_NAV_SPACE_R, d, &out); break;
                        case BSP_INPUT_NAVIGATION_KEY_VOLUME_UP: keys_navigation(&keys, KEYS_NAV_VOLUME_UP, d, &out); break;
                        case BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN:
                            keys_navigation(&keys, KEYS_NAV_VOLUME_DOWN, d, &out);
                            break;
                        default: break;
                    }
                    break;
                }
                case INPUT_EVENT_TYPE_ACTION:
                    // The power button: the menu (and in the menu: back to the Amiga)
                    if (power_pressed(&event)) {
                        menu_wanted = true;
                        menu_by     = TPK_KEYS;
                    }
                    break;
                default:
                    break;
            }
        }
        for (int i = 0; i < out.n; i++) {
            const uint8_t code = out.code[i];
            if (code >= 0x72 && code <= 0x77) {
                // The CDTV's front panel keys (logo+S, P, [, ], comma, period):
                // to its drive while the front panel is on, else to the Amiga
                // as the remote's keys. Not on the other machines.
                if (!s_cdtv_on) {
                    continue;
                }
                if (cdtv_front_panel(-1)) {
                    if (out.down[i]) {
                        cdtv_front_panel(code - 0x72);
                    }
                    continue;
                }
            }
            amiga_key(code, out.down[i]);
        }
        bool joy_changed   = out.joy_changed;
        bool mouse_changed = out.mouse_changed;
        int  dx = 0, dy = 0;
        if (usb_hid_poll_mouse(&dx, &dy, &usb_buttons)) {
            mouse_changed = true;
        }
        if (usb_hid_poll_pad(&usb_joy, &usb_cd32)) {
            joy_changed = true;
            pad_changed = true;
        }
        // The gamepad's right stick is the mouse too, beside a USB mouse
        // (not while port 1 is a joystick: the mouse is not read then)
        int stick_dx = 0, stick_dy = 0;
        if (usb_hid_poll_stick(!s_port1_joy, &stick_dx, &stick_dy, &pad_buttons)) {
            mouse_changed  = true;
            dx            += stick_dx;
            dy            += stick_dy;
        }
        if (usb_hid_menu_wanted(&menu_by)) {
            menu_wanted = true;
        }
        if (s_ports_changed) {
            s_ports_changed = false;
            joy_changed     = true;
            pad_changed     = true;  // (after the menu: the CD32 pad as the gamepad has it now)
        }
        if (joy_changed && s_port1_joy) {
            // The keys in port 1 (the mouse is not read), the gamepad in port 2
            amiga_joystick1(keys.joy | kb_blue);
            amiga_joystick(usb_joy);
        } else if (joy_changed) {
            amiga_joystick(keys.joy | usb_joy | kb_blue);
        }
        if (pad_changed) {
            amiga_cd32_pad(kb_cd32 | usb_cd32);
        }
        if (mouse_changed) {
            amiga_mouse(dx, dy, (uint8_t)(keys.mouse | usb_buttons | pad_buttons));
        }

        switch (out.cmd) {
            case KEYS_CMD_STATS:
                set_figures(!s_stats_on);
                break;
            case KEYS_CMD_DRAW:
                // auto, 1, 2, 4 and round
                s_draw = s_draw == DRAW_AUTO ? 1 : s_draw == 1 ? 2 : s_draw == 2 ? 4 : DRAW_AUTO;
                if (s_draw == DRAW_AUTO) {
                    notice("draw auto");
                } else {
                    notice("draw 1/%d", s_draw);
                }
                break;
            case KEYS_CMD_VIEW:
                s_view = (view_t)((s_view + 1) % VIEW_COUNT);
                notice("view %s", view_info(s_view)->name);
                break;
            case KEYS_CMD_RESET:
                if (ask(REQ_RESET, 0, 0, 0, 0)) {
                    notice("reset");
                } else {
                    notice("busy: press logo+R again");
                }
                break;
            case KEYS_CMD_NEXT_DISK:
                // The disk after the one in DF0 (below)
                disk_wanted = c->disk_count > 0;
                break;
            case KEYS_CMD_MENU:
                menu_wanted = true;
                menu_by     = TPK_KEYS;
                break;
            case KEYS_CMD_VOLUME_UP:
            case KEYS_CMD_VOLUME_DOWN:
                speaker_set_volume(speaker_get_volume() + (out.cmd == KEYS_CMD_VOLUME_UP ? 5 : -5));
                notice("volume %d", speaker_get_volume());
                break;
            default:
                break;
        }

        if (disk_busy) {
            const int a = answer();
            if (a != ANSWER_NONE) {
                disk_busy = false;
                s_df[0]   = a == ANSWER_OK ? disk_next : -1;  // insert_disk() took the old one out
                make_header();
                if (a == ANSWER_OK) {
                    notice("DF0: %.34s", disk_name(disk_next));
                } else {
                    notice("DF0: cannot use %.30s", disk_name(disk_next));
                }
            }
        } else
#ifndef AMIGA_RELEASE
            if (!autorun_step())
#endif
#ifdef AMIGA_TEST_STATE
            if (!state_test_step())
#endif
        {
            answer();  // (a reset's: nothing to show)
        }
        vcd_hint();
        // Fn+N: the emulation task changes the disk between two frames, one
        // request at a time. While another one is open (Fn+R just before),
        // Fn+N waits here and asks again.
        if (disk_wanted && !disk_busy) {
            const int next = (s_df[0] + 1) % c->disk_count;
            if (ask(REQ_INSERT, 0, next, 0, 0)) {
                disk_wanted = false;
                disk_busy   = true;
                disk_next   = next;
            }
        }

        // (after Fn+N's change, if one is open: the menu shows the drives as they are)
#ifndef AMIGA_RELEASE
        // (a test's save, load or restart is on its way: the menu's own
        // request would take its answer away)
        if (s_auto_busy) {
        } else
#endif
        if (menu_wanted && !disk_busy && !disk_wanted) {
            menu_wanted = false;
            run_menu(queue, &keys, menu_by);
            // The keys were let go for the Amiga when the menu opened: the
            // CD32 pad's buttons and the second fire button on them too
            kb_cd32 = kb_blue = 0;
            s_ports_changed   = true;
        }

        const int64_t now = esp_timer_get_time();
        if (s_notice[0] && now >= s_notice_until) {
            s_notice[0] = '\0';
            box_update();
        }
        measure(now);
    }
}
