// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The user's floppy images and ROMs are never changed. The link wraps fopen(),
// remove() and rename() (-Wl,--wrap=..., components/port/CMakeLists.txt) and
// refuses anything that would write, delete or move a file with one of
// these endings. esp32ami's floppy code then opens the image read-only and
// marks the disk write protected, so it never flushes tracks to it
// (floppy.c: fopen "r+b", then "rb"). Plain C: the host test links it too.
//
// Floppy images (.adf, .adz and .dms) may be written while the menu's "FD
// writes" is on (rofiles_adf_writable()): esp32ami packs a written .adz or
// .dms again into "<name>.new" and puts it in the old one's place (patches
// 52 and 53).
//
// Hard disk images (.hdf) are guarded only while the menu's "Hard disk
// writes" is off (rofiles_hdf_writable()): esp32ami then opens the image
// read-only and the Amiga sees a write-protected disk. With it on, the
// Amiga writes to the image in place, as to a real hard disk.

#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "rofiles.h"

FILE* __real_fopen(const char* path, const char* mode);
int   __real_remove(const char* path);
int   __real_rename(const char* from, const char* to);

FILE* __wrap_fopen(const char* path, const char* mode);
int   __wrap_remove(const char* path);
int   __wrap_rename(const char* from, const char* to);

static bool s_hdf_writable = true;
static bool s_adf_writable = false;

void rofiles_hdf_writable(bool on) {
    s_hdf_writable = on;
}

void rofiles_adf_writable(bool on) {
    s_adf_writable = on;
}

static bool guarded(const char* path) {
    static const char* const endings[] = {".adf", ".adz", ".dms", ".ipf", ".rp9", ".rom", ".zip", ".a500", ".cue", ".iso", ".wav", ".cdg"};
    if (path == NULL) {
        return false;
    }
    const size_t n = strlen(path);
    if (s_adf_writable && n >= 4 &&
        (strcasecmp(path + n - 4, ".adf") == 0 || strcasecmp(path + n - 4, ".adz") == 0 ||
         strcasecmp(path + n - 4, ".dms") == 0)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(endings) / sizeof(endings[0]); i++) {
        const size_t e = strlen(endings[i]);
        if (n >= e && strcasecmp(path + n - e, endings[i]) == 0) {
            return true;
        }
    }
    return !s_hdf_writable && n >= 4 && strcasecmp(path + n - 4, ".hdf") == 0;
}

#ifdef AMIGA_TEST_STATE
// The save state test (make ... TEST=1 STATE=1; port.c) runs on the owner's
// card with nobody there, and a state brings its drives' write protection
// with it. So this build writes, deletes and moves files in its own folder
// only (port.h: PORT_OWN), whatever a state says.
static bool outside(const char* path) {
    static const char own[] = "/sd/amiga-test/";
    return path == NULL || strncmp(path, own, sizeof(own) - 1) != 0;
}
#else
static bool outside(const char* path) {
    (void)path;
    return false;
}
#endif

static bool writes(const char* mode) {
    return mode != NULL && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'));
}

FILE* __wrap_fopen(const char* path, const char* mode) {
    if (writes(mode) && (guarded(path) || outside(path))) {
        errno = EROFS;
        return NULL;
    }
    return __real_fopen(path, mode);
}

int __wrap_remove(const char* path) {
    if (guarded(path) || outside(path)) {
        errno = EROFS;
        return -1;
    }
    return __real_remove(path);
}

int __wrap_rename(const char* from, const char* to) {
    if (guarded(from) || guarded(to) || outside(from) || outside(to)) {
        errno = EROFS;
        return -1;
    }
    return __real_rename(from, to);
}
