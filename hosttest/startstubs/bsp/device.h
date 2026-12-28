// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include "bsp/display.h"
#include "esp_err.h"
typedef struct {
    struct {
        bsp_display_color_format_t requested_color_format;
        int                        num_fbs;
    } display;
} bsp_configuration_t;
esp_err_t bsp_device_initialize(const bsp_configuration_t* configuration);
void      bsp_device_restart_to_launcher(void);
