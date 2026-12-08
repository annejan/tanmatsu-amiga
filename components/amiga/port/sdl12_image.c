// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The part of SDL_image that DXX-Rebirth uses: reading 8-bit PCX pictures
// (title screens, briefings) in similar/2d/pcx.cpp.

#include <SDL.h>
#include <SDL_image.h>

#include <stdlib.h>
#include <string.h>

const SDL_version* IMG_Linked_Version(void)
{
    static SDL_version version = {SDL_IMAGE_MAJOR_VERSION, SDL_IMAGE_MINOR_VERSION, SDL_IMAGE_PATCHLEVEL};
    return &version;
}

int IMG_Init(int flags)
{
    return flags;
}

void IMG_Quit(void)
{
}

static int read_all(SDL_RWops* src, void* buf, int len)
{
    return SDL_RWread(src, buf, 1, len) == len;
}

// PCX: a 128-byte header, run-length coded rows, and for 8-bit pictures a
// 0x0C byte and a 768-byte palette at the end of the file.
SDL_Surface* IMG_LoadPCX_RW(SDL_RWops* src)
{
    if (src == NULL) {
        SDL_SetError("No source");
        return NULL;
    }
    const int start = SDL_RWtell(src);
    Uint8 header[128];
    if (!read_all(src, header, sizeof(header))) {
        SDL_SetError("PCX header is short");
        return NULL;
    }
    const int encoding = header[2];
    const int bpp = header[3];
    const int xmin = header[4] | (header[5] << 8);
    const int ymin = header[6] | (header[7] << 8);
    const int xmax = header[8] | (header[9] << 8);
    const int ymax = header[10] | (header[11] << 8);
    const int planes = header[65];
    const int bytes_per_line = header[66] | (header[67] << 8);
    const int w = xmax - xmin + 1;
    const int h = ymax - ymin + 1;
    if (header[0] != 10 || encoding != 1 || bpp != 8 || planes != 1 || w <= 0 || h <= 0 || bytes_per_line < w) {
        SDL_SetError("Only 8-bit run-length coded PCX pictures");
        return NULL;
    }

    // The rest of the file at once: the RWops reads through PhysFS, which is
    // slow byte by byte.
    const int end = SDL_RWseek(src, 0, RW_SEEK_END);
    const int data_len = end - start - (int)sizeof(header);
    SDL_RWseek(src, start + (int)sizeof(header), RW_SEEK_SET);
    if (data_len < 769) {
        SDL_SetError("PCX file is short");
        return NULL;
    }
    Uint8* data = (Uint8*)malloc(data_len);
    if (data == NULL) {
        SDL_SetError("Out of memory");
        return NULL;
    }
    if (!read_all(src, data, data_len)) {
        free(data);
        SDL_SetError("PCX read failed");
        return NULL;
    }

    SDL_Surface* surface = SDL_CreateRGBSurface(SDL_SWSURFACE, w, h, 8, 0, 0, 0, 0);
    if (surface == NULL) {
        free(data);
        return NULL;
    }

    const Uint8* in = data;
    const Uint8* in_end = data + data_len - 769;
    Uint8* line = (Uint8*)malloc(bytes_per_line);
    if (line == NULL) {
        free(data);
        SDL_FreeSurface(surface);
        SDL_SetError("Out of memory");
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        int x = 0;
        while (x < bytes_per_line && in < in_end) {
            Uint8 c = *in++;
            int count = 1;
            if ((c & 0xC0) == 0xC0) {
                count = c & 0x3F;
                c = (in < in_end) ? *in++ : 0;
            }
            while (count-- > 0 && x < bytes_per_line) {
                line[x++] = c;
            }
        }
        memset(line + x, 0, bytes_per_line - x);
        memcpy((Uint8*)surface->pixels + y * surface->pitch, line, w);
    }
    free(line);

    const Uint8* pal = data + data_len - 769;
    if (pal[0] != 0x0C) {
        free(data);
        SDL_FreeSurface(surface);
        SDL_SetError("PCX picture has no palette");
        return NULL;
    }
    SDL_Color colors[256];
    for (int i = 0; i < 256; i++) {
        colors[i].r = pal[1 + 3 * i];
        colors[i].g = pal[2 + 3 * i];
        colors[i].b = pal[3 + 3 * i];
        colors[i].unused = 0;
    }
    SDL_SetColors(surface, colors, 0, 256);
    free(data);
    return surface;
}
