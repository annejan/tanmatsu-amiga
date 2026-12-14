// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See keys.h.

#include "keys.h"

#include <string.h>

#include "amiga.h"

#define NONE 0xFF

// Amiga raw key codes
#define AK_SPACE    0x40
#define AK_DEL      0x46
#define AK_UP       0x4C
#define AK_DOWN     0x4D
#define AK_RIGHT    0x4E
#define AK_LEFT     0x4F
#define AK_F7       0x56
#define AK_HELP     0x5F
#define AK_CAPS     0x62
#define AK_LAMIGA   0x66
#define AK_RAMIGA   0x67

// Set 1 scancodes 0x00-0x5F to Amiga raw codes
static const uint8_t plain[0x60] = {
    [0x01] = 0x45,                                                    // Esc
    [0x02] = 0x01, [0x03] = 0x02, [0x04] = 0x03, [0x05] = 0x04,       // 1-4
    [0x06] = 0x05, [0x07] = 0x06, [0x08] = 0x07, [0x09] = 0x08,       // 5-8
    [0x0A] = 0x09, [0x0B] = 0x0A, [0x0C] = 0x0B, [0x0D] = 0x0C,       // 9 0 - =
    [0x0E] = 0x41, [0x0F] = 0x42,                                     // Backspace, Tab
    [0x10] = 0x10, [0x11] = 0x11, [0x12] = 0x12, [0x13] = 0x13,       // Q W E R
    [0x14] = 0x14, [0x15] = 0x15, [0x16] = 0x16, [0x17] = 0x17,       // T Y U I
    [0x18] = 0x18, [0x19] = 0x19, [0x1A] = 0x1A, [0x1B] = 0x1B,       // O P [ ]
    [0x1C] = 0x44, [0x1D] = 0x63,                                     // Return, Ctrl
    [0x1E] = 0x20, [0x1F] = 0x21, [0x20] = 0x22, [0x21] = 0x23,       // A S D F
    [0x22] = 0x24, [0x23] = 0x25, [0x24] = 0x26, [0x25] = 0x27,       // G H J K
    [0x26] = 0x28, [0x27] = 0x29, [0x28] = 0x2A, [0x29] = 0x00,       // L ; ' `
    [0x2A] = 0x60, [0x2B] = 0x0D,                                     // left Shift, backslash
    [0x2C] = 0x31, [0x2D] = 0x32, [0x2E] = 0x33, [0x2F] = 0x34,       // Z X C V
    [0x30] = 0x35, [0x31] = 0x36, [0x32] = 0x37, [0x33] = 0x38,       // B N M ,
    [0x34] = 0x39, [0x35] = 0x3A, [0x36] = 0x61, [0x37] = 0x5D,       // . / right Shift, keypad *
    [0x38] = 0x64, [0x39] = NONE, [0x3A] = AK_CAPS,                   // left Alt, (space), Caps Lock
    [0x3B] = 0x50, [0x3C] = 0x51, [0x3D] = 0x52, [0x3E] = 0x53,       // F1-F4
    [0x3F] = 0x54, [0x40] = 0x55, [0x41] = 0x56, [0x42] = 0x57,       // F5-F8
    [0x43] = 0x58, [0x44] = 0x59, [0x45] = NONE, [0x46] = NONE,       // F9 F10, Num Lock, Scroll Lock
    [0x47] = 0x3D, [0x48] = 0x3E, [0x49] = 0x3F, [0x4A] = 0x4A,       // keypad 7 8 9 -
    [0x4B] = 0x2D, [0x4C] = 0x2E, [0x4D] = 0x2F, [0x4E] = 0x5E,       // keypad 4 5 6 +
    [0x4F] = 0x1D, [0x50] = 0x1E, [0x51] = 0x1F, [0x52] = 0x0F,       // keypad 1 2 3 0
    [0x53] = 0x3C, [0x54] = NONE, [0x55] = NONE, [0x56] = NONE,       // keypad ., SysRq, Fn, -
    [0x57] = AK_HELP, [0x58] = NONE, [0x59] = NONE, [0x5A] = NONE,    // F11, F12
    [0x5B] = NONE, [0x5C] = NONE, [0x5D] = NONE, [0x5E] = NONE, [0x5F] = NONE,
};

// The escaped ones (0xE0xx)
static uint8_t escaped(uint32_t code) {
    switch (code) {
        case 0xE01C: return 0x43;      // keypad Enter
        case 0xE01D: return 0x63;      // right Ctrl
        case 0xE035: return 0x5C;      // keypad /
        case 0xE038: return 0x65;      // right Alt
        case 0xE05B: return NONE;      // logo key (meta): a second Fn key (keys_scancode)
        case 0xE05C: return AK_RAMIGA; // right logo key
        case 0xE048: return AK_UP;
        case 0xE050: return AK_DOWN;
        case 0xE04B: return AK_LEFT;
        case 0xE04D: return AK_RIGHT;
        case 0xE053: return AK_DEL;
        case 0xE052: return AK_HELP;   // Insert
        default: return NONE;
    }
}

