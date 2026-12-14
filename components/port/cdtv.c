// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CDTV's own hardware (see cdtv.h). The DMAC board, 64 KB, from its
// start:
//
//   $00-$3F the autoconfig bytes (they stay there after configuration)
//   $41     ISTR: the interrupt status (E_INT: a DMA ended)
//   $43     CNTR: the control bits (INTEN, TCEN, PREST resets the drive)
//   $80-$87 WTC and ACR: the DMA's length in words and its address
//   $A1     the CD drive: a command byte written, a reply byte read
//   $B0-$BF the 6525 TPI, one register for each 2 bytes: port A the
//           subcode's bytes, port B the volume DAC, port C the drive's
//           signals (STCH status changed, STEN reply byte ready, SCOR a
//           subcode packet starts, SBCP its next byte), with its
//           interrupt latch and mask
//   $E0-$E9 the DMA's start, stop, interrupt clear and flush
//
// The drive answers each command at the next line (STEN), one byte at a
// time. A READ only sets where the data starts: the DMA moves WTC words
// from there, the data at once, its end-of-DMA interrupt after the time a
// single-speed drive takes (208 lines a 2 KB sector). The CD's music plays
// into Paula's sound at 75 sectors a second; while it plays, a subcode
// packet (Q made here, R-W from a .cdg) comes 75 times a second through
// port A.
//
// What the registers and the drive's commands do follows WinUAE's cdtv.cpp
// (Toni Wilen), as described there; the code here is written for esp32ami.

#include "cdtv.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cdimage.h"

// CNTR
#define CNTR_TCEN       0x80
#define CNTR_PREST      0x40
#define CNTR_PDMD       0x20
#define CNTR_INTEN      0x10

// ISTR
#define ISTR_INT_P      0x10
#define ISTR_E_INT      0x20
#define ISTR_FE_FLG     0x01

// the audio status of the SUBQ reply
#define AUDIO_NONE      0x00
#define AUDIO_PLAYING   0x11
#define AUDIO_PAUSED    0x12
#define AUDIO_COMPLETE  0x13
#define AUDIO_ERROR     0x14
#define AUDIO_NO_STATUS 0x15

#define MODEL           "MATSHITA0.96"
#define TICK_LINES      206     // a 75th of a second (PAL: 313 lines * 50 / 75 - 2)
#define SEEK_LINES      7800    // a seek's half a second
#define CHANGE_LINES    15625   // the door: a second without a disc
#define SUB_LINES       2       // between two subcode bytes
#define NVRAM_CHECK     (5 * 15625)
#define READ_ERR_MAX    32

static const uint8_t s_autoconfig[16] = {0xC1, 0x03, 0x40, 0x00, 0x02, 0x02};

static struct {
    // the DMAC
    uint8_t  istr, cntr;
    uint32_t wtc, acr;
    bool     dma, dma_finished;
    uint32_t dma_wait;          // in 1024ths of a line
    // the 6525
    uint8_t tp_a, tp_b, tp_c, tp_ad, tp_bd, tp_cd, tp_imask, tp_cr, tp_air, tp_ilatch, tp_ilatch2;
    int     stch, sten, scor, sbcp;     // 0 idle, 1 new, < 0 seen (on the pins still)
    bool    volstrobe1, volstrobe2;
    uint16_t dac;
    int     volume;             // 0 .. 1023
    // the drive
    uint8_t cmd_in[16];
    int     cnt_in;
    uint8_t out[16];
    int     cnt_out, size_out;
    uint8_t last_out;
    bool    command_done;
    int     last_command;
    int     sector_size;        // 0 until a MODE SET
    int64_t data_at;            // the next DMA's byte in the disc (sector_size a sector)
    bool    playing, paused, motor, media, error, finished, frontpanel, audio_finished;
    bool    activate_stch;
    uint8_t audio_status;
    int     play_start, play_end, play_at, sample;
    int     last_position;      // the lead-out's LSN
    int     seek_wait;
    uint8_t q[12];              // the Q channel of the last poll
    int     hsync, subq_count, sub_counter;
    // the subcode packet that is read out
    uint8_t sub[CD_SUB_BYTES];
    int     sub_offset;         // the next byte (-1: none yet, -2: all read)
    int     sub_active, sub_wait;
} cv;

static uint8_t  s_audio[CD_AUDIO_BYTES];    // the sector playing
static uint8_t  s_audio_sub[CD_SUB_BYTES];  // its subcode (R-W; zeros without a .cdg)
static int      s_audio_lsn = -1;           // which sector s_audio is (-1: silence)
static uint8_t  s_sector[CD_AUDIO_BYTES];   // the sector the DMA reads
static int      s_sector_lsn = -1;
static bool     s_disc;                     // an image is open
static int      s_change_wait;              // lines until the door closes (0: closed)
static bool     s_change_disc;              // a disc waits behind the door
static unsigned s_read_errors;
static unsigned s_audio_misses;            // music sectors not read in time (silence)
static unsigned s_dma_waits;                // lines a DMA waited for the reader

static uint8_t* s_nvram;
static uint8_t* s_nvram_saved;
static char     s_nvram_path[112];
static int      s_nvram_check;

// ---- The sectors read ahead ----
//
// As Akiko's (akiko.c): the reader (cdtv_service(): a task of its own on
// the badge, in step on the PC) keeps the next RING sectors of the data
// being read and of the music playing in slots, slot lsn % RING. The
// emulator's task only copies from them: a DMA waits for a sector that is
// not there yet, and the music plays silence. A slot's lsn is -1 while the
// reader writes it.

#define RING      32
#define DATA_SLOT (CD_DATA_BYTES + CD_MODE2_BYTES)  // cd_read_data()'s, then cd_read_mode2()'s
#define SLOT_DATA_BAD  1                             // (cd_read_data() failed)
#define SLOT_MODE2_BAD 2                             // (cd_read_mode2() failed, or not MODE2)

typedef struct {
    uint8_t*         buf;           // RING sectors of `bytes`
    int              bytes;
    volatile int     lsn[RING];
    volatile uint8_t bad[RING];
    volatile int     want;          // the next sector the emulator wants (-1: none)
} ring_t;

