// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A CD image for the CD32 (see cdimage.h). The .cue's FILE lines name the
// files (next to the .cue), its TRACK lines the modes (MODE1/2048, MODE1/2352,
// AUDIO), PREGAP the silence that is not in the files and INDEX 00/01 where
// each track's pregap and start are in its file. A track's sectors come from
// its file from its first INDEX on, up to the next track's in the same file
// (or the file's end). The sectors are read 16 at a time.

#include "cdimage.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FILES   CD_MAX_TRACKS
#define CACHE_SECS  16

typedef struct {
    FILE* f;
    long  offset;               // the first sector's byte (a .wav's data chunk)
    int   sectors;
    int   bytes;                // a sector's bytes in the file: 2048 or 2352
    bool  big_endian;           // (MOTOROLA: audio with its bytes swapped)
} cd_file_t;

typedef struct {
    int  file;
    int  bytes, skip;           // a sector's bytes in the file, before its user data
    bool audio;
    int  pregap;                // PREGAP: sectors not in the file
    int  index0, index1;        // in the file (index0 -1: none)
    int  base;                  // LSN of the file's sector 0 for this track
    int  first, end;            // the LSNs its file holds for it: [first, end)
} cd_parsed_t;

static cd_file_t   s_files[MAX_FILES];
static int         s_nfiles;
static cd_parsed_t s_parsed[CD_MAX_TRACKS + 1];   // 1 .. s_ntracks
static cd_track_t  s_tracks[CD_MAX_TRACKS + 1];
static int         s_ntracks, s_leadout;

typedef struct {
    uint8_t* buf;
    int      track, from, count;    // file sectors [from, from + count) of the track's file
} cd_cache_t;

static cd_cache_t s_data_cache, s_audio_cache;

bool cd_is_open(void) {
    return s_ntracks > 0;
}

int cd_tracks(void) {
    return s_ntracks;
}

const cd_track_t* cd_track(int n) {
    return n >= 1 && n <= s_ntracks ? &s_tracks[n] : NULL;
}

int cd_leadout(void) {
    return s_leadout;
}

int cd_track_of(int lsn) {
    int t = 0;
    for (int n = 1; n <= s_ntracks; n++) {
        if (s_tracks[n].start <= lsn) {
            t = n;
        }
    }
    return t;
}

void cd_close(void) {
    for (int i = 0; i < s_nfiles; i++) {
        if (s_files[i].f) {
            fclose(s_files[i].f);
        }
    }
    memset(s_files, 0, sizeof(s_files));
    s_nfiles = s_ntracks = s_leadout = 0;
    free(s_data_cache.buf);
    free(s_audio_cache.buf);
    memset(&s_data_cache, 0, sizeof(s_data_cache));
    memset(&s_audio_cache, 0, sizeof(s_audio_cache));
}

static uint32_t le32(const uint8_t* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

// A .wav's sound: 16-bit stereo at 44100 Hz; its data chunk's place and size
static bool wav_data(FILE* f, long* offset, long* size) {
    uint8_t h[12];
    if (fseek(f, 0, SEEK_SET) != 0 || fread(h, 1, 12, f) != 12 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4)) {
        return false;
    }
    bool fmt_ok = false;
    for (;;) {
        uint8_t c[8];
        if (fread(c, 1, 8, f) != 8) {
            return false;
        }
        uint32_t len = le32(c + 4);
        long     at  = ftell(f);
        if (!memcmp(c, "fmt ", 4)) {
            uint8_t fmt[16];
            if (len < 16 || fread(fmt, 1, 16, f) != 16) {
                return false;
            }
            fmt_ok = (fmt[0] | (fmt[1] << 8)) == 1 && (fmt[2] | (fmt[3] << 8)) == 2 && le32(fmt + 4) == 44100 &&
                     (fmt[14] | (fmt[15] << 8)) == 16;
        } else if (!memcmp(c, "data", 4)) {
            *offset = at;
            *size   = (long)len;
            return fmt_ok;
        }
        if (fseek(f, at + (long)len + (len & 1), SEEK_SET) != 0) {
            return false;
        }
    }
}

// mm:ss:ff in sectors (75 a second); -1 if it isn't one
static int msf_sectors(const char* s) {
    int m, sec, fr;
    if (sscanf(s, "%d:%d:%d", &m, &sec, &fr) != 3) {
        return -1;
    }
    return (m * 60 + sec) * 75 + fr;
}

