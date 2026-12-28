// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The start of the app on the PC: main/main.c as it is (its screens, its
// questions, the hand-over to the port) with components/port/startask.c,
// settings.c and views.c, played from a script by the badge's keys alone, by
// a USB gamepad alone, by a USB mouse alone, and with a gamepad that comes
// and goes while a question waits. The badge is a stand-in: the BSP's input
// queue and the gamepad's report come from the script (in the badge's own
// structures), the screen is the list of the lines of text on it, the card
// is a folder made for each case, and the port writes down what it was
// started with.
//
// Each case runs in a process of its own, because main.c keeps what it has
// found. A case ends when the app starts the Amiga or goes back to the
// launcher; which of the two, and with what, is what the case expects.
//   starttest [-v] [name of one case], in a new, empty folder (starttest.sh)
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "bsp/device.h"
#include "bsp/display.h"
#include "bsp/input.h"
#include "bsp/storage.h"
#include "crashlog.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"
#include "port.h"
#include "sdlog.h"
#include "settings.h"
#include "usb_hid.h"

void app_main(void);

int                starttest_log;
static const char* test_name = "";

static void fail(const char* format, ...) __attribute__((format(printf, 1, 2), noreturn));

// ---- The script ----------------------------------------------------------------

typedef enum {
    S_KEY,    // an event of the BSP's queue
    S_PAD,    // the gamepad from now on
    S_MOUSE,  // what the mouse did
    S_WAIT,
    S_SEE,  // a screen since the last one seen has this text
    S_NOW,  // the screen now has it
    S_NOT,  // the screen now does not have it
} step_kind_t;

typedef struct {
    step_kind_t       kind;
    bsp_input_event_t event;
    bool              pad_in;
    gamepad_report_t  pad;
    int               wheel;
    uint8_t           pressed;
    int               ms;
    const char*       text;
    int               line;  // of this file
} step_t;

#define MAX_STEPS 512
static step_t script[MAX_STEPS];
static int    script_steps, script_at;

static step_t* step(step_kind_t kind, int line) {
    if (script_steps >= MAX_STEPS) {
        fail("the script is too long");
    }
    step_t* s = &script[script_steps++];
    memset(s, 0, sizeof(*s));
    s->kind = kind;
    s->line = line;
    return s;
}

static void key_at(int line, bsp_input_navigation_key_t key) {
    for (int down = 1; down >= 0; down--) {
        step_t* s                      = step(S_KEY, line);
        s->event.type                  = INPUT_EVENT_TYPE_NAVIGATION;
        s->event.args_navigation.key   = key;
        s->event.args_navigation.state = down != 0;
    }
}
// A key as the message screens take it: its scancode, as the keyboard sends
// it before the navigation event
static void scancode_at(int line) {
    step_t* s                       = step(S_KEY, line);
    s->event.type                   = INPUT_EVENT_TYPE_SCANCODE;
    s->event.args_scancode.scancode = 0x1c;
}
static void power_at(int line) {
    step_t* s                  = step(S_KEY, line);
    s->event.type              = INPUT_EVENT_TYPE_ACTION;
    s->event.args_action.type  = BSP_INPUT_ACTION_TYPE_POWER_BUTTON;
    s->event.args_action.state = true;
}

// The gamepad's buttons for a script
enum {
    P_UP         = 1 << 0,  // the D-pad
    P_DOWN       = 1 << 1,
    P_LEFT       = 1 << 2,
    P_A          = 1 << 3,  // the bottom button
    P_B          = 1 << 4,  // the right one
    P_X          = 1 << 5,
    P_START      = 1 << 6,
    P_SELECT     = 1 << 7,
    P_HOME       = 1 << 8,
    P_STICK_UP   = 1 << 9,  // the left stick, all the way
    P_STICK_DOWN = 1 << 10,
    P_STICK_OFF  = 1 << 11,  // the left stick a little off its middle
    P_SILENT     = 1 << 12,  // plugged in, and it has sent no report yet
    P_OUT        = 1 << 13,  // not plugged in
};

static void pad_at(int line, int bits) {
    step_t* s = step(S_PAD, line);
    s->pad_in = (bits & P_OUT) == 0;
    if (!s->pad_in || (bits & P_SILENT)) {
        return;
    }
    gamepad_report_t* g = &s->pad;
    g->valid            = true;
    g->lx = g->ly = g->rx = g->ry = 128;
    g->buttons.up = g->dpad_up = (bits & P_UP) != 0;
    g->buttons.down = g->dpad_down = (bits & P_DOWN) != 0;
    g->buttons.left = g->dpad_left = (bits & P_LEFT) != 0;
    g->buttons.a      = (bits & P_A) != 0;
    g->buttons.b      = (bits & P_B) != 0;
    g->buttons.x      = (bits & P_X) != 0;
    g->buttons.start  = (bits & P_START) != 0;
    g->buttons.select = (bits & P_SELECT) != 0;
    g->buttons.home   = (bits & P_HOME) != 0;
    if (bits & P_STICK_UP) g->ly = 0;
    if (bits & P_STICK_DOWN) g->ly = 255;
    if (bits & P_STICK_OFF) {
        g->lx = 100;
        g->ly = 150;
    }
    g->usage_buttons = g->buttons.val & 0xfff;
}
static void mouse_at(int line, int wheel, uint8_t pressed) {
    step_t* s  = step(S_MOUSE, line);
    s->wheel   = wheel;
    s->pressed = pressed;
}
static void wait_at(int line, int ms) {
    step(S_WAIT, line)->ms = ms;
}
static void text_at(int line, step_kind_t kind, const char* text) {
    step(kind, line)->text = text;
}

