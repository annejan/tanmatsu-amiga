// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include "esp_err.h"
typedef enum { BSP_STORAGE_TYPE_SDCARD } bsp_storage_type_t;
esp_err_t bsp_storage_mount(bsp_storage_type_t type, const char* path);
