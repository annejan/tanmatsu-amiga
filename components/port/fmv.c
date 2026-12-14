// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CD32's FMV card (see fmv.h): a Zorro II board of 1 MB. From its start:
//
//   $00000  its ROM (256 KB; the core maps it)
//   $40000  the control register: the chips' interrupt lines, video on, mute
//   $50000  the L64111: MPEG sound (layer II), 32 registers
//   $60000  the CL450's data: the video's bytes
//   $70000  the CL450: MPEG-1 video, its registers and commands
//   $80000  the CL450's RAM (512 KB; the core maps it)
//
// The driver in the ROM (cd32mpeg.device) splits a disc's MPEG stream: the
// sound's packets go to the L64111 a word at a time, the video's to the
// CL450, each told before with a NewPacket command. The L64111 here finds
// the sound's packets and their frames in what it gets (a byte at a time:
// WinUAE's, 128 bytes at a time, loses a frame whose header two packets
// share) and decodes each frame when it is whole; its registers count the
// frames in and played. The CL450 collects up to 64 KB,
// which the decoder takes when it has room; a picture shows every second
// field. The card's picture is the screen where the Amiga's has colour 0.
//
// What the registers and the commands do follows WinUAE's cd32_fmv.cpp
// (Toni Wilen), as described there; the code here is written for esp32ami.
// The decoder is pl_mpeg (Dominic Szablewski, MIT) in place of WinUAE's
// libmpeg2 and kjmp2.

#include "fmv.h"

#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_timer.h"
#define NOW_US()            esp_timer_get_time()
#include "esp_heap_caps.h"
#define BIG_ALLOC(n)        heap_caps_malloc((n), MALLOC_CAP_SPIRAM)
#define PLM_MALLOC(sz)      heap_caps_malloc((sz), MALLOC_CAP_SPIRAM)
#define PLM_FREE(p)         heap_caps_free(p)
#define PLM_REALLOC(p, sz)  heap_caps_realloc((p), (sz), MALLOC_CAP_SPIRAM)
#else
#define BIG_ALLOC(n)        malloc(n)
#define NOW_US()            0
#endif

#define PLM_NO_STDIO
#define PL_MPEG_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "pl_mpeg.h"
#pragma GCC diagnostic pop

#define ROM_BYTES       0x40000
#define RAM_BYTES       0x80000
#define BANK_MASK       0xF0000u
#define IO_BASE         0x40000u
#define L64111_BASE     0x50000u
#define CL450_DATA      0x60000u
#define CL450_BASE      0x70000u

#ifdef FMV_DEBUG
#include <stdio.h>
#define DBG(...) fprintf(stderr, "fmv: " __VA_ARGS__)
#else
#define DBG(...) ((void)0)
#endif

#define LOAD(v)         __atomic_load_n(&(v), __ATOMIC_ACQUIRE)
#define STORE(v, x)     __atomic_store_n(&(v), (x), __ATOMIC_RELEASE)

static const uint8_t* s_rom;
static uint32_t       s_n_late, s_n_dry; // (fmv_counts())
static uint32_t       s_us_sound, s_us_convert;
static uint8_t*       s_ram;            // (words in the host's order)
static bool           s_async;

// ---- The control register ----

#define IO_CL450_IRQ    0x8000          // read: the chips' interrupt lines (0: asks)
#define IO_L64111_IRQ   0x4000
#define IO_CL450_FIFO   0x0800
#define IO_CL450_VIDEO  0x4000          // written: the card's picture on
#define IO_L64111_MUTE  0x0200

static uint16_t s_io;

// ---- The L64111: MPEG sound ----

enum {
    A_DATA, A_CONTROL1, A_CONTROL2, A_CONTROL3, A_INT1, A_INT2, A_TCR, A_TORH, A_TORL, A_PARAM1, A_PARAM2, A_PARAM3,
    A_PRESENT1, A_PRESENT2, A_PRESENT3, A_PRESENT4, A_PRESENT5, A_FIFO, A_CB_STATUS, A_CB_WRITE, A_CB_READ
};

// INT2's bits
#define PTS_AVAILABLE   0x20
#define SYNC_AUD        0x10
#define SYNC_SYS        0x08
#define FRAME_DETECT_IN 0x04
#define NEW_FRAME_S     0x01

#define A_SLOTS         64              // the channel buffer's frames (layer II)
#define A_SAMPLES       1152            // a frame's, each channel
// Frames ready before the sound starts: the stream's packets bring them
// in bursts (a sector's 3 or 4), and its multiplexer may send them up to
// its audio buffer (4 KB, 6 frames) early or late: 4 ran dry a few lines
// before the next burst
#define A_START         8
#define A_FRAME_MAX     2048            // a frame's bytes at most

// The parser of what the driver sends
enum { AU_SCAN, AU_LENGTH, AU_SKIP, AU_HEADER, AU_HEADER_SKIP, AU_PTS, AU_DATA };

static struct {
    uint16_t regs[32];
    uint16_t mask[2], status[2];
    int      state;                     // AU_*
    uint32_t scan;                      // the last 4 bytes (a start code)
    uint8_t  marker;                    // the packet's stream
    int      count, left, after;
    int      remaining;                 // the packet's bytes still to come
    uint8_t  pts[5];
    int      pts_got;
    int      head_detect, frame_detect;
    uint8_t  head[4];                   // the sound stream's last 4 bytes (a frame's header)
    int      head_got;
    int      frame_cnt, frame_size;     // the frame being collected
    uint8_t  frame[A_FRAME_MAX];
    bool     ready[A_SLOTS];
    bool     playing;
    int      play_pos;
} au;

// The channel buffer's frames as they came (the emulator's side) and
// decoded (fmv_sound_service(): a task of the host's, or the emulator when
// a frame's turn to play comes). s_snd_q: the slots to decode, in order.
static uint8_t (*s_raw)[A_FRAME_MAX];
static uint16_t s_raw_len[A_SLOTS];
static int16_t (*s_pcm)[A_SAMPLES * 2];
static volatile uint8_t  s_pcm_ok[A_SLOTS];         // the slot's frame is decoded
static uint8_t           s_snd_q[A_SLOTS];
static volatile uint32_t s_snd_w, s_snd_r;          // (free running)
static const int16_t*    s_play;                    // the samples of the frame that plays
static const int16_t     s_silence[A_SAMPLES * 2];
static plm_buffer_t* s_abuf;
static plm_audio_t*  s_adec;

static bool au_asks(void) {
    return (au.status[0] & au.mask[0]) || (((au.status[1] << 1) | (au.status[1] >> 7)) & au.mask[1]);
}

static void au_set_status(int num, uint16_t bits) {
    au.status[num - 1] |= bits;
    if (au_asks()) {
        amiga_akiko_interrupt();
    }
}

// A whole frame: its samples into its slot of the channel buffer
// The slot's frame into its samples
static void au_decode(int slot) {
    const uint8_t* frame = s_raw[slot];
    int16_t*       out   = s_pcm[slot];
    // (each frame by itself: what the decoder left of the one before goes;
    // and with its own header: an encoder may change a frame's stereo mode,
    // which pl_mpeg takes for a lost sync)
    plm_buffer_rewind(s_abuf);
    s_adec->has_header = FALSE;
    plm_buffer_write(s_abuf, (uint8_t*)frame, s_raw_len[slot]);
    plm_samples_t* s = plm_audio_decode(s_adec);
    if (!s) {
        DBG("sound frame not decoded: %d bytes, %02x %02x %02x %02x\n", s_raw_len[slot], frame[0], frame[1], frame[2],
            frame[3]);
        plm_audio_rewind(s_adec);       // (not a frame it knows: silence)
        memset(out, 0, sizeof(*s_pcm));
        return;
    }
    for (int i = 0; i < A_SAMPLES * 2; i++) {
        int v    = (int)(s->interleaved[i] * 32767.0f);
        out[i] = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
    }
}

int fmv_sound_service(void) {
    if (!s_adec) {
        return 0;
    }
    int      n = 0;
    uint32_t w = LOAD(s_snd_w), rd = s_snd_r;
    for (; rd != w; rd++, n++) {
        const int     slot = s_snd_q[rd % A_SLOTS];
        const int64_t t0   = NOW_US();
        au_decode(slot);
        s_us_sound += (uint32_t)(NOW_US() - t0);
        STORE(s_pcm_ok[slot], 1);
        STORE(s_snd_r, rd + 1);
    }
    return n;
}