#define key(k)        key_at(__LINE__, BSP_INPUT_NAVIGATION_KEY_##k)
#define scancode()    scancode_at(__LINE__)
#define power()       power_at(__LINE__)
#define pad(bits)     pad_at(__LINE__, bits)
// A press: down for one look, then up. Before it, and before what the mouse
// does, the player takes 30 ms: the first look of a screen is not for answers.
#define press(bits)   (wait_at(__LINE__, 30), pad_at(__LINE__, bits), pad_at(__LINE__, 0))
#define wheel(n)      (wait_at(__LINE__, 30), mouse_at(__LINE__, n, 0))
#define click(b)      (wait_at(__LINE__, 30), mouse_at(__LINE__, 0, b))
#define wait(ms)      wait_at(__LINE__, ms)
#define see(text)     text_at(__LINE__, S_SEE, text)
#define now(text)     text_at(__LINE__, S_NOW, text)
#define now_not(text) text_at(__LINE__, S_NOT, text)

static uint32_t clock_ms = 5000;  // the badge's clock: it moves when the app waits

// ---- The screen: the lines of text on it ----------------------------------------

typedef struct {
    int  y;
    char text[128];
} line_t;

static line_t drawn[80];  // the picture that the app draws in
static int    drawn_count;
static char*  screens[4096];  // each picture that it put on the panel
static int    screen_count, screen_seen;

const pax_font_t pax_font_sky_mono_raw = 0;

bool pax_buf_init(pax_buf_t* buf, void* mem, int w, int h, pax_buf_type_t type) {
    (void)mem;
    (void)type;
    // (the panel stands on its side: the app turns the picture)
    buf->w = w;
    buf->h = h;
    return true;
}
void pax_buf_destroy(pax_buf_t* buf) {
    (void)buf;
}
void pax_buf_reversed(pax_buf_t* buf, bool reversed) {
    (void)buf;
    (void)reversed;
}
void pax_buf_set_orientation(pax_buf_t* buf, pax_orientation_t orientation) {
    if (orientation == PAX_O_ROT_CCW || orientation == PAX_O_ROT_CW) {
        const int w = buf->w;
        buf->w      = buf->h;
        buf->h      = w;
    }
}
int pax_buf_get_width(const pax_buf_t* buf) {
    return buf->w;
}
int pax_buf_get_height(const pax_buf_t* buf) {
    return buf->h;
}
void* pax_buf_get_pixels(pax_buf_t* buf) {
    return buf;
}
void pax_background(pax_buf_t* buf, uint32_t colour) {
    (void)buf;
    (void)colour;
    drawn_count = 0;
}
void pax_simple_rect(pax_buf_t* buf, uint32_t colour, float x, float y, float w, float h) {
    (void)buf;
    (void)colour;
    (void)x;
    (void)w;
    int kept = 0;
    for (int i = 0; i < drawn_count; i++) {
        if (drawn[i].y < (int)y || drawn[i].y >= (int)(y + h)) {
            drawn[kept++] = drawn[i];
        }
    }
    drawn_count = kept;
}
pax_vec2f pax_text_size(const pax_font_t* font, float size, const char* text) {
    (void)font;
    int lines = 1, widest = 0, width = 0;
    for (const char* c = text; *c != '\0'; c++) {
        if (*c == '\n') {
            lines++;
            width = 0;
        } else if (++width > widest) {
            widest = width;
        }
    }
    return (pax_vec2f){widest * 7 * size / 9, lines * size};
}
pax_vec2f pax_draw_text(pax_buf_t* buf, uint32_t colour, const pax_font_t* font, float size, float x, float y,
                        const char* text) {
    (void)colour;
    for (int row = 0; *text != '\0'; row++) {
        const size_t n = strcspn(text, "\n");
        if (n > 0) {
            if (drawn_count >= (int)(sizeof(drawn) / sizeof(drawn[0])) || n >= sizeof(drawn[0].text)) {
                fail("too much text on a screen");
            }
            // Sky Mono is 7 dots wide at 9 high: a line of the small text (the
            // headings, the bottom lines) must end on the panel. (The list's
            // lines are cut at 40 letters by the app, and the longest two of
            // the machines' names lose their last letters at the edge, as in
            // 0.16.4.)
            if (size <= 16 && x + (float)n * 7 * size / 9 > (float)buf->w) {
                fail("a line of %d letters at size %d does not fit the screen: %.*s", (int)n, (int)size, (int)n, text);
            }
            drawn[drawn_count].y = (int)(y + (float)row * size);
            snprintf(drawn[drawn_count].text, sizeof(drawn[0].text), "%.*s", (int)n, text);
            drawn_count++;
        }
        text += n + (text[n] == '\n');
    }
    return pax_text_size(font, size, text);
}

esp_err_t bsp_display_get_parameters(size_t* h_res, size_t* v_res, bsp_display_color_format_t* format,
                                     bsp_display_endianness_t* endian) {
    *h_res  = 480;
    *v_res  = 800;
    *format = BSP_DISPLAY_COLOR_FORMAT_16_565RGB;
    *endian = BSP_DISPLAY_ENDIAN_LITTLE;
    return ESP_OK;
}
bsp_display_rotation_t bsp_display_get_default_rotation(void) {
    return BSP_DISPLAY_ROTATION_270;
}
static int by_y(const void* a, const void* b) {
    return ((const line_t*)a)->y - ((const line_t*)b)->y;
}
esp_err_t bsp_display_blit(int x, int y, size_t w, size_t h, const void* pixels) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)pixels;
    static line_t sorted[sizeof(drawn) / sizeof(drawn[0])];
    memcpy(sorted, drawn, sizeof(sorted));
    qsort(sorted, (size_t)drawn_count, sizeof(sorted[0]), by_y);
    size_t size = 1;
    for (int i = 0; i < drawn_count; i++) {
        size += strlen(sorted[i].text) + 1;
    }
    char* text = malloc(size);
    text[0]    = '\0';
    for (int i = 0; i < drawn_count; i++) {
        strcat(text, sorted[i].text);
        strcat(text, "\n");
    }
    if (screen_count >= (int)(sizeof(screens) / sizeof(screens[0]))) {
        fail("too many screens");
    }
    screens[screen_count++] = text;
    if (starttest_log) {
        printf("    ---- screen %d at %u ms ----\n%s", screen_count, (unsigned)clock_ms, text);
    }
    return ESP_OK;
}
esp_err_t bsp_display_wait(uint32_t ticks) {
    (void)ticks;
    return ESP_OK;
}

