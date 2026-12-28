// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// For hosttest/starttest.c: what main/main.c needs of this header, on the PC.
#pragma once

#include <stddef.h>
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_SPIRAM   2
size_t heap_caps_get_free_size(int caps);
size_t heap_caps_get_largest_free_block(int caps);
