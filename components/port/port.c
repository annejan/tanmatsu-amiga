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
//                                   the menu ask (a disk, a reset, a restart)
//                                   and the pause while the menu is open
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

#include "port.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "amiga.h"
#include "bsp/device.h"
#include "bsp/input.h"
#include "crashlog.h"
#include "drawrate.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "keys.h"
#include "menu.h"
#include "overlay.h"
#include "panel.h"
#include "sdlog.h"
#include "settings.h"
#include "speaker.h"
#include "stats.h"
#include "usb_hid.h"
#include "views.h"

static char const TAG[] = "port";

// keys.c knows the BSP's scancodes by number (it is plain C, for the host test)
_Static_assert(KEYS_SC_FN == BSP_INPUT_SCANCODE_FN, "Fn scancode");
_Static_assert(KEYS_SC_SPACE == BSP_INPUT_SCANCODE_SPACE, "space scancode");
_Static_assert(KEYS_SC_RELEASE == BSP_INPUT_SCANCODE_RELEASE_MODIFIER, "release bit");
_Static_assert(KEYS_SC_LOGO == BSP_INPUT_SCANCODE_ESCAPED_LEFTMETA, "logo key scancode");
// The menu's picture fits the panel at factor 1
_Static_assert(MENU_W <= VIEW_PANEL_W && MENU_H <= VIEW_PANEL_H, "menu size");

#define ROM_MAX         (512 * 1024)
#define CHIP_MAX_KB     1024
#define SLOW_MAX_KB     512
#define SOUND_AHEAD     (AMIGA_AUDIO_HZ / 25)  // frames of sound to keep waiting: two video frames
#define SOUND_STALL_US  1000000                // the codec took nothing this long: pace by the timer
#define LINE_US         5000000                // the measured line
#define ROWS_US         1000000                // the figures on screen
#define NOTICE_US       3000000
#define PICFAIL_SLEEP   pdMS_TO_TICKS(20)
#define STOP_WAIT_MS    1000                   // the emulation and the presenter stop for the menu
#define ANSWER_WAIT_MS  10000                  // a disk or a restart done by the emulation task

const port_memory_t port_memory[PORT_MEMORY_COUNT] = {
    {"512 KB chip + 512 KB slow (A500)", 512, 512},
    {"1 MB chip (ECS Agnus)", 1024, 0},
    {"1 MB chip + 512 KB slow (ECS Agnus)", 1024, 512},
};

