// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CD32's Akiko (see akiko.h), at $B80000:
//
//   $00     the ID, $C0CACAFE
//   $04     the CD's interrupt requests, $08 their enable bits
//   $10     the sector DMA's base (4 KB a sector, 16 slots)
//   $14     the base of the command and result rings and the subcodes
//   $18-$1F the rings' indexes and compare values
//   $20     the sector slots the CPU has emptied (a bit each)
//   $24     the flags (DMA on/off, ...)
//   $30/$32 the NVRAM's I2C lines and their directions
//   $38     the chunky-to-planar register
//
// The drive takes command bytes from the ring at base + $200 (TX DMA) and
// puts its answers in the ring at base (RX DMA), each with a checksum. Data
// sectors go to the slots, 75 or 150 a second; audio plays into Paula's
// sound (the audio hook), at 75 sectors a second. While music plays with
// subcode DMA on, each sector's subcode (96 bytes: P, Q and the R-W symbols
// of CD+G, from a .cdg beside the track) goes to the double buffer at
// base + $100, with the subcode interrupt: the CD32's CD player draws
// karaoke graphics from it.
//
// What the registers and the drive's commands do follows WinUAE's akiko.cpp
// (Toni Wilen), as described there; the code here is written for esp32ami.

#include "akiko.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cdimage.h"

// interrupts ($04/$08)
#define INT_SUBCODE     0x80000000u
#define INT_DRIVEXMIT   0x40000000u
#define INT_DRIVERECV   0x20000000u
#define INT_RXDMADONE   0x10000000u
#define INT_TXDMADONE   0x08000000u
#define INT_PBX         0x04000000u
#define INT_OVERFLOW    0x02000000u

// flags ($24)
#define FLAG_SUBCODE    0x80000000u
#define FLAG_TXD        0x40000000u
#define FLAG_RXD        0x20000000u
#define FLAG_CAS        0x10000000u
#define FLAG_PBX        0x08000000u
#define FLAG_ENABLE     0x04000000u
#define FLAG_RAW        0x02000000u
#define FLAG_MSB        0x01000000u

#define CDS_ERROR       0x80
#define CDS_PLAYING     0x08
#define ERR_CHECKSUM    0x88
#define ERR_BADCOMMAND  0x80
#define ERR_NODISK      0xF8

#define FIRMWARE        "CHINON  O-658-2 24"
#define TOC_REPEAT      3
#define LINES_A_SECOND  15625   // (PAL; the sector timing only)

static const int s_command_len[16] = {1, 2, 1, 1, 12, 2, 1, 1, 4, 1, 2, -1, -1, -1, -1, -1};

typedef struct {
    uint8_t adr_ctrl, point;    // point: a track's number (BCD), or $A0/$A1/$A2
    int     lsn;                // (for $A0/$A1: the first/last track as minutes)
} toc_entry_t;

static struct {
    uint32_t intreq, intena, flags, pbx;
    uint32_t data_base, misc_base;
    uint8_t  subcode_offset, tx_inx, rx_inx, tx_cmp, rx_cmp;
    int      tx_delay, rx_delay;

    uint8_t cmd[32], result[32];
    int     cmd_len, cmd_active;
    bool    checksum_error, unknown_command;
    int     result_len, result_at;
    uint8_t last_rx;

    bool disc;
    int  initialized;               // 0 nothing yet, 1 the media's status sent, 2 the drive's
    int  door;                      // (1: closed)
    int  led;

    // the data read
    int  data_at, sector_counter, current, seek_delay, speed;
    int  sector_acc;

    // the TOC
    toc_entry_t toc[CD_MAX_TRACKS + 3];
    int         toc_points, toc_counter;

    // the audio
    int  playing;                   // 0 no, 1 started, 2 its start told
    bool paused;
    int  play_at, play_end;         // LSNs
    int  audio_timeout;             // >1 counting down to "started", -1 ended, -2 tell it, -3 couldn't start
    int  sample;                    // in the sector at play_at
    uint8_t audio_buf[CD_AUDIO_BYTES];
    int     audio_buf_lsn;
} ak;

// ---- The sectors read ahead ----
//
// The reader (akiko_service(): a task of its own on the badge, each line
// on the PC) keeps the next RING sectors of the data being read and of the
// music playing in slots, slot lsn % RING. The emulator's task only copies
// from them: a sector not there yet waits (data) or is silence (music).
// A slot's lsn is -1 while the reader writes it.

#define RING 32

typedef struct {
    uint8_t*     buf;               // RING sectors of `bytes`
    int          bytes;
    volatile int lsn[RING];
    volatile int want;              // the next sector the emulator wants (-1: none)
} ring_t;

static ring_t    s_data_ring  = {.bytes = CD_MODE2_BYTES};  // (a sector after its header)
static unsigned  s_read_errors;                             // sectors in the disc that did not read
static ring_t s_audio_ring = {.bytes = CD_AUDIO_BYTES + CD_SUB_BYTES};  // (its subcode after it)

// The subcode of the sectors that started playing, for the lines to send.
// They wait here while the music plays but the program has not turned the
// subcode DMA on yet: the CD32's player does that just after the first
// sector, which holds the first CD+G packs of a track. The player also
// drops the first 8 packs it gets, so where the music starts (or jumps),
// SUB_LEAD sectors without CD+G go first: a real drive reads from a little
// before the place too. (Not in a save state: a load misses these few
// sectors' subcode at most.)
#define SUB_QUEUE 8
#define SUB_LEAD  3
#define SUB_GAP   32                // lines between two sectors' subcode
static uint8_t s_sub[SUB_QUEUE][CD_SUB_BYTES];
static int     s_sub_lsn[SUB_QUEUE];
static int     s_sub_first, s_sub_count, s_sub_wait;
static int     s_sub_next = -1;     // the sector after the last one queued

static void queue_subcode(int lsn, const uint8_t* rw) {
    if (s_sub_count == SUB_QUEUE) {             // (the oldest goes)
        s_sub_first = (s_sub_first + 1) % SUB_QUEUE;
        s_sub_count--;
    }
    int at = (s_sub_first + s_sub_count++) % SUB_QUEUE;
    if (rw) {
        memcpy(s_sub[at], rw, CD_SUB_BYTES);
    } else {
        memset(s_sub[at], 0, CD_SUB_BYTES);
    }
    s_sub_lsn[at] = lsn;
}
static bool   s_async;              // akiko_service() runs on its own

