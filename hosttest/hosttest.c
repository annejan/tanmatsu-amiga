// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs esp32ami's core on the PC as the app sets it up (an A500, PAL, the
// chosen memory, disks through the read-only guard) and writes:
//   - a hash of each frame's picture and of its sound, and the 68000's PC
//     (HT_HASH=<file>: "<frame> <picture> <sound> <pc>"), to compare builds
//     frame by frame;
//   - the whole picture at chosen frames (HT_SHOTS=f1,f2,... HT_OUT=<prefix>:
//     <prefix>-<frame>.ppm, 720 x 568);
//   - with HT_VIEWS=1 also each view as the panel would show it
//     (<prefix>-<frame>-<view>.ppm, 800 x 480, the PPA's factors as nearest
//     pixels), with HT_OVERLAY=1 the figures box on it.
// Tuned builds (HT_TUNED) also check lever 7d: every frame that is all
// lores, its 360-wide lines against every other pixel of the 720-wide ones.
//
// usage: ht-<build> <kickstart.rom> <frames>
// HT_DF0, HT_DF1 (disk images), HT_CHIP, HT_SLOW (KB: 512 and 512),
// HT_LMB=<frame>[,<frame>...] (the left mouse button down for 5 frames there),
// AMI_TIME (the clock's start, for runs that must match),
// HT_RESTART=<frame>:<kickstart.rom>:<chip KB>:<slow KB> (before that frame,
// the machine set up again as the menu's restart does it: amiga_init() with
// the other Kickstart and memory, the disks left in their drives).

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amiga.h"
#include "overlay.h"
#include "stats.h"
#include "views.h"

#define PIC_W 720

// The core's host build calls this for its write watch (AMI_WATCH), which
// this front end does not set
void ami_host_watch_hit(uint32_t addr, int bytes, uint32_t value);
void ami_host_watch_hit(uint32_t addr, int bytes, uint32_t value) {
    (void)addr;
    (void)bytes;
    (void)value;
}

static uint8_t* load(const char* path, uint32_t* size) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "can't read %s\n", path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* data = malloc((size_t)n);
    if (data == NULL || fread(data, 1, (size_t)n, f) != (size_t)n) {
        fprintf(stderr, "can't read %s\n", path);
        exit(1);
    }
    fclose(f);
    *size = (uint32_t)n;
    return data;
}

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const uint8_t* p = data;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * 0x100000001b3ull;
    }
    return h;
}

