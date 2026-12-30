// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
//
// Does a short press reach the menu, and the questions of the start? This app
// has its own door from USB to the menu (components/port/usb_hid.c,
// usb_hid_menu()), because the Amiga reads the mouse and the gamepad apart.
// Here that file runs as it is on a PC, with the port kit's own USB code
// (badge_hid_host.c), its own menu (tpk_menu.c) and the start's
// components/port/startask.c. A clock and a player: at each time the player's
// reports go in where the USB host gives them, also while the app reads a
// folder or draws a page.
//
// After the port kit's components/tpk_badge_hid/test/test_look.c, which does
// the same for the kit's own door.

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// The clock is the test's: the stub's stands still
#define esp_timer_get_time stub_timer
#include "esp_timer.h"
#undef esp_timer_get_time
static int     clock_ms = 1000;
static int64_t esp_timer_get_time(void) { return (int64_t)clock_ms * 1000; }

// The kit's USB code as it is, but for the start of the USB host: the test
// has none, and usb_hid_start() gets a stand-in
#define badge_hid_init   kit_badge_hid_init
#define badge_hid_deinit kit_badge_hid_deinit
#include "badge_hid_host.c"
#undef badge_hid_init
#undef badge_hid_deinit
esp_err_t badge_hid_init(QueueHandle_t queue) {
    (void)queue;
    return ESP_OK;
}
esp_err_t badge_hid_deinit(void) { return ESP_OK; }
esp_err_t bsp_power_set_usb_host_boost_enabled(bool enable) {
    (void)enable;
    return ESP_OK;
}

#include "startask.h"
#include "tpk_menu.h"
#include "usb_hid.h"

// ---- The player ----------------------------------------------------------------

// At `at` this is down on the gamepad: a, b, h (Home), d and u (D-pad), D (the
// stick down). Or the mouse went dx, dy with these buttons.
typedef struct {
    int         at;
    const char* pad;
    int         dx, dy, buttons;
} move_t;

static const move_t*    moves;
static int              move_count, move_next, started, closes;
static gamepad_report_t gamepad_now;
static mouse_report_t   mouse_now;

gamepad_report_t handle_gamepad_event(const uint8_t* const data, const int length) {
    (void)data, (void)length;
    return gamepad_now;
}
mouse_report_t handle_mouse_event(const uint8_t* const data, const int length) {
    (void)data, (void)length;
    return mouse_now;
}

static void report(const move_t* m) {
    static const uint8_t data[8];
    if (m->pad == NULL) {
        mouse_now = (mouse_report_t){.x_displacement = (int16_t)m->dx, .y_displacement = (int16_t)m->dy, .valid = true};
        mouse_now.buttons.val = (uint8_t)m->buttons;
        hid_host_mouse_report_callback(data, sizeof(data));
        return;
    }
    gamepad_now = (gamepad_report_t){.lx = 128, .ly = 128, .rx = 128, .ry = 128, .valid = true};
    gamepad_now.buttons.a    = strchr(m->pad, 'a') != NULL;
    gamepad_now.buttons.b    = strchr(m->pad, 'b') != NULL;
    gamepad_now.buttons.home = strchr(m->pad, 'h') != NULL;
    gamepad_now.buttons.down = strchr(m->pad, 'd') != NULL;
    gamepad_now.buttons.up   = strchr(m->pad, 'u') != NULL;
    if (strchr(m->pad, 'D') != NULL) gamepad_now.ly = 255;
    // (the first button by its number too: that is what the Amiga's fire reads)
    gamepad_now.usage_buttons = gamepad_now.buttons.a ? 1 : 0;
    hid_host_generic_report_callback(data, sizeof(data));
}

// Time goes by, and the player goes on
static void pass(int ms) {
    for (; ms > 0; ms--) {
        clock_ms++;
        while (move_next < move_count && moves[move_next].at <= clock_ms - started) {
            report(&moves[move_next++]);
        }
    }
}

void vTaskDelay(TickType_t ticks) { pass((int)ticks); }

// At the end of a test the power button closes the menu
esp_err_t bsp_input_get_queue(QueueHandle_t* queue) {
    *queue = (QueueHandle_t)1;
    return ESP_OK;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t time) {
    (void)queue, (void)time;
    if (clock_ms - started < closes) return 0;
    bsp_input_event_t event = {.type = INPUT_EVENT_TYPE_ACTION};
    event.args_action.type  = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    event.args_action.state = true;
    memcpy(item, &event, sizeof(event));
    return pdTRUE;
}
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t time) {
    (void)queue, (void)item, (void)time;
    return pdTRUE;
}

