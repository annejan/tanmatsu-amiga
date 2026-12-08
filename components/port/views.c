// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See views.h. Picture lines: esp32ami's picture shows PAL beam lines 29 to
// 312, each twice (y = 2 * (beam - 29), plus 1 for the short field in
// interlace). The usual 256-line window starts at beam line 44: picture
// line 30.

#include "views.h"

#include <string.h>

static const view_info_t views[VIEW_COUNT] = {
    // name        x0   w    y0  ystep lines repeat sx16 sy16 lores
    [VIEW_PAL]      = {"pal", 0, 720, 30, 2, 256, 1, 16, 30, true},       // 720x480
    [VIEW_OVERSCAN] = {"overscan", 0, 720, 0, 2, 284, 1, 15, 27, true},   // 675x479
    [VIEW_WIDE]     = {"wide", 40, 640, 30, 2, 256, 1, 20, 30, true},     // 800x480
    [VIEW_LACE]     = {"lace", 0, 720, 30, 1, 512, 1, 16, 15, true},      // 720x480
    [VIEW_PLAIN]    = {"plain", 0, 720, 46, 2, 240, 2, 16, 16, false},    // 720x480
};

const view_info_t* view_info(view_t view) {
    return &views[view < VIEW_COUNT ? view : VIEW_PAL];
}

// What the PPA makes of n pixels at f sixteenths (as ppa_srm.c works it out)
static int scaled(int n, int f16) {
    return (f16 / 16) * n + (f16 % 16) * n / 16;
}

void view_layout(view_t view, bool lores, view_layout_t* out) {
    const view_info_t* v = view_info(view);
    lores                = lores && v->lores_ok;
    out->src_w           = lores ? v->w / 2 : v->w;
    out->src_h           = v->lines * v->repeat;
    const int sx16       = lores ? v->sx16 * 2 : v->sx16;
    out->scale_x         = sx16 / 16.0f;
    out->scale_y         = v->sy16 / 16.0f;
    out->out_w           = scaled(out->src_w, sx16);
    out->out_h           = scaled(out->src_h, v->sy16);
    out->out_x           = (VIEW_PANEL_W - out->out_w) / 2;
    out->out_y           = (VIEW_PANEL_H - out->out_h) / 2;
}

int view_render(view_t view, bool lores, int frame_width, view_line_fn line, uint16_t* pic, uint16_t* tmp) {
    const view_info_t* v = view_info(view);
    lores                = lores && v->lores_ok;
    const int w          = lores ? v->w / 2 : v->w;
    const int x0         = lores ? v->x0 / 2 : v->x0;
    int       row        = 0;
    for (int i = 0; i < v->lines; i++) {
        const int y   = v->y0 + i * v->ystep;
        uint16_t* dst = pic + (size_t)row * w;
        if (frame_width > VIEW_SRC_MAX_W && !lores) {
            // Super-hires (ECS): every other pixel of the 1440-wide line
            line(y, tmp);
            for (int x = 0; x < w; x++) {
                dst[x] = tmp[2 * (v->x0 + x)];
            }
        } else if (x0 == 0) {
            line(y, dst);
        } else {
            line(y, tmp);
            memcpy(dst, tmp + x0, (size_t)w * sizeof(uint16_t));
        }
        row++;
        for (int r = 1; r < v->repeat; r++, row++) {
            memcpy(pic + (size_t)row * w, dst, (size_t)w * sizeof(uint16_t));
        }
    }
    return row;
}