static void out_clear(keys_out_t* out) {
    memset(out, 0, sizeof(*out));
}

static void out_key(keys_t* k, keys_out_t* out, uint8_t code, bool down) {
    if (out->n < KEYS_MAX_OUT) {
        out->code[out->n] = code;
        out->down[out->n] = down;
        out->n++;
    }
    if (code != AK_CAPS && code < 0x80) {
        if (down) {
            k->held[code >> 3] |= (uint8_t)(1u << (code & 7));
        } else {
            k->held[code >> 3] &= (uint8_t)~(1u << (code & 7));
        }
    }
}

void keys_init(keys_t* k) {
    memset(k, 0, sizeof(*k));
}

// The Fn layer: (code made + 1) or a command, for a key that goes down with Fn
#define FN_CMD 0x8000
static uint16_t fn_layer(uint8_t sc) {
    switch (sc) {
        case 0x3B: return AK_F7 + 1;          // F1: F7
        case 0x3C: return AK_F7 + 2;          // F2: F8
        case 0x3D: return AK_F7 + 3;          // F3: F9
        case 0x3E: return AK_F7 + 4;          // F4: F10
        case 0x0E: return AK_DEL + 1;         // Backspace: Del
        case 0x0F: return AK_HELP + 1;        // Tab: Help
        case 0x38: return AK_LAMIGA + 1;      // left Alt: left Amiga
        // The CDTV's front panel and remote keys, as WinUAE gives them: the
        // codes $72 to $77 (the port gives them to the drive while its
        // front panel is on, to the Amiga when not)
        case 0x1F: return 0x72 + 1;           // S: stop
        case 0x19: return 0x73 + 1;           // P: play/pause
        case 0x1A: return 0x74 + 1;           // [: the track before
        case 0x1B: return 0x75 + 1;           // ]: the next track
        case 0x33: return 0x76 + 1;           // ,: rewind
        case 0x34: return 0x77 + 1;           // .: fast forward
        case 0x21: return FN_CMD | KEYS_CMD_STATS;      // F
        case 0x20: return FN_CMD | KEYS_CMD_DRAW;       // D
        case 0x2F: return FN_CMD | KEYS_CMD_VIEW;       // V
        case 0x13: return FN_CMD | KEYS_CMD_RESET;      // R
        case 0x31: return FN_CMD | KEYS_CMD_NEXT_DISK;  // N
        case 0x32: return FN_CMD | KEYS_CMD_MENU;       // M
        case 0x01: return FN_CMD | KEYS_CMD_MENU;       // Esc
        default: return 0;
    }
}

static void joystick(keys_t* k, uint8_t code, bool down, keys_out_t* out) {
    uint8_t bit = code == AK_UP ? AMIGA_JOY_UP : code == AK_DOWN ? AMIGA_JOY_DOWN
                : code == AK_LEFT ? AMIGA_JOY_LEFT : code == AK_RIGHT ? AMIGA_JOY_RIGHT : 0;
    if (bit != 0) {
        k->joy             = down ? (uint8_t)(k->joy | bit) : (uint8_t)(k->joy & ~bit);
        out->joy_changed   = true;
    }
}

static bool held(const keys_t* k, uint8_t code) {
    return (k->held[code >> 3] & (1u << (code & 7))) != 0;
}

// The Amiga's Caps Lock key latches: down while it is on
static void caps_toggle(keys_t* k, keys_out_t* out) {
    k->caps = !k->caps;
    out_key(k, out, AK_CAPS, k->caps);
}

