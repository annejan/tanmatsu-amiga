// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The gamepad's right stick as the Amiga's mouse: components/port/usb_hid.c
// as it is, with components/port/padmouse.c, on the PC. The USB host
// (badge_hid_take_state()) and the clock (esp_timer_get_time()) are this
// file's: a case sets what the pad reports and lets frames pass.
//   - nothing moves in the dead zone, nor with a stick that rests a little
//     off the middle, nor with an axis that rests at an end (a trigger);
//   - full tilt crosses Workbench's 640 counts in about 1.5 s, the same at
//     100, 50 and 25 frames a second, in every direction, a diagonal no
//     faster; a small tilt is slow and still moves (the part of a count is
//     kept); a long gap between two frames is no jump;
//   - the right stick pressed in is the left mouse button, the left stick
//     the right one, the shoulders too but not on the CD32; a press that was
//     over between two frames is one click;
//   - what is down when the menu closes is no click until it was let go, and
//     the time in the menu moves nothing;
//   - a pad pulled out lets go and stops; with port 1 as a joystick nothing
//     moves and no button is down.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "amiga.h"
#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "padmouse.h"
#include "usb_hid.h"

static int failed, checks;

#define CHECK(cond, ...)                           \
    do {                                           \
        checks++;                                  \
        if (!(cond)) {                             \
            failed++;                              \
            printf("FAIL (line %d): ", __LINE__);  \
            printf(__VA_ARGS__);                   \
            printf("\n");                          \
        }                                          \
    } while (0)

// ---- The badge's side ----

int                      starttest_log;  // (the stand-in esp_log.h's switch)
static badge_hid_state_t host;           // what the USB host has
static int64_t           now_us = 5000000;

int64_t esp_timer_get_time(void) {
    return now_us;
}
void badge_hid_take_state(badge_hid_state_t* out, bool mouse, bool gamepad) {
    *out = host;
    if (mouse) {
        host.mouse_pressed = host.mouse_released = 0;
    }
    if (gamepad) {
        host.gamepad_pressed = host.gamepad_released = 0;
    }
}
// (the menu's look: this stand-in keeps no presses; hosttest/looktest.c has
// the port kit's own)
void badge_hid_look(badge_hid_state_t* out) {
    badge_hid_take_state(out, true, true);
}
esp_err_t badge_hid_init(QueueHandle_t queue) {
    (void)queue;
    return ESP_OK;
}
esp_err_t badge_hid_deinit(void) {
    return ESP_OK;
}
esp_err_t bsp_power_set_usb_host_boost_enabled(bool enable) {
    (void)enable;
    return ESP_OK;
}
esp_err_t bsp_input_get_queue(QueueHandle_t* out_queue) {
    *out_queue = NULL;
    return ESP_OK;
}
size_t heap_caps_get_free_size(int caps) {
    (void)caps;
    return 1 << 20;
}

// ---- The pad ----

#define BUTTON(n) ((uint32_t)1 << ((n) - 1))

// A report: the buttons that are down (by their numbers' bits) and the right stick
static void report(uint32_t buttons, int rx, int ry) {
    gamepad_report_t* g    = &host.gamepad;
    host.gamepad_pressed  |= buttons & ~g->usage_buttons;
    host.gamepad_released |= g->usage_buttons & ~buttons;
    g->usage_buttons       = buttons;
    g->rx                  = (uint8_t)rx;
    g->ry                  = (uint8_t)ry;
    g->lx = g->ly = 128;
    g->valid      = true;
    host.gamepad_seen = true;
    host.sequence++;
}

static void plug(gamepad_numbering_t numbering, int rx, int ry) {
    memset(&host.gamepad, 0, sizeof(host.gamepad));
    host.gamepad.numbering = numbering;
    host.gamepad_pressed = host.gamepad_released = 0;
    report(0, rx, ry);
}

static void unplug(void) {
    memset(&host.gamepad, 0, sizeof(host.gamepad));
    host.gamepad_seen    = false;
    host.gamepad_pressed = host.gamepad_released = 0;
    host.sequence++;
}

// ---- The emulator's loop, as port.c has it ----

static int     moved_x, moved_y;  // counts since go()
static uint8_t joy, cd32, mouse_buttons;
static int     button_changes;
static int     largest_step;

static void frame(int ms, bool mouse) {
    now_us += (int64_t)ms * 1000;
    usb_hid_poll_pad(&joy, &cd32);
    int           dx = 0, dy = 0;
    const uint8_t was = mouse_buttons;
    usb_hid_poll_stick(mouse, &dx, &dy, &mouse_buttons);
    button_changes += was != mouse_buttons;
    moved_x        += dx;
    moved_y        += dy;
    if (abs(dx) > largest_step) {
        largest_step = abs(dx);
    }
    if (abs(dy) > largest_step) {
        largest_step = abs(dy);
    }
}

