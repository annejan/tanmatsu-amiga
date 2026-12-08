// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The parts of SDL 1.2 that DXX-Rebirth uses and that are not video, input or
// sound: start-up, errors, time, RWops, and the joystick and CD-ROM functions
// (there are no joysticks or CD drives yet).

#include <SDL.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// Start-up

static Uint32 initialized;

int SDL_Init(Uint32 flags)
{
    return SDL_InitSubSystem(flags);
}

int SDL_InitSubSystem(Uint32 flags)
{
    initialized |= flags;
    return 0;
}

void SDL_QuitSubSystem(Uint32 flags)
{
    initialized &= ~flags;
}

Uint32 SDL_WasInit(Uint32 flags)
{
    return initialized & (flags ? flags : 0xFFFFFFFFu);
}

void SDL_Quit(void)
{
    initialized = 0;
}

const SDL_version* SDL_Linked_Version(void)
{
    static SDL_version version = {SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL};
    return &version;
}

// Errors

static char error_text[256];

void SDL_SetError(const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error_text, sizeof(error_text), fmt, ap);
    va_end(ap);
}

char* SDL_GetError(void)
{
    return error_text;
}

void SDL_ClearError(void)
{
    error_text[0] = '\0';
}

// Time

Uint32 SDL_GetTicks(void)
{
    return (Uint32)(esp_timer_get_time() / 1000);
}

// Sleeps through FreeRTOS for whole ticks and busy-waits the rest, so that a
// short wait in the frame limiter is not rounded up to a 10 ms tick.
void SDL_Delay(Uint32 ms)
{
    int64_t end = esp_timer_get_time() + (int64_t)ms * 1000;
    TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks > 1) {
        vTaskDelay(ticks - 1);
    }
    int64_t left;
    while ((left = end - esp_timer_get_time()) > 0) {
        // vTaskDelay(1) sleeps to the next 10 ms tick: only when that much
        // is left, or uae4all's 50 Hz pacing comes out up to 8 ms late.
        if (left > 11000) {
            vTaskDelay(1);
        } else {
            esp_rom_delay_us((uint32_t)left);
        }
    }
}

// RWops

SDL_RWops* SDL_AllocRW(void)
{
    SDL_RWops* rw = (SDL_RWops*)calloc(1, sizeof(SDL_RWops));
    if (rw == NULL) {
        SDL_SetError("Out of memory");
    }
    return rw;
}

void SDL_FreeRW(SDL_RWops* area)
{
    free(area);
}

static int SDLCALL stdio_seek(SDL_RWops* rw, int offset, int whence)
{
    if (fseek(rw->hidden.stdio.fp, offset, whence) != 0) {
        SDL_SetError("fseek failed");
        return -1;
    }
    return (int)ftell(rw->hidden.stdio.fp);
}

static int SDLCALL stdio_read(SDL_RWops* rw, void* ptr, int size, int maxnum)
{
    size_t n = fread(ptr, size, maxnum, rw->hidden.stdio.fp);
    if (n == 0 && ferror(rw->hidden.stdio.fp)) {
        SDL_SetError("fread failed");
        return -1;
    }
    return (int)n;
}

static int SDLCALL stdio_write(SDL_RWops* rw, const void* ptr, int size, int num)
{
    size_t n = fwrite(ptr, size, num, rw->hidden.stdio.fp);
    if (n == 0 && ferror(rw->hidden.stdio.fp)) {
        SDL_SetError("fwrite failed");
        return -1;
    }
    return (int)n;
}

static int SDLCALL stdio_close(SDL_RWops* rw)
{
    if (rw->hidden.stdio.autoclose) {
        fclose(rw->hidden.stdio.fp);
    }
    SDL_FreeRW(rw);
    return 0;
}

SDL_RWops* SDL_RWFromFP(FILE* fp, int autoclose)
{
    SDL_RWops* rw = SDL_AllocRW();
    if (rw != NULL) {
        rw->seek = stdio_seek;
        rw->read = stdio_read;
        rw->write = stdio_write;
        rw->close = stdio_close;
        rw->hidden.stdio.fp = fp;
        rw->hidden.stdio.autoclose = autoclose;
    }
    return rw;
}

SDL_RWops* SDL_RWFromFile(const char* file, const char* mode)
{
    if (file == NULL || mode == NULL) {
        SDL_SetError("SDL_RWFromFile(): No file or no mode specified");
        return NULL;
    }
    FILE* fp = fopen(file, mode);
    if (fp == NULL) {
        SDL_SetError("Couldn't open %s", file);
        return NULL;
    }
    SDL_RWops* rw = SDL_RWFromFP(fp, 1);
    if (rw == NULL) {
        fclose(fp);
    }
    return rw;
}

static int SDLCALL mem_seek(SDL_RWops* rw, int offset, int whence)
{
    Uint8* base = rw->hidden.mem.base;
    Uint8* pos;
    switch (whence) {
        case RW_SEEK_SET:
            pos = base + offset;
            break;
        case RW_SEEK_CUR:
            pos = rw->hidden.mem.here + offset;
            break;
        case RW_SEEK_END:
            pos = rw->hidden.mem.stop + offset;
            break;
        default:
            SDL_SetError("Unknown value for 'whence'");
            return -1;
    }
    if (pos < base) {
        pos = base;
    }
    if (pos > rw->hidden.mem.stop) {
        pos = rw->hidden.mem.stop;
    }
    rw->hidden.mem.here = pos;
    return (int)(pos - base);
}

static int SDLCALL mem_read(SDL_RWops* rw, void* ptr, int size, int maxnum)
{
    if (size <= 0 || maxnum <= 0) {
        return 0;
    }
    size_t avail = (size_t)(rw->hidden.mem.stop - rw->hidden.mem.here);
    size_t num = avail / size;
    if (num > (size_t)maxnum) {
        num = maxnum;
    }
    memcpy(ptr, rw->hidden.mem.here, num * size);
    rw->hidden.mem.here += num * size;
    return (int)num;
}

static int SDLCALL mem_write(SDL_RWops* rw, const void* ptr, int size, int num)
{
    if (size <= 0 || num <= 0) {
        return 0;
    }
    size_t avail = (size_t)(rw->hidden.mem.stop - rw->hidden.mem.here);
    if ((size_t)num * size > avail) {
        num = (int)(avail / size);
    }
    memcpy(rw->hidden.mem.here, ptr, (size_t)num * size);
    rw->hidden.mem.here += (size_t)num * size;
    return num;
}

static int SDLCALL mem_write_const(SDL_RWops* rw, const void* ptr, int size, int num)
{
    (void)rw;
    (void)ptr;
    (void)size;
    (void)num;
    SDL_SetError("Can't write to read-only memory");
    return -1;
}

static int SDLCALL mem_close(SDL_RWops* rw)
{
    SDL_FreeRW(rw);
    return 0;
}

SDL_RWops* SDL_RWFromMem(void* mem, int size)
{
    SDL_RWops* rw = SDL_AllocRW();
    if (rw != NULL) {
        rw->seek = mem_seek;
        rw->read = mem_read;
        rw->write = mem_write;
        rw->close = mem_close;
        rw->hidden.mem.base = (Uint8*)mem;
        rw->hidden.mem.here = (Uint8*)mem;
        rw->hidden.mem.stop = (Uint8*)mem + size;
    }
    return rw;
}

SDL_RWops* SDL_RWFromConstMem(const void* mem, int size)
{
    SDL_RWops* rw = SDL_RWFromMem((void*)mem, size);
    if (rw != NULL) {
        rw->write = mem_write_const;
    }
    return rw;
}

// Joysticks and the mouse: sdl12_events.c
