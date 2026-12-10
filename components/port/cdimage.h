// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A CD image for the CD32: a .cue sheet with its files (a data track as
// .iso or .bin, audio tracks as .wav or .bin), or a bare .iso (one data
// track). Sectors by their logical number (LSN: 0 is the first track's
// start, MSF 00:02:00). Plain C: the host test links it too.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CD_MAX_TRACKS   99
#define CD_DATA_BYTES   2048    // a data sector's user bytes
#define CD_AUDIO_BYTES  2352    // an audio sector: 588 stereo 16-bit samples

typedef struct {
    int  start;                 // LSN of its INDEX 01
    bool audio;
} cd_track_t;

// Open a .cue (or an .iso); false (and nothing open) if it can't be read
bool cd_open(const char* path);
void cd_close(void);
bool cd_is_open(void);

int               cd_tracks(void);         // 0: none
const cd_track_t* cd_track(int n);         // 1 .. cd_tracks()
int               cd_leadout(void);        // LSN after the last track
int               cd_track_of(int lsn);    // the track lsn is in (1 ..), 0 before the first

// A data sector's 2048 bytes; false outside a data track
bool cd_read_data(int lsn, uint8_t* dst);
// An audio sector's 2352 bytes, little-endian samples; silence where the
// image has none (a pregap); false outside the disc
bool cd_read_audio(int lsn, uint8_t* dst);
