// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/stats.c on two made-up periods whose figures are
// worked out by hand, and writes the lines to a file as the app does.
//   statstest [file]

#include <stdio.h>
#include <string.h>

#include "stats.h"

static int failed, checks;

static void expect(const char* line, const char* part) {
    checks++;
    if (strstr(line, part) == NULL) {
        failed++;
        printf("FAIL: '%s' not in the line\n", part);
    }
}

int main(int argc, char** argv) {
    stats_counters_t a = {0}, b = {0}, c = {0};
    // Period 1: 5 s, 250 frames (50 fps: 100%), 3.1 s inside frames (62%),
    // 125 pictures (25 a second), 4 ms drawing, 8 ms PPA, 0.2 ms flip, 2 ms
    // waiting each: core 0 busy 125 * 12.2 ms = 1.525 s (30.5%)
    a.t_us = 10000000;
    b      = a;
    b.t_us += 5000000;
    b.frames       = 250;
    b.emu_us       = 3100000;
    b.frame_max_us = 18250;
    b.pics         = 125;
    b.pics_lores   = 25;
    b.render_us    = 125 * 4000;
    b.ppa_us       = 125 * 8000;
    b.blit_us      = 125 * 200;
    b.flipwait_us  = 125 * 2000;
    b.same         = 10;
    b.under        = 3;
    b.snd_short    = 1;
    b.sndbuf_min   = 1210;
    b.failed       = 2;
    stats_state_t s = {.hz = 50, .draw = 2, .view = "pal", .int_free = 280 * 1024,
                       .int_min = 250 * 1024, .psram_free = 20000 * 1024, .stk_emu = 8000, .stk_pres = 5000,
                       .stk_snd = 2000, .stk_keys = 5000, .stk_usb = -1, .stk_hid = 1500, .stk_log = -1,
                       .stk_watch = -1, .stk_adz = -1, .pc = 0xfc0f94, .halted = false, .df0_reads = 123};
    char line[1024];
    stats_line(line, sizeof(line), &a, &b, &s);
    printf("%s\n", line);
    const char* want1[] = {"t=15 ", "fps=50.0 ", "speed=100 ", "core1=62 ", "maxframe=18.2 ", "pics=25.0 ",
                           "render=4.0 ", "ppa=8.0 ", "blit=0.2 ", "flipwait=2.0 ", "core0p=30 ", "same=2.0 ",
                           "lores=20 ", "draw=2 ", "drawchg=0 ", "view=pal ", "pace=sound ", "under=3 ", "short=1 ",
                           "sndbuf=1210 ", "int=280 ", "intmin=250 ", "psram=20000 ",
                           "stk_emu=8000 ", "stk_pres=5000 ", "stk_snd=2000 ", "stk_keys=5000 ", "stk_hid=1500 ",
                           "pc=fc0f94 ", "halt=0 ", "df0=123 ", "picfail=2"};
    for (size_t i = 0; i < sizeof(want1) / sizeof(want1[0]); i++) {
        expect(line, want1[i]);
    }
    checks++;
    if (strstr(line, "stk_usb") || strstr(line, "stk_log") || strstr(line, "stk_watch") || strstr(line, "stk_adz")) {
        failed++;
        printf("FAIL: a task that does not run has a stack field\n");
    }
    FILE* f = fopen(argc > 1 ? argv[1] : "statstest-log.txt", "w");
    if (f) {
        fprintf(f, "# test header\n%s\n", line);
    }

    // Period 2: 5 s more, 200 frames (40 fps: 80%), no pictures, timer pacing
    c        = b;
    c.t_us   = b.t_us + 5000000;
    c.frames = b.frames + 200;
    c.emu_us = b.emu_us + 5000000;
    s.timer_pacing = true;
    // Draw set to auto: now every 4th, three changes in the period
    s.draw_auto    = true;
    s.draw         = 4;
    c.draw_changes = b.draw_changes + 3;
    stats_line(line, sizeof(line), &b, &c, &s);
    printf("%s\n", line);
    const char* want2[] = {"t=20 ", "fps=40.0 ", "speed=80 ", "core1=100 ", "pics=0.0 ", "render=0.0 ",
                           "pace=timer ", "draw=a4 ", "drawchg=3 ", "picfail=0"};
    for (size_t i = 0; i < sizeof(want2) / sizeof(want2[0]); i++) {
        expect(line, want2[i]);
    }
    if (f) {
        fprintf(f, "%s\n", line);
        fclose(f);
    }

    char rows[OVERLAY_ROWS][OVERLAY_COLS + 1];
    int  n = stats_rows(rows, &a, &b, &s);
    checks++;
    if (strstr(rows[2], " draw a1/4 ") == NULL) {
        failed++;
        printf("FAIL: the row has no \"draw a1/4\": %s\n", rows[2]);
    }
    for (int i = 0; i < n; i++) {
        printf("  |%s|\n", rows[i]);
        checks++;
        if (strlen(rows[i]) > OVERLAY_COLS) {
            failed++;
        }
    }
    printf("statstest: %d of %d checks passed%s\n", checks - failed, checks, failed ? "" : " PASS");
    return failed != 0;
}