static void fail(const char* format, ...) {
    va_list ap;
    va_start(ap, format);
    printf("FAILED %s", test_name);
    if (script_at < script_steps) {
        printf(" (the script's step of line %d)", script[script_at].line);
    }
    printf(": ");
    vprintf(format, ap);
    va_end(ap);
    printf("\n");
    if (screen_count > 0) {
        printf("  the screen:\n%s", screens[screen_count - 1]);
    }
    fflush(stdout);
    _exit(1);
}

// What the script wants to see: looked at when the app looks at its input
// again, or ends. It has drawn what the step before did by then.
static void checks_due(void) {
    for (; script_at < script_steps; script_at++) {
        const step_t* s    = &script[script_at];
        const char*   last = screen_count > 0 ? screens[screen_count - 1] : "";
        if (s->kind == S_SEE) {
            int i = screen_seen;
            while (i < screen_count && strstr(screens[i], s->text) == NULL) {
                i++;
            }
            if (i >= screen_count) {
                fail("no screen has shown \"%s\"", s->text);
            }
            screen_seen = i;
        } else if (s->kind == S_NOW) {
            if (strstr(last, s->text) == NULL) {
                fail("the screen does not show \"%s\"", s->text);
            }
            screen_seen = screen_count > 0 ? screen_count - 1 : 0;
        } else if (s->kind == S_NOT) {
            if (strstr(last, s->text) != NULL) {
                fail("the screen shows \"%s\"", s->text);
            }
        } else {
            return;
        }
    }
}

// ---- The clock and the input ------------------------------------------------------

int64_t esp_timer_get_time(void) {
    return (int64_t)clock_ms * 1000;
}
void vTaskDelay(TickType_t ticks) {
    clock_ms += ticks;
}

// The app waits for the player
static void waited(uint32_t ms) {
    clock_ms += ms;
    if (script_at >= script_steps) {
        fail("the app waits for the player, and the script has ended");
    }
    if (script[script_at].kind == S_WAIT) {
        script[script_at].ms -= (int)ms;
        if (script[script_at].ms <= 0) {
            script_at++;
        }
    }
    if (clock_ms > 10 * 60 * 1000) {
        fail("ten minutes have gone by");
    }
}

static int the_queue;
esp_err_t  bsp_input_get_queue(QueueHandle_t* queue) {
    *queue = &the_queue;
    return ESP_OK;
}
BaseType_t xQueueReceive(QueueHandle_t queue, void* item, TickType_t ticks) {
    (void)queue;
    checks_due();
    if (script_at < script_steps && script[script_at].kind == S_KEY) {
        memcpy(item, &script[script_at++].event, sizeof(bsp_input_event_t));
        return pdTRUE;
    }
    waited(ticks == portMAX_DELAY ? 10 : ticks);
    return pdFALSE;
}
BaseType_t xQueueSend(QueueHandle_t queue, const void* item, TickType_t ticks) {
    (void)queue;
    (void)item;
    (void)ticks;
    return pdTRUE;
}
BaseType_t xQueueReset(QueueHandle_t queue) {
    (void)queue;
    return pdTRUE;
}
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t queue) {
    (void)queue;
    return script_at < script_steps && script[script_at].kind == S_KEY ? 1 : 0;
}

// The USB side (components/port/usb_hid.c on the badge)
static bool           usb_fails;  // the case: the USB host does not start
static bool           usb_started, usb_stopped, usb_closed;
static int            usb_started_at_screen = -1;
static bool           usb_started_before_card;
static bool           card_asked;
static tpk_menu_usb_t usb_now;

void usb_hid_start(void) {
    if (usb_started_at_screen < 0) {
        usb_started_at_screen   = screen_count;
        usb_started_before_card = !card_asked;
    }
    usb_started = !usb_fails;
}
void usb_hid_stop(void) {
    usb_stopped = true;
}
bool usb_hid_cost(usb_hid_cost_t* cost) {
    memset(cost, 0, sizeof(*cost));
    return usb_started;
}
void usb_hid_menu(tpk_menu_usb_t* usb) {
    checks_due();
    usb_now.dx = usb_now.dy = usb_now.wheel = 0;
    usb_now.pressed                         = 0;
    if (script_at < script_steps && script[script_at].kind == S_PAD) {
        usb_now.pad    = script[script_at].pad_in;
        usb_now.report = script[script_at].pad;
        script_at++;
    } else if (script_at < script_steps && script[script_at].kind == S_MOUSE) {
        usb_now.wheel   = script[script_at].wheel;
        usb_now.pressed = script[script_at].pressed;
        script_at++;
    }
    if (usb_started) {
        *usb = usb_now;
    } else {
        memset(usb, 0, sizeof(*usb));  // (as usb_hid.c before the host has started)
    }
}
void usb_hid_menu_closed(void) {
    usb_closed = true;
}

// ---- The rest of the badge ----------------------------------------------------------

static bool card_in = true;

