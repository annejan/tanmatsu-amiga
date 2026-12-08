// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Starts uae4all on the badge.

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#define AMIGA_SD_MOUNT "/sd"
#define AMIGA_FOLDER   "/amiga"
#define AMIGA_DATA_DIR AMIGA_SD_MOUNT AMIGA_FOLDER

/// Start the emulator on its own task with this Kickstart ROM and disk
/// image (full paths; df0 may be NULL for no disk). Returns at once.
void amiga_tanmatsu_start(const char* rom, const char* df0);

/// Leave the emulator and return to the launcher. Does not return.
void amiga_tanmatsu_quit(void);

#ifdef __cplusplus
}
#endif
