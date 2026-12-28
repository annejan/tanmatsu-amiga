// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include "pax_gfx.h"
pax_vec2f pax_draw_text(pax_buf_t* buf, uint32_t colour, const pax_font_t* font, float size, float x, float y,
                        const char* text);
pax_vec2f pax_text_size(const pax_font_t* font, float size, const char* text);
