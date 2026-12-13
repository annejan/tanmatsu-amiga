// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See menu.h.

#include "menu.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "drawrate.h"
#include "pax_fonts.h"
#include "pax_gfx.h"
#include "pax_text.h"

const int menu_new_hd_mb[MENU_NEW_HDS] = {40, 100, 500};

// ---- What the keys do ----

static int page_rows(const menu_t* m) {
    switch (m->page) {
        case MENU_PAGE_MAIN: return MENU_ITEM_COUNT;
        case MENU_PAGE_DISKS: return 1 + m->disk_count;  // "Eject", then the disks
        case MENU_PAGE_KICKS: return m->kick_count;
        case MENU_PAGE_MEMORY: return m->memory_count;
        case MENU_PAGE_HDS: return 1 + m->hd_count + MENU_NEW_HDS;  // "(none)", the disks, the new ones
        case MENU_PAGE_STATES: return 2 * MENU_SLOTS;  // save in slot 1-3, load from slot 1-3
        case MENU_PAGE_CDS: return 1 + m->cd_count;  // "(none)", then the CDs
        default: return 0;
    }
}

static void to_page(menu_t* m, menu_page_t page, int sel) {
    m->page = page;
    m->sel  = sel;
    m->top  = 0;
    const int rows = page_rows(m);
    if (m->sel >= rows) {
        m->sel = rows > 0 ? rows - 1 : 0;
    }
    if (m->sel < 0) {
        m->sel = 0;
    }
    if (m->sel >= MENU_ROWS) {
        m->top = m->sel - MENU_ROWS / 2;
        if (m->top > rows - MENU_ROWS) {
            m->top = rows - MENU_ROWS;
        }
    }
}

static void move(menu_t* m, int by) {
    const int rows = page_rows(m);
    if (rows <= 0) {
        return;
    }
    m->sel = (m->sel + by + rows) % rows;
    if (m->sel < m->top) {
        m->top = m->sel;
    } else if (m->sel >= m->top + MENU_ROWS) {
        m->top = m->sel - MENU_ROWS + 1;
    }
}

void menu_open(menu_t* m) {
    m->note[0] = '\0';
    to_page(m, MENU_PAGE_MAIN, MENU_ITEM_BACK);
}

void menu_note(menu_t* m, const char* format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(m->note, sizeof(m->note), format, args);
    va_end(args);
}

static menu_action_t act(menu_do_t what) {
    menu_action_t a = {.what = what, .drive = 0, .index = -1, .kick = -1, .memory = -1, .new_mb = 0};
    return a;
}

// Left (-1) or right (+1) on one of the settings of the main page
static menu_action_t change(menu_t* m, int dir) {
    switch ((menu_item_t)m->sel) {
        case MENU_ITEM_VIEW:
            if (m->view_count <= 0) {
                break;
            }
            m->view = (m->view + dir + m->view_count) % m->view_count;
            return act(MENU_DO_VIEW);
        case MENU_ITEM_COLOURS:
            m->crt = !m->crt;
            return act(MENU_DO_COLOURS);
        case MENU_ITEM_DRAW: {
            // auto, 1, 2, 4 and round
            static const int order[4] = {DRAW_AUTO, 1, 2, 4};
            int              i        = 0;
            while (i < 3 && order[i] != m->draw) {
                i++;
            }
            m->draw = order[(i + (dir > 0 ? 1 : 3)) % 4];
            return act(MENU_DO_DRAW);
        }
        case MENU_ITEM_VOLUME: {
            int v = m->volume + dir * 5;
            v     = v < 0 ? 0 : v > 100 ? 100 : v;
            if (v == m->volume) {
                break;
            }
            m->volume = v;
            return act(MENU_DO_VOLUME);
        }
        case MENU_ITEM_FIGURES:
            m->figures = !m->figures;
            return act(MENU_DO_FIGURES);
        case MENU_ITEM_HD_WRITE:
            m->hd_write = !m->hd_write;
            return act(MENU_DO_HD_WRITE);
        case MENU_ITEM_FD_WRITE:
            m->fd_write = !m->fd_write;
            return act(MENU_DO_FD_WRITE);
        case MENU_ITEM_PORT1:
            m->port1_joy = !m->port1_joy;
            return act(MENU_DO_PORT1);
        default:
            break;
    }
    return act(MENU_DO_NOTHING);
}

