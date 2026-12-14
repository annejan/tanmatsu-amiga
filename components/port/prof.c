// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Debug builds: where core 1 spends its time. With /sd/amiga/profile on the
// card, a timer interrupt on core 1 keeps the interrupted program counter
// 10000 times a second, in a ring of the last 65536 (6.5 s of running: the
// menu's time is left out). A profile file that begins with "0" samples
// core 0 instead: the presenter's, the FMV card's and the sound's. leave() writes them to /sd/amiga/prof.bin; on
// the PC, tools/prof.py names the functions with the build's ELF.

#ifndef AMIGA_RELEASE

#include <stdio.h>
#include "driver/gptimer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "port.h"
#include "prof.h"
#include "riscv/csr.h"

#define PROF_N    65536u  // a power of two
#define PROF_FILE PORT_DIR "/prof.bin"

static const char*        TAG = "prof";
static uint32_t*          s_ring;
static volatile uint32_t  s_count;  // samples kept, ever
static volatile bool      s_on;
static gptimer_handle_t   s_timer;
static int                s_core;

static bool IRAM_ATTR sample(gptimer_handle_t timer, const gptimer_alarm_event_data_t* e, void* arg) {
    if (s_on) {
        s_ring[s_count & (PROF_N - 1)] = RV_READ_CSR(mepc);
        s_count++;
    }
    return false;
}

static void timer_on(void);

static void core0_task(void* arg) {
    timer_on();
    vTaskDelete(NULL);
}

void prof_start(void) {
    FILE* f = fopen(PORT_DIR "/profile", "r");
    if (!f) {
        return;
    }
    s_core = fgetc(f) == '0' ? 0 : 1;
    fclose(f);
    s_ring = heap_caps_calloc(PROF_N, sizeof(uint32_t), MALLOC_CAP_SPIRAM);
    if (!s_ring) {
        ESP_LOGW(TAG, "no memory for the samples");
        return;
    }
    if (s_core == 0) {
        xTaskCreatePinnedToCore(core0_task, "ami-prof", 3072, NULL, 10, NULL, 0);
    } else {
        timer_on();
    }
}

static void timer_on(void) {
    const gptimer_config_t cfg = {
        .clk_src       = GPTIMER_CLK_SRC_DEFAULT,
        .direction     = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,
    };
    const gptimer_alarm_config_t alarm = {
        .alarm_count                = 100,  // 10 kHz
        .reload_count               = 0,
        .flags.auto_reload_on_alarm = true,
    };
    const gptimer_event_callbacks_t cbs = {.on_alarm = sample};
    // The interrupt goes to the core that enables the timer
    if (gptimer_new_timer(&cfg, &s_timer) != ESP_OK || gptimer_set_alarm_action(s_timer, &alarm) != ESP_OK ||
        gptimer_register_event_callbacks(s_timer, &cbs, NULL) != ESP_OK || gptimer_enable(s_timer) != ESP_OK ||
        gptimer_start(s_timer) != ESP_OK) {
        ESP_LOGW(TAG, "no timer");
        return;
    }
    s_on = true;
    ESP_LOGW(TAG, "test: core %d sampled at 10 kHz, to " PROF_FILE " at the end", s_core);
}

void prof_pause(bool pause) {
    if (s_ring) {
        s_on = !pause;
    }
}

void prof_dump(void) {
    if (!s_ring) {
        return;
    }
    s_on = false;
    if (s_timer) {
        gptimer_stop(s_timer);
    }
    const uint32_t count = s_count;
    const uint32_t n     = count < PROF_N ? count : PROF_N;
    FILE*          f     = fopen(PROF_FILE, "wb");
    if (!f) {
        ESP_LOGW(TAG, "cannot write " PROF_FILE);
        return;
    }
    fwrite(&n, sizeof(n), 1, f);
    for (uint32_t i = count - n; i != count; i++) {
        fwrite(&s_ring[i & (PROF_N - 1)], sizeof(uint32_t), 1, f);
    }
    fclose(f);
    ESP_LOGI(TAG, "%lu samples written (%lu taken)", (unsigned long)n, (unsigned long)count);
}

#endif
