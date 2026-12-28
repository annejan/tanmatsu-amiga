#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Does a save state's layout still have the number it was released with?
#   hosttest/statelayout.sh [<kickstart.rom> <frames> <state of an older layout>]
# (make -C hosttest ht-app first.) The lengths of the sections with a fixed
# length, as this source writes them, must be the lines of its
# AMIGA_STATE_VERSION in hosttest/state-layout.txt. A field more or less in
# a unit's state changes a length: without a new number, the states of the
# released version are then refused as damaged and the Amiga is reset.
# With the three arguments also: a state of an older layout (same machine:
# HT_CHIP, HT_SLOW, HT_FAST as for hosttest) is refused in the running
# machine with the right words, and the run goes on as without it.
set -e
here=$(cd "$(dirname "$0")" && pwd)
ht=$here/build/ht-app
out=$here/build/out/layout
mkdir -p "$out"
HT_LAYOUT=1 "$ht" > "$out/now.txt"
version=$(head -n 1 "$out/now.txt")
awk -v v="$version" '$0 == v { on = 1 } on && $0 == "" { exit } on { print }' "$here/state-layout.txt" > "$out/want.txt"
bad=0
if [ ! -s "$out/want.txt" ]; then
    echo "state layout FAIL: hosttest/state-layout.txt has no block for $version: add these lines to it"
    cat "$out/now.txt"
    bad=1
elif ! cmp -s "$out/now.txt" "$out/want.txt"; then
    echo "state layout FAIL: the layout changed and $version is still its number."
    echo "Give it the next AMIGA_STATE_VERSION and a block of its own in hosttest/state-layout.txt:"
    diff "$out/want.txt" "$out/now.txt" || true
    bad=1
else
    echo "state layout: $version, $(($(wc -l < "$out/now.txt") - 1)) sections as recorded PASS"
fi
if [ $# -ge 3 ]; then
    AMI_TIME=1700000000 HT_OUT="$out/plain" HT_HASH="$out/plain.txt" "$ht" "$1" "$2" > "$out/plain.log" 2>&1
    AMI_TIME=1700000000 HT_OUT="$out/older" HT_HASH="$out/older.txt" HT_GOON=1 HT_LOADAT="$(($2 / 2)):$3" \
        "$ht" "$1" "$2" > "$out/older.log" 2>&1
    if grep -q 'this state is from an older version' "$out/older.log" && cmp -s "$out/plain.txt" "$out/older.txt"; then
        echo "an older state at frame $(($2 / 2)): refused as from an older version, the $2 frames as without it PASS"
    else
        echo "an older state at frame $(($2 / 2)) FAIL: $(grep -a "$(basename "$3")" "$out/older.log" | tail -n 1)"
        bad=1
    fi
fi
exit $bad