static menu_action_t key_main(menu_t* m, menu_key_t key) {
    switch (key) {
        case MENU_KEY_LEFT: return change(m, -1);
        case MENU_KEY_RIGHT: return change(m, +1);
        case MENU_KEY_ESC: return act(MENU_DO_CLOSE);
        case MENU_KEY_ENTER: break;
        default: return act(MENU_DO_NOTHING);
    }
    m->note[0] = '\0';
    switch ((menu_item_t)m->sel) {
        case MENU_ITEM_BACK: return act(MENU_DO_CLOSE);
        case MENU_ITEM_DF0:
        case MENU_ITEM_DF1:
            if (m->cd32 && m->sel == MENU_ITEM_DF0) {
                to_page(m, MENU_PAGE_CDS, m->cd + 1);
                return act(MENU_DO_NOTHING);
            }
            m->drive = m->sel == MENU_ITEM_DF0 ? 0 : 1;
            to_page(m, MENU_PAGE_DISKS, m->df[m->drive] + 1);
            return act(MENU_DO_NOTHING);
        case MENU_ITEM_HD:
            to_page(m, MENU_PAGE_HDS, m->hd + 1);
            return act(MENU_DO_NOTHING);
        case MENU_ITEM_RESET: return act(MENU_DO_RESET);
        case MENU_ITEM_STATE:
            if (m->hd >= 0) {
                // esp32ami refuses them: the hard disk is written in place, a
                // state loaded later would not match what is on it
                menu_note(m, "No save states with a hard disk in.");
                return act(MENU_DO_NOTHING);
            }
            to_page(m, MENU_PAGE_STATES, 0);
            return act(MENU_DO_NOTHING);
        case MENU_ITEM_KICK:
            to_page(m, MENU_PAGE_KICKS, m->kick);
            return act(MENU_DO_NOTHING);
        case MENU_ITEM_MEMORY:
            to_page(m, MENU_PAGE_MEMORY, m->memory);
            return act(MENU_DO_NOTHING);
        case MENU_ITEM_LEAVE: return act(MENU_DO_LEAVE);
        default: return change(m, +1);
    }
}

