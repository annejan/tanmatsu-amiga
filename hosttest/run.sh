#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# One case on the five core builds (make -C hosttest first):
#   [P40=<n>] run.sh <name> <kickstart.rom> <df0|-> <df1|-> <chip KB> <slow KB> <frames> <shots> [lmb frames]
# Compares the per-frame hashes (picture, sound, 68000 PC):
#   tune  == up     the tune series changes no output
#   pre40 == fix    with the hang fixes too, the tune series still changes nothing
#   app   vs pre40  patch 40 (BPLCON1 written while a line is shown) changes
#                   only pictures: the sound and the PC must be the same; the
#                   pictures that differ are counted and must be P40 (default
#                   0: a program that does not write BPLCON1 mid-line;
#                   Desert Dream, 17000 frames: P40=1518, the turning box)
#   app   vs up     where the hang fixes change the timing (counted, not judged)
# Checks that the disk images come out unchanged (sha256 and mtime), and
# turns the app build's pictures into PNGs in build/out (views too).
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
B="$HERE/build"
name=$1 rom=$2 df0=$3 df1=$4 chip=$5 slow=$6 frames=$7 shots=$8 lmb=${9:-}
out="$B/out"
mkdir -p "$out"
export AMI_TIME=1700000000 HT_CHIP=$chip HT_SLOW=$slow HT_SHOTS=$shots HT_LMB=$lmb
[ "$df0" != - ] && export HT_DF0=$df0 || unset HT_DF0
[ "$df1" != - ] && export HT_DF1=$df1 || unset HT_DF1

sums() { for d in "$df0" "$df1"; do [ "$d" != - ] && { sha256sum "$d"; stat -c '%Y %s' "$d"; }; done; }
before="$(sums)"
for v in up tune fix pre40 app; do
    views=; [ $v = app ] && views=1
    HT_VIEWS=$views HT_OUT="$out/$name-$v" HT_HASH="$out/$name-$v.txt" "$B/ht-$v" "$rom" "$frames" > "$out/$name-$v.log" 2>&1 &
done
wait
after="$(sums)"

ok=1
check() {  # <a> <b> <what>
    if cmp -s "$out/$name-$1.txt" "$out/$name-$2.txt"; then
        echo "$name: $1 == $2 ($frames frames: pictures, sound, PC) PASS"
    else
        local first
        first=$(diff <(cut -d' ' -f2- "$out/$name-$1.txt") <(cut -d' ' -f2- "$out/$name-$2.txt") | head -1)
        echo "$name: $1 != $2, first difference $first FAIL"
        ok=0
    fi
}
check tune up
check pre40 fix
if cmp -s <(cut -d' ' -f1,3,4 "$out/$name-app.txt") <(cut -d' ' -f1,3,4 "$out/$name-pre40.txt"); then
    p40=$(paste -d' ' "$out/$name-app.txt" "$out/$name-pre40.txt" | awk '$2 != $6' | wc -l)
    if [ "$p40" = "${P40:-0}" ]; then
        echo "$name: app vs pre40: sound and PC the same; $p40 of $frames pictures differ (patch 40, P40=${P40:-0}) PASS"
    else
        first=$(paste -d' ' "$out/$name-app.txt" "$out/$name-pre40.txt" | awk '$2 != $6 {print " (first: frame " $1 ")"; exit}')
        echo "$name: app vs pre40: sound and PC the same; $p40 of $frames pictures differ, not P40=${P40:-0}$first FAIL"
        ok=0
    fi
else
    first=$(diff <(cut -d' ' -f1,3,4 "$out/$name-app.txt") <(cut -d' ' -f1,3,4 "$out/$name-pre40.txt") | head -1)
    echo "$name: app vs pre40: the sound or the PC differ, first difference $first FAIL"
    ok=0
fi
differ=$(paste -d' ' "$out/$name-app.txt" "$out/$name-up.txt" | awk '$2 != $6 || $3 != $7' | wc -l)
pdiffer=$(paste -d' ' "$out/$name-app.txt" "$out/$name-up.txt" | awk '$2 != $6' | wc -l)
echo "$name: app vs up: $differ of $frames frames differ in picture or sound ($pdiffer in the picture)"
if [ "$before" = "$after" ]; then
    echo "$name: disk images unchanged (sha256, mtime, size) PASS"
else
    echo "$name: disk images CHANGED FAIL"; ok=0
fi
grep -h "write protected\|write modes\|end:" "$out/$name-app.log" | sed "s/^/$name: /"
for f in "$out/$name"-app-*.ppm "$out/$name"-up-?????.ppm; do
    [ -f "$f" ] && magick "$f" "${f%.ppm}.png" && rm -f "$f"
done
rm -f "$out/$name"-tune-*.ppm "$out/$name"-fix-*.ppm "$out/$name"-pre40-*.ppm
[ $ok = 1 ]