static bool ring_alloc(ring_t* r) {
    if (!r->buf) {
        r->buf = malloc((size_t)RING * (size_t)r->bytes);
    }
    for (int i = 0; i < RING; i++) {
        r->lsn[i] = -1;
    }
    r->want = -1;
    return r->buf != NULL;
}

// Sector lsn from the ring into dst; false if it isn't there (yet)
static bool ring_take(ring_t* r, int lsn, uint8_t* dst) {
    int i = lsn % RING;
    if (__atomic_load_n(&r->lsn[i], __ATOMIC_ACQUIRE) != lsn) {
        return false;
    }
    memcpy(dst, r->buf + (size_t)i * (size_t)r->bytes, (size_t)r->bytes);
    // (the reader may have started on the slot meanwhile)
    return __atomic_load_n(&r->lsn[i], __ATOMIC_ACQUIRE) == lsn;
}

// A data sector after its header: a MODE2 sector as on the disc; a MODE1
// sector's user data, with its EDC and ECC as zeros
static bool read_data(int lsn, uint8_t* p) {
    if (cd_read_mode2(lsn, p)) {
        return true;
    }
    memset(p + CD_DATA_BYTES, 0, CD_MODE2_BYTES - CD_DATA_BYTES);
    return cd_read_data(lsn, p);
}

// The reader: up to `most` sectors from want on into their slots
static int ring_fill(ring_t* r, bool audio, int most) {
    int want = r->want, done = 0;
    if (want < 0) {
        return 0;
    }
    for (int lsn = want; lsn < want + RING && done < most; lsn++) {
        int i = lsn % RING;
        if (r->lsn[i] == lsn) {
            continue;
        }
        __atomic_store_n(&r->lsn[i], -1, __ATOMIC_RELEASE);
        uint8_t* p  = r->buf + (size_t)i * (size_t)r->bytes;
        bool     ok = audio ? cd_read_audio(lsn, p) : read_data(lsn, p);
        if (!ok) {
            if (lsn < cd_leadout()) {
                s_read_errors++;                // (for the debug build's log: akiko_debug())
            }
            break;                              // (past the end, or not data: nothing more ahead)
        }
        if (audio) {
            cd_read_subcode(lsn, p + CD_AUDIO_BYTES);   // (zeros without a .cdg)
        }
        __atomic_store_n(&r->lsn[i], lsn, __ATOMIC_RELEASE);
        done++;
        if (r->want != want) {
            break;                              // (a seek: start again there)
        }
    }
    return done;
}

void akiko_debug(int* data_want, int* audio_want, unsigned* errors) {
    *data_want  = s_data_ring.want;
    *audio_want = s_audio_ring.want;
    *errors     = s_read_errors;
}

int akiko_service(void) {
    if (!s_data_ring.buf || !s_audio_ring.buf) {
        return 0;
    }
    // the music first: it plays on its own time
    return ring_fill(&s_audio_ring, true, 4) + ring_fill(&s_data_ring, false, 4);
}

void akiko_async(bool on) {
    s_async = on;
}

// ---- The NVRAM: a 24C08 on I2C, bit-banged by the CPU through $30/$32 ----

static struct {
    uint8_t mem[1024];
    uint8_t dir;                    // $32: bit 7 SCL, bit 6 SDA driven by the CPU
    bool    scl, sda;               // the lines as the CPU drives them (1: released)
    bool    out;                    // the EEPROM's SDA (1: released)
    enum { EE_IDLE, EE_DEV, EE_WORD, EE_WRITE, EE_READ } st;
    int      bit;
    uint8_t  sh;
    uint16_t addr;
    bool     nack, first, dirty;
    char     path[128];
} ee;

static void ee_save(void) {
    if (!ee.dirty || !ee.path[0]) {
        return;
    }
    FILE* f = fopen(ee.path, "wb");
    if (f) {
        fwrite(ee.mem, 1, sizeof(ee.mem), f);
        fclose(f);
    }
    ee.dirty = false;
}

void akiko_nvram_file(const char* path) {
    memset(ee.mem, 0xFF, sizeof(ee.mem));       // (a new EEPROM's bytes)
    snprintf(ee.path, sizeof(ee.path), "%s", path ? path : "");
    FILE* f = path ? fopen(path, "rb") : NULL;
    if (f) {
        size_t n = fread(ee.mem, 1, sizeof(ee.mem), f);
        (void)n;
        fclose(f);
    }
}

// A byte the CPU sent; true: acknowledged
static bool ee_byte(uint8_t b) {
    switch (ee.st) {
    case EE_DEV:
        if ((b & 0xF0) != 0xA0) {
            ee.st = EE_IDLE;
            return false;
        }
        ee.addr = (uint16_t)((ee.addr & 0xFF) | ((b >> 1) & 3) << 8);
        ee.st   = (b & 1) ? EE_READ : EE_WORD;
        ee.first = true;
        return true;
    case EE_WORD:
        ee.addr = (uint16_t)((ee.addr & 0x300) | b);
        ee.st   = EE_WRITE;
        return true;
    case EE_WRITE:
#ifdef AKIKO_DEBUG
        fprintf(stderr, "akiko: nvram[%03x] = %02x (was %02x)\n", ee.addr, b, ee.mem[ee.addr]);
#endif
        ee.mem[ee.addr] = b;
        ee.addr         = (uint16_t)((ee.addr & 0x3F0) | ((ee.addr + 1) & 0x0F));  // (a 16-byte page)
        ee.dirty        = true;
        return true;
    default:
        return false;
    }
}

static void ee_rise(void) {
    if (ee.st == EE_IDLE) {
        return;
    }
    if (ee.bit < 8) {
        if (ee.st != EE_READ) {
            ee.sh = (uint8_t)(ee.sh << 1 | ee.sda);
        }
    } else if (ee.st == EE_READ) {
        ee.nack = ee.sda;
    }
}

