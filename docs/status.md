# Status

The measured speed of the A500, the A1200 and the CD32 on the badge,
and what is tested and what is not. The short version is in the
[README](../README.md#status).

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

The figures above are from the debug build. The release build has run on
the badge since 0.11.0 (the person who tested it played OutrunAGA's race
with 0.16.1). A USB mouse worked with 0.1.0, and a USB gamepad works as the
joystick and as the CD32 pad (Turrican II on the CDTV, 0.16.0).

Not tested on a badge yet:

- A USB keyboard.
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
| The race of OutrunAGA, with patch 59 | 100 % | 89 to 93 % | |
| Arte (Sanity, WHDLoad), most parts | 94 to 100 % | 38 to 100 % | |
| Arte, 25 to 65 seconds after the start | 78 to 93 % | 95 to 100 % | about 10 |
| Arte, the part from 195 seconds | 68 to 75 % | 100 % | about 9 |
| the same, with patch 60 | 82 to 88 % | | |
| Mesh (from its `.adf`), the heavy part, 0.16.2 | 81 to 97 % | 93 to 99 % | 2 to 6 |
| the same, 0.16.3 | 97 to 100 % (92 % at the least) | 89 to 93 % | 3 to 6 |

- Before patch 59 the race's sound had gaps (about 230 short periods
  every 5 seconds). The 68EC020's translator works there as it should:
  hardly any new translations and no flushes. The time went to the
  game's code, the chipset, and the CPU's slices: the race's copper list
  calls a sub-list on each line (COP1LC, COPJMP2, back with COPJMP1), and
  each of these writes ended the CPU's slice, about 1900 slices a frame.
  Patch 59 lets these writes run ahead of the CPU: about 940 slices a
  frame. On the badge (debug build, 6.6 s of the race sampled at 10 kHz)
  core 1 was then idle 9 % of the time, and the sound had no gaps.
- Once (with the first 0.6.0 test build) the race stood still after its
  start, with the music going on, right after a USB gamepad came back.
  This did not happen again on the badge, and not on the PC.
- Without the translator (a debug test) the race runs at 72 to 74 %.
- In its last part Arte writes about 30000 instructions of new code for
  each picture and runs them once: they are interpreted. A third of core 1
  went to looking for translated code at each of them, in PSRAM; patch 60
  answers that from a table in internal RAM. (Debug builds, three
  unattended runs of 9330 frames.) Why the part from 25 to 65 seconds runs
  at about 80 % is not known yet. From its floppy (0.16.3, 11500 frames)
  Arte runs at 95.6 % on average, with 100 % in most parts, 68 to 90 % in
  that part (66 to 101 seconds after the start) and 93 % at the least in
  the last one.
- Mesh has much hot code: 180 KB of 68k code, 10 MB translated. Up to
  0.16.2 the 2 MB for translated code filled every 2.7 seconds, and the
  sound had gaps through the whole demo. With up to 6 MB (patch 62) most
  5-second periods have none. The short dips left are where all of it is
  translated again.
