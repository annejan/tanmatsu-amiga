#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Do the files of a released version still load in this tree?
#   hosttest/compattest.sh [tag] [amiga500.cfg files of a badge...]   (default tag: v0.16.4)
# The choices: hosttest/compattest.c is built with components/port/settings.c
# of the tag (from git) and with this tree's. The released program writes
# amiga500.cfg, this tree's reads it, and the other way round.
# The save states: their file's head is read by components/port/port.c, which
# builds only for the badge, so no program reads one here. The script says
# instead which of the lines that write and read a state differ from the tag's.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
tag=${1:-v0.16.4}
[ $# -gt 0 ] && shift
out=$root/hosttest/build/compat
old=$out/$tag
rm -rf "$out"
mkdir -p "$old" "$out/files"
git -C "$root" archive "$tag" components/port/settings.c components/port/settings.h components/port/drawrate.h \
    components/port/port.c | tar -x -C "$old"
gcc -O1 -g -Wall -Wextra -Werror -I "$old/components/port" -o "$out/compat_old" "$root/hosttest/compattest.c" \
    "$old/components/port/settings.c"
gcc -O1 -g -Wall -Wextra -Werror -I "$root/components/port" -o "$out/compat_new" "$root/hosttest/compattest.c" \
    "$root/components/port/settings.c"
bad=0
f=$out/files/amiga500.cfg
count=$("$out/compat_new" count)
n=0
while [ "$n" -lt "$count" ]; do
    "$out/compat_old" write "$f" "$n"
    wrote=$("$out/compat_old" read "$f")
    read=$("$out/compat_new" read "$f")
    "$out/compat_new" write "$f" "$n"
    back=$("$out/compat_old" read "$f")
    if [ "$wrote" != "$read" ] || [ "$wrote" != "$back" ] || [ -z "$wrote" ]; then
        echo "choices $n FAIL: $tag wrote '$wrote', this tree reads '$read', $tag reads this tree's as '$back'"
        bad=1
    fi
    n=$((n + 1))
done
echo "amiga500.cfg of $tag: $count files read, each value as it was written; $tag reads this tree's files too"
for cfg in "$@"; do
    was=$("$out/compat_old" read "$cfg")
    now=$("$out/compat_new" read "$cfg")
    if [ "$was" = "$now" ] && [ -n "$was" ]; then
        echo "$(basename "$cfg"): both read $now"
    else
        echo "$(basename "$cfg") FAIL: $tag reads '$was', this tree '$now'"
        bad=1
    fi
done

# The save states: the same text?
part() {  # <port.c> <first line> : from that line to the function's or the block's end
    awk -v first="$2" 'index($0, first) == 1 { on = 1 } on { print } on && /^(}|#define STATE_HEADER_V2)/ { exit }' "$1"
}
for first in '#define STATE_MAGIC' 'static void state_path(' 'static bool save_state(' 'static bool load_state('; do
    part "$old/components/port/port.c" "$first" > "$out/was.txt"
    part "$root/components/port/port.c" "$first" > "$out/now.txt"
    [ -s "$out/now.txt" ] || { echo "port.c has no '$first' any more: read the state code by hand"; bad=1; continue; }
    lines=$(diff "$out/was.txt" "$out/now.txt" | grep -c '^[<>]' || true)
    if [ "$lines" = 0 ]; then
        echo "save states, '$first': the text of $tag ($(wc -l < "$out/now.txt") lines)"
    else
        echo "save states, '$first': $lines lines differ from $tag:"
        diff "$out/was.txt" "$out/now.txt" | grep '^[<>]' | sed 's/^/    /'
    fi
done
core=$(git -C "$root" diff --stat "$tag" -- patches external tools/get-core.sh components/port/akiko.c components/port/cdtv.c | tail -n 1)
if [ -z "$core" ]; then
    echo "save states: the emulator (patches, submodules) and the CD32's and the CDTV's memory code are the files of $tag"
else
    echo "save states: the emulator or the memory code changed since $tag ($core): test a state of $tag on the badge"
fi
echo "save states: no file of $tag was read here (port.c builds only for the badge)"
[ $bad = 0 ] && echo "compat: the choices of $tag load: ok" || { echo "compat: FAILED"; exit 1; }
