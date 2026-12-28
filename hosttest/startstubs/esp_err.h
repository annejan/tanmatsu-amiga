// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

typedef int esp_err_t;
#define ESP_OK   0
#define ESP_FAIL (-1)
static inline const char* esp_err_to_name(esp_err_t err) {
    return err == ESP_OK ? "ESP_OK" : "ESP_FAIL";
}