void keys_scancode(keys_t* k, uint32_t scancode, keys_out_t* out) {
    out_clear(out);
    const bool     escape  = (scancode & 0xFF00) == 0xE000;
    const bool     release = (scancode & KEYS_SC_RELEASE) != 0;
    const uint32_t code    = scancode & ~(uint32_t)KEYS_SC_RELEASE;
    if (!escape) {
        if (code >= 0x60 || code == KEYS_SC_SPACE) {
            return;  // the space bars come as navigation events
        }
        if (code == KEYS_SC_FN) {
            k->fn_key = !release;
            k->fn     = k->fn_key || k->fn_logo;
            return;
        }
        // A key that went down with Fn comes up as what it became
        if (release && k->fn_made[code]) {
            const uint16_t made = k->fn_made[code];
            k->fn_made[code]    = 0;
            if (!(made & FN_CMD)) {
                out_key(k, out, (uint8_t)(made - 1), false);
            }
            return;
        }
        if (!release && k->fn) {
            // An Amiga key is down (Fn + Alt): Amiga + a letter is the
            // Amiga's (Amiga+N, Amiga+M, Amiga+V), not one of the app's
            // commands; and Shift is Shift
            const bool amiga = held(k, AK_LAMIGA) || held(k, AK_RAMIGA);
            if (code == 0x36 && !amiga) {
                // Fn + right Shift: Caps Lock (the badge's keyboard has none)
                k->fn_made[code] = FN_CMD;  // its release does nothing
                caps_toggle(k, out);
                return;
            }
            uint16_t made = fn_layer((uint8_t)code);
            if ((made & FN_CMD) && amiga) {
                made = 0;
            }
            if (made) {
                k->fn_made[code] = made;
                if (made & FN_CMD) {
                    out->cmd = (keys_cmd_t)(made & ~FN_CMD);
                } else {
                    out_key(k, out, (uint8_t)(made - 1), true);
                }
                return;
            }
        }
        const uint8_t a = plain[code];
        if (a == NONE || (a == 0 && code != 0x29)) {
            return;
        }
        if (a == AK_CAPS) {
            if (!release) {
                caps_toggle(k, out);
            }
            return;
        }
        out_key(k, out, a, !release);
        return;
    }
    // The logo key (meta; a badger or the Nicolai Electronics logo) is Fn as
    // well. Fn + right Alt is the right Amiga key.
    if (code == KEYS_SC_LOGO) {
        k->fn_logo = !release;
        k->fn      = k->fn_key || k->fn_logo;
        return;
    }
    if (code == 0xE038 && (release ? k->ralt_amiga : k->fn)) {
        k->ralt_amiga = !release;
        out_key(k, out, AK_RAMIGA, !release);
        return;
    }
    const uint8_t a = escaped(code);
    if (a == NONE) {
        return;
    }
    joystick(k, a, !release, out);
    out_key(k, out, a, !release);
}

// space_did[]: what a space bar did when it went down
enum { DID_NOTHING, DID_FIRE, DID_SPACE, DID_LMB, DID_RMB };

void keys_navigation(keys_t* k, keys_nav_t key, bool down, keys_out_t* out) {
    out_clear(out);
    switch (key) {
        case KEYS_NAV_VOLUME_UP:
            out->cmd = down ? KEYS_CMD_VOLUME_UP : KEYS_CMD_NONE;
            return;
        case KEYS_NAV_VOLUME_DOWN:
            out->cmd = down ? KEYS_CMD_VOLUME_DOWN : KEYS_CMD_NONE;
            return;
        case KEYS_NAV_SPACE_L:
        case KEYS_NAV_SPACE_M:
        case KEYS_NAV_SPACE_R:
            break;
        default:
            return;
    }
    const int i   = (int)key - (int)KEYS_NAV_SPACE_L;
    uint8_t   did = k->space_did[i];
    if (down) {
        if (key == KEYS_NAV_SPACE_L) {
            did = k->fn ? DID_LMB : DID_FIRE;
        } else if (key == KEYS_NAV_SPACE_M) {
            did = k->fn ? DID_RMB : DID_SPACE;
        } else {
            did = DID_SPACE;
        }
        k->space_did[i] = did;
    } else {
        k->space_did[i] = DID_NOTHING;
    }
    switch (did) {
        case DID_FIRE:
            k->joy           = down ? (uint8_t)(k->joy | AMIGA_JOY_FIRE) : (uint8_t)(k->joy & ~AMIGA_JOY_FIRE);
            out->joy_changed = true;
            break;
        case DID_SPACE:
            out_key(k, out, AK_SPACE, down);
            break;
        case DID_LMB:
        case DID_RMB: {
            const uint8_t bit  = did == DID_LMB ? 1 : 2;
            k->mouse           = down ? (uint8_t)(k->mouse | bit) : (uint8_t)(k->mouse & ~bit);
            out->mouse_changed = true;
            break;
        }
        default:
            break;
    }
}

int keys_release_all(keys_t* k, uint8_t* codes, int max) {
    int n = 0;
    for (int code = 0; code < 0x80; code++) {
        if (held(k, (uint8_t)code)) {
            if (n < max) {
                codes[n++] = (uint8_t)code;
            }
        }
    }
    // Fn and the logo key stay as they are, as Caps Lock: they make no
    // Amiga key, and the menu still follows them (port.c, follow_fn())
    const bool caps = k->caps, fn_key = k->fn_key, fn_logo = k->fn_logo;
    keys_init(k);
    k->caps    = caps;
    k->fn_key  = fn_key;
    k->fn_logo = fn_logo;
    k->fn      = fn_key || fn_logo;
    return n;
}
