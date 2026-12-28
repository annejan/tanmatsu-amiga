// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See padmouse.h.

#include "padmouse.h"

#include <math.h>

static int from_middle(uint8_t v) {
    const int d = (int)v - 128;
    return d < -127 ? -127 : d;
}

void padmouse_plug(padmouse_t* p, uint8_t rx, uint8_t ry) {
    const int rest[2] = {from_middle(rx), from_middle(ry)};
    for (int i = 0; i < 2; i++) {
        const int off = rest[i] < 0 ? -rest[i] : rest[i];
        p->band[i]    = off > PADMOUSE_REST_NOISE ? off + PADMOUSE_REST_MARGIN : 0;
        p->part[i]    = 0;
    }
}

void padmouse_stop(padmouse_t* p) {
    p->part[0] = 0;
    p->part[1] = 0;
}

float padmouse_speed(float tilt) {
    if (tilt <= 0) {
        return 0;
    }
    if (tilt > 1) {
        tilt = 1;
    }
    // (a fifth of it by the tilt, the rest by its square: 12 counts a
    // second at a tenth, 129 at half, all of it at the edge)
    return PADMOUSE_SPEED * tilt * (0.2f + 0.8f * tilt);
}

// An axis from the middle, -127 to 127, its band taken out: what lies past
// the band is stretched to the whole range again
static float axis(const padmouse_t* p, int i, uint8_t v) {
    const int d    = from_middle(v);
    const int off  = d < 0 ? -d : d;
    const int band = p->band[i];
    if (band >= 127 || off <= band) {
        return 0;
    }
    const float out = band ? (float)(off - band) * 127.0f / (float)(127 - band) : (float)off;
    return d < 0 ? -out : out;
}

void padmouse_step(padmouse_t* p, uint8_t rx, uint8_t ry, int64_t us, int* dx, int* dy) {
    *dx = 0;
    *dy = 0;
    const float x = axis(p, 0, rx), y = axis(p, 1, ry);
    const float r = sqrtf(x * x + y * y);
    if (r <= (float)PADMOUSE_DEAD) {
        padmouse_stop(p);
        return;
    }
    if (us <= 0) {
        return;
    }
    if (us > PADMOUSE_STEP_MAX_US) {
        us = PADMOUSE_STEP_MAX_US;
    }
    const float tilt = (r - (float)PADMOUSE_DEAD) / (float)(PADMOUSE_FULL - PADMOUSE_DEAD);
    const float go   = padmouse_speed(tilt) * (float)us / 1000000.0f;
    const float v[2] = {go * x / r, go * y / r};
    int         n[2];
    for (int i = 0; i < 2; i++) {
        p->part[i] += v[i];
        n[i]        = (int)p->part[i];  // (towards zero: the same both ways)
        p->part[i] -= (float)n[i];
    }
    *dx = n[0];
    *dy = n[1];
}
