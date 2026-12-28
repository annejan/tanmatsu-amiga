// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs esp32ami's core on the PC as the app sets it up (an A500, PAL, the
// chosen memory, disks through the read-only guard) and writes:
//   - a hash of each frame's picture and of its sound, and the 68000's PC
//     (HT_HASH=<file>: "<frame> <picture> <sound> <pc>"), to compare builds;
//     HT_PCM=<file>: the sound itself, 44100 Hz stereo, 16 bits, no header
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
// HT_MODEL=1200 (the A1200: 68EC020, AGA; builds without AMI_68000_ONLY),
// HT_DF0, HT_DF1 (disk images), HT_CHIP, HT_SLOW, HT_FAST (KB: 512, 512 and 0;
// fast RAM is the autoconfig board at $200000),
// HT_NEWHD=<path>:<MB> (a blank hard disk image made first), HT_HD0, HT_HD1
// (hard disk images, inserted after amiga_init(): written in place;
// HT_HDRO=1: opened as the menu's "HD writes: off" does, write protected),
// HT_FDWRITE=1 (the menu's "FD writes: on": .adf disks open writable, and
// what the Amiga wrote goes to the file at the end),
// HT_KEY=<frame>:<Amiga key code>[,...] (that key down for 5 frames there),
// HT_PANEL=<frame>:<button> (the CDTV's front panel: 0 stop, 1 play/pause, 2 back, 3 forward),
// HT_LMB=<frame>[,<frame>...] (the left mouse button down for 5 frames there),
// HT_MOUSE=<frame>:<dx>:<dy>:<frames> (the mouse goes dx and dy counts on
// each of that many frames from that frame on),
// HT_CDTV=<the CDTV's extended ROM> (with HT_CD: the CDTV; HT_CDTVLOG: the
// drive's last command and sector each 250 frames),
// HT_FMV=<cd32fmv.rom> (with HT_CD: the CD32's FMV card; HT_FMVLOG: its
// counts each 250 frames),
// HT_CDSWAP=<frame>:<.cue> (another disc at that frame, as the menu's CD row; nothing after the colon: none),
// HT_PAD=<frame>:<joy>:<cd32>[,...] (the pad in port 2: AMIGA_JOY_* and
// AMIGA_CD32_* bits held for 5 frames from there; CD32 builds),
// AMI_TIME (the clock's start, for runs that must match),
// HT_RESTART=<frame>:<kickstart.rom>:<chip KB>:<slow KB>[:<fast KB>] (before that frame,
// the machine set up again as the menu's restart does it: amiga_init() with
// the other Kickstart and memory, the disks left in their drives).
// The app's build (HT_STATES, patch 41) also has save states:
// HT_SAVE=<frame>[,<frame>...] HT_STATE=<prefix> (saved after those frames
// to <prefix>-<frame>.ast), HT_LOAD=<file> (loaded before the first frame:
// the frames go on from the saved one), HT_LOADAT=<frame>:<file> (loaded
// into the running machine before that frame, the same way). HT_GOON=1: a
// state that is refused is said and the run goes on (statelayout.sh: the
// machine must be as it was). HT_LAYOUT=1: only prints the state's version
// and the lengths of its sections with a fixed length.
// Patch 49 (the app's builds): HT_JOY1=<bits> (a joystick in port 1 in
// place of the mouse, held at AMIGA_JOY_* bits from the start).
// And the switch of patch 42: HT_CRT=<frame> (the colours as a PAL monitor
// shows them from that frame on; 0 or 1: from the start). Patch 45:
// HT_NOPIC=<n> (a picture only on frames divisible by n, as the draw rate
// every n-th frame makes them on the badge; the others keep the last).
// At the end it prints Kickstart's free memory by kind (its memory lists).

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "amiga.h"
#include "overlay.h"
#include "rofiles.h"
#include "stats.h"
#include "views.h"
#ifdef HT_CD32
#include "akiko.h"
#include "cdtv.h"
#include "fmv.h"
#endif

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

#ifdef HT_STATES
static double ms_since(const struct timespec* t0) {
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return (double)(t1.tv_sec - t0->tv_sec) * 1e3 + (double)(t1.tv_nsec - t0->tv_nsec) / 1e6;
}

// A state from a file into the machine: the frame it was saved after
// The RAM after a state's head, from the file's bytes in memory
typedef struct {
    const uint8_t* at;
    const uint8_t* end;
} ram_reader_t;

