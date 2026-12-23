// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// A gap in the sound without a click. When the emulation is slower than
// real time (a heavy A1200 demo at 86-98 % on the badge), the sound ring
// runs dry and the speaker's block is only partly filled. A step from the
// last sample to silence and back is a click, and many of them crackle.
// Here the last sample fades to silence over 128 frames (2.9 ms), and the
// sound fades in again when it comes back. The pitch never changes: a
// pace that followed the emulation's speed wobbled like a tape under a
// finger on the badge. A whole block is not touched. Plain C: the PC
// checks use it too.

#pragma once

#include <stdint.h>

#define GAPFADE_FULL 128  // frames of a fade

typedef struct {
    int32_t gain;            // 0 (silent) to GAPFADE_FULL
    int16_t hold_l, hold_r;  // the last frame of sound, before the gain
} gapfade_t;

void gapfade_init(gapfade_t* g);

// block: `frames` stereo frames, of which the first `filled` hold sound;
// the rest is written here. Returns the frames without sound.
int gapfade_block(gapfade_t* g, int16_t* block, int frames, int filled);
