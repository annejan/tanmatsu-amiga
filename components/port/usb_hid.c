// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See usb_hid.h. USB keyboards go straight into the BSP's input queue (in
// badge_hid), like the built-in one.

#include "usb_hid.h"

#include "amiga.h"
#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static char const TAG[] = "usb-hid";

static volatile bool s_started;

static void usb_hid_task(void* arg) {
    (void)arg;
    // Let the machine start before the USB host claims its share
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_err_t err = bsp_power_set_usb_host_boost_enabled(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }
    QueueHandle_t queue = NULL;
    bsp_input_get_queue(&queue);
    err = badge_hid_init(queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID host started, %u bytes of this task's stack never used",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    s_started = true;
    vTaskDelete(NULL);
}

void usb_hid_start(void) {
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);  // it logs every report
    esp_log_level_set("BADGE_HID_DRIVER", ESP_LOG_ERROR);
    xTaskCreatePinnedToCore(usb_hid_task, "usb-hid", 4096, NULL, 4, NULL, 0);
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

bool usb_hid_poll_mouse(int* dx, int* dy, uint8_t* buttons) {
    static uint32_t sequence;
    static int      x, y;
    static bool     seen;
    if (!s_started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_take_state(&state, true, false);
    if (!state.mouse_seen || (state.sequence == sequence && (state.mouse_pressed | state.mouse_released) == 0)) {
        return false;
    }
    sequence = state.sequence;
    if (!seen) {
        ESP_LOGI(TAG, "mouse: %s %s", state.manufacturer, state.product);
        x    = state.mouse_x;
        y    = state.mouse_y;
        seen = true;
    }
    *dx = state.mouse_x - x;
    *dy = state.mouse_y - y;
    x   = state.mouse_x;
    y   = state.mouse_y;
    // A click shorter than a poll still shows as pressed once
    *buttons = (uint8_t)((state.mouse.buttons.val | state.mouse_pressed) & 0x07);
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
        // badge_hid scales the sticks to a byte with 128 in the middle
        now |= (g->dpad_up || g->ly < 64) ? AMIGA_JOY_UP : 0;
        now |= (g->dpad_down || g->ly > 192) ? AMIGA_JOY_DOWN : 0;
        now |= (g->dpad_left || g->lx < 64) ? AMIGA_JOY_LEFT : 0;
        now |= (g->dpad_right || g->lx > 192) ? AMIGA_JOY_RIGHT : 0;
        const uint32_t b = g->usage_buttons | state.gamepad_pressed;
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
        announced = false;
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
