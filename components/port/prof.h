// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Debug builds: core 1's program counter, sampled (prof.c)

#pragma once

#include <stdbool.h>

void prof_start(void);          // on core 1; only with /sd/amiga/profile
void prof_pause(bool pause);    // the menu's time is left out
void prof_dump(void);           // to /sd/amiga/prof.bin