// A frame's header (MPEG-1 layer II only): its length, and the registers of it
static bool au_frame_header(const uint8_t* h) {
    static const int rates[16] = {-1, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, -1};
    static const int freqs[4]  = {44100, 48000, 32000, 0};
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0 || ((h[1] >> 3) & 3) != 3 || 4 - ((h[1] >> 1) & 3) != 2) {
        return false;
    }
    int rate = rates[(h[2] >> 4) & 15] * 1000;
    int freq = freqs[(h[2] >> 2) & 3];
    if (rate <= 0 || !freq) {
        return false;
    }
    au.frame_size = 144 * rate / freq + ((h[2] >> 1) & 1);
    if (au.frame_size > A_FRAME_MAX) {
        au.frame_size = 0;
        return false;
    }
    au.frame_detect++;
    au.regs[A_PARAM1] = ((h[1] << 4) | (h[2] >> 4)) & 0xFF;
    au.regs[A_PARAM2] = ((h[2] << 4) | (h[3] >> 4)) & 0xFF;
    au.regs[A_PARAM3] = (h[3] << 4) & 0xFF;
    au_set_status(2, FRAME_DETECT_IN | (au.frame_detect == 3 ? SYNC_AUD : 0));
    return true;
}

// A byte of the sound's stream: the frames in it, each decoded when whole.
// A frame's header may come in pieces (the end of one packet, the start of
// the next): the last 4 bytes are looked at as one.
static void au_stream_byte(uint8_t b) {
    if (au.frame_size) {
        au.frame[au.frame_cnt++] = b;
        if (au.frame_cnt == au.frame_size) {
            int slot = au.regs[A_CB_WRITE] & (A_SLOTS - 1);
            if (au.ready[slot]) {
                DBG("sound frame over one not played: slot %d\n", slot);
            }
            STORE(s_pcm_ok[slot], 0);
            memcpy(s_raw[slot], au.frame, (size_t)au.frame_size);
            s_raw_len[slot] = (uint16_t)au.frame_size;
            au.ready[slot]  = true;
            if (s_snd_w - LOAD(s_snd_r) < A_SLOTS) {
                s_snd_q[s_snd_w % A_SLOTS] = (uint8_t)slot;
                STORE(s_snd_w, s_snd_w + 1);
            }
            au.frame_size  = 0;
            au.frame_cnt   = 0;
            au_set_status(2, NEW_FRAME_S);
            au.regs[A_CB_WRITE] = (uint16_t)((slot + 1) & (A_SLOTS - 1));
            au.regs[A_CB_STATUS]++;
        }
        return;
    }
    memmove(au.head, au.head + 1, 3);
    au.head[3] = b;
    if (au.head_got < 4) {
        au.head_got++;
    }
    if (au.head_got == 4 && au_frame_header(au.head)) {
        memcpy(au.frame, au.head, 4);
        au.frame_cnt = 4;
        au.head_got  = 0;
    }
}

static void au_init(void) {
    au.head_detect = au.frame_detect = 0;
    au.frame_cnt = au.frame_size = 0;
    au.head_got  = 0;
    au.state     = AU_SCAN;
    au.scan      = 0xFFFFFFFFu;
    au.remaining = 0;
}

static void au_reset(void) {
    memset(&au, 0, sizeof(au));
    au.regs[A_CONTROL3] = 1 << 7;       // (any sound stream)
    au_init();
}

// The sound's packet begins (its header is read): its data follows
static void au_packet_data(void) {
    au.state = au.remaining > 0 ? AU_DATA : AU_SCAN;
    au.scan  = 0xFFFFFFFFu;
}

// A byte from the driver: the system stream's packs and packets (MPEG-1),
// of which the sound's go on as its stream; or, set so, the sound's stream
// itself
static void au_byte(uint8_t b) {
    if (!(au.regs[A_CONTROL1] & 1)) {   // (not started)
        return;
    }
    if (au.regs[A_CONTROL2] & 0x08) {
        au_stream_byte(b);
        return;
    }
    switch (au.state) {
        case AU_SCAN:
            au.scan = au.scan << 8 | b;
            if ((au.scan & 0xFFFFFF00u) != 0x00000100u || b < 0xBA) {
                break;
            }
            au.marker = b;
            au.count  = 0;
            if (b == 0xBA) {            // (a pack's header: 8 bytes more)
                au.remaining = 8;
                au.state     = AU_SKIP;
            } else {
                au.state = AU_LENGTH;
            }
            break;
        case AU_LENGTH:
            au.remaining = au.count ? (au.remaining << 8) | b : b;
            if (++au.count < 2) {
                break;
            }
            if (au.marker >= 0xC0 && au.marker <= 0xDF &&
                ((au.regs[A_CONTROL3] & 0x80) || au.marker - 0xC0 == (au.regs[A_CONTROL3] & 31))) {
                if (au.head_detect < 3 && ++au.head_detect == 3) {
                    au_set_status(2, SYNC_SYS);
                }
                au.count = 16;          // (stuffing bytes at most)
                au.state = au.remaining > 0 ? AU_HEADER : AU_SCAN;
            } else {
                au.state = au.remaining > 0 ? AU_SKIP : AU_SCAN;
            }
            au.scan = 0xFFFFFFFFu;
            break;
        case AU_SKIP:
            if (--au.remaining <= 0) {
                au.state = AU_SCAN;
                au.scan  = 0xFFFFFFFFu;
            }
            break;
        case AU_HEADER:
            // the packet's header: stuffing, the buffer's size (2 bytes), the
            // time stamps (5 or 10) or the byte that says there are none
            if (b == 0xFF && au.count > 0) {
                au.count--;
                au.remaining--;
            } else if ((b & 0xC0) == 0x40) {
                au.remaining -= 2;
                au.count      = 0;
                au.left       = 1;
                au.after      = AU_HEADER;
                au.state      = AU_HEADER_SKIP;
                break;
            } else if ((b & 0xF0) == 0x20 || (b & 0xF0) == 0x30) {
                au.remaining -= (b & 0xF0) == 0x30 ? 10 : 5;
                au.pts[0]     = b;
                au.pts_got    = 1;
                au.left       = (b & 0xF0) == 0x30 ? 5 : 0;     // (the DTS after it)
                au.state      = AU_PTS;
                break;
            } else if (b == 0x0F) {
                au.remaining--;
                au_packet_data();
                break;
            } else {
                au_packet_data();       // (no header byte: the packet's data already)
                if (au.state == AU_DATA) {
                    au_stream_byte(b);
                    if (--au.remaining <= 0) {
                        au.state = AU_SCAN;
                    }
                }
                break;
            }
            if (au.remaining <= 0) {
                au.state = AU_SCAN;
                au.scan  = 0xFFFFFFFFu;
            }
            break;
        case AU_HEADER_SKIP:
            if (--au.left <= 0) {
                au.state = au.after;
                if (au.state == AU_DATA) {
                    au_packet_data();
                }
            }
            break;
        case AU_PTS:
            au.pts[au.pts_got++] = b;
            if (au.pts_got < 5) {
                break;
            }
            if (au.head_detect >= 3) {
                const uint8_t* p   = au.pts;
                uint64_t       pts = ((uint64_t)(p[0] >> 1) & 7) << 30 | (uint64_t)p[1] << 22 |
                                     (uint64_t)(p[2] >> 1) << 15 | (uint64_t)p[3] << 7 | (uint64_t)(p[4] >> 1);
                au.regs[A_PRESENT1] = (uint16_t)pts;
                au.regs[A_PRESENT2] = (uint16_t)(pts >> 8);
                au.regs[A_PRESENT3] = (uint16_t)(pts >> 16);
                au.regs[A_PRESENT4] = (uint16_t)(pts >> 24);
                au.regs[A_PRESENT5] = (uint16_t)(pts >> 32);
                au_set_status(2, PTS_AVAILABLE);
            }
            if (au.left > 0) {
                au.after = AU_DATA;
                au.state = AU_HEADER_SKIP;
            } else {
                au_packet_data();
            }
            break;
        case AU_DATA:
            au_stream_byte(b);
            if (--au.remaining <= 0) {
                au.state = AU_SCAN;
                au.scan  = 0xFFFFFFFFu;
            }
            break;
        default:
            au.state = AU_SCAN;
            break;
    }
}

static uint16_t au_read(uint32_t a) {
    int      reg = (a >> 1) & 31;
    uint16_t v   = au.regs[reg];
    if (reg == A_INT1) {
        v            = au.status[0];
        au.status[0] = 0;
    } else if (reg == A_INT2) {
        v            = au.status[1] & 0x7F;
        au.status[1] = 0;
    }
    return v;
}