- Not measured on the badge yet: Nexus 7 and other AGA demos. On the PC
  Nexus 7, Desert Dream, Enigma, Mental Hangover and State of the Art run
  12000 frames from the hard disk. Nexus 7 takes about a third of Arte's
  work a frame, the other four about a tenth or less.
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
title, with those of MODE2 tracks. Two showed a blank screen up to 0.15.0
(Amiga CD32 Magazine Spring 1994, Amiga Power Techno Nation): their player
gives the display window a horizontal stop before its start (patch 56).
With 0.15.1 they show their pictures, so all 23 reach their menu or title.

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
changed to skip B pictures, to read its bits 32 at a time and to make a
block's prediction with its size a constant) decodes both. A picture shows where the
Amiga's picture has colour 0. On the badge a task on core 0 decodes the
pictures and a second one the sound. When the decoder is behind, it
skips B pictures, so the sound keeps its time. A picture that is due
when the stream has not brought it yet stays on the screen, and the card
does not catch up for it: some clips are muxed faster than the drive
reads (the demonstration disc's MPEG Killer needs 77 sectors a second,
and the drive gives 75). Under a video that covers the view the PPA gets
the decoder's YUV picture and makes the colours.
On the PC a Video CD's picture is right, its sound matches ffmpeg's
decode of the track with no frame lost, and a state saved during the
video loads. On the badge (debug build, 0.15.2) Smurfen 2 shows all 125
pictures each 5 seconds with no sound gaps; it stops once for some 2
seconds where its player goes to the film's track, as on the PC. MPEG
Killer shows 118 to 125 of 125 (80 to 96 before 0.15.2). Jetstrike runs from its start into
the game with its music. The Video CD player shows a black screen until
the pad's play button (Return): then the film starts.
The CDTV (0.16.0, patch 57, `cdtv.c`), after WinUAE's description of
it: the DMAC (a Zorro II board of 64 KB, first in the autoconfig chain,
its interrupt on level 2), the 6525 TPI (the subcode bytes, the CD
sound's volume, the drive's signals) and the Matsushita drive's commands;
the extended ROM at $F00000 and the bookmark RAM at $DC8000. A task on
core 0 reads the drive's next 32 sectors ahead (`cdtv_service()`), for
the data and for the music, from the same `cdimage.c` as the CD32's; a
DMA moves its words a sector at a time as they arrive. On the PC the
reader runs in step, and the output is the same as with the reads on the
emulator's task. On the PC the CDTV Demo Disc, Lemmings, Turrican II and the
17 Bit Collection (A, B and the Continuation disc) reach their menu or
title with no read errors, and an audio CD in the CDTV's CD player gives
the track's sound sample for sample, with no drift after 30 seconds. On
the badge (release build) the Demo Disc's Psygnosis demo has its sound,
Lemmings and Turrican II (with a USB pad) play, 17 Bit A shows its copier
menu, and La Bamba plays in the CD player with its clock counting. The
front panel's keys give the Amiga key codes $72 to $77, as WinUAE's: the
drive takes them while its front panel is on; the CD player turns it off
and reads them as the remote's keys (on the PC $73 starts La Bamba and $72
stops it). Save states (patch 58): on the PC, after a load of a state
saved during the Demo Disc (1000 frames) and during La Bamba (600
frames), the pictures and the sound are the same as in the run without
the load. On the badge (debug build, unattended, seen by the camera) a
state saved and loaded during La Bamba puts the CD player's clock back
(00:19 to 00:14), and one during Turrican II's first level puts the
level's timer back; the music had no gaps after it started (the log's
`miss` count: 6 sectors at the start of the music, 3 after the load). A disc's
subcode (R-W, CD+G) on the CDTV is not known to work. On the PC, the CD
player's TV button with La Bamba (`.cdg` beside the track) shows a small
play/stop panel on a grey screen, but no CD+G pictures. With extended ROM
1.0 the drive then stops the music (play MSF 0 to 0, then play track 0),
and after about 20 seconds the player comes back at 00:00. With extended
ROM 2.30 the music stops for about 6 seconds and then plays on, and the
screen stays plain grey. FS-UAE 3.2.35 does the same with the same disc
(as a CloneCD image with a `.sub`): the music stops with ROM 1.0 and
plays on with ROM 2.30, and it shows no CD+G pictures either (its screen
is black). So the two emulators agree, and there is no reference yet
for what a real CDTV shows.

The menu of 0.17.0 (the port kit's `tpk_menu`). The owner tried a test
build by hand on the badge on 2026-12-28 ("yes works perfectly"). That
build, and those of the scripts below, had the menu in orange with a mark
of a disk; 0.17.0 has the common blue of all emulators and no mark, and
nothing else differs. Debug
test builds played it by script on the badge with nobody there, with an
A500, Kickstart 1.3 and Desert Dream: the power button opens and closes
it; Left and Right on Disk change the disk; Save and Load (1.1 MB, 0.7 and
0.2 seconds) and the Amiga goes on; the lists of disks, of the second
drive, of hard disks, Kickstarts and machines; Port 1; the Keys page;
Restart; Leave. The Amiga ran at 50 pictures a second and speed 100
between the menus, and 3796 of the main task's 8192 bytes of stack were
never used. On the PC every page is played by the keys alone, by a gamepad
alone and by a mouse alone. Not tried on the badge by script: a gamepad
and a mouse in the menu, the A1200, the CD32 and the CDTV with this menu,
a hard disk, Other game, the questions after a list, and a save state of
0.16.4 loaded by 0.17.0 (the code that reads it is unchanged).

The questions at the start take a USB gamepad and a USB mouse beside the
keys since 0.17.0, and the USB host starts before the first screen for
that (it started three seconds after the Amiga). They keep their look.
On the PC the app's start is played as it is (`hosttest/starttest.sh`):
each question by the keys alone, by a gamepad alone and by a mouse alone, a
gamepad plugged in and pulled out while a question waits, one that is
silent until it is touched, a button held from the question before. Not
tried on the badge yet: all of this, and what the USB host takes of the
memory when it starts first. The save state test writes that down
(`docs/development.md`): the bytes of internal memory and of PSRAM that the
start of the USB host took, what is free before the Amiga starts, and what
is free while it runs.

Kickstarts for the A3000 and the A4000 are refused.
