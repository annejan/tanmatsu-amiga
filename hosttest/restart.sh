#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# The menu's restart (another Kickstart or memory, the disks left in) on
# the app's core build (make -C hosttest first):
#   restart.sh <kick-before.rom> <kick-after.rom> <disk.adf|-> <chip KB> <slow KB> <frames before> <frames after>
# Runs the machine <frames before> frames with the first Kickstart (512 KB
# chip and 512 KB slow), sets it up again with the second one and the
# given memory, and runs <frames after> frames. Against a fresh start with
# the second Kickstart, that memory and the disk:
#   - without a disk the pictures and the sound must be the same, frame by
#     frame. The 68000's PC may differ in a few frames: some state outlives
#     amiga_init() (where it is, is not known), and it changes only when
#     the PC is sampled, not what the Amiga shows or plays. The script
#     gives the number of such frames;
#   - with a disk they may differ: a drive's speed varies a little from turn
#     to turn, by the turn's number, and the drive keeps turning through a
#     reset or a restart (esp32ami's floppy.c, as a real drive). Then the
#     disk must still be read and the 68000 must not halt; build/out gets
#     the last frame of both runs (restart-fresh-*.png, restart-again-*.png).
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
B="$HERE/build"
before=$1 after=$2 disk=$3 chip=$4 slow=$5 n0=$6 n1=$7
out="$B/out"
mkdir -p "$out"
export AMI_TIME=1700000000
[ "$disk" != - ] && export HT_DF0=$disk || unset HT_DF0
rm -f "$out"/restart-*.ppm "$out"/restart-*.png
HT_CHIP=$chip HT_SLOW=$slow HT_HASH="$out/restart-fresh.txt" HT_SHOTS=$n1 HT_OUT="$out/restart-fresh" \
    "$B/ht-app" "$after" "$n1" > "$out/restart-fresh.log" 2>&1
HT_CHIP=512 HT_SLOW=512 HT_RESTART="$((n0 + 1)):$after:$chip:$slow" HT_HASH="$out/restart-again.txt" \
    HT_SHOTS=$((n0 + n1)) HT_OUT="$out/restart-again" "$B/ht-app" "$before" "$((n0 + n1))" > "$out/restart-again.log" 2>&1
for f in "$out"/restart-*.ppm; do
    [ -f "$f" ] && magick "$f" "${f%.ppm}.png" && rm -f "$f"
done
what="$(basename "$before") -> $(basename "$after") ${chip}+${slow} KB, $(basename "$disk")"
# The frames after the restart against the fresh run's, renumbered:
# columns picture, sound, PC
pairs="$(paste -d' ' <(cut -d' ' -f2- "$out/restart-fresh.txt") <(tail -n "$n1" "$out/restart-again.txt" | cut -d' ' -f2-))"
differ=$(awk '$1 != $4 || $2 != $5' <<< "$pairs" | wc -l)
pc_only=$(awk '$1 == $4 && $2 == $5 && $3 != $6' <<< "$pairs" | wc -l)
end="$(grep -h '^end:' "$out/restart-again.log")"
if [ "$differ" = 0 ]; then
    echo "restart: $what: $n1 frames with the picture and the sound of a fresh start" \
        "($pc_only with another PC) PASS"
elif [ "$disk" = - ]; then
    echo "restart: $what: $differ of $n1 frames differ in picture or sound from a fresh start FAIL"
    exit 1
elif echo "$end" | grep -q 'halted 0' && ! echo "$end" | grep -q 'df0 reads 0$'; then
    echo "restart: $what: $differ of $n1 frames differ (the drive's turns); disk read, no halt PASS"
    echo "restart:   fresh: $(grep -h '^end:' "$out/restart-fresh.log")"
    echo "restart:   again: $end"
else
    echo "restart: $what: $end FAIL"
    exit 1
fi