menu_action_t menu_key(menu_t* m, menu_key_t key) {
    if (key == MENU_KEY_UP || key == MENU_KEY_DOWN) {
        move(m, key == MENU_KEY_UP ? -1 : 1);
        return act(MENU_DO_NOTHING);
    }
    switch (m->page) {
        case MENU_PAGE_MAIN: return key_main(m, key);

        case MENU_PAGE_DISKS: {
            const int drive = m->drive;
            if (key == MENU_KEY_ESC || key == MENU_KEY_LEFT) {
                to_page(m, MENU_PAGE_MAIN, MENU_ITEM_DF0 + drive);
                return act(MENU_DO_NOTHING);
            }
            if (key != MENU_KEY_ENTER) {
                return act(MENU_DO_NOTHING);
            }
            const int row = m->sel;
            to_page(m, MENU_PAGE_MAIN, MENU_ITEM_DF0 + drive);
            menu_action_t a = act(row == 0 ? MENU_DO_EJECT : MENU_DO_INSERT);
            a.drive         = drive;
            a.index         = row - 1;
            if (row == 0 && m->df[drive] < 0) {
                return act(MENU_DO_NOTHING);  // empty already
            }
            return a;
        }

        case MENU_PAGE_CDS: {
            if (key == MENU_KEY_ESC || key == MENU_KEY_LEFT) {
                to_page(m, MENU_PAGE_MAIN, MENU_ITEM_DF0);
                return act(MENU_DO_NOTHING);
            }
            if (key != MENU_KEY_ENTER) {
                return act(MENU_DO_NOTHING);
            }
            const int row = m->sel;
            to_page(m, MENU_PAGE_MAIN, MENU_ITEM_DF0);
            if (row - 1 == m->cd) {
                return act(MENU_DO_NOTHING);  // in the drive already
            }
            menu_action_t a = act(MENU_DO_CD);
            a.index         = row - 1;
            return a;
        }

        case MENU_PAGE_KICKS:
        case MENU_PAGE_MEMORY:
        case MENU_PAGE_HDS: {
            const bool kicks   = m->page == MENU_PAGE_KICKS;
            const bool hds     = m->page == MENU_PAGE_HDS;
            const int  current = kicks ? m->kick : hds ? m->hd + 1 : m->memory;
            const int  item    = kicks ? MENU_ITEM_KICK : hds ? MENU_ITEM_HD : MENU_ITEM_MEMORY;
            if (key == MENU_KEY_ESC || key == MENU_KEY_LEFT) {
                to_page(m, MENU_PAGE_MAIN, item);
                return act(MENU_DO_NOTHING);
            }
            if (key != MENU_KEY_ENTER) {
                return act(MENU_DO_NOTHING);
            }
            if (m->sel == current) {
                to_page(m, MENU_PAGE_MAIN, item);  // no change
                return act(MENU_DO_NOTHING);
            }
            m->confirm_for = m->page;
            m->choice      = m->sel;
            m->page        = MENU_PAGE_CONFIRM;
            return act(MENU_DO_NOTHING);
        }

        case MENU_PAGE_STATES: {
            if (key == MENU_KEY_ESC || key == MENU_KEY_LEFT) {
                to_page(m, MENU_PAGE_MAIN, MENU_ITEM_STATE);
                return act(MENU_DO_NOTHING);
            }
            if (key != MENU_KEY_ENTER) {
                return act(MENU_DO_NOTHING);
            }
            const bool    load = m->sel >= MENU_SLOTS;
            menu_action_t a    = act(load ? MENU_DO_LOAD : MENU_DO_SAVE);
            a.index            = m->sel % MENU_SLOTS;
            if (load && m->slot[a.index][0] == '\0') {
                menu_note(m, "Slot %d is empty.", a.index + 1);
                return act(MENU_DO_NOTHING);
            }
            return a;
        }

        case MENU_PAGE_CONFIRM:
            if (key == MENU_KEY_ESC || key == MENU_KEY_LEFT) {
                to_page(m, m->confirm_for, m->choice);
                return act(MENU_DO_NOTHING);
            }
            if (key == MENU_KEY_ENTER && m->confirm_for == MENU_PAGE_HDS) {
                menu_action_t a = act(MENU_DO_HD);
                if (m->choice > m->hd_count) {
                    a.new_mb = menu_new_hd_mb[m->choice - 1 - m->hd_count];
                } else {
                    a.index = m->choice - 1;
                }
                to_page(m, MENU_PAGE_MAIN, MENU_ITEM_HD);
                return a;
            }
            if (key == MENU_KEY_ENTER) {
                menu_action_t a = act(MENU_DO_RESTART);
                a.kick          = m->confirm_for == MENU_PAGE_KICKS ? m->choice : m->kick;
                a.memory        = m->confirm_for == MENU_PAGE_MEMORY ? m->choice : m->memory;
                to_page(m, MENU_PAGE_MAIN, m->confirm_for == MENU_PAGE_KICKS ? MENU_ITEM_KICK : MENU_ITEM_MEMORY);
                return a;
            }
            return act(MENU_DO_NOTHING);
    }
    return act(MENU_DO_NOTHING);
}

bool menu_power(int64_t now_us, int64_t* last_us, bool menu_open) {
    const bool twice = *last_us != 0 && now_us - *last_us < MENU_POWER_TWICE_US;
    *last_us         = now_us;
    return menu_open || twice;
}

