#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs hosttest/amenutest.c: the Amiga's menu (components/port/amenu.c)
# with the port kit's tpk_menu on the PC, played through the BSP's own input
# events and the kit's own gamepad report by the kit's scripted badge.
#   hosttest/amenutest.sh [folder for pictures]
# Every picture that the menu draws in parts is compared with the whole page
# drawn anew (TPK_MENU_CHECK_DRAW).
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/hosttest/build
mkdir -p "$out"
bsp=$root/managed_components/badgeteam__badge-bsp
hid=$root/managed_components/badgeteam__hid-host/include
menu=$root/port-kit/components/tpk_menu
[ -d "$bsp" ] || { echo "managed_components is missing: run 'make build' once" >&2; exit 2; }
[ -d "$menu" ] || { echo "port-kit is missing: git submodule update --init port-kit" >&2; exit 2; }
gcc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -DTPK_MENU_COUNT_PIXELS -DTPK_MENU_CHECK_DRAW \
    -I "$menu/test/stubs" -I "$bsp" -I "$hid" -I "$root/port-kit/components/tpk_badge_hid/include" \
    -I "$menu/include" -I "$menu/src" -I "$menu/test" -I "$root/components/port" \
    -o "$out/amenutest" "$root/hosttest/amenutest.c" "$root/components/port/amenu.c" \
    "$menu/src/tpk_menu.c" "$menu/src/tpk_menu_draw.c" "$menu/src/tpk_menu_font.c"
if [ "$1" = "--keys" ]; then
    # A badge script on the PC: amenutest.sh --keys "<steps>" [folder]
    [ -n "$3" ] && mkdir -p "$3"
    "$out/amenutest" "$@"
    code=$?
    [ -n "$3" ] && set -- "$3" || exit $code
    python3 - "$1" <<'PY' || true
import pathlib, sys
from PIL import Image
for p in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm")):
    Image.open(p).save(p.with_suffix(".png"))
    p.unlink()
PY
    exit $code
elif [ -n "$1" ]; then
    mkdir -p "$1"
    "$out/amenutest" "$1"
    # PNG beside each picture, when Python has PIL
    python3 - "$1" <<'PY' || true
import pathlib, sys
from PIL import Image
for p in sorted(pathlib.Path(sys.argv[1]).glob("*.ppm")):
    Image.open(p).save(p.with_suffix(".png"))
    p.unlink()
PY
else
    "$out/amenutest"
fi
