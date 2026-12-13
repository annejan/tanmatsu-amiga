// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The in-game menu: what it shows, what the keys do in it, and how it is
// drawn (PAX, into a picture of its own). The menu changes only its own
// state; what the Amiga must do comes back as an action (menu_key()), which
// port.c carries out while the emulation stands still. Plain C: the host
// test (hosttest/menutest.c) checks it and draws its pages to PNG files.
//
//   Back to the Amiga
//   DF0: <disk>        Enter: a list of the disks, and "Eject"
//   DF1: <disk>
//                      (the CD32: "CD: <disc>" in the place of DF0:, with a
//                      list of the CD images and "(none)": the disc changes
//                      as through the lid)
//   Hard disk: <hdf>   Enter: a list of the .hdf files, "(none)" and new
//                      blank disks; then a question: the Amiga restarts
//   Hard disk writes   Left and Right: on, or off (the disk is write protected)
//   Reset the Amiga
//   States             Enter: save the Amiga in a slot, or load it from one
//   Kickstart: <rom>   Enter: a list, then a question: the Amiga restarts
//   Machine: <memory>  the same (the A500 or the A1200, and its memory)
//   View, Draw, Volume, Figures (on screen): Left and Right (or Enter) change them
//   Leave to the launcher
//
// The power button opens the menu; in the menu, or a second time within
// MENU_POWER_TWICE_US, it leaves to the launcher (menu_power()).

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define MENU_W             720  // the picture the menu draws (the panel shows it 1:1)
#define MENU_H             480
#define MENU_ROWS          17   // list rows on a page
#define MENU_POWER_TWICE_US 1500000
#define MENU_SLOTS         3    // save state slots (for each disk in DF0:)
#define MENU_NEW_HDS       3    // the sizes of a new hard disk (menu_new_hd_mb)

extern const int menu_new_hd_mb[MENU_NEW_HDS];  // 40, 100 and 500 MB

typedef enum {
    MENU_ITEM_BACK,
    MENU_ITEM_DF0,
    MENU_ITEM_DF1,
    MENU_ITEM_FD_WRITE,
    MENU_ITEM_HD,
    MENU_ITEM_HD_WRITE,
    MENU_ITEM_RESET,
    MENU_ITEM_STATE,
    MENU_ITEM_MEMORY,  // the machine and its memory
    MENU_ITEM_KICK,
    MENU_ITEM_PORT1,
    MENU_ITEM_VIEW,
    MENU_ITEM_COLOURS,
    MENU_ITEM_DRAW,
    MENU_ITEM_VOLUME,
    MENU_ITEM_FIGURES,
    MENU_ITEM_LEAVE,
    MENU_ITEM_COUNT
} menu_item_t;

typedef enum {
    MENU_PAGE_MAIN,
    MENU_PAGE_DISKS,    // for drive m->drive: "Eject", then the disks
    MENU_PAGE_KICKS,
    MENU_PAGE_MEMORY,
    MENU_PAGE_HDS,      // "(none)", the hard disks, then a new one of each size
    MENU_PAGE_CONFIRM,  // "the Amiga restarts": Enter or Esc
    MENU_PAGE_STATES,   // "Save state" in slot 1-3, then "Load state" from slot 1-3
    MENU_PAGE_CDS,      // the CD32: "(none)", then the CD images
} menu_page_t;

typedef enum {
    MENU_KEY_UP,
    MENU_KEY_DOWN,
    MENU_KEY_LEFT,
    MENU_KEY_RIGHT,
    MENU_KEY_ENTER,
    MENU_KEY_ESC,
} menu_key_t;

