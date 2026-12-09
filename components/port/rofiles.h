// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The guard of the user's files (rofiles.c): floppy images and ROMs are
// never written; hard disk images (.hdf) only while this allows it.

#pragma once

#include <stdbool.h>

// True (the default): .hdf files may be opened for writing. False: they
// are refused as the floppy images are, so a hard disk opened after this
// is write protected.
void rofiles_hdf_writable(bool on);