static bool read_ram(void* p, size_t n, void* ctx) {
    ram_reader_t* r = ctx;
    if ((size_t)(r->end - r->at) < n) {
        return false;
    }
    memcpy(p, r->at, n);
    r->at += n;
    return true;
}

static int load_state(const char* path, uint8_t* buf, size_t cap) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "can't read %s\n", path);
        exit(1);
    }
    size_t n = fread(buf, 1, cap, f);
    fclose(f);
    amiga_state_machine_t m;
    if (!amiga_state_machine(buf, n, &m)) {
        fprintf(stderr, "%s: not a state\n", path);
        exit(1);
    }
    char            why[256] = "not a state of these versions, or cut off";
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const size_t head = amiga_state_head(buf, n, n);
    ram_reader_t r    = {buf + head, buf + n};
    if (head == 0 || !amiga_state_load(buf, head, n, read_ram, &r, why, sizeof(why))) {
        fprintf(stderr, "%s: %s\n", path, why);
        if (set("HT_GOON")) {
            return -1;
        }
        exit(1);
    }
    amiga_status_t st;
    amiga_get_status(&st);
    printf("loaded %s: %zu bytes, frame %lu, %.3f ms (Kickstart %u.%u, %lu KB chip, %lu KB slow)\n", path, n,
           (unsigned long)st.frames, ms_since(&t0), m.kick_major, m.kick_minor, (unsigned long)m.chip_size / 1024,
           (unsigned long)m.slow_size / 1024);
    for (int d = 0; d < 2; d++) {
        printf("DF%d: %s\n", d, amiga_floppy_path(d) ? amiga_floppy_path(d) : "-");
    }
    return (int)st.frames;
}
#endif

