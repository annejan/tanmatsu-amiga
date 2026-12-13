// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The measurement: counters the tasks add to as they go, and from two
// snapshots of them five seconds apart one key=value line for the log
// (/sd/amiga/figures.txt) and eight short rows for the screen (Fn+F).
// Plain C: the host test (hosttest/statstest.c) checks the arithmetic.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "overlay.h"

typedef struct {
    int64_t  t_us;          // when the snapshot was taken
    uint32_t frames;        // frames emulated
    uint64_t emu_us;        // time inside amiga_run_frame() (core 1)
    uint32_t frame_max_us;  // longest frame in the period (reset at each line)
    uint32_t pics;          // pictures put on the panel
    uint32_t pics_lores;    // of those, drawn 360 wide (lever 7d)
    uint64_t render_us;     // drawing the source picture (core 0)
    uint64_t ppa_us;        // the PPA's scale and turn
    uint64_t blit_us;       // handing the buffer to the panel driver (the flip)
    uint64_t flipwait_us;   // waiting for the last flip to settle
    uint32_t same;          // pictures not drawn: the same as the one shown
    uint32_t under;         // frames that ended with the sound ring under a frame: behind real time
    uint32_t snd_short;     // speaker blocks the emulator could not fill (silence put in)
    uint32_t sndbuf_min;    // least sound frames waiting after a frame (reset at each line)
    uint32_t failed;        // pictures the PPA or the panel refused
    uint32_t draw_changes;  // changes of the draw rate by auto
} stats_counters_t;

// Not counted: how things stand when the line is made. A stack figure of
// -1 means that task does not run.
typedef struct {
    int         hz;          // frames a second of the Amiga's video (50 PAL)
    int         draw;        // a picture every draw-th frame (1, 2, 4)
    bool        draw_auto;   // draw set to auto: the rate changes by itself
    const char* view;
    bool        timer_pacing;  // paced by the timer, not the speaker
    uint32_t    int_free, int_min, psram_free;  // bytes (no largest block: that walks the heap)
    int         stk_emu, stk_pres, stk_snd, stk_keys, stk_usb, stk_hid, stk_log, stk_watch, stk_adz;  // bytes left
    uint32_t    pc;
    bool        halted;
    uint32_t    df0_reads;   // tracks read from DF0
} stats_state_t;

// The log line for the period from a to b (no newline). Returns its length.
int stats_line(char* buf, size_t len, const stats_counters_t* a, const stats_counters_t* b, const stats_state_t* s);

// The same figures as OVERLAY_ROWS rows of at most OVERLAY_COLS characters.
// Returns the number of rows.
int stats_rows(char rows[OVERLAY_ROWS][OVERLAY_COLS + 1], const stats_counters_t* a, const stats_counters_t* b,
               const stats_state_t* s);