static void ee_fall(void) {
    if (ee.st == EE_IDLE) {
        return;
    }
    ee.bit++;
    if (ee.bit == 8) {
        // the acknowledge's clock: the EEPROM's (or, reading, the CPU's)
        ee.out = ee.st == EE_READ ? true : !ee_byte(ee.sh);
        return;
    }
    if (ee.bit == 9) {
        ee.bit = 0;
        ee.out = true;
        if (ee.st == EE_READ) {
            if (!ee.first && ee.nack) {
                ee.st = EE_IDLE;
                return;
            }
            if (!ee.first) {
                ee.addr = (ee.addr + 1) & 0x3FF;
            }
            ee.first = false;
            ee.sh    = ee.mem[ee.addr];
            ee.out   = ee.sh >> 7;
        }
        return;
    }
    if (ee.st == EE_READ) {
        ee.out = (ee.sh >> (7 - ee.bit)) & 1;
    }
}

static void ee_lines(uint8_t v) {
    bool scl = !(ee.dir & 0x80) || (v & 0x80);
    bool sda = !(ee.dir & 0x40) || (v & 0x40);
    if (ee.scl && scl && sda != ee.sda) {
        if (!sda) {
            ee.st  = EE_DEV;                    // start
            ee.bit = 0;
            ee.out = true;
        } else {
            ee.st  = EE_IDLE;                   // stop
            ee.out = true;
            ee_save();
        }
        ee.sda = sda;
        return;
    }
    ee.sda = sda;
    if (scl && !ee.scl) {
        ee.scl = true;
        ee_rise();
    } else if (!scl && ee.scl) {
        ee.scl = false;
        ee_fall();
    }
}

static uint8_t s_ee_last;                       // $30 as last written

// ---- The chunky-to-planar register ($38): 8 longwords in, 8 out ----

static uint32_t s_c2p_in[8], s_c2p_out[8];
static int      s_c2p_write, s_c2p_read = -1;

static void c2p_convert(void) {
    memset(s_c2p_out, 0, sizeof(s_c2p_out));
    // pixel byte p (0-31: longword p / 4, its bytes high to low) bit b goes
    // to plane b's longword, bit 31 - p
    for (int p = 0; p < 32; p++) {
        uint8_t px = (uint8_t)(s_c2p_in[p >> 2] >> (8 * (3 - (p & 3))));
        for (int b = 0; b < 8; b++) {
            if (px & (1 << b)) {
                s_c2p_out[b] |= 1u << (31 - p);
            }
        }
    }
}

// ---- The drive ----

static int bcd(int v) {
    return (v / 10) << 4 | (v % 10);
}

static int from_bcd(int v) {
    return (v >> 4) * 10 + (v & 15);
}

// 3 BCD bytes mm ss ff in an LSN (MSF 00:02:00 is LSN 0)
static int msf_lsn(const uint8_t* p) {
    return (from_bcd(p[0]) * 60 + from_bcd(p[1])) * 75 + from_bcd(p[2]) - 150;
}

static void lsn_msf(int lsn, uint8_t* p, bool absolute) {
    if (absolute) {
        lsn += 150;
    }
    if (lsn < 0) {
        lsn = 0;
    }
    p[0] = (uint8_t)bcd(lsn / (60 * 75));
    p[1] = (uint8_t)bcd(lsn / 75 % 60);
    p[2] = (uint8_t)bcd(lsn % 75);
}

static void check_interrupt(void) {
    if (ak.intreq & ak.intena) {
        amiga_akiko_interrupt();
    }
}

static void set_status(uint32_t bits) {
    ak.intreq |= bits;
    check_interrupt();
}

static void make_toc(void) {
    ak.toc_points = 0;
    int n         = cd_tracks();
    if (!n) {
        return;
    }
    bool all_data = true;
    for (int t = 1; t <= n; t++) {
        all_data = all_data && !cd_track(t)->audio;
    }
    uint8_t ctrl = all_data ? 0x40 : 0x00;
    ak.toc[ak.toc_points++] = (toc_entry_t){0x01 | ctrl, 0xA0, 1 * 60 * 75 - 150};
    for (int t = 1; t <= n; t++) {
        ak.toc[ak.toc_points++] = (toc_entry_t){(uint8_t)(0x01 | (cd_track(t)->audio ? 0 : 0x40)), (uint8_t)bcd(t),
                                                cd_track(t)->start};
    }
    ak.toc[ak.toc_points++] = (toc_entry_t){0x01 | ctrl, 0xA1, n * 60 * 75 - 150};
    ak.toc[ak.toc_points++] = (toc_entry_t){0x01 | ctrl, 0xA2, cd_leadout()};
}

static bool can_return(void) {
    return ak.result_len == 0;
}

// The answer in result[0 .. len): its checksum after it, then to the RX ring
#ifdef AKIKO_DEBUG
static long dbg_lines;
#endif

static void start_return(int len) {
    if (!can_return() || len <= 0) {
        return;
    }
    uint8_t sum = 0xFF;
    for (int i = 0; i < len; i++) {
        sum -= ak.result[i];
    }
    ak.result[len++] = sum;
#ifdef AKIKO_DEBUG
    fprintf(stderr, "akiko: [%ld] answer ", dbg_lines / 312);
    for (int i = 0; i < len; i++) {
        fprintf(stderr, " %02x", ak.result[i]);
    }
    fprintf(stderr, "\n");
#endif
    ak.result_len    = len;
    ak.result_at     = 0;
    set_status(INT_DRIVERECV);
}

// RX DMA: the answer's bytes into the ring until rx_inx reaches rx_cmp
static void return_data(void) {
    if (!ak.result_len || !(ak.flags & FLAG_RXD) || ak.rx_inx == ak.rx_cmp || ak.rx_delay > 0) {
        return;
    }
    while (ak.result_at < ak.result_len) {
        ak.last_rx = ak.result[ak.result_at++];
        amiga_dma_write(ak.misc_base + ak.rx_inx, &ak.last_rx, 1);
        ak.rx_inx++;
        if (ak.rx_inx == ak.rx_cmp) {
            set_status(INT_RXDMADONE);
            break;
        }
    }
    if (ak.result_at == ak.result_len) {
        ak.result_len = ak.result_at = 0;
        ak.intreq &= ~INT_DRIVERECV;
        set_status(INT_DRIVEXMIT);
    }
}

