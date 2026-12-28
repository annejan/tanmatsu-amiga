// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stdint.h>
typedef uint32_t TickType_t;
typedef int      BaseType_t;
typedef unsigned UBaseType_t;
#define pdTRUE              1
#define pdFALSE             0
#define pdPASS              1
#define portMAX_DELAY       0xffffffffu
#define pdMS_TO_TICKS(ms)   ((TickType_t)(ms))  // (a tick is a millisecond here)
