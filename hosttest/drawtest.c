// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/drawrate.c, the automatic draw rate:
//   - the decision itself, window by window;
//   - frame-time traces shaped like the ones measured on the badge, through
//     a model of port.c's emulation loop: the sound ring (44100 Hz, two
//     frames ahead), the pacing by the sound or by the timer, and a
//     presenter that slows each frame by its share of the PSRAM bus.
//
// The model: a frame takes base * (1 + k * share) ms, share the part of the
// frames with a picture (44 of 50 at every frame: the panel's limit, 1/2,
// 1/4), times a jitter of +-jit. Desert Dream's heavy part, measured with a
// picture every frame (debug build): 88 to 96 % speed over 5 s, single
// seconds at 74 to 80 %, core 1 at 100 %. The traces give 4 s at 21.5 ms
// and 1 s at 26 ms a frame (90 % over the 5 s, 77 % in the slow second).
// How much the pictures slow core 1 (k) was not measured alone; the traces
// take 0.35 (Everyway: core 1 47 % with 44 pictures a second, 35 % with
// none) and 0.6.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "drawrate.h"

static int failed, checks;

#define CHECK(cond, ...)                         \
    do {                                         \
        checks++;                                \
        if (!(cond)) {                           \
            failed++;                            \
            printf("FAIL (line %d): ", __LINE__); \
            printf(__VA_ARGS__);                 \
            printf("\n");                        \
        }                                        \
    } while (0)

#define PERIOD_US  20000
#define HZ         44100
#define A_FRAME    (HZ / 50)  // sound of one frame
#define AHEAD      (HZ / 25)  // port.c's SOUND_AHEAD
#define MAX_SECS   200

// ---- The decision, window by window ----

// n frames of frame_us each, late or not; returns the rate after them
static int feed(draw_auto_t* a, int n, uint32_t frame_us, bool late) {
    int div = a->div;
    for (int i = 0; i < n; i++) {
        div = draw_auto_frame(a, frame_us, late);
    }
    return div;
}

