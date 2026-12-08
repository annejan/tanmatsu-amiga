// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// SDL 1.2 audio for DXX-Rebirth (similar/arch/sdl/digi_audio.cpp).
//
// The game opens the device in its own format (Descent 1: 11025 Hz, unsigned
// 8 bit, stereo) and mixes in an SDL callback. The codec runs at 44100 Hz,
// 16 bit stereo (audio.c). The audio task on core 1 asks for codec frames;
// they are made from blocks the game's callback fills, with linear
// interpolation between the game's samples. The music is added to that.

#include <SDL.h>

#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static char const TAG[] = "sdl-audio";

static SemaphoreHandle_t lock;     // SDL_LockAudio(); recursive, as in SDL 1.2
static SDL_AudioSpec spec;         // what the game asked for
static volatile bool opened;
static volatile bool paused = true;
static bool task_started;

static Uint8* block;               // one callback's worth, in the game's format
static int block_frames;           // frames in a block
static int block_bytes;
static int frame_bytes;
static uint32_t step;              // game frames per codec frame, 16.16 fixed point

// Interpolation state: the frame position in the current block (16.16), and
// the last frame of the previous block, so that interpolation runs across.
static uint32_t pos;
static int frames_in_block;
static int16_t prev_l, prev_r;

static inline void read_frame(int i, int16_t* l, int16_t* r)
{
    if (i < 0) {
        *l = prev_l;
        *r = prev_r;
        return;
    }
    const int ch = spec.channels;
    switch (spec.format) {
        case AUDIO_U8: {
            const Uint8* p = block + i * ch;
            *l = (int16_t)((p[0] - 128) << 8);
            *r = (ch > 1) ? (int16_t)((p[1] - 128) << 8) : *l;
            break;
        }
        case AUDIO_S8: {
            const Sint8* p = (const Sint8*)block + i * ch;
            *l = (int16_t)(p[0] << 8);
            *r = (ch > 1) ? (int16_t)(p[1] << 8) : *l;
            break;
        }
        default: {  // AUDIO_S16LSB
            const int16_t* p = (const int16_t*)block + i * ch;
            *l = p[0];
            *r = (ch > 1) ? p[1] : *l;
            break;
        }
    }
}

static void refill(void)
{
    if (frames_in_block > 0) {
        read_frame(frames_in_block - 1, &prev_l, &prev_r);
    }
    memset(block, spec.silence, block_bytes);
    xSemaphoreTakeRecursive(lock, portMAX_DELAY);
    if (opened && !paused && spec.callback != NULL) {
        spec.callback(spec.userdata, block, block_bytes);
    }
    xSemaphoreGiveRecursive(lock);
    frames_in_block = block_frames;
}

static void fill_sound(int16_t* out, int frames)
{
    if (!opened || paused) {
        memset(out, 0, (size_t)frames * 2 * sizeof(int16_t));
        return;
    }
    for (int n = 0; n < frames; n++) {
        int i = (int)(pos >> 16);
        while (i >= frames_in_block) {
            pos -= (uint32_t)frames_in_block << 16;
            refill();
            i = (int)(pos >> 16);
        }
        // Between game frame i-1 and i: the block's first frame interpolates
        // from the last frame of the previous block.
        int16_t l0, r0, l1, r1;
        read_frame(i - 1, &l0, &r0);
        read_frame(i, &l1, &r1);
        const int32_t t = (int32_t)(pos & 0xFFFF);
        out[2 * n] = (int16_t)(l0 + (((l1 - l0) * t) >> 16));
        out[2 * n + 1] = (int16_t)(r0 + (((r1 - r0) * t) >> 16));
        pos += step;
    }
}

static void fill(int16_t* out, int frames)
{
    fill_sound(out, frames);
}

int SDL_OpenAudio(SDL_AudioSpec* desired, SDL_AudioSpec* obtained)
{
    if (opened) {
        SDL_SetError("Audio device is already opened");
        return -1;
    }
    if (desired->format != AUDIO_U8 && desired->format != AUDIO_S8 && desired->format != AUDIO_S16LSB) {
        SDL_SetError("Unsupported audio format 0x%x", desired->format);
        return -1;
    }
    if (desired->freq <= 0 || desired->freq > AUDIO_SAMPLE_RATE || desired->channels < 1 || desired->channels > 2) {
        SDL_SetError("Unsupported audio rate or channels");
        return -1;
    }
    if (lock == NULL) {
        lock = xSemaphoreCreateRecursiveMutex();
    }

    spec = *desired;
    spec.silence = (spec.format == AUDIO_U8) ? 0x80 : 0;
    if (spec.samples == 0) {
        spec.samples = 1024;
    }
    frame_bytes = spec.channels * ((spec.format == AUDIO_S16LSB) ? 2 : 1);
    block_frames = spec.samples;
    block_bytes = block_frames * frame_bytes;
    spec.size = block_bytes;
    free(block);
    block = (Uint8*)heap_caps_malloc(block_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (block == NULL) {
        SDL_SetError("Out of memory");
        return -1;
    }
    step = (uint32_t)(((uint64_t)spec.freq << 16) / AUDIO_SAMPLE_RATE);
    pos = 0;
    frames_in_block = 0;
    prev_l = prev_r = 0;
    paused = true;
    if (obtained != NULL) {
        *obtained = spec;
    }
    opened = true;

    if (!task_started) {
        if (audio_start(fill) != ESP_OK) {
            opened = false;
            SDL_SetError("Could not start the codec");
            return -1;
        }
        task_started = true;
    }
    ESP_LOGI(TAG, "Opened %d Hz, format 0x%x, %d channels, %d frames per block", spec.freq, spec.format,
             spec.channels, block_frames);
    return 0;
}

void SDL_PauseAudio(int pause_on)
{
    paused = pause_on != 0;
}

SDL_audiostatus SDL_GetAudioStatus(void)
{
    return !opened ? SDL_AUDIO_STOPPED : (paused ? SDL_AUDIO_PAUSED : SDL_AUDIO_PLAYING);
}

void SDL_LockAudio(void)
{
    if (lock != NULL) {
        xSemaphoreTakeRecursive(lock, portMAX_DELAY);
    }
}

void SDL_UnlockAudio(void)
{
    if (lock != NULL) {
        xSemaphoreGiveRecursive(lock);
    }
}

// The codec task keeps running and plays silence.
void SDL_CloseAudio(void)
{
    SDL_LockAudio();
    opened = false;
    paused = true;
    SDL_UnlockAudio();
}

void SDL_MixAudio(Uint8* dst, const Uint8* src, Uint32 len, int volume)
{
    // Only for the game's own format, at full volume or scaled.
    if (spec.format == AUDIO_S16LSB) {
        int16_t* d = (int16_t*)dst;
        const int16_t* s = (const int16_t*)src;
        for (Uint32 i = 0; i < len / 2; i++) {
            int v = d[i] + (s[i] * volume) / SDL_MIX_MAXVOLUME;
            d[i] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        }
    } else if (spec.format == AUDIO_U8) {
        for (Uint32 i = 0; i < len; i++) {
            int v = (dst[i] - 128) + ((src[i] - 128) * volume) / SDL_MIX_MAXVOLUME;
            dst[i] = (Uint8)((v > 127 ? 127 : (v < -128 ? -128 : v)) + 128);
        }
    }
}
