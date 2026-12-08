// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The ways the Amiga's picture goes onto the 800x480 panel. Each view says
// which part of esp32ami's 720x568 picture (hires pixels across, every beam
// line twice down) becomes a source picture, and the PPA's factors from
// there to the panel. Plain C: the host test (hosttest/) uses it as is.

#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    VIEW_PAL,       // 256 beam lines (the usual window) to 480 rows: the default
    VIEW_OVERSCAN,  // all 284 beam lines, 720 columns at 15/16
    VIEW_WIDE,      // the middle 640 columns over the panel's full width
    VIEW_LACE,      // both fields of 256 lines: 512 picture lines to 480
    VIEW_PLAIN,     // factor 1 both ways: 240 beam lines, each drawn twice
    VIEW_COUNT
} view_t;

#define VIEW_SRC_MAX_W 720
#define VIEW_SRC_MAX_H 512
#define VIEW_PANEL_W   800
#define VIEW_PANEL_H   480

typedef struct {
    const char* name;
    int x0, w;         // columns of the 720-wide line (even)
    int y0, ystep;     // first picture line (0..567) and the step between source rows
    int lines;         // source lines read from the Amiga
    int repeat;        // each one this many rows in the source picture (plain: 2)
    int sx16, sy16;    // the PPA's factors in sixteenths (its step)
    bool lores_ok;     // may take the 360-wide lores lines (patch lever 7d)
} view_info_t;

const view_info_t* view_info(view_t view);

// The source picture of a view: its size and the factors (lores: half as
// wide, twice the x factor).
typedef struct {
    int src_w, src_h;     // the picture the PPA reads
    float scale_x, scale_y;
    int out_w, out_h;     // what it becomes on the panel (landscape)
    int out_x, out_y;     // centred
} view_layout_t;

void view_layout(view_t view, bool lores, view_layout_t* out);

// Draws a view's source picture into pic (src_w wide). line(y, dst) draws
// picture line y into dst: 720 pixels, or 360 with lores (the Amiga's
// render calls). tmp: a line of 1440 pixels for a super-hires frame
// (width > 720), whose pixels are halved. Returns the rows drawn.
typedef void (*view_line_fn)(int y, uint16_t* dst);
int view_render(view_t view, bool lores, int frame_width, view_line_fn line, uint16_t* pic, uint16_t* tmp);
