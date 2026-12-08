#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The reference trees for the PC checks, from the submodules in external/
# at the commits this repository pins: build/src-up (upstream), src-tune
# (+ the tune series), src-fix (+ the hang fixes as their author wrote them),
# src-pre40 (the app's patches before 40: 10 to 31, without the display fix).
set -euo pipefail
PROJ="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
B="$PROJ/hosttest/build"   # (fixed: the trees below it are replaced)
AMI_REV="$(git -C "$PROJ/external/esp32ami" rev-parse HEAD)"
EMU_REV="$(git -C "$PROJ/external/esp32emu" rev-parse HEAD)"
for t in up tune fix pre40; do
    d="$B/src-$t"
    rm -rf "$d"
    mkdir -p "$d/esp32ami" "$d/esp32emu"
    git -C "$PROJ/external/esp32ami" archive "$AMI_REV" components/amiga | tar -x -C "$d/esp32ami"
    git -C "$PROJ/external/esp32emu" archive "$EMU_REV" components/musashi components/emudbg | tar -x -C "$d/esp32emu"
done
patch -p1 -s -d "$B/src-tune" -i "$PROJ/patches/20-tune-all-identical-output.diff"
patch -p1 -s -d "$B/src-fix/esp32ami" -i "$PROJ/hosttest/ref/hang-fix-original.diff"
for p in "$PROJ"/patches/*.diff; do
    case "$(basename "$p")" in
        [0-3][0-9]-*) patch -p1 -s -d "$B/src-pre40" -i "$p" ;;
    esac
done
