#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Names the functions in a debug build's core-1 samples (prof.bin, from
# components/port/prof.c): prof.py prof.bin application.elf [nm] [top]
import bisect, collections, struct, subprocess, sys

data = open(sys.argv[1], 'rb').read()
elf = sys.argv[2]
nm = sys.argv[3] if len(sys.argv) > 3 else 'riscv32-esp-elf-nm'
top = int(sys.argv[4]) if len(sys.argv) > 4 else 40
n = struct.unpack_from('<I', data)[0]
pcs = struct.unpack_from('<%dI' % n, data, 4)

syms = []
for line in subprocess.run([nm, '-S', '--defined-only', elf], capture_output=True, text=True).stdout.splitlines():
    f = line.split()
    if len(f) == 4 and f[2] in 'tTwW':
        syms.append((int(f[0], 16), int(f[1], 16), f[3]))
syms.sort()
starts = [s[0] for s in syms]

def name(pc):
    i = bisect.bisect_right(starts, pc) - 1
    if i >= 0 and pc < syms[i][0] + max(syms[i][1], 1):
        return syms[i][2]
    if 0x48000000 <= pc < 0x4c000000:
        return '(translated 68EC020 code, PSRAM)'
    return '(unknown %08x)' % (pc & 0xfffff000)

c = collections.Counter(name(pc) for pc in pcs)
print('%d samples (%.1f s at 10 kHz)' % (n, n / 10000))
for f, k in c.most_common(top):
    print('%6.2f%%  %6d  %s' % (100 * k / n, k, f))