static void au_write(uint32_t a, uint16_t v) {
    int reg = (a >> 1) & 31;
    if (reg != A_DATA) {
        DBG("L64111 reg %d = %04x\n", reg, v);
    }
    switch (reg) {
        case A_CONTROL1:
            if ((v & 1) != (au.regs[reg] & 1)) {
                au_init();
            }
            if (v & 2) {
                au_reset();
            }
            if (v & 4) {
                au.regs[A_CB_WRITE] = au.regs[A_CB_READ] = au.regs[A_CB_STATUS] = 0;
                memset(au.ready, 0, sizeof(au.ready));
                au.playing  = false;
                au.play_pos = 0;
            }
            break;
        case A_DATA:
            au_byte((uint8_t)(v >> 8));
            au_byte((uint8_t)v);
            break;
        case A_INT1:
            au.mask[0] = v;
            return;
        case A_INT2:
            au.mask[1] = v;
            return;
        default:
            break;
    }
    au.regs[reg] = v;
}

// The card's sound for the next sample: the channel buffer's frames in
// turn, from when A_START of them are ready until none is
static void fmv_audio(int32_t* l, int32_t* r) {
    if (!(au.regs[A_CONTROL1] & 1)) {
        return;
    }
    int slot = au.regs[A_CB_READ] & (A_SLOTS - 1);
    if (!au.playing) {
        for (int i = 0; i < A_START; i++) {
            if (!au.ready[(slot + i) & (A_SLOTS - 1)]) {
                return;
            }
        }
        au.playing  = true;
        au.play_pos = 0;
    }
    if (!au.ready[slot]) {
        DBG("sound ran dry at slot %d\n", slot);
        s_n_dry++;
        au.playing = false;             // (ran dry)
        return;
    }
    if (au.play_pos == 0 || !s_play) {
        if (!s_async) {
            fmv_sound_service();        // (no task for it: now)
        }
        s_play = LOAD(s_pcm_ok[slot]) ? s_pcm[slot] : s_silence;
        if (s_play == s_silence) {
            s_n_dry++;                  // (the decoder is behind: the frame is silence)
        }
    }
    if (!(au.regs[A_CONTROL2] & (1 << 5)) && !(s_io & IO_L64111_MUTE)) {
        *l += s_play[au.play_pos * 2];
        *r += s_play[au.play_pos * 2 + 1];
    }
    if (++au.play_pos == A_SAMPLES) {
        au.play_pos         = 0;
        au.ready[slot]      = false;
        au.regs[A_CB_READ]  = (uint16_t)((slot + 1) & (A_SLOTS - 1));
        au.regs[A_CB_STATUS]--;
    }
}

// ---- The CL450: MPEG-1 video ----

// Its registers (the address in its bank)
#define CMEM_control    0x80
#define CMEM_data       0x02
#define CMEM_dmactrl    0x84
#define CPU_control     0x20
#define CPU_iaddr       0x3E
#define CPU_imem        0x42
#define CPU_pc          0x22
#define CPU_taddr       0x38
#define CPU_tmem        0x46
#define DRAM_refcnt     0xAC
#define HOST_control    0x90
#define HOST_intvecr    0x9C
#define HOST_intvecw    0x98
#define HOST_newcmd     0x56
#define HOST_raddr      0x88
#define HOST_rdata      0x8C
#define HOST_scr0       0x92
#define HOST_scr1       0x94
#define HOST_scr2       0x96
#define VID_control     0xEC
#define VID_regdata     0xEE
#define VID_sela        0x0
#define VID_selb        0x1

// Its commands (host memory's word 0)
#define CL_SetBlank             0x030F
#define CL_SetBorder            0x0407
#define CL_SetInterruptMask     0x0104
#define CL_SetThresHold         0x0103
#define CL_Pause                0x000E
#define CL_Play                 0x000D
#define CL_AccessSCR            0x8312
#define CL_FlushBitStream       0x8102
#define CL_InquireBufferFullness 0x8001
#define CL_NewPacket            0x0408
#define CL_Reset                0x8000

#define CL_INT_RDY      (1 << 10)
#define CL_INT_PIC_D    (1 << 6)
#define CL_INT_UND      (1 << 8)
#define CL_INT_SEQ_V    (1 << 3)

// Words of its RAM the driver reads
#define DRAM_H_SIZE         0x12
#define DRAM_V_SIZE         0x13
#define DRAM_PICTURE_RATE   0x14
#define DRAM_TIME_CODE_0    0x17
#define DRAM_TIME_CODE_1    0x18
#define DRAM_VER            0xA0
#define DRAM_PID            0xA1

#define HMEM_INT_STATUS     0x0A
#define IN_BYTES            65536       // what it holds until the decoder takes it
#define PACKETS             32

static struct {
    uint16_t regs[256];
    uint16_t hmem[16], vid[16];
    int      play;                      // 1 plays, -1 paused, 0 stopped
    bool     blank;
    uint32_t border;                    // RGB
    uint16_t intmask, pending, threshold;
    int      in_len, empty_cnt;
    bool     np_mode;
    uint16_t np_len[PACKETS];
    int      np_w, np_r;
    int      frame_rate;
    int      wait;                      // lines until the next picture shows
    uint64_t scr_n;                     // its clock, in 90000ths of a line
    uint32_t scan;                      // the stream's last 4 bytes (the scanner)
    int      scan_want, scan_got;
    uint8_t  scan_buf[4];
    bool     fresh;                     // a sequence of another size began, at the ring's fresh_at
    uint32_t fresh_at;
    int      line8, line64;
} cl;

static uint8_t* s_in;

// The decoder's side: the stream in a ring (the emulator writes, the
// decoder reads), the pictures in a queue (the decoder writes, the emulator
// takes). A flush (s_gen) makes the decoder drop what it has: it starts
// again at the ring's s_flush_to, at a sequence or a group's start.
#define RING_BYTES  (1u << 17)
#define VBUF_BYTES  (1u << 17)          // pl_mpeg's own buffer: a whole picture and more
#define VBUF_FEED   (48 * 1024)         // fed when it holds less
#define QUEUE       8                 // (as WinUAE's 8: 7 pictures ahead, 280 ms)
#define PIC_W       352
#define PIC_H       288

// A picture as the decoder made it: Y, Cb and Cr (4:2:0) in one piece of
// memory, a "set" (SET_BYTES at its y: cb SET_Y on, cr SET_C after that).
// The presenter makes the colours of the rows it draws (row_rgb()), or the
// PPA does (fmv_rows_yuv()). The card has SETS sets. In place of pl_mpeg's
// own memory the decoder's three frames are sets (ours_in()), and a picture
// of the queue is the decoder's set itself, not a copy: the decoder reads
// its reference pictures, the screen reads them too. Before the decoder
// writes a picture, the frame it writes gets a set that no picture of the
// queue has (frame_for_decode()). SETS: the decoder's 3, the queue's
// QUEUE - 1 pictures to come, the one on the screen, and one the presenter
// may still read.
#define SET_Y       (PIC_W * PIC_H)
#define SET_C       (PIC_W / 2 * (PIC_H / 2))
#define SET_BYTES   (SET_Y + 2 * SET_C)
#define SETS        (QUEUE + 4)

typedef struct {
    uint8_t* y;                         // the set
    int      ys, cs;                    // a row's bytes in the Y plane, in the others
    int      w, h;                      // the picture (even, PIC_W x PIC_H at most)
    bool     same;                      // the picture before it again (a B picture not decoded)
} pic_t;

static uint8_t*          s_ring;
static volatile uint32_t s_ring_w, s_ring_r;        // (free running)
static volatile uint32_t s_gen, s_flush_to, s_fresh_gen;
static uint32_t          s_dec_gen;
static bool              s_dec_skip;                // drops the stream up to a sequence's or a group's start
static uint32_t          s_dec_scan;
static plm_buffer_t*     s_vbuf;
static plm_video_t*      s_vdec;
static pic_t             s_q[QUEUE];
static volatile uint32_t s_q_w, s_q_r;
static volatile int      s_shown = -1;              // the queue's picture on the screen (-1: none yet)
static volatile uint32_t s_serial;
static volatile bool     s_behind;                  // a picture was due and none was ready: B pictures are skipped
static volatile bool     s_starved;                 // the decoder's last try had no whole picture in the stream
static uint32_t          s_n_skip, s_n_drop;
static uint8_t*          s_sets[SETS];
static bool              s_dec_ours;                // the decoder's frames are sets
static _Atomic(uint8_t*) s_reading;                 // the set the presenter reads now
static uint32_t          s_owe;                     // pictures the screen is behind the stream

static bool cl_asks(void) {
    return (cl.regs[CPU_control] & 1) && !(cl.regs[HOST_control] & 0x80);
}

static void cl_set_status(uint16_t bits) {
    cl.pending |= bits & cl.intmask;
    if (cl.hmem[HMEM_INT_STATUS] == 0) {
        cl.hmem[HMEM_INT_STATUS]  = cl.pending;
        cl.pending                = 0;
        cl.regs[HOST_control]    &= (uint16_t)~0x80;
        if (cl_asks()) {
            amiga_akiko_interrupt();
        }
    }
}

