#!/bin/bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# hosttest/cd32host.sh [extra gcc flags]: esp32ami's host program
# (core/.../host/host_main.c) as the app's core with the 68EC020's
# translator through rvsim, and the app's Akiko linked in (the CD32:
# AMI_CD=, AMI_NVRAM=). Gives hosttest/build/cd32/ami_host.
# Example: hosttest/cd32host.sh -DAKIKO_DEBUG
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
PROJ="$(dirname "$HERE")"
AMI=$PROJ/core/esp32ami/components/amiga
M=$PROJ/core/esp32emu/components/musashi
E=$PROJ/core/esp32emu/components/emudbg
PORT=$PROJ/components/port
B=$HERE/build/cd32
mkdir -p "$B"
CF="-O2 -g -w $* -I$PORT -DM68K_INSTRUCTION_HOOK=2 -DM68K_RUNTIME -DM68K_NO_BUS_ERRORS -DM68K_PROGRAM_READS \
    -DM68K_HOST_LOOP -DAMI_JIT -DM68K_ONE_UNIT -fno-pie -I$AMI/include -I$AMI -I$M -I$M/musashi -I$M/generated -I$E/include"
STATE='-DM68K_STATE_ATTR=__attribute__((section("jitstate")))'
# (cpu_unit.c includes mem.c)
srcs="$(ls "$AMI"/*.c | grep -v '/mem.c$') $M/musashi/m68kdasm.c $M/musashi/softfloat/softfloat.c $M/m68k_dbg.c"
srcs="$srcs $E/emudbg.c $E/emudbg_posix.c $AMI/host/rvsim.c $PORT/akiko.c $PORT/cdimage.c $HERE/akikohost.c"
cd "$B"
rm -f ./*.o
for s in $srcs; do
    gcc $CF "$STATE" -c "$s" -o "$(basename "$s" .c).o" &
done
wait
gcc $CF "$STATE" -no-pie "$AMI/host/host_main.c" ./*.o -lm -lpthread -lz -o ami_host
echo "$B/ami_host"