static void audio_stop(void) {
    ak.playing        = 0;
    ak.paused         = false;
    s_audio_ring.want = -1;
}

static int command_multi(void) {
    int seek = msf_lsn(ak.cmd + 1);
    int end  = msf_lsn(ak.cmd + 4);
    if (ak.playing) {
        audio_stop();
    }
    ak.paused    = false;
    ak.speed     = (ak.cmd[8] & 0x40) ? 2 : 1;
    ak.result[0] = ak.cmd[0];
    ak.result[1] = 0;
    if (!ak.disc) {
        ak.result[1] = 1;
        return 2;
    }
    if (ak.cmd[7] & 0x80) {
        // read data from seek on
        int dist      = abs(ak.current - seek);
        ak.seek_delay = dist < 100 ? 1 : (dist / 1000 + 10 > 100 ? 100 : dist / 1000 + 10);
        ak.data_at    = seek;
        s_data_ring.want = seek;
        ak.result[1] |= 0x02;
    } else if (seek < 0) {
        ak.toc_counter = 0;                         // (MSF 0: read the TOC)
    } else {
        // play audio from seek to end (from a data track: the next track)
        ak.toc_counter = -1;
        ak.result[1]   = 0x42;
        int t          = cd_track_of(seek);
        if (t >= 1 && !cd_track(t)->audio) {
            t = cd_track_of(seek + 150);
            if (t >= 1 && !cd_track(t)->audio && t < cd_tracks()) {
                seek = cd_track(t + 1)->start;
                end  = t + 2 <= cd_tracks() ? cd_track(t + 2)->start : cd_leadout();
            }
        }
        if (seek >= cd_leadout()) {
            ak.audio_timeout = -3;
        } else {
            ak.playing       = 1;
            s_audio_ring.want = seek;
            ak.play_at       = seek;
            ak.play_end      = end > cd_leadout() ? cd_leadout() : end;
            ak.sample        = 0;
            ak.audio_buf_lsn = -1;
            ak.audio_timeout = 10;
        }
    }
    return 2;
}

static int command_subq(void) {
    ak.result[0] = ak.cmd[0];
    ak.result[1] = 0;
    uint8_t* d   = ak.result + 2;
    memset(d, 0, 13);
    if (ak.playing) {
        int lsn = ak.play_at;
        int t   = cd_track_of(lsn);
        if (t >= 1) {
            d[1] = cd_track(t)->audio ? 0x01 : 0x41;
            d[2] = (uint8_t)bcd(t);
            d[3] = 1;
            lsn_msf(lsn - cd_track(t)->start, d + 4, false);
            lsn_msf(lsn, d + 8, true);
        }
    }
    return 15;
}

static int command_status(void) {
    ak.result[0] = ak.cmd[0];
    ak.result[1] = (uint8_t)ak.door;
    memcpy(ak.result + 2, FIRMWARE, sizeof(FIRMWARE) - 1);
    make_toc();
    ak.initialized = 2;
    return 20;
}

static int toc_entry(void) {
    ak.result[0] = 6;
    if (!ak.toc_points) {
        ak.result[1]   = (uint8_t)(CDS_ERROR | ak.door);
        ak.toc_counter = -1;
        return 15;
    }
    const toc_entry_t* e = &ak.toc[ak.toc_counter / TOC_REPEAT];
    uint8_t*           d = ak.result + 2;
    memset(d, 0, 13);
    ak.result[1] = 0x0A;
    d[1]         = e->adr_ctrl;
    d[3]         = e->point;
    if (e->point == 0xA0 || e->point == 0xA1) {
        d[8] = (uint8_t)bcd((e->lsn + 150) / (60 * 75));
    } else {
        lsn_msf(e->lsn, d + 8, true);
    }
    // (the position in the lead-in where it's read)
    ak.result[6] = (uint8_t)bcd(99);
    ak.result[7] = (uint8_t)bcd(24 + ak.toc_counter / 75);
    ak.result[8] = (uint8_t)bcd(ak.toc_counter % 75);
    ak.toc_counter++;
    if (ak.toc_counter / TOC_REPEAT >= ak.toc_points) {
        ak.toc_counter = -1;
    }
    return 15;
}

static int play_notify(int status) {
    ak.result[0] = 4;
    ak.result[1] = (uint8_t)((status < 0 ? CDS_ERROR : status == 0 ? (CDS_PLAYING | 2) : 0) | ak.door);
    return 2;
}

static void run_command(void) {
#ifdef AKIKO_DEBUG
    fprintf(stderr, "akiko: [%ld] command", dbg_lines / 312);
    for (int i = 0; i <= ak.cmd_len; i++) {
        fprintf(stderr, " %02x", ak.cmd[i]);
    }
    fprintf(stderr, "\n");
#endif
    ak.cmd_len    = 0;
    ak.cmd_active = 0;
    memset(ak.result, 0, sizeof(ak.result));
    if (ak.checksum_error || ak.unknown_command) {
        ak.result[0] = (uint8_t)((ak.cmd[0] & 0xF0) | 5);
        ak.result[1] = (uint8_t)((ak.checksum_error ? ERR_CHECKSUM : ERR_BADCOMMAND) | ak.door);
        start_return(2);
        return;
    }
    int len = 0;
    switch (ak.cmd[0] & 0x0F) {
    case 0:                                     // nothing
        ak.result[0] = ak.cmd[0];
        len          = 1;
        break;
    case 1:                                     // stop
        ak.result[0] = ak.cmd[0];
        ak.result[1] = ak.disc ? 0 : (uint8_t)(ERR_NODISK | ak.door);
        ak.audio_timeout = 0;
        audio_stop();
        len = 2;
        break;
    case 2:                                     // pause
    case 3:                                     // and on again
        ak.audio_timeout = 0;
        ak.toc_counter   = (ak.cmd[0] & 0x0F) == 2 ? -1 : ak.toc_counter;
        ak.result[0]     = ak.cmd[0];
        ak.result[1]     = ak.disc ? (uint8_t)((ak.playing ? CDS_PLAYING : 0) | ak.door) : (uint8_t)(ERR_NODISK | ak.door);
        ak.paused        = (ak.cmd[0] & 0x0F) == 2;
        len              = 2;
        break;
    case 4:
        len = command_multi();
        break;
    case 5:                                     // the LED
        ak.led = ak.cmd[1] & 1;
        if (ak.cmd[1] & 0x80) {
            ak.result[0] = ak.cmd[0];
            ak.result[1] = (uint8_t)ak.led;
            len          = 2;
        }
        break;
    case 6:
        len = command_subq();
        break;
    case 7:
        len = command_status();
        break;
    default:
        break;
    }
    if (len == 0) {
        set_status(INT_DRIVEXMIT);
        return;
    }
    start_return(len);
}

