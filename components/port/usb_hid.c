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
    if (!s_started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen || (state.sequence == sequence && (state.mouse_pressed | state.mouse_released) == 0)) {
        return false;
    }
    sequence = state.sequence;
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

bool usb_hid_poll_pad(uint8_t* joy, uint8_t* cd32) {
    static uint32_t sequence;
    static uint8_t  last, last_cd32;
    static bool     announced;
    if (!s_started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, false, true);
    if (state.sequence == sequence && (state.gamepad_pressed | state.gamepad_released) == 0) {
        return false;
    }
    sequence                = state.sequence;
    uint8_t                 now = 0, pad = 0;
    const gamepad_report_t* g   = &state.gamepad;
    if (state.gamepad_seen && g->valid) {
        if (!announced) {
            ESP_LOGI(TAG, "gamepad: %s %s", state.manufacturer, state.product);
            announced = true;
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
        if (s_cd32) {
            now |= (b & 0x001) ? AMIGA_JOY_FIRE : 0;
            now |= (b & 0x002) ? AMIGA_JOY_FIRE2 : 0;
            pad |= (b & 0x004) ? AMIGA_CD32_YELLOW : 0;
            pad |= (b & 0x008) ? AMIGA_CD32_GREEN : 0;
            pad |= (b & 0x050) ? AMIGA_CD32_REVERSE : 0;
            pad |= (b & 0x0A0) ? AMIGA_CD32_FORWARD : 0;
            pad |= (b & 0x300) ? AMIGA_CD32_PLAY : 0;
        } else {
            now |= (b & 0x0F) ? AMIGA_JOY_FIRE : 0;
        }
    } else {
        announced      = false;
        s_pad_menu_was = false;
        s_pad_held     = 0;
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
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, true);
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
    s_menu_by = -1;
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
