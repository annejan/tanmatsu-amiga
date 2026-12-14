// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CDTV's own hardware for esp32ami (amiga_config_t.cdtv): the DMAC
// board with its 6525 TPI and the Matsushita CD drive (the image of
// cdimage.h), the extended ROM and the 16 KB bookmark RAM. Plain C: the
// host test links it too.
#pragma once

#include <stdbool.h>

#include "amiga.h"

// The hooks for amiga_config_t.cdtv, with the extended ROM (256 KB, as
// dumped): NULL if the bookmark RAM can't be had
const amiga_cdtv_t* cdtv_hooks(const uint8_t* rom);

// The disc in the drive: a .cue or an .iso (NULL: none); false if it can't
// be read (the drive is then empty). Before amiga_init(), or while the
// emulator's task waits.
bool cdtv_insert(const char* path);

// Another disc (NULL: none) while the CDTV runs, as through the drive's
// door: no disc at once, the new one a second later. False when the image
// cannot be used: the drive is empty then.
bool cdtv_change(const char* path);

// The reader: reads ahead the sectors that the DMA and the music will want
// (a few at a time; the number read). On the badge a task of its own calls
// it, after cdtv_async(true); without that (the PC) the emulator's task
// reads them when it wants them.
int  cdtv_service(void);
void cdtv_async(bool on);

// The front panel's buttons: 0 stop, 1 play/pause, 2 back, 3 forward (4
// rewind and 5 fast forward do nothing here, as in WinUAE); -1 only asks.
// False if the CDTV does not take them now (its software has the panel
// off). Any task: the press is done by the next line, on the emulator's.
bool cdtv_front_panel(int button);

// The bookmark RAM's file: read now, written when it changed (checked every
// few seconds) and by cdtv_nvram_flush() (NULL: kept in memory only)
void cdtv_nvram_file(const char* path);
void cdtv_nvram_flush(void);

// For a debug log: the drive's last command, the sector the next DMA reads,
// the sectors in the disc that did not read, the music's sectors that were
// not read in time (silence) and the lines a DMA waited for the reader
void cdtv_debug(int* last_command, int* data_lsn, unsigned* errors, unsigned* audio_misses, unsigned* dma_waits);