// ---- The app -------------------------------------------------------------------

// The menu's four doors, as components/port/port.c has them (without the Fn
// key, which is the keyboard's)
bool tpk_menu_port_event(bsp_input_event_t* event) { return xQueueReceive((QueueHandle_t)1, event, 0) == pdTRUE; }
void tpk_menu_port_usb(tpk_menu_usb_t* usb) { usb_hid_menu(usb); }
uint32_t tpk_menu_port_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }
void     tpk_menu_port_wait(void) { vTaskDelay(pdMS_TO_TICKS(10)); }

static uint16_t* pictures[2];
static int       picture_next, draw_ms;
static uint16_t* picture(void) { return pictures[picture_next ^= 1]; }
static void      show(const uint16_t* shown) { (void)shown, pass(draw_ms); }

static tpk_menu_config_t config = {.machine = "Test", .picture = picture, .show = show};

static int  failed, checks;
static char did[200];

// A new test: nothing is held, and the menu was closed for a long time
static void begin(const move_t* list, int count, int end) {
    static const move_t rest[] = {{0, "", 0, 0, 0}, {0, NULL, 0, 0, 0}};
    moves = NULL, move_count = move_next = 0;
    report(&rest[0]), report(&rest[1]);
    clock_ms += 10000;
    tpk_menu_init(&config);
    moves = list, move_count = count, started = clock_ms, closes = end;
    draw_ms = 5;
    did[0]  = '\0';
}

// The menu, until the player closes it: each choice is written down, and the
// app is busy for so long after it
static void menu(int busy) {
    static const tpk_row_t rows[] = {{.label = "0"}, {.label = "1"}, {.label = "2"}, {.label = "3"}, {.label = "4"}};
    int                    row    = 0;
    for (;;) {
        const tpk_did_t what = tpk_menu_list("Rows", rows, 5, &row);
        const size_t    n    = strlen(did);
        snprintf(did + n, sizeof(did) - n, "%s%d ", what == TPK_CHOOSE ? "row " : what == TPK_BACK ? "back " : "close ", row);
        if (what == TPK_CLOSE) return;
        pass(busy);
    }
}

// The Amiga: it reads the mouse, the gamepad and the gamepad's right stick
// each 20 ms, as components/port/port.c does, the last time at the end.
// Returns whether the fire button was seen down, and *menu_asked whether the
// menu was asked for.
static bool amiga(int ms, bool* menu_asked) {
    bool fire = false;
    for (int gone = 0; gone <= ms; gone += 20) {
        int          dx, dy;
        uint8_t      buttons, joy = 0, cd32 = 0;
        tpk_device_t by;
        usb_hid_poll_mouse(&dx, &dy, &buttons);
        if (usb_hid_poll_pad(&joy, &cd32) && joy != 0) fire = true;
        usb_hid_poll_stick(true, &dx, &dy, &buttons);
        if (usb_hid_menu_wanted(&by) && menu_asked != NULL) *menu_asked = true;
        if (gone < ms) pass(20);
    }
    return fire;
}

// A screen of the start: it draws for `draw`, then looks each 10 ms
// (main/main.c, ask_look()), until `end`. Each thing the player did is written
// down.
static void question(int draw, int end) {
    static const char* const names[] = {"", "up ", "down ", "choose ", "back ", "other "};
    startask_t               ask     = {0};
    startask_open(&ask);
    pass(draw);
    while (clock_ms - started < end) {
        tpk_menu_usb_t usb;
        usb_hid_menu(&usb);
        const startask_act_t act = startask_look(&ask, &usb, (uint32_t)clock_ms);
        const size_t         n   = strlen(did);
        snprintf(did + n, sizeof(did) - n, "%s", names[act]);
        pass(10);
    }
}

// Two screens of the start, one after the other: the first waits until 200,
// the second is drawn for 250 ms and waits until 1000
static void questions(void) {
    question(5, 200);
    strcat(did, "| ");
    question(250, 1000);
}

static void check(const char* what, const char* want) {
    checks++;
    if (strcmp(did, want) != 0) {
        printf("  %s: \"%s\", not \"%s\"\n", what, did, want);
        failed++;
    }
}

#define BEGIN(list, end) begin(list, sizeof(list) / sizeof(list[0]), end)

