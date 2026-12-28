// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Amiga's rows in the common menu of the emulators (the port kit's
// tpk_menu): what the pages are and what the keys do in them. Nothing in
// here touches the hardware or the Amiga: what the Amiga must do goes
// through the functions of amenu_host_t, which port.c carries out while the
// emulation stands still. The test on the PC (hosttest/amenutest.c) plays
// every page by the keys, by a gamepad and by a mouse.
//
//   Back to the game
//   Disk      <the disk in DF0:>   Left, Right: the next one; Enter: a list
//             (the CD32 and the CDTV: "CD", with the CD images)
//   Save      <slot and date>      Left, Right: another of the four slots
//   Load      <slot and date>      (both are left out with a hard disk in)
//   Options   Volume, Picture, Port 1, Second drive, Hard disk, Kickstart,
//             Machine, Disk writes, Hard disk writes, Colours, Draw rate,
//             Speed figures, Keys, Restart
//   Other game  a disk from the list into DF0:, and the Amiga starts again
//   Leave     to the launcher
//
// The power button opens the menu and closes it from every page.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "amenu_mark.h"
#include "tpk_menu.h"

// The Amiga's own touch in the common look, for tpk_menu_config_t: the
// orange of Workbench 1.3, a little quieter, and a 3.5 inch disk
// (amenu_mark.h). This is the one line to change: 0 is the common blue with
// no mark.
#define AMENU_TOUCH 1

#if AMENU_TOUCH
#define AMENU_ACCENT 0xE8913C
#define AMENU_MARK   amenu_mark
#else
#define AMENU_ACCENT 0
#define AMENU_MARK   NULL
#endif

#define AMENU_SLOTS   4  // save states, for each disk in DF0:
#define AMENU_NEW_HDS 3  // the sizes of a new hard disk
extern const int amenu_new_hd_mb[AMENU_NEW_HDS];  // 40, 100 and 500 MB

typedef enum {
    AMENU_BACK,   // to the Amiga
    AMENU_LEAVE,  // to the launcher
} amenu_did_t;

// A value that the menu changed in the host's record
typedef enum {
    AMENU_SET_VOLUME,
    AMENU_SET_VIEW,
    AMENU_SET_PORT1,
    AMENU_SET_FD_WRITE,
    AMENU_SET_HD_WRITE,
    AMENU_SET_COLOURS,
    AMENU_SET_DRAW,
    AMENU_SET_FIGURES,
} amenu_set_t;

// The functions that do the Amiga's work return NULL when it is done, or a
// line that says why not; the line must stay until the next call. After
// each of them the record below is as the Amiga is.
typedef struct {
    // The choices: names as the pages show them
    const char* const* disks;
    int                disk_count;
    const char* const* hds;
    int                hd_count;
    const char* const* kicks;
    int                kick_count;
    const char* const* memories;  // the machines, each with its memory
    int                memory_count;
    const char* const* views;
    int                view_count;
    const char* const* cds;
    int                cd_count;

    // How the Amiga is set up now
    int  df[2];      // index into disks, -1: empty
    bool fd_write;   // the Amiga may write to disk images
    int  hd;         // index into hds, -1: none
    bool hd_write;   // the Amiga may write to the hard disk
    int  kick;       // index into kicks
    int  memory;     // index into memories
    bool port1_joy;  // port 1: a joystick, by the badge's keys (false: the mouse)
    int  view;       // index into views
    int  draw;       // 0: auto, or every 1st, 2nd or 4th frame
    int  draw_now;   // what auto uses now: 1, 2 or 4
    int  volume;     // 0 to 100
    bool crt;        // the colours as a PAL monitor shows them (false: direct)
    bool figures;    // speed figures over the picture
    bool cd_machine; // the CD32 or the CDTV: a CD in the place of the disks
    int  cd;         // index into cds, -1: none
    int  slot;       // 0 to AMENU_SLOTS - 1: the slot on the Save and Load rows

    // What a slot holds, as the row shows it ("27 Dec 14:32"). False: empty.
    bool (*slot_text)(int slot, char* text, size_t size);
    const char* (*save)(int slot);
    const char* (*load)(int slot);
    // A disk into a drive without a restart; index -1: none
    const char* (*disk)(int drive, int index);
    const char* (*cd_in)(int index);
    // The Amiga again: with this Kickstart and machine; with this hard disk
    // (-1: none) or a new one of new_mb (0: the one of the index); as it is
    // (a reset); with this disk in DF0: (Other game)
    const char* (*restart)(int kick, int memory);
    const char* (*hard_disk)(int index, int new_mb);
    const char* (*reset)(void);
    const char* (*other)(int disk);
    // One of the values above was changed. A line: it could not be, and the
    // record has the old value again.
    const char* (*set)(amenu_set_t what);

    // What the Amiga's picture says when the menu has closed ("": nothing)
    char toast[64];
} amenu_host_t;

// The menu, until the player goes back to the Amiga or leaves
amenu_did_t amenu_run(amenu_host_t* host);

// A volume key while the menu shows: for tpk_menu_config_t.volume
void amenu_volume_key(int step);

// The page that F1 shows: for tpk_menu_config_t.keys
void amenu_keys(const tpk_key_row_t** keys, int* count);
