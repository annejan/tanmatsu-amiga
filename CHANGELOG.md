# Changes

The versions of the Amiga emulator for Tanmatsu, the newest first.
The app was called Amiga 500 Plus from 0.3.1 to 0.5.0, and Amiga
emulator from 0.6.0.

## 0.17.1

Prepared on 2026-12-30, not released yet.

Version 0.17.1 repairs short presses of a USB gamepad and clicks of a USB
mouse that were lost in the menu and in the questions at the start. The
choices, the save states and the CD32's and the CDTV's memory are as in
0.17.0. This version did not run on a badge when this was written.

- A short press of a gamepad's button and a click of the mouse are no
  longer lost in the menu. A press that began and ended while the app read
  a folder (the lists of disks, hard disks and Kickstarts) or drew a page
  was gone before, and one that was still held then did nothing.
- The same in the questions at the start: a press or a click while the
  next question's screen is drawn now answers that question. The button
  that answered the question before, still down or let go meanwhile, is no
  answer, as before.
- The cause was in the app's own door from USB to the menu
  (`components/port/usb_hid.c`, `usb_hid_menu()`): it read the gamepad as
  it is now, so what happened between two looks was gone. It now takes the
  changes one by one from the port kit (`badge_hid_look()`, new in the
  kit's 0.3.1). The Amiga reads the gamepad and the mouse as before.
- A gamepad that numbers its twelve buttons in Sony's order, such as a
  Logitech F310 in its D mode, has the right names for its buttons now: the
  bottom button chooses in the menu, and the sticks pressed in and the
  shoulder buttons are the mouse buttons that 0.17.0 describes. Every other
  gamepad is read as before.
- The licence file has the notice of the motion sensor's driver BMI270
  (Nicolai Electronics and Bosch Sensortec, BSD-3-Clause), which the board
  support puts into every app.
- The port kit is at version 0.3.1 (it was at a commit before its 0.1.0).

How it was tested. On the PC, `hosttest/looktest.c` (new): the app's
`usb_hid.c` and `startask.c` as they are, with the port kit's own USB code
and its own menu, a clock and a player whose reports come in while the app
is busy. With the door of 0.17.0 it fails 7 of its 20 checks: taps while a
folder is read and while a slow page is drawn, a press that is still held
at the first look, a click while a folder is read, and taps and a click
while the next question's screen is drawn. With this version all 20 pass,
and what the Amiga read is still not the menu's, nor the other way round.
The tests on the PC that use the menu, the start or the USB code pass as
for 0.17.0: every page of the menu by the keys alone, by a gamepad alone
and by a mouse alone, the start (44 cases), the right stick as the mouse
(248 checks), and the choices that 0.16.4 and 0.17.0 write. The tests of
the emulator's core on the PC (the machines, save states, packed disks)
were not run again: nothing that they build changed. By hand on a Tanmatsu,
by the owner on 2026-12-30, in the Mega Drive app with the same port kit and the
kit's own door, not in this app: two quick taps of the gamepad while a
folder loads, the menu opened with a button held, back to the game, and a
click of the mouse; all four were good. Not tested: this version on a
badge, by hand or by script; a gamepad with twelve buttons in Sony's order
(the kit's test on the PC only).

## 0.17.0

Released on 2026-12-29.

Version 0.17.0 has a new menu: the common menu of the emulators for the
Tanmatsu. A USB gamepad or a USB mouse can each do all of it, and the power
button opens it and closes it. A gamepad or a mouse alone also answers the
questions at the start. The choices, the save states and the CD32's and the
CDTV's memory of 0.16.4 are read as they are; the three slots of a disk are
slots 1 to 3 of the four.

- The menu is the common menu of the emulators for the Tanmatsu (the port
  kit's `tpk_menu`), with the Amiga's rows: Back to the game, Disk, Save,
  Load, Options, Other game, Leave. Options has the other fourteen. The 17
  rows of the old menu are all there; Reset is "Restart", States are Save
  and Load, View is "Picture".
- A USB gamepad and a USB mouse can each do all of the menu. The gamepad's
  Home (or Select with Start) and a click of the mouse's wheel open it.
- The questions at the start (the last choices, the machine, the
  Kickstart, the CD, the disks, the hard disk) take a USB gamepad and a USB
  mouse, each alone, beside the badge's keys: the D-pad or the left stick
  chooses, the bottom button (A) or Start goes on, the right button (B)
  goes back to the launcher; the mouse's wheel chooses, its left button
  goes on, its right button goes back. A second line at the bottom shows
  the gamepad's buttons while one is in. A gamepad that is plugged in while
  a question waits works at once, and so does one that sends nothing until
  it is touched. The messages for a missing card or Kickstart go away on a
  button too. The keys do what they did. Before, a gamepad did nothing
  until the Amiga ran.
- A USB gamepad's right stick is the Amiga's mouse, beside a USB mouse: slow
  near the middle, the Workbench screen across in about 1.5 seconds at full
  tilt, the same at any frame rate. The right stick pressed in is the left
  mouse button, the left stick pressed in the right one. On the A500, the
  A1200 and the CDTV the right shoulder buttons are the left mouse button
  too and the left shoulder buttons the right one; on the CD32 they stay
  its pad's. With "Port 1: joystick" the stick does nothing. The left stick
  and the D-pad are the joystick as before.
- A tap on a gamepad's fire button or on a USB mouse's button that was over
  between two frames no longer stays down until the device's next report.
- The USB host starts before the first screen. Up to 0.16.4 it started
  three seconds after the Amiga. It takes the same memory as before, but
  before the Amiga takes its own and not after.
- The power button opens the menu and closes it. Two presses no longer
  leave to the launcher: that is the last row, Leave.
- Left and Right on Disk put the next or the last disk in DF0:, and the
  menu stays. Enter shows all disks.
- Save and Load are rows of the menu, with the slot and the date of what it
  holds. There are four slots for each disk (there were three).
- Other game puts a disk in DF0: and starts the Amiga again, after a
  question.
- The app takes the badge's time zone (the launcher's setting). Before, a
  save state's day and time were UTC: an hour early in winter, two in
  summer, and so were the times of the files that the app writes on the
  card. A state saved by an older version keeps the time it shows.
- A save state of 0.15.2 or older is refused as "a state of an older
  version", and the Amiga runs on as it was. Since 0.16.0 such a state was
  called damaged and the Amiga was reset: 0.16.0 changed the state's layout
  and kept its number (0.7.0 did the same to the states before it). The
  states of 0.16.0 to 0.16.4 load as before. The layout now has a number of
  its own (4), so 0.16.4 and older do not read a state that 0.17.0 saved:
  they say "not a state of this version" and change nothing. A test on the
  PC (`hosttest/statelayout.sh`) fails when a layout changes and its number
  does not.
- Opening the menu lets go of the joystick on the keys in port 1 and of the
  CD32 pad's buttons on the keys too. Before, a direction held while the
  menu opened stayed down on the Amiga.
- On a gamepad whose D-pad is buttons, fire no longer stays dead after the
  menu while a direction is held.
- The wheel's click is no longer the Amiga's middle mouse button.
- The button of a gamepad or a mouse that chose in the menu is no press for
  the Amiga until it was let go, and how far the mouse went in the menu
  does not move the Amiga's pointer.
- The USB library is the port kit's `tpk_badge_hid` (the app's own copy of
  it is gone): it names a pad's buttons by their place, so the bottom
  button chooses on a PlayStation pad too. The USB host library under it
  went from 1.6.1 to 1.7.0 with this, the version that PicoDrive 0.1.1
  has.
- For those who build the app: `make build DEVICE=tanmatsu RELEASE=1
  TEST=1` makes a test build that stands beside the released app. It is
  `test.amiga` in the launcher, reads Kickstarts and disks from
  `/sd/amiga`, and keeps its own choices, save states and CD32 memory in
  `/sd/amiga-test`. `make build` now checks that the bootloader will map
  all of the app (`tools/check-page-tail.py`): a build whose code ended 28
  bytes over a 64 KB page edge hung at its start. `STATE=1` beside
  `TEST=1` makes the save state test: a build that loads a copy of a
  state by itself, writes what it found to the card and leaves, one state
  of its folder at each start (`docs/development.md`).

As before: the questions at the start keep their look (the common menu's
list of files is not in their place), and the Amiga does not go on where
it was left.

How it was tested. By hand on the badge, by the owner on 2026-12-28: a test
build of this menu ("yes works perfectly"). That build had the menu in
orange with a mark of a disk. This version has the common blue of all
emulators and no mark, and differs from that build in nothing else. By
script on the badge, also in orange, with nobody there, in debug test
builds, with an A500, Kickstart 1.3 and Desert Dream: every row of the main
menu, a disk change by Left and Right, Save and Load, the lists of disks,
hard disks, Kickstarts and machines, Port 1, the Keys page, Restart, Leave,
and the day and time of a state. A release test build with a test's timer
left to the launcher twice. On the PC: every page by the keys alone, by a
gamepad alone and by a mouse alone (`hosttest/amenutest.sh`), settings
files as 0.16.4 writes them (`hosttest/compattest.sh`), and the app's start
as it is, each question by the keys alone, by a gamepad alone and by a
mouse alone, with a gamepad plugged in and pulled out in the middle and
with one that is silent until it is touched (`hosttest/starttest.sh`, 44
cases). Not tested on the badge when this was written: the questions at the
start by a gamepad or a mouse, and the USB host that starts before the
first screen (the builds that ran on the badge started it after the Amiga).
Not tested on the badge by script: a gamepad and a mouse in the menu, the
A1200, the CD32 and the CDTV with this menu, a hard disk, Other game, and a
save state of 0.16.4 in this version.

## 0.16.4

Version 0.16.4 repairs the picture in some A500 demos and makes both
processors agree with WinUAE's CPU tester.

- The objects in Mental Hangover (A500) had black lines through them, and
  single frames of seven other demos had one too: a program that waits for
  the blitter could lose a line of the picture (patch 65).
- One picture in Arte (A500) was one line too high. This fault was new in
  0.16.3 (patch 64).
- WinUAE's CPU tester runs each instruction with many values and compares
  the result with UAE's, which follows measurements on real chips. The
  68000 gave another result in 7767 of 976130 cases and the 68EC020 in
  29237 of 1349344. Both now give none, the translated code too (patch
  66). The faults were in the bit field instructions on memory, PACK,
  UNPK, CHK2, CAS2, the long multiply, MOVEM and LINK with their own
  register, decimal arithmetic, $80000000 divided by -1, and the flags
  after a division that fails and after CHK. We know no program that
  showed them.

## 0.16.3

Version 0.16.3 makes the A1200 faster where a program has much code in
use, shows some demos' pictures right, and repairs a crash on the way back
to the launcher.

- The translated 68EC020 code gets up to 6 MB of PSRAM (it was 2 MB), so
  a program with much code is not translated again every few seconds
  (patch 62). On the badge the heavy part of the A1200 demo Mesh runs at
  97 to 100 % of full speed (it ran at 81 to 97 %), and most of its sound
  gaps are gone.
- The display fetches the right words when DDFSTRT or DDFSTOP has bit 1
  set, and a modulo that is written during a line counts for that line
  (patch 61). The opening picture of Pulstar and the cube in Misery (both
  A1200) were garbage. On the A500 the shapes in Mental Hangover were torn
  and wrapped round the screen, and the logo of Interference was garbled.
- When the emulator is too slow for a moment, the sound fades out and in
  again. It broke off with a click.
- Leaving the app could crash it now and then. The badge still came back
  to the launcher, but what a program had just written to a floppy image
  could be lost.
- A fault in the translator is repaired that could overwrite new code when
  the memory for it was full (patch 63).
- A machine that cannot be set up from the menu no longer leaves the wrong
  Kickstart selected.

## 0.16.2

Version 0.16.2 makes the A1200 and the CD32 (the machines with the
translated 68EC020) faster where a program writes code and runs it only
once or twice. The dispatcher looked twice into PSRAM at each such
instruction; a small table in internal RAM now answers that (patch 60).
On the badge the slowest part of the A1200 demo Arte runs at 82 to 88 %
of full speed (it ran at 68 to 75 %).

## 0.16.1

Version 0.16.1 makes the A1200 faster where a copper list calls a
sub-list on each line. The copper's writes to its own registers (COP1LC,
COP2LC, COPJMP1, COPJMP2) change only where it reads next, so they are
now done ahead of the 68000, as its colour writes are, and a WAIT before
such a write ends ahead too (patch 59). In OutrunAGA's race each of these
writes ended the CPU's slice: about 1900 slices a frame, now about 940.
On the badge the race runs at full speed with no sound gaps (it ran at 86
to 98 %, with about 230 gaps every 5 seconds).

