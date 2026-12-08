// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The automatic draw rate ("auto"). The presenter on core 0 and the
// emulation on core 1 share the PSRAM bus: in heavy scenes the pictures
// slow the emulation down until it falls behind real time. In auto the
// presenter then draws a picture every 2nd frame, then every 4th, and goes
// back to every frame when there is room again.
//
// The emulation task calls draw_auto_frame() after each frame with the
// frame's time and whether the frame ended behind real time (the sound
// ring held less than one frame of sound, or with no sound: the frame took
// longer than a frame of real time). It decides once per window of
// DRAW_AUTO_WINDOW frames (half a second at 50 Hz):
//
//   fewer pictures  when the frames of the window took more than real time
//                   on average, and DRAW_AUTO_LATE or more of them ended
//                   behind: the ring's slack is used up and the emulation
//                   still loses time
//   more pictures   after `hold` windows in a row with no frame behind and
//                   frames of at most 7/8 of a frame's time on average
//                   (17.5 ms at 50 Hz); or after DRAW_AUTO_HOLD_MIN windows
//                   in a row of at most 3/5 of a frame's time (12 ms),
//                   whatever `hold` is
//
// 7/8: twice as many pictures add about 1.1 (4 to 2) to 1.2 (2 to 1) times
// to the frame time, if the pictures take 35 to 60 % of a frame's time
// from the emulation (not measured alone on the badge). 17.5 ms then gives
// 19 to 21 ms. A step that was too much falls behind slowly; the back-off
// below makes the next try wait longer. A lower level (16 ms) kept auto at
// every 2nd frame in scenes that run at full speed at every frame (18 to
// 19.5 ms in the badge's log of Desert Dream).
//
// `hold` starts at DRAW_AUTO_HOLD_MIN windows (2 s). When the emulation
// falls behind within DRAW_AUTO_RETRY windows (5 s) of a step to more
// pictures, the step was too much: `hold` doubles, up to DRAW_AUTO_HOLD_MAX
// windows (16 s). A step to more pictures that holds DRAW_AUTO_RETRY
// windows sets `hold` back to DRAW_AUTO_HOLD_MIN.
//
// Plain C, no FreeRTOS: the host test (hosttest/drawtest.c) checks it.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define DRAW_AUTO 0  // the draw setting "auto" (1, 2, 4: a picture every frame, 2nd, 4th)

#define DRAW_AUTO_WINDOW   25  // frames in a window
#define DRAW_AUTO_LATE     5   // frames behind in a window, for fewer pictures
#define DRAW_AUTO_HOLD_MIN 4   // windows
#define DRAW_AUTO_HOLD_MAX 32
#define DRAW_AUTO_RETRY    10

typedef struct {
    uint32_t period_us;  // a frame of real time (20000 at 50 Hz)
    int      div;        // a picture every div-th frame: 1, 2 or 4
    int      frames;     // frames in this window so far
    int      late;       // of those: ended behind real time
    uint32_t sum_us;     // their time
    int      calm;       // windows in a row with room for more pictures
    int      easy;       // windows in a row with much room
    int      hold;       // calm windows needed for more pictures
    int      since_up;   // windows since the last step to more pictures
} draw_auto_t;

// Every frame, for a frame of period_us of real time
void draw_auto_init(draw_auto_t* a, uint32_t period_us);

// A new window from now; the draw rate stays (after a pause)
void draw_auto_restart(draw_auto_t* a);

// One frame: its time and whether it ended behind real time. Returns the
// draw rate now (1, 2 or 4).
int draw_auto_frame(draw_auto_t* a, uint32_t frame_us, bool late);