// ---- Drawing ----

// The colours of Workbench 1.3
#define BLUE   0xFF0055AAu
#define WHITE  0xFFFFFFFFu
#define BLACK  0xFF000022u
#define ORANGE 0xFFFF8800u

#define FONT_SIZE 18  // the font's own 9 pixels, doubled
#define CHAR_W    14
#define ROW_H     21
#define LEFT      24
#define VALUE_X   (LEFT + 11 * CHAR_W)
#define TITLE_H   36
#define LIST_Y    (TITLE_H + 4)
#define NOTE_Y    (LIST_Y + MENU_ROWS * ROW_H + 6)
#define FOOT_Y    (MENU_H - 2 * 22 - 6)

// text cut to at most cols characters ("..." at the end when cut)
static void text(pax_buf_t* b, pax_col_t colour, int x, int y, const char* s, int cols) {
    char line[128];
    if (cols > (int)sizeof(line) - 1) {
        cols = (int)sizeof(line) - 1;
    }
    if ((int)strlen(s) > cols) {
        snprintf(line, sizeof(line), "%.*s...", cols > 3 ? cols - 3 : 0, s);
    } else {
        snprintf(line, sizeof(line), "%s", s);
    }
    pax_draw_text(b, colour, pax_font_sky_mono, FONT_SIZE, (float)x, (float)y, line);
}

static const char* name_of(const char* const* names, int count, int i, const char* none) {
    return i >= 0 && i < count && names != NULL ? names[i] : none;
}

static const char* every(int draw) {
    return draw == 4 ? "every 4th frame" : draw == 2 ? "every 2nd frame" : "every frame";
}

static void main_row(const menu_t* m, int item, const char** label, char* value, size_t len) {
    static const char* const labels[MENU_ITEM_COUNT] = {
        "Back to the Amiga", "DF0:", "DF1:", "FD writes", "Hard disk", "HD writes", "Reset the Amiga", "States", "Machine",
        "Kickstart", "Port 1", "View", "Colours", "Draw", "Volume", "Figures", "Leave to the launcher",
    };
    *label   = labels[item];
    value[0] = '\0';
    switch ((menu_item_t)item) {
        case MENU_ITEM_DF0:
        case MENU_ITEM_DF1:
            if (m->cd32 && item == MENU_ITEM_DF0) {
                *label = "CD:";
                snprintf(value, len, "%s", name_of(m->cds, m->cd_count, m->cd, "(none)"));
                break;
            }
            snprintf(value, len, "%s", name_of(m->disks, m->disk_count, m->df[item - MENU_ITEM_DF0], "(empty)"));
            break;
        case MENU_ITEM_HD: snprintf(value, len, "%s", name_of(m->hds, m->hd_count, m->hd, "(none)")); break;
        case MENU_ITEM_HD_WRITE:
            snprintf(value, len, "< %s >", m->hd_write ? "on: saves go to the .hdf" : "off: write protected");
            break;
        case MENU_ITEM_FD_WRITE:
            snprintf(value, len, "< %s >", m->fd_write ? "on: saves go to the .adf" : "off: write protected");
            break;
        case MENU_ITEM_STATE:
            if (m->hd >= 0) {
                snprintf(value, len, "not with a hard disk in");
            } else {
                snprintf(value, len, "save or load (%d slots)", MENU_SLOTS);
            }
            break;
        case MENU_ITEM_KICK: snprintf(value, len, "%s", name_of(m->kicks, m->kick_count, m->kick, "-")); break;
        case MENU_ITEM_MEMORY:
            snprintf(value, len, "%s", name_of(m->memories, m->memory_count, m->memory, "-"));
            break;
        case MENU_ITEM_PORT1: snprintf(value, len, "< %s >", m->port1_joy ? "joystick: the keys" : "mouse"); break;
        case MENU_ITEM_VIEW: snprintf(value, len, "< %s >", name_of(m->views, m->view_count, m->view, "-")); break;
        case MENU_ITEM_COLOURS: snprintf(value, len, "< %s >", m->crt ? "monitor" : "direct"); break;
        case MENU_ITEM_DRAW:
            if (m->draw == DRAW_AUTO) {
                snprintf(value, len, "< auto, now %s >", every(m->draw_now));
            } else {
                snprintf(value, len, "< %s >", every(m->draw));
            }
            break;
        case MENU_ITEM_VOLUME: snprintf(value, len, "< %d %% >", m->volume); break;
        case MENU_ITEM_FIGURES: snprintf(value, len, "< %s >", m->figures ? "on" : "off"); break;
        default: break;
    }
}

