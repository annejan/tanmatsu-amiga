// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/gapfade.c with a 441 Hz sine in blocks of 256
// frames, as the speaker takes them:
//   - whole blocks come out as they went in;
//   - a block with sound in only its first part fades out, without a step
//     larger than the sine's own slope plus the fade's, and is silent
//     128 frames after the sound ended;
//   - the sound after the gap fades in the same way, and is as it went in
//     again 128 frames later;
//   - a gap in every block (the badge at 90 %) never steps either.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gapfade.h"

static int failed, checks;

#define CHECK(cond, what)                                   \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failed++;                                       \
            printf("FAIL: %s (line %d)\n", what, __LINE__); \
        }                                                   \
    } while (0)

#define HZ    44100
#define BLOCK 256
#define AMP   12000.0

static uint32_t made;  // the sine's next frame number

static int16_t sine(uint32_t n) {
    return (int16_t)(AMP * sin(2.0 * M_PI * 441.0 * n / HZ));
}

// A block with `filled` frames of the sine; the rest is rubbish that
// gapfade_block must write over
static void fill(int16_t* b, int filled) {
    for (int i = 0; i < BLOCK; i++) {
        if (i < filled) {
            b[2 * i]     = sine(made);
            b[2 * i + 1] = (int16_t)-sine(made);
            made++;
        } else {
            b[2 * i]     = 0x7ABC;
            b[2 * i + 1] = -0x7ABC;
        }
    }
}

static int prev_l, max_jump;

static void watch(const int16_t* b) {
    for (int i = 0; i < BLOCK; i++) {
        const int d = b[2 * i] - prev_l;
        max_jump    = d > max_jump ? d : -d > max_jump ? -d : max_jump;
        prev_l      = b[2 * i];
    }
}

int main(void) {
    // The largest step allowed: the sine's own between two frames, and the
    // fade's (the amplitude in 128 frames), with 5 % (a click is thousands)
    const int limit = (int)((AMP * 2.0 * M_PI * 441.0 / HZ + AMP / GAPFADE_FULL) * 1.05);

    gapfade_t g;
    int16_t   b[BLOCK * 2], want[BLOCK * 2];
    gapfade_init(&g);

    // Whole blocks: as they went in
    int same = 1;
    for (int n = 0; n < 50; n++) {
        fill(b, BLOCK);
        memcpy(want, b, sizeof(b));
        const int missing = gapfade_block(&g, b, BLOCK, BLOCK);
        same              = same && missing == 0 && memcmp(want, b, sizeof(b)) == 0;
        watch(b);
    }
    CHECK(same, "whole blocks: as they went in");

    // One block with 100 frames of sound: fades out, silent after 128 more
    fill(b, 100);
    CHECK(gapfade_block(&g, b, BLOCK, 100) == BLOCK - 100, "a short block: the frames without sound");
    watch(b);
    CHECK(b[2 * 99] == sine(made - 1), "a short block: the sound itself is not touched");
    CHECK(b[2 * 100] != 0x7ABC && b[2 * 101 + 1] != -0x7ABC, "a short block: the rest is written");
    CHECK(b[2 * (100 + GAPFADE_FULL - 1)] == 0 && b[2 * BLOCK - 2] == 0 && b[2 * BLOCK - 1] == 0,
          "a short block: silent 128 frames after the sound");

    // The sound comes back: fades in, as it went in after 128 frames
    fill(b, BLOCK);
    memcpy(want, b, sizeof(b));
    CHECK(gapfade_block(&g, b, BLOCK, BLOCK) == 0, "after the gap: a whole block");
    watch(b);
    CHECK(b[0] == 0 || (b[0] < 200 && b[0] > -200), "after the gap: starts near silence");
    CHECK(memcmp(want + 2 * GAPFADE_FULL, b + 2 * GAPFADE_FULL, sizeof(b) - 2 * GAPFADE_FULL * sizeof(int16_t)) == 0,
          "after the gap: as it went in after 128 frames");
    fill(b, BLOCK);
    memcpy(want, b, sizeof(b));
    gapfade_block(&g, b, BLOCK, BLOCK);
    watch(b);
    CHECK(memcmp(want, b, sizeof(b)) == 0, "the next block: as it went in");
    CHECK(max_jump <= limit, "one gap: no click");
    printf("one gap: largest step %d (limit %d)\n", max_jump, limit);

    // A gap in most blocks, of every length (also 0 frames of sound, and
    // gaps shorter than a fade)
    max_jump  = 0;
    int short_blocks = 0;
    for (int n = 0; n < 4000; n++) {
        const int filled = n % 3 == 0 ? BLOCK : (n * 37) % (BLOCK + 1);
        fill(b, filled);
        short_blocks += gapfade_block(&g, b, BLOCK, filled) > 0;
        watch(b);
    }
    CHECK(short_blocks > 2000, "many gaps: counted");
    CHECK(max_jump <= limit, "many gaps: no click");
    printf("many gaps: %d short blocks, largest step %d (limit %d)\n", short_blocks, max_jump, limit);

    printf("gapfadetest: %d of %d checks pass\n", checks - failed, checks);
    return failed ? 1 : 0;
}
