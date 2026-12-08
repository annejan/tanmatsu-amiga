// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Starts the USB host for mice, gamepads and keyboards, a few seconds from now.
void usb_hid_start(void);

/// Before going back to the launcher: stops the USB host and turns the
/// port's power off, unless a device is still plugged in.
void usb_hid_stop(void);

/// Buttons as they are now, and which were pressed and which released since
/// the last poll (both, for a tap or a release and a new press in between)
typedef struct {
    uint32_t now, pressed, released;
} usb_hid_buttons_t;

/// What the mouse did since the last call. False when nothing changed.
/// Buttons: bit 0 left, bit 1 right, bit 2 middle.
bool usb_hid_poll_mouse(int* dx, int* dy, int* wheel, usb_hid_buttons_t* buttons);

#define USB_HID_PAD_AXES    4   // left x, left y, right x, right y
#define USB_HID_PAD_BUTTONS 32  // as the pad numbers them

typedef struct {
    bool     connected;
    int16_t  axis[USB_HID_PAD_AXES];  // -32768 to 32767, positive is right and down
    uint8_t  hat;                     // SDL_HAT_* bits, from the d-pad
    usb_hid_buttons_t buttons;        // bit n: the pad's button n + 1
} usb_hid_pad_t;

/// The gamepad as it is now. False when nothing changed since the last call.
bool usb_hid_poll_pad(usb_hid_pad_t* pad);

#ifdef __cplusplus
}
#endif