static void decisions(void) {
    draw_auto_t a;
    const int   W = DRAW_AUTO_WINDOW;
    draw_auto_init(&a, PERIOD_US);
    CHECK(a.div == 1, "starts at every frame");

    // Behind: 22 ms frames, all late. The step comes at the window's end.
    CHECK(feed(&a, W - 1, 22000, true) == 1, "no step inside a window");
    CHECK(feed(&a, 1, 22000, true) == 2, "behind for a window: every 2nd");
    CHECK(feed(&a, W, 22000, true) == 4, "still behind: every 4th");
    CHECK(feed(&a, W, 22000, true) == 4, "4 is the least");

    // Frames over 20 ms but the ring not low (fewer than DRAW_AUTO_LATE
    // late): the ring takes it, no step
    draw_auto_init(&a, PERIOD_US);
    CHECK(feed(&a, W - DRAW_AUTO_LATE + 1, 21000, false) == 1 && feed(&a, DRAW_AUTO_LATE - 1, 21000, true) == 1,
          "4 late frames in a window: no step");
    // The ring low but the frames under 20 ms (it fills again): no step
    CHECK(feed(&a, W, 19000, true) == 1, "late but in real time: no step");

    // Hysteresis: at every 2nd, 17.6 ms frames (over 7/8) never step up
    draw_auto_init(&a, PERIOD_US);
    feed(&a, W, 22000, true);
    CHECK(a.div == 2, "at every 2nd");
    CHECK(feed(&a, 100 * W, 17600, false) == 2, "17.6 ms: stays at every 2nd");
    // 17.5 ms (7/8): after DRAW_AUTO_HOLD_MIN windows
    CHECK(feed(&a, DRAW_AUTO_HOLD_MIN * W - 1, 17500, false) == 2, "17.5 ms: not before the hold");
    CHECK(feed(&a, 1, 17500, false) == 1, "17.5 ms: every frame after the hold (2 s)");
    // One late frame in a window spoils it
    draw_auto_init(&a, PERIOD_US);
    feed(&a, W, 22000, true);
    for (int w = 0; w < 10; w++) {
        feed(&a, W - 1, 12000, false);
        feed(&a, 1, 12000, true);
    }
    CHECK(a.div == 2, "a late frame in each window: stays at every 2nd");
    // Much room (12 ms, 3/5): after DRAW_AUTO_HOLD_MIN windows, whatever the hold
    draw_auto_init(&a, PERIOD_US);
    a.hold = DRAW_AUTO_HOLD_MAX;
    feed(&a, 2 * W, 22000, true);
    CHECK(a.div == 4, "at every 4th");
    CHECK(feed(&a, DRAW_AUTO_HOLD_MIN * W, 12000, false) == 2 && feed(&a, DRAW_AUTO_HOLD_MIN * W, 12000, false) == 1,
          "12 ms: back in 2 s steps despite a long hold");
    draw_auto_init(&a, PERIOD_US);
    a.hold = DRAW_AUTO_HOLD_MAX;
    feed(&a, W, 22000, true);
    CHECK(feed(&a, DRAW_AUTO_HOLD_MIN * W, 12100, false) == 2, "12.1 ms: waits the long hold");

    // Back-off: a step up that falls behind within 5 s doubles the hold
    draw_auto_init(&a, PERIOD_US);
    feed(&a, W, 22000, true);                            // 2
    feed(&a, DRAW_AUTO_HOLD_MIN * W, 15000, false);      // 1
    CHECK(a.div == 1 && a.hold == DRAW_AUTO_HOLD_MIN, "stepped up");
    feed(&a, W, 21000, true);                            // behind at once: 2
    CHECK(a.div == 2 && a.hold == 2 * DRAW_AUTO_HOLD_MIN, "failed step: hold doubles");
    CHECK(feed(&a, 2 * DRAW_AUTO_HOLD_MIN * W - 1, 15000, false) == 2, "waits the doubled hold");
    CHECK(feed(&a, 1, 15000, false) == 1, "then tries again");
    for (int i = 0; i < 5; i++) {
        feed(&a, W, 21000, true);
        feed(&a, a.hold * W, 15000, false);
    }
    CHECK(a.hold == DRAW_AUTO_HOLD_MAX, "the hold stops at its most (%d)", a.hold);
    // A step up that holds 5 s sets the hold back
    feed(&a, DRAW_AUTO_RETRY * W, 15000, false);
    CHECK(a.div == 1 && a.hold == DRAW_AUTO_HOLD_MIN, "a step that held: hold back to 2 s");
    // A pause: the window starts again, the rate stays
    feed(&a, W, 22000, true);
    feed(&a, W - 1, 22000, true);
    draw_auto_restart(&a);
    CHECK(feed(&a, W - 1, 22000, true) == 2, "the window after a pause starts again");
}

// ---- The traces through a model of the emulation loop ----

typedef struct {
    double secs;     // how long
    double base_ms;  // a frame with no picture drawn
    double k;        // what the pictures add (share 1: base * (1 + k))
    double jit;      // +- part of the frame time
    double ms[3];    // or (base_ms 0) the frame's time at a picture every 1, 2, 4 frames
    double spike_ms; // the first frame of the part takes this long (0: no spike)
} part_t;

typedef struct {
    int    fixed;           // 1, 2, 4; 0: auto
    bool   sound;           // paced by the sound ring (else by the timer)
    double speed[MAX_SECS]; // frames per real second, as % of 50
    int    div_at[MAX_SECS];// the rate at the end of each second
    int    secs;
    double silence_ms;      // sound the ring did not have (the speaker's short blocks)
    int    changes;         // rate changes
    int    ups;             // of those: to more pictures
    double first_down_s;    // when the rate first went down (-1: never)
    double last_change_s;
} run_t;

static uint32_t s_rng;
static double   jitter(void) {  // -1 .. 1
    s_rng = s_rng * 1664525u + 1013904223u;
    return (double)(s_rng >> 8) / (double)(1u << 23) - 1.0;
}

static double share(int div) {
    return div == 1 ? 44.0 / 50.0 : 1.0 / div;
}

static int div_index(int div) {
    return div == 1 ? 0 : div == 2 ? 1 : 2;
}

