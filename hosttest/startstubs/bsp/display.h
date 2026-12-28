// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef enum { BSP_DISPLAY_COLOR_FORMAT_16_565RGB = 1 } bsp_display_color_format_t;
typedef enum { BSP_DISPLAY_ENDIAN_LITTLE, BSP_DISPLAY_ENDIAN_BIG } bsp_display_endianness_t;
typedef enum {
    BSP_DISPLAY_ROTATION_0,
    BSP_DISPLAY_ROTATION_90,
    BSP_DISPLAY_ROTATION_180,
    BSP_DISPLAY_ROTATION_270
} bsp_display_rotation_t;
esp_err_t bsp_display_get_parameters(size_t* h_res, size_t* v_res, bsp_display_color_format_t* format,
                                     bsp_display_endianness_t* endian);
bsp_display_rotation_t bsp_display_get_default_rotation(void);
esp_err_t bsp_display_blit(int x, int y, size_t w, size_t h, const void* pixels);
esp_err_t bsp_display_wait(uint32_t ticks);
