#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Save states on the app's build (make -C hosttest first):
#   statetest.sh <name> <kickstart.rom> <df0|-> <df1|-> <chip KB> <slow KB> <frames> <frame>[,<frame>...]
# Runs the case once without saving and once saving the state after each
# given frame N: both must give the same hashes (saving changes nothing).
# Then each state goes into a fresh machine (no disks: the state puts its
# own back) and into one that ran 50 frames without a disk first; each
# runs on to <frames>: the picture, sound and PC hashes of frames N+1 on
# must be the reference's. The disk images must not change.
set -uo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
B="$HERE/build"
name=$1 rom=$2 df0=$3 df1=$4 chip=$5 slow=$6 frames=$7 at=$8
out="$B/out/states"
mkdir -p "$out"
export AMI_TIME=1700000000 HT_CHIP=$chip HT_SLOW=$slow
unset HT_SHOTS HT_LMB HT_VIEWS HT_SAVE HT_LOAD HT_LOADAT
sums() { for d in "$df0" "$df1"; do [ "$d" != - ] && { sha256sum "$d"; stat -c '%Y %s' "$d"; }; done; }
before="$(sums)"
ok=1
run() {  # <tag> <df0> <df1> [VAR=value...]
    local tag=$1 a=$2 b=$3
    shift 3
    (
        [ "$a" != - ] && export HT_DF0=$a || unset HT_DF0
        [ "$b" != - ] && export HT_DF1=$b || unset HT_DF1
        export HT_OUT="$out/$name-$tag" HT_HASH="$out/$name-$tag.txt" "$@"
        "$B/ht-app" "$rom" "$frames" > "$out/$name-$tag.log" 2>&1
    )
}
run plain "$df0" "$df1" &
run saved "$df0" "$df1" HT_SAVE="$at" HT_STATE="$out/$name" &
wait
if cmp -s "$out/$name-plain.txt" "$out/$name-saved.txt"; then
    echo "$name: saving after frames $at changes nothing ($frames frames: pictures, sound, PC) PASS"
else
    echo "$name: saving changed the run FAIL"; ok=0
fi
grep -h "^saved" "$out/$name-saved.log" | sed "s|$out/||; s/^/$name: /"
for n in ${at//,/ }; do
    run load$n - - HT_LOAD="$out/$name-$n.ast" &
    run loadat$n - - HT_LOADAT="50:$out/$name-$n.ast" &
done
wait
for n in ${at//,/ }; do
    want=$(awk -v n="$n" '$1 > n' "$out/$name-plain.txt" | md5sum)
    for t in load loadat; do
        what=$([ $t = load ] && echo "a fresh machine" || echo "a running one")
        got=$(awk -v n="$n" '$1 > n' "$out/$name-$t$n.txt" | md5sum)
        count=$(awk -v n="$n" '$1 > n' "$out/$name-$t$n.txt" | wc -l)
        if [ "$want" = "$got" ] && [ "$count" -eq $((frames - n)) ]; then
            echo "$name: state of frame $n into $what: frames $((n + 1))-$frames the same PASS"
        else
            first=$(diff <(awk -v n="$n" '$1 > n' "$out/$name-plain.txt") <(awk -v n="$n" '$1 > n' "$out/$name-$t$n.txt") | head -2 | tr '\n' ' ')
            echo "$name: state of frame $n into $what: differs, $first FAIL"; ok=0
        fi
    done
done
if [ "$before" = "$(sums)" ]; then
    echo "$name: disk images unchanged (sha256, mtime, size) PASS"
else
    echo "$name: disk images CHANGED FAIL"; ok=0
fi
[ $ok = 1 ]