esp_err_t bsp_device_initialize(const bsp_configuration_t* configuration) {
    (void)configuration;
    return ESP_OK;
}
esp_err_t bsp_storage_mount(bsp_storage_type_t type, const char* path) {
    (void)type;
    (void)path;
    card_asked = true;
    return card_in ? ESP_OK : ESP_FAIL;
}
esp_reset_reason_t esp_reset_reason(void) {
    return ESP_RST_POWERON;
}
size_t heap_caps_get_free_size(int caps) {
    return caps == MALLOC_CAP_INTERNAL ? 100000 : 20000000;
}
size_t heap_caps_get_largest_free_block(int caps) {
    return heap_caps_get_free_size(caps) / 2;
}
esp_err_t nvs_flash_init(void) {
    return ESP_OK;
}
esp_err_t nvs_flash_erase(void) {
    return ESP_OK;
}
esp_err_t nvs_open(const char* name, int mode, nvs_handle_t* handle) {
    (void)name;
    (void)mode;
    (void)handle;
    return ESP_FAIL;
}
esp_err_t nvs_get_str(nvs_handle_t handle, const char* key, char* value, size_t* size) {
    (void)handle;
    (void)key;
    (void)value;
    (void)size;
    return ESP_FAIL;
}
void nvs_close(nvs_handle_t handle) {
    (void)handle;
}
void vTaskDelete(TaskHandle_t task) {
    (void)task;
}
BaseType_t xTaskCreate(void (*code)(void*), const char* name, unsigned stack, void* arg, int priority,
                       TaskHandle_t* task) {
    (void)code;
    (void)name;
    (void)stack;
    (void)arg;
    (void)priority;
    (void)task;
    return pdPASS;
}

// ---- The port ----------------------------------------------------------------------

// The machines, as the port has them (cut from components/port/port.c by
// starttest.sh)
#include "starttest_port.inc"

static int kick_model;  // of the Kickstart that port_check_kickstart() took last

bool port_is_cd32_ext(const char* path) {
    return strstr(path, "cd32-ext") != NULL;
}
bool port_is_cd32_fmv(const char* path) {
    return strstr(path, "fmv") != NULL;
}
bool port_is_cdtv_ext(const char* path) {
    return strstr(path, "cdtv-ext") != NULL;
}
void port_set_cd32_ext(const char* path) {
    (void)path;
}
void port_set_cd32_fmv(const char* path) {
    (void)path;
}
void port_set_cdtv_ext(const char* path) {
    (void)path;
}
// A Kickstart of the test's card is a file with the model's number in it
bool port_check_kickstart(const char* path, char* message, size_t len) {
    FILE* f    = fopen(path, "r");
    kick_model = 0;
    if (f == NULL || fscanf(f, "%d", &kick_model) != 1 || kick_model == 0) {
        snprintf(message, len, "This file is not a Kickstart ROM.");
        kick_model = 0;
    }
    if (f != NULL) {
        fclose(f);
    }
    return kick_model != 0;
}
bool port_memory_fits(int memory, char* message, size_t len) {
    if (port_memory[memory].model == kick_model) {
        return true;
    }
    snprintf(message, len, "This Kickstart is for another machine (%d).", kick_model);
    return false;
}

static const char* expected;  // how the case must end

static const char* base(const char* const* paths, int index) {
    if (index < 0) {
        return "-";
    }
    const char* slash = strrchr(paths[index], '/');
    return slash != NULL ? slash + 1 : paths[index];
}

static void finish(const char* result) __attribute__((noreturn));
static void finish(const char* result) {
    // (letting go of the key or the button that was the last answer is no step to wait for)
    for (;;) {
        checks_due();
        if (script_at >= script_steps) {
            break;
        }
        const step_t* s = &script[script_at];
        if (s->kind == S_KEY && s->event.type == INPUT_EVENT_TYPE_NAVIGATION && !s->event.args_navigation.state) {
            script_at++;
        } else if (s->kind == S_PAD && s->pad.buttons.val == 0 && s->pad.ly == 128) {
            script_at++;
        } else {
            fail("the app ended (%s) and the script had not: %d steps left", result, script_steps - script_at);
        }
    }
    if (strcmp(result, expected) != 0) {
        script_at = script_steps;
        fail("it ended with\n    %s\n  and not with\n    %s", result, expected);
    }
    if (usb_started_at_screen != 0 || !usb_started_before_card) {
        fail("the USB host did not start before the first screen and the card");
    }
    if (starttest_log) {
        printf("    %s\n", result);
    }
    fflush(stdout);
    _exit(0);
}

void port_run(const port_config_t* config, char* message, size_t len) {
    (void)message;
    (void)len;
    char result[600];
    snprintf(result, sizeof(result), "run: %s, kick %s, DF0 %s, DF1 %s, hard disk %s, CD %s%s",
             port_memory[config->memory].name, base(config->kicks, config->kick), base(config->disks, config->df0),
             base(config->disks, config->df1), base(config->hds, config->hd), base(config->cds, config->cd),
             usb_closed ? "" : "; usb_hid_menu_closed() was NOT called");
    finish(result);
}

void bsp_device_restart_to_launcher(void) {
    finish(usb_stopped ? "launcher" : "launcher; usb_hid_stop() was NOT called");
}

// ---- The card -------------------------------------------------------------------------

static void file(const char* name, const char* text) {
    char path[300];
    snprintf(path, sizeof(path), PORT_DIR "/%s", name);
    FILE* f = fopen(path, "w");
    if (f == NULL) {
        fail("cannot write %s", path);
    }
    fputs(text, f);
    fclose(f);
}

// The machines by their place in port_memory
enum { A500 = 0, A500_1MB = 1, A1200 = 7, CD32 = 10, CDTV = 11 };

// Three Kickstarts, three disks, a hard disk, two CDs
static void card_full(void) {
    file("kick13.rom", "500");
    file("kick31-a1200.rom", "1200");
    file("kick31-cd32.rom", "32");
    file("cd32-ext.rom", "0");
    file("alpha.adf", "");
    file("beta.adf", "");
    file("gamma.adz", "");
    file("work.hdf", "");
    file("disc-one.iso", "");
    file("disc-two.iso", "");
}