static void cl_dram(int word, uint16_t v) {
    ((uint16_t*)s_ram)[word] = v;
}

// The decoder drops what it was sent and has decoded. fresh: the stream
// from here is another one (its own sequence header: a decoder for it).
static void cl_flush(bool fresh) {
    STORE(s_flush_to, s_ring_w);
    if (fresh) {
        STORE(s_fresh_gen, s_gen + 1);
    }
    STORE(s_gen, s_gen + 1);
    cl.scan = 0xFFFFFFFFu;
    cl.scan_want = 0;
    s_owe        = 0;
    s_starved    = false;
}

static void cl_reset(void) {
    memset(&cl, 0, sizeof(cl));
    cl.threshold = 4096;
    cl.scan      = 0xFFFFFFFFu;
    cl_flush(true);
    if (s_ram) {
        memset(s_ram, 0, 0x100);
        cl_dram(DRAM_VER, 0x0200);
        cl_dram(DRAM_PID, 0x0002);
    }
}

// The CL450's CPU starts
static void cl_init(void) {
    cl.hmem[15]           = 0;
    cl.regs[HOST_newcmd]  = 0;
    cl.regs[CMEM_control] = 2;
    cl.regs[HOST_control] = 0x0080 | 0x0001;
    cl.regs[VID_sela]     = 0x8000 | 0x2000 | 0x0800 | 0x00C0 | 0x0006;
    cl.regs[VID_selb]     = 0x4000 | 0x0900 | 0x0060 | 0x0007;
    cl.regs[HOST_scr2]    = 0x1000 | 0x0D00 | 0x00E0;
    cl.regs[HOST_scr1]    = 0;
    cl.regs[HOST_scr0]    = 0;
    cl.scr_n              = 0;
    cl_dram(DRAM_VER, 0x0200);
    cl_dram(DRAM_PID, 0x0002);
    memset(s_ram + 0x10, 0, 0x100 - 0x10);
}

static uint32_t line_hz(void) {
    return amiga_screen_hz() == 50 ? 15625 : 15734;
}

static void cl_from_scr(void) {
    uint64_t v             = cl.scr_n / line_hz();
    cl.regs[HOST_scr0]     = (uint16_t)((cl.regs[HOST_scr0] & ~7) | ((v >> 30) & 7));
    cl.regs[HOST_scr1]     = (v >> 15) & 0x7FFF;
    cl.regs[HOST_scr2]     = v & 0x7FFF;
}

static void cl_to_scr(void) {
    uint64_t v = ((uint64_t)cl.regs[HOST_scr0] & 7) << 30 | (uint64_t)(cl.regs[HOST_scr1] & 0x7FFF) << 15 |
                 (cl.regs[HOST_scr2] & 0x7FFF);
    cl.scr_n   = v * line_hz();
}

static void cl_command(void) {
    if (cl.hmem[0] != CL_NewPacket && cl.hmem[0] != CL_InquireBufferFullness && cl.hmem[0] != CL_AccessSCR) {
        DBG("command %04x %04x %04x %04x %04x\n", cl.hmem[0], cl.hmem[1], cl.hmem[2], cl.hmem[3], cl.hmem[4]);
    }
    switch (cl.hmem[0]) {
        case CL_Play:
            cl.play = 1;
            break;
        case CL_Pause:
            if (cl.play > 0) {
                cl.scr_n = 0;
                cl_from_scr();
            }
            cl.play = -cl.play;
            break;
        case CL_NewPacket:
            cl.np_mode         = true;
            cl.np_len[cl.np_w] = cl.hmem[1];
            cl.np_w            = (cl.np_w + 1) & (PACKETS - 1);
            break;
        case CL_InquireBufferFullness:
            cl.hmem[0x0B] = (uint16_t)cl.in_len;
            break;
        case CL_SetBlank:
            cl.blank = cl.hmem[1] & 1;
            STORE(s_serial, s_serial + 1);
            break;
        case CL_SetBorder:
            cl.border = ((uint32_t)(cl.hmem[3] & 0xFF) << 16) | cl.hmem[4];
            STORE(s_serial, s_serial + 1);
            break;
        case CL_SetInterruptMask:
            cl.intmask = cl.hmem[1];
            break;
        case CL_SetThresHold:
            cl.threshold = cl.hmem[1];
            break;
        case CL_AccessSCR:
            if (cl.hmem[1] & 0x8000) {
                cl_from_scr();
                cl.hmem[1] = 0x8000 | (cl.regs[HOST_scr0] & 7);
                cl.hmem[2] = cl.regs[HOST_scr1] & 0x7FFF;
                cl.hmem[3] = cl.regs[HOST_scr2] & 0x7FFF;
            } else {
                cl.regs[HOST_scr0] = cl.hmem[1] & 7;
                cl.regs[HOST_scr1] = cl.hmem[2] & 0x7FFF;
                cl.regs[HOST_scr2] = cl.hmem[3] & 0x7FFF;
                cl_to_scr();
            }
            break;
        case CL_Reset:
            cl.blank   = true;
            cl.play    = 0;
            cl.np_mode = false;
            cl.np_w = cl.np_r = 0;
            memset(cl.np_len, 0, sizeof(cl.np_len));
            cl.intmask = 0;
            cl.in_len = cl.empty_cnt = 0;
            cl_flush(true);
            STORE(s_serial, s_serial + 1);
            break;
        case CL_FlushBitStream:
            cl.in_len = 0;
            memset(cl.np_len, 0, sizeof(cl.np_len));
            cl.np_w = cl.np_r = 0;
            cl_flush(false);
            break;
        default:
            break;                      // (the picture's window and format, scan, step: not done)
    }
    cl.regs[HOST_newcmd] = 0;
}

static uint16_t cl_read(uint32_t a) {
    a &= 0xFE;
    switch (a) {
        case HOST_intvecr:
        case HOST_control:
        case HOST_raddr:
        case HOST_newcmd:
        case CPU_iaddr:
        case CPU_taddr:
        case CPU_pc:
        case CPU_control:
        case VID_control:
            return cl.regs[a];
        case HOST_rdata:
            return cl.hmem[cl.regs[HOST_raddr] & 15];
        case VID_regdata:
            return cl.vid[(cl.regs[VID_control] >> 1) & 15];
        default:
            return 0;
    }
}

static void cl_data(uint16_t v) {
    s_in[cl.in_len]     = (uint8_t)(v >> 8);
    s_in[cl.in_len + 1] = (uint8_t)v;
    if (cl.in_len < IN_BYTES - 2) {
        cl.in_len += 2;
    }
}

static void cl_write(uint32_t a, uint16_t v) {
    a &= 0xFE;
    switch (a) {
        case CMEM_data:
            cl_data(v);
            break;
        case CMEM_control:
            cl.regs[a] = v;
            if (v & 0x40) {
                cl_reset();
            }
            break;
        case HOST_intvecw:
            cl.regs[HOST_intvecr] = v;
            break;
        case HOST_raddr:
            cl.regs[a] = v & 15;
            break;
        case HOST_rdata:
            cl.hmem[cl.regs[HOST_raddr] & 15] = v;
            cl.regs[HOST_raddr]               = (cl.regs[HOST_raddr] + 1) & 15;
            break;
        case HOST_newcmd:
            cl.regs[a] = v;
            cl_command();
            break;
        case CPU_control:
            if (!(cl.regs[a] & 1) && (v & 1)) {
                cl_init();
            }
            cl.regs[a] = v & 1;
            break;
        case CPU_imem:
            cl.regs[CPU_iaddr] = (cl.regs[CPU_iaddr] + 1) & 1023;       // (its microcode: not kept)
            break;
        case CPU_iaddr:
            cl.regs[a] = v & 1023;
            break;
        case CPU_tmem:
            cl.regs[CPU_taddr] = (cl.regs[CPU_taddr] + 1) & 127;
            break;
        case CPU_taddr:
            cl.regs[a] = v & 127;
            break;
        case VID_control:
            cl.regs[a] = v & (15 << 1);
            break;
        case VID_regdata:
            cl.vid[(cl.regs[VID_control] >> 1) & 15] = v;
            break;
        case CMEM_dmactrl:
        case HOST_control:
        case CPU_pc:
        case DRAM_refcnt:
        case HOST_scr0:
        case HOST_scr1:
        case HOST_scr2:
            cl.regs[a] = v;
            break;
        default:
            break;
    }
}