// The next word or "quoted string" of s into out; the rest of s
static const char* word(const char* s, char* out, size_t len) {
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    size_t n = 0;
    if (*s == '"') {
        s++;
        while (*s && *s != '"') {
            if (n + 1 < len) {
                out[n++] = *s;
            }
            s++;
        }
        if (*s == '"') {
            s++;
        }
    } else {
        while (*s && *s != ' ' && *s != '\t' && *s != '\r' && *s != '\n') {
            if (n + 1 < len) {
                out[n++] = *s;
            }
            s++;
        }
    }
    out[n] = 0;
    return s;
}

static bool open_file(cd_file_t* cf, const char* path, const char* type) {
    cf->f = fopen(path, "rb");
    if (!cf->f) {
        return false;
    }
    long size = 0;
    if (!strcasecmp(type, "WAVE")) {
        if (!wav_data(cf->f, &cf->offset, &size)) {
            return false;
        }
    } else {
        cf->offset     = 0;
        cf->big_endian = !strcasecmp(type, "MOTOROLA");
        if (fseek(cf->f, 0, SEEK_END) != 0) {
            return false;
        }
        size = ftell(cf->f);
    }
    cf->sectors = (int)size;  // (bytes: in sectors once a track gives its size)
    return true;
}

static bool parse_cue(const char* cue) {
    FILE* f = fopen(cue, "r");
    if (!f) {
        return false;
    }
    char dir[256];
    snprintf(dir, sizeof(dir), "%s", cue);
    char* slash = strrchr(dir, '/');
    if (slash) {
        slash[1] = 0;
    } else {
        dir[0] = 0;
    }
    char line[512], cmd[32], a[256], b[64];
    int  pregap = 0;
    bool ok     = true;
    while (ok && fgets(line, sizeof(line), f)) {
        const char* p = word(line, cmd, sizeof(cmd));
        if (!strcasecmp(cmd, "FILE")) {
            p = word(p, a, sizeof(a));
            word(p, b, sizeof(b));
            char path[512];
            snprintf(path, sizeof(path), "%s%s", strchr(a, '/') == a ? "" : dir, a);
            ok = s_nfiles < MAX_FILES && open_file(&s_files[s_nfiles], path, b);
            s_nfiles++;
        } else if (!strcasecmp(cmd, "TRACK")) {
            p = word(p, a, sizeof(a));
            word(p, b, sizeof(b));
            ok = s_nfiles > 0 && s_ntracks < CD_MAX_TRACKS && atoi(a) == s_ntracks + 1;
            if (ok) {
                cd_parsed_t* t = &s_parsed[++s_ntracks];
                memset(t, 0, sizeof(*t));
                t->file   = s_nfiles - 1;
                t->index0 = t->index1 = -1;
                t->audio  = !strcasecmp(b, "AUDIO");
                t->bytes  = !strcasecmp(b, "MODE1/2048") ? 2048 : 2352;
                t->skip   = !strcasecmp(b, "MODE1/2352") ? 16 : 0;
                ok        = t->audio || !strcasecmp(b, "MODE1/2048") || !strcasecmp(b, "MODE1/2352");
                pregap    = 0;
            }
        } else if (!strcasecmp(cmd, "PREGAP") && s_ntracks) {
            word(p, a, sizeof(a));
            pregap                       = msf_sectors(a);
            s_parsed[s_ntracks].pregap   = pregap;
            ok                           = pregap >= 0;
        } else if (!strcasecmp(cmd, "INDEX") && s_ntracks) {
            p = word(p, a, sizeof(a));
            word(p, b, sizeof(b));
            int at = msf_sectors(b);
            ok     = at >= 0;
            if (atoi(a) == 0) {
                s_parsed[s_ntracks].index0 = at;
            } else if (atoi(a) == 1) {
                s_parsed[s_ntracks].index1 = at;
            }
        }
    }
    fclose(f);
    for (int n = 1; ok && n <= s_ntracks; n++) {
        ok = s_parsed[n].index1 >= 0;
    }
    return ok && s_ntracks > 0;
}

static bool layout(void) {
    // each file's size in sectors, by its first track's
    for (int i = 0; i < s_nfiles; i++) {
        int bytes = 0;
        for (int n = 1; n <= s_ntracks && !bytes; n++) {
            if (s_parsed[n].file == i) {
                bytes = s_parsed[n].bytes;
            }
        }
        if (!bytes) {
            return false;
        }
        s_files[i].bytes   = bytes;
        s_files[i].sectors = s_files[i].sectors / bytes;
    }
    int before = 0, pregaps = 0;    // the files' sectors before this one; PREGAPs so far
    for (int n = 1; n <= s_ntracks; n++) {
        cd_parsed_t* t = &s_parsed[n];
        if (n > 1 && t->file != s_parsed[n - 1].file) {
            before += s_files[s_parsed[n - 1].file].sectors;
        }
        pregaps += t->pregap;
        t->base  = before + pregaps;
        t->first = t->base + (t->index0 >= 0 ? t->index0 : t->index1);
        t->end   = t->base + s_files[t->file].sectors;
        if (n > 1 && s_parsed[n - 1].file == t->file && s_parsed[n - 1].end > t->first) {
            s_parsed[n - 1].end = t->first;
        }
        s_tracks[n].start = t->base + t->index1;
        s_tracks[n].audio = t->audio;
    }
    s_leadout = s_parsed[s_ntracks].base + s_files[s_parsed[s_ntracks].file].sectors;
    return true;
}

