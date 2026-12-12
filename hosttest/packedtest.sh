#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Packed floppy images (patch 48) on the app's core build (make -C hosttest
# first):
#   packedtest.sh <kickstart.rom> <frames> <disk> <disk> [disk ...]
# The same disk as .adf, .adz and .dms: each runs <frames> frames in DF0 on
# ht-app, and the per-frame hashes (picture, sound, 68000 PC) must be the
# same for all. Make an .adz with gzip: gzip -9 -n -c x.adf > x.adz
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
B="$HERE/build"
rom=$1 frames=$2
shift 2
out="$B/out/packed"
mkdir -p "$out"
export AMI_TIME=1700000000 HT_CHIP=512 HT_SLOW=512 HT_SHOTS=$frames
i=0
for d in "$@"; do
    HT_DF0="$d" HT_OUT="$out/$i" HT_HASH="$out/$i.txt" "$B/ht-app" "$rom" "$frames" > "$out/$i.log" 2>&1 &
    i=$((i + 1))
done
wait
ok=1
i=0
for d in "$@"; do
    if ! grep -q "DF0: $d" "$out/$i.log"; then
        echo "$(basename "$d"): did not go in FAIL"
        ok=0
    elif [ "$i" -gt 0 ] && ! cmp -s "$out/0.txt" "$out/$i.txt"; then
        echo "$(basename "$d"): $frames frames differ from $(basename "$1") FAIL"
        ok=0
    else
        echo "$(basename "$d"): $frames frames as $(basename "$1") PASS"
    fi
    i=$((i + 1))
done
[ $ok = 1 ]