static ring_t s_data_ring  = {.bytes = DATA_SLOT};
static ring_t s_audio_ring = {.bytes = CD_AUDIO_BYTES + CD_SUB_BYTES};  // (its subcode after it)
static bool   s_async;              // cdtv_service() runs on its own
static uint8_t s_slot[DATA_SLOT];   // a data slot, taken

static void ring_reset(ring_t* r) {
    for (int i = 0; i < RING; i++) {
        r->lsn[i] = -1;
    }
    r->want = -1;
}

static bool ring_alloc(ring_t* r) {
    if (!r->buf) {
        r->buf = malloc((size_t)RING * (size_t)r->bytes);
    }
    ring_reset(r);
    return r->buf != NULL;
}

// Sector lsn from the ring into dst (and its bad bits); false if it isn't
// there (yet)
static bool ring_take(ring_t* r, int lsn, uint8_t* dst, uint8_t* bad) {
    if (!r->buf || lsn < 0) {
        return false;
    }
    const int i = lsn % RING;
    if (__atomic_load_n(&r->lsn[i], __ATOMIC_ACQUIRE) != lsn) {
        return false;
    }
    memcpy(dst, r->buf + (size_t)i * (size_t)r->bytes, (size_t)r->bytes);
    *bad = r->bad[i];
    // (the reader may have started on the slot meanwhile)
    return __atomic_load_n(&r->lsn[i], __ATOMIC_ACQUIRE) == lsn;
}

// The reader: up to `most` sectors from want on into their slots. A sector
// that does not read gets its slot with its bad bits (the DMA then has an
// error), and nothing more is read ahead of it.
static int ring_fill(ring_t* r, bool audio, int most) {
    const int want = r->want;
    int       done = 0;
    if (want < 0 || !r->buf) {
        return 0;
    }
    for (int lsn = want; lsn < want + RING && done < most; lsn++) {
        const int i = lsn % RING;
        if (r->lsn[i] == lsn) {
            if (r->bad[i] == (SLOT_DATA_BAD | SLOT_MODE2_BAD)) {
                break;
            }
            continue;
        }
        __atomic_store_n(&r->lsn[i], -1, __ATOMIC_RELEASE);
        uint8_t* p   = r->buf + (size_t)i * (size_t)r->bytes;
        uint8_t  bad = 0;
        if (audio) {
            if (!cd_read_audio(lsn, p)) {
                memset(p, 0, CD_AUDIO_BYTES);
                bad = SLOT_DATA_BAD | SLOT_MODE2_BAD;
            }
            cd_read_subcode(lsn, p + CD_AUDIO_BYTES);   // (zeros without a .cdg)
        } else {
            const int t = cd_track_of(lsn);
            if (!cd_read_data(lsn, p)) {
                bad |= SLOT_DATA_BAD;
            }
            if (!(t && cd_track(t)->mode2 && cd_read_mode2(lsn, p + CD_DATA_BYTES))) {
                bad |= SLOT_MODE2_BAD;
            }
        }
        r->bad[i] = bad;
        __atomic_store_n(&r->lsn[i], lsn, __ATOMIC_RELEASE);
        done++;
        if (bad == (SLOT_DATA_BAD | SLOT_MODE2_BAD) || r->want != want) {
            break;                              // (past the end, or a seek: start again there)
        }
    }
    return done;
}

int cdtv_service(void) {
    // the music first: it plays on its own time
    return ring_fill(&s_audio_ring, true, 4) + ring_fill(&s_data_ring, false, 4);
}

void cdtv_async(bool on) {
    s_async = on;
}

// A slot of `r` for lsn: from the ring; on the PC (the reader in step) read
// now if it is not there
static bool take(ring_t* r, int lsn, uint8_t* dst, uint8_t* bad) {
    r->want = lsn;
    if (ring_take(r, lsn, dst, bad)) {
        return true;
    }
    if (s_async) {
        return false;
    }
    ring_fill(r, r == &s_audio_ring, RING);
    return ring_take(r, lsn, dst, bad);
}

// ---- helpers ----

static int bcd(int v) {
    return v / 10 * 16 + v % 10;
}

static int msf_lsn(uint32_t msf) {
    return (int)(((msf >> 16) & 0xFF) * 60 * 75 + ((msf >> 8) & 0xFF) * 75 + (msf & 0xFF)) - 150;
}

static uint32_t lsn_msf(int lsn) {
    lsn += 150;
    if (lsn < 0) {
        lsn = 0;
    }
    return (uint32_t)(lsn / (60 * 75)) << 16 | (uint32_t)(lsn / 75 % 60) << 8 | (uint32_t)(lsn % 75);
}

static bool has_media(void) {
    return s_disc && s_change_wait == 0;
}

static void int2(void) {
    amiga_akiko_interrupt();
}

// ---- the 6525 ----

static uint8_t tp_c_pins(void) {
    // (active low; bit 4 follows STEN, as WinUAE's)
    return (uint8_t)((cv.sbcp ? 0 : 0x01) | (cv.scor ? 0 : 0x02) | (cv.stch ? 0 : 0x04) | (cv.sten ? 0 : 0x18));
}

// The new edges (a 0 bit each), and those signals then seen
static uint8_t tp_c_edges(void) {
    uint8_t v = (uint8_t)((cv.sbcp == 1 ? 0 : 0x01) | (cv.scor == 1 ? 0 : 0x02) | (cv.stch == 1 ? 0 : 0x04) |
                          (cv.sten == 1 ? 0 : 0x08) | 0x10);
    if (cv.sten == 1) {
        cv.sten = -1;
    }
    if (cv.scor == 1) {
        cv.scor = -1;
    }
    if (cv.sbcp == 1) {
        cv.sbcp = -1;
    }
    return v;
}

static void tp_check(void) {
    if (!(cv.tp_cr & 1)) {
        tp_c_edges();                       // (no interrupt mode: the edges are lost)
        return;
    }
    cv.tp_ilatch |= (uint8_t)(tp_c_edges() ^ 0x1F);
    cv.stch = 0;
    if (!(cv.tp_ilatch & 0x20) && (cv.tp_ilatch & cv.tp_imask)) {
        uint8_t mask = 0x10;
        while (!((cv.tp_ilatch & cv.tp_imask) & mask)) {
            mask >>= 1;
        }
        cv.tp_air = cv.tp_ilatch & mask;
        cv.tp_ilatch |= 0x20;
        cv.tp_ilatch2 = cv.tp_ilatch & mask;
        cv.tp_ilatch &= (uint8_t)~mask;
    }
    if (cv.tp_ilatch & 0x20) {
        int2();
    }
}