// The stream as the decoder is about to get it: a sequence header's size
// and rate and a group's time code go to the RAM's words the driver reads.
// A sequence of another size than the last: the decoder starts again there.
static void cl_scan(const uint8_t* p, int n, uint32_t ring_at) {
    static const uint8_t rates[16] = {0, 23, 24, 25, 29, 30, 50, 59, 60};
    for (int i = 0; i < n; i++) {
        if (cl.scan_want) {
            cl.scan_buf[cl.scan_got++] = p[i];
            if (cl.scan_got < 4) {
                continue;
            }
            const uint8_t* b = cl.scan_buf;
            if (cl.scan_want == 0xB3) {
                int w = (b[0] << 4) | (b[1] >> 4), h = ((b[1] & 15) << 8) | b[2];
                int was_w = ((uint16_t*)s_ram)[DRAM_H_SIZE], was_h = ((uint16_t*)s_ram)[DRAM_V_SIZE];
                if ((was_w || was_h) && (was_w != w || was_h != h)) {
                    // (from the header's start code: 8 bytes back)
                    cl.fresh    = true;
                    cl.fresh_at = ring_at + (uint32_t)i - 7;
                }
                DBG("sequence %dx%d rate %d\n", w, h, rates[b[3] & 15]);
                cl.frame_rate = rates[b[3] & 15];
                cl_set_status(CL_INT_SEQ_V);
                cl_dram(DRAM_PICTURE_RATE, (uint16_t)cl.frame_rate);
                cl_dram(DRAM_H_SIZE, (uint16_t)w);
                cl_dram(DRAM_V_SIZE, (uint16_t)h);
            } else {
                int hours = (b[0] >> 2) & 31, minutes = ((b[0] & 3) << 4) | (b[1] >> 4);
                int seconds = ((b[1] & 7) << 3) | (b[2] >> 5), pictures = ((b[2] & 31) << 1) | (b[3] >> 7);
                cl_dram(DRAM_TIME_CODE_0, (uint16_t)((hours << 6) | minutes));
                cl_dram(DRAM_TIME_CODE_1, (uint16_t)((seconds << 6) | pictures));
            }
            cl.scan_want = 0;
            cl.scan      = 0xFFFFFFFFu;
            continue;
        }
        cl.scan = cl.scan << 8 | p[i];
        if (cl.scan == 0x000001B3u || cl.scan == 0x000001B8u) {
            cl.scan_want = (int)(cl.scan & 0xFF);
            cl.scan_got  = 0;
        }
    }
}

// What the CL450 holds goes to the decoder when that has taken all before
// (WinUAE: when libmpeg2 asks for more), by the packets the driver told of
static void cl_drain(void) {
    if (cl.in_len < 512) {
        return;
    }
    if (!s_async) {
        // (in step with the decoder: when it has taken what it had)
        if (s_ring_w != LOAD(s_ring_r)) {
            return;
        }
    } else if (s_ring_w - LOAD(s_ring_r) + (uint32_t)cl.in_len > RING_BYTES) {
        // The decoder's task is most of a second behind. The stream does not
        // wait for it (the sound is in the same stream): the decoder drops
        // what it has and goes on at the next group of pictures.
        STORE(s_flush_to, s_ring_w);
        STORE(s_gen, s_gen + 1);
        s_n_drop++;
    }
    int size = cl.in_len;
    while (size > 0 && cl.np_mode) {
        if (cl.np_r == cl.np_w || cl.np_len[cl.np_r] == 0) {
            return;
        }
        int n               = cl.np_len[cl.np_r] > size ? size : cl.np_len[cl.np_r];
        cl.np_len[cl.np_r] -= (uint16_t)n;
        size               -= n;
        if (cl.np_len[cl.np_r] > 0) {
            break;
        }
        cl.np_r = (cl.np_r + 1) & (PACKETS - 1);
    }
    uint32_t w = s_ring_w;
    cl_scan(s_in, cl.in_len, w);
    for (int i = 0; i < cl.in_len;) {
        uint32_t at = (w + (uint32_t)i) & (RING_BYTES - 1);
        int      n  = cl.in_len - i > (int)(RING_BYTES - at) ? (int)(RING_BYTES - at) : cl.in_len - i;
        memcpy(s_ring + at, s_in + i, (size_t)n);
        i += n;
    }
    STORE(s_ring_w, w + (uint32_t)cl.in_len);
    cl.in_len = 0;
    if (cl.fresh) {
        // (after the ring has it: the decoder starts again at that header)
        cl.fresh = false;
        STORE(s_flush_to, cl.fresh_at);
        STORE(s_fresh_gen, s_gen + 1);
        STORE(s_gen, s_gen + 1);
    }
}

// The next picture of the queue onto the screen
static void cl_show_next(void) {
    uint32_t r = s_q_r, w = LOAD(s_q_w);
    if (r == w) {
        if (cl.play > 0 && LOAD(s_shown) >= 0) {
            s_n_late++;                 // (the picture stays)
            // Only a decoder that had the stream and is slow catches up: it
            // skips B pictures, and the screen leaves out one for each late
            // one. When the stream itself came late (the CD gives it at its
            // pace) the picture only stays: leaving one out later would make
            // the next one late again, and so on.
            if (!LOAD(s_starved) || s_ring_w != LOAD(s_ring_r)) {
                STORE(s_behind, true);
                if (s_owe < 8) {
                    s_owe++;
                }
            }
        }
        return;
    }
    // (a picture was late: one is left out when there are two, and the
    // screen is with the stream again)
    bool same = s_q[r % QUEUE].same;
    if (s_owe && w - r >= 2) {
        s_owe--;
        r++;
        same = same && s_q[r % QUEUE].same;
    }
    STORE(s_shown, (int)(r % QUEUE));
    STORE(s_q_r, r + 1);
    if (!same) {
        STORE(s_serial, s_serial + 1);
    }
}

static void fmv_card_line(void) {
    if (cl.play > 0) {
        cl.scr_n += 90000;
    }
    if (cl.wait > 0) {
        cl.wait--;
    }
    if (cl.wait == 0) {
        cl_set_status(CL_INT_PIC_D);
        cl_show_next();
        // (a field's lines; a picture every second field below 40 a second)
        int field = amiga_screen_hz() == 50 ? 312 : 262;
        cl.wait   = cl.frame_rate < 40 ? field * 2 + 1 : field;
    }
    if (++cl.line64 >= 64) {
        cl.line64 = 0;
        if (cl.in_len == 0) {
            if (cl.empty_cnt >= 2) {
                cl_set_status(CL_INT_UND);
            } else {
                cl.empty_cnt++;
            }
        } else {
            cl.empty_cnt = 0;
        }
    }
    if (++cl.line8 >= 8) {
        cl.line8 = 0;
        if (cl.play > 0) {
            if (cl.np_mode && cl.in_len < cl.threshold) {
                int total = 0;
                for (int i = 0; i < PACKETS; i++) {
                    total += cl.np_len[i];
                }
                if (cl.in_len >= total - 6) {
                    cl_set_status(CL_INT_RDY);
                }
            }
            cl_drain();
        }
        if (!s_async) {
            fmv_service();
        }
    }
    if (cl_asks() || au_asks()) {
        amiga_akiko_interrupt();
    }
}

// ---- The decoder ----

// A decoded picture (Y, Cb, Cr: BT.601) into the queue's RGB565, by tables:
// each part's multiple, and each colour's bits for a sum (clamped)
#define CLAMP_OFF   256
static int32_t  s_t_y[256], s_t_rv[256], s_t_gu[256], s_t_gv[256], s_t_bu[256];
static uint16_t s_t_r[1024], s_t_g[1024], s_t_b[1024];

static void convert_tables(void) {
    for (int i = 0; i < 256; i++) {
        s_t_y[i]  = 298 * (i - 16);
        s_t_rv[i] = 409 * (i - 128) + 128;
        s_t_gu[i] = -100 * (i - 128);
        s_t_gv[i] = -208 * (i - 128) + 128;
        s_t_bu[i] = 516 * (i - 128) + 128;
    }
    for (int i = 0; i < 1024; i++) {
        int v    = i - CLAMP_OFF;
        v        = v < 0 ? 0 : v > 255 ? 255 : v;
        s_t_r[i] = (uint16_t)((v >> 3) << 11);
        s_t_g[i] = (uint16_t)((v >> 2) << 5);
        s_t_b[i] = (uint16_t)(v >> 3);
    }
}

#define RGB565(y, rr, gg, bb)                                                                                      \
    (uint16_t)(s_t_r[(((y) + (rr)) >> 8) + CLAMP_OFF] | s_t_g[(((y) + (gg)) >> 8) + CLAMP_OFF] |                   \
               s_t_b[(((y) + (bb)) >> 8) + CLAMP_OFF])

