// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The badge's keys as the Amiga's. The BSP reports keys as PS/2 set 1
// scancodes (bit 7 set on release, 0xE0xx for the escaped ones); the three
// space bars and the volume keys come as navigation events. This turns
// them into Amiga raw key codes, the joystick in port 2, mouse buttons and
// the port's own commands (the Fn layer). Plain C: the host test
// (hosttest/keystest.c) checks it.
//
//   keyboard              the Amiga's keys, by position
//   arrows                joystick in port 2, and the cursor keys
//   left space            joystick fire;  Fn + left space: left mouse button
//   middle space          Space;          Fn + middle space: right mouse button
//   right space           Space
//   Fn                    the Fn key or the logo key (meta)
//   Fn + left Alt         left Amiga;     Fn + right Alt: right Amiga
//   Fn + F1..F4           F7..F10
//   Fn + Backspace / Tab  Del / Help
//   Fn + right Shift      Caps Lock (it latches, as on the Amiga)
//   Fn + F, D, V, R, N    figures on screen, draw rate, view, reset, next disk in DF0
//   Fn + M, Fn + Esc      the menu (the power button opens it too)
//   USB keyboard only     Caps Lock; F11 or Insert: Help; Delete: Del
//
// While an Amiga key is down (Fn + Alt), Fn + a letter goes to the Amiga
// (Amiga+N, Amiga+M, ...), not to the app's commands.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define KEYS_SC_RELEASE 0x80
#define KEYS_SC_FN      0x55
#define KEYS_SC_SPACE   0x39
#define KEYS_SC_LOGO    0xE05B  // the logo key (left meta): a second Fn

typedef enum {
    KEYS_NAV_SPACE_L,
    KEYS_NAV_SPACE_M,
    KEYS_NAV_SPACE_R,
    KEYS_NAV_VOLUME_UP,
    KEYS_NAV_VOLUME_DOWN,
} keys_nav_t;

typedef enum {
    KEYS_CMD_NONE,
    KEYS_CMD_STATS,      // Fn+F: the figures on screen, on or off
    KEYS_CMD_DRAW,       // Fn+D: the draw rate: auto, every frame, every 2nd, every 4th
    KEYS_CMD_VIEW,       // Fn+V: the next view
    KEYS_CMD_RESET,      // Fn+R: the Amiga's reset
    KEYS_CMD_NEXT_DISK,  // Fn+N: the next disk image into DF0
    KEYS_CMD_MENU,       // Fn+M or Fn+Esc: the menu
    KEYS_CMD_VOLUME_UP,
    KEYS_CMD_VOLUME_DOWN,
} keys_cmd_t;

typedef struct {
    bool     fn;           // Fn held: the Fn key or the logo key
    bool     fn_key, fn_logo;
    bool     ralt_amiga;   // right Alt went down with Fn: right Amiga
    bool     caps;            // Caps Lock on (the Amiga's key is down while it is)
    uint8_t  joy;             // AMIGA_JOY_* bits
    uint8_t  mouse;           // bit 0 left, 1 right
    uint8_t  space_did[3];    // what each space bar did when it went down
    uint16_t fn_made[0x60];   // a key that went down with Fn: what it became (+1), to let go of the same
    uint8_t  held[16];        // Amiga keys down now (bit per raw code; Caps Lock is not counted)
} keys_t;

#define KEYS_MAX_OUT 3

typedef struct {
    int        n;  // Amiga keys to send
    uint8_t    code[KEYS_MAX_OUT];
    bool       down[KEYS_MAX_OUT];
    bool       joy_changed, mouse_changed;
    keys_cmd_t cmd;
} keys_out_t;

void keys_init(keys_t* k);
void keys_scancode(keys_t* k, uint32_t scancode, keys_out_t* out);
void keys_navigation(keys_t* k, keys_nav_t key, bool down, keys_out_t* out);

// Lets go of everything: the Amiga keys that are down (their codes into
// codes[], at most max; returns how many), the joystick and the mouse
// buttons (to 0). For the menu, which takes the keys while it is open: a
// key let go meanwhile would stay down on the Amiga. Caps Lock, Fn and the
// logo key stay as they are (the menu passes Fn's events on to
// keys_scancode()).
int keys_release_all(keys_t* k, uint8_t* codes, int max);