static void run(const part_t* parts, int nparts, run_t* r) {
    draw_auto_t a;
    draw_auto_init(&a, PERIOD_US);
    s_rng          = 12345;
    double now     = 0;     // real time, us
    double pending = AHEAD; // sound in the ring, samples
    double next    = 0;     // timer pacing
    int    div     = r->fixed ? r->fixed : 1;
    int    frames_in_sec = 0, sec = 0;
    r->secs = 0;
    r->silence_ms = 0;
    r->changes = r->ups = 0;
    r->first_down_s = r->last_change_s = -1;
    double part_end = 0;
    for (int p = 0; p < nparts; p++) {
        const part_t* t = &parts[p];
        part_end += t->secs * 1e6;
        bool first = true;
        while (now < part_end && sec < MAX_SECS) {
            double ms = t->base_ms > 0 ? t->base_ms * (1.0 + t->k * share(div)) : t->ms[div_index(div)];
            ms *= 1.0 + t->jit * jitter();
            if (first && t->spike_ms > 0) {
                ms = t->spike_ms;
            }
            first           = false;
            const double us = ms * 1000.0;
            // The frame makes its sound while the codec takes sound; what
            // the ring did not have, the speaker fills with silence
            pending += A_FRAME - us * HZ / 1e6;
            if (pending < 0) {
                r->silence_ms += -pending * 1000.0 / HZ;
                pending = 0;
            }
            now += us;
            bool late;
            if (r->sound) {
                late = pending < A_FRAME;
                if (pending > AHEAD) {  // wait until two frames are left
                    now += (pending - AHEAD) * 1e6 / HZ;
                    pending = AHEAD;
                }
            } else {
                late = us > PERIOD_US;
                next += PERIOD_US;
                if (next > now) {
                    now = next;
                } else if (now - next > 100000) {
                    next = now;
                }
            }
            if (!r->fixed) {
                const int d = draw_auto_frame(&a, (uint32_t)us, late);
                if (d != div) {
                    r->changes++;
                    r->ups += d < div;
                    if (d > div && r->first_down_s < 0) {
                        r->first_down_s = now / 1e6;
                    }
                    r->last_change_s = now / 1e6;
                    div = d;
                }
            }
            frames_in_sec++;
            while (now >= (sec + 1) * 1e6 && sec < MAX_SECS) {
                r->speed[sec]  = 100.0 * frames_in_sec / 50.0;
                r->div_at[sec] = div;
                frames_in_sec  = 0;
                sec++;
            }
        }
    }
    r->secs = sec;
}

// The mean speed over seconds [from, to)
static double speed(const run_t* r, int from, int to) {
    double s = 0;
    for (int i = from; i < to; i++) {
        s += r->speed[i];
    }
    return s / (to - from);
}

static void show(const char* name, const run_t* r) {
    char gaps[32] = "-";
    if (r->sound) {
        snprintf(gaps, sizeof(gaps), "%.0f ms", r->silence_ms);
    }
    printf("%-26s %s %-4s speed %5.1f%% gaps %-7s changes %2d (up %d) first down %5.2f s; each 2 s:", name,
           r->sound ? "sound" : "timer", r->fixed ? (r->fixed == 1 ? "1" : r->fixed == 2 ? "2" : "4") : "auto",
           speed(r, 0, r->secs), gaps, r->changes, r->ups, r->first_down_s);
    for (int i = 0; i < r->secs; i += 2) {
        printf("%c", r->div_at[i] == 1 ? '1' : r->div_at[i] == 2 ? '2' : '4');
    }
    printf("\n");
}

// Desert Dream's heavy part: 4 s at 21.5 ms, 1 s at 26 ms (with a picture
// every frame), n times
static int dd_parts(part_t* p, double k, int n) {
    int m = 0;
    for (int i = 0; i < n; i++) {
        p[m++] = (part_t){.secs = 4, .base_ms = 21.5 / (1 + k * share(1)), .k = k, .jit = 0.15};
        p[m++] = (part_t){.secs = 1, .base_ms = 26.0 / (1 + k * share(1)), .k = k, .jit = 0.15};
    }
    return m;
}