// Row `row` of a queue's picture in RGB565 (its w pixels)
static void row_rgb(const pic_t* p, int row, uint16_t* out) {
    const uint8_t* y  = p->y + (size_t)row * p->ys;
    const uint8_t* cb = p->y + SET_Y + (size_t)(row >> 1) * p->cs;
    const uint8_t* cr = p->y + SET_Y + SET_C + (size_t)(row >> 1) * p->cs;
    for (int x = 0; x < p->w; x += 2) {
        const int u = cb[x >> 1], v = cr[x >> 1];
        const int rr = s_t_rv[v], gg = s_t_gu[u] + s_t_gv[v], bb = s_t_bu[u];
        out[x]     = RGB565(s_t_y[y[x]], rr, gg, bb);
        out[x + 1] = RGB565(s_t_y[y[x + 1]], rr, gg, bb);
    }
}

// Whether a decoder's frame fits a set as it is
static bool fits(const plm_frame_t* f) {
    return (size_t)f->y.width * f->y.height <= SET_Y && (size_t)f->cb.width * f->cb.height <= SET_C &&
           (size_t)f->cr.width * f->cr.height <= SET_C;
}

static void frame_to_set(plm_frame_t* f, uint8_t* set) {
    f->y.data  = set;
    f->cb.data = set + SET_Y;
    f->cr.data = set + SET_Y + SET_C;
}

// Whether a picture of the queue has the set: one to come, the one on the
// screen, or the one the presenter reads now
static bool in_queue(const uint8_t* set) {
    // (the queue's read place before the screen's picture: cl_show_next()
    // stores them the other way round, so a picture that goes to the screen
    // meanwhile is in one of the two)
    const uint32_t from = LOAD(s_q_r), to = s_q_w;
    const int      shown = LOAD(s_shown);
    bool           used  = set == LOAD(s_reading) || (shown >= 0 && s_q[shown].y == set);
    for (uint32_t q = from; q != to && !used; q++) {
        used = s_q[q % QUEUE].y == set;
    }
    return used;
}

// A set that no picture of the queue has, no frame of the decoder, and
// that is not a or b; NULL: none
static uint8_t* free_set(const uint8_t* a, const uint8_t* b) {
    for (int i = 0; i < SETS; i++) {
        uint8_t* set  = s_sets[i];
        bool     used = set == a || set == b || in_queue(set);
        if (s_dec_ours) {
            used = used || s_vdec->frame_current.y.data == set || s_vdec->frame_forward.y.data == set ||
                   s_vdec->frame_backward.y.data == set;
        }
        if (!used) {
            return set;
        }
    }
    return NULL;
}

// The decoder's three frames into sets (once for each decoder, when it has
// its frames: with what they hold, they are its reference pictures)
static void ours_in(void) {
    plm_frame_t* f[3]   = {&s_vdec->frame_current, &s_vdec->frame_forward, &s_vdec->frame_backward};
    uint8_t*     set[3] = {NULL, NULL, NULL};
    for (int i = 0; i < 3; i++) {
        set[i] = free_set(set[0], set[1]);
        if (!set[i]) {
            return;                     // (cannot be: pl_mpeg's own memory stays, pictures are copied)
        }
    }
    for (int i = 0; i < 3; i++) {
        memcpy(set[i], f[i]->y.data, (size_t)f[i]->y.width * f[i]->y.height);
        memcpy(set[i] + SET_Y, f[i]->cb.data, (size_t)f[i]->cb.width * f[i]->cb.height);
        memcpy(set[i] + SET_Y + SET_C, f[i]->cr.data, (size_t)f[i]->cr.width * f[i]->cr.height);
        frame_to_set(f[i], set[i]);
    }
    s_dec_ours = true;
}

// Before the decoder goes: its frames are its own again (pl_mpeg's memory
// is not ours to free, and the sets stay the card's)
static void ours_out(void) {
    s_dec_ours = false;
}

// Before a picture is decoded: the frame it is written in (frame_current,
// for every kind of picture) must not be a picture of the queue
static void frame_for_decode(void) {
    if (s_dec_ours && in_queue(s_vdec->frame_current.y.data)) {
        uint8_t* set = free_set(NULL, NULL);
        if (set) {
            frame_to_set(&s_vdec->frame_current, set);
        }
    }
}

// The decoder's picture into the queue's place p: its set itself (see
// frame_for_decode()), or a copy of a picture that is not in a set
static void take(plm_frame_t* f, pic_t* p) {
    int w = (int)f->width > PIC_W ? PIC_W : (int)f->width, h = (int)f->height > PIC_H ? PIC_H : (int)f->height;
    p->w  = w & ~1;
    p->h  = h & ~1;
    if (fits(f) && !s_dec_ours) {
        ours_in();
    }
    if (fits(f) && s_dec_ours) {
        p->ys = (int)f->y.width;
        p->cs = (int)f->cb.width;
        p->y  = f->y.data;
        return;
    }
    // (a bigger picture than the card's: its top left part)
    uint8_t* set = free_set(NULL, NULL);
    if (!set) {
        return;                         // (cannot be: the place keeps its picture)
    }
    p->y  = set;
    p->ys = PIC_W;
    p->cs = PIC_W / 2;
    const int cw = (int)f->y.width < PIC_W ? (int)f->y.width : PIC_W;
    const int ch = (int)f->y.height < PIC_H ? (int)f->y.height : PIC_H;
    for (int row = 0; row < ch; row++) {
        memcpy(set + (size_t)row * PIC_W, f->y.data + (size_t)row * f->y.width, (size_t)cw);
    }
    for (int row = 0; row < ch / 2; row++) {
        memcpy(set + SET_Y + (size_t)row * (PIC_W / 2), f->cb.data + (size_t)row * f->cb.width, (size_t)cw / 2);
        memcpy(set + SET_Y + SET_C + (size_t)row * (PIC_W / 2), f->cr.data + (size_t)row * f->cr.width,
               (size_t)cw / 2);
    }
}

int fmv_service(void) {
    if (!s_vdec) {
        return 0;
    }
    uint32_t gen = LOAD(s_gen);
    if (gen != s_dec_gen) {
        // (the gen first, then where to: a later flush is seen next time)
        bool fresh = (int32_t)(LOAD(s_fresh_gen) - s_dec_gen) > 0;
        s_dec_gen  = gen;
        STORE(s_ring_r, LOAD(s_flush_to));
        if (fresh) {
            ours_out();
            plm_video_destroy(s_vdec);
            plm_buffer_rewind(s_vbuf);
            s_vdec     = plm_video_create_with_buffer(s_vbuf, 0);
            s_dec_skip = false;         // (a decoder without a header finds the sequence's by itself)
        } else {
            plm_video_rewind(s_vdec);
            s_dec_skip = true;
        }
        s_dec_scan = 0xFFFFFFFFu;
        return 0;
    }
    // the stream from the ring into pl_mpeg's buffer
    uint32_t w = LOAD(s_ring_w), r = s_ring_r;
    if (r != w && plm_buffer_get_remaining(s_vbuf) < VBUF_FEED) {
        while (r != w) {
            uint32_t at = r & (RING_BYTES - 1);
            uint32_t n  = w - r > RING_BYTES - at ? RING_BYTES - at : w - r;
            uint8_t* p  = s_ring + at;
            if (s_dec_skip) {
                // (after a flush: nothing until a sequence's or a group's start)
                uint32_t i = 0;
                for (; i < n && s_dec_skip; i++) {
                    s_dec_scan = s_dec_scan << 8 | p[i];
                    if (s_dec_scan == 0x000001B3u || s_dec_scan == 0x000001B8u) {
                        uint8_t code[4] = {0, 0, 1, (uint8_t)s_dec_scan};
                        plm_buffer_write(s_vbuf, code, 4);
                        s_dec_skip = false;
                    }
                }
                p += i;
                r += i;
                n -= i;
            }
            // (no more than the buffer has room for: it would grow)
            const size_t has = plm_buffer_get_remaining(s_vbuf);
            if (has + 64 >= VBUF_BYTES) {
                break;
            }
            n = n > VBUF_BYTES - 64 - has ? (uint32_t)(VBUF_BYTES - 64 - has) : n;
            if (n) {
                plm_buffer_write(s_vbuf, p, n);
                r += n;
            }
        }
        if (LOAD(s_gen) != gen) {
            return 0;                   // (flushed meanwhile: the ring's place is the flush's)
        }
        STORE(s_ring_r, r);
    }
    if (s_q_w - LOAD(s_q_r) >= QUEUE - 1) {
        return 0;                       // (no room: the picture on the screen stays whole)
    }
    // Behind (a picture was due and the queue had none, or a quarter second
    // of the stream waits): the B pictures are not decoded, the picture
    // before each stays for its time, until the queue has two again. The
    // stream, and with it the sound, keeps its pace.
    s_vdec->skip_b = LOAD(s_behind) || LOAD(s_ring_w) - s_ring_r > RING_BYTES / 4;
#ifdef FMV_TEST_SKIP
    s_vdec->skip_b = 1;                 // (a test on the PC: every B picture)
#endif
    frame_for_decode();
    plm_frame_t* f = plm_video_decode(s_vdec);
    STORE(s_starved, f == NULL);
    if (!f) {
        return 0;
    }
    pic_t* p = &s_q[s_q_w % QUEUE];
    if (s_vdec->skipped_b) {
        // (the picture before it again: its set, no copy)
        const pic_t* before = &s_q[(s_q_w + QUEUE - 1) % QUEUE];
        if (!before->y) {
            return 2;                   // (no picture yet)
        }
        *p      = *before;
        p->same = true;
        s_n_skip++;
    } else {
        DBG("picture %u: %ux%u\n", s_q_w, f->width, f->height);
        const int64_t t0 = NOW_US();
        take(f, p);
        s_us_convert += (uint32_t)(NOW_US() - t0);
        if (!p->y) {
            return 0;
        }
        p->same = false;
    }
    STORE(s_q_w, s_q_w + 1);
    if (s_q_w - LOAD(s_q_r) >= 2) {
        STORE(s_behind, false);
    }
    return p->same ? 2 : 1;
}

