// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// components/port/cdimage.c on the PC: a .cue with a data track (.iso) and
// two audio tracks (.wav), one with PREGAP (not in its file), one with
// INDEX 00 (in it), the layout as the Pinball Fantasies CD32 disc has it;
// a single .bin with MODE1/2352 and a MOTOROLA audio track; a bare .iso.
// cdimagetest <folder for the files>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cdimage.h"

static int checks, failed;
#define CHECK(c, what)                          \
    do {                                        \
        checks++;                               \
        if (!(c)) {                             \
            failed++;                           \
            printf("FAILED: %s\n", what);       \
        }                                       \
    } while (0)

static void put32(FILE* f, unsigned v) {
    for (int i = 0; i < 4; i++) fputc((v >> (8 * i)) & 0xFF, f);
}

// A .wav of n sectors; sample k of sector s: (s * 16 + k) & 0x7FFF, both channels
static void wav(const char* path, int sectors, int extra_chunk) {
    FILE*    f     = fopen(path, "wb");
    unsigned bytes = (unsigned)sectors * CD_AUDIO_BYTES;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes + (extra_chunk ? 12 : 0));
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put32(f, 1 | (2 << 16));
    put32(f, 44100);
    put32(f, 44100 * 4);
    put32(f, 4 | (16 << 16));
    if (extra_chunk) {
        fwrite("LIST", 1, 4, f);
        put32(f, 3);                // (odd: a pad byte follows)
        fwrite("abcd", 1, 4, f);
    }
    fwrite("data", 1, 4, f);
    put32(f, bytes);
    for (int s = 0; s < sectors; s++) {
        for (int k = 0; k < 588; k++) {
            unsigned v = (unsigned)(s * 16 + k) & 0x7FFF;
            put32(f, v | v << 16);
        }
    }
    fclose(f);
}

static void iso(const char* path, int sectors) {
    FILE* f = fopen(path, "wb");
    for (int s = 0; s < sectors; s++) {
        unsigned char b[CD_DATA_BYTES];
        memset(b, s & 0xFF, sizeof(b));
        b[0] = (unsigned char)(s >> 8);
        fwrite(b, 1, sizeof(b), f);
    }
    fclose(f);
}

static unsigned sample0(const unsigned char* p) {
    return p[0] | p[1] << 8;
}

int main(int argc, char** argv) {
    const char* dir = argc > 1 ? argv[1] : ".";
    char        path[512];
    unsigned char b[CD_AUDIO_BYTES];

    // the CD32 disc's layout: data 0-99, PREGAP 2 s, track 2 (300 sectors),
    // track 3 with 150 sectors of INDEX 00 in its file
    snprintf(path, sizeof(path), "%s/t1.iso", dir);
    iso(path, 100);
    snprintf(path, sizeof(path), "%s/t2.wav", dir);
    wav(path, 300, 0);
    snprintf(path, sizeof(path), "%s/t3.wav", dir);
    wav(path, 400, 1);
    snprintf(path, sizeof(path), "%s/disc.cue", dir);
    FILE* f = fopen(path, "w");
    fprintf(f, "CATALOG 0000000000000\r\nFILE \"t1.iso\" BINARY\r\n  TRACK 01 MODE1/2048\r\n    INDEX 01 00:00:00\r\n"
               "FILE \"t2.wav\" WAVE\r\n  TRACK 02 AUDIO\r\n    PREGAP 00:02:00\r\n    INDEX 01 00:00:00\r\n"
               "FILE \"t3.wav\" WAVE\r\n  TRACK 03 AUDIO\r\n    INDEX 00 00:00:00\r\n    INDEX 01 00:02:00\r\n");
    fclose(f);
    CHECK(cd_open(path), "the .cue opens");
    CHECK(cd_tracks() == 3, "three tracks");
    CHECK(cd_track(1)->start == 0 && !cd_track(1)->audio, "track 1: data at 0");
    CHECK(cd_track(2)->start == 250 && cd_track(2)->audio, "track 2 after the data and the PREGAP: 250");
    CHECK(cd_track(3)->start == 250 + 300 + 150, "track 3 at its INDEX 01: 700");
    CHECK(cd_leadout() == 250 + 300 + 400, "the lead-out at 950");
    CHECK(cd_read_data(42, b) && b[0] == 0 && b[1] == 42, "data sector 42");
    CHECK(!cd_read_data(100, b) && !cd_read_data(300, b), "no data in the pregap or an audio track");
    CHECK(cd_read_audio(120, b) && sample0(b) == 0 && sample0(b + 2000) == 0, "the PREGAP: silence");
    CHECK(cd_read_audio(250 + 7, b) && sample0(b) == 7 * 16 && sample0(b + 4) == 7 * 16 + 1, "track 2's sector 7");
    CHECK(cd_read_audio(560, b) && sample0(b) == 10 * 16, "track 3's INDEX 00 from its file (sector 10)");
    CHECK(cd_track_of(560) == 2 && cd_track_of(700) == 3 && cd_track_of(5) == 1, "the tracks of LSNs");
    CHECK(cd_read_audio(949, b) && !cd_read_audio(950, b), "up to the lead-out");
    for (int s = 0; s < 300; s += 37) {
        CHECK(cd_read_audio(250 + s, b) && sample0(b) == (unsigned)(s * 16) % 0x8000, "track 2 sectors in order");
    }
    cd_close();
    CHECK(!cd_is_open() && cd_tracks() == 0, "closed");

    // one .bin: MODE1/2352 (10 sectors) and a MOTOROLA audio track... as a BINARY file:
    // the data's 16 header bytes skipped
    snprintf(path, sizeof(path), "%s/one.bin", dir);
    f = fopen(path, "wb");
    for (int s = 0; s < 30; s++) {
        unsigned char r[CD_AUDIO_BYTES];
        memset(r, 0xEE, sizeof(r));
        if (s < 10) {
            memset(r + 16, s, CD_DATA_BYTES);
        } else {
            for (int k = 0; k < CD_AUDIO_BYTES; k += 2) {
                r[k] = 0x12;  // little-endian 0x3412
                r[k + 1] = 0x34;
            }
        }
        fwrite(r, 1, sizeof(r), f);
    }
    fclose(f);
    snprintf(path, sizeof(path), "%s/one.cue", dir);
    f = fopen(path, "w");
    fprintf(f, "FILE \"one.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
               "  TRACK 02 AUDIO\n    INDEX 00 00:00:10\n    INDEX 01 00:00:12\n");
    fclose(f);
    CHECK(cd_open(path) && cd_tracks() == 2, "one .bin with two tracks");
    CHECK(cd_track(2)->start == 12 && cd_leadout() == 30, "track 2 at 12, the lead-out at 30");
    CHECK(cd_read_data(9, b) && b[0] == 9 && b[2047] == 9, "MODE1/2352: the user data");
    CHECK(!cd_read_data(10, b), "track 1 ends where track 2's INDEX 00 is");
    CHECK(cd_read_audio(20, b) && sample0(b) == 0x3412, "BINARY audio: little-endian");
    cd_close();

    snprintf(path, sizeof(path), "%s/t1.iso", dir);
    CHECK(cd_open(path) && cd_tracks() == 1 && cd_leadout() == 100 && cd_read_data(99, b) && b[1] == 99,
          "a bare .iso: one data track");
    cd_close();
    snprintf(path, sizeof(path), "%s/missing.cue", dir);
    CHECK(!cd_open(path), "a .cue that isn't there");

    printf("cdimagetest: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
