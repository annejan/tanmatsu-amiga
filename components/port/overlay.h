// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Text over the picture: the figures (Fn+F) and short notices. The text is
// drawn once per change into a box of its own (PAX's 7x9 font), and the
// presenter copies the box into each source picture, where the PPA scales
// it with the rest. No FreeRTOS in here: port.c keeps the box behind a lock.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define OVERLAY_ROWS  8
#define OVERLAY_COLS  41
#define OVERLAY_ROW_H 10
#define OVERLAY_W     (OVERLAY_COLS * 7 + 6)
#define OVERLAY_H     (OVERLAY_ROWS * OVERLAY_ROW_H + 4)

typedef struct {
    int      rows;  // 0: nothing shown
    int      w;     // the box's width in use
    uint16_t px[OVERLAY_H][OVERLAY_W];
} overlay_t;

// Draws the lines (at most OVERLAY_ROWS, each cut to OVERLAY_COLS) into
// the box; no lines: the box is hidden.
void overlay_draw(overlay_t* o, const char* const* lines, int count);

// Copies the box into a source picture (pic_w x pic_h), at (x, y).
void overlay_put(const overlay_t* o, uint16_t* pic, int pic_w, int pic_h, int x, int y);