// ms of frames of frame_ms each, from a count of zero
static void go(int ms, int frame_ms) {
    moved_x = moved_y = 0;
    largest_step      = 0;
    button_changes    = 0;
    for (int t = 0; t < ms; t += frame_ms) {
        frame(t + frame_ms > ms ? ms - t : frame_ms, true);
    }
}

// A pad that just came, at rest in the middle, on a machine with a joystick
static void fresh(gamepad_numbering_t numbering) {
    unplug();
    frame(20, true);
    usb_hid_cd32(false);
    plug(numbering, 128, 128);
    frame(20, true);
}

static double length(void) {
    return sqrt((double)moved_x * moved_x + (double)moved_y * moved_y);
}

int main(void) {
    const gamepad_numbering_t ps = GAMEPAD_NUMBERING_PLAYSTATION;

    // The curve
    CHECK(padmouse_speed(0) == 0, "no speed at the dead zone's edge");
    CHECK(fabsf(padmouse_speed(1) - PADMOUSE_SPEED) < 0.01f, "full speed at full tilt");
    CHECK(padmouse_speed(0.1f) > 4 && padmouse_speed(0.1f) < 25, "a tenth of the tilt is slow: %.1f counts a second",
          padmouse_speed(0.1f));
    CHECK(padmouse_speed(0.5f) < PADMOUSE_SPEED / 2, "half the tilt is less than half the speed");
    for (int i = 1; i <= 100; i++) {
        CHECK(padmouse_speed(i / 100.0f) > padmouse_speed((i - 1) / 100.0f), "the speed grows with the tilt (%d)", i);
    }

    // Before the USB host has started: nothing
    report(BUTTON(12), 255, 128);
    go(500, 20);
    CHECK(moved_x == 0 && moved_y == 0 && mouse_buttons == 0, "nothing before the USB host started");
    usb_hid_start();

    // At rest, and in the dead zone
    fresh(ps);
    go(2000, 20);
    CHECK(moved_x == 0 && moved_y == 0 && button_changes == 0, "at rest: %d, %d", moved_x, moved_y);
    report(0, 128 + PADMOUSE_DEAD, 128);
    go(2000, 20);
    CHECK(moved_x == 0 && moved_y == 0, "at the dead zone's edge: %d, %d", moved_x, moved_y);
    report(0, 128 - 16, 128 + 16);
    go(2000, 20);
    CHECK(moved_x == 0 && moved_y == 0, "a diagonal inside the dead zone: %d, %d", moved_x, moved_y);
    report(0, 128 + PADMOUSE_DEAD + 2, 128);
    go(4000, 20);
    CHECK(moved_x > 0 && moved_x < 12 && moved_y == 0, "just past the dead zone: slow, %d counts in 4 s", moved_x);

    // Full tilt: Workbench's 640 counts in about 1.5 s, at any frame rate
    report(0, 255, 128);
    go(1500, 20);
    const int at50 = moved_x;
    CHECK(at50 >= 610 && at50 <= 680 && moved_y == 0, "full tilt for 1.5 s at 50 frames a second: %d, %d", moved_x,
          moved_y);
    CHECK(largest_step <= 10, "its largest step in a frame: %d counts", largest_step);
    go(1500, 40);
    CHECK(abs(moved_x - at50) <= 2, "at 25 frames a second: %d (at 50: %d)", moved_x, at50);
    go(1500, 10);
    CHECK(abs(moved_x - at50) <= 2, "at 100 frames a second: %d (at 50: %d)", moved_x, at50);
    // (frames of 17, 23 and 61 ms mixed: by time, whatever the frames are)
    moved_x = 0;
    for (int t = 0; t < 1500;) {
        const int ms = t % 3 == 0 ? 17 : t % 3 == 1 ? 23 : 61;
        frame(t + ms > 1500 ? 1500 - t : ms, true);
        t += ms;
    }
    CHECK(abs(moved_x - at50) <= 2, "with uneven frames: %d (at 50: %d)", moved_x, at50);

    // Half the tilt, and a small one: the same at 50 and at 25, and the part of a count is kept
    const int half = 128 + PADMOUSE_DEAD + (PADMOUSE_FULL - PADMOUSE_DEAD) / 2;
    report(0, half, 128);
    go(2000, 20);
    const int half50 = moved_x;
    CHECK(abs(half50 - (int)(2 * padmouse_speed(0.5f))) <= 2, "half the tilt for 2 s: %d counts (the curve: %d)", half50,
          (int)(2 * padmouse_speed(0.5f)));
    go(2000, 40);
    CHECK(abs(moved_x - half50) <= 2, "half the tilt at 25 frames a second: %d (at 50: %d)", moved_x, half50);
    report(0, 128 + PADMOUSE_DEAD + 10, 128);
    go(3000, 20);
    const int small50 = moved_x;
    CHECK(small50 >= 8 && small50 <= 40 && largest_step == 1, "a small tilt for 3 s: %d counts, a step of %d", small50,
          largest_step);
    go(3000, 40);
    CHECK(abs(moved_x - small50) <= 1, "a small tilt at 25 frames a second: %d (at 50: %d)", moved_x, small50);

    // Every direction the same; a diagonal no faster, and straight
    report(0, 0, 128);
    go(1500, 20);
    CHECK(abs(moved_x + at50) <= 1 && moved_y == 0, "left: %d, %d", moved_x, moved_y);
    report(0, 128, 255);
    go(1500, 20);
    CHECK(abs(moved_y - at50) <= 1 && moved_x == 0, "down: %d, %d", moved_x, moved_y);
    report(0, 128, 0);
    go(1500, 20);
    CHECK(abs(moved_y + at50) <= 1 && moved_x == 0, "up: %d, %d", moved_x, moved_y);
    report(0, 128 + 90, 128 + 90);
    go(1500, 20);
    CHECK(abs(moved_x - moved_y) <= 1 && fabs(length() - at50) <= 4, "a diagonal on a round stick: %d, %d (%.0f)", moved_x,
          moved_y, length());
    report(0, 255, 0);
    go(1500, 20);
    CHECK(abs(moved_x + moved_y) <= 1 && fabs(length() - at50) <= 4, "the corner of a square stick: %d, %d (%.0f)", moved_x,
          moved_y, length());
    report(0, 128 + 60, 128 - 30);
    go(2000, 20);
    CHECK(moved_x > 0 && moved_y < 0 && abs(moved_x + 2 * moved_y) <= 3, "two to one: %d, %d", moved_x, moved_y);

    // A long gap between two frames is no jump
    report(0, 255, 128);
    go(20, 20);
    moved_x = 0;
    frame(1000, true);
    CHECK(moved_x <= (int)(PADMOUSE_SPEED / 10) + 1, "a frame of one second: %d counts", moved_x);

    // Back to the middle: it stops at once
    report(0, 128, 128);
    go(1000, 20);
    CHECK(moved_x == 0 && moved_y == 0, "back in the middle: %d, %d", moved_x, moved_y);

    // The buttons: the right stick pressed in is the left button, the left stick the right one
    fresh(ps);
    report(BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1 && joy == 0, "the right stick pressed in: buttons %d, joystick %02x", mouse_buttons, joy);
    report(0, 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0, "let go: %d", mouse_buttons);
    report(BUTTON(11), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 2 && joy == 0, "the left stick pressed in: buttons %d, joystick %02x", mouse_buttons, joy);
    report(BUTTON(11) | BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 3, "both: %d", mouse_buttons);
    report(0, 128, 128);
    go(40, 20);
    // The shoulders, without the CD32's pad
    static const struct {
        int button, mouse;
    } shoulders[] = {{5, 2}, {7, 2}, {6, 1}, {8, 1}};
    for (int i = 0; i < 4; i++) {
        report(BUTTON(shoulders[i].button), 128, 128);
        go(40, 20);
        CHECK(mouse_buttons == shoulders[i].mouse && joy == 0, "button %d: mouse buttons %d, joystick %02x",
              shoulders[i].button, mouse_buttons, joy);
        report(0, 128, 128);
        go(40, 20);
        CHECK(mouse_buttons == 0, "button %d let go: %d", shoulders[i].button, mouse_buttons);
    }
    for (int b = 1; b <= 4; b++) {
        report(BUTTON(b), 128, 128);
        go(40, 20);
        CHECK(mouse_buttons == 0 && joy == AMIGA_JOY_FIRE, "button %d is fire and no mouse button: %d, %02x", b,
              mouse_buttons, joy);
    }
    report(0, 128, 128);
    go(40, 20);
    // A drag: the button held while the stick moves
    report(BUTTON(12), 255, 128);
    go(500, 20);
    CHECK(mouse_buttons == 1 && moved_x > 150 && button_changes == 1, "a drag: buttons %d, %d counts, %d changes",
          mouse_buttons, moved_x, button_changes);
    report(0, 128, 128);
    go(40, 20);
    // A press that was over between two frames is one click
    report(BUTTON(12), 128, 128);
    report(0, 128, 128);
    button_changes = 0;
    frame(20, true);
    CHECK(mouse_buttons == 1, "a press and release between two frames: down in the first, %d", mouse_buttons);
    frame(20, true);
    CHECK(mouse_buttons == 0, "and up in the next: %d", mouse_buttons);
    report(BUTTON(1), 128, 128);
    report(0, 128, 128);
    frame(20, true);
    const uint8_t tap = joy;
    frame(20, true);
    CHECK(tap == AMIGA_JOY_FIRE && joy == 0, "fire the same way: %02x, then %02x", tap, joy);

    // The CD32: the shoulders are its pad's, the sticks' presses still click
    fresh(ps);
    usb_hid_cd32(true);
    report(BUTTON(6), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0 && (cd32 & AMIGA_CD32_FORWARD), "CD32, button 6: mouse %d, pad %02x", mouse_buttons, cd32);
    report(BUTTON(5), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0 && (cd32 & AMIGA_CD32_REVERSE), "CD32, button 5: mouse %d, pad %02x", mouse_buttons, cd32);
    report(BUTTON(7) | BUTTON(8), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0, "CD32, buttons 7 and 8: mouse %d", mouse_buttons);
    report(BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1 && cd32 == 0, "CD32, the right stick pressed in: mouse %d, pad %02x", mouse_buttons, cd32);
    report(BUTTON(11), 255, 128);
    go(500, 20);
    CHECK(mouse_buttons == 2 && moved_x > 150, "CD32, the left stick pressed in and the right one moved: %d, %d counts",
          mouse_buttons, moved_x);
    usb_hid_cd32(false);

    // Pads that count their buttons another way
    fresh(GAMEPAD_NUMBERING_STANDARD);
    report(BUTTON(15), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1, "the standard numbering, right stick (15): %d", mouse_buttons);
    report(BUTTON(14), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 2, "the standard numbering, left stick (14): %d", mouse_buttons);
    report(BUTTON(8), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1, "the standard numbering, right shoulder (8): %d", mouse_buttons);
    report(BUTTON(9), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 2, "the standard numbering, left trigger (9): %d", mouse_buttons);
    report(BUTTON(11) | BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0, "the standard numbering, select and start (11, 12) are no mouse buttons: %d", mouse_buttons);
    fresh(GAMEPAD_NUMBERING_DUALSHOCK3);
    report(BUTTON(3), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1 && joy == 0, "a DualShock 3, right stick (3): mouse %d, no fire %02x", mouse_buttons, joy);
    report(BUTTON(2), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 2 && joy == 0, "a DualShock 3, left stick (2): mouse %d, no fire %02x", mouse_buttons, joy);

    // The menu: what is down when it closes is no click until it was let go
    fresh(ps);
    report(BUTTON(6), 255, 128);
    go(200, 20);
    CHECK(mouse_buttons == 1 && moved_x > 0, "before the menu: button %d, %d counts", mouse_buttons, moved_x);
    tpk_menu_usb_t usb;
    for (int i = 0; i < 100; i++) {  // (two seconds in the menu: the pad is the menu's)
        now_us += 20000;
        usb_hid_menu(&usb);
    }
    report(BUTTON(6) | BUTTON(1), 255, 128);  // (button 1 chose in the menu, 6 is still down)
    usb_hid_menu(&usb);
    usb_hid_menu_closed();
    moved_x = 0;
    frame(20, true);
    CHECK(mouse_buttons == 0 && joy == 0, "after the menu, both still down: mouse %d, joystick %02x", mouse_buttons, joy);
    CHECK(moved_x <= 9, "the time in the menu moves nothing: %d counts in the first frame", moved_x);
    go(200, 20);
    CHECK(mouse_buttons == 0 && joy == 0 && moved_x > 0, "held on: mouse %d, joystick %02x; the stick moves again: %d",
          mouse_buttons, joy, moved_x);
    report(BUTTON(6), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 0, "button 1 let go, 6 still down: %d", mouse_buttons);
    report(0, 128, 128);
    go(40, 20);
    report(BUTTON(6), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1, "let go and pressed again: %d", mouse_buttons);
    report(0, 128, 128);
    go(40, 20);
    // The same when the pad said nothing while the menu showed (it was worked by the keys)
    report(BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1, "down before the menu: %d", mouse_buttons);
    usb_hid_menu(&usb);
    usb_hid_menu_closed();
    go(200, 20);
    CHECK(mouse_buttons == 0, "down through a menu that the keys worked: %d", mouse_buttons);
    report(0, 128, 128);
    go(40, 20);
    report(BUTTON(12), 128, 128);
    go(40, 20);
    CHECK(mouse_buttons == 1, "and pressed again: %d", mouse_buttons);

    // Pulled out: the buttons go up and the pointer stops; plugged in again it works
    report(BUTTON(12), 255, 128);
    go(200, 20);
    CHECK(mouse_buttons == 1 && moved_x > 0, "before the pad is pulled out: %d, %d", mouse_buttons, moved_x);
    unplug();
    go(1000, 20);
    CHECK(mouse_buttons == 0 && moved_x == 0 && moved_y == 0 && button_changes == 1,
          "pulled out: buttons %d, %d and %d counts, %d changes", mouse_buttons, moved_x, moved_y, button_changes);
    plug(ps, 128, 128);
    frame(20, true);
    report(0, 255, 128);
    go(1500, 20);
    CHECK(abs(moved_x - at50) <= 1, "plugged in again: %d counts in 1.5 s", moved_x);

    // Port 1 as a joystick: the mouse is not read, the stick and its buttons do nothing
    fresh(ps);
    report(BUTTON(12) | BUTTON(6), 255, 0);
    moved_x = moved_y = 0;
    for (int i = 0; i < 50; i++) {
        frame(20, false);
    }
    CHECK(moved_x == 0 && moved_y == 0 && mouse_buttons == 0, "port 1 a joystick: %d, %d, buttons %d", moved_x, moved_y,
          mouse_buttons);
    go(100, 20);
    CHECK(moved_x > 0 && mouse_buttons == 1, "port 1 the mouse again: %d counts, buttons %d", moved_x, mouse_buttons);

    // A stick that rests a little off the middle: no creep, and it still works
    static const int rests[][2] = {{128 + 5, 128 - 6}, {128 + 14, 128 - 12}, {128 + 20, 128 + 19}, {128 - 30, 128 + 4},
                                   {128 + 45, 128 - 40}};
    for (int i = 0; i < 5; i++) {
        unplug();
        frame(20, true);
        plug(ps, rests[i][0], rests[i][1]);
        go(3000, 20);
        CHECK(moved_x == 0 && moved_y == 0, "a stick that rests at %d, %d: %d, %d counts in 3 s", rests[i][0] - 128,
              rests[i][1] - 128, moved_x, moved_y);
        // (it trembles around its rest)
        moved_x = moved_y = 0;
        for (int t = 0; t < 150; t++) {
            report(0, rests[i][0] + (t % 5) - 2, rests[i][1] + (t % 7) - 3);
            frame(20, true);
        }
        CHECK(moved_x == 0 && moved_y == 0, "the same, trembling: %d, %d", moved_x, moved_y);
        report(0, 255, rests[i][1]);
        go(1500, 20);
        CHECK(abs(moved_x - at50) <= 9, "the same at full tilt: %d counts in 1.5 s", moved_x);
        report(0, 128, 128);
        go(500, 20);
        CHECK(moved_x == 0 && moved_y == 0, "the same, now in the middle: %d, %d", moved_x, moved_y);
    }

    // An axis that rests at an end (a trigger that the pad reports as the stick): never
    unplug();
    frame(20, true);
    plug(ps, 0, 0);
    go(3000, 20);
    CHECK(moved_x == 0 && moved_y == 0, "two triggers at rest: %d, %d", moved_x, moved_y);
    for (int v = 0; v <= 255; v += 5) {
        report(0, v, 255 - v);
        go(200, 20);
        CHECK(moved_x == 0 && moved_y == 0, "the triggers at %d and %d: %d, %d", v, 255 - v, moved_x, moved_y);
    }
    unplug();
    frame(20, true);
    plug(ps, 0, 128);  // (one such axis: the other one still works)
    frame(20, true);
    report(0, 0, 255);
    go(1500, 20);
    CHECK(moved_x == 0 && abs(moved_y - at50) <= 1, "one axis at an end, the other at full tilt: %d, %d", moved_x, moved_y);
    report(0, 255, 128);
    go(1000, 20);
    CHECK(moved_x == 0 && moved_y == 0, "that axis pulled to its other end: %d, %d", moved_x, moved_y);

    // A pad without a right stick reports the middle
    fresh(ps);
    report(BUTTON(1), 128, 128);
    go(3000, 20);
    CHECK(moved_x == 0 && moved_y == 0 && mouse_buttons == 0, "no right stick: %d, %d", moved_x, moved_y);

    printf("padmousetest: %d of %d checks pass%s\n", checks - failed, checks, failed ? " FAIL" : "");
    return failed ? 1 : 0;
}