## 0.16.0

Version 0.16.0 adds the Commodore CDTV: an A500 (68000, 1 MB chip RAM)
with its CD drive, from Kickstart 1.3 and the CDTV's extended ROM (256 KB,
`.rom`, found by its contents). The app has the CDTV's DMAC board, its
6525 TPI and its Matsushita CD drive (patch 57 and `cdtv.c`, after
WinUAE's description of them), and the bookmark RAM (16 KB) in
`/amiga/cdtv.nvr`. The CDTV plays the same `.cue` images as the CD32,
and the menu's CD row changes the disc. On the badge the CDTV Demo Disc,
Lemmings, Turrican II and the 17 Bit Collection load and play, and an
audio CD plays in the CDTV's own CD player (fire starts it). The front
panel's keys are logo+S (stop), logo+P (play/pause), logo+[ and logo+]
(the track before, the next track), logo+comma and logo+period (rewind,
fast forward): the drive takes them while its front panel is on, and the
CD player gets them as the remote's keys. The CDTV has save states
(patch 58): the drive's state and the CD sound that plays go in, and a
state needs the same disc. The bookmark RAM stays in its file. A task on
core 0 reads the CD's next 32 sectors ahead, for the data and for the
music, as the CD32's reader does, so the music does not wait for the SD
card.

## 0.15.2

Version 0.15.2 plays the FMV card's video more smoothly. When the stream
from the CD came late, the card left out pictures to catch up, and each
picture it left out made the next one late, up to the end of the clip.
Now a picture that comes late just stays, and only a decoder that is
slow catches up. The card keeps up to 8 pictures ready (as WinUAE's), its
sound starts with 8 frames ready, and the MPEG decoder is about 10 %
faster. On the badge a Video CD shows all 25 pictures a second with no
sound gaps, and the demonstration disc's MPEG Killer shows 118 to 125 of
125 pictures each 5 seconds (it was 80 to 96).

## 0.15.1

Version 0.15.1 fixes the display window when its horizontal stop comes
before its start (patch 56): the window then runs to the line's end, as on
the real chips. Amiga Power Techno Nation and Amiga CD32 Magazine Spring
1994 showed a blank screen; now they show their pictures, and all 23 CD32
discs tried on the PC reach their menu or title. With the FMV card on and
a Video CD in the drive, a notice says "Video CD: press play (Return)"
every 30 seconds until the film plays.

## 0.15.0

Version 0.15.0 adds the CD32's FMV card (patch 55): with the card's ROM
on the SD card the CD32 plays Video CDs and the MPEG clips of CD32 discs
(the demonstration disc's music videos, for example). The app decodes
the MPEG-1 video and sound itself, on the badge's other core; the P4's
PPA makes the colours. On the badge a Video CD plays at 25 pictures a
second with its sound. A CD with 10 or more track files now opens on the
badge (before, the SD card ran out of open files: Jetstrike, Techno
Nation, Amiga CD32 Magazine).

## 0.14.0

Version 0.14.0 is for the CD32. A `.cdg` file beside an audio track gives
the CD32's CD player its CD+G graphics (karaoke). On the CD32 the menu has
a "CD" row in the place of DF0: it changes the disc while the CD32 runs,
as through the lid. Discs with the CDTV trademark file boot (most CD32
Gamer cover discs: the CD32 restarts once for them, patch 54), and CD
images with MODE2 tracks open. On the PC 21 of 23 CD32 discs reach their
menu or title. On the badge a person changed karaoke discs in the CD
player, put Pinball Fantasies in (it boots) and took the disc out.

## 0.13.0

Version 0.13.0 writes to `.dms` disks with "FD writes" on (patch 53), in
the same way as to `.adz` disks. The app packs a written `.dms` again with
RLE only, so the file gets bigger (often nearly as big as an `.adf`); its
banner and `FILE_ID.DIZ` stay as they were. On the badge the packing took
1.37 seconds in the background task, at 50 frames a second.

## 0.12.0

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

## 0.11.0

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

## 0.10.0

Version 0.10.0 has save states on the A1200 (patch 50), with its 68EC020's
cache, the AGA registers and up to 8 MB of fast RAM. The RAM goes straight
from memory to the file and back, so a big state needs no buffer: on the
badge an A1200 with 8 MB of fast RAM saves in 3.4 seconds (10.6 MB) and
loads in 1.1 seconds. States of 0.9.0 and before still load. The CD32 has
no save states in 0.10.0. The start now asks for the machine first, then a
Kickstart that fits it, then the CD or the disks. On the PC the frames
after a load are the same as without the save, on the A500 and on the
A1200 with 0, 4 and 8 MB of fast RAM (Workbench 3.1 and four AGA demos).

## 0.9.0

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

## 0.8.0

Version 0.8.0 reads packed floppy images: `.adz` (an ADF packed with
gzip) and `.dms` (Disk Masher). The core unpacks them into the drive's
memory when the disk goes in (patch 48), with no copy on the SD card. The
DMS decoders are those of xDMS 1.3.2 (public domain). On the PC, 8 demo
disks from Aminet unpack with correct track checksums, with each of the
seven DMS modes. A demo gives the same 1500 frames from its `.adf`, `.adz`
and `.dms`. On the badge (debug build) three demos go in as `.dms` and
`.adz`, unpack, and run with their picture and sound.

## 0.7.0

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

## 0.6.1

Version 0.6.1 makes the A1200 faster: a frame the app does not show (with
the draw rate every 2nd or 4th frame) no longer builds a picture (patch
45), and the wait loops' check reads the registers directly (patch 46).
The race of OutrunAGA went from 74-89 % to 84-97 %. The pictures, the
sound and the 68000 are the same as before.

## 0.6.0

Version 0.6.0 adds the Amiga 1200: the 68EC020 at 14 MHz with
esp32ami's translator (68EC020 code to RISC-V code), the AGA chipset, 2 MB
of chip RAM and 0, 4 or 8 MB of fast RAM. It needs the A1200's own
Kickstart: 3.0 (39.106) or 3.1 (40.68). The A1200 is **experimental**:
on the badge Workbench 3.1 and the title of OutrunAGA (WHDLoad, from the
hard disk) run at full speed, but its race runs at 86 to 98 % with sound
gaps. Andromeda's Nexus 7 (AGA) and the WHDLoad demos run on the PC; their
speed on the badge is not measured yet. See [the status](docs/status.md). The A500 is as before: the build now chooses the CPU
at the start instead of at compile time, and the A500's speed stayed the
same on the badge. The memory question is now "Which Amiga, and how much
memory?", and the menu line Memory is now Machine. The start menu draws
only the lines that change: a move takes about 100 ms instead of 200 to
700 ms. The app is bigger (2.0 MB, the debug build 2.1 MB): the build's
partition table has one app slot of 3200 KB instead of two of 2048 KB, as
the launcher loads at most 3200 KB (found by tanmatsu-scummvm).

## 0.5.0

Version 0.5.0 adds a hard disk: an `.hdf` image as DH0:, chosen at the
start or in the menu, and new blank disks of 40, 100 or 500 MB made by
the menu. The Amiga writes to the image at once, as to a real hard disk:
keep a copy of it. Save states are not possible while a hard disk is in.
See [Hard disks](README.md#hard-disks). It also fixes the 2 MB chip choice of
0.4.0, which the app did not remember for the next start.

## 0.4.0

Version 0.4.0 adds 2 MB of chip RAM to the memory choices, as an A500
Plus with its A501+ trapdoor card has: 2 MB chip alone, or with 4 MB of
fast RAM. Kickstart 1.3 and 3.1 both find all of it (PC checks: 1989 KB
and 1967 KB of chip RAM free). The app now takes 2 MB of PSRAM for the
chip RAM, 1 MB more than before. A save state with 2 MB chip is about
2.2 MB.

## 0.3.3

Version 0.3.3 keeps `figures.txt` open instead of opening it for each
line. On the badge (Desert Dream, debug build) a line took a median of
24.5 ms and up to 169 ms before, and 11.9 ms and up to 40.6 ms after.
Each line is still flushed and synced, so a crash keeps it.

## 0.3.2

Version 0.3.2 drops the largest free block (`intbig`) from the figures.
`heap_caps_get_largest_free_block()` walks the whole heap with interrupts
off; in another Tanmatsu port that took 15 to 27 ms and made the panel's
refresh interrupt late (blue blinks).

## 0.3.1

Version 0.3.1 flips the panel on its refresh signal instead of after a
fixed 16.8 ms (`components/port/panel_refresh.c`, from tanmatsu-devilutionx).
The panel now shows up to 50 pictures a second, and the wait for the
flip went from up to 13.3 ms to at most 0.9 ms a picture (debug build,
Desert Dream and Everyway with 1 MB chip + 512 KB slow + 4 MB fast).
The Konsool build is gone.

## 0.3.0

Version 0.3.0 adds save states, fast RAM in the memory choices (2 MB or
4 MB), the colours of a PAL monitor (menu line Colours) and the side
sprites of Phenomena's megademo.

## 0.1.0

Version 0.1.0 of this app used uae4all. In heavy scenes uae4all showed 12
to 14 pictures a second. Version 0.2.0 uses esp32ami. It keeps the
emulation at 50 frames a second, and the panel shows up to 44 pictures a
second. esp32ami also has the second drive, 512 KB of slow RAM and fast
RAM (an autoconfig board, as an A500 with a memory expansion on its side).