// The last choices: an A500 with alpha in DF0
static void last_choices(void) {
    settings_t s;
    settings_defaults(&s);
    strcpy(s.kick, "kick13.rom");
    strcpy(s.df0, "alpha.adf");
    s.model   = 500;
    s.chip_kb = 512;
    s.slow_kb = 512;
    s.fast_kb = 0;
    if (!settings_save(&s, PORT_SETTINGS)) {
        fail("cannot write " PORT_SETTINGS);
    }
}

// ---- The cases ------------------------------------------------------------------------

#define RUN_LAST  "run: A500: 512 KB chip + 512 KB slow, kick kick13.rom, DF0 alpha.adf, DF1 -, hard disk -, CD -"
#define RUN_AGAIN "run: A500: 512 KB chip + 512 KB slow, kick kick13.rom, DF0 beta.adf, DF1 gamma.adz, hard disk work.hdf, CD -"
#define RUN_CD32  "run: CD32: 2 MB chip (68EC020, AGA, CD), kick kick31-cd32.rom, DF0 -, DF1 -, hard disk -, CD disc-two.iso"

// -- The first question: the last choices

static void last_by_keys(void) {
    card_full();
    last_choices();
    see("The last choices:");
    now("Kickstart  kick13.rom");
    now("> Start");
    now("Up and down to choose, Enter to go on, Esc to leave");
    now_not("Gamepad");
    key(RETURN);
    see("Starting...");
    expected = RUN_LAST;
}
static void last_by_pad(void) {
    card_full();
    last_choices();
    pad(0);  // a gamepad is in from the start
    see("The last choices:");
    see("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    now("> Start");
    press(P_A);
    see("Starting...");
    expected = RUN_LAST;
}
static void last_by_pad_start(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_START);
    expected = RUN_LAST;
}
static void last_by_mouse(void) {
    card_full();
    last_choices();
    click(1);
    expected = RUN_LAST;
}
static void last_by_space(void) {
    card_full();
    last_choices();
    key(SPACE_L);
    expected = RUN_LAST;
}

// -- Every question, one after another: choose again, the machine, the
// Kickstart, DF0, DF1, the hard disk

