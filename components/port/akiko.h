// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CD32's Akiko for esp32ami (amiga_config_t.akiko): its CD drive (the
// image of cdimage.h), its 1 KB NVRAM and its chunky-to-planar register.
// Plain C: the host test links it too.

#pragma once

#include <stdbool.h>

#include "amiga.h"

// The hooks for amiga_config_t.akiko
const amiga_akiko_t* akiko_hooks(void);

// The disc in the drive: a .cue or an .iso (NULL: none); false if it can't
// be read (the drive is then empty). Before amiga_init(), or while the
// emulator's task waits.
bool akiko_insert(const char* path);

// Another disc (NULL: none) while the CD32 runs, as through the lid: the
// drive tells of no disc at once and of the new one a second later. A CD32
// that booted from its disc restarts itself for that; its CD player goes on
// with the new disc. False when the image cannot be used: the drive is
// empty then. Not while akiko_service() runs on another task.
bool akiko_change(const char* path);

// The CD's reader: reads ahead what the drive will want (a few sectors a
// call); the sectors read. With akiko_async(true) it is up to the host to
// call it often (a task of its own: the SD card's time off the emulator's);
// else each line calls it.
int  akiko_service(void);
void akiko_async(bool on);

// For a debug log: the next data and audio sector the CD32 wants (-1: none)
// and the sectors in the disc that did not read (cd_errno(): why)
void akiko_debug(int* data_want, int* audio_want, unsigned* errors);

// The NVRAM (24C08, 1 KB): its file, read now and written after each change
// (NULL: kept in memory only)
void akiko_nvram_file(const char* path);
