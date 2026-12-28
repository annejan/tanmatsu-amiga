// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include "freertos/FreeRTOS.h"
typedef void* TaskHandle_t;
void       vTaskDelay(TickType_t ticks);
void       vTaskDelete(TaskHandle_t task);
BaseType_t xTaskCreate(void (*code)(void*), const char* name, unsigned stack, void* arg, int priority,
                       TaskHandle_t* task);
