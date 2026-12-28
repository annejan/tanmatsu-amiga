# Development

How the app is put together, the patches to the emulator, the figures
of the debug build and the checks on the PC. Building the app is in the
[README](../README.md#building).

## How it is put together

| Folder | What |
|---|---|
| `external/esp32ami`, `external/esp32emu` | The emulator, as git submodules |
| `patches/` | The changes to them (below) |
| `tools/get-core.sh` | Copies the emulator to `core/` and applies the patches |
| `components/port/` | The badge side: the tasks, the panel, the sound, the keys, the menu, the settings, the figures |
| `port-kit/` | The Tanmatsu port kit, as a git submodule. Of it the app builds `tpk_menu` (the common menu of the emulators) and `tpk_badge_hid` (USB mice, gamepads and keyboards, from konsool-HID) |
| `components/port/amenu.c` | The Amiga's rows in that menu; `port.c` carries out what they ask |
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
| main | 0 | The questions at the start, then the keys, the menu, the figures |
| `usb_events`, `hid_events`, the HID driver's task | 0 | USB mouse, gamepad and keyboard (`tpk_badge_hid`). `main.c` starts the USB host before its first screen (`usb_hid_start()`), so that a gamepad or a mouse answers the questions at the start (`startask.c`) |
| `ami-log`, `ami-watch` | 0 | The debug build's log writer and stall watch |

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
| `56-diw-hstop-before-hstart.diff` | The display window is a flip-flop: a HSTOP before its HSTART (ECS's and AGA's DIWHIGH can give one) closes it only on the next line, so the window runs to the line's end. | Amiga Power's InterPlay player writes DIWHIGH $0100: Techno Nation and Amiga CD32 Magazine Spring 1994 showed a blank screen. Pinball Fantasies gives the same 3000 frames and sound. |
| `57-cdtv.diff` | The CDTV's hooks: `amiga_cdtv_t` (the DMAC's registers, each line, the CD sound, a reset) and `amiga_config_t.cdtv`; the DMAC first in the autoconfig chain; the extended ROM at $F00000 (not mirrored); the bookmark RAM (16 KB, every byte) at $DC8000. No save states with the CDTV. | The Commodore CDTV (`cdtv.c`). Without it the machines are as before. |
| `58-states-cdtv.diff` | Save states with the CDTV: `state_size`, `state_save` and `state_load` in `amiga_cdtv_t`, and a `CDTV` section (the DMAC's place, then the host's state as Akiko's). | The DMAC, the TPI and the drive go in a state; a load gives the same frames and sound as the run without it. |
| `59-copper-ahead.diff` | The copper's own registers (COP1LC, COP2LC, COPJMP1, COPJMP2) are written in the run ahead of the 68000, as the display's are, and a WAIT that does not wait for the blitter ends ahead too when such a write or a display write comes next. | OutrunAGA's race on the PC (translator in rvsim): 941 CPU slices a frame, not 1892; 18 race pictures the same, one sound effect 2 to 3 samples off. The A1200's boot and OutrunAGA's title (3500 frames) the same. Of seven A500 demos three the same for 3000 frames; three differ in one picture (text being drawn, a blink); Sanity Interference's random walks take other paths (their random numbers come from the CPU's timing). |
| `60-interpreter-on.diff` | Code that a program writes and runs once or a few times is interpreted, not translated. The dispatcher looked twice into PSRAM at each such instruction (a translated block there? a place in one to resume?). One table in internal RAM (4 KB) answers that, and the interpreter runs straight on through code in sequence while it says no. | On the PC Arte (9600 frames), OutrunAGA's race (4800), Nexus 7 (9000) and Desert Dream (12000): 696 pictures, the sound and the work of each frame the same. |
| `61-aga-fetch.diff` | DDFSTRT and DDFSTOP keep bit 1 with the ECS and the AGA Agnus (it was dropped, so a line could fetch one block too few). The bit counts for the words fetched; the picture's place on the line moves with it only in super-hires. A plane's modulo is added with the last block it fetches on a line, so a BPLxMOD write between the line's first and last block counts for that line (it counted from the next line on). It uses the fetch that the line began with, also when the program changes DDFSTRT or DDFSTOP meanwhile. | On the PC, compared with FS-UAE: the opening picture of Pulstar (Abyss) and the shaded cube in Misery (The Black Lotus) were garbage and are right now, and a line of wrong pixels under a picture in Arte is gone. On the A500 the ribbon of cubes in Mental Hangover (Scoopex) no longer wraps round to the other side of the screen, the logo of Interference (Sanity) is no longer garbled, and the car in Phenomena's megademo is whole. 15 other A1200 disks (6000 to 20000 frames each) and 13 other A500 disks (10000 to 12000 frames, four memory sizes): the same pictures; the sound is the same in all of them. On the badge Arte and Mental Hangover ran with it. |
| `62-jit-arena.diff` | The translated code's arena is up to 6 MB (it was 2 MB at most). A RISC-V `jal` reaches 1 MB either way and every block calls the shared routines with one, so the arena is made of up to three regions of 2 MB, each with its own copy of the routines in its middle; a block calls those of its region. The badge takes 6 MB or 4 MB when that leaves 1.5 MB of PSRAM free. A program with much hot code (the Mesh demo: 180 KB of 68k code, 10 MB translated) filled 2 MB every 2.7 s; the same code was then translated again and interpreted until it was hot again, a third of core 1's time. The arena also starts again at the end of a region when the CPU wrote more than a million times beside translated code while that region filled: such writes take a longer way, and most of that code belongs to parts of the program that are over. (Without this Arte's zoomer ran at 62 %, not at 82 %.) On a machine without the fast RAM board the badge takes more than 2 MB only when one free block of 9 MB is left (`jit_keep`, set by `start_machine()`), so the menu can still change to a machine with 8 MB of fast RAM; and a change of machine gives the arena back first (`jit_release()`). The writing of `.adz` and `.dms` files, on core 0, no longer takes the arena's memory while the 68EC020 runs from it. |
| `63-jit-stale-exit.diff` | When the arena is full while a block is translated, everything in it goes. The dispatcher then still wrote a link, or the target of a computed jump, at the place of the exit it came from, which could be inside the new code. It forgets that exit now. | On the PC with an arena of 64 KB the Mesh demo stopped on a bad instruction before frame 9000; with the patch the picture and the sound are those of a 2 MB arena. (The badge's arena is at least 256 KB, where this was not seen.) |
| `64-late-modulo.diff` | Patch 61 counts a modulo for the line on which it is written. The copper loses no slots to the bitplanes here, so a long copper list that writes a modulo last, on a line with 5 or 6 lores planes (or 3 or 4 hires planes), wrote it before the line's last fetch and not after it: the picture of the skeleton in Arte on the A500 was one line too high (0.16.3). The time of such a write now counts the slots that the bitplanes took (68000 machines only). The copper itself keeps its timing. A500 only: 17 disks, 12000 to 19000 frames each, twice: only Arte's picture changes, back to that of 0.16.2 and vAmiga. |
| `65-dmacon-unchanged.diff` | Each change of DMACON planned the line's bitplane fetch and the copper's next step again from the time of the write. With BLTPRI set the 68000 waits for the end of a blit inside one instruction, so that time can be lines later: a fetch that was already due was lost, a black line stood in the picture and the rest of it moved down one line. Now only a write that changes DMAEN or BPLEN plans the fetch again, and one that changes DMAEN or COPEN the copper. Mental Hangover on the A500 (15792 lost fetches in 7150 frames, now 0) and single frames of seven other demos are right now. The hangs of patches 30 and 31 stay fixed. |
| `66-cpu-tester.diff` | What WinUAE's CPU tester (cputest, December 2026) found in the 68000 and the 68EC020, one instruction a case, its records replayed on the interpreter and on the translator. 68EC020: BFCHG, BFCLR, BFSET and BFINS over 5 bytes changed bits outside the field; BFFFO with an offset register above 31; PACK and UNPK with `-(An)` had the bytes swapped, and A7 moved too far; CHK2 and CMP2; CAS2.W; MULU.L and MULS.L with one register for both halves; DIVS.L of $80000000 by -1; MOVEM to `-(An)` with An in its list. Both: LINK A7; DIVS.W of $80000000 by -1; ABCD, SBCD and NBCD with digits above 9; the flags after an overflow or a zero divide of DIVx, and after CHK (most of them undefined in the manual, as measured on chips). Exceptions: the numbers and frames of coprocessor and MMU opcodes and of RTE's format error, the 92-byte frame for an odd PC, the 68000's address error frame and registers, T0 trace; an odd address error vector halts the CPU. Of 976130 cases 7767 were different on the 68000, of 1349344 on the 68EC020 29237 (interpreter and translator alike): now 0. Rare cases with odd addresses, off in that run, still differ in what is saved on the stack. The demos: 17 A500 disks are the same in picture, sound and PC, 17 on the A1200 in sound, and in picture but for some rows of a loader's flashing colours. The tester's records and scripts are not in this repository. |
| `67-state-version-4.diff` | A save state's layout changed twice without a new number: 0.7.0 gave the input more fields (version 2) and 0.16.0 gave autoconfig a fourth board (version 3), so the states of the versions before were refused as "a damaged state" after the Amiga was reset. The present layout is version 4. A state of version 2 or 3 is still read when its sections have this build's lengths (the states of 0.16.0 to 0.16.4 do). `amiga_state_older()` compares the lengths of the sections with a fixed length, and of the hosts' parts, before anything is loaded: an older layout is refused as "this state is from an older version" and the Amiga runs on. `amiga_state_section()` gives those lengths to `hosttest/statelayout.sh`. |

Patches 10 and 11 change only CMake and Kconfig files. Patches 30 and 31
are the two hang fixes. Patches 40 and 43 change only the picture. Patch 41
adds save states and changes no output. Patch 42 changes the pictures only
when the app turns the colours `monitor` on.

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
| `short` | Sound blocks the emulator could not fill (the sound fades out and in again there: `gapfade.c`) | 0 |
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
card (a test build: in `/sd/amiga-test`, and so for `prof.bin`). The debug build then keeps core 1's program counter 10000 times a
second (the last 6.5 seconds outside the menu) and writes them to
`/sd/amiga/prof.bin` when you go back to the launcher.
`tools/prof.py prof.bin build/tanmatsu/application.elf riscv32-esp-elf-nm`
names the functions; `(translated 68EC020 code, PSRAM)` is the A1200's
translator's output. A `profile` file that begins with `0` samples core 0
in its place (the FMV card's decoder runs there).

## A test build, and a run with nobody at the badge

`make build DEVICE=tanmatsu TEST=1` (with or without `RELEASE=1`) makes a
build that stands beside the released app: it is `test.amiga` in the
launcher ("Amiga menu test"), reads Kickstarts, disks, hard disks and CDs
from `/sd/amiga`, and keeps what it writes itself in `/sd/amiga-test`: the
last choices, the save states, the CD32's and the CDTV's memory, the log,
the figures. (A new blank hard disk still goes to `/sd/amiga`, and "Disk
writes" writes the image that is in the drive.)

A debug build runs the Amiga without keys when the file `autorun` is in
its own folder (`/sd/amiga`; the test build's: `/sd/amiga-test`): the start
takes the last choices without asking, so put `amiga500.cfg` there first.
Its lines are steps at a frame of the run, in order: `save <slot> <frame>`,
`load <slot> <frame>`, `machine <choice> <frame>`, `fire <frame>`, `up`,
`down`, `left`, `right <frame>`, `play <frame>` and `leave <frame>`.

One more line plays the menu: `keys <steps>`, with commas between the
steps. A number waits that many milliseconds. `power`, `esc`, `up`,
`down`, `left`, `right`, `enter`, `back`, `home`, `end` and `f1` are that
key, put into the board support's queue as its own task does; `down*3000`
holds it that long; `=x` is the letter x. `shot` writes the picture to
`shot-a.raw`, `shot-b.raw` and so on: the menu's while it shows, else the
Amiga's. The port kit's `tools/shot2png.py` makes a PNG of each. The log
has a line for each picture, for what the menu asked of the Amiga, and for
the menu's opening and closing. A script cannot make a gamepad or a mouse:
those are USB reports. A test build takes `autorun` away when it has read
it.

Play the same steps on the PC first:
`hosttest/amenutest.sh --keys "<steps>" [folder]` runs them against the
menu with a stand-in Amiga (an A1200 with a dozen disks). It prints what
the menu asked of the Amiga each time it closed, and writes the menu's
pictures to the folder. So the rows that the steps land on are known
before a slot on the badge is spent.

### The save state test

`make build DEVICE=tanmatsu RELEASE=1 TEST=1 STATE=1` makes a release
build that checks, with nobody at the badge, that it loads the save
states of a released version. It is `test.amiga` too. It works on copies:

1. Copy the states from `/sd/amiga/states` to the folder
   `/sd/amiga-test/state-test`, with their names (`<disk>-<slot>.ast`,
   slot 1 to 4). The folder holds nothing else. If
   `/sd/amiga-test/state-test.next` is there, put a `0` in it (or take it
   away): it counts the starts of a round.
2. Install the build and start it once for each state. Each start takes
   one state, the next one by name (`state-test.next` holds the count; it
   is written before the state is read, so a state that stops the app
   does not stop the ones after it). The start takes the machine, the
   Kickstart and the disks from the state's header (they are read from
   `/sd/amiga`), starts with no sound, and after 150 frames loads the
   state's slot as the menu's Load row does. After 250 more frames it
   leaves to the launcher. A watchdog leaves after 90 seconds whatever
   happens. One start for each state because the machines differ, and
   because a player loads a state after a start too.
3. Read `/sd/amiga-test/state-test.txt`. The first start of a round
   begins the file; each later start adds its lines after an empty line.
   A good start has these lines:

```
save state test: Amiga 0.17.0, release build, 2026-12-28 21:14:03
USB host: started in <ms> ms before the card; it took <bytes> bytes of internal memory and <bytes> of PSRAM, free after it <bytes> and <bytes>
state 1 of 9: /sd/amiga-test/state-test/desert-dream-a-1.ast, 1204224 bytes, version 3
state: machine 0 (A500: 512 KB chip + 512 KB slow), Kickstart /sd/amiga/kick13.rom, DF0 /sd/amiga/desert-dream-a.adf, DF1 (none), CD (none)
before the Amiga starts: internal memory <bytes> free, PSRAM <bytes> free, largest block <bytes>
load: slot 1 asked at frame 151: /sd/amiga-test/state-test/desert-dream-a-1.ast, 1204224 bytes
load: slot 1 OK in 262 ms
after: 250 frames since the load, PC 00c1a2, the 68000 runs; picture 360 x 284 written: /sd/amiga-test/state-test-1.raw
memory with the Amiga running: internal <bytes> free (least <bytes>), PSRAM <bytes> free
leaving; 9 states in the folder
```

   (The numbers and names are examples; the memory's numbers are for the
   badge to say.) A state that does not load gives
   `load: slot 1 FAILED in ... ms:` and the sentence that the menu would
   show. `no state:` or `cannot start:` means that the start did not come
   as far as the load: the line says why. The last start ends with
   `leaving; that was the last of 9 states`, and one start more says
   `no state: all 9 of ... are done` and how to begin again.
4. `/sd/amiga-test/state-test-<number>.raw` is the Amiga's picture five
   seconds after the load of state `<number>`:
   `port-kit/tools/shot2png.py state-test-1.raw state-test-1.png`.

The three lines about memory are there because the USB host starts before
the first screen since 0.17.0, and so before the Amiga takes its memory:
what the start of the host took, what the Amiga finds, and what is left
while it runs.

The build writes no choices and no state, and it writes, deletes and
moves files in `/sd/amiga-test` only (`components/port/rofiles.c`): a
state brings its drives' write protection with it, and the Amiga must not
write to a disk of `/sd/amiga` here. So the files in `/sd/amiga` stay as
they are, and so does `/sd/amiga-test/amiga500.cfg`. A state of an `.rp9`
disk cannot be tried this way (its disk is unpacked to a file). The last
line of a start that ended as it should begins with `leaving`: without it
the app crashed (a release build then goes back to the launcher by itself
at its next start, which takes no state and writes no line: start it once
more) or the watchdog's line says that it hung. It is never a build for
a player.

## PC checks

`hosttest/` builds the emulator five times on the PC: as upstream, with the
speed changes, with the hang fixes as first written, with the app's patches
before patch 40, and as the app has it.
It also builds the port's plain-C parts and PAX. It takes PAX from
`managed_components/`, so run `make build DEVICE=tanmatsu` once first.

```
make build DEVICE=tanmatsu   # once: fetches PAX
make hosttest                # builds the checks; runs keystest, statstest, settingstest, amenutest, starttest, drawtest, cdimagetest, gapfadetest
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
- With `HT_CDTV=<the CDTV's extended ROM>` the host program's A500 is a
  CDTV with the disc `HT_CD`; `HT_CDTVLOG=1` prints the drive's last
  command and sector every 250 frames, and `HT_PANEL=<frame>:<button>`
  presses a front panel button (0 stop, 1 play/pause, 2 back, 3 forward).
  `HT_KEY=<frame>:<Amiga key code>` holds an Amiga key for 5 frames (the
  CDTV's remote: $72 stop, $73 play/pause).
- With `HT_FMV=<the FMV card's ROM>` the host program's CD32 has the FMV
  card; `HT_FMVLOG=1` then prints the card's counts every 250 frames
  (pictures decoded, shown, late, dry sound, B pictures left out, pictures
  dropped) and how far Akiko's reader is.
- `hosttest/packedtest.sh <kickstart> <frames> <disk> <disk> ...` checks
  the packed floppy images (patch 48): the same disk as `.adf`, `.adz`
  and `.dms` runs in DF0 on the app's build, and each frame's picture,
  sound and 68000 PC must be the same for all. Make an `.adz` with
  `gzip -9 -n -c x.adf > x.adz`.
- `keystest`, `statstest` and `settingstest` check the key map, the
  figures line and the settings file.
- `amenutest.sh` plays every page of the menu three times, by the keys
  only, by a gamepad only and by a mouse only, through the BSP's own input
  events and the USB library's own gamepad report (the port kit's scripted
  badge). The Amiga's side is a stand-in that writes down what it was
  asked, so the test also checks what each row asks of the Amiga. It
  draws the pages to `hosttest/build/out/menu/`. Run it alone with
  `hosttest/amenutest.sh [folder]`.
- `starttest.sh` plays the app's start: `main/main.c` as it is, with a
  stand-in for the badge (the BSP's input queue and the gamepad's report
  come from a script, the screen is the lines of text on it, the card is a
  folder, the port writes down what it was started with). 44 cases: each
  question by the keys alone, by a gamepad alone and by a mouse alone, the
  way out of each, a gamepad plugged in and pulled out while a question
  waits, one that is silent until it is touched, a button or a direction
  that is down when a screen opens, a held direction, the messages for a
  missing card and Kickstart, and the USB host not starting. It also
  checks that the USB host starts before the first screen and the card,
  that it is stopped before the launcher, and that a line of the small
  text fits the screen. `hosttest/starttest.sh -v [case]` shows the
  screens.
- `compattest.sh [tag]` asks before a release whether the files of the
  released version still load (not a part of `make hosttest`: it needs
  the tag in the clone). It builds `settings.c` of the tag and of this
  tree: the old program writes 240 `amiga500.cfg` files, this tree's reads
  them, and the other way round. For the save states it only says which
  lines of `port.c` that write and read a state differ from the tag's, and
  whether the emulator's files do: the state file's head is read by
  `port.c`, which builds only for the badge.
- `statelayout.sh` checks that a save state's layout has a number of its
  own. The lengths of the state's sections with a fixed length must be the
  lines of the source's `AMIGA_STATE_VERSION` in `hosttest/state-layout.txt`.
  A field more or less in a unit's state changes a length: give the layout
  the next number then, and a block of its own in that file. Without a new
  number the released version's states are refused as damaged and the Amiga
  is reset, as 0.16.0 did to the states of 0.15.2. With a Kickstart, a
  number of frames and a state of an older layout as arguments, it also
  loads that state into the running machine: it must be refused as "from
  an older version" and the run must go on as without it.
- `padmousetest` checks the gamepad's right stick as the mouse. It builds
  `usb_hid.c` as it is, with `padmouse.c` and a stand-in USB host and
  clock. Nothing moves in the dead zone, with a stick that rests off the
  middle, or with an axis that rests at an end (a trigger). Full tilt gives
  the same counts in 1.5 s at 100, 50 and 25 frames a second and in every
  direction, and a diagonal is no faster. It checks the buttons on each
  numbering of a pad, the CD32's shoulders, a tap between two frames, what
  is held through the menu, a pad that is pulled out, and port 1 as a
  joystick. The speed comes from a measurement: Workbench 3.1 moves its
  pointer one pixel of 640 for a count (`HT_MOUSE` of `hosttest.c`).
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