static void add_command_byte(uint8_t b) {
    ak.cmd[ak.cmd_len++] = b;
    int len              = s_command_len[ak.cmd[0] & 0x0F];
    ak.checksum_error = ak.unknown_command = false;
    if (len < 0) {
        ak.unknown_command = true;
        ak.cmd_active      = 1;
        return;
    }
    if (ak.cmd_len < len + 1) {
        return;
    }
    uint8_t sum = 0;
    for (int i = 0; i < len + 1; i++) {
        sum += ak.cmd[i];
    }
    ak.checksum_error = sum != 0xFF;
    ak.cmd_active     = 1;
    ak.cmd_len        = len;
}

static bool can_send(void) {
    return ak.initialized && !ak.cmd_active && !ak.result_len;
}

// TX DMA: a command byte from the ring a line
static void take_command(void) {
    if (!(ak.flags & FLAG_TXD) || (ak.flags & FLAG_ENABLE) || ak.tx_inx == ak.tx_cmp || ak.tx_delay > 0 ||
        !can_send()) {
        return;
    }
    uint8_t b;
    amiga_dma_read(ak.misc_base + 0x200 + ak.tx_inx, &b, 1);
    add_command_byte(b);
    ak.tx_inx++;
    if (ak.tx_inx == ak.tx_cmp) {
        set_status(INT_TXDMADONE);
    }
}

// A data sector into the highest empty slot
static void read_sector(void) {
    if (!(ak.flags & FLAG_ENABLE) || !ak.pbx || !(ak.flags & FLAG_PBX) || ak.data_at < 0 || !ak.disc) {
        return;
    }
    int slot = 15;
    while (slot >= 0 && !(ak.pbx & (1u << slot))) {
        slot--;
    }
    int lsn    = ak.current = ak.data_at + ak.sector_counter;
    s_data_ring.want = lsn;
    static uint8_t raw[CD_AUDIO_BYTES];
    if (!ring_take(&s_data_ring, lsn, raw + 16)) {
        return;                                 // (not read yet, or not a data sector: waits)
    }
    // the raw sector: its header (sync bytes: a counter), then the sector
    // as the reader gave it
    int track = cd_track_of(lsn);
    memset(raw, 0, 16);
    raw[3] = (uint8_t)(ak.sector_counter & 31);
    lsn_msf(lsn, raw + 12, true);
    raw[15] = track && cd_track(track)->mode2 ? 2 : 1;
    uint32_t at = ak.data_base + (uint32_t)slot * 4096;
#ifdef AKIKO_DEBUG
    fprintf(stderr, "akiko: [%ld] sector %d mode %d slot %d: %02x %02x %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x\n",
            dbg_lines / 312, lsn, raw[15], slot, raw[16], raw[17], raw[18], raw[19], raw[20], raw[21], raw[22], raw[23],
            raw[24], raw[25], raw[26], raw[27]);
#endif
    amiga_dma_write(at, raw, CD_AUDIO_BYTES);
    static const uint8_t zeros[146];
    amiga_dma_write(at + 0xC00, zeros, sizeof(zeros));
    ak.pbx &= ~(1u << slot);
    set_status(INT_PBX);
    ak.sector_counter++;
}

// The drive tells of its disc by itself (0x0A) once, after power-on. A reset
// of the CD32 is not one of the drive: it has its disc still and says nothing.
// cd.device then reads the TOC while it starts, and waits for it: the status
// in between ends that wait. cdstrap needs the TOC at its first look, for a
// disc with the CDTV trademark: it restarts the CD32 (ColdReboot()) when it
// sees such a disc after its animation began, and once more for every time
// the disc came late.
static bool s_status_told;

// Another disc while the CD32 runs (akiko_change()): the lid is open for
// CHANGE_LINES, then the disc that waits is in. The drive tells of both, to
// a cd.device that runs; one that is starting asks by itself.
#define CHANGE_LINES (312 * 50)
static int  s_change_wait;          // lines until the lid closes (0: it is closed)
static bool s_change_disc;          // a disc waits (false: the drive stays empty)
static bool s_status_due;           // the drive must tell of its disc, or of none

static void lid_tick(void) {
    if (s_change_wait > 0 && --s_change_wait == 0) {
        ak.disc = s_change_disc;
        make_toc();
        s_status_due = ak.disc && ak.initialized == 2;
    }
}

static void handler(bool sector_tick) {
    lid_tick();
    if (ak.result_len) {
        return;
    }
    if (!ak.initialized) {
        // the first answer after power-on, with a disc in: its status
        if (ak.disc && !s_status_told) {
            ak.result[0] = 0x0A;
            ak.result[1] = 0x01;
            start_return(2);
            s_status_told = true;
        }
        ak.initialized = 1;
        return;
    }
    if (ak.initialized < 2) {
        return;
    }
    if (s_status_due) {
        ak.result[0] = 0x0A;
        ak.result[1] = ak.disc ? 0x01 : 0x00;
        start_return(2);
        s_status_due = false;
        return;
    }
    if (ak.audio_timeout > 1) {
        ak.audio_timeout--;
    }
    if (ak.audio_timeout == 1) {
        ak.playing = 2;
        start_return(play_notify(0));
        ak.audio_timeout = 0;
    }
    if (ak.audio_timeout == -1) {
        ak.audio_timeout = ak.playing ? -2 : 0;
        audio_stop();
    }
    if (ak.audio_timeout == -2 && can_return()) {
        start_return(play_notify(1));
        ak.audio_timeout = 0;
    }
    if (ak.audio_timeout == -3 && can_return()) {
        start_return(play_notify(-1));
        ak.audio_timeout = 0;
    }
    if (ak.toc_counter >= 0 && !ak.cmd_active && sector_tick && can_return()) {
        start_return(toc_entry());
    }
}