static void traces(void) {
    part_t p[64];
    run_t  fixed1 = {.fixed = 1, .sound = true}, autor = {.fixed = 0, .sound = true};

    // Light (Everyway: core 1 at 47 %): no change at all
    p[0] = (part_t){.secs = 60, .base_ms = 7.0, .k = 0.35, .jit = 0.3};
    run(p, 1, &autor);
    show("light", &autor);
    CHECK(autor.changes == 0, "light: no change (%d)", autor.changes);

    // A light scene with a disk load (one frame of 365 ms, as at the start)
    p[0] = (part_t){.secs = 10, .base_ms = 8.0, .k = 0.35, .jit = 0.2};
    p[1] = (part_t){.secs = 10, .base_ms = 8.0, .k = 0.35, .jit = 0.2, .spike_ms = 365};
    run(p, 2, &autor);
    show("light, one 365 ms frame", &autor);
    CHECK(autor.changes == 0, "one long frame: no change (%d)", autor.changes);

    // Desert Dream: 10 s light, 60 s heavy, 30 s light
    for (int ki = 0; ki < 2; ki++) {
        const double k = ki ? 0.6 : 0.35;
        int          n = 0;
        p[n++]         = (part_t){.secs = 10, .base_ms = 9.0, .k = k, .jit = 0.2};
        n += dd_parts(p + n, k, 12);
        p[n++] = (part_t){.secs = 30, .base_ms = 9.0, .k = k, .jit = 0.2};
        run(p, n, &fixed1);
        run(p, n, &autor);
        char name[64];
        snprintf(name, sizeof(name), "Desert Dream, k %.2f", k);
        show(name, &fixed1);
        show(name, &autor);
        const double f1 = speed(&fixed1, 10, 70), au = speed(&autor, 10, 70);
        CHECK(f1 >= 85 && f1 <= 93, "k %.2f: the model gives the measured speed at every frame (%.1f %%)", k, f1);
        CHECK(autor.first_down_s > 10 && autor.first_down_s < 11.5,
              "k %.2f: fewer pictures within 1.5 s of the heavy part (%.2f s)", k, autor.first_down_s);
        CHECK(au >= 97, "k %.2f: auto keeps the speed (%.1f %%)", k, au);
        CHECK(autor.silence_ms < fixed1.silence_ms / 5, "k %.2f: auto: sound gaps %.0f ms against %.0f ms", k,
              autor.silence_ms, fixed1.silence_ms);
        // No flicker: in 60 s of 120 windows, few changes
        CHECK(autor.changes <= 12, "k %.2f: %d changes", k, autor.changes);
        CHECK(autor.div_at[77] == 1 && autor.last_change_s < 78,
              "k %.2f: every frame again within 8 s after the heavy part (last change %.1f s)", k,
              autor.last_change_s);
    }

    // A heavy part that runs straight into a part at full speed with a
    // picture every frame (the badge's log at every frame and 100 %: 18.4
    // to 19.4 ms, t=330 to 355, 410 to 425, 670 to 675): auto goes back to
    // every frame there, and keeps the speed
    for (int ki = 0; ki < 2; ki++) {
        const double k = ki ? 0.6 : 0.35;
        for (int mi = 0; mi < 2; mi++) {
            const double ms = mi ? 19.4 : 18.8;
            p[0]            = (part_t){.secs = 5, .base_ms = 9.0, .k = k, .jit = 0.2};
            p[1]            = (part_t){.secs = 10, .base_ms = 21.5 / (1 + k * share(1)), .k = k, .jit = 0.15};
            p[2]            = (part_t){.secs = 60, .base_ms = ms / (1 + k * share(1)), .k = k, .jit = 0.1};
            run(p, 3, &autor);
            char name[64];
            snprintf(name, sizeof(name), "heavy, then %.1f ms, k %.2f", ms, k);
            show(name, &autor);
            int at1 = 0;
            for (int i = 15; i < 75; i++) {
                at1 += autor.div_at[i] == 1;
            }
            CHECK(at1 >= 40, "%s: every frame in %d of the last 60 s", name, at1);
            CHECK(speed(&autor, 15, 75) >= 99, "%s: speed %.1f %%", name, speed(&autor, 15, 75));
        }
    }

    // Desert Dream at a steady 96 % (the badge's log, t=520 to 530: core 1
    // at 100 %, the longest frame 22.8 ms): every 2nd is enough
    p[0] = (part_t){.secs = 5, .base_ms = 9.0, .k = 0.35, .jit = 0.2};
    p[1] = (part_t){.secs = 60, .base_ms = 20.8 / (1 + 0.35 * share(1)), .k = 0.35, .jit = 0.1};
    run(p, 2, &fixed1);
    run(p, 2, &autor);
    show("Desert Dream, steady 96 %", &fixed1);
    show("Desert Dream, steady 96 %", &autor);
    CHECK(speed(&fixed1, 5, 65) >= 94 && speed(&fixed1, 5, 65) <= 98, "steady: the model gives 96 %% (%.1f %%)",
          speed(&fixed1, 5, 65));
    CHECK(autor.changes == 1 && autor.div_at[64] == 2, "steady: every 2nd, one change (%d)", autor.changes);
    CHECK(speed(&autor, 7, 65) >= 99.5, "steady: auto at full speed (%.1f %%)", speed(&autor, 7, 65));

    // Too heavy for any rate: every 4th at once, and it stays
    p[0] = (part_t){.secs = 5, .base_ms = 9.0, .k = 0.35, .jit = 0.2};
    p[1] = (part_t){.secs = 60, .ms = {27, 24, 22}, .jit = 0.1};
    run(p, 2, &autor);
    show("too heavy", &autor);
    CHECK(autor.changes == 2 && autor.div_at[64] == 4, "too heavy: two steps to every 4th, then no change (%d)",
          autor.changes);
    CHECK(autor.first_down_s < 6.5, "too heavy: first step within 1.5 s (%.2f s)", autor.first_down_s);

    // On the edge: room at every 2nd (15.5 ms) but behind at every frame
    // (20.8 ms). Each try costs a little; the back-off makes them rare.
    p[0] = (part_t){.secs = 5, .base_ms = 9.0, .k = 0.35, .jit = 0.2};
    p[1] = (part_t){.secs = 120, .ms = {20.8, 15.5, 14}, .jit = 0.1};
    run(p, 2, &autor);
    show("on the edge", &autor);
    CHECK(autor.ups <= 10, "on the edge: %d tries in 120 s", autor.ups);
    CHECK(speed(&autor, 5, 125) >= 99, "on the edge: speed %.1f %%", speed(&autor, 5, 125));
    run_t fixed2 = {.fixed = 2, .sound = true};
    run(p, 2, &fixed2);
    CHECK(autor.silence_ms <= fixed2.silence_ms + 200, "on the edge: sound gaps %.0f ms (fixed 2: %.0f ms)",
          autor.silence_ms, fixed2.silence_ms);

    // No sound: paced by the timer, behind = a frame over 20 ms
    run_t timer1 = {.fixed = 1, .sound = false}, timera = {.fixed = 0, .sound = false};
    int   n      = 0;
    p[n++]       = (part_t){.secs = 10, .base_ms = 9.0, .k = 0.35, .jit = 0.2};
    n += dd_parts(p + n, 0.35, 12);
    p[n++] = (part_t){.secs = 30, .base_ms = 9.0, .k = 0.35, .jit = 0.2};
    run(p, n, &timer1);
    run(p, n, &timera);
    show("Desert Dream, no sound", &timer1);
    show("Desert Dream, no sound", &timera);
    CHECK(timera.first_down_s > 10 && timera.first_down_s < 11.5, "no sound: fewer pictures within 1.5 s (%.2f s)",
          timera.first_down_s);
    CHECK(speed(&timera, 10, 70) >= speed(&timer1, 10, 70) + 5, "no sound: auto %.1f %% against %.1f %%",
          speed(&timera, 10, 70), speed(&timer1, 10, 70));
    CHECK(timera.div_at[77] == 1, "no sound: every frame again after the heavy part");
}

int main(void) {
    decisions();
    traces();
    printf("drawtest: %d of %d checks passed%s\n", checks - failed, checks, failed ? "" : " PASS");
    return failed != 0;
}
