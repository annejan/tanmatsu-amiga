#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Draws the app's icons: a red and white chequered ball on a grey-blue tile.
# Run from the repository root: tools/mkicon.py
import math
from PIL import Image

def icon(size, scale=8):
    n = size * scale
    img = Image.new("RGB", (n, n), (0x5A, 0x78, 0xA0))
    px = img.load()
    cx, cy, r = n * 0.5, n * 0.5, n * 0.40
    tilt = math.radians(-20)
    for y in range(n):
        for x in range(n):
            dx, dy = (x - cx) / r, (y - cy) / r
            d2 = dx * dx + dy * dy
            if d2 > 1.0:
                # a soft shadow, lower right
                sx, sy = (x - cx - n * 0.06) / r, (y - cy - n * 0.06) / r
                if sx * sx + sy * sy <= 1.0:
                    px[x, y] = (0x3C, 0x52, 0x70)
                continue
            dz = math.sqrt(1.0 - d2)
            # turn the ball a little, then squares of longitude and latitude
            rx = dx * math.cos(tilt) - dy * math.sin(tilt)
            ry = dx * math.sin(tilt) + dy * math.cos(tilt)
            lat = math.asin(max(-1.0, min(1.0, ry)))
            lon = math.atan2(rx, dz)
            red = (math.floor(lat / (math.pi / 6)) + math.floor(lon / (math.pi / 6))) % 2 == 0
            shade = 0.55 + 0.45 * dz
            c = (0xE0, 0x20, 0x20) if red else (0xF4, 0xF4, 0xF4)
            px[x, y] = tuple(int(v * shade) for v in c)
    return img.resize((size, size), Image.LANCZOS)

for s in (16, 32, 64):
    icon(s).save(f"metadata/icon{s}.png")