int main(void) {
    pictures[0] = calloc(TPK_MENU_W * TPK_MENU_H, 2);
    pictures[1] = calloc(TPK_MENU_W * TPK_MENU_H, 2);
    usb_hid_start();

    // ---- The menu ----

    // A press on the first row, then more while the app is busy with it
    static const move_t taps[] = {{400, "a"}, {440, ""}, {500, "d"}, {530, ""}, {560, "D"}, {590, ""}, {620, "a"}, {650, ""}};
    BEGIN(taps, 3000), menu(0);
    check("taps while the menu waits", "row 0 row 2 close 2 ");
    BEGIN(taps, 3000), menu(700);
    check("taps while the app reads a folder", "row 0 row 2 close 2 ");
    BEGIN(taps, 3000), draw_ms = 180, menu(0);
    check("taps while a slow page is drawn", "row 0 row 2 close 2 ");
    BEGIN(taps, 3000), draw_ms = 300, menu(0);
    check("taps while a page of 300 ms is drawn", "row 0 row 2 close 2 ");

    static const move_t held[] = {{100, "a"}, {140, ""}, {500, "d"}, {1000, ""}};
    BEGIN(held, 3000), menu(700);
    check("a press that is still held at the first look", "row 0 close 1 ");
    static const move_t through[] = {{100, "a"}, {1500, ""}};
    BEGIN(through, 3000), menu(700);
    check("a button held through the pause is one press", "row 0 close 0 ");

    // The mouse: the pointer to the second row and a choice there; then, while
    // the app is busy, three rows down and a click
    static const move_t click[] = {{50, NULL, 0, -2000, 0}, {80, NULL, 0, 130, 0}, {150, "a"}, {180, ""},
                                   {300, NULL, 0, 60, 0}, {330, NULL, 0, 60, 0}, {400, NULL, 0, 0, 1}, {430, NULL, 0, 0, 0}};
    BEGIN(click, 3000), menu(0);
    check("a click while the menu waits", "row 1 row 4 close 4 ");
    BEGIN(click, 3000), menu(700);
    check("a click while the app reads a folder", "row 1 row 4 close 4 ");

    // What the Amiga had is not the menu's: fire, a direction, a click, and
    // Home, which asks for the menu
    static const move_t play[] = {{100, "a"}, {130, ""}, {200, "d"}, {230, ""}, {300, NULL, 50, 50, 1}, {330, NULL, 0, 0, 0}, {390, "h"}, {900, ""}};
    bool                asked  = false;
    BEGIN(play, 3000);
    const bool fire = amiga(400, &asked);
    menu(0);
    check("the Amiga's presses are not the menu's", "close 0 ");
    checks += 3;
    if (!fire) printf("  the Amiga did not see its fire button\n"), failed++;
    if (!asked) printf("  Home did not ask for the menu\n"), failed++;
    if (clock_ms - started < 3000) printf("  the menu closed at the Amiga's Home button\n"), failed++;

    // And what the menu had is not the Amiga's: the button that chose is
    // still down when the menu closes. Its next press is the Amiga's again.
    static const move_t choose[] = {{900, "a"}, {1300, ""}, {1500, "a"}, {1540, ""}};
    BEGIN(choose, 1000), menu(0);
    check("a row chosen just before the menu closes", "row 0 close 0 ");
    usb_hid_menu_closed();
    checks += 2;
    if (amiga(1400 - (clock_ms - started), NULL)) printf("  the menu's press comes to the Amiga as fire\n"), failed++;
    if (!amiga(300, NULL)) printf("  the Amiga does not get the press after the menu's\n"), failed++;

    // ---- The questions of the start ----

    static const move_t answer[] = {{300, "a"}, {340, ""}};
    BEGIN(answer, 0), question(5, 1000);
    check("a tap while a question waits", "choose ");
    // While the next screen is drawn: a direction and the bottom button
    static const move_t early[] = {{260, "d"}, {300, ""}, {350, "a"}, {390, ""}};
    BEGIN(early, 0), questions();
    check("taps while the next question's screen is drawn", "| down choose ");
    // The button that answered a question is still down when the next screen
    // opens, or is let go while that is drawn: no answer to that one
    static const move_t stale[] = {{150, "a"}, {700, ""}};
    BEGIN(stale, 0), questions();
    check("a button that is down when the next question opens", "choose | ");
    static const move_t let_go[] = {{150, "a"}, {300, ""}};
    BEGIN(let_go, 0), questions();
    check("a button let go while the next question's screen is drawn", "choose | ");
    // A click of the mouse while the next screen is drawn
    static const move_t press[] = {{300, NULL, 0, 0, 1}, {340, NULL, 0, 0, 0}};
    BEGIN(press, 0), questions();
    check("a click while the next question's screen is drawn", "| choose ");

    free(pictures[0]);
    free(pictures[1]);
    printf("short presses, the menu and the start: %d of %d right\n", checks - failed, checks);
    return failed != 0;
}
