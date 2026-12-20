/*
 * wlpop.h - the pointer resting on a picture file shows it big beside the pointer: the Open / Save lists (wlpicker.h) and the file manager.
 *
 * Every paint, after the list, call wlpop_aim() with the picture file under the pointer ("" none). The big copy (fthumbs.h) is drawn over the
 * whole picture (wlwin.over), inside the card's window when a card is open, once the pointer has rested WLPOP_MS; the window's loop is woken
 * for it. A program that uses this links ficons.o, fthumbs.o and the picture readers (PICKER_OBJS in the Makefile).
 */
#ifndef MELLAGUI_WLPOP_H
#define MELLAGUI_WLPOP_H

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "fthumbs.h"
#include "theme.h"
#include "wlwin.h"

#define WLPOP_SIZE 360                  /* the big picture: its largest side ... */
#define WLPOP_MS 300                    /* ... and how long the pointer has to rest */

struct wlpop {
    char path[PATH_MAX];                /* the picture under the pointer ("" none), since when, and whether it shows big */
    int64_t since;
    time_t mtime;
    off_t size;
    bool popped;
    int px, py;                         /* the pointer, in the window */
};

/* A file name of a picture the programs can open (png jpg gif bmp webp svg ppm ... ico). */
static inline bool wlpop_picture(const char *name)
{
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".jpe", ".gif", ".bmp", ".webp", ".svg", ".ppm", ".pgm", ".pbm", ".pnm", ".tif", ".tiff", ".tga", ".ico" };
    const char *dot = strrchr(name, '.');
    for (size_t k = 0; dot && k < sizeof(ext) / sizeof(ext[0]); k++)
        if (!strcasecmp(dot, ext[k]))
            return true;
    return false;
}

static inline int64_t wlpop_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* What the window has to wait for: small pictures on their way, and the pointer resting on a picture. */
static inline int wlpop_tick(void *arg)
{
    struct wlpop *p = arg;
    if (fthumb_fresh())
        return 0;
    if (p->path[0] && !p->popped) {
        int64_t left = p->since + WLPOP_MS - wlpop_now();
        if (left <= 0)
            return 0;
        return fthumb_busy() && left > 40 ? 40 : (int)left;
    }
    return fthumb_busy() ? 40 : -1;
}

/* The big picture beside the pointer, over whatever the card and the program have painted. */
static inline void wlpop_paint(struct wlwin *w, void *arg)
{
    struct wlpop *p = arg;
    if (!p->path[0] || wlpop_now() - p->since < WLPOP_MS)
        return;
    p->popped = true;
    int x0 = 0, y0 = 0, wd = w->bw, ht = w->bh;                                 /* where there is room: the card's own window, else ours */
    if (w->cur_pane >= 0) {
        x0 = w->pane[w->cur_pane].x;
        y0 = w->pane[w->cur_pane].y;
        wd = w->pane[w->cur_pane].w;
        ht = w->pane[w->cur_pane].h;
    }
    int P = WLPOP_SIZE;
    P = P > wd - 16 ? wd - 16 : P;
    P = P > ht - 16 ? ht - 16 : P;
    if (P < 80)
        return;
    const uint32_t *big = fthumb_get(p->path, p->mtime, p->size, P);
    if (!big)
        return;                                                                 /* (not made yet: the next tick brings it) */
    int x = p->px + 24, y = p->py - P / 2;
    if (x + P > x0 + wd - 6)
        x = p->px - 24 - P;
    x = x < x0 + 6 ? x0 + 6 : x;
    y = y > y0 + ht - P - 6 ? y0 + ht - P - 6 : y;
    y = y < y0 + 6 ? y0 + 6 : y;
    wlwin_round_fill(w, x - 1, y - 1, P + 2, P + 2, 12, lm_theme.accent);
    wlwin_round_fill(w, x, y, P, P, 11, lm_theme.background);
    wlwin_blit_px_over(w, x, y, big, P, P, P);
}

/* `path` is the picture under the pointer at (px, py) of this paint, "" when there is none. */
static inline void wlpop_aim(struct wlwin *w, struct wlpop *p, const char *path, time_t mtime, off_t size, int px, int py)
{
    if (strcmp(path, p->path)) {
        snprintf(p->path, sizeof(p->path), "%s", path);
        p->since = wlpop_now();
        p->popped = false;
    }
    p->mtime = mtime;
    p->size = size;
    p->px = px;
    p->py = py;
    w->over.paint = wlpop_paint;
    w->over.tick = wlpop_tick;
    w->over.arg = p;
    w->over.inx = w->inx;
    w->over.iny = w->iny;
}

#endif
