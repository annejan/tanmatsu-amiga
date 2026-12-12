// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The last choices, kept in a small text file on the SD card
// (/sd/amiga/amiga500.cfg): the Kickstart, the disks in DF0 and DF1
// ("fdwrite=on" or "off": may the Amiga write to .adf disks; off, the
// default), the hard disk ("hd=", and "hdwrite=on" or "off": may the Amiga write to it),
// the CD32's disc ("cd=", a .cue or .iso), the machine (model=500, 1200 or
// 32: the CD32) and memory (chip, slow, fast), port 1 ("port1=mouse", the
// default, or "joystick": the badge's keys), the view, the colours, the draw rate and the volume. One "key=value" a line;
// files by name, without the folder. Unknown keys and bad values are left
// out, so an old or damaged file gives the defaults for what is missing.
// The draw rate is "drawrate=auto" (the default) or 1, 2, 4. A file of
// 0.2.0 has "draw=1", "draw=2" or "draw=4": 2 and 4 are read as they are,
// 1 as auto (that app wrote draw=1 also when nobody chose it). A file
// without "fast=" (0.2.0 and before) has no fast RAM. The colours are
// "colours=monitor" (a PAL monitor's gamma, the default) or "colours=direct".
// Plain C: the host test (hosttest/settingstest.c) checks it.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#define SETTINGS_NAME_LEN 81  // as the file lists (NAME_MAX_LEN in main/main.c)

typedef struct {
    char kick[SETTINGS_NAME_LEN];  // "": none chosen yet
    char df0[SETTINGS_NAME_LEN];   // "": empty
    char df1[SETTINGS_NAME_LEN];
    bool fd_write;                 // the Amiga may write to .adf disks (false, the default)
    char hd[SETTINGS_NAME_LEN];    // the hard disk image ("": none)
    bool hd_write;                 // the Amiga may write to it (true, the default)
    char cd[SETTINGS_NAME_LEN];    // the CD32's disc, a .cue or .iso ("": none)
    int  model;                    // 500, 1200 or 32 (the CD32; no "model=": 500, as before 0.6.0)
    int  chip_kb;                  // 512, 1024 or 2048
    int  slow_kb;                  // 0 or 512
    int  fast_kb;                  // 0, 1024, 2048, 4096 or 8192 (port.c offers 0, 2048, 4096, 8192)
    bool port1_joy;                // port 1: a joystick, the badge's keys (false: the mouse, the default)
    char view[16];                 // a view's name (views.h): "pal"
    bool crt;                      // the colours as a PAL monitor shows them (true, the default)
    int  draw;                     // DRAW_AUTO (0, drawrate.h), 1, 2 or 4
    int  volume;                   // 0 to 100
} settings_t;

void settings_defaults(settings_t* s);

// Reads "key=value" lines over what s holds. Returns how many were used.
int settings_parse(settings_t* s, const char* text);

// The file's text. Returns its length (as snprintf).
int settings_format(const settings_t* s, char* buf, size_t len);

// From and to a file. settings_load() is true when the file gave at least
// one setting; with no file it leaves s as it is.
bool settings_load(settings_t* s, const char* path);
bool settings_save(const settings_t* s, const char* path);