int main(int argc, char** argv) {
#ifdef HT_STATES
    if (set("HT_LAYOUT")) {
        // (statelayout.sh) the state's version and its fixed sections
        char   tag[5];
        size_t n;
        printf("version %d\n", AMIGA_STATE_VERSION);
        for (int i = 0; (n = amiga_state_section(i, tag)) != 0; i++) {
            printf("%s %u\n", tag, (unsigned)n);
        }
        return 0;
    }
#endif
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
    FILE*       pcm     = getenv("HT_PCM") ? fopen(getenv("HT_PCM"), "wb") : NULL;

    amiga_config_t cfg = {0};
    cfg.model          = getenv("HT_MODEL") && atoi(getenv("HT_MODEL")) == 1200 ? AMIGA_A1200 : AMIGA_A500;
    cfg.chip_size      = (uint32_t)(getenv("HT_CHIP") ? atoi(getenv("HT_CHIP")) : 512) * 1024;
    cfg.slow_size      = (uint32_t)(getenv("HT_SLOW") ? atoi(getenv("HT_SLOW")) : 512) * 1024;
    cfg.ecs            = cfg.chip_size > 512 * 1024;  // 1 MB of chip RAM needs the ECS Agnus (as the app)
    cfg.chip           = calloc(1, cfg.chip_size);
    cfg.slow           = cfg.slow_size ? calloc(1, cfg.slow_size) : NULL;
    cfg.fast_size      = (uint32_t)(getenv("HT_FAST") ? atoi(getenv("HT_FAST")) : 0) * 1024;
    cfg.fast           = cfg.fast_size ? calloc(1, cfg.fast_size) : NULL;
    cfg.kickstart      = load(argv[1], &cfg.kickstart_size);
    cfg.rom            = malloc(cfg.kickstart_size);
#ifdef HT_CD32
    // The CD32 (HT_CD=<.cue or .iso>, HT_EXT=<the extended ROM>,
    // HT_NVRAM=<file>, else none): an A1200 with the app's Akiko
    // HT_CDTV=<the CDTV's extended ROM> with HT_CD: the CDTV (an A500, 1 MB
    // of chip RAM, the app's cdtv.c; HT_NVRAM: its bookmark RAM's file)
    static bool cdtv;
    if (set("HT_CD") && set("HT_CDTV")) {
        uint32_t rom_size = 0;
        uint8_t* rom      = load(getenv("HT_CDTV"), &rom_size);
        cdtv              = true;
        cfg.model         = AMIGA_A500;
        cfg.ecs           = true;
        cfg.cdtv          = rom && rom_size == 256 * 1024 ? cdtv_hooks(rom) : NULL;
        cdtv_nvram_file(getenv("HT_NVRAM"));
        if (!cfg.cdtv || !cdtv_insert(getenv("HT_CD"))) {
            fprintf(stderr, "HT_CDTV: needs the extended ROM (256 KB) and a disc it can read\n");
            return 1;
        }
    } else if (set("HT_CD")) {
        uint32_t ext_size = 0;
        cfg.model         = AMIGA_A1200;
        cfg.ecs         = true;
        cfg.extension   = set("HT_EXT") ? load(getenv("HT_EXT"), &ext_size) : NULL;
        cfg.ext_rom     = malloc(512 * 1024);
        akiko_nvram_file(getenv("HT_NVRAM"));
        if (!cfg.extension || ext_size != 512 * 1024 || !akiko_insert(getenv("HT_CD"))) {
            fprintf(stderr, "HT_CD: needs HT_EXT (512 KB) and a disc it can read\n");
            return 1;
        }
        cfg.akiko = akiko_hooks();
        // (HT_FMV=<cd32fmv.rom>: its FMV card)
        if (set("HT_FMV")) {
            uint32_t rom_size = 0;
            uint8_t* rom      = load(getenv("HT_FMV"), &rom_size);
            if (!rom || rom_size != 256 * 1024 || !fmv_start(rom)) {
                fprintf(stderr, "HT_FMV: needs the card's ROM (256 KB)\n");
                return 1;
            }
            cfg.fmv = fmv_hooks();
        }
    }
#endif
    int major = 0, minor = 0;
    if (!amiga_kickstart_version(cfg.kickstart, cfg.kickstart_size, &major, &minor)) {
        fprintf(stderr, "not a Kickstart: %s\n", argv[1]);
        return 1;
    }
    if (!amiga_init(&cfg)) {
        fprintf(stderr, "amiga_init failed\n");
        return 1;
    }
    printf("Kickstart %d.%d, %lu KB chip, %lu KB slow, %lu KB fast, ECS %d\n", major, minor,
           (unsigned long)cfg.chip_size / 1024, (unsigned long)cfg.slow_size / 1024,
           (unsigned long)cfg.fast_size / 1024, cfg.ecs);
    if (getenv("HT_NEWHD")) {
        char     hd_path[400];
        unsigned mb = 0;
        if (sscanf(getenv("HT_NEWHD"), "%399[^:]:%u", hd_path, &mb) != 2 ||
            !amiga_hd_create(hd_path, mb * 1048576u / 516096u * 516096u)) {
            fprintf(stderr, "HT_NEWHD: can't make %s\n", getenv("HT_NEWHD"));
            return 1;
        }
    }
    rofiles_hdf_writable(!set("HT_HDRO"));
    for (int d = 0; d < AMIGA_HARD_DISKS; d++) {
        const char* path = getenv(d ? "HT_HD1" : "HT_HD0");
        if (path != NULL && !amiga_hd_insert(d, path)) {
            fprintf(stderr, "HD%d: can't use %s\n", d, path);
            return 1;
        }
    }
    rofiles_adf_writable(set("HT_FDWRITE"));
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
        if (!amiga_floppy_write_protected(d)) {
            continue;  // HT_FDWRITE: written on purpose (the probe below would empty it: "wb")
        }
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
#ifdef HT_STATES
    if (getenv("HT_JOY1")) {
        amiga_port1_joystick(true);
        amiga_joystick1((uint8_t)strtoul(getenv("HT_JOY1"), NULL, 0));
    }
#endif
    amiga_audio_enable(true);

    int  first = 1;
    int  loadat = 0;  // (HT_LOADAT)
    (void)loadat;
#ifdef HT_STATES
    const char* save_at   = getenv("HT_SAVE");
    const char* state_pre = getenv("HT_STATE") ? getenv("HT_STATE") : "state";
    const size_t scap     = 16u << 20;
    uint8_t*     sbuf     = malloc(scap);
    char         loadat_file[400] = "";
    if (getenv("HT_LOAD")) {
        first = load_state(getenv("HT_LOAD"), sbuf, scap) + 1;
    }
    if (getenv("HT_LOADAT") && sscanf(getenv("HT_LOADAT"), "%d:%399s", &loadat, loadat_file) != 2) {
        fprintf(stderr, "HT_LOADAT=<frame>:<file>\n");
        return 1;
    }
#endif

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
        stats_state_t s = {.hz = 50, .draw = 1, .view = "pal", .int_free = 280000,
                           .int_min = 250000, .psram_free = 20000000, .stk_emu = 8000, .stk_pres = 5000,
                           .stk_snd = 2000, .stk_keys = 5000, .stk_usb = -1, .stk_hid = -1, .stk_log = -1,
                           .stk_watch = -1, .stk_adz = -1, .pc = 0xfc0f94, .df0_reads = 123};
        char rows[OVERLAY_ROWS][OVERLAY_COLS + 1];
        int  n = stats_rows(rows, &a, &b, &s);
        const char* lines[OVERLAY_ROWS];
        for (int i = 0; i < n; i++) {
            lines[i] = rows[i];
        }
        overlay_draw(&box, lines, n);
    }

    const char* lmb = getenv("HT_LMB");
    const char* key_at = getenv("HT_KEY");
    int         key_up = -1, key_code = 0;
    int panel_at = -1, panel_button = 0;  // (CD32 builds: the CDTV's front panel)
    (void)panel_button;
    if (getenv("HT_PANEL") && sscanf(getenv("HT_PANEL"), "%d:%d", &panel_at, &panel_button) != 2) {
        panel_at = -1;
    }
    int         lmb_left = 0;
    int         mouse_at = -1, mouse_dx = 0, mouse_dy = 0, mouse_frames = 0;
    if (getenv("HT_MOUSE") &&
        sscanf(getenv("HT_MOUSE"), "%d:%d:%d:%d", &mouse_at, &mouse_dx, &mouse_dy, &mouse_frames) != 4) {
        mouse_at = -1;
    }
    // The restart (port.c, start_machine()): the most memory allocated once
    int         restart_at = 0;
    char        restart_rom[400] = "";
    unsigned    restart_chip = 0, restart_slow = 0, restart_fast = 0;
    if (getenv("HT_RESTART") && sscanf(getenv("HT_RESTART"), "%d:%399[^:]:%u:%u:%u", &restart_at, restart_rom,
                                       &restart_chip, &restart_slow, &restart_fast) < 4) {
        fprintf(stderr, "HT_RESTART=<frame>:<rom>:<chip KB>:<slow KB>[:<fast KB>]\n");
        return 1;
    }
