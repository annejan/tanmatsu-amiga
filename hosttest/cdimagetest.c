// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// components/port/cdimage.c on the PC: a .cue with a data track (.iso) and
// two audio tracks (.wav), one with PREGAP (not in its file), one with
// INDEX 00 (in it), the layout as the Pinball Fantasies CD32 disc has it;
// a single .bin with MODE1/2352 and a MOTOROLA audio track; a bare .iso.
// cdimagetest <folder for the files>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>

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

// GF(64), x^6 + x + 1: the syndromes of c[0..n-1] (highest power first) at
// a^0 .. a^(k-1) all zero
static unsigned char gf(unsigned char a, unsigned char b) {
    unsigned char r = 0;
    while (b) {
        if (b & 1) {
            r ^= a;
        }
        b >>= 1;
        a = (unsigned char)(a << 1);
        if (a & 0x40) {
            a ^= 0x43;
        }
    }
    return r;
}

static int rs_sound(const unsigned char* c, int n, int k) {
    unsigned char root = 1;
    for (int j = 0; j < k; j++) {
        unsigned char syn = 0;
        for (int i = 0; i < n; i++) {
            syn = gf(syn, root) ^ c[i];
        }
        if (syn) {
            return 0;
        }
        root = gf(root, 2);
    }
    return 1;
}

