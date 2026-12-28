// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Do the choices of a released version still load? hosttest/compattest.sh
// builds this file twice: with components/port/settings.c of the released
// version and with this tree's. The old program writes amiga500.cfg as the
// app does (settings_save()), this tree's program reads it.
//
//   compattest write <file> <n>   the n-th of COUNT sets of choices
//   compattest read <file>        what the app has after it read the file
//   compattest count

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drawrate.h"
#include "settings.h"

#define COUNT 240

// Every value that the app can write comes in some set
static void set(settings_t* s, int n) {
    static const char* const kicks[] = {"kick.rom", "kick13.rom", "Kickstart v3.1 r40.68 (1993)(Commodore)(A1200).rom"};
    static const char* const disks[] = {"", "desert-dream-a.adf", "Workbench 1.3 (disk 1).adf", "State of the Art.dms",
                                        "a disk, with a comma.adz"};
    static const char* const views[] = {"pal", "overscan", "wide", "lace", "plain"};
    static const int         models[] = {500, 1200, 32, 1991};
    static const int         chips[]  = {512, 1024, 2048};
    static const int         fasts[]  = {0, 1024, 2048, 4096, 8192};
    static const int         draws[]  = {DRAW_AUTO, 1, 2, 4};
    static const int         vols[]   = {0, 1, 37, 60, 100};
    settings_defaults(s);
    snprintf(s->kick, sizeof(s->kick), "%s", kicks[n % 3]);
    snprintf(s->df0, sizeof(s->df0), "%s", disks[n % 5]);
    snprintf(s->df1, sizeof(s->df1), "%s", disks[(n / 5) % 5]);
    s->fd_write = (n / 2) % 2;
    snprintf(s->hd, sizeof(s->hd), "%s", (n / 7) % 3 == 1 ? "Workbench 3.1.hdf" : (n / 7) % 3 == 2 ? "harddisk-64mb.hdf" : "");
    s->hd_write = (n / 3) % 2;
    snprintf(s->cd, sizeof(s->cd), "%s", (n / 11) % 2 ? "CD32 Demo Disc.cue" : "");
    s->model     = models[n % 4];
    s->chip_kb   = chips[(n / 4) % 3];
    s->slow_kb   = (n / 6) % 2 ? 512 : 0;
    s->fast_kb   = fasts[(n / 8) % 5];
    s->port1_joy = (n / 9) % 2;
    snprintf(s->view, sizeof(s->view), "%s", views[(n / 10) % 5]);
    s->crt    = (n / 13) % 2;
    s->draw   = draws[(n / 16) % 4];
    s->volume = vols[(n / 17) % 5];
}

int main(int argc, char** argv) {
    const char* const what = argc > 1 ? argv[1] : "";
    settings_t        s;
    if (strcmp(what, "count") == 0) {
        printf("%d\n", COUNT);
        return 0;
    }
    if (strcmp(what, "write") == 0 && argc == 4) {
        set(&s, atoi(argv[3]));
        return settings_save(&s, argv[2]) ? 0 : 1;
    }
    if (strcmp(what, "read") == 0 && argc == 3) {
        settings_defaults(&s);
        if (!settings_load(&s, argv[2])) {
            fprintf(stderr, "%s: no setting read\n", argv[2]);
            return 1;
        }
        printf("kick \"%s\" df0 \"%s\" df1 \"%s\" fdwrite %d hd \"%s\" hdwrite %d cd \"%s\" model %d chip %d slow %d fast %d "
               "port1 %d view \"%s\" colours %d draw %d volume %d\n",
               s.kick, s.df0, s.df1, s.fd_write, s.hd, s.hd_write, s.cd, s.model, s.chip_kb, s.slow_kb, s.fast_kb,
               s.port1_joy, s.view, s.crt, s.draw, s.volume);
        return 0;
    }
    fprintf(stderr, "see the head of hosttest/compattest.c\n");
    return 2;
}
