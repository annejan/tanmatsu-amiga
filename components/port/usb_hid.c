// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See usb_hid.h. USB keyboards go straight into the BSP's input queue (in
// tpk_badge_hid), like the built-in one.

#include "usb_hid.h"

#include <string.h>

#include "amiga.h"
#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "padmouse.h"

static char const TAG[] = "usb-hid";

static volatile bool  s_started;
static bool           s_asked;
static usb_hid_cost_t s_cost;

void usb_hid_start(void) {
    if (s_asked) {
        return;
    }
    s_asked = true;
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);  // it logs every report
    esp_log_level_set("BADGE_HID_DRIVER", ESP_LOG_ERROR);
    const int64_t t0       = esp_timer_get_time();
    const size_t  internal = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t  psram    = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    esp_err_t     err      = bsp_power_set_usb_host_boost_enabled(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        return;
    }
    QueueHandle_t queue = NULL;
    bsp_input_get_queue(&queue);
    err = badge_hid_init(queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        return;
    }
    s_cost.internal      = (int)internal - (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_cost.psram         = (int)psram - (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_cost.internal_free = (int)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    s_cost.psram_free    = (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s_cost.ms            = (int)((esp_timer_get_time() - t0) / 1000);
    s_started            = true;
}

bool usb_hid_cost(usb_hid_cost_t* cost) {
    *cost = s_cost;
    return s_started;
}

void usb_hid_stop(void) {
    if (!s_started) {
        return;
    }
    // With a device still plugged in badge_hid_deinit() refuses and the
    // power stays on: cutting it under a running host crashes the host. The
    // restart that follows resets the host anyway.
    if (badge_hid_deinit() == ESP_OK) {
        bsp_power_set_usb_host_boost_enabled(false);
    }
}

// Where the mouse was when the Amiga last read it, and what the menu left
static int  s_mouse_x, s_mouse_y;
static bool s_mouse_seen;
static bool s_mouse_wait_up;  // a button was down when the menu closed: not the Amiga's until it is up
static uint32_t s_pad_held;  // the pad's buttons that were down when the menu closed, until each is let go
static bool s_pad_menu_was;  // Home, or Select with Start, was down at the last look
static int  s_menu_by = -1;  // a tpk_device_t: the menu was asked for; -1: it was not

#define MOUSE_BUTTONS 0x03  // left and right are the Amiga's
#define MOUSE_WHEEL   0x04  // the wheel's click is the menu

static bool pad_asks_menu(const gamepad_report_t* g) {
    return g->valid && (g->buttons.home || (g->buttons.select && g->buttons.start));
}

bool usb_hid_poll_mouse(int* dx, int* dy, uint8_t* buttons) {
    static uint32_t sequence;
    static bool     tapped;  // the last call showed a click that was over already: this one lets it go
    if (!s_started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen ||
        (state.sequence == sequence && (state.mouse_pressed | state.mouse_released) == 0 && !tapped)) {
        return false;
    }
    sequence = state.sequence;
    tapped   = (state.mouse_pressed & ~state.mouse.buttons.val & MOUSE_BUTTONS) != 0;
    if (!s_mouse_seen) {
        ESP_LOGI(TAG, "mouse: %s %s", state.manufacturer, state.product);
        s_mouse_x    = state.mouse_x;
        s_mouse_y    = state.mouse_y;
        s_mouse_seen = true;
    }
    *dx       = state.mouse_x - s_mouse_x;
    *dy       = state.mouse_y - s_mouse_y;
    s_mouse_x = state.mouse_x;
    s_mouse_y = state.mouse_y;
    if (state.mouse_pressed & MOUSE_WHEEL) {
        s_menu_by = TPK_MOUSE;
    }
    // A click shorter than a poll still shows as pressed once
    *buttons = (uint8_t)((state.mouse.buttons.val | state.mouse_pressed) & MOUSE_BUTTONS);
    if (s_mouse_wait_up) {
        if ((state.mouse.buttons.val & MOUSE_BUTTONS) == 0) {
            s_mouse_wait_up = false;
        }
        *buttons = 0;
    }
    return true;
}

static bool s_cd32;

void usb_hid_cd32(bool on) {
    s_cd32 = on;
}

// The right stick as the mouse: where it lies and which mouse buttons the
// pad holds, as usb_hid_poll_pad() last saw them
static padmouse_t s_stick;
static uint8_t    s_stick_x = 128, s_stick_y = 128;
static uint8_t    s_stick_buttons;
static int64_t    s_stick_at;  // when usb_hid_poll_stick() last ran (0: the next call counts no time)

#define BUTTON(n) ((uint32_t)1 << ((n) - 1))

// The buttons that click, as bits of usage_buttons. HID numbers a pad's
// buttons and the pads do not agree: the port kit says which way this one
// counts (the three tables of badge_hid_drivers.c).
static void click_bits(gamepad_numbering_t numbering, uint32_t* left, uint32_t* right) {
    uint32_t l3, r3, l, r;
    switch (numbering) {
        case GAMEPAD_NUMBERING_STANDARD:
            l3 = BUTTON(14), r3 = BUTTON(15);
            l  = BUTTON(7) | BUTTON(9) | BUTTON(19), r = BUTTON(8) | BUTTON(10) | BUTTON(20);
            break;
        case GAMEPAD_NUMBERING_DUALSHOCK3:
            l3 = BUTTON(2), r3 = BUTTON(3);
            l  = BUTTON(11) | BUTTON(9), r = BUTTON(12) | BUTTON(10);
            break;
        default:  // (PlayStation, and most plain pads)
            l3 = BUTTON(11), r3 = BUTTON(12);
            l  = BUTTON(5) | BUTTON(7), r = BUTTON(6) | BUTTON(8);
            break;
    }
    // The right stick and the right shoulders are the left button. On the
    // CD32 the shoulders are its pad's.
    *left  = r3 | (s_cd32 ? 0 : r);
    *right = l3 | (s_cd32 ? 0 : l);
}

bool usb_hid_poll_pad(uint8_t* joy, uint8_t* cd32) {
    static uint32_t sequence;
    static uint8_t  last, last_cd32;
    static bool     announced;
    static bool     tapped;  // the last call showed a press that was over already: this one lets it go
    if (!s_started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, false, true);
    if (state.sequence == sequence && (state.gamepad_pressed | state.gamepad_released) == 0 && !tapped) {
        return false;
    }
    sequence                = state.sequence;
    tapped                  = (state.gamepad_pressed & ~state.gamepad.usage_buttons) != 0;
    uint8_t                 now = 0, pad = 0;
    const gamepad_report_t* g   = &state.gamepad;
    if (state.gamepad_seen && g->valid) {
        if (!announced) {
            ESP_LOGI(TAG, "gamepad: %s %s", state.manufacturer, state.product);
            announced = true;
            // (where its right stick lies now is its rest)
            padmouse_plug(&s_stick, g->rx, g->ry);
            if (s_stick.band[0] || s_stick.band[1]) {
                ESP_LOGI(TAG, "right stick rests at %d, %d: band %d, %d", g->rx - 128, g->ry - 128, s_stick.band[0],
                         s_stick.band[1]);
            }
        }
        // Home, or Select with Start: the menu, on the press
        const bool menu = pad_asks_menu(g);
        if (menu && !s_pad_menu_was) {
            s_menu_by = TPK_PAD;
        }
        s_pad_menu_was = menu;
        // badge_hid scales the sticks to a byte with 128 in the middle
        now |= (g->dpad_up || g->ly < 64) ? AMIGA_JOY_UP : 0;
        now |= (g->dpad_down || g->ly > 192) ? AMIGA_JOY_DOWN : 0;
        now |= (g->dpad_left || g->lx < 64) ? AMIGA_JOY_LEFT : 0;
        now |= (g->dpad_right || g->lx > 192) ? AMIGA_JOY_RIGHT : 0;
        // The button that chose "Back to the game" is no fire button until
        // it was let go. Only the buttons that were down then: on a pad
        // whose D-pad is buttons too, a held direction must not keep fire
        // dead.
        s_pad_held       &= g->usage_buttons;
        const uint32_t b  = (g->usage_buttons | state.gamepad_pressed) & ~s_pad_held;
        // The right stick is the mouse, and these buttons are the mouse's
        uint32_t left, right;
        click_bits(g->numbering, &left, &right);
        s_stick_x       = g->rx;
        s_stick_y       = g->ry;
        s_stick_buttons = (uint8_t)(((b & left) ? 1 : 0) | ((b & right) ? 2 : 0));
        if (s_cd32) {
            now |= (b & 0x001) ? AMIGA_JOY_FIRE : 0;
            now |= (b & 0x002) ? AMIGA_JOY_FIRE2 : 0;
            pad |= (b & 0x004) ? AMIGA_CD32_YELLOW : 0;
            pad |= (b & 0x008) ? AMIGA_CD32_GREEN : 0;
            pad |= (b & 0x050) ? AMIGA_CD32_REVERSE : 0;
            pad |= (b & 0x0A0) ? AMIGA_CD32_FORWARD : 0;
            pad |= (b & 0x300) ? AMIGA_CD32_PLAY : 0;
        } else {
            // (a mouse button is no fire button: on a pad that counts a
            // stick's press among its first four)
            now |= (b & 0x0F & ~(left | right)) ? AMIGA_JOY_FIRE : 0;
        }
    } else {
        announced       = false;
        s_pad_menu_was  = false;
        s_pad_held      = 0;
        s_stick_x       = 128;  // (pulled out: the pointer stops, its buttons are up)
        s_stick_y       = 128;
        s_stick_buttons = 0;
    }
    if (now == last && pad == last_cd32) {
        return false;
    }
    last      = now;
    last_cd32 = pad;
    *joy      = now;
    *cd32     = pad;
    return true;
}

bool usb_hid_poll_stick(bool mouse, int* dx, int* dy, uint8_t* buttons) {
    static uint8_t last;
    const int64_t  now = esp_timer_get_time();
    const int64_t  us  = s_stick_at ? now - s_stick_at : 0;
    s_stick_at         = now;
    *dx                = 0;
    *dy                = 0;
    uint8_t held       = 0;
    if (s_started && mouse) {
        padmouse_step(&s_stick, s_stick_x, s_stick_y, us, dx, dy);
        held = s_stick_buttons;
    } else {
        padmouse_stop(&s_stick);
    }
    *buttons           = held;
    const bool changed = *dx != 0 || *dy != 0 || held != last;
    last               = held;
    return changed;
}

bool usb_hid_menu_wanted(tpk_device_t* by) {
    if (s_menu_by < 0) {
        return false;
    }
    *by       = (tpk_device_t)s_menu_by;
    s_menu_by = -1;
    return true;
}

void usb_hid_menu(tpk_menu_usb_t* usb) {
    // badge_hid counts how far the mouse went since the start: the menu
    // wants how far since the call before
    static int x, y, scroll;
    memset(usb, 0, sizeof(*usb));
    if (!s_started) {
        return;
    }
    // badge_hid_look(), not badge_hid_take_state(): the menu and the start's
    // questions look seldom while a page is drawn or a folder is read, and
    // a press that began and ended in between must still come
    badge_hid_state_t state;
    badge_hid_look(&state);
    usb->pad    = state.gamepad_seen;
    usb->report = state.gamepad;
    if (state.mouse_seen) {
        usb->dx      = state.mouse_x - x;
        usb->dy      = state.mouse_y - y;
        usb->wheel   = state.mouse_scroll - scroll;
        usb->buttons = state.mouse.buttons.val & MOUSE_BUTTONS;
        usb->pressed = state.mouse_pressed & MOUSE_BUTTONS;
    }
    x      = state.mouse_x;
    y      = state.mouse_y;
    scroll = state.mouse_scroll;
}

void usb_hid_menu_closed(void) {
    s_menu_by  = -1;
    s_stick_at = 0;
    padmouse_stop(&s_stick);
    s_stick_buttons = 0;  // (what is down now is held, see s_pad_held; what is up is up)
    if (!s_started) {
        return;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, true);
    s_mouse_x       = state.mouse_x;
    s_mouse_y       = state.mouse_y;
    s_mouse_wait_up = state.mouse_seen && (state.mouse.buttons.val & MOUSE_BUTTONS) != 0;
    const bool pad  = state.gamepad_seen && state.gamepad.valid;
    s_pad_held      = pad ? state.gamepad.usage_buttons : 0;
    s_pad_menu_was  = pad && pad_asks_menu(&state.gamepad);
}
