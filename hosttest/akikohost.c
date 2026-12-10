// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The CD32 on the PC: esp32ami's host program (core/.../host/host_main.c,
// AMI_CD=<.cue or .iso>, AMI_NVRAM=<file>) with the app's Akiko
// (components/port/akiko.c) linked in.

#include <stddef.h>

#include "akiko.h"

const amiga_akiko_t* host_akiko(const char* disc, const char* nvram) {
    akiko_nvram_file(nvram);
    if (!akiko_insert(disc)) {
        return NULL;
    }
    return akiko_hooks();
}
