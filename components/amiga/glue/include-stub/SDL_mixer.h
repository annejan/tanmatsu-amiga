// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later

/* Empty stand-in: src/menu/menu.cpp includes <SDL_mixer.h> unconditionally,
 * but only calls Mix_* under MENU_MUSIC, which this build does not define.
 * Lets the build run without SDL_mixer development files. */
