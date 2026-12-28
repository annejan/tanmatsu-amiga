// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
// The picture is a list of the lines of text in it: starttest.c
typedef struct {
    int w, h;
} pax_buf_t;
typedef struct {
    float x, y;
} pax_vec2f;
typedef int pax_font_t;
typedef enum { PAX_BUF_16_565RGB } pax_buf_type_t;
typedef enum { PAX_O_UPRIGHT, PAX_O_ROT_CCW, PAX_O_ROT_HALF, PAX_O_ROT_CW } pax_orientation_t;
bool  pax_buf_init(pax_buf_t* buf, void* mem, int w, int h, pax_buf_type_t type);
void  pax_buf_destroy(pax_buf_t* buf);
void  pax_buf_reversed(pax_buf_t* buf, bool reversed);
void  pax_buf_set_orientation(pax_buf_t* buf, pax_orientation_t orientation);
int   pax_buf_get_width(const pax_buf_t* buf);
int   pax_buf_get_height(const pax_buf_t* buf);
void* pax_buf_get_pixels(pax_buf_t* buf);
void  pax_background(pax_buf_t* buf, uint32_t colour);
void  pax_simple_rect(pax_buf_t* buf, uint32_t colour, float x, float y, float w, float h);
