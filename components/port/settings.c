// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See settings.h.

#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drawrate.h"

void settings_defaults(settings_t* s) {
    memset(s, 0, sizeof(*s));
    s->model   = 500;
    s->chip_kb = 512;
    s->slow_kb = 512;
    strcpy(s->view, "pal");
    s->crt      = true;
    s->hd_write = true;
    s->draw     = DRAW_AUTO;
    s->volume = 100;
}

static bool number(const char* v, int lo, int hi, int* out) {
    char* end = NULL;
    long  n   = strtol(v, &end, 10);
    if (end == v || *end != '\0' || n < lo || n > hi) {
        return false;
    }
    *out = (int)n;
    return true;
}

static bool name(const char* v, char* out, size_t len) {
    // Names only: a folder or a name too long is not used
    if (strlen(v) >= len || strchr(v, '/') != NULL) {
        return false;
    }
    strcpy(out, v);
    return true;
}

static bool one(settings_t* s, const char* key, const char* v) {
    int n;
    if (strcmp(key, "kick") == 0) {
        return name(v, s->kick, sizeof(s->kick));
    }
    if (strcmp(key, "df0") == 0) {
        return name(v, s->df0, sizeof(s->df0));
    }
    if (strcmp(key, "df1") == 0) {
        return name(v, s->df1, sizeof(s->df1));
    }
    if (strcmp(key, "hd") == 0) {
        return name(v, s->hd, sizeof(s->hd));
    }
    if (strcmp(key, "cd") == 0) {
        return name(v, s->cd, sizeof(s->cd));
    }
    if (strcmp(key, "hdwrite") == 0 && (strcmp(v, "on") == 0 || strcmp(v, "off") == 0)) {
        s->hd_write = strcmp(v, "on") == 0;
        return true;
    }
    if (strcmp(key, "port1") == 0 && (strcmp(v, "mouse") == 0 || strcmp(v, "joystick") == 0)) {
        s->port1_joy = strcmp(v, "joystick") == 0;
        return true;
    }
    if (strcmp(key, "fdwrite") == 0 && (strcmp(v, "on") == 0 || strcmp(v, "off") == 0)) {
        s->fd_write = strcmp(v, "on") == 0;
        return true;
    }
    if (strcmp(key, "view") == 0) {
        return v[0] != '\0' && name(v, s->view, sizeof(s->view));
    }
    // (1991: the CDTV, port.h's PORT_MODEL_CDTV)
    if (strcmp(key, "model") == 0 && number(v, 32, 1991, &n) && (n == 500 || n == 1200 || n == 32 || n == 1991)) {
        s->model = n;
        return true;
    }
    if (strcmp(key, "chip") == 0 && number(v, 512, 2048, &n) && (n == 512 || n == 1024 || n == 2048)) {
        s->chip_kb = n;
        return true;
    }
    if (strcmp(key, "slow") == 0 && number(v, 0, 512, &n) && (n == 0 || n == 512)) {
        s->slow_kb = n;
        return true;
    }
    if (strcmp(key, "fast") == 0 && number(v, 0, 8192, &n) &&
        (n == 0 || n == 1024 || n == 2048 || n == 4096 || n == 8192)) {
        s->fast_kb = n;
        return true;
    }
    if (strcmp(key, "drawrate") == 0 && strcmp(v, "auto") == 0) {
        s->draw = DRAW_AUTO;
        return true;
    }
    if (strcmp(key, "drawrate") == 0 && number(v, 1, 4, &n) && n != 3) {
        s->draw = n;
        return true;
    }
    // The key of 0.2.0. That app wrote draw=1 at every start, also when
    // nobody chose it: only 2 and 4 were a choice. draw=1 gives auto.
    if (strcmp(key, "draw") == 0 && number(v, 1, 4, &n) && n != 3) {
        s->draw = n == 1 ? DRAW_AUTO : n;
        return true;
    }
    if (strcmp(key, "colours") == 0 && (strcmp(v, "monitor") == 0 || strcmp(v, "direct") == 0)) {
        s->crt = strcmp(v, "monitor") == 0;
        return true;
    }
    if (strcmp(key, "volume") == 0 && number(v, 0, 100, &n)) {
        s->volume = n;
        return true;
    }
    return false;
}

int settings_parse(settings_t* s, const char* text) {
    int used = 0;
    while (text != NULL && *text != '\0') {
        const char* end = strchr(text, '\n');
        size_t      n   = end ? (size_t)(end - text) : strlen(text);
        char        line[160];
        if (n < sizeof(line)) {
            memcpy(line, text, n);
            line[n] = '\0';
            if (n > 0 && line[n - 1] == '\r') {
                line[n - 1] = '\0';
            }
            char* eq = strchr(line, '=');
            if (line[0] != '#' && eq != NULL) {
                *eq = '\0';
                used += one(s, line, eq + 1) ? 1 : 0;
            }
        }
        text = end ? end + 1 : NULL;
    }
    return used;
}

int settings_format(const settings_t* s, char* buf, size_t len) {
    char draw[8];
    if (s->draw == DRAW_AUTO) {
        snprintf(draw, sizeof(draw), "auto");
    } else {
        snprintf(draw, sizeof(draw), "%d", s->draw);
    }
    return snprintf(buf, len,
                    "# Amiga: the last choices (the app writes this file)\n"
                    "kick=%s\ndf0=%s\ndf1=%s\nfdwrite=%s\nhd=%s\nhdwrite=%s\ncd=%s\nmodel=%d\nchip=%d\nslow=%d\nfast=%d\nport1=%s\nview=%s\ncolours=%s\n"
                    "drawrate=%s\nvolume=%d\n",
                    s->kick, s->df0, s->df1, s->fd_write ? "on" : "off", s->hd, s->hd_write ? "on" : "off", s->cd, s->model, s->chip_kb, s->slow_kb, s->fast_kb, s->port1_joy ? "joystick" : "mouse",
                    s->view, s->crt ? "monitor" : "direct", draw, s->volume);
}

bool settings_load(settings_t* s, const char* path) {
    FILE* f = fopen(path, "r");
    if (f == NULL) {
        return false;
    }
    char   text[1024];
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    text[n] = '\0';
    return settings_parse(s, text) > 0;
}

bool settings_save(const settings_t* s, const char* path) {
    char text[1024];
    int  n = settings_format(s, text, sizeof(text));
    if (n < 0 || (size_t)n >= sizeof(text)) {
        return false;
    }
    FILE* f = fopen(path, "w");
    if (f == NULL) {
        return false;
    }
    bool ok = fwrite(text, 1, (size_t)n, f) == (size_t)n;
    ok      = fclose(f) == 0 && ok;
    return ok;
}
