// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/keys.c: scancodes in, Amiga keys, joystick, mouse
// buttons and commands out.

#include <stdio.h>
#include <string.h>

#include "amiga.h"
#include "keys.h"

static int failed, checks;

#define CHECK(cond, what)                                   \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failed++;                                       \
            printf("FAIL: %s (line %d)\n", what, __LINE__); \
        }                                                   \
    } while (0)

static keys_out_t sc(keys_t* k, unsigned code) {
    keys_out_t o;
    keys_scancode(k, code, &o);
    return o;
}

static keys_out_t nav(keys_t* k, keys_nav_t key, bool down) {
    keys_out_t o;
    keys_navigation(k, key, down, &o);
    return o;
}

int main(void) {
    keys_t     k;
    keys_out_t o;
    keys_init(&k);

    o = sc(&k, 0x1E);  // A
    CHECK(o.n == 1 && o.code[0] == 0x20 && o.down[0], "A down is Amiga $20");
    o = sc(&k, 0x1E | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x20 && !o.down[0], "A up");
    o = sc(&k, 0x29);  // `
    CHECK(o.n == 1 && o.code[0] == 0x00, "backtick is Amiga $00");
    o = sc(&k, 0x1C);
    CHECK(o.n == 1 && o.code[0] == 0x44, "Enter is Return $44");
    o = sc(&k, 0x01);
    CHECK(o.n == 1 && o.code[0] == 0x45, "Esc is $45");
    o = sc(&k, 0xE05B);
    CHECK(o.n == 0 && k.fn, "logo key is Fn");
    o = sc(&k, 0x21);
    CHECK(o.n == 0 && o.cmd == KEYS_CMD_STATS, "logo+F: figures");
    sc(&k, 0x21 | 0x80);
    o = sc(&k, 0xE038);
    CHECK(o.n == 1 && o.code[0] == 0x67 && o.down[0], "logo+right Alt: right Amiga");
    sc(&k, 0xE05B | 0x80);
    o = sc(&k, 0xE038 | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x67 && !o.down[0], "right Alt up after the logo key: right Amiga up");
    o = sc(&k, 0xE038);
    CHECK(o.n == 1 && o.code[0] == 0x65, "right Alt alone is right Alt");
    sc(&k, 0xE038 | 0x80);
    CHECK(!k.fn, "logo key let go: no Fn");

    // Arrows: joystick and cursor key
    o = sc(&k, 0xE048);
    CHECK(o.n == 1 && o.code[0] == 0x4C && o.joy_changed && k.joy == AMIGA_JOY_UP, "up: cursor and joystick");
    o = sc(&k, 0xE048 | 0x80);
    CHECK(o.n == 1 && !o.down[0] && k.joy == 0, "up released");

    // Caps Lock latches
    o = sc(&k, 0x3A);
    CHECK(o.n == 1 && o.code[0] == 0x62 && o.down[0], "Caps on");
    o = sc(&k, 0x3A | 0x80);
    CHECK(o.n == 0, "Caps release sends nothing");
    o = sc(&k, 0x3A);
    CHECK(o.n == 1 && o.code[0] == 0x62 && !o.down[0], "Caps off");

    // The Fn layer
    sc(&k, 0x55);
    o = sc(&k, 0x3B);  // F1
    CHECK(o.n == 1 && o.code[0] == 0x56 && o.down[0], "Fn+F1 is F7");
    sc(&k, 0x55 | 0x80);  // Fn let go first
    o = sc(&k, 0x3B | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x56 && !o.down[0], "F1 up after Fn: F7 up");
    sc(&k, 0x55);
    o = sc(&k, 0x0E);
    CHECK(o.n == 1 && o.code[0] == 0x46, "Fn+Backspace is Del");
    sc(&k, 0x0E | 0x80);
    o = sc(&k, 0x0F);
    CHECK(o.n == 1 && o.code[0] == 0x5F, "Fn+Tab is Help");
    sc(&k, 0x0F | 0x80);
    o = sc(&k, 0x19);
    CHECK(o.n == 1 && o.code[0] == 0x73 && o.down[0], "Fn+P is the CDTV's play/pause ($73)");
    o = sc(&k, 0x19 | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x73 && !o.down[0], "P up after Fn: $73 up");
    o = sc(&k, 0x1F);
    CHECK(o.n == 1 && o.code[0] == 0x72, "Fn+S is the CDTV's stop ($72)");
    sc(&k, 0x1F | 0x80);
    o = sc(&k, 0x1B);
    CHECK(o.n == 1 && o.code[0] == 0x75, "Fn+] is the CDTV's next track ($75)");
    sc(&k, 0x1B | 0x80);
    o = sc(&k, 0x38);
    CHECK(o.n == 1 && o.code[0] == 0x66, "Fn+left Alt is left Amiga");
    sc(&k, 0x38 | 0x80);
    o = sc(&k, 0x21);
    CHECK(o.n == 0 && o.cmd == KEYS_CMD_STATS, "Fn+F: figures");
    o = sc(&k, 0x21 | 0x80);
    CHECK(o.n == 0 && o.cmd == KEYS_CMD_NONE, "F up after Fn+F: nothing");
    CHECK(sc(&k, 0x20).cmd == KEYS_CMD_DRAW, "Fn+D: draw rate");
    CHECK(sc(&k, 0x2F).cmd == KEYS_CMD_VIEW, "Fn+V: view");
    CHECK(sc(&k, 0x13).cmd == KEYS_CMD_RESET, "Fn+R: reset");
    CHECK(sc(&k, 0x31).cmd == KEYS_CMD_NEXT_DISK, "Fn+N: next disk");
    o = sc(&k, 0x1E);
    CHECK(o.n == 1 && o.code[0] == 0x20, "Fn+A is still A");

    // Space bars: Fn+left and Fn+middle are mouse buttons
    o = nav(&k, KEYS_NAV_SPACE_L, true);
    CHECK(o.mouse_changed && k.mouse == 1, "Fn+left space: left button");
    sc(&k, 0x55 | 0x80);
    o = nav(&k, KEYS_NAV_SPACE_L, false);
    CHECK(o.mouse_changed && k.mouse == 0, "left space up after Fn: button up");
    o = nav(&k, KEYS_NAV_SPACE_L, true);
    CHECK(o.joy_changed && (k.joy & AMIGA_JOY_FIRE), "left space: fire");
    o = nav(&k, KEYS_NAV_SPACE_L, false);
    CHECK(o.joy_changed && !(k.joy & AMIGA_JOY_FIRE), "fire released");
    o = nav(&k, KEYS_NAV_SPACE_M, true);
    CHECK(o.n == 1 && o.code[0] == 0x40 && o.down[0], "middle space: Space");
    nav(&k, KEYS_NAV_SPACE_M, false);
    sc(&k, 0x55);
    o = nav(&k, KEYS_NAV_SPACE_M, true);
    CHECK(o.mouse_changed && k.mouse == 2, "Fn+middle space: right button");
    o = nav(&k, KEYS_NAV_SPACE_M, false);
    CHECK(o.mouse_changed && k.mouse == 0, "right button up");
    o = nav(&k, KEYS_NAV_SPACE_R, true);
    CHECK(o.n == 1 && o.code[0] == 0x40, "right space: Space, also with Fn");
    CHECK(nav(&k, KEYS_NAV_VOLUME_UP, true).cmd == KEYS_CMD_VOLUME_UP, "volume up");
    nav(&k, KEYS_NAV_SPACE_R, false);
    sc(&k, 0x55 | 0x80);

    // The menu: Fn+M and Fn+Esc (Esc alone is the Amiga's Esc)
    sc(&k, 0x55);
    o = sc(&k, 0x32);
    CHECK(o.n == 0 && o.cmd == KEYS_CMD_MENU, "Fn+M: the menu");
    sc(&k, 0x32 | 0x80);
    o = sc(&k, 0x01);
    CHECK(o.n == 0 && o.cmd == KEYS_CMD_MENU, "Fn+Esc: the menu");
    sc(&k, 0x01 | 0x80);
    sc(&k, 0x55 | 0x80);
    sc(&k, 0xE05B);
    CHECK(sc(&k, 0x32).cmd == KEYS_CMD_MENU, "logo+M: the menu");
    sc(&k, 0x32 | 0x80);
    sc(&k, 0xE05B | 0x80);
    o = sc(&k, 0x32);
    CHECK(o.n == 1 && o.code[0] == 0x37 && o.cmd == KEYS_CMD_NONE, "M alone is M");
    sc(&k, 0x32 | 0x80);

    // Letting go of everything (the menu opens): the keys down, the
    // joystick and the mouse buttons; Caps Lock and Fn stay
    keys_init(&k);
    sc(&k, 0x3A);                    // Caps on
    sc(&k, 0x1E);                    // A down
    sc(&k, 0x2A);                    // left Shift down
    sc(&k, 0xE04B);                  // left: cursor and joystick
    nav(&k, KEYS_NAV_SPACE_L, true); // fire
    sc(&k, 0x55);                    // Fn
    nav(&k, KEYS_NAV_SPACE_M, true); // right mouse button
    sc(&k, 0x38);                    // Fn+left Alt: left Amiga down
    uint8_t codes[16];
    int     n = keys_release_all(&k, codes, 16);
    CHECK(n == 4, "four Amiga keys were down");
    bool a = false, shift = false, left = false, lamiga = false;
    for (int i = 0; i < n; i++) {
        a      = a || codes[i] == 0x20;
        shift  = shift || codes[i] == 0x60;
        left   = left || codes[i] == 0x4F;
        lamiga = lamiga || codes[i] == 0x66;
    }
    CHECK(a && shift && left && lamiga, "A, Shift, cursor left and left Amiga to let go");
    CHECK(k.joy == 0 && k.mouse == 0 && k.fn && k.caps, "joystick and mouse let go; Caps and Fn stay");
    CHECK(keys_release_all(&k, codes, 16) == 0, "nothing down after that");
    o = sc(&k, 0x1E | 0x80);
    CHECK(o.n == 1 && !o.down[0], "A's release after the menu: an up the Amiga ignores");
    o = sc(&k, 0x38 | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x64 && !o.down[0], "left Alt's release after: plain left Alt up");
    CHECK(sc(&k, 0x21).cmd == KEYS_CMD_STATS, "Fn still down after the menu: Fn+F");
    sc(&k, 0x21 | 0x80);
    sc(&k, 0x55 | 0x80);
    CHECK(!k.fn, "Fn up after the menu: Fn let go");
    o = sc(&k, 0x1E);
    sc(&k, 0x1E | 0x80);
    CHECK(keys_release_all(&k, codes, 16) == 0, "a key down and up is not held");

    // Amiga + a letter (Fn + Alt, then the letter) is the Amiga's, not a command
    keys_init(&k);
    sc(&k, 0x55);   // Fn
    o = sc(&k, 0x38);
    CHECK(o.n == 1 && o.code[0] == 0x66 && o.down[0], "Fn+left Alt: left Amiga down");
    o = sc(&k, 0x31);  // N
    CHECK(o.n == 1 && o.code[0] == 0x36 && o.down[0] && o.cmd == KEYS_CMD_NONE, "left Amiga+N: N, not next disk");
    o = sc(&k, 0x31 | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x36 && !o.down[0], "N up");
    o = sc(&k, 0x32);  // M
    CHECK(o.n == 1 && o.code[0] == 0x37 && o.cmd == KEYS_CMD_NONE, "left Amiga+M: M, not the menu");
    sc(&k, 0x32 | 0x80);
    o = sc(&k, 0x3B);  // F1
    CHECK(o.n == 1 && o.code[0] == 0x56, "left Amiga+Fn+F1: still F7");
    sc(&k, 0x3B | 0x80);
    o = sc(&k, 0x38 | 0x80);
    CHECK(o.n == 1 && o.code[0] == 0x66 && !o.down[0], "left Amiga up");
    CHECK(sc(&k, 0x31).cmd == KEYS_CMD_NEXT_DISK, "Fn+N again without Amiga: next disk");
    sc(&k, 0x31 | 0x80);
    o = sc(&k, 0xE038);
    CHECK(o.n == 1 && o.code[0] == 0x67, "Fn+right Alt: right Amiga down");
    o = sc(&k, 0x2F);  // V
    CHECK(o.n == 1 && o.code[0] == 0x34 && o.cmd == KEYS_CMD_NONE, "right Amiga+V: V, not the view");
    sc(&k, 0x2F | 0x80);
    sc(&k, 0xE038 | 0x80);
    sc(&k, 0x55 | 0x80);

    // Fn + right Shift: Caps Lock, which latches; right Shift alone is Shift
    keys_init(&k);
    sc(&k, 0x55);
    o = sc(&k, 0x36);
    CHECK(o.n == 1 && o.code[0] == 0x62 && o.down[0] && k.caps, "Fn+right Shift: Caps Lock on");
    o = sc(&k, 0x36 | 0x80);
    CHECK(o.n == 0 && k.caps, "its release does nothing");
    o = sc(&k, 0x36);
    CHECK(o.n == 1 && o.code[0] == 0x62 && !o.down[0] && !k.caps, "Fn+right Shift again: Caps Lock off");
    sc(&k, 0x36 | 0x80);
    sc(&k, 0x55 | 0x80);
    o = sc(&k, 0x36);
    CHECK(o.n == 1 && o.code[0] == 0x61 && o.down[0], "right Shift alone: right Shift");
    sc(&k, 0x36 | 0x80);

    printf("keystest: %d of %d checks passed%s\n", checks - failed, checks, failed ? "" : " PASS");
    return failed != 0;
}
