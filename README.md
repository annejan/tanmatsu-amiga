# Amiga emulator for Tanmatsu

An Amiga 500, Amiga 1200 or Amiga CD32 on the [Tanmatsu](https://tanmatsu.cloud), the
ESP32-P4 badge of badge.team. The A500 has a 68000 and the OCS chipset
(with the ECS Agnus for 1 or 2 MB of chip RAM, as Commodore's
[Amiga 500 Plus](https://en.wikipedia.org/wiki/Amiga_500#Amiga_500_Plus)).
The A1200 has the 68EC020 and the AGA chipset, with 2 MB of chip RAM. Both
have PAL, sound, two floppy drives, a hard disk, fast RAM, a joystick on
the arrow keys and the badge's keyboard as the Amiga's keyboard. The A500,
the A1200 and the CD32 also have save states. The CD32 is an A1200 with Akiko and a CD drive: it
plays CD images (`.cue` with `.iso` and `.wav` files, or an `.iso`), with
their CD music, and has the CD32's pad. With the ROM of the CD32's FMV card
it also plays Video CDs and the MPEG clips of CD32 discs. The app was called Amiga 500 Plus from 0.3.1 to
0.5.0, and Amiga emulator from 0.6.0.

The emulator is Robert Lucencic's
[esp32ami](https://github.com/rlucencic/esp32ami), with the
[Musashi](https://github.com/kstenerud/Musashi) 68000 core of Karl Stenerud
as his [esp32emu](https://github.com/rlucencic/esp32emu) has it. Both are
unchanged git submodules. The build applies 21 patches to copies of them
(see [The emulator and the patches](#the-emulator-and-the-patches)).

Version 0.1.0 of this app used uae4all. In heavy scenes uae4all showed 12
to 14 pictures a second. Version 0.2.0 uses esp32ami. It keeps the
emulation at 50 frames a second, and the panel shows up to 44 pictures a
second. esp32ami also has the second drive, 512 KB of slow RAM and fast
RAM (an autoconfig board, as an A500 with a memory expansion on its side).

Version 0.3.0 adds save states, fast RAM in the memory choices (2 MB or
4 MB), the colours of a PAL monitor (menu line Colours) and the side
sprites of Phenomena's megademo.

Version 0.3.1 flips the panel on its refresh signal instead of after a
fixed 16.8 ms (`components/port/panel_refresh.c`, from tanmatsu-devilutionx).
The panel now shows up to 50 pictures a second, and the wait for the
flip went from up to 13.3 ms to at most 0.9 ms a picture (debug build,
Desert Dream and Everyway with 1 MB chip + 512 KB slow + 4 MB fast).
The Konsool build is gone.

Version 0.3.2 drops the largest free block (`intbig`) from the figures.
`heap_caps_get_largest_free_block()` walks the whole heap with interrupts
off; in another Tanmatsu port that took 15 to 27 ms and made the panel's
refresh interrupt late (blue blinks).

Version 0.3.3 keeps `figures.txt` open instead of opening it for each
line. On the badge (Desert Dream, debug build) a line took a median of
24.5 ms and up to 169 ms before, and 11.9 ms and up to 40.6 ms after.
Each line is still flushed and synced, so a crash keeps it.

Version 0.7.0 adds the **CD32** (experimental). It needs the CD32's
Kickstart 3.1 (40.60) and its extended ROM (512 KB each). The app's
Akiko (`components/port/akiko.c`) is the CD drive (commands, the data
sectors by DMA, the CD music mixed into Paula's sound), the 1 KB NVRAM
(kept in `/amiga/cd32.nvr`) and the chunky-to-planar register. The CD
image comes from a `.cue` sheet (`components/port/cdimage.c`), read ahead
on core 0. The core gets the CD32's pad (seven buttons) and a hook for
Akiko (patch 47). On the PC the CD32 boots Pinball Fantasies from its
`.cue`, loads it, plays its CD music and takes the pad's buttons. On the
badge (debug build) it boots, loads, plays the CD music and runs at
50 frames a second. The A3000's and A4000's Kickstarts are refused
now: they have the A1200's version numbers, and the app took them for
the A1200's. Kickstart 1.2, 2.04 and 2.05 start on the A500 (PC checks).

Version 0.8.0 reads packed floppy images: `.adz` (an ADF packed with
gzip) and `.dms` (Disk Masher). The core unpacks them into the drive's
memory when the disk goes in (patch 48), with no copy on the SD card. The
DMS decoders are those of xDMS 1.3.2 (public domain). On the PC, 8 demo
disks from Aminet unpack with correct track checksums, with each of the
seven DMS modes. A demo gives the same 1500 frames from its `.adf`, `.adz`
and `.dms`. On the badge (debug build) three demos go in as `.dms` and
`.adz`, unpack, and run with their picture and sound.

Version 0.9.0 writes to floppy disks, and puts a joystick in port 1 if you
want. The menu's "FD writes" (off at first) lets the Amiga write to `.adf`
images; the written tracks go to the file 2 seconds after the last write,
when the menu opens, when the disk goes out and when you leave. "Port 1"
puts a joystick on the badge's keys in port 1 in place of the mouse
(patch 49), with the USB gamepad in port 2: two players. On the PC a boot
block writes a sector to the `.adf` with "FD writes" on, and nothing
changes with it off or on an `.adz`. The Amiga reads the keys' joystick
in port 1 (JOY0DAT, fire, the second button). A save state with a `.dms`
or `.adz` now puts that disk back in an empty drive. On the badge (debug
build) the same two boot blocks pass: the sector lands in the `.adf` on
the SD card, and the Amiga reads right and fire in port 1 from the keys.

Version 0.10.0 has save states on the A1200 (patch 50), with its 68EC020's
cache, the AGA registers and up to 8 MB of fast RAM. The RAM goes straight
from memory to the file and back, so a big state needs no buffer: on the
badge an A1200 with 8 MB of fast RAM saves in 3.4 seconds (10.6 MB) and
loads in 1.1 seconds. States of 0.9.0 and before still load. The CD32 has
no save states in 0.10.0. The start now asks for the machine first, then a
Kickstart that fits it, then the CD or the disks. On the PC the frames
after a load are the same as without the save, on the A500 and on the
A1200 with 0, 4 and 8 MB of fast RAM (Workbench 3.1 and four AGA demos).

Version 0.11.0 has save states on the CD32 (patch 51). A state holds
Akiko, the CD drive and where its music plays; the NVRAM is not in it, so
the games' saves stay as they are. The slots are those of the CD, and a
state loads only with the same CD in the drive. On the PC, Pinball
Fantasies saved every 250 frames (35 states, most with its CD music
playing) gives the same picture and sound after each load as without
it. On the badge a state is 2.5 MB: it saves in 0.7 to 1.9 seconds and
loads in 0.33 seconds. With the 0.11.0 release build on the badge, a CD32
game played on correctly after each load, with its picture, its score and
its CD music, also after a load in a second slot and after a restart of
the app.

Version 0.12.0 writes to `.adz` disks with "FD writes" on (patch 52): the
app packs the written image again and puts it in the old file's place. A
task of its own on the other core packs it (1.45 seconds on the badge),
so the Amiga runs on. `.dms` disks stay write protected. In the menu the
Machine line comes before the Kickstart, as at the start; a machine that
the Kickstart in use does not fit takes the first Kickstart on the card
that fits it. The debug build's log no longer runs its long lines
together. On the badge with the 0.12.0 release build, a person wrote a
file to a Workbench 3.1 disk as `.adz` and read it back after a restart
of the app; the start order (machine first) and the menu's Machine line
(A500 to A1200 and back, each with a Kickstart that fits) worked as
described.

Version 0.13.0 writes to `.dms` disks with "FD writes" on (patch 53), in
the same way as to `.adz` disks. The app packs a written `.dms` again with
RLE only, so the file gets bigger (often nearly as big as an `.adf`); its
banner and `FILE_ID.DIZ` stay as they were. On the badge the packing took
1.37 seconds in the background task, at 50 frames a second.

Version 0.14.0 is for the CD32. A `.cdg` file beside an audio track gives
the CD32's CD player its CD+G graphics (karaoke). On the CD32 the menu has
a "CD" row in the place of DF0: it changes the disc while the CD32 runs,
as through the lid. Discs with the CDTV trademark file boot (most CD32
Gamer cover discs: the CD32 restarts once for them, patch 54), and CD
images with MODE2 tracks open. On the PC 21 of 23 CD32 discs reach their
menu or title. On the badge a person changed karaoke discs in the CD
player, put Pinball Fantasies in (it boots) and took the disc out.

Version 0.15.0 adds the CD32's FMV card (patch 55): with the card's ROM
on the SD card the CD32 plays Video CDs and the MPEG clips of CD32 discs
(the demonstration disc's music videos, for example). The app decodes
the MPEG-1 video and sound itself, on the badge's other core; the P4's
PPA makes the colours. On the badge a Video CD plays at 25 pictures a
second with its sound. A CD with 10 or more track files now opens on the
badge (before, the SD card ran out of open files: Jetstrike, Techno
Nation, Amiga CD32 Magazine).

Version 0.6.1 makes the A1200 faster: a frame the app does not show (with
the draw rate every 2nd or 4th frame) no longer builds a picture (patch
45), and the wait loops' check reads the registers directly (patch 46).
The race of OutrunAGA went from 74-89 % to 84-97 %. The pictures, the
sound and the 68000 are the same as before.

Version 0.6.0 adds the Amiga 1200: the 68EC020 at 14 MHz with
esp32ami's translator (68EC020 code to RISC-V code), the AGA chipset, 2 MB
of chip RAM and 0, 4 or 8 MB of fast RAM. It needs the A1200's own
Kickstart: 3.0 (39.106) or 3.1 (40.68). The A1200 is **experimental**:
on the badge Workbench 3.1 and the title of OutrunAGA (WHDLoad, from the
hard disk) run at full speed, but its race runs at 86 to 98 % with sound
gaps. Andromeda's Nexus 7 (AGA) and the WHDLoad demos run on the PC; their
speed on the badge is not measured yet. See [Status](#status). The A500 is as before: the build now chooses the CPU
at the start instead of at compile time, and the A500's speed stayed the
same on the badge. The memory question is now "Which Amiga, and how much
memory?", and the menu line Memory is now Machine. The start menu draws
only the lines that change: a move takes about 100 ms instead of 200 to
700 ms. The app is bigger (2.0 MB, the debug build 2.1 MB): the build's
partition table has one app slot of 3200 KB instead of two of 2048 KB, as
the launcher loads at most 3200 KB (found by tanmatsu-scummvm).

Version 0.5.0 adds a hard disk: an `.hdf` image as DH0:, chosen at the
start or in the menu, and new blank disks of 40, 100 or 500 MB made by
the menu. The Amiga writes to the image at once, as to a real hard disk:
keep a copy of it. Save states are not possible while a hard disk is in.
See [Hard disks](#hard-disks). It also fixes the 2 MB chip choice of
0.4.0, which the app did not remember for the next start.

Version 0.4.0 adds 2 MB of chip RAM to the memory choices, as an A500
Plus with its A501+ trapdoor card has: 2 MB chip alone, or with 4 MB of
fast RAM. Kickstart 1.3 and 3.1 both find all of it (PC checks: 1989 KB
and 1967 KB of chip RAM free). The app now takes 2 MB of PSRAM for the
chip RAM, 1 MB more than before. A save state with 2 MB chip is about
2.2 MB.

## Status

Measured on a Tanmatsu with the debug build, view `pal`. Everyway and State
of the Art: the same port before the menu was added, a picture every frame.
Desert Dream: version 0.2.0 with the draw rate `auto`.

| Kickstart, disk, memory | Speed | Core 1 busy | Pictures a second |
|---|---|---|---|
| 3.1, Everyway, 1 MB chip | 100 % | 25 to 83 % | up to 44 |
| 1.3, State of the Art, 512 KB chip + 512 KB slow | 100 % | 27 to 68 % | up to 27 |
| 3.1, Desert Dream (two disks), 512 KB chip + 512 KB slow, draw `auto` | 99 to 100 % in all 80 five-second periods after the start | up to 95 % | up to 44 |

The figures come from the lines of `figures.txt` after the first line of
each run.

- After the start there are no sound gaps (`short=0`). The first line of
  figures has some gaps: the Kickstart and the disk load then.
- Desert Dream with a picture every frame (before 0.2.0 had `auto`) fell
  to 88 to 96 % in its heaviest parts, and the sound had gaps there. With
  `auto` the app draws every 2nd or 4th frame in those parts, and the
  speed and the sound stay at real time.
- In view `pal` most frames took less than 20 ms (a frame is 20 ms). The
  longest frame was 19.4 ms in Everyway with 1 MB chip and 19.8 ms with
  1 MB chip + 512 KB slow. State of the Art had frames up to 22.7 ms, and
  Desert Dream up to 23.1 ms. The sound buffer takes up such frames: the
  sound stayed without gaps.
- In the views `overscan` and `lace` (Everyway, 1 MB chip + 512 KB slow)
  some frames took up to 30 ms. Core 1 was busy up to 85 %. The sound
  stayed without gaps.
- About 267 KB of internal RAM stays free.
- The panel showed at most about 44 pictures a second up to 0.3.0: the
  app waited a fixed 16.8 ms after each flip. From 0.3.1 it waits for the
  panel's refresh signal and shows up to 50. With every frame drawn,
  Desert Dream's heaviest scene then had sound gaps in two 5-second
  periods (with 4 MB fast RAM), until the draw rate `auto` went to every
  2nd frame.

Not tested on a badge yet:

- The release build. The figures above are from the debug build.
- A USB keyboard and a USB gamepad. A USB mouse worked with 0.1.0.
- The speed figures with fast RAM. Fast RAM itself works on the badge
  (0.3.0 debug build, 4 MB).

Tested on the badge with the 0.3.0 debug build: the demos with the colours
`monitor` and `direct`, 4 MB of fast RAM, Phenomena's side sprites, and
save states. With 1 MB chip + 512 KB slow + 4 MB fast (a state of about
5.7 MB) a save took 1.5 seconds and a load 0.9 seconds. The menu's notice
gives the time.

The A1200 (0.6.0, debug build, Kickstart 40.68, 2 MB chip + 8 MB fast,
hard disk with WHDLoad):

| What | Speed | Core 1 busy | Pictures a second |
|---|---|---|---|
| Workbench 3.1, the title of OutrunAGA | 99 to 100 % | 18 to 50 % | up to 28 |
| The race of OutrunAGA | 86 to 98 % | 100 % | about 12 |

- In the race the sound has gaps (about 230 short periods every 5
  seconds). The 68EC020's translator works there as it should: hardly any
  new translations and no flushes. The time goes to the game's code and
  the chipset.
- Once (with the first 0.6.0 test build) the race stood still after its
  start, with the music going on, right after a USB gamepad came back.
  This did not happen again on the badge, and not on the PC.
- Without the translator (a debug test) the race runs at 72 to 74 %.
- Not measured on the badge yet: Nexus 7 and other AGA demos. On the PC
  (no speed figures) Nexus 7 runs 12000 frames from the hard disk.
- Pinball Fantasies (the CD32 version through WHDLoad, from the hard disk,
  0.6.1 debug build): 100 % in every 5-second period while a table plays,
  no sound gaps, core 1 75 to 82 % busy, 25 to 36 pictures a second.

The CD32 (0.7.0): on the PC Pinball Fantasies boots from its `.cue`,
loads, plays its CD music (track 2) and takes the pad's buttons. On the
badge (debug build) it boots, loads and plays the CD music at a steady
50 frames a second. The pad's buttons work in play, the NVRAM keeps its
settings over a restart, and logo+R resets the CD32.

A disc with the CDTV trademark file (most CD32 Gamer cover discs) starts
the CD32 twice, as on a CD32: the CD32 restarts itself when it sees such a
disc after its animation began. After that restart the drive does not tell
of its disc again, so cd.device has the disc's TOC when it has started, and
the disc boots. On the PC, 21 of 23 CD32 discs tried reach their menu or
title, with those of MODE2 tracks; two show a blank screen (Amiga CD32
Magazine Spring 1994, Amiga Power Techno Nation).

CD+G (karaoke): a `.cdg` file beside an audio track's file, with the same
name, gives the CD32's own CD player its graphics. `cdimage.c` gives each
sector the file's 4 packs with their parity, interleaved as on a disc, and
Akiko sends a played sector's 96 subcode bytes with the subcode interrupt.
On the PC two karaoke tracks show the same pictures at the same times as
ffmpeg's CD+G decoder. On the badge the title and the lyrics show.

The menu's CD row changes the disc while the CD32 runs (`akiko_change()`):
Akiko's drive tells of no disc, and a second later of the new one. On the
PC, with a karaoke disc in the CD player, another karaoke disc plays with
its graphics, and Pinball Fantasies put in boots. On the badge the same:
one karaoke disc after the other in the CD player (the title of the track
shows from its first seconds), then Pinball Fantasies, which boots, and
"(none)", for which the CD32 restarts.

The FMV card (patch 55, `fmv.c`), after WinUAE's description of it: a
Zorro II board with its ROM, 512 KB of RAM, the CL450 (MPEG-1 video) and
the L64111 (MPEG sound). The ROM's driver gives the CL450 the video
packets and the L64111 the whole stream; the app finds the sound's frames
in it byte by byte. [pl_mpeg](https://github.com/phoboslab/pl_mpeg) (MIT,
changed to skip B pictures) decodes both. A picture shows where the
Amiga's picture has colour 0. On the badge a task on core 0 decodes the
pictures and a second one the sound. When the decoder is behind, it
skips B pictures, so the sound keeps its time; under a video that covers
the view the PPA gets the decoder's YUV picture and makes the colours.
On the PC a Video CD's picture is right, its sound matches ffmpeg's
decode of the track with no frame lost, and a state saved during the
video loads. On the badge (debug build) two Smurfen Video CDs play at 25
pictures a second with no sound gaps (one drops to 18 to 22 a second for
some 15 seconds of heavy scenes), and Jetstrike runs from its start into
the game with its music. The Video CD player shows a black screen until
the pad's play button (Return): then the film starts.
Kickstarts for the A3000 and the A4000 are refused.

## What you need

The app has no Kickstart ROM and no disks. Put them on the SD card, in the
folder `/amiga`:

| File | What |
|---|---|
| `kick.rom` | A Kickstart ROM of an Amiga 500: 1.3 (34.5) or 3.1 (40.63), 256 or 512 KB. The app shows it first. 1.2 (33.180, and the A1000's 33.166), 2.04 (37.175) and 2.05 (37.350) also start (PC checks). |
| `kick13.rom`, other `*.rom` | More Kickstart ROMs. With more than one, the app asks which. For the A1200: its own Kickstart, 3.0 (39.106) or 3.1 (40.68), for example as `kick-a1200.rom`. |
| `*.adf`, `*.adz`, `*.dms` | Disk images: ADF, ADF packed with gzip (`.adz`) or DMS. The app unpacks `.adz` and `.dms` into memory when the disk goes in. A DMS file with a password does not go in. At most 64 files of each kind. |
| `*.hdf` | Hard disk images (optional). The Amiga writes to them: see [Hard disks](#hard-disks). |
| CD32: Kickstart and extended ROM | The CD32's Kickstart 3.1 (40.60), for example `kick-cd32.rom`, and its extended ROM (512 KB, for example `cd32-ext.rom`), both `.rom`. The app finds the extended ROM by its contents and does not list it as a Kickstart. |
| `*.cue`, `*.iso` | CD images for the CD32: a `.cue` sheet with its files next to it (the data track as `.iso` or `.bin` with MODE1/2048 or MODE1/2352, audio tracks as `.wav`, 44.1 kHz 16-bit stereo, or `.bin`, and MODE2/2352 or MODE2/2336 tracks as `.bin`: the video of those tracks plays with the FMV card's ROM), or a single `.iso` (no music). An `.iso` that a `.cue` names is not listed apart. |
| CD32: the FMV card's ROM | The ROM of the CD32's FMV card (256 KB, for example `cd32fmv.rom`), `.rom`: the CD32 then has the card, for Video CDs and the MPEG clips of CD32 discs. The app finds it by its contents and does not list it as a Kickstart. |
| `*.cdg` | CD+G graphics (karaoke) for an audio track: next to the track's file, with the same name (`song.wav` and `song.cdg`). The CD32's CD player shows them when the track plays. |

A Kickstart ROM is under copyright. Use the ROM of your own Amiga, or buy one
(for example with Amiga Forever).

The floppy disks are read only unless the menu's "FD writes" is on (it is
off at first). Off, the app opens no floppy image for writing, and a
program that saves to a floppy tells you that the disk is write protected.
On, the Amiga writes to `.adf`, `.adz` and `.dms` images: the written
tracks go to the file 2 seconds after the last write, when the menu opens,
when the disk goes out and when you leave. Keep a copy of a disk you write
to. An `.adz` or `.dms` is packed again as a whole: the app writes
`<disk>.new`, then puts it in the old file's place. A `.dms` is then packed
with RLE only (DMS's "simple" mode), so it gets bigger: often nearly as big
as an `.adf`. Its banner and `FILE_ID.DIZ` stay as they were.
Hard disk images are different: the Amiga writes to them unless "HD
writes" is off.

The app writes these files in the same folder:

| File | What |
|---|---|
| `amiga500.cfg` | The last choices: Kickstart, disks (`fdwrite=on` or `off`), hard disk (`hd=`, `hdwrite=on` or `off`), the CD32's CD (`cd=`), machine (`model=500`, `1200` or `32`, the CD32) and memory (`chip=`, `slow=`, `fast=` in KB), port 1 (`port1=mouse` or `joystick`), view, colours (`colours=monitor` or `direct`), draw rate (`drawrate=auto`, `1`, `2` or `4`), volume. |
| `harddisk-<size>mb.hdf` | A new blank hard disk, made by the menu. |
| `cd32.nvr` | The CD32's NVRAM (1 KB): the games' saved settings and high scores. |
| `figures.txt` | The speed figures, one line every 5 seconds. The release build writes them only while the figures are on the screen (logo+F); the debug build always. |
| `log.txt`, `log.old.txt` | The debug build's log, of this run and the run before. It holds the crash report of the run before, if there was a crash. |

## Starting

With last choices whose Kickstart is still on the card, the app shows them.
Choose "Start" to start with them, or "Choose again".

To choose again, the app asks in turn:

1. Which Amiga, and how much memory. The A500: 512 KB chip + 512 KB slow
   (an A500 with the trapdoor card), 1 MB chip, 1 MB chip + 512 KB slow,
   512 KB chip + 512 KB slow + 2 MB fast, 1 MB chip + 512 KB slow + 4 MB
   fast. The A500 Plus: 2 MB chip (with its A501+ trapdoor card), or
   2 MB chip + 4 MB fast. The A1200: 2 MB chip, 2 MB chip + 4 MB fast, or
   2 MB chip + 8 MB fast. The CD32: 2 MB chip, with a CD.
2. Which Kickstart (only with more than one). It must fit the machine: the
   A1200's ROMs (39.106, 40.68) only on the A1200, an A500's only on the
   A500, the CD32's (40.60) only on the CD32. Kickstart 3.1.4 and 3.2 (45
   and up) go on the A500 and the A1200. If it does not fit, the app says so
   and asks again.
3. On the CD32: which CD ("(none)" is the first line). No floppy or hard
   disk. To change the CD, choose again at the next start.
4. Which disk in DF0 ("(none)" is the last line).
5. Which disk in DF1 ("(none)" is the first line).
6. Which hard disk ("(none)" is the first line). Only when there is an
   `.hdf` file in `/amiga`.

Each list starts on the last choice. Up and Down choose. Enter goes to the
next question; on the last one it starts the Amiga. Esc or the power button
goes back to the launcher.

The fast RAM is a Zorro II autoconfig board. Kickstart 1.3 and 3.1 put it
at $200000 and add it to the free memory: Workbench 3.1 shows about 2.4 MB
or 4.5 MB of "other mem". Some old demos and games do not run with fast
RAM, also on a real Amiga: use the first choice for them. The app takes the
8 MB for the fast RAM from the PSRAM only when you choose fast RAM.
Some WHDLoad installs need much fast RAM: OutrunAGA stops with "Can't
allocate ExpMem" with 4 MB, and runs with 8 MB.

## Hard disks

> **Warning: the Amiga writes to the hard disk image at once.** There is
> no copy and no undo. What a program saves, deletes or formats changes
> the `.hdf` file on the SD card at that moment. If the app crashes or the
> card is taken out while the Amiga writes, the image can be damaged, as a
> real hard disk can. **Keep a copy of each `.hdf` file you care about**,
> for example on your PC.
>
> **Save states are not possible while a hard disk is in.** A state holds
> the Amiga's memory, but not the hard disk. A state loaded later would
> not match what is on the disk, and the Amiga could damage its files. The
> menu's States line says "not with a hard disk in". Choose "(none)" as
> the hard disk to use save states again.

The hard disk is DH0:. Kickstart finds it while it starts, so a change of
hard disk restarts the Amiga (the menu asks first). Kickstart 3.1 uses the
IDE port of Gayle, as an A600; Kickstart 1.3 uses a small autoconfig board
with its own driver in ROM. Both read the disk's RDB (Rigid Disk Block).
An image without an RDB (one partition only) also works.

To start with a new disk: in the menu, choose Hard disk, then "New blank
hard disk of 40 MB" (or 100 or 500 MB). The app makes
`/amiga/harddisk-<size>mb.hdf` with one partition (DH0:, bootable, the old
filesystem, which every Kickstart has). Making a 500 MB disk can take a
while. Then start Workbench from a floppy and format DH0: (Workbench 3.1:
select the disk's icon, then Icons > Format Disk). Kickstart 2.0 and later
can format it as FFS. Copy Workbench to it with the Install disk, or with
the Shell.

The menu line "HD writes" switches the writes off and on (Left and Right).
Off: the app opens the image read only, and the Amiga cannot change it.
A program that tries to write gets "write error on disk block" (Retry or
Cancel). Workbench starts from such a disk, but cannot save anything. Use
this to try something out without risk to the image. On (the default):
the Amiga writes to it. The app remembers the choice.

The app closes the image when you go back to the launcher.

### WHDLoad

[WHDLoad](https://www.whdload.de/) runs games and demos from the hard disk
instead of from floppies. It is free. It works in this app with
Kickstart 3.1 (40.63), a Workbench 3.1 hard disk and fast RAM: Arte,
Enigma, Desert Dream, Mental Hangover and State of the Art run on the
badge with "2 MB chip + 4 MB fast". WHDLoad needs Kickstart 2.0
(version 37) or later, so not 1.3. Its documentation says that some
installs need a 68010 or better (they use its VBR): those do not run
here, as this Amiga has a 68000.

The app does not come with WHDLoad, Workbench or games. To make a hard
disk with them on a PC, for example with
[amitools](https://github.com/cnvogelg/amitools) (`pip install amitools`):

1. A disk with an RDB and one FFS partition, with Workbench 3.1 from your
   own Workbench floppy on it:

   ```
   xdftool wb31.adf unpack wb
   rdbtool wb.hdf create size=40Mi + init + add size=100% name=DH0 bootable=1 dostype=DOS3
   xdftool wb.hdf open part=DH0 + format Workbench ffs+intl
   for f in wb/Workbench3.1/*; do xdftool wb.hdf open part=DH0 + write "$f"; done
   ```

2. WHDLoad: unpack `WHDLoad_usr.lha` from whdload.de (`lha x`) and put
   the files of its `C` folder in `C:`:

   ```
   for f in WHDLoad/C/*; do xdftool wb.hdf open part=DH0 + write "$f" C/$(basename "$f"); done
   ```

3. Each game or demo: its install from whdload.de (for example
   `demos/Sanity_Arte.lha`) in a drawer of its own, with the slave, the
   icon (the `.newicon` or `.inf` file, as `<name>.info`) and the disk
   images. An install that says "DIC" in its `Install` script takes the
   disks as they are: the ADF of disk 1 as `Disk.1`, of disk 2 as
   `Disk.2`:

   ```
   xdftool wb.hdf open part=DH0 + makedir Demos/Arte
   xdftool wb.hdf open part=DH0 + write "Arte Install/Arte.Slave" Demos/Arte/Arte.Slave
   xdftool wb.hdf open part=DH0 + write "Arte Install/Arte.newicon" Demos/Arte/Arte.info
   xdftool wb.hdf open part=DH0 + write arte.adf Demos/Arte/Disk.1
   ```

   Installs that use RawDIC, the Patcher or files from the disk need the
   install script on an Amiga: run it in the app from the floppy, with the
   hard disk in.

Copy the `.hdf` to `/amiga` on the SD card and choose it as the hard
disk. In Workbench, double-click the icon in the game's drawer. F10
(logo+F4) quits back to Workbench on most installs.

## Keys

The app's own keys go with the logo key: the meta key with the badger or
the Nicolai Electronics logo on it. The Fn key does the same. The purple
diamond key is not used. "logo+F" means: hold the logo key (or Fn), and
press F.

| Key | On the Amiga |
|---|---|
| The keyboard | The Amiga's keys, by position |
| Arrow keys | The joystick in port 2 (in port 1 with "Port 1: joystick"), and the cursor keys |
| Left space | The joystick's fire button |
| logo+left space | The left mouse button |
| Middle space | Space |
| logo+middle space | The right mouse button |
| Right space | Space |
| logo+left Alt | Left Amiga |
| logo+right Alt | Right Amiga |
| logo+F1, F2, F3, F4 | F7, F8, F9, F10 |
| logo+Tab | Help |
| logo+Backspace | Del |
| logo+right Shift | Caps Lock |
| Volume keys | The volume of the speaker |
| Power button | The menu |
| Power button twice (within 1.5 s) | Back to the launcher |
| logo+M, logo+Esc | The menu |
| logo+F | The speed figures on the screen, on or off |
| logo+D | The draw rate: auto, every frame, every 2nd frame, every 4th frame |
| logo+V | The next view |
| logo+R | Reset the Amiga |
| logo+N | The next disk image into DF0 |

Esc alone is the Amiga's Esc. Caps Lock latches, as on the Amiga: press
logo+right Shift once to set it, and once more to release it.

Amiga + a letter: hold the logo key, press Alt (the Amiga key), then the
letter. While an Amiga key is down, logo + a letter goes to the Amiga, not
to the app. So Left Amiga + N puts the Workbench in front, and does not
change the disk; Left Amiga + M does not open the menu.

The badge's keyboard has no Caps Lock, F11, Insert or Delete. On a USB
keyboard they work: Caps Lock is Caps Lock, F11 and Insert give Help, and
Delete gives Del.

A USB mouse is the Amiga's mouse in port 1. A USB gamepad is the joystick
in port 2.

The menu line "Port 1" puts a joystick in port 1 in place of the mouse.
The badge's keys (the arrow keys, left space fire, middle space the second
button) are then that joystick, and the USB gamepad stays the joystick in
port 2: two players, or a game that reads its joystick in port 1. The mouse
does nothing then. The setting stays for the next start (`port1=` in
`amiga500.cfg`).

On the CD32 the joystick in port 2 is the CD32's pad. The badge's keys:
left space red (fire), middle space blue, right space yellow, Tab green,
left Shift and right Shift the left and right shoulder, Return play. A
USB gamepad: button 1 red, 2 blue, 3 yellow, 4 green, 5 and 7 the left
shoulder, 6 and 8 the right one, 9 and 10 (select, start) play. These keys
still go to the Amiga's keyboard too.

## The menu

The power button, logo+M or logo+Esc opens the menu. The Amiga stops
between two frames while the menu is open. The sound is silent. The keys
that were down are let go, so no key stays down on the Amiga.

Two presses of the power button within 1.5 seconds go back to the launcher.
After the menu closes, the next press opens the menu again.

| Line | What it does |
|---|---|
| Back to the Amiga | The Amiga goes on where it stopped. |
| DF0, DF1 | Enter shows the disk images. Choose one, or "Eject". |
| CD (the CD32, in the place of DF0) | Enter shows the CD images and "(none)". The disc changes as through the lid: the drive is empty for a second, then the new disc is in. The CD32's CD player goes on with the new disc; a CD32 that booted from its CD restarts, and a CD32 without a disc boots the one put in. The save states are those of the new CD. |
| FD writes | Off: the floppy disks are write protected (the default). On: the Amiga writes to `.adf`, `.adz` and `.dms` images (Left and Right). The disks in the drives go in again, writable or protected. |
| Hard disk | Enter shows the `.hdf` files, "(none)" and new blank disks of 40, 100 and 500 MB. The Amiga restarts. See [Hard disks](#hard-disks). |
| HD writes | On: the Amiga writes to the hard disk image (the default). Off: the image is write protected (Left and Right). |
| Reset the Amiga | A reset: the Amiga starts again with the same Kickstart, memory and disks. |
| States | Save the whole Amiga to the SD card, or load it again. Three slots for each disk in DF0:, in `/sd/amiga/states/<disk>-<slot>.ast` (about 1.2 MB each, more with fast RAM). A load puts the saved disks back in the drives, and restarts the Amiga first if the state needs another Kickstart or memory. A load reads the disk images and does not write them. A state of a disk that changed since ("FD writes" on) does not load. Not possible while a hard disk is in. On the A1200 a state is about 2.2 MB, 6.5 MB with 4 MB fast RAM, 10.6 MB with 8 MB. On the CD32 the slots are those of the CD (`/sd/amiga/states/<cd>-<slot>.ast`, about 2.5 MB). A CD32 state holds the CD drive and where its music plays, and loads only with the same CD in the drive; the NVRAM is not in it (it keeps what the games saved last). |
| Machine | Choose the A500, the A1200 or the CD32, and the memory. The Amiga restarts. If the Kickstart in use does not fit the new machine, the app takes the first Kickstart on the card that fits it. If none fits, the Amiga stays as it was. |
| Kickstart | Choose another Kickstart. The Amiga restarts. A Kickstart that does not fit the machine is refused, and the Amiga stays as it was. |
| Port 1 | The mouse (the default), or a joystick on the badge's keys (Left and Right). See [Keys](#keys). |
| View | How the picture fills the screen (Left and Right). |
| Colours | `monitor`: the colours as a PAL monitor shows them, with darker middle steps (the default). `direct`: each 4-bit gun as it is, brighter (as 0.2.0). Left and Right. |
| Draw | The draw rate: auto, every frame, every 2nd, every 4th (Left and Right). |
| Volume | The volume of the speaker, in steps of 5 % (Left and Right). |
| Figures | The speed figures on the screen, on or off (Left and Right). |
| Leave to the launcher | Back to the launcher. |

A restart (Kickstart, machine or hard disk) loses what the Amiga was doing. The menu
asks first: Enter restarts, Esc goes back. The disks stay in the drives.

In the menu: Up and Down choose, Left and Right change a value, Enter (or a
space bar) does it, Esc (or Backspace) goes back one page. On the pages
with the disks, the Kickstarts and the memory, Left goes back too, and `*`
marks the one in use now. The bottom lines show the keys of each page. The
power button leaves to the launcher. The menu saves the choices to
`amiga500.cfg` when it closes.

## Views

esp32ami makes a picture of 720 x 568. The views put it on the 800 x 480
panel:

| View | From the picture | On the panel |
|---|---|---|
| pal (the default) | 256 lines, 720 wide | 720 x 480 |
| overscan | all 284 lines | 675 x 479 |
| wide | 256 lines, the middle 640 columns | 800 x 480 |
| lace | both fields, 512 lines | 720 x 480 |
| plain | 240 lines, each line two times, no scaling | 720 x 480 |

If a view shows nothing or garbage, press logo+V until you get `plain`.

## Draw rate

The emulation (core 1) and the pictures (core 0) use the same memory bus.
In heavy scenes a picture every frame slows the emulation down: it falls
behind real time, and the sound has gaps. Fewer pictures give the
emulation more time.

| Draw rate | Pictures a second (at most) |
|---|---|
| auto (the default) | The app chooses every frame, every 2nd or every 4th (below) |
| every frame | 44 (the panel's limit) |
| every 2nd frame | 25 |
| every 4th frame | 12.5 |

To change it, press logo+D or use the menu's "Draw" line. A notice shows
`draw auto` or `draw 1/2`. The menu shows what auto uses now.

Auto looks at the frames of each half second (25 frames):

- Fewer pictures (every 2nd, then every 4th): the 25 frames took longer
  than real time, and after 5 or more of them the sound buffer held less
  than one frame of sound. Without sound: the 25 frames took longer than
  real time, and 5 or more of them took longer than 20 ms. In the PC
  model of Desert Dream's heaviest parts this comes within one second.
- More pictures (one step): no frame was behind, and the frames took at
  most 17.5 ms on average (7/8 of a frame), for 2 seconds in a row. Or they
  took at most 12 ms on average for 2 seconds.
- If the emulation falls behind within 5 seconds after a step to more
  pictures, auto waits twice as long before the next step (at most 16
  seconds). This stops a change at every half second. The longer wait is
  not for the step at 12 ms: that step always comes after 2 seconds. A
  step that holds 5 seconds sets the wait back to 2 seconds.

The cost is a few additions and comparisons after each frame.

The settings file keeps the choice as `drawrate=auto`, `1`, `2` or `4`.
A file of 0.2.0 has `draw=1`, `draw=2` or `draw=4`. 0.2.0 wrote `draw=1`
at every start, also when nobody chose it, so the app reads `draw=1` as
auto. It reads `draw=2` and `draw=4` as they are.

## Building

You need ESP-IDF v6.0.2. Put its path in `.IDF_PATH` and the path of its
tools in `.IDF_TOOLS_PATH`, as in the other Tanmatsu projects.

```
git submodule update --init
make build DEVICE=tanmatsu            # the debug build: log on the card
make build DEVICE=tanmatsu RELEASE=1  # the release build
make buildall                         # both
```

The build copies the emulator from the submodules to `core/` and applies
`patches/` there (`tools/get-core.sh`, also `make core`). It does this
again only when a submodule's commit, a patch or the script changes. The
submodules stay unchanged. `core/` is not in git.

The app goes on the badge over badgelink, not over a serial port.
`BADGELINK` is the folder of a badgelink clone (`make badgelink` makes one
here).

```
make install-sd DEVICE=tanmatsu [RELEASE=1]  # to /sd/apps/com.annejan.amiga
make uninstall-appfs                         # then: the launcher's old copy away
```

Or, into AppFS (this also puts the name and the icons in
`/int/apps/com.annejan.amiga`):

```
make install DEVICE=tanmatsu [RELEASE=1]
make run DEVICE=tanmatsu
```

The app is `com.annejan.amiga`, its executable `amiga500.bin`, its revision
2 (0.1.0 had revision 1).

The launcher starts an app from the SD card through a copy in AppFS. It
makes that copy the first time, and does not replace it when a new binary
comes on the card. So after each `make install-sd`, run
`make uninstall-appfs`. It removes the AppFS copy and the files of
`make install` in `/int/apps/com.annejan.amiga`; the app on the card
stays. Then start the app from the launcher: the launcher copies the new
binary into AppFS. (`make run` starts only the copy in AppFS.) This also
holds when 0.1.0 is on the badge: without `make uninstall-appfs` the
launcher starts the old uae4all binary.

## The figures

Each line in `figures.txt` covers the 5 seconds before it. A line that
starts with `#` gives the version, the build, the Kickstart, the memory and
the disks for the lines after it. The app writes one at the start, and a
new one after a restart or a disk change.

| Field | Meaning | Good value |
|---|---|---|
| `fps`, `speed` | Frames emulated per second; that as % of 50 | 50, 100 |
| `core1` | % of the time core 1 is in the emulator | below 100 |
| `maxframe` | The longest frame, in ms | below 20 |
| `pics` | Pictures on the panel per second | |
| `draw` | The draw rate in use: `1`, `2`, `4` (a picture every frame, every 2nd, every 4th). `a` before it: the draw rate is auto (`draw=a2`: auto, now every 2nd frame). | |
| `drawchg` | Changes of the draw rate by auto in the 5 seconds | 0 to 2 |
| `render`, `ppa`, `blit`, `flipwait` | ms per picture: draw, scale and turn, flip, wait for the flip | |
| `same` | Pictures per second not drawn, because nothing changed | |
| `under` | Frames that ended with less than one frame of sound ready | 0 |
| `short` | Sound blocks the emulator could not fill (silence put in) | 0 |
| `int`, `psram` | Internal RAM and PSRAM free, in KB | |
| `stk_*` | Stack left (bytes) of each task | not near 0 |
| `pc`, `halt` | The 68000's program counter; 1 if it stopped | |
| `df0` | Tracks read from DF0 | |

`speed=100 under=0` means real time. With auto, a heavy scene shows as
`draw=a2` or `draw=a4`, `drawchg=1` or `2` at its start, and `speed=100`
again after it.

The debug build also writes the system log to `log.txt`. After a crash it
writes a crash report there at the next start. To get source lines from
the addresses:
`riscv32-esp-elf-addr2line -pfiaC -e build/tanmatsu/application.elf <addresses>`.
If no frame comes for 30 seconds (not while the menu is open), the debug
build writes where each task waits, and restarts.

Where core 1's time goes: put an empty file `/sd/amiga/profile` on the
card. The debug build then keeps core 1's program counter 10000 times a
second (the last 6.5 seconds outside the menu) and writes them to
`/sd/amiga/prof.bin` when you go back to the launcher.
`tools/prof.py prof.bin build/tanmatsu/application.elf riscv32-esp-elf-nm`
names the functions; `(translated 68EC020 code, PSRAM)` is the A1200's
translator's output.

## How it is put together

| Folder | What |
|---|---|
| `external/esp32ami`, `external/esp32emu` | The emulator, as git submodules |
| `patches/` | The changes to them (below) |
| `tools/get-core.sh` | Copies the emulator to `core/` and applies the patches |
| `components/port/` | The badge side: the tasks, the panel, the sound, the keys, the menu, the settings, the figures |
| `components/badge_hid/` | USB mice, gamepads and keyboards (from konsool-HID) |
| `main/main.c` | The start: the SD card, the choices, then `port_run()` |
| `hosttest/` | Checks on the PC (below) |
| `metadata/` | The launcher's name, description and icons |

Only esp32emu's `musashi` and `emudbg` components are built, and esp32ami's
`amiga` component.

| Task | Core | Job |
|---|---|---|
| `ami-emu` | 1, alone | `amiga_run_frame()`. Keeps two frames of sound ahead of the speaker. With the draw rate auto, it chooses the draw rate after each frame (`drawrate.c`). Between two frames it changes disks, resets and restarts the Amiga, and stops for the menu. |
| `ami-pres` | 0 | Draws the view, scales and turns it with the PPA, flips the panel |
| `ami-snd` | 0 | Sound to the speaker at 44100 Hz |
| main | 0 | Keys, the menu, the figures |
| `usb-hid`, `ami-log`, `ami-watch` | 0 | USB mouse and gamepad; the debug build's log writer and stall watch |

## The emulator and the patches

The submodules are at esp32ami `84056d4` and esp32emu `5a234ed`.
`tools/get-core.sh` copies them with `git archive` and applies the patches
in name order, with `patch` (or `git apply` if `patch` is not there):

| Patch | What it does | Why |
|---|---|---|
| `10-port-esp32ami-component-build.diff` | esp32ami's `amiga` component asks for `esp_timer` itself. It builds the 68EC020 translator only when the CPU is not fixed to a 68000, and defines `AMI_68000_ONLY` with `CONFIG_M68K_68000`. With `CONFIG_M68K_ONE_UNIT` it builds `cpu_unit.c` instead of `mem.c`. | Upstream gets `esp_timer` through its own `main`. Up to 0.5.0 the app was an A500 and had the 68000 fixed; from 0.6.0 it builds the CPU chosen at the start (`CONFIG_M68K_RUNTIME`), with the translator, as upstream does. |
| `11-port-esp32emu-musashi-build.diff` | Musashi gets two options in CMake and Kconfig: `CONFIG_M68K_NO_FPU` (no FPU, so SoftFloat is not built; the source side is in patch 20) and `CONFIG_M68K_ONE_UNIT` (the 68000 and the memory in one unit). | Speed and size. An A500 has no FPU. |
| `20-tune-all-identical-output.diff` | Speed changes: the 68000 fixed at compile time (`AMI_68000_ONLY`; the PC checks still build it, the app no longer does from 0.6.0), Musashi and the memory in one unit, faster bus counting, faster blitter loops and drawing. It also has the source side of `CONFIG_M68K_NO_FPU`: FPU and MMU opcodes become line-F exceptions, and `m68kcpu.c` no longer includes `m68kfpu.c`. | Speed. The output stays the same, frame by frame (the PC checks show this). Patch 11 needs it: without it, `m68kcpu.c` still needs SoftFloat. |
| `30-hang-fix-1-copjmp-read-strobe.diff` | A read of COPJMP1 or COPJMP2 restarts the copper. | 9 Fingers stopped without it. |
| `31-hang-fix-2-blit-free-slots.diff` | During a blit the 68000 gets the bus slots that the blitter leaves free. | Interference and Desert Dream stopped without it. One line differs from the fix as first written (`hosttest/ref/`), because patch 20 changed that line. |
| `40-display-bplcon1-mid-line.diff` | A write to BPLCON1 (the scroll delays) while a line is shown changes the words that Denise loads after the write. esp32ami took BPLCON1 once a line, so such a write reached only the next line. A line with such a write is now drawn word by word, as vAmiga draws it (OCS and ECS, lores and hires). Other lines are drawn as before. | The turning box in Kefrens' Desert Dream (about frames 15186 to 16763 on the PC) was a stack of blocks: the copper writes BPLCON1 many times on each line. In the PC checks only the box frames of Desert Dream change; the sound and the 68000 do not change. |
| `41-save-states.diff` | Save states: the whole machine between two frames into a buffer and back (`amiga_state_save()`, `amiga_state_load()`). Each unit has one function for its state, the same for saving and loading. The file has a version, a hash, and the machine it needs. A load puts the saved disks back first. | The menu's States page. Without a save or a load, nothing changes: the PC checks give the same hashes on every frame. After a load the hashes are the same as in a run without the save and the load. |
| `42-display-crt-gamma.diff` | `amiga_set_crt_colours()`: the gun tables with a PAL monitor's gamma (each gun v as v^(2.8/2.2)), or as they were. Off at the start, so without the call every picture is the same as before. | esp32ami's 12-bit colours are right (the same as vAmiga's register colours in Kefrens' Megademo VIII and Desert Dream), but a PAL monitor shows the middle steps darker: gun 8 is 136 of 255 straight, 115 with the gamma. The menu's Colours line. No cost per pixel. |
| `43-display-sprite-write-before-dma-slot.diff` | A write to SPRxCTL before the sprite's DMA slot on a line with sprite data keeps the sprite on, and a SPRxDATA or SPRxDATB write there gives way to the DMA's word. esp32ami fetches the line's sprite words at the line's start, so such a write turned the sprite off for the whole line. On the Amiga (and in vAmiga) the DMA's data comes after the write and turns it on again. Not when the write makes the line the sprite's VSTOP, or with the sprite DMA off. `AMIGA_STATE_VERSION` goes to 2. | The side scrollers of Phenomena's megademo (part "Another demo from...") did not show: the copper writes SPR6/7POS and CTL at colour clocks 4 to 16 of each line. In the PC checks only Phenomena's pictures change; the sound and the 68000 do not change anywhere. |

| `44-jit-counts.diff` | `jit_counts()`: the 68EC020 translator's counters (translations, flushes, drops, blocks run, kills, links), for the debug build's figures (`jit=` on the A1200). | To see on the badge what the translator does. Changes no output. |
| `45-display-no-picture-frames.diff` | `amiga_build_picture()`: a frame without a picture takes the planes' pointers only (no words, no hash) and writes no line records; the presenter keeps the last picture. Not with interlace, and not while a program reads CLXDAT (then a collision fetches the words it needs late). The choice holds from line 0 of the next frame. The app makes a picture only in the frames it shows (every 2nd or 4th with the draw rate). | In the race of OutrunAGA core 1 spent about 8 % on the pictures of frames never shown. With `HT_NOPIC=4` the sound and the 68000 are the same in every frame (Desert Dream, A500 and A1200), and each picture made is the same. |
| `46-wait-registers-direct.diff` | `wait.c` (the wait loops' check) reads the 68k's registers from Musashi's state directly, not through `m68k_get_reg()`'s switch. | About 2 % of core 1 in the A1200's race. The PC checks give the same hashes on every frame. |
| `47-cd32-akiko.diff` | The CD32: `amiga_config_t.akiko`, the hooks of Akiko at $B80000 (the app's `components/port/akiko.c`: registers, each line, each sample of sound, reset); `amiga_dma_write()`, `amiga_dma_read()` and `amiga_akiko_interrupt()` for its DMA and level 2 interrupt; the CD's sound added to Paula's; no Gayle with Akiko; the CD32 pad (`amiga_cd32_pad()`: pin 5 low, fire as the clock, the buttons on pin 9); `AMI_CD=` and `AMI_NVRAM=` in the PC's host program, with a host program linked with `hosttest/akikohost.c`. | The CD32. Without Akiko the machine is as before: on the PC an A500 and an A1200 run give the same pictures and sound with and without the patch. |
| `48-floppy-adz-dms.diff` | Floppy images packed as `.adz` (gzip: the ROM's inflater on the badge, zlib on the PC) or `.dms` (`dms.c`: the decoders of xDMS 1.3.2, public domain), unpacked into the drive's buffer when the disk goes in. Such a disk is always write protected (from patch 52 an `.adz` is not, from patch 53 a `.dms` is not). `rp9_inflate_raw()` is the RP9 code's inflater, for `.adz` too. A save state that puts such a disk back in a drive unpacks it too. | `.adz` and `.dms` files without unpacking them on a PC first. An `.adf` loads as before. |
| `49-port1-joystick.diff` | A joystick in port 1 in place of the mouse (`amiga_port1_joystick()`, `amiga_joystick1()`): JOY0DAT's directions, fire on CIA-A PRA bit 6, the second button on POTGO's DATLY. Not in save states: the app sets it. | The menu's "Port 1": two players, or games that read port 1. With the mouse in port 1 the output is as before. |
| `50-states-a1200.diff` | Save states on the A1200: Gayle's registers in a section of their own (`gayle_state()`), only when Gayle is there. The CD32 (Akiko, its CD drive) is refused. State version 3: the RAM (chip, slow, fast) comes after the head and is written from and read into the Amiga's memory in place (`amiga_state_ram()`, `amiga_state_head()`, `amiga_state_load()` with a reader), so no buffer holds it. Version 2 states still load. | The menu's States on the A1200, also with 4 or 8 MB fast RAM: with the RAM in a buffer, the badge had no room for those. On the PC, Desert Dream, 9 Fingers, State of the Art and Workbench 3.1 give the same frames after a load as without one, with 0, 4 and 8 MB fast RAM; version 2 states of the A500 and the A1200 load and give the same frames. |
| `51-states-cd32.diff` | Save states on the CD32: three hooks more in `amiga_akiko_t` (`state_size`, `state_save`, `state_load`), and Akiko's state from them in an `AKIK` section. A CD32 whose host has no such hooks is refused. The app's `akiko.c` saves its registers, the CD drive (the command and result rings, the sector being read, the music being played and the sector in play), the NVRAM's I2C lines, the chunky-to-planar register and where the CD's reader reads ahead; not the NVRAM's bytes. | The menu's States on the CD32. On the PC (`ht-a12` with `HT_CD=`), Pinball Fantasies saved every 250 frames from 250 to 8750, with its CD music playing from frame 1029, gives the same picture and sound in the 300 frames after each of the 35 loads as without the load; the A1200's states load as before. |
| `52-floppy-adz-write.diff` | A written `.adz` goes back to its file: the image packed again as gzip (deflate with one probe and greedy parsing; the ROM's `tdefl` on the badge, zlib on the PC) into `<disk>.adz.new`, which then takes the old file's place. The flush does it at once, or gives a copy of the image to the host's writer (`amiga_floppy_adz_writer()`): the app packs it in its task `ami-adz` while the Amiga runs on. An `.adz` opens writable when the file does: the app's guard (`rofiles.c`) decides, as for an `.adf`. A `.dms` stays write protected (until patch 53). | The menu's "FD writes" for `.adz` disks. On the PC, a boot block that writes a sector gives the same image from an `.adz` (unpacked after the run) as from an `.adf`; the `.adz` passes `gzip -t` and boots again. With "FD writes" off the `.adz` stays as it was, and a `.dms` stays protected with it on. |
| `53-floppy-dms-write.diff` | A written `.dms` goes back to its file, as an `.adz` does (patch 52): `dms_pack()` reads the old file again and writes its header (with the new sizes, mode and CRC), its banner and `FILE_ID.DIZ` as they were, and the disk's 80 tracks packed with RLE (DMS's "simple" mode; a track that RLE does not make smaller is stored). A `.dms` opens writable when the file does. | The menu's "FD writes" for `.dms` disks. On the PC, eight DMS files (packed with the heavy modes, some with a banner) unpack to the same disk after they are packed again; a boot block that writes a sector gives the same image from a `.dms` as from an `.adf`, and with "FD writes" off the `.dms` stays as it was. |
| `54-reset-akiko.diff` | The CPU's RESET instruction resets Akiko too, as the reset line of a CD32 does. Before, a CD32 that restarted itself (exec's `ColdReboot()`) sent its first drive command to an Akiko whose place in the command ring was still the old one: the drive answered no more. | A CD32 program that restarts the machine gets its CD drive back. On the PC, Pinball Fantasies gives the same 3000 frames and sound. |
| `55-cd32-fmv.diff` | The CD32's FMV card: `amiga_fmv_t` (its ROM, RAM and registers through the host's hooks, each line, its sound) and `amiga_config_t.fmv`; the board first in the autoconfig chain; its interrupt on level 2 with Akiko's; its sound added to the CD's; an optional "FMVC" section in a save state; `amiga_screen_line_colour0()` for the host's picture. | Video CDs and the MPEG clips of CD32 discs. Without the card the CD32 is as before: Pinball Fantasies gives the same 3000 frames and sound. |

Patches 10 and 11 change only CMake and Kconfig files. Patches 30 and 31
are the two hang fixes. Patches 40 and 43 change only the picture. Patch 41
adds save states and changes no output. Patch 42 changes the pictures only
when the app turns the colours `monitor` on.

## PC checks

`hosttest/` builds the emulator five times on the PC: as upstream, with the
speed changes, with the hang fixes as first written, with the app's patches
before patch 40, and as the app has it.
It also builds the port's plain-C parts and PAX. It takes PAX from
`managed_components/`, so run `make build DEVICE=tanmatsu` once first.

```
make build DEVICE=tanmatsu   # once: fetches PAX
make hosttest                # builds the checks; runs keystest, statstest, settingstest, menutest, drawtest, cdimagetest
hosttest/run.sh ew1m <kickstart 3.1> <disk.adf> - 1024 0 3000 3000
P40=1518 hosttest/run.sh dd <kickstart 3.1> <Desert Dream A> <Desert Dream B> 512 512 17000 16247
hosttest/restart.sh <kickstart 1.3> <kickstart 3.1> - 1024 0 400 1500
hosttest/statetest.sh dd <kickstart 3.1> <Desert Dream A> <Desert Dream B> 512 512 17000 4000,9000,13000,15300,16700
```

- `run.sh` compares each frame's picture, sound and 68000 program counter.
  The build with the speed changes must equal upstream. The build with
  the app's patches before patch 40 must equal the build with the hang
  fixes as first written. The app's build must have the same sound and
  program counter as the build before patch 40. Its pictures can differ
  only in a program that writes BPLCON1 while a line is shown (patch 40),
  or sprite registers before the sprite's DMA slot (patch 43: Phenomena's
  megademo). The number of such frames must be `P40` (0 if not given). Desert Dream: `P40=1518`
  of 17000 frames, all in the box part. The disk
  images must not change, and the app must refuse all six ways to open
  them for writing.
- With `HT_FAST=2048` (or `4096`) before `run.sh`, every build gets that
  much fast RAM. At the end of a run each build's log gives Kickstart's
  free memory by kind, for example `memory free: chip 432 KB slow 511 KB
  fast 1896 KB, fast RAM board at $200000` (Workbench 3.1 with 2 MB fast).
- `build/ht-a12` is the app's core with the CPU chosen at the start, as
  the badge builds it from 0.6.0 (without the translator: the PC runs the
  68EC020's interpreter). `HT_MODEL=1200` makes it an A1200. Desert Dream
  as an A500 gives the same picture, sound and program counter in every
  one of 6000 frames as `ht-app` (the 68000 fixed).
- With `HT_NOPIC=<n>` the app's builds make a picture only in the frames
  divisible by n (patch 45), as the badge does with the draw rate every
  n-th frame.
- With `HT_CRT=<frame>` the app's build turns the colours `monitor` on
  from that frame (0: from the start). Switched at frame 1500 of Megademo
  VIII, every picture from 1500 on is the same as with `monitor` from the
  start, and the sound and the program counter do not change.
- `cdimagetest` checks the CD images (`components/port/cdimage.c`): a
  `.cue` laid out as the Pinball Fantasies CD32 disc (a data track, an
  audio track after a PREGAP, one with its INDEX 00 in its file), a single
  `.bin` with a MODE1/2352 data track, and a bare `.iso`. A `.cdg` beside
  an audio track: its packs come back from the subcode's interleave with
  parity that checks out. A MODE2/2352 track: its user data after the
  subheader.
- The CD32 on the PC: esp32ami's host program with the app's Akiko linked
  in: `hosttest/cd32host.sh` builds `hosttest/build/cd32/ami_host` (the
  68EC020's translator through rvsim). Run it with `AMI_MODEL=3 AMI_CHIP_KB=2048 AMI_SLOW_KB=0
  AMI_EXT=<extended ROM> AMI_CD=<.cue> AMI_NVRAM=<file>` and the CD32's
  Kickstart. `AMI_INPUT=<frame>:p:<bits>` presses the pad's other buttons
  (`AMIGA_CD32_*`), `AMI_WAV=` writes the sound with the CD's music. Built
  with `-DAKIKO_DEBUG`, Akiko prints each command the drive gets.
- The host program's `HT_FDWRITE=1` turns "FD writes" on: the Amiga's
  writes go to the `.adf`. `HT_JOY1=<bits>` puts a joystick in port 1
  (patch 49), held at those `AMIGA_JOY_*` bits. A boot block that writes a
  sector through `trackdisk.device` (or reads JOY0DAT, CIA-A and POTGOR
  into one) shows both on the PC.
- `hosttest/packedtest.sh <kickstart> <frames> <disk> <disk> ...` checks
  the packed floppy images (patch 48): the same disk as `.adf`, `.adz`
  and `.dms` runs in DF0 on the app's build, and each frame's picture,
  sound and 68000 PC must be the same for all. Make an `.adz` with
  `gzip -9 -n -c x.adf > x.adz`.
- `keystest`, `statstest`, `settingstest` and `menutest` check the key map,
  the figures line, the settings file and the menu. `menutest` also draws
  each page of the menu to `hosttest/build/out/menu-*.png`.
- `drawtest` checks the rule of the draw rate auto: step by step, and on
  frame times shaped like the ones measured on the badge (Desert Dream's
  heavy parts at 88 to 96 %, a heavy part followed by one at full speed,
  a light scene, a disk load, a scene on the edge, no sound). It runs
  them through a model of the sound buffer and the pacing, and gives the
  speed, the sound gaps and the changes with a fixed draw rate and with
  auto.
- `restart.sh` checks the menu's restart. With no disk, the picture and
  the sound after a restart must be the same as after a fresh start, frame
  by frame. The 68000's program counter can differ in a few frames: some
  state outlives the restart, and nobody has found where yet. The script
  gives the number of those frames. With a disk the frames can differ: a
  drive turns at a slightly different speed each turn, and esp32ami's
  drive keeps turning through a restart, as a real drive does. Then the
  disk must still load and the 68000 must not stop.

- `statetest.sh` checks the save states. Saving after the given frames
  must not change the run. Each state is then loaded into a fresh machine
  and into one that ran without a disk first. From the saved frame on,
  each frame's picture, sound and program counter must be the same as in
  the run without saving. Desert Dream (frames above), Everyway and State
  of the Art pass.

The checks read the Kickstart ROMs and disk images from where they are.
None of them is in the repository.

## Licence

The app as a whole is under the GNU General Public License, version 3 or
later. The port is under that licence. esp32ami, esp32emu, Musashi and the
patches are under the MIT licence; patch 48's `dms.c` (from xDMS) is
public domain. Some other files have other licences:
BSD-2-Clause, CC0-1.0, and the Unlicense or CC0-1.0 (in badge_hid). Each
file says which, or `REUSE.toml` does. Parts of esp32emu that the app does
not build have other licences again (Apache-2.0, BSD-1-Clause,
BSD-3-Clause, SoftFloat's); `REUSE.toml` names them. `reuse
--include-submodules lint` passes.

`LICENSE` has the GNU General Public License, and the MIT and BSD-2-Clause
texts with the copyright notices of the parts under them. ESP-IDF, the BSP
and the components they fetch are linked into the app under their own
licences (Apache-2.0 and BSD-3-Clause among them).

Amiga and Kickstart are trademarks of their owners. This is not an
official product.