static void check_int(void) {
    if ((cv.cntr & CNTR_INTEN) && (cv.istr & ISTR_E_INT)) {
        int2();
    }
}

static void do_stch(void) {
    if ((cv.tp_cr & 1) && !(cv.tp_air & 0x04)) {
        cv.stch          = 1;
        cv.activate_stch = false;
        tp_check();
    }
}

// Port B: the volume DAC's serial lines
static void tp_port_b(void) {
    if (!cv.volstrobe1 && (cv.tp_b & 0x40)) {
        cv.dac        = (uint16_t)((cv.dac >> 1) | ((cv.tp_b >> 5) & 1) << 11);
        cv.volstrobe1 = true;
    } else if (cv.volstrobe1 && !(cv.tp_b & 0x40)) {
        cv.volstrobe1 = false;
    }
    if (!cv.volstrobe2 && (cv.tp_b & 0x80)) {
        cv.volume     = cv.dac & 1023;
        cv.volstrobe2 = true;
    } else if (cv.volstrobe2 && !(cv.tp_b & 0x80)) {
        cv.volstrobe2 = false;
    }
}

static uint8_t tp_read(int reg) {
    uint8_t v = 0;
    switch (reg) {
    case 0:
        if (cv.sub_offset >= 0 && cv.sub_offset < CD_SUB_BYTES) {
            uint8_t s = cv.sub[cv.sub_offset];
            for (int b = 0; b < 8; b++) {   // (bit-reversed: P in bit 0)
                v |= (uint8_t)(((s >> (7 - b)) & 1) << b);
            }
            cv.sbcp = 0;
            if (++cv.sub_offset >= CD_SUB_BYTES) {
                cv.sub_offset = -2;
            }
        }
        cv.tp_a = v;
        break;
    case 1: v = cv.tp_b; break;
    case 2: v = (cv.tp_cr & 1) ? (uint8_t)(cv.tp_ilatch | cv.tp_ilatch2) : tp_c_pins(); break;
    case 3: v = cv.tp_ad; break;
    case 4: v = cv.tp_bd; break;
    case 5: v = (cv.tp_cr & 1) ? cv.tp_imask : cv.tp_cd; break;
    case 6: v = cv.tp_cr; break;
    case 7:
        v = cv.tp_air;
        if (cv.tp_cr & 1) {
            cv.tp_ilatch &= (uint8_t)~0x20;
            cv.tp_ilatch2 = 0;
        }
        cv.tp_air = 0;
        break;
    }
    tp_check();
    return v;
}

static void tp_write(int reg, uint8_t v) {
    switch (reg) {
    case 0: cv.tp_a = v; break;
    case 1: cv.tp_b = v; break;
    case 2:
        if (cv.tp_cr & 1) {
            cv.tp_ilatch &= (uint8_t)(0xE0 | v);
        } else {
            cv.tp_c = (uint8_t)((tp_c_pins() & ~cv.tp_cd) | (v & cv.tp_cd));
            if (cv.tp_c & 0x20) {
                int2();
            }
        }
        break;
    case 3: cv.tp_ad = v; break;
    case 4: cv.tp_bd = v; break;
    case 5:
        if (cv.tp_cr & 1) {
            cv.tp_imask = v & 0x1F;
        } else {
            cv.tp_cd = v;
        }
        break;
    case 6: cv.tp_cr = v; break;
    case 7: cv.tp_air = v; break;
    }
    tp_port_b();
    tp_check();
}

// ---- the drive's music ----

static void audio_stop(void) {
    cv.finished       = cv.playing;
    cv.audio_status   = cv.playing ? AUDIO_COMPLETE : AUDIO_NO_STATUS;
    cv.playing        = false;
    cv.paused         = false;
    cv.motor          = false;
    cv.audio_finished = false;
    cv.sub_offset     = -1;
}

static void start_play(int start, int end) {
    cv.play_start = cv.play_at = start;
    cv.play_end   = end;
    s_audio_ring.want = start;              // (the reader starts there)
    cv.sample     = 588;                    // (the first sector is read at the first sample)
    cv.paused     = false;
    cv.sub_offset = -1;
    cv.sbcp = cv.scor = 0;
    if (!cv.motor) {
        cv.motor = true;
    }
    cv.playing        = start < end;
    cv.audio_finished = !cv.playing;
    cv.audio_status   = cv.playing ? AUDIO_PLAYING : AUDIO_COMPLETE;
    cv.activate_stch  = true;
}

// A LSN and an end (LSN or MSF), from a PLAY command
static void play_cd(const uint8_t* p) {
    int start = p[1] << 16 | p[2] << 8 | p[3];
    int end   = p[4] << 16 | p[5] << 8 | p[6];
    if (p[0] == 0x09) {
        end += start;
    }
    if (start == 0 && end == 0) {
        audio_stop();
        cv.error         = true;
        cv.activate_stch = true;
        return;
    }
    if (p[0] != 0x09) {
        start = msf_lsn((uint32_t)start);
        if (end < 0x00FFFFFF) {
            end = msf_lsn((uint32_t)end);
        }
    }
    if (end >= 0x00FFFFFF || end > cv.last_position) {
        end = cv.last_position;
    }
    start_play(start, end);
}

static void play_track(const uint8_t* p) {
    const int first = p[1], last = p[3];
    if (first == 0 && last == 0) {
        return;
    }
    if (!has_media() || first < 1 || first > cd_tracks()) {
        audio_stop();
        cv.error         = true;
        cv.activate_stch = true;
        return;
    }
    // (to the start of the end track: that one is not played)
    const int end = last >= 1 && last <= cd_tracks() ? cd_track(last)->start : cv.last_position;
    start_play(cd_track(first)->start, end);
}

static void pause_audio(bool pause) {
    if (!cv.playing) {
        cv.paused       = false;
        cv.audio_status = AUDIO_NO_STATUS;
        return;
    }
    cv.paused       = pause;
    cv.audio_status = pause ? AUDIO_PAUSED : AUDIO_PLAYING;
    cv.sub_offset   = -1;
}