typedef enum {
    MENU_DO_NOTHING,  // (the page may have changed: draw it again)
    MENU_DO_CLOSE,    // back to the Amiga
    MENU_DO_LEAVE,    // to the launcher
    MENU_DO_RESET,
    MENU_DO_INSERT,   // disk `index` into drive `drive`
    MENU_DO_EJECT,    // drive `drive` empty
    MENU_DO_RESTART,  // the Amiga again with Kickstart `kick` and memory `memory`
    MENU_DO_HD,       // the Amiga again with hard disk `index` (-1: none), or a new one of `new_mb`
    MENU_DO_HD_WRITE, // m->hd_write changed
    MENU_DO_FD_WRITE, // m->fd_write changed
    MENU_DO_PORT1,    // m->port1_joy changed
    MENU_DO_VIEW,     // m->view changed
    MENU_DO_COLOURS,  // m->crt changed
    MENU_DO_DRAW,     // m->draw changed
    MENU_DO_VOLUME,   // m->volume changed
    MENU_DO_FIGURES,  // m->figures changed
    MENU_DO_SAVE,     // save the Amiga in slot `index`
    MENU_DO_LOAD,     // load the Amiga from slot `index`
    MENU_DO_CD,       // the CD32: CD `index` into the drive (-1: none)
} menu_do_t;

typedef struct {
    menu_do_t what;
    int       drive, index;  // MENU_DO_INSERT, MENU_DO_EJECT; MENU_DO_SAVE, MENU_DO_LOAD: the slot; MENU_DO_CD
    int       kick, memory;  // MENU_DO_RESTART
    int       new_mb;        // MENU_DO_HD: a new blank disk of this size (0: index)
} menu_action_t;

typedef struct {
    // The choices (the caller's lists; names as shown)
    const char* const* disks;
    int                disk_count;
    const char* const* hds;
    int                hd_count;
    const char* const* kicks;
    int                kick_count;
    const char* const* memories;
    int                memory_count;
    const char* const* views;
    int                view_count;
    const char* const* cds;  // the CD images (the CD32)
    int                cd_count;

    // How the Amiga is set up now. The menu changes view, draw, volume and
    // figures itself; the caller sets df[], kick and memory when the
    // Amiga has done what was asked.
    int  df[2];   // index into disks, -1: empty
    bool fd_write;  // the Amiga may write to .adf disks
    int  hd;      // index into hds, -1: none
    bool hd_write;  // the Amiga may write to the hard disk
    int  kick;    // index into kicks
    int  memory;  // index into memories
    bool port1_joy;  // port 1: a joystick, the badge's keys (false: the mouse)
    int  view;    // index into views
    int  draw;    // DRAW_AUTO (0, drawrate.h), 1, 2 or 4
    int  draw_now;  // what auto uses now: 1, 2 or 4 (with a fixed rate: 1, where auto starts)
    int  volume;  // 0 to 100
    bool crt;     // the colours: as a PAL monitor shows them (true) or direct
    bool figures;
    bool cd32;    // the machine is the CD32: the DF0: row is its CD
    int  cd;      // index into cds, -1: none
    // The save state slots of the disk in DF0: what each holds ("": empty)
    char slot[MENU_SLOTS][32];

    // The menu's own
    menu_page_t page;
    int         sel;          // the selected row of the page
    int         top;          // the first row shown (long lists)
    int         drive;        // MENU_PAGE_DISKS: 0 or 1
    menu_page_t confirm_for;  // MENU_PAGE_CONFIRM: MENU_PAGE_KICKS, MENU_PAGE_MEMORY or MENU_PAGE_HDS
    int         choice;       // MENU_PAGE_CONFIRM: the row chosen on that page
    char        note[64];     // a line for the user ("DF0: cannot use x.adf"), or ""
} menu_t;

// To the main page, "Back to the Amiga" selected, no note
void menu_open(menu_t* m);

// One key. Returns what the Amiga must do.
menu_action_t menu_key(menu_t* m, menu_key_t key);

// Sets the note line (printf style)
void menu_note(menu_t* m, const char* format, ...) __attribute__((format(printf, 2, 3)));

// Draws the page into pic (MENU_W x MENU_H, RGB565)
void menu_draw(const menu_t* m, uint16_t* pic);

// The power button at now_us: true to leave to the launcher (the menu is
// open, or the last press was less than MENU_POWER_TWICE_US ago), false to
// open the menu. *last_us keeps the time of the last press.
bool menu_power(int64_t now_us, int64_t* last_us, bool menu_open);
