// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See startask.h.

#include "startask.h"

#include <string.h>

// The pace of a held direction: the menu's (tpk_menu.c)
#define REPEAT_DELAY_MS      350
#define REPEAT_STEP_MS       90
#define REPEAT_FAST_AFTER_MS 1200
#define REPEAT_FAST_STEP_MS  35

#define PAD_UP     0x01u
#define PAD_DOWN   0x02u
#define PAD_CHOOSE 0x04u
#define PAD_BACK   0x08u
#define PAD_OTHER  0x10u

// The gamepad as it is now. One that has sent no report yet holds nothing.
static uint32_t pad_bits(const tpk_menu_usb_t* usb) {
    if (!usb->pad || !usb->report.valid) {
        return 0;
    }
    const gamepad_report_t* pad  = &usb->report;
    uint32_t                bits = 0;
    if (pad->buttons.up || pad->ly < 64) bits |= PAD_UP;
    if (pad->buttons.down || pad->ly > 192) bits |= PAD_DOWN;
    if (pad->buttons.a) bits |= PAD_CHOOSE;  // the bottom button
    if (pad->buttons.b) bits |= PAD_BACK;    // the right one
    // Start chooses too. With Select it is the menu's own pair of buttons,
    // which has no meaning here: no answer.
    if (pad->buttons.start && !pad->buttons.select) bits |= PAD_CHOOSE;
    // Anything else that is down, for a screen that waits for any button
    gamepad_report_t rest = *pad;
    rest.buttons.up = rest.buttons.down = 0;
    rest.buttons.a = rest.buttons.b = 0;
    if (!pad->buttons.select) rest.buttons.start = 0;
    if (rest.buttons.val != 0 || pad->lx < 64 || pad->lx > 192) bits |= PAD_OTHER;
    return bits;
}

void startask_open(startask_t* s) {
    const bool pad = s->pad;
    memset(s, 0, sizeof(*s));
    s->pad = pad;
}

startask_act_t startask_look(startask_t* s, const tpk_menu_usb_t* usb, uint32_t now_ms) {
    const uint32_t bits = pad_bits(usb);
    s->pad              = usb->pad;
    s->repeated         = false;
    if (!s->looked) {
        // The first look of a screen: what is down now is not a press, and
        // what the mouse did before is not for this screen
        s->looked = true;
        s->down   = bits;
        s->stale  = bits;
        return STARTASK_NONE;
    }
    s->stale  &= bits;
    s->fresh  |= bits & ~s->down;
    s->clicks |= usb->pressed;
    s->wheel  += usb->wheel;
    s->down    = bits;

    if (s->clicks != 0) {
        // (an answer ends the screen: a second button in the same look is dropped)
        const bool left = (s->clicks & 1) != 0;
        s->clicks       = 0;
        return left ? STARTASK_CHOOSE : STARTASK_BACK;
    }
    if (s->wheel != 0) {
        const bool up  = s->wheel > 0;
        s->wheel      += up ? -1 : 1;
        return up ? STARTASK_UP : STARTASK_DOWN;
    }
    if (s->fresh != 0) {
        static const struct {
            uint32_t       bit;
            startask_act_t act;
        } order[] = {{PAD_BACK, STARTASK_BACK},
                     {PAD_CHOOSE, STARTASK_CHOOSE},
                     {PAD_UP, STARTASK_UP},
                     {PAD_DOWN, STARTASK_DOWN},
                     {PAD_OTHER, STARTASK_OTHER}};
        for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
            if (s->fresh & order[i].bit) {
                s->fresh &= ~order[i].bit;
                return order[i].act;
            }
        }
        s->fresh = 0;
    }

    // A direction that is held comes again. The next time is counted from
    // the time this one was due; one that comes more than a step late is not
    // made up for, so however slow the drawing is, letting go leaves nothing
    // to come. A direction that was down when the screen opened does not
    // come again until it was let go: a stick that hangs moves nothing.
    const uint32_t held = s->down & ~s->stale & (PAD_UP | PAD_DOWN);
    if (held == 0 || held != s->repeat_bits) {
        s->repeat_bits  = held;
        s->repeat_since = now_ms;
        s->repeat_at    = now_ms + REPEAT_DELAY_MS;
    } else if ((int32_t)(now_ms - s->repeat_at) >= 0) {
        const uint32_t step  = now_ms - s->repeat_since >= REPEAT_FAST_AFTER_MS ? REPEAT_FAST_STEP_MS : REPEAT_STEP_MS;
        s->repeat_at        += step;
        if ((int32_t)(now_ms - s->repeat_at) >= 0) {
            s->repeat_at = now_ms + step;
        }
        s->repeated = true;
        return (held & PAD_UP) ? STARTASK_UP : STARTASK_DOWN;
    }
    return STARTASK_NONE;
}
