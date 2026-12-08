/*
 * SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The part of SDL_image 1.2 that DXX-Rebirth uses (port/sdl12_image.c).
 */

#ifndef DXX_TANMATSU_SDL_IMAGE_H
#define DXX_TANMATSU_SDL_IMAGE_H

#include "SDL.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDL_IMAGE_MAJOR_VERSION 1
#define SDL_IMAGE_MINOR_VERSION 2
#define SDL_IMAGE_PATCHLEVEL 12

#define SDL_IMAGE_VERSION(X)                       \
    {                                              \
        (X)->major = SDL_IMAGE_MAJOR_VERSION;      \
        (X)->minor = SDL_IMAGE_MINOR_VERSION;      \
        (X)->patch = SDL_IMAGE_PATCHLEVEL;         \
    }

const SDL_version* IMG_Linked_Version(void);
int IMG_Init(int flags);
void IMG_Quit(void);
SDL_Surface* IMG_LoadPCX_RW(SDL_RWops* src);

#ifdef __cplusplus
}
#endif

#endif
