// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// USB mice and gamepads through the port kit's tpk_badge_hid. From the
// uae4all port's port/usb_hid.c (this repository, up to 0.1.0), without
// SDL: the mouse goes to amiga_mouse(), a gamepad to the joystick in port 2,
// and its right stick is the mouse too. While the menu shows, both go to the
// menu.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "tpk_menu.h"
#include "tpk_menu_port.h"

// Starts the USB host now, on the caller's task (its own tasks on core 0).
// main.c calls it before its first screen, so that a gamepad, a mouse and a
// USB keyboard answer the questions at the start; a gamepad or a mouse that
// is plugged in later is taken up as it comes. A second call does nothing.
// Up to 0.16.4 the host started three seconds after the Amiga; now it takes
// its memory before the Amiga takes its own, at the same place in every run.
void usb_hid_start(void);

// What the start took, measured around it: bytes of internal memory and of
// PSRAM, what was free of both after it, and how long it took. (What a
// device takes when it is plugged in comes later and is not in it.) False:
// the host did not start, and all of *cost is zero.
typedef struct {
    int internal, psram;
    int internal_free, psram_free;
    int ms;
} usb_hid_cost_t;
bool usb_hid_cost(usb_hid_cost_t* cost);

// Before going back to the launcher
void usb_hid_stop(void);

// The mouse's movement since the last call and its buttons now (bit 0 left,
// 1 right; with a press and release in between, the press shows once). The
// wheel's click is not the Amiga's: it opens the menu. False when nothing
// changed.
bool usb_hid_poll_mouse(int* dx, int* dy, uint8_t* buttons);

// A gamepad as Amiga joystick bits (AMIGA_JOY_*: d-pad or left stick,
// any of the first four buttons fire) and, for the CD32, the CD32 pad's
// other buttons (AMIGA_CD32_*). False when nothing changed.
bool usb_hid_poll_pad(uint8_t* joy, uint8_t* cd32);

// The CD32's pad (true) or a joystick: the CD32's buttons by the
// gamepad's: 1 red (fire), 2 blue, 3 yellow, 4 green, 5 and 7 the left
// shoulder, 6 and 8 the right, 9 and 10 (select, start) play
void usb_hid_cd32(bool on);

// The gamepad's right stick as the mouse in port 1 (padmouse.h): the counts
// it moved since the last call, by the time between the two calls, and the
// mouse buttons on the pad (bit 0 left, 1 right): the right stick pressed in
// is the left button, the left stick pressed in the right one; without the
// CD32's pad the right shoulder buttons are the left button too and the left
// shoulder buttons the right one. Call it once a frame, after
// usb_hid_poll_pad(). mouse: false while port 1 is a joystick; nothing moves
// and no button is down then. False when nothing moved and no button
// changed.
bool usb_hid_poll_stick(bool mouse, int* dx, int* dy, uint8_t* buttons);


// The menu was asked for since the last call: by the gamepad's Home, or its
// Select with Start, or by a click of the mouse's wheel. *by: which of them.
// (From what usb_hid_poll_mouse() and usb_hid_poll_pad() saw.)
bool usb_hid_menu_wanted(tpk_device_t* by);

// While the menu shows: the gamepad and the mouse for the menu
// (tpk_menu_port_usb()). Without one, all of *usb is zero. The gamepad is
// the next change of what is down that no call had yet (the port kit's
// badge_hid_look()): a press that began and ended between two calls, while
// a page was drawn or a folder read, still comes. hosttest/looktest.c.
void usb_hid_menu(tpk_menu_usb_t* usb);

// The menu has closed: how far the mouse went in it is not the Amiga's, and
// a button that is still down from choosing in it is no press for the Amiga
// until it was let go. The time in the menu is no time for the right stick.
void usb_hid_menu_closed(void);