// What the selected item of the main page does
static const char* help(const menu_t* m, int item) {
    switch ((menu_item_t)item) {
        case MENU_ITEM_BACK: return "The Amiga goes on where it stopped.";
        case MENU_ITEM_DF0:
            return m->cd32 ? "Enter: another CD, or none, as through the lid." : "Enter: another disk, or eject. logo+N: next.";
        case MENU_ITEM_DF1: return "Enter: another disk, or eject.";
        case MENU_ITEM_FD_WRITE: return "On: disk images are written. Keep a copy!";
        case MENU_ITEM_HD: return "Written at once: keep a copy of the .hdf!";
        case MENU_ITEM_HD_WRITE: return "Off: the Amiga cannot change the .hdf.";
        case MENU_ITEM_RESET: return "Enter: start the Amiga again. Or logo+R.";
        case MENU_ITEM_STATE:
            return m->hd >= 0 ? "The .hdf changes as it runs: no states."
                              : "The whole Amiga to the SD card, and back.";
        case MENU_ITEM_KICK: return "Enter: another one. The Amiga restarts.";
        case MENU_ITEM_MEMORY: return "Enter: A500, A1200 or CD32. Restarts.";
        case MENU_ITEM_PORT1: return "Joystick: arrows and space. Gamepad: port 2.";
        case MENU_ITEM_VIEW: return "How the picture fills the screen (logo+V).";
        case MENU_ITEM_COLOURS: return "Monitor: darker middle steps, as a PAL CRT.";
        case MENU_ITEM_DRAW: return "Auto: fewer pictures when slow (logo+D).";
        case MENU_ITEM_VOLUME: return "The speaker. The volume keys work too.";
        case MENU_ITEM_FIGURES: return "Speed figures over the picture (logo+F).";
        case MENU_ITEM_LEAVE: return "Back to the launcher.";
        default: return "";
    }
}

