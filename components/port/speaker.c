// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// See speaker.h. From the uae4all port's port/audio.c (this repository, up
// to 0.1.0), changed to take its sound from esp32ami and to run on core 0.
//
// The codec runs 16-bit stereo Philips I2S at 44100 Hz, the rate esp32ami
// makes (AMIGA_AUDIO_HZ). A block the codec does not take at once is
// offered again, the same block, until it is taken: the emulation task
// sees that the codec stands still (speaker_taken() does not move) and
// paces itself by the timer instead (port.c).

#include "speaker.h"

#include <string.h>

#include "gapfade.h"

#include "amiga.h"
#include "bsp/audio.h"
#include "driver/i2s_common.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static char const TAG[] = "speaker";

// 256 frames is 5.8 ms
#define BLOCK_FRAMES 256

static i2s_chan_handle_t s_i2s;
static TaskHandle_t      s_task;
static volatile bool     s_running;
static volatile bool     s_paused;  // the emulation stands still (the menu): silence
static volatile uint32_t s_taken, s_short;
static int               s_volume = 100;  // the BSP keeps 100 below where the speaker clips

// In internal RAM: the output path does not wait for PSRAM
static int16_t s_block[BLOCK_FRAMES * 2];

static gapfade_t s_fade;  // a gap in the sound without a click

static void speaker_task(void* arg) {
    (void)arg;
    while (s_running) {
        int        n      = 0;
        const bool paused = s_paused;
        if (paused) {
            // Silence, and the sound that waits stays for later: nothing is
            // taken from the ring and nothing is counted short
            memset(s_block, 0, sizeof(s_block));
        } else {
            n = amiga_audio_render(s_block, BLOCK_FRAMES);
            if (n < 0) {
                n = 0;
            }
        }
        if (!paused && gapfade_block(&s_fade, s_block, BLOCK_FRAMES, n) > 0) {
            // The ring ran dry: the sound fades out, and in again after the
            // gap (gapfade.h); silence at once would click
            s_short++;
        }
        n = paused ? 0 : BLOCK_FRAMES;
        // The badge has one speaker, and the codec plays one channel of the
        // two on it. An Amiga puts voices 0 and 3 left, 1 and 2 right, so a
        // tune loses half its voices: both channels get the mix.
        for (int i = 0; i < n; i++) {
            const int16_t m  = (int16_t)(((int32_t)s_block[2 * i] + s_block[2 * i + 1]) >> 1);
            s_block[2 * i]     = m;
            s_block[2 * i + 1] = m;
        }
        const uint8_t* data = (const uint8_t*)s_block;
        size_t         left = sizeof(s_block);
        while (left > 0 && s_running) {
            size_t    written = 0;
            esp_err_t res     = i2s_channel_write(s_i2s, data, left, &written, pdMS_TO_TICKS(100));
            if (res == ESP_ERR_INVALID_STATE) {
                // Something turned the channel off: turn it on again
                if (i2s_channel_enable(s_i2s) == ESP_OK) {
                    bsp_audio_set_amplifier(true);
                }
                vTaskDelay(1);
            } else if (res != ESP_OK && written == 0) {
                vTaskDelay(1);  // and the same block again
            }
            data += written;
            left -= written;
        }
        if (left == 0) {
            s_taken++;
        }
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t speaker_start(void) {
    esp_err_t res = bsp_audio_get_i2s_handle(&s_i2s);
    if (res != ESP_OK || s_i2s == NULL) {
        ESP_LOGE(TAG, "no I2S: %s", esp_err_to_name(res));
        return res != ESP_OK ? res : ESP_ERR_NOT_FOUND;
    }
    // The BSP starts the codec at 44100 Hz; say so anyway (the clock only
    // changes while the channel is off)
    if (i2s_channel_disable(s_i2s) == ESP_OK) {
        res = bsp_audio_set_rate(AMIGA_AUDIO_HZ);
        if (res != ESP_OK) {
            ESP_LOGW(TAG, "rate: %s", esp_err_to_name(res));
        }
        res = i2s_channel_enable(s_i2s);
        if (res != ESP_OK) {
            ESP_LOGE(TAG, "I2S on: %s", esp_err_to_name(res));
            return res;
        }
    }
    speaker_set_volume(s_volume);
    bsp_audio_set_amplifier(true);
    gapfade_init(&s_fade);
    s_running = true;
    if (xTaskCreatePinnedToCore(speaker_task, "ami-snd", 4096, NULL, 8, &s_task, 0) != pdPASS) {
        s_running = false;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void speaker_stop(void) {
    s_running = false;
    for (int i = 0; i < 50 && s_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    bsp_audio_set_amplifier(false);
}

void speaker_set_volume(int percent) {
    s_volume = percent < 0 ? 0 : percent > 100 ? 100 : percent;
    esp_err_t res = bsp_audio_set_volume((float)s_volume);
    if (res != ESP_OK) {
        ESP_LOGW(TAG, "volume: %s", esp_err_to_name(res));
    }
}

void speaker_pause(bool paused) {
    s_paused = paused;
}

int speaker_get_volume(void) {
    return s_volume;
}

uint32_t speaker_taken(void) {
    return s_taken;
}

uint32_t speaker_short(void) {
    return s_short;
}

int speaker_stack_left(void) {
    TaskHandle_t t = s_task;
    return t ? (int)uxTaskGetStackHighWaterMark(t) : -1;
}
