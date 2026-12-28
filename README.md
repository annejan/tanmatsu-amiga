# Amiga emulator for Tanmatsu

An Amiga 500, Amiga 1200, Amiga CD32 or Commodore CDTV on the
[Tanmatsu](https://tanmatsu.cloud), the ESP32-P4 badge of badge.team. The A500 has a 68000 and the OCS chipset
(with the ECS Agnus for 1 or 2 MB of chip RAM, as Commodore's
[Amiga 500 Plus](https://en.wikipedia.org/wiki/Amiga_500#Amiga_500_Plus)).
The A1200 has the 68EC020 and the AGA chipset, with 2 MB of chip RAM. Both
have PAL, sound, two floppy drives, a hard disk, fast RAM, a joystick on
the arrow keys and the badge's keyboard as the Amiga's keyboard. The A500,
the A1200 and the CD32 also have save states. The CD32 is an A1200 with
Akiko and a CD drive: it plays CD images (`.cue` with `.iso` and `.wav`
files, or an `.iso`), with their CD music, and has the CD32's pad. With
the ROM of the CD32's FMV card it also plays Video CDs and the MPEG clips
of CD32 discs. The CDTV is an A500 with 1 MB of chip RAM, the CDTV's
extended ROM and its CD drive: it plays CDTV discs and audio CDs from the
same CD images.

The emulator is Robert Lucencic's
[esp32ami](https://github.com/rlucencic/esp32ami), with the
[Musashi](https://github.com/kstenerud/Musashi) 68000 core of Karl Stenerud
as his [esp32emu](https://github.com/rlucencic/esp32emu) has it. Both are
unchanged git submodules. The build applies 32 patches to copies of them
(see [The emulator and the patches](docs/development.md#the-emulator-and-the-patches)).

## Status

- **A500:** the demos measured on the badge run at full speed (50 frames
  a second) with no sound gaps.
- **A1200 (experimental):** Workbench 3.1, OutrunAGA (its title and its
  race) and Pinball Fantasies (WHDLoad) run at full speed.
- **CD32:** discs boot from `.cue` images, with their CD music, CD+G
  (karaoke), save states and the menu's CD row. With the FMV card's ROM,
  Video CDs play at 25 pictures a second; the Video CD player waits for
  the pad's play button (Return). On the PC all 23 CD32 discs tried reach
  their menu or title.
- **CDTV:** the CDTV Demo Disc, Lemmings, Turrican II and the 17 Bit
  Collection load and play from `.cue` images, and an audio CD plays in
  the CDTV's CD player, with save states. logo+P is play/pause (see
  [Keys](#keys)).
- **Not there:** Kickstarts for the A3000 and the A4000 are refused.

The figures and the full test status: [docs/status.md](docs/status.md).
What changed in each version: [CHANGELOG.md](CHANGELOG.md). How the app is
put together and checked: [docs/development.md](docs/development.md).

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
| CDTV: Kickstart and extended ROM | Kickstart 1.3 (34.5), for example `kick13.rom`, and the CDTV's extended ROM 1.0 (256 KB, for example `cdtv-ext10.rom`), both `.rom`. The app finds the extended ROM by its contents and does not list it as a Kickstart. The CDTV takes the same `*.cue` and `*.iso` images as the CD32. |
| `*.cdg` | CD+G graphics (karaoke) for an audio track: next to the track's file, with the same name (`song.wav` and `song.cdg`). The CD32's CD player shows them when the track plays. |

A Kickstart ROM is under copyright. Use the ROM of your own Amiga, or buy one
(for example with Amiga Forever).

The floppy disks are read only unless "Disk writes" in the menu's Options
is on (it is off at first). Off, the app opens no floppy image for writing, and a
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
| `amiga500.cfg` | The last choices: Kickstart, disks (`fdwrite=on` or `off`), hard disk (`hd=`, `hdwrite=on` or `off`), the CD32's CD (`cd=`), machine (`model=500`, `1200`, `32`, the CD32, or `1991`, the CDTV) and memory (`chip=`, `slow=`, `fast=` in KB), port 1 (`port1=mouse` or `joystick`), view, colours (`colours=monitor` or `direct`), draw rate (`drawrate=auto`, `1`, `2` or `4`), volume. |
| `harddisk-<size>mb.hdf` | A new blank hard disk, made by the menu. |
| `cd32.nvr` | The CD32's NVRAM (1 KB): the games' saved settings and high scores. |
| `cdtv.nvr` | The CDTV's bookmark RAM (16 KB): the games' saved settings and high scores, and the CDTV's own settings. |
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
   2 MB chip + 8 MB fast. The CD32: 2 MB chip, with a CD. The CDTV: 1 MB
   chip (68000), with a CD.
2. Which Kickstart (only with more than one). It must fit the machine: the
   A1200's ROMs (39.106, 40.68) only on the A1200, an A500's only on the
   A500, the CD32's (40.60) only on the CD32. The CDTV needs an A500's
   Kickstart (1.3) and the CDTV's extended ROM on the card. Kickstart 3.1.4 and 3.2 (45
   and up) go on the A500 and the A1200. If it does not fit, the app says so
   and asks again.
3. On the CD32 and the CDTV: which CD ("(none)" is the first line). No floppy or hard
   disk. To change the CD, choose again at the next start.
4. Which disk in DF0 ("(none)" is the last line).
5. Which disk in DF1 ("(none)" is the first line).
6. Which hard disk ("(none)" is the first line). Only when there is an
   `.hdf` file in `/amiga`.

Each list starts on the last choice. Up and Down choose. Enter goes to the
next question; on the last one it starts the Amiga. Esc or the power button
goes back to the launcher.

A USB gamepad and a USB mouse answer the questions too, each alone:

| | Keyboard | Gamepad | Mouse |
|---|---|---|---|
| Choose | Up, Down | D-pad or left stick | Wheel |
| Go on, start | Enter or a space bar | Bottom button (A), or Start | Left button |
| Back to the launcher | Esc, or the power button | Right button (B) | Right button |

While a gamepad is in, a second line at the bottom of the screen shows its
buttons. It may be plugged in while a question waits. A gamepad that sends
nothing until it is touched is taken up with its first press, and that
press counts. A direction that is held comes again as in the menu, and
stops at the end of the list. A button that is down when a question comes
up is no answer until it was let go. A message of the app (no card, no
Kickstart) goes away on any key, or on a button of the gamepad or the
mouse.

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
> menu has no Save and no Load row then. Choose "No hard disk" to use save
> states again.

The hard disk is DH0:. Kickstart finds it while it starts, so a change of
hard disk restarts the Amiga (the menu asks first). Kickstart 3.1 uses the
IDE port of Gayle, as an A600; Kickstart 1.3 uses a small autoconfig board
with its own driver in ROM. Both read the disk's RDB (Rigid Disk Block).
An image without an RDB (one partition only) also works.

To start with a new disk: in the menu, choose Options, Hard disk, then "New
blank hard disk of 40 MB" (or 100 or 500 MB). The app makes
`/amiga/harddisk-<size>mb.hdf` with one partition (DH0:, bootable, the old
filesystem, which every Kickstart has). Making a 500 MB disk can take a
while. Then start Workbench from a floppy and format DH0: (Workbench 3.1:
select the disk's icon, then Icons > Format Disk). Kickstart 2.0 and later
can format it as FFS. Copy Workbench to it with the Install disk, or with
the Shell.

"Hard disk writes" in the menu's Options switches the writes off and on.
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
| Power button | The menu, and in the menu: back to the Amiga |
| logo+M, logo+Esc | The menu |
| logo+F | The speed figures on the screen, on or off |
| logo+D | The draw rate: auto, every frame, every 2nd frame, every 4th frame |
| logo+V | The next view |
| logo+R | Reset the Amiga |
| logo+N | The next disk image into DF0 |
| logo+P, logo+S | The CDTV: play/pause, stop (its front panel, or its remote in the CD player) |
| logo+[, logo+] | The CDTV: the track before, the next track |
| logo+comma, logo+period | The CDTV: rewind, fast forward |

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
in port 2: its D-pad or its left stick, and any of its first four buttons
is fire.

The gamepad's right stick is the mouse too, beside a USB mouse. A small
tilt moves the pointer slowly, for exact pointing; at full tilt it crosses
the Workbench screen in about 1.5 seconds. Nothing moves near the middle of
the stick. The right stick pressed in is the left mouse button, and the left
stick pressed in is the right one. On the A500, the A1200 and the CDTV the
right shoulder buttons are the left mouse button too, and the left shoulder
buttons the right one (buttons 5 to 8 on most pads); on the CD32 the
shoulders are its pad's. The stick's rest is where it lies when the pad is
plugged in, so leave the right stick alone then: a stick that rests a little
off the middle does not make the pointer creep.

"Port 1" in the menu's Options puts a joystick in port 1 in place of the mouse.
The badge's keys (the arrow keys, left space fire, middle space the second
button) are then that joystick, and the USB gamepad stays the joystick in
port 2: two players, or a game that reads its joystick in port 1. The mouse
does nothing then, and neither does the gamepad's right stick. The setting stays for the next start (`port1=` in
`amiga500.cfg`).

On the CD32 the joystick in port 2 is the CD32's pad. The badge's keys:
left space red (fire), middle space blue, right space yellow, Tab green,
left Shift and right Shift the left and right shoulder, Return play. A
USB gamepad: button 1 red, 2 blue, 3 yellow, 4 green, 5 and 7 the left
shoulder, 6 and 8 the right one, 9 and 10 (select, start) play. These keys
still go to the Amiga's keyboard too.

## The menu

The power button opens the menu, and closes it again from every page. So do
logo+M and logo+Esc, the Home button of a USB gamepad (or Select with
Start), and a click of the mouse's wheel. The Amiga stops between two
frames while the menu is open. The sound is silent. The keys that were down
are let go, so no key stays down on the Amiga.

It is the common menu of the emulators for the Tanmatsu (the port kit's
`tpk_menu`), with the Amiga's rows. The keyboard, a gamepad and a mouse can
each do all of it; the bottom line shows the keys of the one used last, and
F1 shows the app's keys.

| Row | What it does |
|---|---|
| Back to the game | The Amiga goes on where it stopped. |
| Disk | The disk in DF0:. Left and Right put the next or the last disk image in, without a reset, and the menu stays. Enter shows all of them, with "No disk" to take it out; the one chosen goes in and the Amiga goes on. |
| CD (the CD32 and the CDTV, in the place of Disk) | Enter shows the CD images and "No CD". The disc changes as through the lid: the drive is empty for a second, then the new disc is in. The CD32's CD player goes on with the new disc; a CD32 that booted from its CD restarts, and a CD32 without a disc boots the one put in. The save states are those of the new CD. |
| Save, Load | The whole Amiga to the SD card, and back. The row shows the slot and the date of what it holds; Left and Right choose another of the four slots. Enter saves over it or loads it, and the Amiga goes on. The slots belong to the disk in DF0:, in `/sd/amiga/states/<disk>-<slot>.ast` (about 1.2 MB each, more with fast RAM). A load puts the saved disks back in the drives, and restarts the Amiga first if the state needs another Kickstart or memory. A load reads the disk images and does not write them. A state of a disk that changed since ("Disk writes" on) does not load. On the A1200 a state is about 2.2 MB, 6.5 MB with 4 MB fast RAM, 10.6 MB with 8 MB. On the CD32 the slots are those of the CD (about 2.5 MB). A CD32 state holds the CD drive and where its music plays, and loads only with the same CD in the drive; the NVRAM is not in it (it keeps what the games saved last). **With a hard disk in, both rows are gone:** the image changes as the Amiga runs. |
| Options | The page below. |
| Other game | The list of the disk images (of the CD images on the CD32 and the CDTV). The one chosen goes into DF0: and the Amiga starts again, after a question with "No" chosen. |
| Leave | Back to the launcher. |

Options:

| Row | What it does |
|---|---|
| Volume | The volume of the speaker, in steps of 5. The volume keys do the same. |
| Picture | How the picture fills the screen: see [Views](#views). |
| Port 1 | The mouse (the default), or a joystick on the badge's keys. See [Keys](#keys). |
| Second drive | The disk in DF1:. Enter shows the disk images and "No disk". |
| Hard disk | Enter shows the `.hdf` files, "No hard disk" and new blank disks of 40, 100 and 500 MB. The Amiga restarts. See [Hard disks](#hard-disks). |
| Kickstart | Enter shows the Kickstarts on the card. The Amiga restarts. A Kickstart that does not fit the machine is refused, and the Amiga stays as it was. |
| Machine | Enter shows the A500, the A1200, the CD32 and the CDTV, each with its memory. The Amiga restarts. If the Kickstart in use does not fit the new machine, the app takes the first Kickstart on the card that fits it. If none fits, the Amiga stays as it was. |
| Disk writes | Off: the floppy disks are write protected (the default). On: the Amiga writes to `.adf`, `.adz` and `.dms` images. The disks in the drives go in again, writable or protected. |
| Hard disk writes | On: the Amiga writes to the hard disk image (the default). Off: the image is write protected. |
| Colours | `monitor`: the colours as a PAL monitor shows them, with darker middle steps (the default). `direct`: each 4-bit gun as it is, brighter (as 0.2.0). |
| Draw rate | Auto, every frame, every 2nd, every 4th: see [Draw rate](#draw-rate). |
| Speed figures | The speed figures on the screen, on or off. |
| Keys | The app's keys, on the badge and on a gamepad. |
| Restart | A reset: the Amiga starts again with the same Kickstart, memory and disks. |

A restart (Kickstart, Machine, Hard disk, Restart, Other game) loses what
the Amiga was doing. The menu asks first, with "No" chosen. The disks stay
in the drives (Other game changes the one in DF0:).

With a mouse, a click while no pointer shows only brings the pointer: the
next click chooses.

| | Keyboard | Gamepad | Mouse |
|---|---|---|---|
| Another row | Up, Down; a letter jumps to the next name that starts with it | D-pad or left stick | Move, or the wheel |
| Choose | Enter, or a space bar | The bottom button | Click |
| Change a value | Left, Right | Left, Right | Click on `<` or `>` |
| A page further in a long list | Left, Right | Left, Right | |
| Back a page | Esc, or Backspace | The right button | The right button |
| Close the menu | Power, or Fn+Esc | Home, or Select with Start | |

A line at the bottom says why something could not be done, in red. The menu
saves the choices to `amiga500.cfg` when it closes.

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

To change it, press logo+D or use "Draw rate" in the menu's Options. A notice shows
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

## Licence

The app as a whole is under the GNU General Public License, version 3 or
later. The port is under that licence. esp32ami, esp32emu, Musashi and the
patches are under the MIT licence; patch 48's `dms.c` (from xDMS) is
public domain. Some other files have other licences:
BSD-2-Clause, CC0-1.0, and the Unlicense or CC0-1.0 (in the port kit's USB
library). The menu's letters are the font Saira Regular, under the SIL Open
Font License 1.1. Each file says which, or `REUSE.toml` does. Parts of esp32emu that the app does
not build have other licences again (Apache-2.0, BSD-1-Clause,
BSD-3-Clause, SoftFloat's); `REUSE.toml` names them. `reuse
--include-submodules lint` passes.

`LICENSE` has the GNU General Public License, the MIT and BSD-2-Clause
texts with the copyright notices of the parts under them, and the font's
licence. ESP-IDF, the BSP
and the components they fetch are linked into the app under their own
licences (Apache-2.0 and BSD-3-Clause among them).

Amiga and Kickstart are trademarks of their owners. This is not an
official product.
