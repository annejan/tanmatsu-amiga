// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CD32's FMV card (the MPEG module) for esp32ami (amiga_config_t.fmv):
// its control register, its L64111 (MPEG sound) and its CL450 (MPEG-1
// video), with pl_mpeg as the decoder of both. The card's ROM (cd32fmv.rom,
// 256 KB) holds the CD32's driver and its Video CD player. Plain C: the
// host test links it too.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "amiga.h"

// The card with this ROM (256 KB, kept by the caller): its memory and its
// decoders. False: no memory, no card. Before amiga_init(). Again: the
// card as after a reset, in the same memory. fmv_off(): the card stays
// but shows nothing (a machine without it); fmv_stop() frees it all, and
// is not for while fmv_service() or fmv_line() may run.
bool fmv_start(const uint8_t* rom);
void fmv_off(void);
void fmv_stop(void);

// For a log: pictures decoded, pictures shown, times a picture was due and
// the decoder had none, times the sound had no frame to play, B pictures not
// decoded, (the badge) the microseconds the sound's decoder took and those
// the pictures' colour conversion took, and times the decoder dropped its
// stream to catch up (all since the start; free running)
void fmv_counts(uint32_t c[8]);

// The hooks for amiga_config_t.fmv (NULL without fmv_start())
const amiga_fmv_t* fmv_hooks(void);

// The video decoder: decodes a picture of what the CL450 was sent, if a
// whole one is there and there is room for it: 0 for none, 1 for a picture
// decoded, 2 for a B picture not decoded (the decoder was behind: the picture
// before it stays). With fmv_async(true) it is up to the host to call it often (a task
// of its own: the decoder's time off the emulator's); else the card's
// lines call it.
int  fmv_service(void);
void fmv_async(bool on);

// The sound's decoder: decodes the frames the L64111 was sent and has not
// decoded yet; how many. With fmv_async(true) a task of the host's calls it
// every few milliseconds (not the one of fmv_service(): a picture takes
// longer than a frame of sound lasts); else a frame is decoded when its
// turn to play comes.
int fmv_sound_service(void);

// The card's picture (the presenter's task). It shows where the Amiga's
// picture has colour 0, as through a genlock: fmv_line() and
// fmv_line_lores() are amiga_render_line_rgb565() and its lores call with
// the card's picture in. fmv_shows(): the card's video is on. fmv_picture():
// a number that changes with the card's picture (0: off).
//
// fmv_covers(): every one of the view's lines (y0, y0 + ystep, ...) was
// colour 0 only when fmv_line() last drew it and is still the same: the
// presenter can then take fmv_line_lores() for a screen that is not lores
// too (half the pixels to move: the card's picture is 352 wide).
bool     fmv_shows(void);
uint32_t fmv_picture(void);
void     fmv_line(int y, uint16_t* dst);
void     fmv_line_lores(int y, uint16_t* dst);
bool     fmv_covers(int y0, int ystep, int lines);

// For a view the card's picture covers (fmv_covers()), on the badge: its
// rows as the P4's PPA takes YUV 4:2:0 (a row of U Y Y, then a row of V Y
// Y: 3 bytes for 2 pixels), w pixels (even) from lores column x0 (even),
// `lines` rows (even) from line y0 in steps of ystep. The PPA makes the
// colours and scales: no colour work here.
void fmv_rows_yuv(int y0, int ystep, int lines, int x0, int w, uint8_t* dst);
