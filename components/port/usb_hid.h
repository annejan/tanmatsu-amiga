// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mice and gamepads through badge_hid (components/badge_hid). From
// the uae4all port's port/usb_hid.c (this repository, up to 0.1.0), without
// SDL: the mouse goes to amiga_mouse(), a gamepad to the joystick in port 2.

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Starts the USB host a few seconds from now (its tasks on core 0)
void usb_hid_start(void);

// Before going back to the launcher
void usb_hid_stop(void);

// The mouse's movement since the last call and its buttons now (bit 0 left,
// 1 right, 2 middle; with a press and release in between, the press shows
// once). False when nothing changed.
bool usb_hid_poll_mouse(int* dx, int* dy, uint8_t* buttons);

// A gamepad as Amiga joystick bits (AMIGA_JOY_*: d-pad or left stick,
// any of the first four buttons fire) and, for the CD32, the CD32 pad's
// other buttons (AMIGA_CD32_*). False when nothing changed.
bool usb_hid_poll_pad(uint8_t* joy, uint8_t* cd32);

// The CD32's pad (true) or a joystick: the CD32's buttons by the
// gamepad's: 1 red (fire), 2 blue, 3 yellow, 4 green, 5 and 7 the left
// shoulder, 6 and 8 the right, 9 and 10 (select, start) play
void usb_hid_cd32(bool on);