void fmv_counts(uint32_t c[8]) {
    c[0] = LOAD(s_q_w);
    c[1] = LOAD(s_serial);
    c[2] = s_n_late;
    c[3] = s_n_dry;
    c[4] = s_n_skip;
    c[5] = s_us_sound;
    c[6] = s_us_convert;
    c[7] = s_n_drop;
}

void fmv_async(bool on) {
    s_async = on;
}

// ---- The board ----

static uint16_t fmv_read16(uint32_t a) {
    switch (a & BANK_MASK) {
        case IO_BASE: {
            if (a & 0xFFFF) {
                return 0;
            }
            uint16_t v = IO_CL450_IRQ | IO_L64111_IRQ | IO_CL450_FIFO;
            return (uint16_t)(v & ~(cl_asks() ? IO_CL450_IRQ : 0) & ~(au_asks() ? IO_L64111_IRQ : 0));
        }
        case L64111_BASE:
            return au_read(a);
        case CL450_BASE:
            return cl_read(a);
        default:
            return 0;
    }
}

static void fmv_write16(uint32_t a, uint16_t v) {
    switch (a & BANK_MASK) {
        case IO_BASE:
            if (!(a & 0xFFFF)) {
                if (s_io != v) {
                    DBG("control %04x\n", v);
                }
                s_io = v;
                STORE(s_serial, s_serial + 1);
            }
            break;
        case L64111_BASE:
            au_write(a, v);
            break;
        case CL450_DATA:
            cl_data(v);
            break;
        case CL450_BASE:
            cl_write(a, v);
            break;
        default:
            break;
    }
}

static void fmv_reset(void) {
    s_io = 0;
    memset(s_ram, 0, RAM_BYTES);
    cl_reset();
    au_reset();
    STORE(s_shown, -1);
    STORE(s_serial, s_serial + 1);
}

// ---- The card in a save state ----
//
// The two chips' registers and parsers, what the CL450 holds for the
// decoder, and the card's RAM. Not the decoder's side: the stream it has,
// its pictures and the sound's decoded frames. After a load the sound goes
// on with the next frame and the picture with the stream's next sequence
// header (a Video CD has one for each group of pictures, twice a second).

#define STATE_MAGIC 0x464D5631u         // "FMV1"

typedef struct {
    uint32_t magic, cl_bytes, au_bytes, io;
} state_head_t;

static size_t fmv_state_size(void) {
    return sizeof(state_head_t) + sizeof(cl) + sizeof(au) + IN_BYTES + RAM_BYTES;
}

static void fmv_state_save(uint8_t* buf) {
    state_head_t h = {STATE_MAGIC, (uint32_t)sizeof(cl), (uint32_t)sizeof(au), s_io};
    memcpy(buf, &h, sizeof(h));
    buf += sizeof(h);
    memcpy(buf, &cl, sizeof(cl));
    buf += sizeof(cl);
    memcpy(buf, &au, sizeof(au));
    buf += sizeof(au);
    memcpy(buf, s_in, IN_BYTES);
    buf += IN_BYTES;
    memcpy(buf, s_ram, RAM_BYTES);
}

static bool fmv_state_load(const uint8_t* buf, size_t len) {
    state_head_t h;
    if (len != fmv_state_size()) {
        return false;
    }
    memcpy(&h, buf, sizeof(h));
    if (h.magic != STATE_MAGIC || h.cl_bytes != sizeof(cl) || h.au_bytes != sizeof(au)) {
        return false;
    }
    buf += sizeof(h);
    memcpy(&cl, buf, sizeof(cl));
    buf += sizeof(cl);
    memcpy(&au, buf, sizeof(au));
    buf += sizeof(au);
    memcpy(s_in, buf, IN_BYTES);
    buf += IN_BYTES;
    memcpy(s_ram, buf, RAM_BYTES);
    s_io = (uint16_t)h.io;
    if (cl.in_len < 0 || cl.in_len > IN_BYTES || au.frame_size < 0 || au.frame_size > (int)sizeof(au.frame) ||
        au.frame_cnt < 0 || au.frame_cnt > au.frame_size) {
        cl.in_len     = 0;
        au.frame_size = au.frame_cnt = 0;
    }
    // the sound: no frame is decoded
    memset(au.ready, 0, sizeof(au.ready));
    au.playing             = false;
    au.play_pos            = 0;
    s_play                 = NULL;
    au.regs[A_CB_READ]     = au.regs[A_CB_WRITE];
    au.regs[A_CB_STATUS]   = 0;
    // the picture: the decoder starts again, the screen has none
    cl.fresh = false;
    cl_flush(true);
    STORE(s_q_r, LOAD(s_q_w));
    STORE(s_shown, -1);
    STORE(s_serial, s_serial + 1);
    return true;
}

static amiga_fmv_t s_hooks = {
    .read16     = fmv_read16,
    .write16    = fmv_write16,
    .line       = fmv_card_line,
    .audio      = fmv_audio,
    .reset      = fmv_reset,
    .state_size = fmv_state_size,
    .state_save = fmv_state_save,
    .state_load = fmv_state_load,
};

const amiga_fmv_t* fmv_hooks(void) {
    return s_rom ? &s_hooks : NULL;
}

void fmv_off(void) {
    if (s_rom) {
        fmv_reset();
    }
}

void fmv_stop(void) {
    if (s_vdec) {
        ours_out();
        plm_video_destroy(s_vdec);
    }
    for (int i = 0; i < SETS; i++) {
        free(s_sets[i]);
        s_sets[i] = NULL;
    }
    STORE(s_reading, NULL);
    if (s_vbuf) {
        plm_buffer_destroy(s_vbuf);
    }
    if (s_adec) {
        plm_audio_destroy(s_adec);      // (its buffer with it)
    }
    memset(s_q, 0, sizeof(s_q));
    free(s_ram);
    free(s_in);
    free(s_ring);
    free(s_raw);
    free(s_pcm);
    s_vdec = NULL;
    s_vbuf = NULL;
    s_adec = NULL;
    s_abuf = NULL;
    s_ram = s_in = s_ring = NULL;
    s_raw = NULL;
    s_pcm = NULL;
    s_rom = NULL;
}

bool fmv_start(const uint8_t* rom) {
    convert_tables();
    if (s_rom) {
        // (again: the same memory, which the presenter may be reading)
        s_rom       = rom;
        s_hooks.rom = rom;
        fmv_reset();
        return true;
    }
    fmv_stop();
    s_ram  = BIG_ALLOC(RAM_BYTES);
    s_in   = BIG_ALLOC(IN_BYTES);
    s_ring = BIG_ALLOC(RING_BYTES);
    s_raw  = BIG_ALLOC(A_SLOTS * sizeof(*s_raw));
    s_pcm  = BIG_ALLOC(A_SLOTS * sizeof(*s_pcm));
    bool ok = s_ram && s_in && s_ring && s_raw && s_pcm;
    for (int i = 0; i < SETS; i++) {
        s_sets[i] = BIG_ALLOC(SET_BYTES);
        ok        = ok && s_sets[i];
    }
    if (ok) {
        s_vbuf = plm_buffer_create_with_capacity(VBUF_BYTES);
        s_abuf = plm_buffer_create_with_capacity(4096);
        ok     = s_vbuf && s_abuf && s_vbuf->bytes && s_abuf->bytes;
    }
    if (ok) {
        s_vdec = plm_video_create_with_buffer(s_vbuf, 0);
        s_adec = plm_audio_create_with_buffer(s_abuf, 1);
        ok     = s_vdec && s_adec;
    }
    if (!ok) {
        fmv_stop();
        return false;
    }
    s_ring_w = s_ring_r = 0;
    s_q_w = s_q_r = 0;
    s_gen = s_flush_to = s_fresh_gen = s_dec_gen = 0;
    s_dec_skip   = false;
    s_rom        = rom;
    s_hooks.rom  = rom;
    s_hooks.ram  = s_ram;
    fmv_reset();
    return true;
}

