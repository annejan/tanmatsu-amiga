// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stdio.h>
extern int starttest_log;  // 1: the app's log lines show
#define STARTTEST_LOG(level, tag, ...)       \
    do {                                     \
        if (starttest_log) {                 \
            printf("    %s %s: ", level, tag); \
            printf(__VA_ARGS__);             \
            printf("\n");                    \
        }                                    \
    } while (0)
#define ESP_LOGI(tag, ...) STARTTEST_LOG("I", tag, __VA_ARGS__)
#define ESP_LOGW(tag, ...) STARTTEST_LOG("W", tag, __VA_ARGS__)
#define ESP_LOGE(tag, ...) STARTTEST_LOG("E", tag, __VA_ARGS__)
// (hosttest/padmousetest.c builds components/port/usb_hid.c, which sets levels)
#define ESP_LOG_ERROR 1
#define ESP_LOG_WARN  2
#define esp_log_level_set(tag, level) ((void)0)