static void write_ppm(const char* path, const uint16_t* px, int w, int h) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        fprintf(stderr, "can't write %s\n", path);
        exit(1);
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint16_t c      = px[i];
        uint8_t  rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63),
                           (uint8_t)((c & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static bool want(const char* list, unsigned frame) {
    for (const char* p = list; p && *p;) {
        if (strtoul(p, NULL, 10) == frame) {
            return true;
        }
        p = strchr(p, ',');
        p = p ? p + 1 : NULL;
    }
    return false;
}

#ifdef HT_TUNED
static bool s_lores_frame;
static void line_lores(int y, uint16_t* dst) {
    amiga_render_line_rgb565_lores(y, dst);
}
#endif

// A view as the panel shows it: the source picture scaled to the panel by
// nearest pixels (the PPA filters; this only places)
static void panel_picture(view_t v, bool lores, const uint16_t* src, uint16_t* panel) {
    view_layout_t l;
    view_layout(v, lores, &l);
    memset(panel, 0, VIEW_PANEL_W * VIEW_PANEL_H * sizeof(uint16_t));
    for (int y = 0; y < l.out_h; y++) {
        int sy = (int)(y / l.scale_y);
        for (int x = 0; x < l.out_w; x++) {
            int sx = (int)(x / l.scale_x);
            panel[(l.out_y + y) * VIEW_PANEL_W + l.out_x + x] = src[sy * l.src_w + sx];
        }
    }
}

// An environment variable that is there and not empty
static bool set(const char* name) {
    const char* v = getenv(name);
    return v != NULL && v[0] != '\0';
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <kickstart.rom> <frames>\n", argv[0]);
        return 1;
    }
    const int   frames  = atoi(argv[2]);
    const char* shots   = getenv("HT_SHOTS");
    const char* out     = getenv("HT_OUT") ? getenv("HT_OUT") : "shot";
    const bool  views   = set("HT_VIEWS");
    const bool  overlay = set("HT_OVERLAY");
    FILE*       hashes  = getenv("HT_HASH") ? fopen(getenv("HT_HASH"), "w") : NULL;

    amiga_config_t cfg = {0};
    cfg.model          = AMIGA_A500;
    cfg.chip_size      = (uint32_t)(getenv("HT_CHIP") ? atoi(getenv("HT_CHIP")) : 512) * 1024;
    cfg.slow_size      = (uint32_t)(getenv("HT_SLOW") ? atoi(getenv("HT_SLOW")) : 512) * 1024;
    cfg.ecs            = cfg.chip_size > 512 * 1024;  // 1 MB of chip RAM needs the ECS Agnus (as the app)
    cfg.chip           = calloc(1, cfg.chip_size);
    cfg.slow           = cfg.slow_size ? calloc(1, cfg.slow_size) : NULL;
    cfg.kickstart      = load(argv[1], &cfg.kickstart_size);
    cfg.rom            = malloc(cfg.kickstart_size);
    int major = 0, minor = 0;
    if (!amiga_kickstart_version(cfg.kickstart, cfg.kickstart_size, &major, &minor)) {
        fprintf(stderr, "not a Kickstart: %s\n", argv[1]);
        return 1;
    }
    if (!amiga_init(&cfg)) {
        fprintf(stderr, "amiga_init failed\n");
        return 1;
    }
    printf("Kickstart %d.%d, %lu KB chip, %lu KB slow, ECS %d\n", major, minor,
           (unsigned long)cfg.chip_size / 1024, (unsigned long)cfg.slow_size / 1024, cfg.ecs);
    for (int d = 0; d < 2; d++) {
        const char* path = getenv(d ? "HT_DF1" : "HT_DF0");
        if (path == NULL) {
            continue;
        }
        if (!amiga_floppy_insert(d, path)) {
            fprintf(stderr, "DF%d: can't use %s\n", d, path);
            return 1;
        }
        printf("DF%d: %s write protected %s\n", d, path, amiga_floppy_write_protected(d) ? "yes" : "NO");
        // The guard must refuse every way of writing the image
        static const char* const modes[] = {"r+b", "wb", "ab", "w+b", "a+", "r+"};
        int refused = 0;
        for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
            FILE* f = fopen(path, modes[m]);
            if (f == NULL && errno == EROFS) {
                refused++;
            } else if (f != NULL) {
                fclose(f);
            }
        }
        printf("DF%d: %d of 6 write modes refused\n", d, refused);
    }
    amiga_audio_enable(true);

    static uint16_t pic[1440 * AMIGA_SCREEN_HEIGHT];
    static uint16_t src[VIEW_SRC_MAX_W * VIEW_SRC_MAX_H];
    static uint16_t tmp[1440];
    static uint16_t panel[VIEW_PANEL_W * VIEW_PANEL_H];
    static int16_t  snd[4096 * 2];
    static overlay_t box;
#ifdef HT_TUNED
    unsigned long lores_frames = 0, lores_bad = 0;
#endif

    if (overlay) {
        // Figures from two made-up snapshots: shows the box's place and size
        stats_counters_t a = {0}, b = {0};
        b.t_us = 5000000; b.frames = 250; b.emu_us = 3100000; b.frame_max_us = 18200; b.pics = 250;
        b.render_us = 1500000; b.ppa_us = 2000000; b.blit_us = 25000; b.flipwait_us = 800000;
        b.sndbuf_min = 1210;
        stats_state_t s = {.hz = 50, .draw = 1, .view = "pal", .int_free = 280000, .int_big = 120000,
                           .int_min = 250000, .psram_free = 20000000, .stk_emu = 8000, .stk_pres = 5000,
                           .stk_snd = 2000, .stk_keys = 5000, .stk_usb = -1, .stk_hid = -1, .stk_log = -1,
                           .stk_watch = -1, .pc = 0xfc0f94, .df0_reads = 123};
        char rows[OVERLAY_ROWS][OVERLAY_COLS + 1];
        int  n = stats_rows(rows, &a, &b, &s);
        const char* lines[OVERLAY_ROWS];
        for (int i = 0; i < n; i++) {
            lines[i] = rows[i];
        }
        overlay_draw(&box, lines, n);
    }

    const char* lmb = getenv("HT_LMB");
    int         lmb_left = 0;
    // The restart (port.c, start_machine()): the most memory allocated once
    int         restart_at = 0;
    char        restart_rom[400] = "";
    unsigned    restart_chip = 0, restart_slow = 0;
    if (getenv("HT_RESTART") &&
        sscanf(getenv("HT_RESTART"), "%d:%399[^:]:%u:%u", &restart_at, restart_rom, &restart_chip, &restart_slow) != 4) {
        fprintf(stderr, "HT_RESTART=<frame>:<rom>:<chip KB>:<slow KB>\n");
        return 1;
    }
    for (int f = 1; f <= frames; f++) {
        if (f == restart_at) {
            uint32_t size = 0;
            free((void*)cfg.kickstart);
            cfg.kickstart = load(restart_rom, &size);
            cfg.kickstart_size = size;
            cfg.rom            = realloc(cfg.rom, size);
            free(cfg.chip);
            free(cfg.slow);
            cfg.chip_size = restart_chip * 1024;
            cfg.slow_size = restart_slow * 1024;
            cfg.ecs       = cfg.chip_size > 512 * 1024;
            cfg.chip      = calloc(1, cfg.chip_size);
            cfg.slow      = cfg.slow_size ? calloc(1, cfg.slow_size) : NULL;
            if (!amiga_init(&cfg)) {
                fprintf(stderr, "restart: amiga_init failed\n");
                return 1;
            }
            printf("restart at frame %d: %s, %u KB chip, %u KB slow\n", f, restart_rom, restart_chip, restart_slow);
        }
        if (want(lmb, (unsigned)f)) {
            lmb_left = 5;
            amiga_mouse(0, 0, 1);
        } else if (lmb_left > 0 && --lmb_left == 0) {
            amiga_mouse(0, 0, 0);
        }
        amiga_run_frame();
        // The sound, as the speaker task would take it
        uint64_t sh = 0xcbf29ce484222325ull;
        for (int pending; (pending = amiga_audio_pending()) > 0;) {
            int n = pending > 4096 ? 4096 : pending;
            n     = amiga_audio_render(snd, n);
            if (n <= 0) {
                break;
            }
            sh = fnv(sh, snd, (size_t)n * 2 * sizeof(int16_t));
        }
        // The picture, as the presenter would take it
        amiga_screen_signature();
        const int w = amiga_screen_width(), h = amiga_screen_height();
        for (int y = 0; y < h; y++) {
            amiga_render_line_rgb565(y, pic + (size_t)y * w);
        }
        uint64_t ph = fnv(0xcbf29ce484222325ull, pic, (size_t)w * h * sizeof(uint16_t));
#ifdef HT_TUNED
        s_lores_frame = amiga_screen_lores();
        if (s_lores_frame) {
            lores_frames++;
            for (int y = 0; y < h; y++) {
                amiga_render_line_rgb565_lores(y, tmp);
                for (int x = 0; x < PIC_W / 2; x++) {
                    if (tmp[x] != pic[(size_t)y * w + 2 * x] || pic[(size_t)y * w + 2 * x] != pic[(size_t)y * w + 2 * x + 1]) {
                        lores_bad++;
                        break;
                    }
                }
            }
        }
#endif
        if (hashes) {
            amiga_status_t now;
            amiga_get_status(&now);
            fprintf(hashes, "%d %016llx %016llx %06lx\n", f, (unsigned long long)ph, (unsigned long long)sh,
                    (unsigned long)now.pc);
        }
        if (want(shots, (unsigned)f)) {
            char path[512];
            snprintf(path, sizeof(path), "%s-%05d.ppm", out, f);
            write_ppm(path, pic, w, h);
            for (int v = 0; views && v < VIEW_COUNT; v++) {
                bool lores = false;
#ifdef HT_TUNED
                lores = s_lores_frame && !overlay && view_info((view_t)v)->lores_ok;
                view_render((view_t)v, lores, w, lores ? line_lores : amiga_render_line_rgb565, src, tmp);
#else
                view_render((view_t)v, false, w, amiga_render_line_rgb565, src, tmp);
#endif
                view_layout_t l;
                view_layout((view_t)v, lores, &l);
                if (overlay) {
                    overlay_put(&box, src, l.src_w, l.src_h, 8, 4);
                }
                panel_picture((view_t)v, lores, src, panel);
                snprintf(path, sizeof(path), "%s-%05d-%d%s.ppm", out, f, v, view_info((view_t)v)->name);
                write_ppm(path, panel, VIEW_PANEL_W, VIEW_PANEL_H);
            }
        }
    }
    amiga_status_t st;
    amiga_get_status(&st);
    amiga_floppy_status_t fl;
    amiga_floppy_status(&fl);
    // The app never flushes; a forced flush must still leave the images alone
    amiga_floppy_flush();
    for (int d = 0; d < 2; d++) {
        amiga_floppy_eject(d);
    }
    printf("end: frame %lu pc %06lx halted %d df0 reads %lu", (unsigned long)st.frames, (unsigned long)st.pc, st.halted,
           (unsigned long)fl.reads[0]);
#ifdef HT_TUNED
    printf(" lores frames %lu, lines wrong %lu", lores_frames, lores_bad);
#endif
    printf("\n");
    if (hashes) {
        fclose(hashes);
    }
    return 0;
}
