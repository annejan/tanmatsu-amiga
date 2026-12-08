// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: BSD-2-Clause
//
// The Amiga's sound on the badge's codec: a task on core 0 takes blocks
// from esp32ami's sound ring and writes them to I2S, which paces it.

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// Starts the task. Fails when the badge has no sound device.
esp_err_t speaker_start(void);
void      speaker_stop(void);

// While paused the speaker plays silence: it takes no sound from the
// Amiga and counts no block short
void speaker_pause(bool paused);

void speaker_set_volume(int percent);
int  speaker_get_volume(void);

// Blocks the codec has taken: stands still when the codec takes nothing
uint32_t speaker_taken(void);
// Blocks that were short of sound (the rest filled with silence)
uint32_t speaker_short(void);
// The task's stack left, in bytes (-1: not running)
int speaker_stack_left(void);
