// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See overlay.h.

#include "overlay.h"

#include <string.h>

#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"

#define BOX_COLOUR  0xFF101830u  // dark blue
#define TEXT_COLOUR 0xFFFFFFFFu

void overlay_draw(overlay_t* o, const char* const* lines, int count) {
    if (count > OVERLAY_ROWS) {
        count = OVERLAY_ROWS;
    }
    o->rows = 0;
    o->w    = 0;
    if (count <= 0) {
        return;
    }
    int longest = 0;
    for (int i = 0; i < count; i++) {
        int n = (int)strlen(lines[i]);
        if (n > longest) {
            longest = n;
        }
    }
    if (longest > OVERLAY_COLS) {
        longest = OVERLAY_COLS;
    }
    pax_buf_t buf;
    if (!pax_buf_init(&buf, o->px, OVERLAY_W, OVERLAY_H, PAX_BUF_16_565RGB)) {
        return;
    }
    pax_background(&buf, BOX_COLOUR);
    for (int i = 0; i < count; i++) {
        char text[OVERLAY_COLS + 1];
        strncpy(text, lines[i], OVERLAY_COLS);
        text[OVERLAY_COLS] = '\0';
        pax_draw_text(&buf, TEXT_COLOUR, pax_font_sky_mono, 9, 3, 2 + i * OVERLAY_ROW_H, text);
    }
    pax_buf_destroy(&buf);
    o->w    = longest * 7 + 6;
    o->rows = count;
}

void overlay_put(const overlay_t* o, uint16_t* pic, int pic_w, int pic_h, int x, int y) {
    if (o->rows == 0 || x < 0 || y < 0) {
        return;
    }
    int w = o->w;
    int h = o->rows * OVERLAY_ROW_H + 4;
    if (x + w > pic_w) {
        w = pic_w - x;
    }
    if (y + h > pic_h) {
        h = pic_h - y;
    }
    for (int r = 0; r < h; r++) {
        memcpy(pic + (size_t)(y + r) * pic_w + x, o->px[r], (size_t)w * sizeof(uint16_t));
    }
}
