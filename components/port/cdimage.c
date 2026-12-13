// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A CD image for the CD32 (see cdimage.h). The .cue's FILE lines name the
// files (next to the .cue), its TRACK lines the modes (MODE1/2048, MODE1/2352,
// MODE2/2352, MODE2/2336, AUDIO), PREGAP the silence that is not in the files and INDEX 00/01 where
// each track's pregap and start are in its file. A track's sectors come from
// its file from its first INDEX on, up to the next track's in the same file
// (or the file's end). The sectors are read 16 at a time.

#include "cdimage.h"

#include <stdio.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAX_FILES   CD_MAX_TRACKS
#define CACHE_SECS  16

// A track file is open only while it is read: the badge's SD card has 10
// files open at most, and a CD has up to 99 tracks, each in a file of its
// own. OPEN_MAX stay open, the one read longest ago closes for the next.
#define OPEN_MAX    4

typedef struct {
    char* path;
    char* cdg;                  // its CD+G packs (a .cdg beside it), or NULL
    long  offset;               // the first sector's byte (a .wav's data chunk)
    int   sectors;
    int   bytes;                // a sector's bytes in the file: 2048 or 2352
    bool  big_endian;           // (MOTOROLA: audio with its bytes swapped)
} cd_file_t;

typedef struct {
    int  file;
    int  bytes, skip;           // a sector's bytes in the file, before its user data
    bool audio;
    bool mode2;                 // (its sectors go to the Amiga whole: cd_read_mode2())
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

static void cdg_forget(void);

static struct {
    FILE*    f;
    int      file;              // of s_files
    bool     cdg;               // its .cdg
    unsigned used;
} s_open[OPEN_MAX];
static unsigned s_open_clock;
static int      s_errno;

int cd_errno(void) {
    return s_errno;
}

static void handles_close(void) {
    for (int i = 0; i < OPEN_MAX; i++) {
        if (s_open[i].f) {
            fclose(s_open[i].f);
        }
    }
    memset(s_open, 0, sizeof(s_open));
}

// File `file` (or its .cdg) open, or NULL
static FILE* handle(int file, bool cdg) {
    int at = 0;
    for (int i = 0; i < OPEN_MAX; i++) {
        if (s_open[i].f && s_open[i].file == file && s_open[i].cdg == cdg) {
            s_open[i].used = ++s_open_clock;
            return s_open[i].f;
        }
        if (!s_open[i].f || (s_open[at].f && s_open[i].used < s_open[at].used)) {
            at = i;
        }
    }
    const char* path = cdg ? s_files[file].cdg : s_files[file].path;
    FILE*       f    = path ? fopen(path, "rb") : NULL;
    if (!f) {
        s_errno = path ? errno : s_errno;
        return NULL;
    }
    if (s_open[at].f) {
        fclose(s_open[at].f);
    }
    s_open[at].f    = f;
    s_open[at].file = file;
    s_open[at].cdg  = cdg;
    s_open[at].used = ++s_open_clock;
    return f;
}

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
    handles_close();
    for (int i = 0; i < MAX_FILES; i++) {
        free(s_files[i].path);
        free(s_files[i].cdg);
    }
    memset(s_files, 0, sizeof(s_files));
    cdg_forget();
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

// A .cdg beside an audio file: the same name with .cdg (or .CDG) for its end
static char* find_cdg(const char* path) {
    char        name[512];
    const char* dot = strrchr(path, '.');
    size_t      n   = dot && !strchr(dot, '/') ? (size_t)(dot - path) : strlen(path);
    if (n > sizeof(name) - 5) {
        return NULL;
    }
    for (int i = 0; i < 2; i++) {
        snprintf(name, sizeof(name), "%.*s%s", (int)n, path, i ? ".CDG" : ".cdg");
        FILE* f = fopen(name, "rb");
        if (f) {
            fclose(f);
            return strdup(name);
        }
    }
    return NULL;
}

// A track file's place and size (it is open again when a sector is read)
static bool open_file(cd_file_t* cf, const char* path, const char* type) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        return false;
    }
    long size = 0;
    bool ok   = true;
    if (!strcasecmp(type, "WAVE")) {
        ok = wav_data(f, &cf->offset, &size);
    } else {
        cf->offset     = 0;
        cf->big_endian = !strcasecmp(type, "MOTOROLA");
        ok             = fseek(f, 0, SEEK_END) == 0;
        size           = ok ? ftell(f) : 0;
    }
    fclose(f);
    cf->path = ok ? strdup(path) : NULL;
    if (!cf->path) {
        return false;
    }
    if (strcasecmp(type, "BINARY") != 0 || strlen(path) < 4 || strcasecmp(path + strlen(path) - 4, ".iso") != 0) {
        cf->cdg = find_cdg(path);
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
                // (MODE2: a Video CD's or CD-ROM XA track; its user data comes
                // after the 8 subheader bytes, 2048 of them for a form 1 sector)
                t->bytes  = !strcasecmp(b, "MODE1/2048") ? 2048 : !strcasecmp(b, "MODE2/2336") ? 2336 : 2352;
                t->skip   = !strcasecmp(b, "MODE1/2352") ? 16 : !strcasecmp(b, "MODE2/2352") ? 24 :
                            !strcasecmp(b, "MODE2/2336") ? 8 : 0;
                ok        = t->audio || !strcasecmp(b, "MODE1/2048") || !strcasecmp(b, "MODE1/2352") ||
                            !strcasecmp(b, "MODE2/2352") || !strcasecmp(b, "MODE2/2336");
                t->mode2  = !strncasecmp(b, "MODE2/", 6);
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
        s_tracks[n].mode2 = t->mode2;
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
    s_data_cache.buf  = ok ? malloc(CACHE_SECS * CD_MODE2_BYTES) : NULL;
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

// File sector lsn - base of track n's file through the cache: user_bytes of
// it from byte skip of the sector in the file
static const uint8_t* cached(cd_cache_t* c, int n, int lsn, int user_bytes, int skip) {
    const cd_parsed_t* t   = &s_parsed[n];
    const cd_file_t*   cf  = &s_files[t->file];
    int                sec = lsn - t->base;
    if (c->track != n || sec < c->from || sec >= c->from + c->count) {
        int count = cf->sectors - sec < CACHE_SECS ? cf->sectors - sec : CACHE_SECS;
        c->track  = 0;
        if (count <= 0) {
            return NULL;
        }
        // (a data cache keeps the user bytes only: CACHE_SECS x 2048, or a
        // MODE2 track's sectors after their headers)
        int   per = user_bytes;
        FILE* f   = handle(t->file, false);
        if (!f) {
            return NULL;
        }
        for (int i = 0; i < count; i++) {
            long at = cf->offset + (long)(sec + i) * cf->bytes + skip;
            if ((i == 0 || per != cf->bytes) && fseek(f, at, SEEK_SET) != 0) {
                return NULL;
            }
            if (per == cf->bytes) {
                // whole sectors in a row: the rest in one read
                if (fread(c->buf, (size_t)cf->bytes, (size_t)count, f) != (size_t)count) {
                    return NULL;
                }
                break;
            }
            if (fread(c->buf + i * per, 1, (size_t)per, f) != (size_t)per) {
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
    // (a MODE2 track's cache holds its sectors from their subheaders on:
    // the same sectors for cd_read_mode2())
    const cd_parsed_t* t = &s_parsed[n];
    const uint8_t*     p = t->mode2 ? cached(&s_data_cache, n, lsn, CD_MODE2_BYTES, t->skip - 8)
                                    : cached(&s_data_cache, n, lsn, CD_DATA_BYTES, t->skip);
    if (!p) {
        return false;
    }
    memcpy(dst, p + (t->mode2 ? 8 : 0), CD_DATA_BYTES);
    return true;
}

bool cd_read_mode2(int lsn, uint8_t* dst) {
    int n = region_of(lsn);
    if (!n || !s_parsed[n].mode2) {
        return false;
    }
    const uint8_t* p = cached(&s_data_cache, n, lsn, CD_MODE2_BYTES, s_parsed[n].skip - 8);
    if (!p) {
        return false;
    }
    memcpy(dst, p, CD_MODE2_BYTES);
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
    const uint8_t* p = cached(&s_audio_cache, n, lsn, CD_AUDIO_BYTES, s_parsed[n].skip);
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

// ---- CD+G (R-W subcode) from a .cdg beside an audio file ----
//
// A .cdg holds the packs as a player sees them: 24 six-bit symbols, 4 for
// each sector, without parity. On a disc each pack has its parity (Reed-
// Solomon over GF(64), x^6 + x + 1: Q in symbols 2-3 over symbols 0-1, P in
// 20-23 over 0-19) and its symbols are interleaved: the pairs 1/18, 2/5 and
// 3/23 swap places, and the symbol in place n is delayed by n % 8 packs.
// The CD32's ROM undoes this itself, as with a real disc (WinUAE gives it
// a disc's raw subcode the same way).

#define CDG_PACK        24
#define CDG_DELAY       7       // the longest delay, in packs
#define CDG_CACHE_PACKS 512     // 128 sectors' packs

static struct {
    uint8_t buf[(CDG_CACHE_PACKS + CDG_DELAY) * CDG_PACK];
    int     file, from, count;  // the file's packs [from, from + count), with parity
} s_cdg = {.file = -1};

static void cdg_forget(void) {
    s_cdg.file = -1;
}

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    while (b) {
        if (b & 1) {
            r ^= a;
        }
        b >>= 1;
        a = (uint8_t)(a << 1);
        if (a & 0x40) {
            a ^= 0x43;
        }
    }
    return r;
}

// The k parity symbols of c[0 .. n-k-1] (highest power first) into c[n-k ..]:
// c(x) is then a multiple of (x - a^0) ... (x - a^(k-1)), a = x
static void rs_parity(uint8_t* c, int n, int k) {
    uint8_t g[5] = {1};             // the generator, highest power first
    uint8_t root = 1;
    for (int j = 0; j < k; j++) {   // g *= (x + a^j)
        for (int i = j + 1; i > 0; i--) {
            g[i] ^= gf_mul(g[i - 1], root);
        }
        root = gf_mul(root, 2);
    }
    uint8_t rem[4] = {0};
    for (int i = 0; i < n - k; i++) {
        uint8_t fb = (c[i] & 0x3F) ^ rem[0];
        for (int t = 0; t < k - 1; t++) {
            rem[t] = rem[t + 1] ^ gf_mul(fb, g[t + 1]);
        }
        rem[k - 1] = gf_mul(fb, g[k]);
    }
    memcpy(c + n - k, rem, (size_t)k);
}

static void cdg_parity(uint8_t* p) {
    for (int i = 0; i < CDG_PACK; i++) {
        p[i] &= 0x3F;
    }
    rs_parity(p, 4, 2);
    rs_parity(p, CDG_PACK, 4);
}

// Pack `pack` of file f's .cdg with its parity (zeros outside the file)
static const uint8_t* cdg_pack(int f, int pack) {
    static const uint8_t none[CDG_PACK];
    if (pack < 0) {
        return none;
    }
    if (s_cdg.file != f || pack < s_cdg.from || pack >= s_cdg.from + s_cdg.count) {
        s_cdg.file  = -1;
        s_cdg.from  = pack;
        s_cdg.count = 0;
        FILE* packs = handle(f, true);
        if (packs && fseek(packs, (long)pack * CDG_PACK, SEEK_SET) == 0) {
            s_cdg.count = (int)(fread(s_cdg.buf, CDG_PACK, CDG_CACHE_PACKS + CDG_DELAY, packs));
        }
        for (int i = 0; i < s_cdg.count; i++) {
            cdg_parity(s_cdg.buf + i * CDG_PACK);
        }
        s_cdg.file = f;
        if (pack >= s_cdg.from + s_cdg.count) {
            return none;            // (past the file's end)
        }
    }
    return s_cdg.buf + (pack - s_cdg.from) * CDG_PACK;
}

static int cdg_swap(int n) {
    switch (n) {
    case 1: return 18;
    case 18: return 1;
    case 2: return 5;
    case 5: return 2;
    case 3: return 23;
    case 23: return 3;
    default: return n;
    }
}

bool cd_has_cdg(void) {
    for (int i = 0; i < s_nfiles; i++) {
        if (s_files[i].cdg) {
            return true;
        }
    }
    return false;
}

bool cd_read_subcode(int lsn, uint8_t* dst) {
    memset(dst, 0, CD_SUB_BYTES);
    int n = lsn >= 0 && lsn < s_leadout ? region_of(lsn) : 0;
    if (!n || !s_parsed[n].audio || !s_files[s_parsed[n].file].cdg) {
        return false;
    }
    const int f   = s_parsed[n].file;
    const int sec = lsn - s_parsed[n].base;     // the file's sector: its packs 4 sec ..
    // The oldest of the eleven packs first: one cache fill then covers them all
    cdg_pack(f, sec * 4 - CDG_DELAY > 0 ? sec * 4 - CDG_DELAY : 0);
    for (int k = 0; k < 4; k++) {
        const int raw = sec * 4 + k;
        for (int pos = 0; pos < CDG_PACK; pos++) {
            dst[k * CDG_PACK + pos] = cdg_pack(f, raw - pos % 8)[cdg_swap(pos)];
        }
    }
    return true;
}