bool cd_open(const char* path) {
    cd_close();
    size_t len = strlen(path);
    bool   ok;
    if (len > 4 && !strcasecmp(path + len - 4, ".iso")) {
        ok = open_file(&s_files[0], path, "BINARY");
        s_nfiles = 1;
        if (ok) {
            s_ntracks = 1;
            memset(&s_parsed[1], 0, sizeof(s_parsed[1]));
            s_parsed[1].bytes  = 2048;
            s_parsed[1].index0 = -1;
        }
    } else {
        ok = parse_cue(path);
    }
    ok = ok && layout();
    s_data_cache.buf  = ok ? malloc(CACHE_SECS * CD_DATA_BYTES) : NULL;
    s_audio_cache.buf = ok ? malloc(CACHE_SECS * CD_AUDIO_BYTES) : NULL;
    if (!ok || !s_data_cache.buf || !s_audio_cache.buf) {
        cd_close();
        return false;
    }
    return true;
}

// The track whose file holds lsn (0: none)
static int region_of(int lsn) {
    for (int n = 1; n <= s_ntracks; n++) {
        if (lsn >= s_parsed[n].first && lsn < s_parsed[n].end) {
            return n;
        }
    }
    return 0;
}

// File sector lsn - base of track n's file through the cache: its bytes in the file
static const uint8_t* cached(cd_cache_t* c, int n, int lsn, int user_bytes) {
    const cd_parsed_t* t   = &s_parsed[n];
    const cd_file_t*   cf  = &s_files[t->file];
    int                sec = lsn - t->base;
    if (c->track != n || sec < c->from || sec >= c->from + c->count) {
        int count = cf->sectors - sec < CACHE_SECS ? cf->sectors - sec : CACHE_SECS;
        c->track  = 0;
        if (count <= 0) {
            return NULL;
        }
        // (a data cache keeps the user bytes only: CACHE_SECS x 2048)
        int per = user_bytes;
        for (int i = 0; i < count; i++) {
            long at = cf->offset + (long)(sec + i) * cf->bytes + t->skip;
            if ((i == 0 || per != cf->bytes) && fseek(cf->f, at, SEEK_SET) != 0) {
                return NULL;
            }
            if (per == cf->bytes) {
                // whole sectors in a row: the rest in one read
                if (fread(c->buf, (size_t)cf->bytes, (size_t)count, cf->f) != (size_t)count) {
                    return NULL;
                }
                break;
            }
            if (fread(c->buf + i * per, 1, (size_t)per, cf->f) != (size_t)per) {
                return NULL;
            }
        }
        c->track = n;
        c->from  = sec;
        c->count = count;
    }
    return c->buf + (sec - c->from) * user_bytes;
}

bool cd_read_data(int lsn, uint8_t* dst) {
    int n = region_of(lsn);
    if (!n || s_parsed[n].audio) {
        return false;
    }
    const uint8_t* p = cached(&s_data_cache, n, lsn, CD_DATA_BYTES);
    if (!p) {
        return false;
    }
    memcpy(dst, p, CD_DATA_BYTES);
    return true;
}

bool cd_read_audio(int lsn, uint8_t* dst) {
    if (lsn < 0 || lsn >= s_leadout) {
        return false;
    }
    int n = region_of(lsn);
    if (!n || !s_parsed[n].audio) {
        memset(dst, 0, CD_AUDIO_BYTES);     // (a pregap, or a data track: silence)
        return true;
    }
    const uint8_t* p = cached(&s_audio_cache, n, lsn, CD_AUDIO_BYTES);
    if (!p) {
        memset(dst, 0, CD_AUDIO_BYTES);
        return true;
    }
    if (s_files[s_parsed[n].file].big_endian) {
        for (int i = 0; i < CD_AUDIO_BYTES; i += 2) {
            dst[i]     = p[i + 1];
            dst[i + 1] = p[i];
        }
    } else {
        memcpy(dst, p, CD_AUDIO_BYTES);
    }
    return true;
}
