// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Checks components/port/settings.c: the defaults, a file written and read
// again, and damaged or strange files.

#include <stdio.h>
#include <string.h>

#include "drawrate.h"
#include "settings.h"

static int failed, checks;

#define CHECK(cond, what)                                   \
    do {                                                    \
        checks++;                                           \
        if (!(cond)) {                                      \
            failed++;                                       \
            printf("FAIL: %s (line %d)\n", what, __LINE__); \
        }                                                   \
    } while (0)

int main(int argc, char** argv) {
    settings_t s, t;
    settings_defaults(&s);
    CHECK(s.kick[0] == '\0' && s.df0[0] == '\0' && s.chip_kb == 512 && s.slow_kb == 512 && s.fast_kb == 0,
          "defaults: memory, no fast RAM");
    CHECK(strcmp(s.view, "pal") == 0 && s.draw == DRAW_AUTO && s.volume == 100, "defaults: view, draw auto, volume");
    CHECK(s.crt, "defaults: monitor colours");
    CHECK(s.hd[0] == '\0' && s.hd_write, "defaults: no hard disk, writes on");
    CHECK(!s.fd_write, "defaults: floppy writes off");
    CHECK(!s.port1_joy, "defaults: the mouse in port 1");
    CHECK(s.model == 500, "defaults: the A500");

    strcpy(s.kick, "kick13.rom");
    strcpy(s.df0, "Workbench 1.3 (disk 1).adf");
    strcpy(s.hd, "Workbench 3.1.hdf");
    s.hd_write = false;
    s.fd_write = true;
    s.port1_joy = true;
    s.model    = 1200;
    s.chip_kb  = 2048;
    s.slow_kb  = 0;
    s.fast_kb  = 4096;
    strcpy(s.view, "wide");
    s.crt    = false;
    s.draw   = 4;
    s.volume = 35;
    char text[1024];
    int  n = settings_format(&s, text, sizeof(text));
    CHECK(n > 0 && (size_t)n < sizeof(text), "formats");
    settings_defaults(&t);
    CHECK(settings_parse(&t, text) == 16, "all sixteen read back");
    CHECK(strstr(text, "\nchip=2048\n") != NULL, "chip=2048 in the file");
    CHECK(strstr(text, "\nmodel=1200\nchip=") != NULL, "model=1200 in the file");
    CHECK(strstr(text, "\nhd=Workbench 3.1.hdf\nhdwrite=off\n") != NULL, "hd= and hdwrite=off in the file");
    CHECK(strstr(text, "\nfast=4096\n") != NULL, "fast=4096 in the file");
    CHECK(strstr(text, "\ndf1=\nfdwrite=on\nhd=") != NULL, "fdwrite=on in the file");
    CHECK(strstr(text, "\nfast=4096\nport1=joystick\n") != NULL, "port1=joystick in the file");
    CHECK(strstr(text, "\ncolours=direct\n") != NULL, "colours=direct in the file");
    CHECK(memcmp(&s, &t, sizeof(s)) == 0, "the same after a round");
    // auto: written as "auto", read back
    s.draw = DRAW_AUTO;
    n      = settings_format(&s, text, sizeof(text));
    CHECK(strstr(text, "\ndrawrate=auto\n") != NULL, "drawrate=auto in the file");
    CHECK(strstr(text, "\ndraw=") == NULL, "no old draw= in the file");
    settings_defaults(&t);
    t.draw = 2;
    CHECK(settings_parse(&t, text) == 16 && t.draw == DRAW_AUTO, "drawrate=auto read back");
    s.draw = 1;
    n      = settings_format(&s, text, sizeof(text));
    settings_defaults(&t);
    CHECK(settings_parse(&t, text) == 16 && t.draw == 1, "drawrate=1 read back: every frame");
    s.draw = 4;
    // model=: 500, 1200 or 32 only; a file without it (before 0.6.0) is an A500's
    settings_defaults(&t);
    CHECK(settings_parse(&t, "model=1200\n") == 1 && t.model == 1200, "model=1200 read");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "model=600\nchip=1024\n") == 1 && t.model == 500, "model=600 refused");
    CHECK(settings_parse(&t, "model=1991\ncd=cdtv-demo.cue\n") == 2 && t.model == 1991, "model=1991 (the CDTV) read");
    // A file of 0.2.0 (draw=1, 2 or 4). That app wrote draw=1 at every
    // start, also when nobody chose it: draw=1 gives auto
    settings_defaults(&t);
    CHECK(settings_parse(&t, "draw=1\n") == 1 && t.draw == DRAW_AUTO, "an old file's draw=1: auto");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "draw=2\n") == 1 && t.draw == 2, "an old file's draw=2");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "draw=4\n") == 1 && t.draw == 4, "an old file's draw=4");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "# Amiga 500: the last choices (the app writes this file)\nkick=kick.rom\ndf0=\ndf1=\n"
                             "chip=512\nslow=512\nview=pal\ndraw=1\nvolume=100\n") == 8 &&
              t.draw == DRAW_AUTO && t.fast_kb == 0 && t.crt,
          "a whole file of 0.2.0 with draw=1: auto, no fast RAM, monitor colours");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "colours=direct\n") == 1 && !t.crt, "colours=direct");
    t.crt = false;
    CHECK(settings_parse(&t, "colours=monitor\n") == 1 && t.crt, "colours=monitor");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "colours=\ncolours=Monitor\ncolours=1\ncolours=crt\n") == 0 && t.crt,
          "colours= empty, Monitor, 1, crt: not used");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "fast=2048\n") == 1 && t.fast_kb == 2048, "fast=2048");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "fast=3000\nfast=-1\nfast=16384\nfast=\nfast=2M\n") == 0 && t.fast_kb == 0,
          "fast=3000, -1, 16384, empty, 2M: not used");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "kick=kick.rom\nvolume=50\n") == 2 && t.draw == DRAW_AUTO,
          "a file without draw: auto");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "drawrate=0\ndrawrate=Auto\ndrawrate=\ndraw=auto\ndraw=0\n") == 0 && t.draw == DRAW_AUTO,
          "drawrate=0, Auto, empty, draw=auto, draw=0: not used");

    // Bad values are left out; the rest is read
    settings_defaults(&t);
    int used = settings_parse(&t, "kick=../../etc/kick.rom\r\ndf0=a.adf\r\nchip=768\nslow=256\ndraw=3\nvolume=101\n"
                                  "view=\nnoise\n# comment=1\nunknown=2\ndf1=b.adf");
    CHECK(used == 2, "two good lines of nine");
    CHECK(t.kick[0] == '\0', "a name with a folder is not used");
    CHECK(strcmp(t.df0, "a.adf") == 0 && strcmp(t.df1, "b.adf") == 0, "CR LF and no newline at the end");
    CHECK(t.chip_kb == 512 && t.slow_kb == 512 && t.draw == DRAW_AUTO && t.volume == 100 && strcmp(t.view, "pal") == 0,
          "bad numbers keep the defaults");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "df0=\n") == 1 && t.df0[0] == '\0', "df0= is an empty drive");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "hdwrite=yes\nhdwrite=\nhd=../x.hdf\n") == 0 && t.hd_write && t.hd[0] == '\0',
          "hdwrite=yes, empty, hd with a folder: not used");
    CHECK(settings_parse(&t, "hdwrite=off\nhd=\n") == 2 && !t.hd_write && t.hd[0] == '\0', "hdwrite=off, hd= none");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "fdwrite=yes\nfdwrite=\n") == 0 && !t.fd_write, "fdwrite=yes, empty: not used");
    CHECK(settings_parse(&t, "fdwrite=on\n") == 1 && t.fd_write, "fdwrite=on");
    CHECK(settings_parse(&t, "fdwrite=off\n") == 1 && !t.fd_write, "fdwrite=off");
    settings_defaults(&t);
    CHECK(settings_parse(&t, "port1=joy\nport1=\n") == 0 && !t.port1_joy, "port1=joy, empty: not used");
    CHECK(settings_parse(&t, "port1=joystick\n") == 1 && t.port1_joy, "port1=joystick");
    CHECK(settings_parse(&t, "port1=mouse\n") == 1 && !t.port1_joy, "port1=mouse");
    settings_defaults(&t);
    CHECK(t.cd[0] == '\0', "defaults: no CD");
    CHECK(settings_parse(&t, "model=32\ncd=Pinball Fantasies.cue\n") == 2 && t.model == 32 &&
              strcmp(t.cd, "Pinball Fantasies.cue") == 0,
          "model=32 (the CD32) and cd=");
    CHECK(settings_parse(&t, "model=33\ncd=../x.iso\n") == 0 && t.model == 32, "model=33, cd with a folder: not used");
    {
        char cdtext[1024];
        settings_format(&t, cdtext, sizeof(cdtext));
        CHECK(strstr(cdtext, "\ncd=Pinball Fantasies.cue\nmodel=32\n") != NULL, "cd= and model=32 in the file");
    }
    char longname[200];
    memset(longname, 'x', sizeof(longname));
    memcpy(longname, "kick=", 5);
    longname[sizeof(longname) - 1] = '\0';
    settings_defaults(&t);
    CHECK(settings_parse(&t, longname) == 0 && t.kick[0] == '\0', "a name too long is left out");
    CHECK(settings_parse(&t, "") == 0 && settings_parse(&t, NULL) == 0, "nothing");

    // Through a file
    if (argc > 1) {
        char path[512];
        snprintf(path, sizeof(path), "%s/amiga500.cfg", argv[1]);
        remove(path);
        settings_defaults(&t);
        CHECK(!settings_load(&t, path), "no file: false");
        CHECK(settings_save(&s, path), "saves");
        settings_defaults(&t);
        CHECK(settings_load(&t, path) && memcmp(&s, &t, sizeof(s)) == 0, "loads what was saved");
        FILE* f = fopen(path, "w");
        if (f != NULL) {
            fputs("\x01\x02 not a setting\n", f);
            fclose(f);
        }
        settings_defaults(&t);
        CHECK(!settings_load(&t, path), "a file with no setting in it: false");
        f = fopen(path, "w");
        if (f != NULL) {
            fclose(f);
        }
        CHECK(!settings_load(&t, path), "an empty file: false");
        remove(path);
    }

    printf("settingstest: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
