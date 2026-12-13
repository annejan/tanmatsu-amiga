// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A CD image for the CD32: a .cue sheet with its files (a data track as
// .iso or .bin, audio tracks as .wav or .bin), or a bare .iso (one data
// track). MODE2 tracks (Video CD, CD-ROM XA) are data tracks: a sector's
// first 2048 user bytes. An audio file may have CD+G graphics beside it: a .cdg file with
// the same name (karaoke), 4 packs of 24 bytes for each of its sectors. Sectors by their logical number (LSN: 0 is the first track's
// start, MSF 00:02:00). Plain C: the host test links it too.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#define CD_MAX_TRACKS   99
#define CD_DATA_BYTES   2048    // a data sector's user bytes
#define CD_AUDIO_BYTES  2352    // an audio sector: 588 stereo 16-bit samples
#define CD_MODE2_BYTES  2336    // a MODE2 sector after its header: 8 subheader bytes, 2328 more
#define CD_SUB_BYTES    96      // a sector's subcode: a byte for each of its 96 symbols

typedef struct {
    int  start;                 // LSN of its INDEX 01
    bool audio;
    bool mode2;                 // a data track of MODE2 sectors
} cd_track_t;

// Open a .cue (or an .iso); false (and nothing open) if it can't be read
bool cd_open(const char* path);
void cd_close(void);
bool cd_is_open(void);

int               cd_tracks(void);         // 0: none
const cd_track_t* cd_track(int n);         // 1 .. cd_tracks()
int               cd_leadout(void);        // LSN after the last track
int               cd_errno(void);          // the last failed open of a track file: its errno (0: none)
int               cd_track_of(int lsn);    // the track lsn is in (1 ..), 0 before the first

// A data sector's 2048 bytes; false outside a data track
bool cd_read_data(int lsn, uint8_t* dst);
// A MODE2 track's sector as on the disc, after its sync and header: 2336
// bytes (a Video CD's picture and sound are in form 2 sectors, 2324 bytes
// after the subheader); false outside a MODE2 track
bool cd_read_mode2(int lsn, uint8_t* dst);
// An audio sector's 2352 bytes, little-endian samples; silence where the
// image has none (a pregap); false outside the disc
bool cd_read_audio(int lsn, uint8_t* dst);
// A sector's R-W subcode as the drive gives it: 96 bytes, the 6 R-W bits of
// a symbol in the low bits of each (P and Q zero), the CD+G packs of the
// track's .cdg with their parity and interleaved as on a disc. False (dst
// zero) where there is no .cdg.
bool cd_read_subcode(int lsn, uint8_t* dst);
// Whether any track has a .cdg
bool cd_has_cdg(void);
