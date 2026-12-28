// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A gamepad's right stick as the Amiga's mouse: counts by time, so the
// pointer is as fast at 25 frames a second as at 50. Plain C, no ESP-IDF:
// usb_hid.c calls it on the badge, hosttest/padmousetest.c on the PC.
//
// The stick's place is the port kit's byte for each axis, 128 in the
// middle. Nothing moves inside the dead zone. Past it the speed grows by a
// curve: slow near the middle for exact pointing, PADMOUSE_SPEED counts a
// second at full tilt, the same in every direction.
//
// Where the stick lies when the pad comes (padmouse_plug()) is its rest. An
// axis that rests away from the middle (a worn stick, or a trigger that the
// pad reports as this axis: it rests at one end) gets a band of its own
// around the middle, as wide as its rest and a little more: the pointer
// never creeps there, and an axis that rests at an end never moves it.

#pragma once

#include <stdint.h>

#define PADMOUSE_DEAD        24      // of 127: the dead zone, by the stick's distance from the middle
#define PADMOUSE_FULL        120     // of 127: full speed from here (not every stick reaches 127)
#define PADMOUSE_SPEED       430.0f  // counts a second at full tilt: Workbench's 640 across in 1.5 s
#define PADMOUSE_REST_NOISE  8       // of 127: a rest this near the middle needs no band of its own
#define PADMOUSE_REST_MARGIN 12      // of 127: how much wider than the rest that band is
#define PADMOUSE_STEP_MAX_US 100000  // a longer gap between two steps counts as this (a stall, a disk)

typedef struct {
    int   band[2];  // x, y: within this of the middle the axis reads as the middle (0: no band)
    float part[2];  // the part of a count that is still to go
} padmouse_t;

// The pad has come: its stick lies at rx, ry
void padmouse_plug(padmouse_t* p, uint8_t rx, uint8_t ry);
// us microseconds later the stick is at rx, ry: the counts to move (dy: down positive)
void padmouse_step(padmouse_t* p, uint8_t rx, uint8_t ry, int64_t us, int* dx, int* dy);
// Nothing is still to go (the menu, the pad pulled out, port 1 a joystick)
void padmouse_stop(padmouse_t* p);
// Counts a second for a tilt of 0 (the dead zone's edge) to 1 (full)
float padmouse_speed(float tilt);
