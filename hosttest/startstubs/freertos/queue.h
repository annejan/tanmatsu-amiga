// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include "freertos/FreeRTOS.h"
typedef void* QueueHandle_t;
BaseType_t  xQueueReceive(QueueHandle_t queue, void* item, TickType_t ticks);
BaseType_t  xQueueSend(QueueHandle_t queue, const void* item, TickType_t ticks);
BaseType_t  xQueueReset(QueueHandle_t queue);
UBaseType_t uxQueueMessagesWaiting(QueueHandle_t queue);
