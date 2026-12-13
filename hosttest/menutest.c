// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/menu.c: the keys on each page, the actions that
// come back, the power button, and draws each page (menutest <folder>:
// <folder>/menu-<page>.ppm, 720 x 480, as the panel shows it).

#include <stdio.h>
#include <string.h>

#include "drawrate.h"
#include "menu.h"

static int failed, checks;

#define CHECK(cond, what)                                   \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failed++;                                       \
            printf("FAIL: %s (line %d)\n", what, __LINE__); \
        }                                                   \
    } while (0)

static const char* const disks[] = {"Workbench1.3.adf", "Extras1.3.adf", "state-of-the-art.adf",
                                    "a-disk-image-with-a-name-much-longer-than-the-screen-is-wide.adf"};
static const char* const kicks[]    = {"kick.rom", "kick13.rom"};
// (port.c's port_memory[] names)
static const char* const memories[] = {"A500: 512 KB chip + 512 KB slow",
                                       "A500: 1 MB chip (ECS Agnus)",
                                       "A500: 1 MB chip + 512 KB slow (ECS Agnus)",
                                       "A500: 512 KB chip + 512 KB slow + 2 MB fast",
                                       "A500: 1 MB chip + 512 KB slow + 4 MB fast",
                                       "A500 Plus: 2 MB chip (A501+)",
                                       "A500 Plus: 2 MB chip + 4 MB fast",
                                       "A1200: 2 MB chip (68EC020, AGA)",
                                       "A1200: 2 MB chip + 4 MB fast",
                                       "A1200: 2 MB chip + 8 MB fast"};
static const char* const views[]    = {"pal", "overscan", "wide", "lace", "plain"};
static const char* const hds[]      = {"Workbench 3.1.hdf", "harddisk-100mb.hdf"};
static const char* const cds[]      = {"Jetstrike.cue", "labamba.cue", "wilhelmus.cue"};

static void setup(menu_t* m) {
    memset(m, 0, sizeof(*m));
    m->disks        = disks;
    m->disk_count   = 4;
    m->kicks        = kicks;
    m->kick_count   = 2;
    m->memories     = memories;
    m->memory_count = (int)(sizeof(memories) / sizeof(memories[0]));
    m->hds          = hds;
    m->hd_count     = 2;
    m->hd           = -1;
    m->hd_write     = true;
    m->views        = views;
    m->view_count   = 5;
    m->df[0]        = 0;
    m->df[1]        = -1;
    m->kick         = 0;
    m->memory       = 0;
    m->view         = 0;
    m->crt          = true;
    m->draw         = 1;
    m->draw_now     = 1;
    m->volume       = 100;
    m->cds          = cds;
    m->cd_count     = 3;
    m->cd           = -1;
    menu_open(m);
}

static menu_action_t keys(menu_t* m, const char* seq) {
    menu_action_t a = {0};
    for (const char* c = seq; *c; c++) {
        menu_key_t k = *c == 'u' ? MENU_KEY_UP : *c == 'd' ? MENU_KEY_DOWN : *c == 'l' ? MENU_KEY_LEFT
                     : *c == 'r' ? MENU_KEY_RIGHT : *c == 'e' ? MENU_KEY_ENTER : MENU_KEY_ESC;
        a = menu_key(m, k);
    }
    return a;
}

