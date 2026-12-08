// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// See stats.h. Every figure is for the period between the two snapshots.

#include "stats.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    double secs, fps, speed, core1, maxframe, pics, render, ppa, blit, flipwait, core0p, same, lores;
} figures_t;

static void figures(const stats_counters_t* a, const stats_counters_t* b, const stats_state_t* s, figures_t* f) {
    memset(f, 0, sizeof(*f));
    const double us = (double)(b->t_us - a->t_us);
    if (us <= 0) {
        return;
    }
    f->secs              = us / 1e6;
    const uint32_t frames = b->frames - a->frames;
    const uint32_t pics   = b->pics - a->pics;
    f->fps               = frames / f->secs;
    f->speed             = s->hz > 0 ? 100.0 * f->fps / s->hz : 0;
    f->core1             = 100.0 * (double)(b->emu_us - a->emu_us) / us;
    f->maxframe          = b->frame_max_us / 1000.0;
    f->pics              = pics / f->secs;
    if (pics > 0) {
        f->render   = (double)(b->render_us - a->render_us) / pics / 1000.0;
        f->ppa      = (double)(b->ppa_us - a->ppa_us) / pics / 1000.0;
        f->blit     = (double)(b->blit_us - a->blit_us) / pics / 1000.0;
        f->flipwait = (double)(b->flipwait_us - a->flipwait_us) / pics / 1000.0;
        f->lores    = 100.0 * (b->pics_lores - a->pics_lores) / pics;
    }
    f->core0p = 100.0 * (double)((b->render_us - a->render_us) + (b->ppa_us - a->ppa_us) + (b->blit_us - a->blit_us)) / us;
    f->same   = (b->same - a->same) / f->secs;
}

// " stk_<name>=<bytes>" for a task that runs
static int stack_field(char* buf, size_t len, const char* name, int bytes) {
    if (bytes < 0 || len == 0) {
        return 0;
    }
    int n = snprintf(buf, len, " stk_%s=%d", name, bytes);
    return n < (int)len ? n : (int)len - 1;
}

int stats_line(char* buf, size_t len, const stats_counters_t* a, const stats_counters_t* b, const stats_state_t* s) {
    figures_t f;
    figures(a, b, s, &f);
    int n = snprintf(buf, len,
                     "t=%lld fps=%.1f speed=%.0f core1=%.0f maxframe=%.1f pics=%.1f render=%.1f ppa=%.1f blit=%.1f "
                     "flipwait=%.1f core0p=%.0f same=%.1f lores=%.0f draw=%s%d drawchg=%lu view=%s pace=%s "
                     "under=%lu short=%lu sndbuf=%lu int=%lu intbig=%lu intmin=%lu psram=%lu",
                     (long long)(b->t_us / 1000000), f.fps, f.speed, f.core1, f.maxframe, f.pics, f.render, f.ppa,
                     f.blit, f.flipwait, f.core0p, f.same, f.lores, s->draw_auto ? "a" : "", s->draw,
                     (unsigned long)(b->draw_changes - a->draw_changes), s->view,
                     s->timer_pacing ? "timer" : "sound", (unsigned long)(b->under - a->under),
                     (unsigned long)(b->snd_short - a->snd_short), (unsigned long)b->sndbuf_min,
                     (unsigned long)(s->int_free / 1024), (unsigned long)(s->int_big / 1024),
                     (unsigned long)(s->int_min / 1024), (unsigned long)(s->psram_free / 1024));
    if (n < 0 || n >= (int)len) {
        return n < 0 ? 0 : (int)len - 1;
    }
    n += stack_field(buf + n, len - n, "emu", s->stk_emu);
    n += stack_field(buf + n, len - n, "pres", s->stk_pres);
    n += stack_field(buf + n, len - n, "snd", s->stk_snd);
    n += stack_field(buf + n, len - n, "keys", s->stk_keys);
    n += stack_field(buf + n, len - n, "usb", s->stk_usb);
    n += stack_field(buf + n, len - n, "hid", s->stk_hid);
    n += stack_field(buf + n, len - n, "log", s->stk_log);
    n += stack_field(buf + n, len - n, "watch", s->stk_watch);
    int m = snprintf(buf + n, len - n, " pc=%06lx halt=%d df0=%lu picfail=%lu", (unsigned long)s->pc,
                     s->halted ? 1 : 0, (unsigned long)s->df0_reads, (unsigned long)(b->failed - a->failed));
    if (m > 0) {
        n += m < (int)(len - n) ? m : (int)(len - n) - 1;
    }
    return n;
}

// One screen row, cut to OVERLAY_COLS characters
__attribute__((format(printf, 2, 3))) static void row(char* dst, const char* format, ...) {
    char    line[128];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    strncpy(dst, line, OVERLAY_COLS);
    dst[OVERLAY_COLS] = '\0';
}

int stats_rows(char rows[OVERLAY_ROWS][OVERLAY_COLS + 1], const stats_counters_t* a, const stats_counters_t* b,
               const stats_state_t* s) {
    figures_t f;
    figures(a, b, s, &f);
        row(rows[0], "fps %.1f speed %.0f%% core1 %.0f%%", f.fps, f.speed, f.core1);
    row(rows[1], "maxframe %.1f ms under %lu pace %s", f.maxframe, (unsigned long)(b->under - a->under),
             s->timer_pacing ? "timer" : "sound");
    row(rows[2], "pics %.1f draw %s1/%d %s lores %.0f%%", f.pics, s->draw_auto ? "a" : "", s->draw, s->view,
        f.lores);
    row(rows[3], "ms rnd %.1f ppa %.1f blt %.1f wait %.1f", f.render, f.ppa, f.blit, f.flipwait);
    row(rows[4], "core0 %.0f%% same %.1f/s picfail %lu", f.core0p, f.same,
             (unsigned long)(b->failed - a->failed));
    row(rows[5], "snd short %lu buf %lu", (unsigned long)(b->snd_short - a->snd_short),
             (unsigned long)b->sndbuf_min);
    row(rows[6], "int %luK big %luK min %luK ps %luM", (unsigned long)(s->int_free / 1024),
             (unsigned long)(s->int_big / 1024), (unsigned long)(s->int_min / 1024),
             (unsigned long)(s->psram_free / (1024 * 1024)));
    row(rows[7], "pc %06lx halt %d df0 %lu", (unsigned long)s->pc, s->halted ? 1 : 0,
             (unsigned long)s->df0_reads);
    return OVERLAY_ROWS;
}