int port_memory_find(int chip_kb, int slow_kb) {
    for (int i = 0; i < PORT_MEMORY_COUNT; i++) {
        if ((int)port_memory[i].chip_kb == chip_kb && (int)port_memory[i].slow_kb == slow_kb) {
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
static uint32_t       s_rom_size;
static int            s_ks_major, s_ks_minor;

// The configuration, and what the user has chosen since
static const port_config_t* s_conf;
static int                  s_df[2];
static int                  s_kick_index;
static int                  s_memory;

// What the presenter is asked to do
static volatile view_t   s_view = VIEW_PAL;
static volatile int      s_draw = DRAW_AUTO;  // the setting: DRAW_AUTO, 1, 2, 4
static volatile int      s_draw_now = 1;      // the rate in use (auto: drawrate.c's)
static volatile int      s_auto_now = 1;      // what auto uses now (with a fixed rate: 1, where auto starts)
static volatile bool     s_redraw;  // draw the next picture even if it is the same
static volatile bool     s_quit;
static volatile bool     s_sound;          // the speaker runs
static volatile bool     s_timer_pacing;
static volatile uint32_t s_frames;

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
typedef enum { REQ_NONE, REQ_INSERT, REQ_EJECT, REQ_RESET, REQ_RESTART } req_t;
enum { ANSWER_NONE, ANSWER_OK, ANSWER_FAILED };
static int  s_req = REQ_NONE;
static int  s_answer;
static int  s_req_drive, s_req_index, s_req_kick, s_req_memory;
static char s_req_message[64];  // why a restart failed (for the menu's note line)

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

// ---- Names ----

static const char* base_name(const char* path) {
    const char* slash = path ? strrchr(path, '/') : NULL;
    return slash ? slash + 1 : (path ? path : "-");
}

static const char* disk_name(int index) {
    return index >= 0 && index < s_conf->disk_count ? base_name(s_conf->disks[index]) : "";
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
    // The A1200's and A4000's ROMs need a 68020; this build has a 68000 only
    if ((major == 39 && minor == 106) || (major == 40 && (minor == 68 || minor == 70)) ||
        (major == 40 && minor == 60)) {
        snprintf(message, len, "Kickstart %d.%d is for an A1200, A4000\nor CD32: it needs a 68020.\n\nThis app is an A500 with a 68000.",
                 major, minor);
        snprintf(s_kick_why, sizeof(s_kick_why), "Kickstart %d.%d needs a 68020: not an A500's.", major, minor);
        return false;
    }
    memcpy(s_kick, s_load, n);
    s_rom_size = (uint32_t)n;
    s_ks_major = major;
    s_ks_minor = minor;
    return true;
}

// ---- Disks: read only, always ----

// The image goes in only when the drive reports it write protected: the
// link's guard (rofiles.c) refuses to open an image for writing, so
// esp32ami opens it read-only and protects the disk. Anything else is
// taken out again. No call here writes to a disk image.
static bool insert_disk(int drive, const char* path) {
    if (!amiga_floppy_insert(drive, path)) {
        ESP_LOGW(TAG, "DF%d: cannot use %s", drive, path);
        return false;
    }
    if (!amiga_floppy_write_protected(drive)) {
        ESP_LOGE(TAG, "DF%d: %s is writable, taken out", drive, path);
        amiga_floppy_eject(drive);
        return false;
    }
    ESP_LOGI(TAG, "DF%d: %s (write protected)", drive, path);
    return true;
}

// ---- The machine ----

// Sets s_cfg up for memory choice `memory` and the Kickstart in s_kick,
// and (again) starts the machine. The disks stay in their drives.
static bool start_machine(int memory) {
    const port_memory_t* m = &port_memory[memory];
    s_cfg.model            = AMIGA_A500;
    s_cfg.ecs              = m->chip_kb > 512;  // 1 MB of chip RAM needs the ECS Agnus
    s_cfg.chip_size        = m->chip_kb * 1024;
    s_cfg.slow_size        = m->slow_kb * 1024;
    s_cfg.slow             = m->slow_kb ? s_slow : NULL;
    s_cfg.kickstart        = s_kick;
    s_cfg.kickstart_size   = s_rom_size;
    s_cfg.rom              = s_rom;
    if (!amiga_init(&s_cfg)) {
        return false;
    }
    s_memory = memory;
    ESP_LOGI(TAG, "Amiga: Kickstart %d.%d, %s", s_ks_major, s_ks_minor, m->name);
    return true;
}

// What the keys and the menu asked (emulation task, between two frames).
// True when it did something.
static bool serve(void) {
    const int req = __atomic_load_n(&s_req, __ATOMIC_ACQUIRE);
    if (req == REQ_NONE) {
        return false;
    }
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
        case REQ_RESTART: {
            // The menu shows the short reason (s_kick_why); the long one goes to the log
            const char* path = s_conf->kicks[s_req_kick];
            char        why[160];
            ok = s_req_kick == s_kick_index || port_check_kickstart(path, why, sizeof(why));
            if (!ok) {
                ESP_LOGW(TAG, "restart: %s", why);
                snprintf(s_req_message, sizeof(s_req_message), "%s", s_kick_why);
            } else {
                ok = start_machine(s_req_memory);
                if (!ok) {
                    snprintf(s_req_message, sizeof(s_req_message), "The Amiga could not be set up.");
                }
            }
            if (ok) {
                s_kick_index = s_req_kick;
            }
            break;
        }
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

    while (!s_quit) {
        if (serve()) {
            next = esp_timer_get_time();  // that took a while: no catching up
        }
        if (s_pause) {
            // The menu: stand still between two frames until it closes,
            // and do what it asks meanwhile
            s_paused = true;
            while (s_pause && !s_quit) {
                serve();
                crashlog_progress();  // the stall watch: standing still on purpose
                vTaskDelay(pdMS_TO_TICKS(5));
            }
            s_paused = false;
            next     = esp_timer_get_time();
            taken    = speaker_taken();
            taken_at = next;
            draw_auto_restart(&autodraw);  // the time it stood still does not count
            continue;
        }
        const int64_t t0 = esp_timer_get_time();
        amiga_run_frame();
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
    uint32_t last_sig = 0, last_frame = 0, drawn_frame = 0;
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
        if (frame - drawn_frame < (uint32_t)s_draw_now && !redraw) {
            continue;
        }
        drawn_frame        = frame;
        const uint32_t sig = amiga_screen_signature();
        if (sig == last_sig && !redraw) {
            portENTER_CRITICAL(&s_mux);
            s_cnt.same++;
            portEXIT_CRITICAL(&s_mux);
            continue;
        }
        s_redraw                 = false;
        const view_t       view  = s_view;
        const bool         box   = s_box_shown;
        const bool         lores = !box && view_info(view)->lores_ok && amiga_screen_lores();
        view_layout_t      layout;
        view_layout(view, lores, &layout);

        const int64_t t0 = esp_timer_get_time();
        view_render(view, lores, amiga_screen_width(), lores ? amiga_render_line_rgb565_lores : amiga_render_line_rgb565,
                    s_src, s_tmp);
        if (box && xSemaphoreTake(s_box_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
            overlay_put(s_box, s_src, layout.src_w, layout.src_h, 8, 4);
            xSemaphoreGive(s_box_lock);
        }
        const int64_t t1 = esp_timer_get_time();
        panel_times_t times;
        esp_err_t     res = panel_present(s_src, &layout, &times);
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
    s->int_big      = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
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
             "# amiga500 " APP_VERSION " %s kick=%s ks=%d.%d chip=%lu slow=%lu ecs=%d df0=%s df1=%s sound=%d hz=%d",
             s_conf->build, base_name(s_conf->kicks[s_kick_index]), s_ks_major, s_ks_minor,
             (unsigned long)port_memory[s_memory].chip_kb, (unsigned long)port_memory[s_memory].slow_kb, s_cfg.ecs,
             s_df[0] >= 0 ? disk_name(s_df[0]) : "-", s_df[1] >= 0 ? disk_name(s_df[1]) : "-", s_sound,
             amiga_screen_hz());
    s_header_written = false;
    ESP_LOGI(TAG, "%s", s_header);
}

static void append_figures(const char* line) {
    FILE* f = fopen(PORT_FIGURES, "a");
    if (f != NULL) {
        if (!s_header_written) {
            s_header_written = true;
            fputs(s_header, f);
            fputc('\n', f);
        }
        fputs(line, f);
        fputc('\n', f);
        fclose(f);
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
        append_figures(line);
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
    settings_t s;
    settings_defaults(&s);
    snprintf(s.kick, sizeof(s.kick), "%s", base_name(s_conf->kicks[s_kick_index]));
    snprintf(s.df0, sizeof(s.df0), "%s", disk_name(s_df[0]));
    snprintf(s.df1, sizeof(s.df1), "%s", disk_name(s_df[1]));
    s.chip_kb = (int)port_memory[s_memory].chip_kb;
    s.slow_kb = (int)port_memory[s_memory].slow_kb;
    snprintf(s.view, sizeof(s.view), "%s", view_info(s_view)->name);
    s.draw   = s_draw;
    s.volume = speaker_get_volume();
    if (!settings_save(&s, PORT_SETTINGS)) {
        ESP_LOGW(TAG, "cannot write %s", PORT_SETTINGS);
    }
}

// ---- Leaving ----

static void leave(void) {
    ESP_LOGI(TAG, "back to the launcher");
    save_settings();
    s_quit = true;
    for (int i = 0; i < 100 && !(s_emu_done && s_pres_done); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    speaker_stop();
    usb_hid_stop();
#ifndef AMIGA_RELEASE
    sdlog_stop();
#endif
    bsp_device_restart_to_launcher();
}

// ---- Requests to the emulation task ----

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

// ---- The menu ----

static menu_t       s_menu;
static const char*  s_disk_names[PORT_MAX_FILES];
static const char*  s_kick_names[PORT_MAX_FILES];
static const char*  s_memory_names[PORT_MEMORY_COUNT];
static const char*  s_view_names[VIEW_COUNT];
static int64_t      s_power_at;  // the last press of the power button

static void menu_show(void) {
    static const view_layout_t layout = {
        .src_w   = MENU_W,
        .src_h   = MENU_H,
        .scale_x = 1.0f,
        .scale_y = 1.0f,
        .out_w   = MENU_W,
        .out_h   = MENU_H,
        .out_x   = (VIEW_PANEL_W - MENU_W) / 2,
        .out_y   = (VIEW_PANEL_H - MENU_H) / 2,
    };
    menu_draw(&s_menu, s_menu_pic);
    panel_times_t times;
    if (panel_present(s_menu_pic, &layout, &times) != ESP_OK) {
        ESP_LOGW(TAG, "the menu could not be shown");
    }
}

static bool wait_flag(volatile bool* flag) {
    for (int ms = 0; ms < STOP_WAIT_MS && !*flag; ms += 2) {
        if (flag == &s_held) {
            xTaskNotifyGive(s_pres_task);
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    return *flag;
}

// Maps a key of the BSP's to the menu's; false for others
static bool menu_key_of(const bsp_input_event_t* e, menu_key_t* key) {
    if (e->type != INPUT_EVENT_TYPE_NAVIGATION || !e->args_navigation.state) {
        return false;
    }
    switch (e->args_navigation.key) {
        case BSP_INPUT_NAVIGATION_KEY_UP: *key = MENU_KEY_UP; return true;
        case BSP_INPUT_NAVIGATION_KEY_DOWN: *key = MENU_KEY_DOWN; return true;
        case BSP_INPUT_NAVIGATION_KEY_LEFT: *key = MENU_KEY_LEFT; return true;
        case BSP_INPUT_NAVIGATION_KEY_RIGHT: *key = MENU_KEY_RIGHT; return true;
        case BSP_INPUT_NAVIGATION_KEY_RETURN:
        case BSP_INPUT_NAVIGATION_KEY_SPACE_L:
        case BSP_INPUT_NAVIGATION_KEY_SPACE_M:
        case BSP_INPUT_NAVIGATION_KEY_SPACE_R: *key = MENU_KEY_ENTER; return true;
        case BSP_INPUT_NAVIGATION_KEY_ESC:
        case BSP_INPUT_NAVIGATION_KEY_BACKSPACE: *key = MENU_KEY_ESC; return true;
        default: return false;
    }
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

// The menu: the Amiga stands still (between two frames, sound silent, the
// presenter held) until it closes. Returns after "back to the Amiga";
// "leave" does not return.
static void run_menu(QueueHandle_t queue, keys_t* keys) {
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
    amiga_mouse(0, 0, 0);

    menu_t* m  = &s_menu;
    m->df[0]   = s_df[0];
    m->df[1]   = s_df[1];
    m->kick    = s_kick_index;
    m->memory  = s_memory;
    m->view    = s_view;
    m->draw    = s_draw;
    m->draw_now = s_auto_now;  // shown when the menu chooses auto
    m->volume  = speaker_get_volume();
    m->figures = s_stats_on;
    menu_open(m);
    menu_show();
    // What came while the Amiga stopped and the menu was drawn (or while
    // the app started): a second press of the power button leaves, as
    // "twice"; other keys were meant for the Amiga, not for the menu
    if (queue != NULL) {
        bsp_input_event_t event;
        while (xQueueReceive(queue, &event, 0) == pdTRUE) {
            if (power_pressed(&event)) {
                leave();
                return;
            }
            follow_fn(keys, &event);
        }
    }

    bool open = true;
    while (open) {
        bsp_input_event_t event;
        if (queue == NULL || xQueueReceive(queue, &event, pdMS_TO_TICKS(1000)) != pdTRUE) {
            continue;
        }
        if (power_pressed(&event)) {
            leave();
            return;
        }
        follow_fn(keys, &event);
        if (event.type == INPUT_EVENT_TYPE_NAVIGATION && event.args_navigation.state &&
            (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ||
             event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_DOWN)) {
            speaker_set_volume(speaker_get_volume() +
                               (event.args_navigation.key == BSP_INPUT_NAVIGATION_KEY_VOLUME_UP ? 5 : -5));
            m->volume = speaker_get_volume();
            menu_show();
            continue;
        }
        menu_key_t key;
        if (!menu_key_of(&event, &key)) {
            continue;
        }
        const menu_action_t a = menu_key(m, key);
        switch (a.what) {
            case MENU_DO_CLOSE:
                open = false;
                break;
            case MENU_DO_LEAVE:
                leave();
                return;
            case MENU_DO_RESET:
                if (ask(REQ_RESET, 0, 0, 0, 0) && wait_answer() == ANSWER_OK) {
                    notice("reset");
                    open = false;
                } else {
                    menu_note(m, "The Amiga does not answer.");
                }
                break;
            case MENU_DO_INSERT:
            case MENU_DO_EJECT: {
                const bool insert = a.what == MENU_DO_INSERT;
                const int  got = ask(insert ? REQ_INSERT : REQ_EJECT, a.drive, a.index, 0, 0) ? wait_answer() : ANSWER_NONE;
                if (got == ANSWER_OK) {
                    s_df[a.drive]  = insert ? a.index : -1;
                    m->df[a.drive] = s_df[a.drive];
                    make_header();
                    if (insert) {
                        notice("DF%d: %.34s", a.drive, disk_name(a.index));
                    } else {
                        notice("DF%d: empty", a.drive);
                    }
                    open = false;
                } else if (got == ANSWER_FAILED) {
                    // insert_disk() took the old disk out
                    s_df[a.drive]  = -1;
                    m->df[a.drive] = -1;
                    make_header();
                    menu_note(m, "DF%d: cannot use %.30s", a.drive, disk_name(a.index));
                } else {
                    menu_note(m, "The Amiga does not answer.");
                }
                break;
            }
            case MENU_DO_RESTART: {
                menu_note(m, "Starting the Amiga again...");
                menu_show();
                const int got = ask(REQ_RESTART, 0, 0, a.kick, a.memory) ? wait_answer() : ANSWER_NONE;
                if (got == ANSWER_OK) {
                    m->kick   = s_kick_index;
                    m->memory = s_memory;
                    make_header();
                    notice("Kickstart %d.%d, %.24s", s_ks_major, s_ks_minor, port_memory[s_memory].name);
                    open = false;
                } else if (got == ANSWER_FAILED) {
                    menu_note(m, "%s", s_req_message);
                } else {
                    menu_note(m, "The Amiga does not answer.");
                }
                break;
            }
            case MENU_DO_VIEW:
                s_view = (view_t)m->view;
                break;
            case MENU_DO_DRAW:
                s_draw = m->draw;
                break;
            case MENU_DO_VOLUME:
                speaker_set_volume(m->volume);
                break;
            case MENU_DO_FIGURES:
                set_figures(m->figures);
                break;
            default:
                break;
        }
        if (open) {
            menu_show();
        }
    }

    save_settings();
    // "Twice" is a quick double press only: power soon after the menu
    // closes opens it again
    s_power_at = 0;
    s_hold     = false;
    speaker_pause(false);
    s_pause  = false;
    s_redraw = true;  // the Amiga's picture again at once
    xTaskNotifyGive(s_pres_task);
    restart_periods();
    ESP_LOGI(TAG, "menu closed");
}

// ---- Running ----

static void* psram_alloc(size_t n) {
    return heap_caps_aligned_calloc(16, 1, n, MALLOC_CAP_SPIRAM);
}

void port_run(const port_config_t* c, char* message, size_t len) {
    s_conf       = c;
    s_kick_index = c->kick;
    s_df[0]      = c->df0;
    s_df[1]      = c->df1;
    if (s_rom_size == 0 && !port_check_kickstart(c->kicks[c->kick], message, len)) {
        return;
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
    s_menu_pic          = panel_alloc_source();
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

    // Disks before the first frame
    for (int d = 0; d < 2; d++) {
        if (s_df[d] >= 0 && !insert_disk(d, c->disks[s_df[d]])) {
            notice("DF%d: cannot use %.30s", d, disk_name(s_df[d]));
            s_df[d] = -1;
        }
    }

    s_view = c->view >= 0 && c->view < VIEW_COUNT ? (view_t)c->view : VIEW_PAL;
    s_draw = c->draw == 1 || c->draw == 2 || c->draw == 4 ? c->draw : DRAW_AUTO;
    speaker_set_volume(c->volume);
    save_settings();  // what the user chose at the start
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
    for (int i = 0; i < PORT_MEMORY_COUNT; i++) {
        s_memory_names[i] = port_memory[i].name;
    }
    for (int i = 0; i < VIEW_COUNT; i++) {
        s_view_names[i] = view_info((view_t)i)->name;
    }
    s_menu.disks        = s_disk_names;
    s_menu.disk_count   = c->disk_count < PORT_MAX_FILES ? c->disk_count : PORT_MAX_FILES;
    s_menu.kicks        = s_kick_names;
    s_menu.kick_count   = c->kick_count < PORT_MAX_FILES ? c->kick_count : PORT_MAX_FILES;
    s_menu.memories     = s_memory_names;
    s_menu.memory_count = PORT_MEMORY_COUNT;
    s_menu.views        = s_view_names;
    s_menu.view_count   = VIEW_COUNT;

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
    uint8_t usb_joy = 0, usb_buttons = 0;
    bool    disk_wanted = false;  // Fn+N, not asked yet (another request was open)
    bool    disk_busy   = false;  // Fn+N asked the emulation task, not answered yet
    int     disk_next   = -1;
    bool    menu_wanted = false;  // the power button, Fn+M or Fn+Esc

    restart_periods();

    for (;;) {
        bsp_input_event_t event;
        keys_out_t        out = {0};
        bool              got = queue != NULL && xQueueReceive(queue, &event, pdMS_TO_TICKS(10)) == pdTRUE;
        if (queue == NULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (got) {
            switch (event.type) {
                case INPUT_EVENT_TYPE_SCANCODE:
                    keys_scancode(&keys, (uint32_t)event.args_scancode.scancode, &out);
                    break;
                case INPUT_EVENT_TYPE_NAVIGATION: {
                    const bool d = event.args_navigation.state;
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
                    // The power button: the menu; twice in a short time: leave
                    if (power_pressed(&event)) {
                        if (menu_power(esp_timer_get_time(), &s_power_at, false)) {
                            leave();
                            return;
                        }
                        menu_wanted = true;
                    }
                    break;
                default:
                    break;
            }
        }
        for (int i = 0; i < out.n; i++) {
            amiga_key(out.code[i], out.down[i]);
        }
        bool joy_changed   = out.joy_changed;
        bool mouse_changed = out.mouse_changed;
        int  dx = 0, dy = 0;
        if (usb_hid_poll_mouse(&dx, &dy, &usb_buttons)) {
            mouse_changed = true;
        }
        if (usb_hid_poll_pad(&usb_joy)) {
            joy_changed = true;
        }
        if (joy_changed) {
            amiga_joystick(keys.joy | usb_joy);
        }
        if (mouse_changed) {
            amiga_mouse(dx, dy, (uint8_t)(keys.mouse | usb_buttons));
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
        } else {
            answer();  // (a reset's: nothing to show)
        }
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
        if (menu_wanted && !disk_busy && !disk_wanted) {
            menu_wanted = false;
            run_menu(queue, &keys);
        }

        const int64_t now = esp_timer_get_time();
        if (s_notice[0] && now >= s_notice_until) {
            s_notice[0] = '\0';
            box_update();
        }
        measure(now);
    }
}
