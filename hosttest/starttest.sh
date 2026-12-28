#!/bin/sh
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
# Builds and runs hosttest/starttest.c: the app's start (main/main.c as it
# is, with components/port/startask.c) on the PC, its screens and questions
# played by the badge's keys alone, by a USB gamepad alone, by a USB mouse
# alone, and with a gamepad that is plugged in or pulled out while a
# question waits.
#   hosttest/starttest.sh [-v] [name of one case]
# -v: the screens (as their lines of text) and the app's log lines.
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/hosttest/build
mkdir -p "$out"
bsp=$root/managed_components/badgeteam__badge-bsp
hid=$root/managed_components/badgeteam__hid-host/include
menu=$root/port-kit/components/tpk_menu
[ -d "$bsp" ] || { echo "managed_components is missing: run 'make build' once" >&2; exit 2; }
[ -d "$menu" ] || { echo "port-kit is missing: git submodule update --init port-kit" >&2; exit 2; }
# The machines and how the port finds one, as they stand in port.c (which
# builds only for the badge)
python3 - "$root/components/port/port.c" "$out/starttest_port.inc" <<'PY'
import sys
source = open(sys.argv[1]).read()
def cut(start, end):
    a = source.index(start)
    return source[a : source.index(end, a) + len(end)]
open(sys.argv[2], "w").write(
    cut("const port_memory_t port_memory[PORT_MEMORY_COUNT] = {", "\n};\n")
    + cut("int port_memory_find(int model, int chip_kb, int slow_kb, int fast_kb) {", "\n}\n")
)
PY
# The stand-in headers first: bsp/input.h is the BSP's own, the gamepad's
# report the port kit's own
gcc -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -DAMIGA_RELEASE -DAPP_VERSION='"test"' -DPORT_SD_MOUNT='"card"' \
    -I "$root/hosttest/startstubs" -I "$bsp" -I "$hid" -I "$root/port-kit/components/tpk_badge_hid/include" \
    -I "$menu/include" -I "$root/components/port" -I "$out" \
    -o "$out/starttest" "$root/hosttest/starttest.c" "$root/main/main.c" "$root/components/port/startask.c" \
    "$root/components/port/settings.c" "$root/components/port/views.c"
# Each case makes its card in a folder of this run
work=$(mktemp -d "$out/starttest.XXXXXX")
code=0
(cd "$work" && "$out/starttest" "$@") || code=$?
python3 -c 'import shutil, sys; shutil.rmtree(sys.argv[1], ignore_errors=True)' "$work"
exit $code
