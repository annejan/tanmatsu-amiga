// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// What the SDL 1.2 shim files (sdl12_*.c) share with each other and with the
// rest of the port.

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Size of the video mode the game set, or 320x200 before it set one.
void sdl12_video_size(int* w, int* h);

/// Called when the power button is pressed: the menu, or leave
/// (amiga_tanmatsu.cpp).
void amiga_tanmatsu_power(void);

/// Leave the emulator and return to the launcher. Does not return.
void amiga_tanmatsu_quit(void);

/// Press a key (an SDLK_ value) for this many milliseconds.
void sdl12_tap_key(int sym, int ms);

/// Where to draw the mouse cursor (sdl12_events.c): false when there is no
/// mouse, the game hid the cursor or the input is grabbed.
bool sdl12_mouse_cursor(int* x, int* y);

#ifdef __cplusplus
}
#endif