static void all_by_keys(void) {
    card_full();
    last_choices();
    see("The last choices:");
    key(DOWN);
    see("> Choose again");
    key(RETURN);
    see("Which Amiga, and how much memory?");
    now("> A500: 512 KB chip + 512 KB slow");
    key(RETURN);
    see("Which Kickstart?");
    now("> kick13.rom");
    key(RETURN);
    see("Which disk in DF0?");
    now("> alpha.adf");
    key(DOWN);
    see("> beta.adf");
    key(RETURN);
    see("Which disk in DF1?");
    now("> (none)");
    key(UP);  // round to the last one
    see("> gamma.adz");
    key(RETURN);
    see("Which hard disk?");
    now("The Amiga writes to it at once, as to a real hard disk:");
    now("> (none)");
    now("Up and down to choose, Enter to start, Esc to leave");
    key(DOWN);
    see("> work.hdf");
    key(RETURN);
    see("Starting...");
    expected = RUN_AGAIN;
}
static void all_by_pad(void) {
    card_full();
    last_choices();
    pad(0);
    see("The last choices:");
    press(P_DOWN);
    see("> Choose again");
    press(P_A);
    see("Which Amiga, and how much memory?");
    now("> A500: 512 KB chip + 512 KB slow");
    now("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    press(P_A);
    see("Which Kickstart?");
    now("> kick13.rom");
    press(P_START);
    see("Which disk in DF0?");
    now("> alpha.adf");
    press(P_STICK_DOWN);
    see("> beta.adf");
    press(P_A);
    see("Which disk in DF1?");
    now("> (none)");
    press(P_STICK_UP);  // round to the last one
    see("> gamma.adz");
    press(P_A);
    see("Which hard disk?");
    now("> (none)");
    now("Gamepad: D-pad or stick, A or Start to start, B to leave");
    press(P_DOWN);
    see("> work.hdf");
    press(P_A);
    see("Starting...");
    expected = RUN_AGAIN;
}
static void all_by_mouse(void) {
    card_full();
    last_choices();
    see("The last choices:");
    wheel(-1);
    see("> Choose again");
    click(1);
    see("Which Amiga, and how much memory?");
    click(1);
    see("Which Kickstart?");
    click(1);
    see("Which disk in DF0?");
    wheel(-1);
    see("> beta.adf");
    click(1);
    see("Which disk in DF1?");
    wheel(1);
    see("> gamma.adz");
    click(1);
    see("Which hard disk?");
    wheel(-1);
    see("> work.hdf");
    click(1);
    expected = RUN_AGAIN;
}
// (the keys as before, with a gamepad in that is not touched and whose stick
// is a little off its middle)
static void all_by_keys_with_pad_in(void) {
    card_full();
    last_choices();
    pad(P_STICK_OFF);
    see("The last choices:");
    key(DOWN);
    key(RETURN);
    see("Which Amiga, and how much memory?");
    wait(2000);
    now("> A500: 512 KB chip + 512 KB slow");
    key(RETURN);
    see("Which Kickstart?");
    key(RETURN);
    see("Which disk in DF0?");
    key(DOWN);
    key(RETURN);
    see("Which disk in DF1?");
    key(UP);
    key(RETURN);
    see("Which hard disk?");
    key(DOWN);
    key(RETURN);
    expected = RUN_AGAIN;
}

// -- The CD32: the machine, its Kickstart, the CD

static void cd32_by_keys(void) {
    card_full();
    last_choices();
    key(DOWN);
    key(RETURN);
    see("Which Amiga, and how much memory?");
    key(UP);
    see("> CDTV: 1 MB chip (68000, CD)");
    key(UP);
    see("> CD32: 2 MB chip (68EC020, AGA, CD)");
    key(RETURN);
    see("Which Kickstart?");
    now("> kick31-cd32.rom");
    key(RETURN);
    see("Which CD?");
    now("> (none)");
    key(DOWN);
    key(DOWN);
    see("> disc-two.iso");
    key(RETURN);
    expected = RUN_CD32;
}
static void cd32_by_pad(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    press(P_A);
    see("Which Amiga, and how much memory?");
    press(P_UP);
    see("> CDTV: 1 MB chip (68000, CD)");
    press(P_UP);
    see("> CD32: 2 MB chip (68EC020, AGA, CD)");
    press(P_A);
    see("Which Kickstart?");
    now("> kick31-cd32.rom");
    press(P_A);
    see("Which CD?");
    now("> (none)");
    now("Gamepad: D-pad or stick, A or Start to start, B to leave");
    press(P_DOWN);
    press(P_DOWN);
    see("> disc-two.iso");
    press(P_START);
    expected = RUN_CD32;
}

// -- A Kickstart that does not fit the machine: said, and asked again

static void wrong_kickstart_by_pad(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    press(P_A);
    see("Which Amiga, and how much memory?");
    press(P_A);
    see("Which Kickstart?");
    press(P_DOWN);
    see("> kick31-a1200.rom");
    press(P_A);
    see("This Kickstart is for another machine (1200).");
    see("Choose another one in a moment");
    see("Which Kickstart?");
    now("> kick31-a1200.rom");
    press(P_UP);
    see("> kick13.rom");
    press(P_A);
    see("Which disk in DF0?");
    press(P_A);
    see("Which disk in DF1?");
    press(P_A);
    see("Which hard disk?");
    press(P_A);
    expected = "run: A500: 512 KB chip + 512 KB slow, kick kick13.rom, DF0 alpha.adf, DF1 -, hard disk -, CD -";
}

// -- The way out of each question

static void leave_by_esc(void) {
    card_full();
    last_choices();
    see("The last choices:");
    key(ESC);
    expected = "launcher";
}
static void leave_by_power(void) {
    card_full();
    last_choices();
    key(DOWN);
    key(RETURN);
    see("Which Amiga, and how much memory?");
    power();
    expected = "launcher";
}
static void leave_by_pad(void) {
    card_full();
    last_choices();
    pad(0);
    see("The last choices:");
    press(P_B);
    expected = "launcher";
}
static void leave_by_pad_at_each(int question) {
    static const char* const heads[] = {"Which Amiga, and how much memory?", "Which Kickstart?", "Which disk in DF0?",
                                        "Which disk in DF1?", "Which hard disk?"};
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    press(P_A);
    for (int q = 0; q < question; q++) {
        see(heads[q]);
        press(P_A);
    }
    see(heads[question]);
    press(P_B);
    expected = "launcher";
}
static void leave_at_machine(void) {
    leave_by_pad_at_each(0);
}
static void leave_at_kickstart(void) {
    leave_by_pad_at_each(1);
}
static void leave_at_df0(void) {
    leave_by_pad_at_each(2);
}
static void leave_at_df1(void) {
    leave_by_pad_at_each(3);
}
static void leave_at_hard_disk(void) {
    leave_by_pad_at_each(4);
}
static void leave_by_mouse(void) {
    card_full();
    last_choices();
    key(DOWN);
    key(RETURN);
    see("Which Amiga, and how much memory?");
    click(2);
    expected = "launcher";
}

// -- A gamepad that comes and goes while a question waits

static void plug_in_the_middle(void) {
    card_full();
    last_choices();
    see("The last choices:");
    now_not("Gamepad");
    key(DOWN);
    key(RETURN);
    see("Which Amiga, and how much memory?");
    key(RETURN);
    see("Which Kickstart?");
    now_not("Gamepad");
    wait(500);
    pad(0);  // plugged in here
    see("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    now("Which Kickstart?");
    now("> kick13.rom");
    press(P_A);
    see("Which disk in DF0?");
    now("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    press(P_DOWN);
    see("> beta.adf");
    press(P_A);
    see("Which disk in DF1?");
    press(P_UP);
    press(P_A);
    see("Which hard disk?");
    press(P_DOWN);
    press(P_A);
    expected = RUN_AGAIN;
}
static void unplug_in_the_middle(void) {
    card_full();
    last_choices();
    pad(0);
    see("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    press(P_DOWN);
    press(P_A);
    see("Which Amiga, and how much memory?");
    press(P_A);
    see("Which Kickstart?");
    now("Gamepad");
    pad(P_DOWN);  // pulled out with a direction held: nothing moves on
    pad(P_OUT);
    see("> kick31-a1200.rom");
    wait(1500);
    now("> kick31-a1200.rom");
    now_not("Gamepad");
    key(UP);
    see("> kick13.rom");
    key(RETURN);
    see("Which disk in DF0?");
    now_not("Gamepad");
    key(DOWN);
    key(RETURN);
    see("Which disk in DF1?");
    key(UP);
    key(RETURN);
    see("Which hard disk?");
    key(DOWN);
    key(RETURN);
    expected = RUN_AGAIN;
}
// (out and in again in one question, then the mouse and the keys too)
static void all_three_in_one_run(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    see("> Choose again");
    pad(P_OUT);
    wait(300);
    now_not("Gamepad");
    pad(0);
    see("Gamepad");
    press(P_A);
    see("Which Amiga, and how much memory?");
    click(1);
    see("Which Kickstart?");
    key(RETURN);
    see("Which disk in DF0?");
    wheel(-1);
    press(P_A);
    see("Which disk in DF1?");
    key(UP);
    click(1);
    see("Which hard disk?");
    press(P_DOWN);
    key(RETURN);
    expected = RUN_AGAIN;
}

// -- A gamepad that sends nothing until it is touched. The USB library says
// that a gamepad is in from its first report on, so on the badge such a pad
// is not there until then (first_touch_*); the cases after those are for a
// library that names a pad before it has sent anything.

static void first_touch_is_a_direction(void) {
    card_full();
    last_choices();
    see("The last choices:");
    wait(2000);
    now_not("Gamepad");
    pad(P_DOWN);  // its first report: the press itself
    see("> Choose again");
    now("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    pad(0);
    press(P_A);
    see("Which Amiga, and how much memory?");
    press(P_B);
    expected = "launcher";
}
static void first_touch_is_the_answer(void) {
    card_full();
    last_choices();
    see("The last choices:");
    wait(2000);
    pad(P_A);
    expected = RUN_LAST;
}
static void first_touch_on_a_message(void) {
    see("No Kickstart ROM found.");
    wait(2000);
    pad(P_X);
    expected = "launcher";
}

static void silent_pad(void) {
    card_full();
    last_choices();
    pad(P_SILENT);
    see("The last choices:");
    see("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    wait(3000);
    now("> Start");
    pad(P_DOWN);  // its first report: the press itself
    see("> Choose again");
    pad(0);
    press(P_A);
    see("Which Amiga, and how much memory?");
    press(P_A);
    see("Which Kickstart?");
    press(P_A);
    see("Which disk in DF0?");
    press(P_DOWN);
    press(P_A);
    see("Which disk in DF1?");
    press(P_UP);
    press(P_A);
    see("Which hard disk?");
    press(P_DOWN);
    press(P_A);
    expected = RUN_AGAIN;
}
// (plugged in while a question waits, silent, and its first report is the answer)
static void silent_pad_plugged_later(void) {
    card_full();
    last_choices();
    see("The last choices:");
    wait(1000);
    pad(P_SILENT);
    see("Gamepad");
    wait(200);
    now("> Start");  // (its empty report is not a stick pushed up)
    wait(1000);
    now("> Start");
    press(P_A);
    expected = RUN_LAST;
}

// -- What is down when a screen opens is no answer

static void held_button_answers_once(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    see("> Choose again");
    pad(P_A);  // and it stays down
    see("Which Amiga, and how much memory?");
    wait(3000);
    now("Which Amiga, and how much memory?");
    pad(0);
    wait(200);
    now("Which Amiga, and how much memory?");
    press(P_A);
    see("Which Kickstart?");
    press(P_B);
    expected = "launcher";
}
static void button_down_at_the_start(void) {
    card_full();
    last_choices();
    pad(P_A);  // held since before the app started
    see("The last choices:");
    wait(2000);
    now("The last choices:");
    pad(0);
    press(P_A);
    expected = RUN_LAST;
}
// (a stick that hangs: it moves nothing, and the buttons still answer)
static void direction_down_at_the_start(void) {
    card_full();
    last_choices();
    pad(P_STICK_DOWN);
    see("The last choices:");
    wait(3000);
    now("> Start");
    pad(P_STICK_DOWN | P_A);
    expected = RUN_LAST;
}
// (Select with Start is the menu's pair: no answer here; Home neither)
static void select_with_start(void) {
    card_full();
    last_choices();
    pad(0);
    see("The last choices:");
    press(P_SELECT | P_START);
    press(P_HOME);
    press(P_X);
    press(P_LEFT);
    wait(500);
    now("The last choices:");
    now("> Start");
    press(P_START);
    expected = RUN_LAST;
}

// -- A direction that is held comes again, and stops at the end of the list

static void held_direction(void) {
    card_full();
    last_choices();
    pad(0);
    press(P_DOWN);
    press(P_A);
    see("Which Amiga, and how much memory?");
    now("> A500: 512 KB chip + 512 KB slow");
    pad(P_DOWN);
    see("> A500: 1 MB chip (ECS Agnus)");
    wait(300);
    now("> A500: 1 MB chip (ECS Agnus)");  // not yet: 350 ms
    wait(100);
    now("> A500: 1 MB chip + 512 KB slow (ECS");  // (the list cuts a name at 40 letters)
    wait(90);
    now("> A500: 512 KB chip + 512 KB slow + 2 MB f");
    wait(3000);
    now("> CDTV: 1 MB chip (68000, CD)");  // the last one: it stops there
    pad(0);
    wait(500);
    now("> CDTV: 1 MB chip (68000, CD)");
    press(P_DOWN);  // a new press goes round
    see("> A500: 512 KB chip + 512 KB slow");
    pad(P_STICK_UP);  // and up, held: round once, then to the top and no further
    see("> CDTV: 1 MB chip (68000, CD)");
    wait(3000);
    now("> A500: 512 KB chip + 512 KB slow");
    pad(0);
    press(P_B);
    expected = "launcher";
}

// -- The messages: any key, any button

static void no_card_by_key(void) {
    card_in = false;
    see("No SD card found.");
    now("Press a key or a gamepad button to return to the launcher");
    scancode();
    expected = "launcher";
}
static void no_card_by_pad(void) {
    card_in = false;
    pad(0);
    see("No SD card found.");
    wait(1000);
    press(P_X);
    expected = "launcher";
}
static void no_card_by_pad_held(void) {
    card_in = false;
    pad(P_A);  // down since before: not an answer
    see("No SD card found.");
    wait(2000);
    now("No SD card found.");
    pad(0);
    press(P_A);
    expected = "launcher";
}
static void no_kickstart_by_pad(void) {
    file("alpha.adf", "");
    pad(0);
    see("No Kickstart ROM found.");
    press(P_START);
    expected = "launcher";
}
static void no_kickstart_by_mouse(void) {
    file("alpha.adf", "");
    see("No Kickstart ROM found.");
    wait(100);
    click(2);
    expected = "launcher";
}
static void no_kickstart_by_silent_pad(void) {
    see("No Kickstart ROM found.");
    wait(1000);
    pad(P_SILENT);  // plugged in here: that is no button
    wait(1000);
    now("No Kickstart ROM found.");
    pad(P_B);
    expected = "launcher";
}

// -- A card with one Kickstart and nothing else, and no choices yet: one question

static void first_run_by_pad(void) {
    file("kick13.rom", "500");
    pad(0);
    see("Which Amiga, and how much memory?");
    now("Gamepad: D-pad or stick, A or Start to go on, B to leave");
    now_not("The last choices:");
    press(P_DOWN);
    see("> A500: 1 MB chip (ECS Agnus)");
    press(P_A);
    see("Starting...");
    expected = "run: A500: 1 MB chip (ECS Agnus), kick kick13.rom, DF0 -, DF1 -, hard disk -, CD -";
}
static void first_run_by_keys(void) {
    file("kick13.rom", "500");
    see("Which Amiga, and how much memory?");
    now("Up and down to choose, Enter to go on, Esc to leave");
    key(DOWN);
    key(RETURN);
    expected = "run: A500: 1 MB chip (ECS Agnus), kick kick13.rom, DF0 -, DF1 -, hard disk -, CD -";
}
// (the only Kickstart does not fit the machine: said, and the machine asked again)
static void only_kickstart_does_not_fit(void) {
    file("kick13.rom", "500");
    pad(0);
    see("Which Amiga, and how much memory?");
    press(P_UP);
    see("> CDTV: 1 MB chip (68000, CD)");
    press(P_A);
    see("Choose another machine in a moment");
    see("Which Amiga, and how much memory?");
    now("> CDTV: 1 MB chip (68000, CD)");
    press(P_DOWN);
    see("> A500: 512 KB chip + 512 KB slow");
    press(P_A);
    expected = "run: A500: 512 KB chip + 512 KB slow, kick kick13.rom, DF0 -, DF1 -, hard disk -, CD -";
}

// -- The USB host does not start: the keys answer as before

static void no_usb_host(void) {
    usb_fails = true;
    card_full();
    last_choices();
    pad(P_A);  // (nothing of it reaches the app)
    see("The last choices:");
    now_not("Gamepad");
    wait(1000);
    key(RETURN);
    expected = RUN_LAST;
}

static const struct {
    const char* name;
    void (*make)(void);
} cases[] = {
#define CASE(name) {#name, name}
    CASE(last_by_keys),
    CASE(last_by_pad),
    CASE(last_by_pad_start),
    CASE(last_by_mouse),
    CASE(last_by_space),
    CASE(all_by_keys),
    CASE(all_by_pad),
    CASE(all_by_mouse),
    CASE(all_by_keys_with_pad_in),
    CASE(cd32_by_keys),
    CASE(cd32_by_pad),
    CASE(wrong_kickstart_by_pad),
    CASE(leave_by_esc),
    CASE(leave_by_power),
    CASE(leave_by_pad),
    CASE(leave_at_machine),
    CASE(leave_at_kickstart),
    CASE(leave_at_df0),
    CASE(leave_at_df1),
    CASE(leave_at_hard_disk),
    CASE(leave_by_mouse),
    CASE(plug_in_the_middle),
    CASE(unplug_in_the_middle),
    CASE(all_three_in_one_run),
    CASE(first_touch_is_a_direction),
    CASE(first_touch_is_the_answer),
    CASE(first_touch_on_a_message),
    CASE(silent_pad),
    CASE(silent_pad_plugged_later),
    CASE(held_button_answers_once),
    CASE(button_down_at_the_start),
    CASE(direction_down_at_the_start),
    CASE(select_with_start),
    CASE(held_direction),
    CASE(no_card_by_key),
    CASE(no_card_by_pad),
    CASE(no_card_by_pad_held),
    CASE(no_kickstart_by_pad),
    CASE(no_kickstart_by_mouse),
    CASE(no_kickstart_by_silent_pad),
    CASE(first_run_by_pad),
    CASE(first_run_by_keys),
    CASE(only_kickstart_does_not_fit),
    CASE(no_usb_host),
};

int main(int argc, char** argv) {
    const char* only = NULL;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-v") == 0) {
            starttest_log = 1;
        } else {
            only = argv[i];
        }
    }
    // (starttest.sh runs this in a new, empty folder: each case makes its card there)
    int ran = 0, failed = 0;
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        if (only != NULL && strcmp(only, cases[c].name) != 0) {
            continue;
        }
        ran++;
        fflush(stdout);
        const pid_t child = fork();
        if (child == 0) {
            // A card of its own: ./<case>/card, as PORT_SD_MOUNT "card"
            test_name = cases[c].name;
            if (mkdir(cases[c].name, 0777) != 0 || chdir(cases[c].name) != 0 || mkdir(PORT_SD_MOUNT, 0777) != 0 ||
                mkdir(PORT_DIR, 0777) != 0) {
                fail("cannot make the card's folder");
            }
            if (starttest_log) {
                printf("%s\n", test_name);
            }
            cases[c].make();
            if (expected == NULL) {
                fail("the case does not say how it ends");
            }
            app_main();
            fail("app_main() came back");
        }
        int status = 0;
        waitpid(child, &status, 0);
        if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
            if (!WIFEXITED(status)) {
                printf("FAILED %s: the app stopped by signal %d\n", cases[c].name, WTERMSIG(status));
            }
            failed++;
        }
    }
    if (ran == 0) {
        printf("no such case: %s\n", only);
        return 2;
    }
    if (failed) {
        printf("start: FAILED, %d of %d cases\n", failed, ran);
        return 1;
    }
    printf("start: ok (%d cases: the questions by keys, by gamepad, by mouse, a gamepad that comes and goes)\n", ran);
    return 0;
}
