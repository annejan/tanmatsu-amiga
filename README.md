# Amiga 500 for Tanmatsu

An Amiga 500 on the [Tanmatsu](https://tanmatsu.cloud) and the Konsool, the
ESP32-P4 badges of badge.team: the OCS chipset with 1 MB of chip RAM, sound,
a joystick on the arrow keys and the badge's keyboard as the Amiga's.

The emulator is [uae4all](https://codeberg.org/rofl0r/uae4all) with the
[Musashi](https://github.com/kstenerud/Musashi) 68000 core, both as
unchanged git submodules. This repository adds the code between the two
(`components/amiga/glue/`), the badge's platform layer
(`components/amiga/port/`) and one patch to uae4all's blitter
(`components/amiga/patches/`), which the build applies to copies of three
files: without it, filled vector objects show as outlines or not at all.

Status: it boots Kickstart 1.3 and 3.1 on a Tanmatsu and plays a demo with
music. The emulation keeps time; heavy scenes are drawn at 12 to 14 frames a
second. A USB mouse works. Not tested: the Konsool, a USB keyboard or gamepad. Not there
yet: more memory than 1 MB of chip RAM (disks that want 512 KB of chip and
512 KB of other RAM do not run), a second drive, saved states.

## What you need

Bring your own: the app has no Kickstart ROM and no disks. On the SD card,
in the folder `/amiga`:

| Path | What |
|---|---|
| `kick.rom` | A Kickstart ROM of an Amiga 500: 1.3 (34.5) or 3.1 (40.63), 256 or 512 KB. A Kickstart is under copyright: use the ROM of your own Amiga, or buy one (Amiga Forever, AmigaOS 3.2). |
| other `*.rom` | More Kickstart ROMs. With more than one, the app asks which. |
| `*.adf`, `*.adz` | Disk images |
| `data/` | uae4all's own pictures: `make install-data` copies them from the submodule |

A Kickstart for the Amiga 1200 (3.1 rev 40.68) needs a 68020 and does not
start.

## Keys

| Key | On the Amiga |
|---|---|
| The keyboard | The Amiga's keyboard |
| Arrow keys | Joystick in port 2 (and the cursor keys) |
| Left space | The joystick's button |
| Middle and right space | Space |
| Logo key | Left Amiga |
| Fn + Alt | Right Amiga |
| Fn + F1 to F4 | F7 to F10 |
| Fn + Backspace, Fn + Tab | Del, Help |
| Fn + up | Full speed while held |
| Volume keys | Speaker volume |
| Power button | The menu: back, another disk in DF0, reset, leave. Twice: leave at once. |

A USB mouse is the Amiga's mouse in port 1.

## Building

```
git submodule update --init
make build DEVICE=tanmatsu           # debug build: log in /amiga/log.txt
make build DEVICE=tanmatsu RELEASE=1 # release build
make install-sd DEVICE=tanmatsu      # onto the SD card, over badgelink
make install-data                    # uae4all's pictures, once
```

`make install` puts the app in the badge's AppFS instead. The build needs a
C compiler for the build machine too: Musashi makes its opcode handlers with
a small program.

## How it is put together

- uae4all's FAME 68000 core is not built. `glue/m68k_intrf_musashi.cpp`
  gives uae4all the same interface on Musashi.
- uae4all draws and plays through SDL 1.2. `port/sdl12_*.c` is the part of
  SDL 1.2 that it uses, on the badge's display, sound and keys (from
  [tanmatsu-descent](https://github.com/annejan/tanmatsu-descent)).
- uae4all's start menu is not built. The app asks for the Kickstart and the
  disk before the emulator starts, and has its own menu on the power button.

## Licence

GPL-3.0-or-later as a whole. UAE and uae4all are under the GNU General
Public License, Musashi under the MIT licence. See `LICENSE` and
`REUSE.toml`. Amiga and Kickstart are trademarks of their owners; this is
not an official product.