static void internal(void) {
    return_data();
    take_command();
    if (ak.cmd_active > 0 && --ak.cmd_active == 0) {
        run_command();
    }
}

// ---- The hooks ----

static uint32_t byte_of(uint32_t v, uint32_t a) {
    return (v >> (8 * (3 - (a & 3)))) & 0xFF;
}

static void put_byte_of(uint32_t* r, uint32_t a, uint8_t v) {
    int sh = 8 * (3 - (int)(a & 3));
    *r     = (*r & ~(0xFFu << sh)) | ((uint32_t)v << sh);
}

static uint8_t akiko_read8(uint32_t a) {
    a &= 0xFFFF;
    if (a >= 0x8000) {
        return 0;
    }
    a &= 0x3F;
    uint8_t v = 0;
    switch (a) {
    case 0x00: return 0xC0;
    case 0x01: case 0x02: return 0xCA;
    case 0x03: return 0xFE;
    case 0x30:
        return (uint8_t)(((ee.scl ? 0x80 : 0) | ((ee.sda && ee.out) ? 0x40 : 0)) | (s_ee_last & 0x3F));
    case 0x32: return ee.dir;
    case 0x38: case 0x39: case 0x3A: case 0x3B:
        if (s_c2p_read < 0) {
            c2p_convert();
            s_c2p_read = 0;
        }
        s_c2p_write = 0;
        v           = (uint8_t)byte_of(s_c2p_out[s_c2p_read], a);
        s_c2p_read  = (s_c2p_read + 1) & 7;     // (each access moves on)
        return v;
    case 0x04: case 0x05: case 0x06: case 0x07: v = (uint8_t)byte_of(ak.intreq, a); break;
    case 0x08: case 0x09: case 0x0A: case 0x0B:
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: v = (uint8_t)byte_of(ak.intena, a); break;
    case 0x10: case 0x14: case 0x18: case 0x1C: v = ak.subcode_offset; break;
    case 0x11: case 0x15: case 0x19: case 0x1D: v = ak.tx_inx; break;
    case 0x12: case 0x16: case 0x1A: case 0x1E: v = ak.rx_inx; break;
    case 0x20: case 0x21: v = (uint8_t)byte_of(ak.pbx, a + 2); break;
    case 0x24: case 0x25: case 0x26: case 0x27: v = (uint8_t)byte_of(ak.flags, a); break;
    case 0x28:
        if (!(ak.flags & FLAG_RXD) && ak.result_at < ak.result_len) {
            ak.last_rx = ak.result[ak.result_at++];
            if (ak.result_at == ak.result_len) {
                ak.intreq &= ~INT_DRIVERECV;
                ak.result_len = ak.result_at = 0;
                set_status(INT_DRIVEXMIT);
            }
        } else {
            ak.intreq &= ~INT_DRIVERECV;
        }
        v = ak.last_rx;
        break;
    default: break;
    }
    internal();
    return v;
}

static void akiko_write8(uint32_t a, uint8_t v) {
    a &= 0xFFFF;
    if (a >= 0x8000) {
        return;
    }
    a &= 0x3F;
    uint32_t old;
    switch (a) {
    case 0x30:
        s_ee_last = v;
        ee_lines(v);
        return;
    case 0x32:
        ee.dir = v;
        ee_lines(s_ee_last);
        return;
    case 0x38: case 0x39: case 0x3A: case 0x3B:
        // (bytes as a longword's: the lowest first, the highest moves on)
        if (a == 0x3B) {
            s_c2p_in[s_c2p_write] = 0;
        }
        put_byte_of(&s_c2p_in[s_c2p_write], a, v);
        if (a == 0x38) {
            s_c2p_write = (s_c2p_write + 1) & 7;
        }
        s_c2p_read = -1;
        return;
    case 0x08: case 0x09: case 0x0A: case 0x0B:
        put_byte_of(&ak.intena, a, v);
        ak.intena &= 0xFF000000u;
        break;
    case 0x10: case 0x11: case 0x12: case 0x13:
        put_byte_of(&ak.data_base, a, v);
        ak.data_base &= 0x00FFF000u;
        break;
    case 0x14: case 0x15: case 0x16: case 0x17:
        put_byte_of(&ak.misc_base, a, v);
        ak.misc_base &= 0x00FFFC00u;
        break;
    case 0x18:
        ak.intreq &= ~INT_SUBCODE;
        break;
    case 0x1D:
        ak.intreq &= ~INT_TXDMADONE;
        ak.tx_cmp   = v;
        ak.tx_delay = 3;
        break;
    case 0x1F:
        ak.intreq &= ~INT_RXDMADONE;
        ak.rx_cmp   = v;
        ak.rx_delay = 3;
        break;
    case 0x20: case 0x21:
        old = ak.pbx;
        put_byte_of(&ak.pbx, a + 2, v);
        ak.pbx = (ak.pbx | old) & 0xFFFF;
        if (!(ak.flags & FLAG_PBX)) {
            ak.pbx = 0;
        }
        ak.intreq &= ~INT_PBX;
        break;
    case 0x24: case 0x25: case 0x26: case 0x27:
        old = ak.flags;
        put_byte_of(&ak.flags, a, v);
        if ((ak.flags & FLAG_ENABLE) && !(old & FLAG_ENABLE)) {
            ak.sector_counter = 0;
            ak.intreq &= ~INT_OVERFLOW;
        }
        if (!(ak.flags & FLAG_PBX)) {
            ak.pbx = 0;
        }
        ak.flags &= 0xFF800000u;
        break;
    case 0x28:
        if (!(ak.flags & FLAG_TXD)) {
            ak.intreq &= ~INT_DRIVEXMIT;
            if (can_send()) {
                add_command_byte(v);
                if (can_send()) {
                    set_status(INT_DRIVEXMIT);
                }
            }
        }
        break;
    default:
        break;
    }
    internal();
}

