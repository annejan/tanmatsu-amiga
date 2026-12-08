// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// The Tanmatsu's panel: one PPA scale-and-turn pass from a source picture
// into the panel driver's back buffer, then a flip. See panel.c.

#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "views.h"

typedef struct {
    int64_t ppa_us;       // the PPA's pass
    int64_t blit_us;      // handing the buffer to the driver
    int64_t flipwait_us;  // waiting for the last flip to settle first
} panel_times_t;

esp_err_t panel_init(void);

// A source picture of VIEW_SRC_MAX_W x VIEW_SRC_MAX_H pixels, 64-byte
// aligned, in PSRAM (what the PPA reads).
uint16_t* panel_alloc_source(void);

// Puts pic (l->src_w x l->src_h) on the panel as the layout says. A new place
// on the panel (out_x, out_y, out_w, out_h) first paints both buffers black.
esp_err_t panel_present(const uint16_t* pic, const view_layout_t* l, panel_times_t* times);