// ---- The picture (the presenter's task) ----

bool fmv_shows(void) {
    return s_rom && (s_io & IO_CL450_VIDEO);
}

uint32_t fmv_picture(void) {
    return fmv_shows() ? LOAD(s_serial) * 2 + 1 : 0;
}

// The card's picture's row for line y, the border's colour, and where the
// row begins in a line of `width` pixels (each of the card's pixels 1 <<
// shift of them). False: the card's video is off.
typedef struct {
    const uint16_t* src;                // NULL: the border's colour only
    uint16_t        border;
    int             x0, pw;
    uint16_t        rgb[PIC_W];
} row_t;

static bool row_of(int y, int width, int shift, row_t* r) {
    if (!fmv_shows()) {
        return false;
    }
    const int    shown = LOAD(s_shown);
    const pic_t* p     = shown >= 0 && !cl.blank ? &s_q[shown] : NULL;
    r->border = (uint16_t)(((cl.border >> 19) & 31) << 11 | ((cl.border >> 10) & 63) << 5 | ((cl.border >> 3) & 31));
    r->src    = NULL;
    r->x0 = r->pw = 0;
    if (p) {
        int row = (y >> 1) + (p->h - AMIGA_SCREEN_LINES) / 2;
        if (row >= 0 && row < p->h) {
            row_rgb(p, row, r->rgb);
            r->src = r->rgb;
        }
        r->pw   = p->w << shift;
        r->x0   = (width - r->pw) / 2;
    }
    return true;
}

// The line where it has the Amiga's colour 0 (as through a genlock): the
// card's. True: all of the line was.
static bool put(int y, uint16_t* dst, int width, int shift, const row_t* r) {
    const uint16_t key = amiga_screen_line_colour0(y);
    bool           all = true;
    for (int x = 0; x < width; x++) {
        if (dst[x] == key) {
            int fx = x - r->x0;
            dst[x] = r->src && fx >= 0 && fx < r->pw ? r->src[fx >> shift] : r->border;
        } else {
            all = false;
        }
    }
    return all;
}

// The whole line from the card (an Amiga line of colour 0 only)
static void fill(uint16_t* dst, int width, int shift, const row_t* r) {
    int x = 0, x1 = r->src ? r->x0 : width, x2 = r->src ? r->x0 + r->pw : width;
    x1 = x1 < 0 ? 0 : x1;
    for (; x < x1 && x < width; x++) {
        dst[x] = r->border;
    }
    if (r->src) {
        const uint16_t* s = r->src + ((x - r->x0) >> shift);
        if (shift == 0) {
            int n = (x2 < width ? x2 : width) - x;
            if (n > 0) {
                memcpy(dst + x, s, (size_t)n * sizeof(uint16_t));
                x += n;
            }
        } else {
            for (; x < x2 && x < width; x++) {
                dst[x] = r->src[(x - r->x0) >> shift];
            }
        }
    }
    for (; x < width; x++) {
        dst[x] = r->border;
    }
}

// Most lines under a video are colour 0 only: the Amiga's line is then not
// drawn again while the core says it is the same (amiga_screen_line_key()),
// the card's row goes straight into it.
static uint32_t s_line_key[AMIGA_SCREEN_HEIGHT];
static uint8_t  s_line_all[AMIGA_SCREEN_HEIGHT];    // all colour 0 when last drawn

static void line(int y, uint16_t* dst, int width, int shift, void (*amiga)(int, uint16_t*)) {
    row_t r;
    if (!row_of(y, width, shift, &r)) {
        amiga(y, dst);
        return;
    }
    const bool     known = y >= 0 && y < AMIGA_SCREEN_HEIGHT;
    const uint32_t key   = amiga_screen_line_key(y);
    if ((known && s_line_all[y] && s_line_key[y] == key) || amiga == NULL) {
        fill(dst, width, shift, &r);
        return;
    }
    amiga(y, dst);
    const bool all = put(y, dst, width, shift, &r);
    if (known) {
        // (the key read before the line was drawn: a line that changed
        // meanwhile has another one the next time)
        s_line_key[y] = key;
        s_line_all[y] = all;
    }
}

void fmv_line(int y, uint16_t* dst) {
    int width = amiga_screen_width();
    line(y, dst, width, width > AMIGA_SCREEN_WIDTH ? 2 : 1, amiga_render_line_rgb565);
}

// (the Amiga's lores call draws lores screens only: for another screen the
// line is the card's, which fmv_covers() said it would be)
void fmv_line_lores(int y, uint16_t* dst) {
    line(y, dst, AMIGA_SCREEN_WIDTH / 2, 0, amiga_screen_lores() ? amiga_render_line_rgb565_lores : NULL);
}

// The view's rows as the P4's PPA takes YUV 4:2:0 (hal/color_types.h's
// OUYY_EVYY: a row of U Y Y, then a row of V Y Y, a U and a V for four
// pixels), w pixels wide from lores column x0: the planes as the decoder
// made them, no colours made here. A pair of rows takes its first row's U
// and V.
void fmv_rows_yuv(int y0, int ystep, int lines, int x0, int w, uint8_t* dst) {
    // (the picture's record as it is now, and its set kept from the decoder
    // while it is read)
    const int    shown = LOAD(s_shown);
    const pic_t  pic   = shown >= 0 ? s_q[shown] : (pic_t){0};
    const pic_t* p     = shown >= 0 && !cl.blank && pic.y ? &pic : NULL;
    STORE(s_reading, pic.y);
    // (the border's colour: BT.601, 16 to 235)
    const int     br = (cl.border >> 16) & 255, bg = (cl.border >> 8) & 255, bb = cl.border & 255;
    const uint8_t by = (uint8_t)(((66 * br + 129 * bg + 25 * bb + 128) >> 8) + 16);
    const uint8_t bu = (uint8_t)(((-38 * br - 74 * bg + 112 * bb + 128) >> 8) + 128);
    const uint8_t bv = (uint8_t)(((112 * br - 94 * bg - 18 * bb + 128) >> 8) + 128);
    // the picture's columns [a, b) of the row's w
    int a = w, b = w, from = 0;
    if (p) {
        a    = ((AMIGA_SCREEN_WIDTH / 2 - p->w) / 2 - x0) & ~1;
        b    = a + p->w;
        from = a < 0 ? -a : 0;
        a    = a < 0 ? 0 : a > w ? w : a;
        b    = b < a ? a : b > w ? w : b;
    }
    int crow = -1;
    for (int i = 0; i < lines; i++) {
        const int  y   = y0 + i * ystep;
        const int  row = p ? (y >> 1) + (p->h - AMIGA_SCREEN_LINES) / 2 : -1;
        const bool in  = p && row >= 0 && row < p->h;
        if (!(i & 1) || crow < 0) {
            crow = in ? row >> 1 : -1;
        }
        const uint8_t bc = i & 1 ? bv : bu;
        int           x  = 0;
        if (in && crow >= 0) {
            const uint8_t* ys = p->y + (size_t)row * p->ys + from;
            const uint8_t* cs = p->y + SET_Y + (i & 1 ? SET_C : 0) + (size_t)crow * p->cs + (from >> 1);
            for (; x < a; x += 2) {
                *dst++ = bc;
                *dst++ = by;
                *dst++ = by;
            }
            for (; x < b; x += 2) {
                *dst++  = *cs++;
                *dst++  = ys[0];
                *dst++  = ys[1];
                ys     += 2;
            }
        }
        for (; x < w; x += 2) {
            *dst++ = bc;
            *dst++ = by;
            *dst++ = by;
        }
    }
}

bool fmv_covers(int y0, int ystep, int lines) {
    if (!fmv_shows()) {
        return false;
    }
    for (int i = 0; i < lines; i++) {
        const int y = y0 + i * ystep;
        if (y < 0 || y >= AMIGA_SCREEN_HEIGHT || !s_line_all[y] || s_line_key[y] != amiga_screen_line_key(y)) {
            return false;
        }
    }
    return true;
}