static void write_ppm(const char* path, const uint16_t* px) {
    FILE* f = fopen(path, "wb");
    if (f == NULL) {
        printf("FAIL: cannot write %s\n", path);
        failed++;
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", MENU_W, MENU_H);
    for (int i = 0; i < MENU_W * MENU_H; i++) {
        uint16_t c      = px[i];
        uint8_t  rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)(((c >> 5) & 63) * 255 / 63),
                           (uint8_t)((c & 31) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

int main(int argc, char** argv) {
    menu_t        m;
    menu_action_t a;

    setup(&m);
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_BACK, "opens on Back to the Amiga");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_CLOSE, "Enter on Back closes");
    setup(&m);
    CHECK(keys(&m, "x").what == MENU_DO_CLOSE, "Esc on the main page closes");
    setup(&m);
    a = keys(&m, "u");
    CHECK(a.what == MENU_DO_NOTHING && m.sel == MENU_ITEM_LEAVE, "up from the top wraps to Leave");
    CHECK(keys(&m, "e").what == MENU_DO_LEAVE, "Enter on Leave leaves");
    setup(&m);
    a = keys(&m, "dddddde");
    CHECK(a.what == MENU_DO_RESET, "Enter on Reset resets");

    // The hard disk: a list ("(none)", the disks, three new ones), then the question
    setup(&m);
    a = keys(&m, "dddde");
    CHECK(m.page == MENU_PAGE_HDS && m.sel == 0, "Hard disk list on (none), the one in use");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_HD, "the same: no restart");
    a = keys(&m, "ede");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_CONFIRM && m.confirm_for == MENU_PAGE_HDS,
          "another one: the question first");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_HD && a.index == 0 && a.new_mb == 0, "Enter: hard disk 0");
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_HD && m.hd == -1, "back on Hard disk; the port sets hd");
    a = keys(&m, "edddee");
    CHECK(a.what == MENU_DO_HD && a.index == -1 && a.new_mb == 40, "a new blank disk of 40 MB");
    a = keys(&m, "euee");
    CHECK(a.what == MENU_DO_HD && a.new_mb == 500, "up from (none): a new one of 500 MB");
    setup(&m);
    m.hd = 1;
    a = keys(&m, "ddddeuuex");
    CHECK(m.page == MENU_PAGE_HDS && m.sel == 0, "Esc on the question: back to the list");
    a = keys(&m, "ee");
    CHECK(a.what == MENU_DO_HD && a.index == -1 && a.new_mb == 0, "(none): no hard disk");
    setup(&m);
    a = keys(&m, "dddddr");
    CHECK(a.what == MENU_DO_HD_WRITE && !m.hd_write, "HD writes: right turns them off");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_HD_WRITE && m.hd_write, "Enter turns them on again");
    // FD writes: off at first, under DF1
    setup(&m);
    a = keys(&m, "dddr");
    CHECK(a.what == MENU_DO_FD_WRITE && m.fd_write, "FD writes: right turns them on");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_FD_WRITE && !m.fd_write, "Enter turns them off again");
    // Port 1: the mouse at first, under Machine
    setup(&m);
    a = keys(&m, "ddddddddddr");
    CHECK(a.what == MENU_DO_PORT1 && m.port1_joy, "Port 1: right gives the joystick");
    a = keys(&m, "l");
    CHECK(a.what == MENU_DO_PORT1 && !m.port1_joy, "left: the mouse again");
    // No save states with a hard disk in
    setup(&m);
    m.hd = 0;
    a = keys(&m, "ddddddde");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN && m.note[0] != '\0', "States with a hard disk: a note");

    // Save states: save in slots 1-3, then load from them; an empty slot loads nothing
    setup(&m);
    snprintf(m.slot[1], sizeof(m.slot[1]), "saved");
    a = keys(&m, "ddddddde");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_STATES && m.sel == 0, "States opens on Save state 1");
    a = keys(&m, "de");
    CHECK(a.what == MENU_DO_SAVE && a.index == 1, "Save state 2 saves in slot 2");
    CHECK(m.page == MENU_PAGE_STATES, "the page stays open (the port closes the menu)");
    a = keys(&m, "dde");
    CHECK(a.what == MENU_DO_NOTHING && m.note[0] != '\0', "Load state 1: empty, a note");
    a = keys(&m, "de");
    CHECK(a.what == MENU_DO_LOAD && a.index == 1, "Load state 2 loads slot 2");
    a = keys(&m, "dde");
    CHECK(a.what == MENU_DO_SAVE && a.index == 0, "down wraps to Save state 1");
    a = keys(&m, "x");
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_STATE, "Esc: back on States");

    // DF0: the list starts on the disk in the drive; Enter inserts
    setup(&m);
    a = keys(&m, "de");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_DISKS && m.drive == 0, "DF0 opens the disk list");
    CHECK(m.sel == 1, "the list starts on the disk in DF0 (row 1: row 0 is Eject)");
    a = keys(&m, "de");
    CHECK(a.what == MENU_DO_INSERT && a.drive == 0 && a.index == 1, "the next disk goes into DF0");
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_DF0, "back on the main page, on DF0");
    CHECK(m.df[0] == 0, "the menu does not change df[] itself");
    a = keys(&m, "eue");
    CHECK(a.what == MENU_DO_EJECT && a.drive == 0, "row 0 ejects");
    // DF1 is empty: the list starts on Eject, and Eject does nothing
    setup(&m);
    a = keys(&m, "dde");
    CHECK(m.page == MENU_PAGE_DISKS && m.drive == 1 && m.sel == 0, "DF1 empty: starts on Eject");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN, "Eject of an empty drive: nothing");
    a = keys(&m, "edddde");
    CHECK(a.what == MENU_DO_INSERT && a.drive == 1 && a.index == 3, "down to the last disk");
    a = keys(&m, "eddddde");
    CHECK(a.what == MENU_DO_EJECT || a.what == MENU_DO_NOTHING, "wrapped round to Eject");
    setup(&m);
    a = keys(&m, "dex");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_DF0, "Esc leaves the list");

    // Kickstart: a list, then the question; Esc asks nothing
    setup(&m);
    a = keys(&m, "ddddddddde");
    CHECK(m.page == MENU_PAGE_KICKS && m.sel == 0, "Kickstart list on the one in use");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN, "the same Kickstart: no restart");
    a = keys(&m, "ede");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_CONFIRM, "another one: the question first");
    a = keys(&m, "x");
    CHECK(m.page == MENU_PAGE_KICKS && m.sel == 1, "Esc on the question: back to the list");
    a = keys(&m, "e");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_RESTART && a.kick == 1 && a.memory == 0, "Enter on the question restarts");
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_KICK, "back on Kickstart");
    // Machine and memory (before the Kickstart, as at the start)
    setup(&m);
    a = keys(&m, "dddddddde");
    CHECK(m.page == MENU_PAGE_MEMORY, "memory list");
    a = keys(&m, "ddee");
    CHECK(a.what == MENU_DO_RESTART && a.kick == 0 && a.memory == 2, "memory restart keeps the Kickstart");
    setup(&m);
    a = keys(&m, "ddddddddedddee");
    CHECK(a.what == MENU_DO_RESTART && a.kick == 0 && a.memory == 3, "memory restart: fast RAM");

    // The settings: left and right, Enter as right
    setup(&m);
    a = keys(&m, "uuuuuur");
    CHECK(m.sel == MENU_ITEM_VIEW && a.what == MENU_DO_VIEW && m.view == 1, "right: next view");
    a = keys(&m, "ll");
    CHECK(a.what == MENU_DO_VIEW && m.view == 4, "left wraps the views");
    a = keys(&m, "dr");
    CHECK(m.sel == MENU_ITEM_COLOURS && a.what == MENU_DO_COLOURS && !m.crt, "colours: monitor -> direct");
    a = keys(&m, "l");
    CHECK(a.what == MENU_DO_COLOURS && m.crt, "left: colours direct -> monitor");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_COLOURS && !m.crt, "Enter: colours monitor -> direct");
    a = keys(&m, "dr");
    CHECK(a.what == MENU_DO_DRAW && m.draw == 2, "draw 1 -> 2");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_DRAW && m.draw == 4, "Enter: draw 2 -> 4");
    a = keys(&m, "r");
    CHECK(a.what == MENU_DO_DRAW && m.draw == DRAW_AUTO, "draw 4 -> auto");
    a = keys(&m, "r");
    CHECK(m.draw == 1, "draw auto -> 1");
    a = keys(&m, "l");
    CHECK(m.draw == DRAW_AUTO, "left: draw 1 -> auto");
    a = keys(&m, "l");
    CHECK(m.draw == 4, "left: draw auto -> 4");
    a = keys(&m, "dr");
    CHECK(a.what == MENU_DO_NOTHING && m.volume == 100, "volume stays at 100");
    a = keys(&m, "ll");
    CHECK(a.what == MENU_DO_VOLUME && m.volume == 90, "volume down in 5s");
    a = keys(&m, "dr");
    CHECK(a.what == MENU_DO_FIGURES && m.figures, "figures on");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_FIGURES && !m.figures, "Enter: figures off");
    setup(&m);
    CHECK(keys(&m, "r").what == MENU_DO_NOTHING && keys(&m, "l").what == MENU_DO_NOTHING, "left and right on Back: nothing");

    // The power button: the menu, then leave if twice within 1.5 s or in the menu
    int64_t last = 0;
    CHECK(!menu_power(10000000, &last, false), "first press: the menu");
    CHECK(menu_power(11000000, &last, false), "again after 1 s: leave");
    last = 0;
    CHECK(!menu_power(10000000, &last, false), "first press");
    CHECK(!menu_power(12000000, &last, false), "after 2 s: the menu again");
    CHECK(menu_power(30000000, &last, true), "in the menu: leave");

    // The CD32: the DF0: row is its CD
    setup(&m);
    a = keys(&m, "de");
    CHECK(m.page == MENU_PAGE_DISKS, "not a CD32: DF0: opens the disks");
    setup(&m);
    m.cd32 = true;
    m.cd   = 1;
    keys(&m, "de");
    CHECK(m.page == MENU_PAGE_CDS && m.sel == 2, "the CD32: the row opens the CDs, the one in the drive selected");
    a = keys(&m, "e");
    CHECK(a.what == MENU_DO_NOTHING && m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_DF0, "the same CD: nothing");
    a = keys(&m, "ede");
    CHECK(a.what == MENU_DO_CD && a.index == 2 && m.page == MENU_PAGE_MAIN, "another CD: MENU_DO_CD with its index");
    a = keys(&m, "eue");
    CHECK(a.what == MENU_DO_CD && a.index == 0, "the first CD");
    a = keys(&m, "euue");
    CHECK(a.what == MENU_DO_CD && a.index == -1, "(none): MENU_DO_CD with -1");
    m.cd = -1;
    a    = keys(&m, "ee");
    CHECK(a.what == MENU_DO_NOTHING, "(none) with an empty drive: nothing");
    keys(&m, "ex");
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_ITEM_DF0, "Esc: back to the row");
    keys(&m, "de");
    CHECK(m.page == MENU_PAGE_DISKS && m.drive == 1, "the CD32: DF1: is still a floppy drive");

    // A long list scrolls: the selected row stays on the page
    static const char* many[40];
    static char        names[40][16];
    for (int i = 0; i < 40; i++) {
        snprintf(names[i], sizeof(names[i]), "disk%02d.adf", i);
        many[i] = names[i];
    }
    setup(&m);
    m.disks      = many;
    m.disk_count = 40;
    m.df[0]      = 30;
    keys(&m, "de");
    CHECK(m.sel == 31 && m.sel >= m.top && m.sel < m.top + MENU_ROWS, "opens with the disk in DF0 on the page");
    keys(&m, "dddddddddddd");
    CHECK(m.sel >= m.top && m.sel < m.top + MENU_ROWS, "scrolls down");
    keys(&m, "dddddddddddddddddddddddddddddddd");
    CHECK(m.sel >= m.top && m.sel < m.top + MENU_ROWS, "scrolls after wrapping");

    // The pages as pictures
    if (argc > 1) {
        static uint16_t pic[MENU_W * MENU_H];
        char            path[512];
        struct {
            const char* name;
            const char* seq;
        } pages[] = {{"main", ""},       {"df0", "de"},        {"df0-long", "deu"}, {"kick", "dddddddde"},
                     {"confirm", "ddddddddede"}, {"memory", "ddddddddde"}, {"states", "ddddddded"}, {"volume", "uuul"}, {"note", ""},
                     {"draw-auto", "uuuu"}, {"memory-fast", "ddddddddd"}, {"fd-on", "dddr"}, {"port1-joy", "ddddddddddr"},
                     {"hd", "dddde"}, {"hd-new", "ddddeddde"}, {"hd-in", "dddd"}, {"hd-states", "ddddddde"},
                     {"cd32", "d"}, {"cd32-cds", "de"}};
        for (size_t i = 0; i < sizeof(pages) / sizeof(pages[0]); i++) {
            setup(&m);
            if (strcmp(pages[i].name, "df0-long") == 0) {
                m.disks      = many;
                m.disk_count = 40;
                m.df[0]      = 30;
            }
            if (strcmp(pages[i].name, "states") == 0) {
                snprintf(m.slot[0], sizeof(m.slot[0]), "saved 12-08 21:14");
                snprintf(m.slot[2], sizeof(m.slot[2]), "saved 12-07 09:30");
            }
            if (strcmp(pages[i].name, "hd-in") == 0 || strcmp(pages[i].name, "hd-states") == 0) {
                m.hd       = 0;
                m.hd_write = false;
            }
            if (strncmp(pages[i].name, "cd32", 4) == 0) {
                m.cd32 = true;
                m.cd   = 1;
            }
            if (strcmp(pages[i].name, "memory-fast") == 0) {
                m.memory = 3;  // the main page with the longest memory name as its value
            }
            if (strcmp(pages[i].name, "draw-auto") == 0) {
                m.draw     = DRAW_AUTO;
                m.draw_now = 2;
            }
            keys(&m, pages[i].seq);
            if (strcmp(pages[i].name, "note") == 0) {
                m.sel = MENU_ITEM_DF0;
                menu_note(&m, "DF0: cannot use %s", "broken.adf");
            }
            menu_draw(&m, pic);
            snprintf(path, sizeof(path), "%s/menu-%s.ppm", argv[1], pages[i].name);
            write_ppm(path, pic);
        }
    }

    printf("menutest: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
