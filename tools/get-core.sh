#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Makes core/ (not in git): copies of the emulator's three ESP-IDF components
# from the git submodules, with patches/*.diff applied in name order:
#   10-*, 11-*  the port's build changes (esp32ami's amiga component, Musashi)
#   20-*        the tune series with identical output
#   30-*, 31-*  the two hang fixes (COPJMP read strobe, the blitter's free slots)
#   40-*        the display: BPLCON1 written while a line is shown
#   41-*        save states (amiga_state_save(), amiga_state_load())
#   42-*        the colours of a PAL monitor (amiga_set_crt_colours())
#   43-*        sprite registers written before the sprite's DMA slot
#
#   core/esp32ami/components/amiga      from external/esp32ami
#   core/esp32emu/components/musashi    from external/esp32emu
#   core/esp32emu/components/emudbg     from external/esp32emu
#
# The submodules stay as they are: the copies come from their checked-out
# commits (git archive), so a change in a submodule's files is not taken.
# Runs again only when a submodule's commit, a patch or this script changed
# (core/.patched). The build (CMakeLists.txt) and make run it.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CORE="$HERE/core"
PATCHES="$HERE/patches"
AMI="$HERE/external/esp32ami"
EMU="$HERE/external/esp32emu"

rev() {   # <submodule>: its checked-out commit; must be the one this repository pins
    local dir="$1" have want
    if ! have="$(git -C "$dir" rev-parse --verify -q HEAD 2>/dev/null)" || [ ! -e "$dir/.git" ]; then
        echo "get-core: $dir is missing: run git submodule update --init" >&2
        exit 1
    fi
    want="$(git -C "$HERE" ls-files -s -- "${dir#"$HERE"/}" 2>/dev/null | awk '{print $2}')"
    if [ -n "$want" ] && [ "$have" != "$want" ]; then
        echo "get-core: $dir is at ${have:0:7}, this repository pins ${want:0:7}: run git submodule update" >&2
        exit 1
    fi
    echo "$have"
}
AMI_REV="$(rev "$AMI")"
EMU_REV="$(rev "$EMU")"

stamp="$( { echo "$AMI_REV $EMU_REV"; cat "$PATCHES"/*.diff "${BASH_SOURCE[0]}"; } | sha256sum | cut -d' ' -f1)"
if [ -f "$CORE/.patched" ] && [ "$(cat "$CORE/.patched")" = "$stamp" ]; then
    exit 0
fi

echo "get-core: esp32ami ${AMI_REV:0:7}, esp32emu ${EMU_REV:0:7} into core/"
rm -rf "$CORE"
mkdir -p "$CORE/esp32ami" "$CORE/esp32emu"
git -C "$AMI" archive "$AMI_REV" components/amiga | tar -x -C "$CORE/esp32ami"
git -C "$EMU" archive "$EMU_REV" components/musashi components/emudbg | tar -x -C "$CORE/esp32emu"

for p in "$PATCHES"/*.diff; do
    echo "get-core: applying $(basename "$p")"
    if command -v patch >/dev/null; then
        patch -p1 -s -N --no-backup-if-mismatch -d "$CORE" -i "$p"
    else
        # git apply as a plain patch program: no repository above core/ counts
        GIT_CEILING_DIRECTORIES="$HERE" git -C "$CORE" apply -p1 "$p"
    fi
done
echo "$stamp" > "$CORE/.patched"
