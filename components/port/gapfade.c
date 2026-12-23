// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// See gapfade.h.

#include "gapfade.h"

void gapfade_init(gapfade_t* g) {
    g->gain   = GAPFADE_FULL;
    g->hold_l = 0;
    g->hold_r = 0;
}

int gapfade_block(gapfade_t* g, int16_t* block, int frames, int filled) {
    if (filled < 0) {
        filled = 0;
    }
    if (filled >= frames && g->gain == GAPFADE_FULL) {
        // A whole block at full gain: as it is
        g->hold_l = block[2 * frames - 2];
        g->hold_r = block[2 * frames - 1];
        return 0;
    }
    for (int i = 0; i < frames; i++) {
        if (i < filled) {
            g->hold_l = block[2 * i];
            g->hold_r = block[2 * i + 1];
            g->gain  += g->gain < GAPFADE_FULL ? 1 : 0;
        } else {
            // No sound: the last frame again, fading
            g->gain -= g->gain > 0 ? 1 : 0;
        }
        block[2 * i]     = (int16_t)((int32_t)g->hold_l * g->gain / GAPFADE_FULL);
        block[2 * i + 1] = (int16_t)((int32_t)g->hold_r * g->gain / GAPFADE_FULL);
    }
    return filled < frames ? frames - filled : 0;
}