void menu_draw(const menu_t* m, uint16_t* pic) {
    pax_buf_t b;
    if (!pax_buf_init(&b, pic, MENU_W, MENU_H, PAX_BUF_16_565RGB)) {
        return;
    }
    pax_background(&b, BLUE);
    pax_simple_rect(&b, WHITE, 0, 0, MENU_W, TITLE_H);
    char title[80];
    switch (m->page) {
        case MENU_PAGE_DISKS: snprintf(title, sizeof(title), "Amiga - disk in DF%d:", m->drive); break;
        case MENU_PAGE_KICKS: snprintf(title, sizeof(title), "Amiga - Kickstart"); break;
        case MENU_PAGE_MEMORY: snprintf(title, sizeof(title), "Amiga - machine and memory"); break;
        case MENU_PAGE_HDS: snprintf(title, sizeof(title), "Amiga - hard disk"); break;
        case MENU_PAGE_CONFIRM: snprintf(title, sizeof(title), "Amiga - restart?"); break;
        case MENU_PAGE_STATES: snprintf(title, sizeof(title), "Amiga - save states"); break;
        case MENU_PAGE_CDS: snprintf(title, sizeof(title), "Amiga - CD in the drive"); break;
        default: snprintf(title, sizeof(title), "Amiga - the Amiga waits"); break;
    }
    text(&b, BLUE, LEFT, 9, title, 48);

    const int value_cols = (MENU_W - VALUE_X - LEFT) / CHAR_W;
    const int list_cols  = (MENU_W - 2 * LEFT) / CHAR_W - 2;
    const int rows       = page_rows(m);
    for (int i = m->top; m->page != MENU_PAGE_CONFIRM && i < rows && i < m->top + MENU_ROWS; i++) {
        const int       y   = LIST_Y + (i - m->top) * ROW_H;
        const bool      sel = i == m->sel;
        const pax_col_t fg  = sel ? BLACK : WHITE;
        if (sel) {
            pax_simple_rect(&b, ORANGE, LEFT - 8, (float)(y + FONT_SIZE - ROW_H), MENU_W - 2 * (LEFT - 8), ROW_H);
        }
        if (m->page == MENU_PAGE_MAIN) {
            const char* label;
            char        value[96];
            main_row(m, i, &label, value, sizeof(value));
            text(&b, fg, LEFT, y, label, value[0] ? 10 : list_cols + 2);
            text(&b, fg, VALUE_X, y, value, value_cols);
            continue;
        }
        if (m->page == MENU_PAGE_STATES) {
            const int slot = i % MENU_SLOTS;
            char      label[32];
            snprintf(label, sizeof(label), "%s state %d", i < MENU_SLOTS ? "Save" : "Load", slot + 1);
            text(&b, fg, LEFT, y, label, 12);
            text(&b, fg, VALUE_X + 2 * CHAR_W, y, m->slot[slot][0] ? m->slot[slot] : "(empty)", value_cols - 2);
            continue;
        }
        const char* name = "";
        bool        now  = false;
        char        made[48];
        if (m->page == MENU_PAGE_HDS) {
            if (i == 0) {
                name = "(none)";
            } else if (i <= m->hd_count) {
                name = m->hds[i - 1];
            } else {
                snprintf(made, sizeof(made), "New blank hard disk of %d MB", menu_new_hd_mb[i - 1 - m->hd_count]);
                name = made;
            }
            now = i == m->hd + 1;
        } else if (m->page == MENU_PAGE_DISKS) {
            name = i == 0 ? "Eject (no disk)" : m->disks[i - 1];
            now  = i == m->df[m->drive] + 1;
        } else if (m->page == MENU_PAGE_CDS) {
            name = i == 0 ? "(none)" : m->cds[i - 1];
            now  = i == m->cd + 1;
        } else if (m->page == MENU_PAGE_KICKS) {
            name = m->kicks[i];
            now  = i == m->kick;
        } else {
            name = m->memories[i];
            now  = i == m->memory;
        }
        text(&b, fg, LEFT, y, now ? "*" : " ", 1);
        text(&b, fg, LEFT + 2 * CHAR_W, y, name, list_cols);
    }
    if (m->page != MENU_PAGE_CONFIRM && rows > MENU_ROWS) {
        char more[32];
        snprintf(more, sizeof(more), "%d of %d", m->sel + 1, rows);
        text(&b, WHITE, MENU_W - LEFT - (int)strlen(more) * CHAR_W, NOTE_Y, more, 12);
    }

    if (m->page == MENU_PAGE_CONFIRM && m->confirm_for == MENU_PAGE_HDS) {
        const bool new_hd = m->choice > m->hd_count;
        char       name[64];
        if (new_hd) {
            snprintf(name, sizeof(name), "a new blank disk of %d MB", menu_new_hd_mb[m->choice - 1 - m->hd_count]);
        } else {
            snprintf(name, sizeof(name), "%s", m->choice == 0 ? "no hard disk" : m->hds[m->choice - 1]);
        }
        text(&b, WHITE, LEFT, LIST_Y, "Start the Amiga with", list_cols + 2);
        text(&b, ORANGE, LEFT + 2 * CHAR_W, LIST_Y + ROW_H, name, list_cols);
        text(&b, WHITE, LEFT, LIST_Y + 3 * ROW_H, "The Amiga restarts: what it was doing", list_cols + 2);
        text(&b, WHITE, LEFT, LIST_Y + 4 * ROW_H, "is lost. The disks stay in the drives.", list_cols + 2);
        if (m->choice > 0) {
            text(&b, ORANGE, LEFT, LIST_Y + 6 * ROW_H, "The Amiga writes to a hard disk image at", list_cols + 2);
            text(&b, ORANGE, LEFT, LIST_Y + 7 * ROW_H, "once, as to a real disk: keep a copy of", list_cols + 2);
            text(&b, ORANGE, LEFT, LIST_Y + 8 * ROW_H, "it. No save states while it is in.", list_cols + 2);
        }
        if (new_hd) {
            text(&b, WHITE, LEFT, LIST_Y + 10 * ROW_H, "In Workbench, format the new disk (DH0:)", list_cols + 2);
            text(&b, WHITE, LEFT, LIST_Y + 11 * ROW_H, "before you use it.", list_cols + 2);
        }
    } else if (m->page == MENU_PAGE_CONFIRM) {
        const bool  kicks = m->confirm_for == MENU_PAGE_KICKS;
        const char* name  = kicks ? name_of(m->kicks, m->kick_count, m->choice, "-")
                                  : name_of(m->memories, m->memory_count, m->choice, "-");
        text(&b, WHITE, LEFT, LIST_Y, kicks ? "Start the Amiga with this Kickstart:" : "Start the Amiga as:",
             list_cols + 2);
        text(&b, ORANGE, LEFT + 2 * CHAR_W, LIST_Y + ROW_H, name, list_cols);
        text(&b, WHITE, LEFT, LIST_Y + 3 * ROW_H, "The Amiga restarts: what it was doing", list_cols + 2);
        text(&b, WHITE, LEFT, LIST_Y + 4 * ROW_H, "is lost. The disks stay in the drives.", list_cols + 2);
    }

    // The note, or what the selected item does
    const char* hd_line = m->sel == 0              ? "No hard disk."
                          : m->sel <= m->hd_count ? "Written at once: keep a copy of it."
                                                  : "A blank disk: format it in Workbench.";
    const char* line = m->note[0]                     ? m->note
                       : m->page == MENU_PAGE_MAIN   ? help(m, m->sel)
                       : m->page == MENU_PAGE_HDS    ? hd_line
                       : m->page == MENU_PAGE_STATES ? (m->sel < MENU_SLOTS ? "Saves the Amiga as it is now (over it)."
                                                                            : "The Amiga as saved, its disks back in.")
                       : m->page == MENU_PAGE_CDS    ? "A CD32 that booted from its CD restarts."
                                                     : "";
    text(&b, m->note[0] ? ORANGE : WHITE, LEFT, NOTE_Y, line, rows > MENU_ROWS ? 36 : 48);

    // The keys of this page
    const char* foot[2];
    switch (m->page) {
        case MENU_PAGE_MAIN:
            foot[0] = "Up, Down: choose   Left, Right: change";
            foot[1] = "Enter: OK   Esc: back   Power: leave";
            break;
        case MENU_PAGE_CONFIRM:
            foot[0] = "Enter: restart   Esc, Left: back";
            foot[1] = "Power: leave";
            break;
        case MENU_PAGE_STATES:
            foot[0] = "Up, Down: choose   Save: for the disk in DF0:";
            foot[1] = "Enter: OK   Esc, Left: back   Power: leave";
            break;
        default:
            foot[0] = "Up, Down: choose   *: in use now";
            foot[1] = "Enter: OK   Esc, Left: back   Power: leave";
            break;
    }
    pax_simple_rect(&b, WHITE, 0, FOOT_Y - 6, MENU_W, MENU_H - FOOT_Y + 6);
    text(&b, BLUE, LEFT, FOOT_Y, foot[0], 48);
    text(&b, BLUE, LEFT, FOOT_Y + 22, foot[1], 48);
    pax_buf_destroy(&b);
}