// A test .cdg pack: a CD+G instruction with data that tells it apart
static void cdg_test_pack(int i, unsigned char* p) {
    memset(p, 0, 24);
    p[0] = 9;
    p[1] = (unsigned char)(i % 64);
    for (int j = 4; j < 20; j++) {
        p[j] = (unsigned char)((i * 7 + j) % 64);
    }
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
    snprintf(path, sizeof(path), "%s/t2.cdg", dir);
    FILE* g = fopen(path, "wb");
    for (int i = 0; i < 300 * 4; i++) {
        unsigned char p[24];
        cdg_test_pack(i, p);
        fwrite(p, 1, 24, g);
    }
    fclose(g);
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

    // CD+G: t2.cdg's packs, with parity and interleaved; the karaoke rippers'
    // table (cdgtools, from karaoke-dx) takes them apart again
    {
        static const int offsets[24] = {0, 66, 125, 191, 100, 50, 150, 175, 8,  33,  58,  83,
                                        108, 133, 158, 183, 16, 41, 25, 91, 116, 141, 166, 75};
        static unsigned char raw[300 * 96];
        bool                 read = cd_has_cdg();
        for (int s = 0; s < 300; s++) {
            read = read && cd_read_subcode(250 + s, raw + s * 96);
        }
        CHECK(read, "t2.cdg: a subcode for each of track 2's sectors");
        int same = 0, sound = 0, high = 0;
        for (int i = 0; i < (300 - 2) * 4; i++) {
            unsigned char p[24], want[24];
            for (int c = 0; c < 24; c++) {
                p[c] = raw[i * 24 + offsets[c]];
                high |= p[c] & 0xC0;
            }
            cdg_test_pack(i, want);
            same += !memcmp(p, want, 2) && !memcmp(p + 4, want + 4, 16);
            sound += rs_sound(p, 4, 2) && rs_sound(p, 24, 4) && (p[2] | p[3] | p[20] | p[21] | p[22] | p[23]);
        }
        CHECK(same == (300 - 2) * 4, "the packs come back from the interleave");
        CHECK(sound == (300 - 2) * 4, "with Q and P parity that checks out");
        CHECK(!high, "only the R-W bits (P and Q are the drive's)");
        CHECK(!cd_read_subcode(700, b) && b[0] == 0 && b[95] == 0, "track 3 has no .cdg: none, zeros");
        CHECK(!cd_read_subcode(42, b), "a data track has none");
    }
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

    // a MODE1/2352 data track and a MODE2/2352 track in a file of its own (a
    // Video CD's, or the MPEG tracks of a CD32 disc): its user data after
    // the 16 header and the 8 subheader bytes
    snprintf(path, sizeof(path), "%s/m2.bin", dir);
    f = fopen(path, "wb");
    for (int s = 0; s < 20; s++) {
        unsigned char r[CD_AUDIO_BYTES];
        memset(r, 0xEE, sizeof(r));
        memset(r + 24, 0x40 + s, 2324);
        fwrite(r, 1, sizeof(r), f);
    }
    fclose(f);
    snprintf(path, sizeof(path), "%s/m2.cue", dir);
    f = fopen(path, "w");
    fprintf(f, "FILE \"one.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
               "FILE \"m2.bin\" BINARY\n  TRACK 02 MODE2/2352\n    INDEX 01 00:00:00\n");
    fclose(f);
    CHECK(cd_open(path) && cd_tracks() == 2 && !cd_track(2)->audio, "a .cue with a MODE2/2352 track opens");
    CHECK(cd_track(2)->start == 30 && cd_leadout() == 50, "the MODE2 track at 30, the lead-out at 50");
    CHECK(cd_read_data(30 + 7, b) && b[0] == 0x47 && b[2047] == 0x47, "MODE2/2352: the user data after the subheader");
    CHECK(cd_read_data(9, b) && b[0] == 9, "the MODE1 track before it still reads");
    CHECK(cd_track(2)->mode2 && !cd_track(1)->mode2, "the track's mode");
    CHECK(cd_read_mode2(30 + 7, b) && b[0] == 0xEE && b[7] == 0xEE && b[8] == 0x47 && b[8 + 2323] == 0x47 &&
              b[2335] == 0xEE,
          "MODE2/2352: the sector after its header, 2336 bytes");
    CHECK(!cd_read_mode2(9, b), "no MODE2 sector in a MODE1 track");
    CHECK(cd_read_data(30 + 8, b) && b[0] == 0x48, "the next sector's user data after it");
    cd_close();

    snprintf(path, sizeof(path), "%s/t1.iso", dir);
    CHECK(cd_open(path) && cd_tracks() == 1 && cd_leadout() == 100 && cd_read_data(99, b) && b[1] == 99,
          "a bare .iso: one data track");
    cd_close();
    // A CD of 30 tracks, each in a file of its own, where 12 files can be
    // open (the badge's SD card: 10): a track file is open only while it
    // is read
    {
        char cue[4096] = "";
        for (int t = 1; t <= 30; t++) {
            char name[32];
            snprintf(name, sizeof(name), "many%02d.bin", t);
            snprintf(path, sizeof(path), "%s/%s", dir, name);
            f = fopen(path, "wb");
            for (int sec = 0; sec < 4; sec++) {
                unsigned char r[CD_AUDIO_BYTES];
                memset(r, t, sizeof(r));
                r[1] = (unsigned char)sec;
                fwrite(r, 1, sizeof(r), f);
            }
            fclose(f);
            snprintf(cue + strlen(cue), sizeof(cue) - strlen(cue),
                     "FILE \"%s\" BINARY\n  TRACK %02d AUDIO\n    INDEX 01 00:00:00\n", name, t);
        }
        snprintf(path, sizeof(path), "%s/many.cue", dir);
        f = fopen(path, "w");
        fputs(cue, f);
        fclose(f);
        struct rlimit before, few;
        getrlimit(RLIMIT_NOFILE, &before);
        few          = before;
        few.rlim_cur = 12;
        setrlimit(RLIMIT_NOFILE, &few);
        bool ok = cd_open(path) && cd_tracks() == 30 && cd_leadout() == 120;
        for (int pass = 0; pass < 2 && ok; pass++) {
            for (int t = 1; t <= 30 && ok; t++) {
                const int n = pass ? 31 - t : t;
                ok = cd_read_audio((n - 1) * 4 + 3, b) && b[0] == n && b[1] == 3;
            }
        }
        cd_close();
        setrlimit(RLIMIT_NOFILE, &before);
        CHECK(ok, "30 track files with 12 open files allowed: every track reads, twice");
    }

    snprintf(path, sizeof(path), "%s/missing.cue", dir);
    CHECK(!cd_open(path), "a .cue that isn't there");

    printf("cdimagetest: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
