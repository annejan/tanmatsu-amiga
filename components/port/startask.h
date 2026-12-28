// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The questions at the start (main.c) by a USB gamepad and a USB mouse: what
// the player did, from the gamepad's report and the mouse as the menu gets
// them (tpk_menu_usb_t, usb_hid_menu()). The same buttons and the same pace
// as in the menu (the port kit's tpk_menu.c):
// - the D-pad or the left stick moves; held, it comes again after 350 ms,
//   then every 90 ms, and from 1.2 seconds on every 35 ms;
// - the bottom button (A) or Start chooses, the right button (B) goes back;
// - the mouse's wheel moves, its left button chooses, its right button goes
//   back.
// What is down when a screen opens is no press: the button that answered the
// question before does not answer this one. A gamepad that is plugged in
// while a question shows works from its first report; so does one that
// sends nothing until it is touched.
//
// Nothing in here touches the hardware: hosttest/starttest.c plays it on the
// PC.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tpk_menu_port.h"

typedef enum {
    STARTASK_NONE,
    STARTASK_UP,
    STARTASK_DOWN,
    STARTASK_CHOOSE,
    STARTASK_BACK,
    STARTASK_OTHER,  // another button or direction of the gamepad: no answer, but "any key"
} startask_act_t;

typedef struct {
    bool     looked;        // false: the next look is the first of this screen
    bool     pad;           // a gamepad is in
    bool     repeated;      // the act of the last look was a held direction coming again
    uint32_t down;          // what the gamepad held at the last look
    uint32_t stale;         // of that, what it has held since the screen opened
    uint32_t fresh;         // what went down since and was not handed out yet
    uint8_t  clicks;        // the mouse's buttons, the same
    int      wheel;         // steps of the wheel not handed out yet
    uint32_t repeat_bits;   // the directions the repeat clock runs for
    uint32_t repeat_since;  // when they went down
    uint32_t repeat_at;     // when they come again
} startask_t;

// A screen opens
void startask_open(startask_t* s);

// One thing that the player did since the look before, or STARTASK_NONE.
// Called every 10 ms or so while a screen waits.
startask_act_t startask_look(startask_t* s, const tpk_menu_usb_t* usb, uint32_t now_ms);