#ifdef HT_STATES
    const int crt_at = getenv("HT_CRT") ? atoi(getenv("HT_CRT")) : -1;
    const int nopic  = getenv("HT_NOPIC") ? atoi(getenv("HT_NOPIC")) : 0;
    if (crt_at >= 0 && crt_at <= first) {
        amiga_set_crt_colours(true);
    }
#endif
    for (int f = first; f <= frames; f++) {
#ifdef HT_STATES
        if (crt_at > first && f == crt_at) {
            amiga_set_crt_colours(true);
        }
        if (loadat && f == loadat) {
            const int at = load_state(loadat_file, sbuf, scap);
            f            = at >= 0 ? at + 1 : f;
            loadat       = 0;
        }
        if (nopic > 1) {
            amiga_build_picture(f % nopic == 0);
        }
#endif
        if (f == restart_at) {
            uint32_t size = 0;
            free((void*)cfg.kickstart);
            cfg.kickstart = load(restart_rom, &size);
            cfg.kickstart_size = size;
            cfg.rom            = realloc(cfg.rom, size);
            free(cfg.chip);
            free(cfg.slow);
            free(cfg.fast);
            cfg.chip_size = restart_chip * 1024;
            cfg.slow_size = restart_slow * 1024;
            cfg.fast_size = restart_fast * 1024;
            cfg.ecs       = cfg.chip_size > 512 * 1024;
            cfg.chip      = calloc(1, cfg.chip_size);
            cfg.slow      = cfg.slow_size ? calloc(1, cfg.slow_size) : NULL;
            cfg.fast      = cfg.fast_size ? calloc(1, cfg.fast_size) : NULL;
            if (!amiga_init(&cfg)) {
                fprintf(stderr, "restart: amiga_init failed\n");
                return 1;
            }
            printf("restart at frame %d: %s, %u KB chip, %u KB slow, %u KB fast\n", f, restart_rom, restart_chip,
                   restart_slow, restart_fast);
        }
#ifdef HT_CD32
        static int pad_left;
        for (const char* p = getenv("HT_PAD"); p && *p;) {
            unsigned at = 0, joy = 0, cd = 0;
            if (sscanf(p, "%u:%i:%i", &at, &joy, &cd) == 3 && at == (unsigned)f) {
                amiga_joystick((uint8_t)joy);
                amiga_cd32_pad((uint8_t)cd);
                pad_left = 5;
            }
            p = strchr(p, ',');
            p = p ? p + 1 : NULL;
        }
        if (pad_left > 0 && --pad_left == 0) {
            amiga_joystick(0);
            amiga_cd32_pad(0);
        }
        // HT_FMVLOG: the FMV card's counts each 250 frames (decoded, shown,
        // late, sound dry, B skipped, dropped)
        if (getenv("HT_FMVLOG") && getenv("HT_FMV") && f % 250 == 0) {
            static uint32_t was[8];
            uint32_t        c[8];
            fmv_counts(c);
            int      dw, aw;
            unsigned errs;
            akiko_debug(&dw, &aw, &errs);
            printf("fmv %d: decoded %u shown %u late %u dry %u skipped %u dropped %u cd %d\n", f, c[0] - was[0],
                   c[1] - was[1], c[2] - was[2], c[3] - was[3], c[4] - was[4], c[7] - was[7], dw);
            memcpy(was, c, sizeof(was));
        }
        if (cdtv && getenv("HT_CDTVLOG") && f % 250 == 0) {
            int      cmd, lsn;
            unsigned errs, misses, waits;
            cdtv_debug(&cmd, &lsn, &errs, &misses, &waits);
            printf("cdtv %d: last command %02X, next sector %d, read errors %u, music misses %u, DMA waits %u\n", f,
                   cmd, lsn, errs, misses, waits);
        }
        // HT_CDSWAP=<frame>:<.cue>: another disc at that frame, as the menu does
        const char* swap = getenv("HT_CDSWAP");
        if (swap && (unsigned)f == (unsigned)strtoul(swap, NULL, 10) && strchr(swap, ':')) {
            const char* path = strchr(swap, ':') + 1;
            const bool  ok   = cdtv ? cdtv_change(*path ? path : NULL) : akiko_change(*path ? path : NULL);
            printf("frame %d: CD %s%s\n", f, *path ? path : "(none)", ok ? "" : ": cannot use it");
        }
#endif
#ifdef HT_CD32
        if (panel_at == f) {
            printf("frame %d: CDTV front panel %d %s\n", f, panel_button,
                   cdtv_front_panel(panel_button) ? "taken" : "not taken");
        }
#endif
        if (key_at) {
            for (const char* q = key_at; q && *q; q = strchr(q, ',') ? strchr(q, ',') + 1 : NULL) {
                int kf, kc;
                if (sscanf(q, "%d:%i", &kf, &kc) == 2 && kf == f) {
                    amiga_key((uint8_t)kc, true);
                    key_code = kc;
                    key_up   = f + 5;
                }
            }
            if (key_up == f) {
                amiga_key((uint8_t)key_code, false);
            }
        }
        if (want(lmb, (unsigned)f)) {
            lmb_left = 5;
            amiga_mouse(0, 0, 1);
        } else if (lmb_left > 0 && --lmb_left == 0) {
            amiga_mouse(0, 0, 0);
        }
        if (mouse_at >= 0 && f >= mouse_at && f < mouse_at + mouse_frames) {
            amiga_mouse(mouse_dx, mouse_dy, lmb_left > 0 ? 1 : 0);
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
            if (pcm) {
                fwrite(snd, 2 * sizeof(int16_t), (size_t)n, pcm);
            }
        }
        // The picture, as the presenter would take it
        amiga_screen_signature();
        const int w = amiga_screen_width(), h = amiga_screen_height();
        for (int y = 0; y < h; y++) {
#ifdef HT_CD32
            fmv_line(y, pic + (size_t)y * w);       // (the Amiga's line; with the FMV card's picture in)
#else
            amiga_render_line_rgb565(y, pic + (size_t)y * w);
#endif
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
#ifdef HT_STATES
        if (want(save_at, (unsigned)f)) {
            struct timespec t0;
            clock_gettime(CLOCK_MONOTONIC, &t0);
            size_t n = amiga_state_save(sbuf, scap);
            double ms = ms_since(&t0);
            char   path[512];
            snprintf(path, sizeof(path), "%s-%d.ast", state_pre, f);
            FILE* sf = n ? fopen(path, "wb") : NULL;
            bool  ok = sf != NULL && fwrite(sbuf, 1, n, sf) == n;
            // (then the RAM, from the Amiga's memory)
            amiga_state_ram_t ram[3];
            const int         parts = n ? amiga_state_ram(ram) : 0;
            for (int i = 0; ok && i < parts; i++) {
                ok = fwrite(ram[i].p, 1, ram[i].len, sf) == ram[i].len;
                n += ram[i].len;
            }
            if (!ok || fclose(sf) != 0) {
                fprintf(stderr, "frame %d: can't save the state to %s\n", f, path);
                return 1;
            }
            printf("saved frame %d: %s, %zu bytes, %.3f ms\n", f, path, n, ms);
        }
#endif
        if (want(shots, (unsigned)f)) {
            char path[512];
            snprintf(path, sizeof(path), "%s-%05d.ppm", out, f);
            write_ppm(path, pic, w, h);
#ifdef HT_CD32
            // The rows the badge gives the PPA under a video that covers
            // the view ("pal"), with the PPA's colours made here (BT.601,
            // 16 to 235)
            const view_info_t* pv = view_info(VIEW_PAL);
            if (getenv("HT_FMV") && fmv_covers(pv->y0, pv->ystep, pv->lines)) {
                const int      yw = pv->w / 2, yh = pv->lines;
                uint8_t*       yuv = malloc((size_t)yw * yh * 3 / 2);
                uint16_t*      rgb = malloc((size_t)yw * yh * sizeof(uint16_t));
                fmv_rows_yuv(pv->y0, pv->ystep, yh, pv->x0 / 2, yw, yuv);
                for (int yy = 0; yy < yh; yy++) {
                    const uint8_t* r0 = yuv + (size_t)(yy & ~1) * (yw / 2 * 3);
                    const uint8_t* me = yuv + (size_t)yy * (yw / 2 * 3);
                    for (int x = 0; x < yw; x++) {
                        const int Y = 298 * (me[x / 2 * 3 + 1 + (x & 1)] - 16);
                        const int U = r0[x / 2 * 3] - 128, V = r0[(yw / 2 * 3) + x / 2 * 3] - 128;
                        int       R = (Y + 409 * V + 128) >> 8, G = (Y - 100 * U - 208 * V + 128) >> 8,
                                  B = (Y + 516 * U + 128) >> 8;
                        R = R < 0 ? 0 : R > 255 ? 255 : R;
                        G = G < 0 ? 0 : G > 255 ? 255 : G;
                        B = B < 0 ? 0 : B > 255 ? 255 : B;
                        rgb[(size_t)yy * yw + x] = (uint16_t)((R >> 3) << 11 | (G >> 2) << 5 | (B >> 3));
                    }
                }
                snprintf(path, sizeof(path), "%s-yuv-%05d.ppm", out, f);
                write_ppm(path, rgb, yw, yh);
                free(yuv);
                free(rgb);
            }
#endif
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
    // What Kickstart made of the memory: its lists, by kind
    amiga_mem_free_t mfree[3];
    if (amiga_mem_free(&mfree[0], &mfree[1], &mfree[2])) {
        amiga_chips_t chips;
        amiga_get_chips(&chips);
        printf("memory free:");
        for (int k = 0; k < 3; k++) {
            printf(" %s %s", k == 0 ? "chip" : k == 1 ? "slow" : "fast",
                   mfree[k].found ? "" : "(not in the lists)");
            if (mfree[k].found) {
                printf("%lu KB", (unsigned long)mfree[k].free / 1024);
            }
        }
        printf(", fast RAM board at $%06lx\n", (unsigned long)chips.fast_base);
    } else {
        printf("memory free: Kickstart's lists not there\n");
    }
    amiga_hd_status_t hs;
    amiga_hd_get_status(&hs);
    for (int d = 0; d < AMIGA_HARD_DISKS; d++) {
        if (amiga_hd_path(d)) {
            printf("HD%d: %lu sectors read, %lu written, %s\n", d, (unsigned long)hs.reads[d],
                   (unsigned long)hs.writes[d], amiga_hd_write_protected(d) ? "write protected" : "writable");
            amiga_hd_eject(d);
        }
    }
    amiga_floppy_status_t fl;
    amiga_floppy_status(&fl);
    // With "FD writes" off a forced flush must still leave the images alone;
    // with it on, the written tracks go to the .adf (as the app does)
    amiga_floppy_flush();
    for (int d = 0; d < 2; d++) {
        amiga_floppy_eject(d);
    }
    printf("end: frame %lu pc %06lx halted %d df0 reads %lu writes %lu", (unsigned long)st.frames, (unsigned long)st.pc,
           st.halted, (unsigned long)fl.reads[0], (unsigned long)fl.writes[0]);
#ifdef HT_TUNED
    printf(" lores frames %lu, lines wrong %lu", lores_frames, lores_bad);
#endif
    printf("\n");
    if (pcm) {
        fclose(pcm);
    }
    if (hashes) {
        fclose(hashes);
    }
    return 0;
}
