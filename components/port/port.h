// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// esp32ami's Amiga 500 on the Tanmatsu: sets the machine up, starts the
// emulation task (core 1, alone), the presenter, the speaker and the USB
// host (core 0), and runs the keys, the menu and the measurement on the
// caller's task (core 0) until the user leaves.

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef PORT_SD_MOUNT  // (the test of the start on the PC, hosttest/starttest.c, has its own card)
#define PORT_SD_MOUNT "/sd"
#endif
#define PORT_DIR      PORT_SD_MOUNT "/amiga"  // Kickstarts, disks, hard disks, CDs
// What the app writes itself. A test build (make TEST=1) stands beside the
// released app and leaves that one's choices and save states as they are.
#ifdef AMIGA_TEST
#define PORT_OWN PORT_SD_MOUNT "/amiga-test"
#else
#define PORT_OWN PORT_DIR
#endif
#define PORT_FIGURES  PORT_OWN "/figures.txt"   // the measured line, every 5 s
#define PORT_SETTINGS PORT_OWN "/amiga500.cfg"  // the last choices (settings.h)
#define PORT_LOG      PORT_OWN "/log.txt"       // the debug build's log
#define PORT_LOG_OLD  PORT_OWN "/log.old.txt"   // the run before's
#ifdef AMIGA_TEST_STATE
// The save state test (make ... TEST=1 STATE=1; port.c) loads from a folder
// that holds nothing but the states to try, one at each start
#define PORT_STATES     PORT_OWN "/state-test"
#define PORT_STATE_TEST PORT_OWN "/state-test.txt"     // what it found
#define PORT_STATE_NEXT PORT_OWN "/state-test.next"    // which state the next start takes, from 0
#define PORT_STATE_SHOT PORT_OWN "/state-test-%d.raw"  // the Amiga's picture after state number %d
#else
#define PORT_STATES   PORT_OWN "/states"        // save states: <disk in DF0>-<slot>.ast
#endif
#define PORT_MAX_FILES 64                       // Kickstarts, disk images
#define PORT_NEW_HDS   8                        // hard disks the menu may make in one run

// The machine and memory choices: the A500 (68000, OCS or ECS), the
// A1200 (68EC020, AGA), the CD32 (an A1200 with Akiko and a CD drive, no
// Gayle) or the CDTV (an A500 with its DMAC and a CD drive), chip RAM, the trapdoor's slow RAM, and fast RAM (a Zorro II
// autoconfig board that Kickstart puts at $200000)
typedef struct {
    const char* name;
    int         model;    // 500, 1200, 32 (the CD32) or PORT_MODEL_CDTV
    uint32_t    chip_kb;  // 512, 1024 (the ECS Agnus) or 2048
    uint32_t    slow_kb;  // 0 or 512
    uint32_t    fast_kb;  // 0, 2048, 4096 or 8192
} port_memory_t;

#define PORT_MEMORY_COUNT 12
#define PORT_MODEL_CDTV   1991                   // (the model number of the CDTV: its year)
#define PORT_CD32_NVRAM   PORT_OWN "/cd32.nvr"   // the CD32's 1 KB NVRAM (high scores, settings)
#define PORT_CDTV_NVRAM   PORT_OWN "/cdtv.nvr"   // the CDTV's 16 KB bookmark RAM

// Whether the model has a CD drive and no floppy disks: the CD32, the CDTV
static inline bool port_model_cd(int model) {
    return model == 32 || model == PORT_MODEL_CDTV;
}
extern const port_memory_t port_memory[PORT_MEMORY_COUNT];

// The choice with this model and these sizes, or -1
int port_memory_find(int model, int chip_kb, int slow_kb, int fast_kb);

// Whether the Kickstart that port_check_kickstart() took last runs on the
// machine of choice `memory`; if not, why (for the screen)
bool port_memory_fits(int memory, char* message, size_t len);

typedef struct {
    const char* const* kicks;  // paths of the Kickstart ROMs on the card
    int                kick_count;
    int                kick;   // the one to start with (port_check_kickstart() said yes)
    const char* const* disks;  // paths of the disk images on the card
    int                disk_count;
    int                df0, df1;  // index into disks, -1: empty
    bool               fd_write;  // the Amiga may write to .adf disks (rofiles_adf_writable())
    bool               port1_joy; // port 1: a joystick, the badge's keys (false: the mouse)
    const char* const* hds;       // paths of the hard disk images (.hdf) on the card
    int                hd_count;
    int                hd;        // index into hds, -1: none
    bool               hd_write;  // the Amiga may write to it (rofiles_hdf_writable())
    const char* const* cds;       // paths of the CD images (.cue or .iso) on the card
    int                cd_count;
    int                cd;        // the CD32's disc: index into cds, -1: none
    int                memory;    // index into port_memory
    int                view;      // view_t (views.h)
    bool               crt;       // the colours as a PAL monitor shows them (amiga_set_crt_colours())
    int                draw;      // 0: auto (drawrate.h), or a picture every frame (1), every 2nd, every 4th
    int                volume;    // 0 to 100
    const char*        build;     // "debug" or "release", for the log
} port_config_t;

// Whether the file is the CD32's extended ROM (512 KB, its code for the CD
// at $E00000): not a Kickstart to choose. The first such file found is the
// one the CD32 takes (port_set_cd32_ext()).
bool port_is_cd32_ext(const char* path);
void port_set_cd32_ext(const char* path);

// Whether the file is the ROM of the CD32's FMV card (256 KB, an expansion
// board's ROM): not a Kickstart to choose either. With one (the first found,
// port_set_cd32_fmv()) the CD32 has the card: Video CDs and MPEG clips play.
bool port_is_cd32_fmv(const char* path);
void port_set_cd32_fmv(const char* path);

// Whether the file is the CDTV's extended ROM (256 KB, its code for the CD
// at $F00000): not a Kickstart to choose. The first such file found is the
// one the CDTV takes (port_set_cdtv_ext()).
bool port_is_cdtv_ext(const char* path);
void port_set_cdtv_ext(const char* path);

// Loads the Kickstart and checks it. False with a message for the user
// when it cannot be used.
bool port_check_kickstart(const char* path, char* message, size_t len);

// Runs the Amiga. Returns only on failure, with a message for the user;
// leaving (the power button twice, the menu) goes back to the launcher.
void port_run(const port_config_t* config, char* message, size_t len);

#ifdef AMIGA_TEST_STATE
#include "settings.h"
// The save state test. A line into PORT_STATE_TEST (the first one of a
// round of starts begins the file again):
void port_state_test_note(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// The choices to start with, from the header of this start's state in
// PORT_STATES; false, and a line in the file, when there is none
bool port_state_test_choices(settings_t* last);
#endif
