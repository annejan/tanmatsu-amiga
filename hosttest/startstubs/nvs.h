// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stddef.h>
#include "esp_err.h"
typedef int nvs_handle_t;
#define NVS_READONLY 0
esp_err_t nvs_open(const char* name, int mode, nvs_handle_t* handle);
esp_err_t nvs_get_str(nvs_handle_t handle, const char* key, char* value, size_t* size);
void      nvs_close(nvs_handle_t handle);