// The Q channel at lsn: the track, index 1, the times in BCD
static void make_q(int lsn, uint8_t* q) {
    const int track = has_media() ? cd_track_of(lsn) : 0;
    const bool audio = track && cd_track(track)->audio;
    q[0]             = audio ? 0x01 : 0x41;
    q[1]             = (uint8_t)bcd(track);
    q[2]             = 0x01;
    int rel          = track ? lsn - cd_track(track)->start : 0;
    if (rel < 0) {
        rel = -rel;
    }
    q[3] = (uint8_t)bcd(rel / (60 * 75));
    q[4] = (uint8_t)bcd(rel / 75 % 60);
    q[5] = (uint8_t)bcd(rel % 75);
    q[6] = 0;
    const int abs = lsn + 150 < 0 ? 0 : lsn + 150;
    q[7]          = (uint8_t)bcd(abs / (60 * 75));
    q[8]          = (uint8_t)bcd(abs / 75 % 60);
    q[9]          = (uint8_t)bcd(abs % 75);
    uint16_t crc  = 0;                      // CRC-16-CCITT, stored inverted
    for (int i = 0; i < 10; i++) {
        crc ^= (uint16_t)(q[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (uint16_t)(crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1);
        }
    }
    q[10] = (uint8_t)(~crc >> 8);
    q[11] = (uint8_t)~crc;
}

static int from_bcd(int v) {
    return (v >> 4) * 10 + (v & 15);
}

// ---- the commands ----

static int toc_reply(const uint8_t* p) {
    if (!has_media()) {
        return -1;
    }
    const bool msf   = p[1] & 2;
    const int  point = p[2];
    const int  n     = cd_tracks();
    int        lsn;
    uint8_t    ctrl = 0x10;
    if (point >= 1 && point <= n) {
        lsn  = cd_track(point)->start;
        ctrl = cd_track(point)->audio ? 0x10 : 0x14;
    } else if (point == 0xA0 || point == 0xA1) {
        // (the first and the last track, in the minutes)
        const int t = point == 0xA0 ? 1 : n;
        ctrl        = cd_track(t)->audio ? 0x10 : 0x14;
        lsn         = msf_lsn((uint32_t)t << 16);
    } else if (point == 0xA2) {
        lsn = cv.last_position;
    } else {
        return -1;
    }
    cv.motor    = true;
    cv.finished = true;
    memset(cv.out, 0, 8);
    cv.out[1]          = ctrl;
    cv.out[2]          = (uint8_t)point;
    cv.out[3]          = (uint8_t)n;
    const uint32_t pos = msf ? lsn_msf(lsn) : (uint32_t)lsn & 0xFFFFFF;
    cv.out[5]          = (uint8_t)(pos >> 16);
    cv.out[6]          = (uint8_t)(pos >> 8);
    cv.out[7]          = (uint8_t)pos;
    return 8;
}

static int subq_reply(const uint8_t* p) {
    const bool msf = p[1] & 2;
    memset(cv.out, 0, 13);
    cv.out[0] = cv.audio_status;
    cv.out[1] = (uint8_t)((cv.q[0] >> 4) | (cv.q[0] << 4));
    cv.out[2] = (uint8_t)from_bcd(cv.q[1]);
    cv.out[3] = (uint8_t)from_bcd(cv.q[2]);
    const uint32_t abs = (uint32_t)from_bcd(cv.q[7]) << 16 | (uint32_t)from_bcd(cv.q[8]) << 8 | (uint32_t)from_bcd(cv.q[9]);
    const uint32_t rel = (uint32_t)from_bcd(cv.q[3]) << 16 | (uint32_t)from_bcd(cv.q[4]) << 8 | (uint32_t)from_bcd(cv.q[5]);
    const uint32_t a   = msf ? abs : (uint32_t)msf_lsn(abs) & 0xFFFFFF;
    const uint32_t r   = msf ? rel : (uint32_t)msf_lsn(rel) & 0xFFFFFF;
    cv.out[5]  = (uint8_t)(a >> 16);
    cv.out[6]  = (uint8_t)(a >> 8);
    cv.out[7]  = (uint8_t)a;
    cv.out[9]  = (uint8_t)(r >> 16);
    cv.out[10] = (uint8_t)(r >> 8);
    cv.out[11] = (uint8_t)r;
    return 13;
}

static void accepted(int size) {
    cv.size_out     = size;
    cv.cnt_in       = 0;
    cv.cnt_out      = 0;
    cv.command_done = true;
}

// A command byte; the command runs when its last byte is in
static void command_byte(uint8_t b) {
    if (cv.cnt_in >= (int)sizeof(cv.cmd_in)) {
        cv.cnt_in = 0;
    }
    cv.cmd_in[cv.cnt_in++] = b;
    const uint8_t* p       = cv.cmd_in;
    const int      op      = p[0];
    static const int len_lo[16] = {2, 7, 7, 0, 7, 7, 0, 0, 0, 7, 7, 7};
    int need;
    if (op == 0x00 || op == 0x80) {
        need = 2;
    } else if (op < 0x10 && len_lo[op]) {
        need = len_lo[op];
    } else if (op == 0x81 || op == 0x85 || op == 0x86 || op == 0x88 || op == 0xA2) {
        need = 1;
    } else if ((op >= 0x82 && op <= 0x84) || op == 0x87 || (op >= 0x89 && op <= 0x8B) || op == 0xA3) {
        need = 7;
    } else {
        need = 1;                           // (unknown: an error)
    }
    if (cv.cnt_in < need) {
        return;
    }
    cv.last_command = op;
    int size        = 0;
    switch (op) {
    case 0x00:
    case 0x80:
        cv.out[0] = 0xAA;
        cv.out[1] = 0x55;
        size      = 2;
        break;
    case 0x01:                              // seek: its place is not used
        cv.finished  = true;
        cv.seek_wait = SEEK_LINES;
        break;
    case 0x02: {                            // read: where the DMA starts
        if (cv.playing) {
            audio_stop();
        }
        const int start  = p[1] << 16 | p[2] << 8 | p[3];
        cv.data_at       = (int64_t)start * cv.sector_size;
        s_data_ring.want = start;           // (the reader starts there)
        cv.motor        = true;
        cv.audio_status = AUDIO_NONE;
        break;
    }
    case 0x04:
        cv.motor    = true;
        cv.finished = true;
        break;
    case 0x05:
        cv.motor    = false;
        cv.finished = true;
        break;
    case 0x09:
    case 0x0A:
        play_cd(p);
        break;
    case 0x0B:
        play_track(p);
        break;
    case 0x81:
        cv.out[0] = (uint8_t)(0x01 | (cv.playing ? 0x04 : 0) | (cv.finished ? 0x08 : 0) | (cv.error ? 0x10 : 0) |
                              (cv.motor ? 0x20 : 0) | (cv.media ? 0x40 : 0));
        cv.finished = false;
        size        = 1;
        break;
    case 0x82:
        memset(cv.out, 0, 6);
        if (cv.error) {
            cv.out[2] |= 0x10;
        }
        cv.error    = false;
        cv.finished = true;
        size        = 6;
        break;
    case 0x83:
        memcpy(cv.out, MODEL, 12);
        cv.finished = true;
        size        = 12;
        break;
    case 0x84: {
        const int s = p[2] << 8 | p[3];
        if (s == 512 || s == 1024 || s == 2048 || s == 2052 || s == 2336 || s == 2340) {
            cv.sector_size = s;
        } else {
            cv.error = true;
        }
        cv.finished = true;
        break;
    }
    case 0x85:
        cv.out[0] = (uint8_t)(cv.sector_size >> 8);
        cv.out[1] = (uint8_t)cv.sector_size;
        size      = 2;
        break;
    case 0x86:
        if (!has_media()) {
            cv.error = true;
            size     = -1;
        } else {
            const int last = cv.last_position - 1;
            cv.out[0]      = (uint8_t)(last >> 16);
            cv.out[1]      = (uint8_t)(last >> 8);
            cv.out[2]      = (uint8_t)last;
            cv.out[3]      = (uint8_t)(cv.sector_size >> 8);
            cv.out[4]      = (uint8_t)cv.sector_size;
            size           = 5;
        }
        break;
    case 0x87:
        size = subq_reply(p);
        break;
    case 0x88:
        memset(cv.out, 0, 14);
        size = 14;
        break;
    case 0x89:
        if (!has_media()) {
            size = -1;
        } else {
            const uint32_t m = lsn_msf(cv.last_position);
            cv.out[0]        = 1;
            cv.out[1]        = (uint8_t)cd_tracks();
            cv.out[2]        = (uint8_t)(m >> 16);
            cv.out[3]        = (uint8_t)(m >> 8);
            cv.out[4]        = (uint8_t)m;
            cv.motor         = true;
            cv.finished      = true;
            size             = 5;
        }
        break;
    case 0x8A:
        size = toc_reply(p);
        break;
    case 0x8B:
        pause_audio(p[1] == 0x00);
        cv.finished = true;
        break;
    case 0xA2:
        memset(cv.out, 0, 4);
        size = 4;
        break;
    case 0xA3:
        cv.frontpanel = p[1] != 0;
        cv.finished   = true;
        break;
    default:
        cv.error = true;
        break;
    }
    accepted(size);
}

static uint8_t reply_byte(void) {
    cv.sten = 0;
    if (cv.cnt_out < 0) {
        return cv.last_out;                 // (nothing to read: the last byte again)
    }
    const uint8_t v           = cv.out[cv.cnt_out];
    cv.last_out               = v;
    cv.out[cv.cnt_out++]      = 0;
    if (cv.cnt_out >= cv.size_out) {
        cv.size_out = 0;
        cv.cnt_out  = -1;
    } else {
        cv.sten = 1;
    }
    tp_check();
    return v;
}

// ---- the DMA ----

// The sector lsn as sector_size bytes into s_sector: 1, 0 if it can't be
// read, -1 if the reader has not read it yet
static int read_sector(int lsn) {
    if (lsn == s_sector_lsn) {
        return 1;
    }
    s_sector_lsn = -1;
    if (!has_media() || cv.sector_size < 2048) {
        return 0;
    }
    uint8_t bad;
    if (!take(&s_data_ring, lsn, s_slot, &bad)) {
        return -1;
    }
    const uint8_t* data  = s_slot;
    const uint8_t* m2    = s_slot + CD_DATA_BYTES;
    const int      track = cd_track_of(lsn);
    const bool     mode2 = track && cd_track(track)->mode2;
    bool           ok;
    if (cv.sector_size == 2048) {
        ok = !(bad & SLOT_DATA_BAD);
        memcpy(s_sector, data, CD_DATA_BYTES);
    } else {
        // (the raw sizes: a 4-byte header, the MSF in BCD and the mode,
        // before the 2048 or 2336 bytes)
        uint8_t*  d    = s_sector;
        const int head = cv.sector_size == 2052 || cv.sector_size == 2340 ? 4 : 0;
        if (head) {
            const uint32_t m = lsn_msf(lsn);
            d[0]             = (uint8_t)bcd((int)(m >> 16));
            d[1]             = (uint8_t)bcd((int)(m >> 8 & 0xFF));
            d[2]             = (uint8_t)bcd((int)(m & 0xFF));
            d[3]             = mode2 ? 2 : 1;
        }
        if (cv.sector_size == 2052) {
            ok = !(bad & SLOT_DATA_BAD);
            memcpy(d + 4, data, CD_DATA_BYTES);
        } else if (mode2) {
            ok = !(bad & SLOT_MODE2_BAD);
            memcpy(d + head, m2, CD_MODE2_BYTES);
        } else {
            memset(d + head, 0, CD_MODE2_BYTES);
            ok = !(bad & SLOT_DATA_BAD);
            memcpy(d + head, data, CD_DATA_BYTES);
        }
    }
    if (!ok) {
        if (s_read_errors < 0xFFFFFFFFu) {
            s_read_errors++;
        }
        return 0;
    }
    s_sector_lsn = lsn;
    return 1;
}

// The DMA's words from the sectors there: on the badge a sector the reader
// has not read yet is moved by a later line. The end's interrupt comes
// after the words' time (dma_wait) and after the last word.
static void dma_step(void) {
    if (!cv.dma || (cv.cntr & CNTR_PDMD) || cv.sector_size == 0) {
        return;                             // (the SCSI chip's, or no MODE SET: it never ends)
    }
    while (cv.wtc > 0) {
        const int lsn = (int)(cv.data_at / cv.sector_size);
        const int got = read_sector(lsn);
        if (got < 0) {
            s_dma_waits++;
            return;                         // (the next line)
        }
        if (got == 0) {
            cv.error         = true;
            cv.activate_stch = true;
            cv.wtc           = 0;
            break;
        }
        const int off = (int)(cv.data_at % cv.sector_size);
        uint32_t  n   = (uint32_t)(cv.sector_size - off);
        if (n > cv.wtc * 2u) {
            n = cv.wtc * 2u;
        }
        amiga_dma_write(cv.acr & 0xFFFFFF, s_sector + off, n);
        cv.acr += n;
        cv.data_at += n;
        cv.wtc -= n / 2;
    }
    cv.dma           = false;
    cv.dma_finished  = true;
    cv.finished      = true;
    s_data_ring.want = (int)(cv.data_at / cv.sector_size);  // (read on ahead)
}

static void start_dma(void) {
    if (cv.cntr & CNTR_PDMD) {
        return;                             // (the SCSI chip's: not here)
    }
    if (cv.sector_size == 0) {
        return;                             // (no MODE SET yet: the DMA never ends)
    }
    cv.dma_wait += cv.wtc * 208u + 1;
    dma_step();
}

// ---- the board ----

static uint8_t cdtv_read8(uint32_t a) {
    a &= 0xFFFF;
    if (a < 0x40) {
        // (the autoconfig bytes: nibbles in bits 7-4, all but er_Type inverted)
        if (a & 1) {
            return 0xFF;
        }
        const int r = (int)(a >> 2);
        uint8_t   v = r < 16 ? s_autoconfig[r] : 0;
        v           = (uint8_t)((a & 2) ? v << 4 : v & 0xF0);
        return r == 0 ? v : (uint8_t)~v;
    }
    if (a >= 0xB0 && a < 0xC0) {
        return tp_read((int)(a - 0xB0) / 2);
    }
    switch (a) {
    case 0x41: {
        uint8_t v = cv.istr;
        if (v) {
            v |= ISTR_INT_P;
        }
        cv.istr &= (uint8_t)~0x0F;
        return v;
    }
    case 0x43: return cv.cntr;
    case 0xA1: return reply_byte();
    case 0xA3:
    case 0xA5:
    case 0xA7: return 0xFF;
    case 0xE8:
    case 0xE9: cv.istr |= ISTR_FE_FLG; return 0;
    }
    return 0;
}

static void reset_drive(void) {
    audio_stop();
    cv.playing = cv.paused = cv.motor = cv.media = cv.error = cv.finished = false;
    cv.stch       = 1;
    cv.frontpanel = true;
}

static void cdtv_write8(uint32_t a, uint8_t v) {
    a &= 0xFFFF;
    if (a >= 0xB0 && a < 0xC0) {
        tp_write((int)(a - 0xB0) / 2, v);
        return;
    }
    switch (a) {
    case 0x43:
        cv.cntr = v;
        if (v & CNTR_PREST) {
            reset_drive();
        }
        break;
    case 0x80: case 0x81: case 0x82: case 0x83: {
        const int sh = (0x83 - (int)a) * 8;
        cv.wtc       = (cv.wtc & ~(0xFFu << sh)) | (uint32_t)v << sh;
        break;
    }
    case 0x84: case 0x85: case 0x86: {
        const int sh = (0x87 - (int)a) * 8;
        cv.acr       = (cv.acr & ~(0xFFu << sh)) | (uint32_t)v << sh;
        break;
    }
    case 0x87:
        cv.acr = (cv.acr & 0xFFFFFF01u) | (v & 0xFEu);
        break;
    case 0xA1:
        command_byte(v);
        break;
    case 0xE0:
    case 0xE1:
        if (!cv.dma) {
            cv.dma = true;
            start_dma();
        }
        break;
    case 0xE2:
    case 0xE3:
        cv.dma          = false;
        cv.dma_finished = false;
        break;
    case 0xE4:
    case 0xE5:
        cv.istr = 0;
        check_int();
        break;
    case 0xE8:
    case 0xE9:
        cv.istr |= ISTR_FE_FLG;
        break;
    }
    tp_check();
}

static uint16_t cdtv_read16(uint32_t a) {
    const uint8_t hi = cdtv_read8(a);
    return (uint16_t)(hi << 8 | cdtv_read8(a + 1));
}

static void cdtv_write16(uint32_t a, uint16_t v) {
    cdtv_write8(a, (uint8_t)(v >> 8));
    cdtv_write8(a + 1, (uint8_t)v);
}

// ---- each line ----

static void nvram_check(void) {
    if (!s_nvram_path[0] || !s_nvram_saved || memcmp(s_nvram, s_nvram_saved, AMIGA_CDTV_NVRAM_SIZE) == 0) {
        return;
    }
    FILE* f = fopen(s_nvram_path, "wb");
    if (f) {
        if (fwrite(s_nvram, 1, AMIGA_CDTV_NVRAM_SIZE, f) == AMIGA_CDTV_NVRAM_SIZE) {
            memcpy(s_nvram_saved, s_nvram, AMIGA_CDTV_NVRAM_SIZE);
        }
        fclose(f);
    }
}

void cdtv_nvram_flush(void) {
    nvram_check();
}

// A subcode packet of the sector playing: P (0), Q, R-W from a .cdg
static void next_packet(void) {
    uint8_t rw[CD_SUB_BYTES], q[12];
    const int lsn = cv.play_at > cv.play_start ? cv.play_at - 1 : cv.play_at;
    if (lsn == s_audio_lsn) {
        memcpy(rw, s_audio_sub, CD_SUB_BYTES);
    } else {
        memset(rw, 0, CD_SUB_BYTES);
    }
    make_q(lsn, q);
    for (int i = 0; i < CD_SUB_BYTES; i++) {
        cv.sub[i] = (uint8_t)((rw[i] & 0x3F) | ((q[i / 8] >> (7 - i % 8)) & 1) << 6);
    }
    cv.sub_offset = 0;
    cv.sbcp       = 0;
    cv.scor       = 1;
    cv.sub_active = 5;
    cv.sub_wait   = SUB_LINES;
    tp_check();
}

// The subcode's bytes, one each SUB_LINES lines while the host reads them
static void sub_tick(void) {
    if (cv.sub_wait == 0 || --cv.sub_wait > 0) {
        return;
    }
    if (cv.sub_offset < -1) {
        return;
    }
    if (cv.scor < 0) {
        cv.scor = 0;
        tp_check();
    }
    if (--cv.sub_active > 0 && (cv.sbcp || cv.scor)) {
        cv.sub_wait = SUB_LINES;            // (not read yet)
        return;
    }
    if (cv.sbcp && cv.scor == 0) {
        cv.sbcp = 0;                        // (too slow: the rest waits for the next packet)
        return;
    }
    if (cv.sub_offset >= 0) {
        cv.sbcp = 1;
        tp_check();
    }
    cv.sub_active = 2;
    cv.sub_wait   = SUB_LINES;
}

static void poll(void) {
    const bool m = has_media();
    if (m != cv.media) {
        cv.media = m;
        if (m) {
            cv.last_position = cd_leadout();
        }
        cv.activate_stch = true;
        if (cv.playing) {
            cv.error = true;
        }
    }
    if (cv.media) {
        make_q(cv.playing ? cv.play_at : cv.play_start, cv.q);
    }
}

static void front_panel(int button);

// A front panel button pressed on another task (the keys'): done by the
// next line, on the emulator's task (+1; 0 none)
static atomic_int s_panel_pressed;

static void cdtv_line(void) {
    const int pressed = atomic_exchange_explicit(&s_panel_pressed, 0, memory_order_acquire);
    if (pressed > 0) {
        front_panel(pressed - 1);
    }
    if (s_change_wait > 0 && --s_change_wait == 0 && !s_change_disc) {
        s_disc = false;
    }
    if (s_nvram_path[0] && ++s_nvram_check >= NVRAM_CHECK) {
        s_nvram_check = 0;
        nvram_check();
    }
    if (cv.dma) {
        dma_step();
    }
    cv.hsync++;
    if (cv.dma_wait >= 1024) {
        cv.dma_wait -= 1024;
    }
    if (cv.dma_wait < 1024 && cv.dma_finished) {
        if ((cv.cntr & (CNTR_INTEN | CNTR_TCEN)) == (CNTR_INTEN | CNTR_TCEN)) {
            cv.istr |= ISTR_INT_P | ISTR_E_INT;
        }
        cv.dma_finished = false;
        cv.hsync        = -1;
    }
    check_int();
    if (cv.command_done) {
        cv.command_done = false;
        cv.sten         = 1;
        cv.stch         = 0;
        tp_check();
    }
    if (cv.sten < 0 && --cv.sten < -3) {
        cv.sten = 0;
    }
    if (cv.audio_finished) {
        cv.audio_finished = false;
        cv.playing        = false;
        cv.paused         = false;
        cv.finished       = true;
        cv.audio_status   = AUDIO_COMPLETE;
        cv.activate_stch  = true;
    }
    if (cv.seek_wait > 0 && --cv.seek_wait == 0) {
        cv.activate_stch = true;
    }
    sub_tick();
    if (cv.sub_counter > 0) {
        cv.sub_counter--;
    }
    if (cv.sub_counter <= 0) {
        if (cv.playing && !cv.paused && cv.play_at > cv.play_start) {
            next_packet();
            cv.sub_counter = TICK_LINES;
        } else if (!cv.scor && !cv.playing) {
            cv.scor = 1;                    // (a frame pulse while the music is off)
            tp_check();
            cv.scor        = 0;
            cv.sub_counter = TICK_LINES;
        }
    }
    if (cv.hsync < TICK_LINES && cv.hsync >= 0) {
        return;
    }
    cv.hsync = 0;
    if (--cv.subq_count < 0) {
        poll();
        cv.subq_count = cv.playing ? 10 : 75;
    }
    if (cv.activate_stch) {
        do_stch();
    }
}

static void cdtv_audio(int32_t* l, int32_t* r) {
    if (!cv.playing || cv.paused) {
        return;
    }
    if (cv.sample >= 588) {
        if (cv.play_at >= cv.play_end) {
            cv.audio_finished = true;
            cv.playing        = false;
            return;
        }
        static uint8_t sector[CD_AUDIO_BYTES + CD_SUB_BYTES];
        uint8_t        bad;
        if (take(&s_audio_ring, cv.play_at, sector, &bad) && !bad) {
            memcpy(s_audio, sector, CD_AUDIO_BYTES);
            memcpy(s_audio_sub, sector + CD_AUDIO_BYTES, CD_SUB_BYTES);
            s_audio_lsn = cv.play_at;
        } else {
            memset(s_audio, 0, sizeof(s_audio));    // (not read yet: silence)
            s_audio_lsn = -1;
            s_audio_misses++;
        }
        cv.play_at++;
        s_audio_ring.want = cv.play_at;
        cv.sample = 0;
    }
    const uint8_t* s  = s_audio + cv.sample * 4;
    const int16_t  sl = (int16_t)(s[0] | s[1] << 8);
    const int16_t  sr = (int16_t)(s[2] | s[3] << 8);
    cv.sample++;
    *l += sl * cv.volume >> 10;
    *r += sr * cv.volume >> 10;
}

static void cdtv_reset(void) {
    audio_stop();
    memset(&cv, 0, sizeof(cv));
    cv.cnt_out      = -1;
    cv.sub_offset   = -1;
    cv.volume       = 1023;
    cv.frontpanel   = true;
    cv.audio_status = AUDIO_NO_STATUS;
    cv.sector_size  = 0;
    s_sector_lsn    = -1;
}

// ---- the host's ----

// ---- Save states ----
//
// The DMAC, the TPI and the drive (cv), the CD sound's sector that plays
// and the door. The disc is not in it: the app puts the same one in (its
// name in the app's state). The bookmark RAM is not in it either: it is
// the CDTV's battery memory, kept in its own file. The DMA's sector is
// read again.

#define STATE_VERSION 1

typedef struct {
    int32_t change_wait;
    int32_t audio_lsn;
    uint8_t change_disc, disc;
    uint8_t audio_sub[CD_SUB_BYTES];
} cdtv_door_t;

static size_t cdtv_state_size(void) {
    return 4 + sizeof(cv) + sizeof(s_audio) + sizeof(cdtv_door_t);
}

static void cdtv_state_save(uint8_t* buf) {
    const uint32_t version = STATE_VERSION;
    cdtv_door_t    d;
    memset(&d, 0, sizeof(d));
    d.change_wait = s_change_wait;
    d.change_disc = s_change_disc;
    d.disc        = s_disc;
    d.audio_lsn   = s_audio_lsn;
    memcpy(d.audio_sub, s_audio_sub, CD_SUB_BYTES);
    memcpy(buf, &version, 4);
    memcpy(buf + 4, &cv, sizeof(cv));
    memcpy(buf + 4 + sizeof(cv), s_audio, sizeof(s_audio));
    memcpy(buf + 4 + sizeof(cv) + sizeof(s_audio), &d, sizeof(d));
}

static bool cdtv_state_load(const uint8_t* buf, size_t len) {
    uint32_t    version;
    cdtv_door_t d;
    if (len != cdtv_state_size()) {
        return false;
    }
    memcpy(&version, buf, 4);
    memcpy(&d, buf + 4 + sizeof(cv) + sizeof(s_audio), sizeof(d));
    if (version != STATE_VERSION || d.change_wait < 0 || d.change_wait > CHANGE_LINES) {
        return false;
    }
    if ((d.disc != 0) != s_disc) {
        // (a state with a disc into an empty drive, or the other way round)
        cdtv_reset();
        return false;
    }
    memcpy(&cv, buf + 4, sizeof(cv));
    memcpy(s_audio, buf + 4 + sizeof(cv), sizeof(s_audio));
    if (cv.cnt_in < 0 || cv.cnt_in > (int)sizeof(cv.cmd_in) || cv.cnt_out >= (int)sizeof(cv.out) ||
        cv.size_out < 0 || cv.size_out > (int)sizeof(cv.out) || cv.sub_offset < -2 ||
        cv.sub_offset > CD_SUB_BYTES || cv.sample < 0 || cv.sample > 588) {
        cdtv_reset();
        return false;
    }
    s_change_wait = d.change_wait;
    s_change_disc = d.change_disc != 0;
    s_sector_lsn  = -1;
    s_audio_lsn   = d.audio_lsn;
    memcpy(s_audio_sub, d.audio_sub, CD_SUB_BYTES);
    // (the reader goes on from where the DMA and the music are)
    s_data_ring.want  = cv.sector_size ? (int)(cv.data_at / cv.sector_size) : -1;
    s_audio_ring.want = cv.playing ? cv.play_at : -1;
    atomic_store(&s_panel_pressed, 0);
    return true;
}

const amiga_cdtv_t* cdtv_hooks(const uint8_t* rom) {
    static amiga_cdtv_t hooks = {
        .read8      = cdtv_read8,
        .write8     = cdtv_write8,
        .read16     = cdtv_read16,
        .write16    = cdtv_write16,
        .line       = cdtv_line,
        .audio      = cdtv_audio,
        .reset      = cdtv_reset,
        .state_size = cdtv_state_size,
        .state_save = cdtv_state_save,
        .state_load = cdtv_state_load,
    };
    if (s_nvram == NULL) {
        s_nvram = calloc(1, AMIGA_CDTV_NVRAM_SIZE);
        if (s_nvram == NULL) {
            return NULL;
        }
    }
    hooks.rom   = rom;
    hooks.nvram = s_nvram;
    return &hooks;
}

void cdtv_nvram_file(const char* path) {
    snprintf(s_nvram_path, sizeof(s_nvram_path), "%s", path ? path : "");
    if (s_nvram == NULL) {
        s_nvram = calloc(1, AMIGA_CDTV_NVRAM_SIZE);
    }
    if (s_nvram_saved == NULL) {
        s_nvram_saved = calloc(1, AMIGA_CDTV_NVRAM_SIZE);
    }
    if (!s_nvram || !s_nvram_saved || !s_nvram_path[0]) {
        return;
    }
    FILE* f = fopen(s_nvram_path, "rb");
    if (f) {
        size_t n = fread(s_nvram, 1, AMIGA_CDTV_NVRAM_SIZE, f);
        (void)n;
        fclose(f);
    }
    memcpy(s_nvram_saved, s_nvram, AMIGA_CDTV_NVRAM_SIZE);
}

bool cdtv_insert(const char* path) {
    cd_close();
    ring_reset(&s_data_ring);
    ring_reset(&s_audio_ring);
    s_disc        = path && cd_open(path) && ring_alloc(&s_data_ring) && ring_alloc(&s_audio_ring);
    s_change_wait = 0;
    s_change_disc = false;
    s_sector_lsn  = -1;
    s_audio_lsn   = -1;
    return s_disc;
}

bool cdtv_change(const char* path) {
    if (cv.playing) {
        audio_stop();
    }
    cd_close();
    ring_reset(&s_data_ring);
    ring_reset(&s_audio_ring);
    s_sector_lsn  = -1;
    s_audio_lsn   = -1;
    s_change_disc = path && cd_open(path) && ring_alloc(&s_data_ring) && ring_alloc(&s_audio_ring);
    s_disc        = s_change_disc;
    s_change_wait = CHANGE_LINES;
    return !path || s_change_disc;
}

bool cdtv_front_panel(int button) {
    if (!cv.frontpanel) {
        return false;
    }
    if (button >= 0) {
        atomic_store_explicit(&s_panel_pressed, button + 1, memory_order_release);
    }
    return true;
}

static void front_panel(int button) {
    if (!cv.frontpanel) {
        return;
    }
    switch (button) {
    case 0:
        audio_stop();
        cv.audio_status  = AUDIO_NO_STATUS;
        cv.activate_stch = true;
        break;
    case 1:
        if (cv.playing) {
            pause_audio(!cv.paused);
        } else if (has_media()) {
            start_play(0, cv.last_position);
        }
        break;
    case 2:
    case 3:
        if (cv.playing) {
            const int t = cd_track_of(cv.play_at) + (button == 3 ? 1 : -1);
            if (t >= 1 && t <= cd_tracks()) {
                start_play(cd_track(t)->start, cv.last_position);
            }
        }
        break;
    }
}

void cdtv_debug(int* last_command, int* data_lsn, unsigned* errors, unsigned* audio_misses, unsigned* dma_waits) {
    *audio_misses = s_audio_misses;
    *dma_waits    = s_dma_waits;
    *last_command = cv.last_command;
    *data_lsn     = cv.sector_size ? (int)(cv.data_at / cv.sector_size) : -1;
    *errors       = s_read_errors;
}