// Words: the high byte first (a longword is two words). The C2P register
// moves on after a longword's (or a word's) low half at $3A.
static uint16_t akiko_read16(uint32_t a) {
    uint32_t r = a & 0x3F;
    if (r >= 0x38 && r < 0x3C && (a & 0xFFFF) < 0x8000) {
        if (s_c2p_read < 0) {
            c2p_convert();
            s_c2p_read = 0;
        }
        s_c2p_write = 0;
        uint16_t v  = (uint16_t)(s_c2p_out[s_c2p_read] >> (r == 0x38 ? 16 : 0));
        if (r == 0x3A) {
            s_c2p_read = (s_c2p_read + 1) & 7;
        }
        return v;
    }
    uint16_t hi = akiko_read8(a);
    return (uint16_t)(hi << 8 | akiko_read8(a + 1));
}

static void akiko_write16(uint32_t a, uint16_t v) {
    uint32_t r = a & 0x3F;
    if (r >= 0x38 && r < 0x3C && (a & 0xFFFF) < 0x8000) {
        if (r == 0x38) {
            s_c2p_in[s_c2p_write] = (s_c2p_in[s_c2p_write] & 0xFFFF) | (uint32_t)v << 16;
        } else {
            s_c2p_in[s_c2p_write] = (s_c2p_in[s_c2p_write] & 0xFFFF0000u) | v;
            s_c2p_write           = (s_c2p_write + 1) & 7;
        }
        s_c2p_read = -1;
        return;
    }
    akiko_write8(a, (uint8_t)(v >> 8));
    akiko_write8(a + 1, (uint8_t)v);
}

// A sector's subcode into the double buffer at base + $100 (as WinUAE: the
// 96 symbols, then $FFFF0000; the offset register says which half): R-W
// from the .cdg, Q made here (the track, index 1, the times, its CRC)
static void send_subcode(int lsn, const uint8_t* rw) {
    uint8_t q[12], out[CD_SUB_BYTES + 4];
    int     track = cd_track_of(lsn);
    q[0]          = 0x01;                       // audio, ADR 1: the position
    q[1]          = (uint8_t)bcd(track);
    q[2]          = 0x01;
    lsn_msf(track ? lsn - cd_track(track)->start : 0, q + 3, false);
    q[6] = 0;
    lsn_msf(lsn, q + 7, true);
    uint16_t crc = 0;                           // CRC-16-CCITT, stored inverted
    for (int i = 0; i < 10; i++) {
        crc ^= (uint16_t)(q[i] << 8);
        for (int b = 0; b < 8; b++) {
            crc = (uint16_t)(crc & 0x8000 ? crc << 1 ^ 0x1021 : crc << 1);
        }
    }
    q[10] = (uint8_t)(~crc >> 8);
    q[11] = (uint8_t)~crc;
    for (int i = 0; i < CD_SUB_BYTES; i++) {
        out[i] = (uint8_t)((rw[i] & 0x3F) | ((q[i / 8] >> (7 - i % 8)) & 1) << 6);
    }
    out[96] = out[97] = 0xFF;
    out[98] = out[99] = 0x00;
    ak.subcode_offset = ak.subcode_offset >= 128 ? 0 : 128;
    amiga_dma_write(ak.misc_base + 0x100 + ak.subcode_offset, out, sizeof(out));
    ak.subcode_offset += 100;
    set_status(INT_SUBCODE);
}

static void akiko_line(void) {
#ifdef AKIKO_DEBUG
    dbg_lines++;
#endif
    if (s_sub_wait > 0) {
        s_sub_wait--;
    }
    if (!ak.playing) {
        s_sub_count = 0;
        s_sub_next  = -1;
    } else if (s_sub_count && !s_sub_wait && (ak.flags & FLAG_SUBCODE)) {
        send_subcode(s_sub_lsn[s_sub_first], s_sub[s_sub_first]);
        s_sub_first = (s_sub_first + 1) % SUB_QUEUE;
        s_sub_count--;
        s_sub_wait = SUB_GAP;
    }
    bool tick = false;
    ak.sector_acc += 75 * (ak.speed ? ak.speed : 1);
    if (ak.sector_acc >= LINES_A_SECOND) {
        ak.sector_acc -= LINES_A_SECOND;
        tick = true;
        if (ak.seek_delay > 0) {
            ak.seek_delay--;
        } else {
            read_sector();
        }
    }
    if (ak.tx_delay > 0) {
        ak.tx_delay--;
    }
    if (ak.rx_delay > 0) {
        ak.rx_delay--;
    }
    internal();
    handler(tick);
    check_interrupt();
    if (!s_async) {
        akiko_service();                        // (the PC: the reader in step)
    }
}

static void akiko_audio(int32_t* l, int32_t* r) {
    if (ak.playing == 0 || ak.paused) {
        return;
    }
    if (ak.play_at >= ak.play_end) {
        if (ak.audio_timeout == 0 || ak.audio_timeout > 1) {
            ak.audio_timeout = -1;              // (the end: told at the next line)
        }
        return;
    }
    if (ak.audio_buf_lsn != ak.play_at) {
        static uint8_t sector[CD_AUDIO_BYTES + CD_SUB_BYTES];
        s_audio_ring.want = ak.play_at;
        if (!ring_take(&s_audio_ring, ak.play_at, sector)) {
            memset(sector, 0, sizeof(sector));  // (not read in time: silence)
        }
        memcpy(ak.audio_buf, sector, CD_AUDIO_BYTES);
        // its subcode: sent by the next lines
        if (ak.play_at != s_sub_next) {
            for (int i = SUB_LEAD; i > 0; i--) {
                queue_subcode(ak.play_at - i, NULL);
            }
        }
        queue_subcode(ak.play_at, sector + CD_AUDIO_BYTES);
        s_sub_next       = ak.play_at + 1;
        ak.audio_buf_lsn = ak.play_at;
    }
    const uint8_t* p = ak.audio_buf + ak.sample * 4;
    *l += (int16_t)(p[0] | p[1] << 8);
    *r += (int16_t)(p[2] | p[3] << 8);
    if (++ak.sample == CD_AUDIO_BYTES / 4) {
        ak.sample = 0;
        ak.play_at++;
    }
}

