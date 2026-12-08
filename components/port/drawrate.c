// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See drawrate.h.

#include "drawrate.h"

void draw_auto_restart(draw_auto_t* a) {
    a->frames = 0;
    a->late   = 0;
    a->sum_us = 0;
    a->calm   = 0;
    a->easy   = 0;
}

void draw_auto_init(draw_auto_t* a, uint32_t period_us) {
    a->period_us = period_us;
    a->div       = 1;
    a->hold      = DRAW_AUTO_HOLD_MIN;
    a->since_up  = DRAW_AUTO_RETRY;
    draw_auto_restart(a);
}

int draw_auto_frame(draw_auto_t* a, uint32_t frame_us, bool late) {
    a->frames++;
    a->late += late ? 1 : 0;
    a->sum_us += frame_us;
    if (a->frames < DRAW_AUTO_WINDOW) {
        return a->div;
    }
    // The window's end: its frames against real time
    const uint64_t sum    = a->sum_us;
    const uint64_t window = (uint64_t)a->period_us * (uint64_t)a->frames;
    const bool     behind = sum > window && a->late >= DRAW_AUTO_LATE;
    const bool     room   = a->late == 0 && 8 * sum <= 7 * window;
    const bool     much   = a->late == 0 && 5 * sum <= 3 * window;
    a->frames = 0;
    a->late   = 0;
    a->sum_us = 0;
    if (a->since_up < DRAW_AUTO_RETRY) {
        a->since_up++;
        if (a->since_up == DRAW_AUTO_RETRY && !behind) {
            a->hold = DRAW_AUTO_HOLD_MIN;  // the last step to more pictures held
        }
    }

    if (behind) {
        a->calm = 0;
        a->easy = 0;
        if (a->div < 4) {
            if (a->since_up < DRAW_AUTO_RETRY) {
                // Soon after a step to more pictures: wait longer next time
                a->hold = a->hold * 2 > DRAW_AUTO_HOLD_MAX ? DRAW_AUTO_HOLD_MAX : a->hold * 2;
            }
            a->since_up = DRAW_AUTO_RETRY;
            a->div *= 2;
        }
        return a->div;
    }
    a->calm = room ? a->calm + 1 : 0;
    a->easy = much ? a->easy + 1 : 0;
    if (a->div > 1 && (a->calm >= a->hold || a->easy >= DRAW_AUTO_HOLD_MIN)) {
        a->div /= 2;
        a->calm     = 0;
        a->easy     = 0;
        a->since_up = 0;
    }
    return a->div;
}