static void akiko_reset(void) {
#ifdef AKIKO_DEBUG
    fprintf(stderr, "akiko: reset\n");
#endif
    bool disc = ak.disc;
    memset(&ak, 0, sizeof(ak));
    ak.disc          = disc;
    ak.door          = 1;
    ak.data_at       = -1;
    ak.toc_counter   = -1;
    ak.audio_buf_lsn = -1;
    ak.speed         = 1;
    ee.dir           = 0;
    ee.scl = ee.sda = ee.out = true;
    ee.st                    = EE_IDLE;
    s_ee_last                = 0;
    s_c2p_write              = 0;
    s_c2p_read               = -1;
    s_data_ring.want = s_audio_ring.want = -1;
    s_sub_count = s_sub_wait = 0;
    s_sub_next                           = -1;
    s_status_due                         = false;   // (cd.device starts again and asks)
}

// ---- Save states ----
//
// The drive, the CD's music where it plays, the NVRAM's I2C lines and the
// chunky-to-planar register: a version, then the blocks below. The NVRAM's
// bytes are not in it: they stay as the card has them (as the CD32's
// battery-less EEPROM keeps them through a reset). Nor the disc: the app
// puts the same one in (its name in the app's state). The sectors read
// ahead are the disc's, kept: the reader goes on from the sectors the
// drive wanted last.

#define STATE_VERSION 1

typedef struct {
    uint8_t  dir, scl, sda, out, st, nack, first, sh;
    int32_t  bit;
    uint16_t addr;
    uint8_t  ee_last, pad;
    uint32_t c2p_in[8], c2p_out[8];
    int32_t  c2p_write, c2p_read;
    int32_t  data_want, audio_want;     // the reader's next sectors
} akiko_lines_t;

static size_t akiko_state_size(void) {
    return 4 + sizeof(ak) + sizeof(akiko_lines_t);
}

static void akiko_state_save(uint8_t* buf) {
    const uint32_t version = STATE_VERSION;
    akiko_lines_t  l;
    memset(&l, 0, sizeof(l));
    l.dir       = ee.dir;
    l.scl       = ee.scl;
    l.sda       = ee.sda;
    l.out       = ee.out;
    l.st        = (uint8_t)ee.st;
    l.nack      = ee.nack;
    l.first     = ee.first;
    l.sh        = ee.sh;
    l.bit       = ee.bit;
    l.addr      = ee.addr;
    l.ee_last   = s_ee_last;
    l.c2p_write = s_c2p_write;
    l.c2p_read  = s_c2p_read;
    l.data_want = s_data_ring.want;
    l.audio_want = s_audio_ring.want;
    memcpy(l.c2p_in, s_c2p_in, sizeof(l.c2p_in));
    memcpy(l.c2p_out, s_c2p_out, sizeof(l.c2p_out));
    memcpy(buf, &version, 4);
    memcpy(buf + 4, &ak, sizeof(ak));
    memcpy(buf + 4 + sizeof(ak), &l, sizeof(l));
}

static bool akiko_state_load(const uint8_t* buf, size_t len) {
    uint32_t version;
    if (len != akiko_state_size()) {
        return false;
    }
    memcpy(&version, buf, 4);
    akiko_lines_t l;
    memcpy(&l, buf + 4 + sizeof(ak), sizeof(l));
    if (version != STATE_VERSION || l.st > EE_READ || l.c2p_write < 0 || l.c2p_write > 8 || l.c2p_read < -1 ||
        l.c2p_read > 8) {
        return false;
    }
    const bool disc = ak.disc;
    memcpy(&ak, buf + 4, sizeof(ak));
    if (ak.disc != disc) {
        // (a state with a disc into an empty drive, or the other way round)
        ak.disc = disc;
        akiko_reset();
        return false;
    }
    ee.dir      = l.dir;
    ee.scl      = l.scl;
    ee.sda      = l.sda;
    ee.out      = l.out;
    ee.st       = l.st;
    ee.nack     = l.nack;
    ee.first    = l.first;
    ee.sh       = l.sh;
    ee.bit      = l.bit;
    ee.addr     = (uint16_t)(l.addr & 0x3FF);
    s_ee_last   = l.ee_last;
    s_c2p_write = l.c2p_write;
    s_c2p_read  = l.c2p_read;
    memcpy(s_c2p_in, l.c2p_in, sizeof(s_c2p_in));
    memcpy(s_c2p_out, l.c2p_out, sizeof(s_c2p_out));
    // The reader goes on where it was: the sectors it has read ahead are
    // the disc's (or read again)
    s_data_ring.want  = l.data_want < -1 ? -1 : l.data_want;
    s_audio_ring.want = l.audio_want < -1 ? -1 : l.audio_want;
    if (!s_async) {
        // (the PC: the reader in step reads ahead as it had, before the
        // music's next sector is due; on the badge its task does that)
        akiko_service();
        akiko_service();
    }
    s_status_told = ak.initialized > 0;
    return true;
}

static bool open_disc(const char* path) {
    s_data_ring.want = s_audio_ring.want = -1;
    cd_close();
    return path && cd_open(path) && ring_alloc(&s_data_ring) && ring_alloc(&s_audio_ring);
}

bool akiko_insert(const char* path) {
    ak.disc       = open_disc(path);
    s_status_told = false;
    s_change_wait = 0;
    s_status_due  = false;
    return ak.disc;
}

bool akiko_change(const char* path) {
    audio_stop();
    ak.audio_timeout = 0;
    ak.toc_counter   = -1;
    ak.toc_points    = 0;
    ak.data_at       = -1;
    s_sub_count      = 0;
    s_sub_next       = -1;
    ak.disc          = false;
    s_change_disc    = open_disc(path);
    s_change_wait    = s_change_disc ? CHANGE_LINES : 0;
    s_status_due     = ak.initialized == 2;
    return !path || s_change_disc;
}

const amiga_akiko_t* akiko_hooks(void) {
    static const amiga_akiko_t hooks = {
        .read16  = akiko_read16,
        .write16 = akiko_write16,
        .read8   = akiko_read8,
        .write8  = akiko_write8,
        .line    = akiko_line,
        .audio   = akiko_audio,
        .reset   = akiko_reset,
        .state_size = akiko_state_size,
        .state_save = akiko_state_save,
        .state_load = akiko_state_load,
    };
    return &hooks;
}
