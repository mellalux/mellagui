/*
 * wlpicker.h - the folder list of MellaGUI's Open / Save as cards, the same in every program.
 *
 * A card has a text field with a path (`field`) and, under it, a list of the folder the path names: ".." first, folders, then files (a
 * program may say which files it wants), only what starts with the name typed after the last slash. The program owns the card (its frame,
 * the field, the buttons) and the one `struct wlpicker`; this header does the rest, so that a click, a key or a double click means the same
 * in the file manager's neighbours:
 *
 *   wlpicker_init(&p, want)             once (want(name) = false hides a file; NULL = every file)
 *   wlpicker_reset(&p)                  when the card opens or the path is replaced: the list is read again, nothing is chosen
 *   wlpicker_fit(window_h, other_h)     how many rows fit (0 = too low for a list; other_h = the card's height without the rows)
 *   wlpicker_paint(...)                 the list with its scroll bar
 *   wlpicker_key(...)                   Up / Down / PgUp / PgDn move the row, Enter on a chosen row takes it
 *   wlpicker_press / _motion / _wheel / _release     the pointer: a click puts the name in the field (a folder is entered), a double click
 *                                       on a file takes it, the scroll bar's thumb is dragged, the track pages
 *   wlpicker_typed(&p)                  the field was edited: the list follows what is typed
 *   wlpicker_dump(...)                  the `clist` / `crow` lines of the programs' test dumps
 *
 *   multi = true                        several files: the program calls wlpicker_mark_click for a click with Ctrl (toggles one) or Shift (a run) and
 *                                       wlpicker_multi_key for Shift+Up / Down and Ctrl+A; wlpicker_marked counts them, wlpicker_marked_path names the k-th
 *
 * The list has two views, changed with the button at its top right and remembered for every program (picker.conf): rows with a small icon, or a
 * grid of big icons; in the grid Left / Right move too (wlpicker_arrow). Pictures show their own small copy (fthumbs.h), and the pointer held over
 * one shows it big. A program that uses this links ficons.o, fthumbs.o and the picture readers (PICKER_OBJS in the Makefile).
 *
 * `base` is the folder a relative path (and the empty field) means. `~/` and absolute paths are understood (pathcomp.h).
 */
#ifndef MELLAGUI_WLPICKER_H
#define MELLAGUI_WLPICKER_H

#include <dirent.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "ficons.h"
#include "font.h"
#include "fthumbs.h"
#include "keymap.h"
#include "metrics.h"
#include "pathcomp.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wltext.h"
#include "wlwin.h"

#define WLPICKER_ROW_H 22
#define WLPICKER_MAX_ROWS 10
#define WLPICKER_TALL_ROWS 14
#define WLPICKER_CELL_W 100             /* the grid: a cell, the icon in it, the icon of a row */
#define WLPICKER_CELL_H 96
#define WLPICKER_ICON 68
#define WLPICKER_SMALL 20
#define WLPICKER_POP 360                /* the big picture under a resting pointer: its largest side ... */
#define WLPICKER_POP_MS 300             /* ... and how long the pointer has to rest */
#define WLPICKER_MAX_ENTRIES 4000

struct wlpicker_ent {
    char name[256];
    bool dir;
    bool mark;                          /* chosen together with others (multi) */
    time_t mtime;                       /* (with the size: which version of a picture the small copy is of) */
    off_t size;
};

struct wlpicker {
    struct wlpicker_ent *ent;
    int n, cap;
    int sel, top;                       /* the chosen row (-1 none) and the first row shown */
    int sb_drag;                        /* the scroll bar's thumb is held: the offset inside it, -1 = no */
    uint32_t click_ms;                  /* when the last row was clicked (double clicks) */
    char dir[PATH_MAX];                 /* the folder `ent` was read from ("" = read it again) */
    bool (*want)(const char *name);
    bool multi;                         /* several files may be marked: wlpicker_mark_click / wlpicker_extend; a plain click forgets the marks */
    bool grid;                          /* big icons instead of rows */
    int cols, vis;                      /* as painted: items in a line, lines that show (`top` is the first item of a line) */
    double px, py;                      /* the pointer, as painted */
    char pop[PATH_MAX];                 /* the picture under the pointer ("" none), since when, and whether it shows big */
    int64_t pop_since;
    time_t pop_mtime;
    off_t pop_size;
    bool popped;
};

enum { WLPICKER_NOTHING = 0, WLPICKER_MOVED = 1, WLPICKER_OPEN = 2 };     /* what a click or a key did: nothing / changed the field / a file was taken */

/* A file name of a picture the programs can open (png jpg gif bmp webp svg ppm ... ico): a `want` for the programs that pick pictures. */
static inline bool wlpicker_picture(const char *name)
{
    static const char *const ext[] = { ".png", ".jpg", ".jpeg", ".jpe", ".gif", ".bmp", ".webp", ".svg", ".ppm", ".pgm", ".pbm", ".pnm", ".tif", ".tiff", ".tga", ".ico" };
    const char *dot = strrchr(name, '.');
    for (size_t k = 0; dot && k < sizeof(ext) / sizeof(ext[0]); k++)
        if (!strcasecmp(dot, ext[k]))
            return true;
    return false;
}

/* The view is one setting for every program: "view=icons" in picker.conf. */
static inline bool wlpicker_conf(char *out, size_t n, bool make_dir)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    char dir[PATH_MAX];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%.*s/mellagui", PATH_MAX - 32, x);
    else if (h && *h)
        snprintf(dir, sizeof(dir), "%.*s/.config/mellagui", PATH_MAX - 32, h);
    else
        return false;
    if (make_dir)
        mkdir(dir, 0700);
    snprintf(out, n, "%.*s/picker.conf", PATH_MAX - 16, dir);
    return true;
}

static inline void wlpicker_view_load(struct wlpicker *p)
{
    char path[PATH_MAX], line[64];
    p->grid = false;
    FILE *f = wlpicker_conf(path, sizeof(path), false) ? fopen(path, "r") : NULL;
    while (f && fgets(line, sizeof(line), f))
        p->grid = !strncmp(line, "view=icons", 10) || (p->grid && strncmp(line, "view=", 5));
    if (f)
        fclose(f);
}

static inline void wlpicker_view_save(const struct wlpicker *p)
{
    char path[PATH_MAX];
    FILE *f = wlpicker_conf(path, sizeof(path), true) ? fopen(path, "w") : NULL;
    if (!f)
        return;
    fprintf(f, "view=%s\n", p->grid ? "icons" : "list");
    fclose(f);
}

static inline void wlpicker_init(struct wlpicker *p, bool (*want)(const char *name))
{
    memset(p, 0, sizeof(*p));
    p->sel = -1;
    p->sb_drag = -1;
    p->want = want;
    p->cols = 1;
}

static inline void wlpicker_reset(struct wlpicker *p)
{
    p->sel = -1;
    p->top = 0;
    p->sb_drag = -1;
    p->dir[0] = 0;
    p->pop[0] = 0;
    wlpicker_view_load(p);                                                      /* (another program may have changed it) */
}

static inline void wlpicker_free(struct wlpicker *p)
{
    free(p->ent);
    p->ent = NULL;
    p->n = p->cap = 0;
}

static inline void wlpicker_typed(struct wlpicker *p)
{
    p->sel = -1;
    p->top = 0;
}

static inline int wlpicker_fit(int window_h, int other_h)
{
    int r = (window_h - 16 - other_h) / WLPICKER_ROW_H, tall = (window_h - 140 - other_h) / WLPICKER_ROW_H;
    tall = tall > WLPICKER_TALL_ROWS ? WLPICKER_TALL_ROWS : tall;               /* (more only where there is room to spare) */
    r = r > WLPICKER_MAX_ROWS ? WLPICKER_MAX_ROWS : r;
    r = tall > r ? tall : r;
    return r >= 3 ? r : 0;
}

/* The folder part of the field ("~/a/" of "~/a/b.png") and the rest, which filters the list. */
static inline void wlpicker_split(const char *field, char *dirtext, size_t n, const char **filter)
{
    const char *sl = strrchr(field, '/');
    size_t len = sl ? (size_t)(sl - field) + 1 : 0;
    snprintf(dirtext, n, "%.*s", (int)(len < n - 1 ? len : n - 1), field);
    *filter = field + len;
}

static inline int wlpicker_cmp(const void *x, const void *y)
{
    const struct wlpicker_ent *a = x, *b = y;
    if (a->dir != b->dir)
        return a->dir ? -1 : 1;
    return strcasecmp(a->name, b->name);
}

/* Reads the folder `full` into the list (p->dir is set to it). */
static inline void wlpicker_read(struct wlpicker *p, const char *full)
{
    snprintf(p->dir, sizeof(p->dir), "%s", full);
    p->n = 0;
    DIR *d = opendir(full);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) && p->n < WLPICKER_MAX_ENTRIES) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strlen(e->d_name) >= sizeof(p->ent[0].name))
            continue;
        char path[PATH_MAX + 260];
        struct stat st;
        snprintf(path, sizeof(path), "%.*s/%s", (int)(strlen(full) < PATH_MAX - 1 ? strlen(full) : PATH_MAX - 1), full, e->d_name);
        bool have = stat(path, &st) == 0;
        bool dir = e->d_type == DT_DIR || (have && S_ISDIR(st.st_mode));
        if (!dir && p->want && !p->want(e->d_name))
            continue;
        if (p->n == p->cap) {
            int nc = p->cap ? p->cap * 2 : 128;
            struct wlpicker_ent *ne = realloc(p->ent, (size_t)nc * sizeof(p->ent[0]));
            if (!ne)
                break;
            p->ent = ne;
            p->cap = nc;
        }
        struct wlpicker_ent *c = &p->ent[p->n++];
        snprintf(c->name, sizeof(c->name), "%s", e->d_name);
        c->dir = dir;
        c->mark = false;
        c->mtime = have ? st.st_mtime : 0;
        c->size = have ? st.st_size : 0;
    }
    closedir(d);
    if (p->n > 1)
        qsort(p->ent, (size_t)p->n, sizeof(p->ent[0]), wlpicker_cmp);
}

static inline void wlpicker_load(struct wlpicker *p, const char *base, const char *dirtext)
{
    char full[PATH_MAX];
    lm_resolve_path(base, dirtext[0] ? dirtext : ".", full, sizeof(full));
    if (!strcmp(full, p->dir) && p->ent)
        return;
    wlpicker_read(p, full);
}

/* The folder on the list is read again now (F5, or the folder changed): the marked files stay marked by name, the scroll place stays; the chosen row
 * does not (the rows may have moved). */
static inline void wlpicker_refresh(struct wlpicker *p)
{
    if (!p->dir[0] || !p->ent) {
        p->dir[0] = 0;                                  /* (not read yet: the next list reads it) */
        return;
    }
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", p->dir);
    struct wlpicker_ent *old = p->ent;
    int on = p->n;
    p->ent = NULL;
    p->cap = 0;
    wlpicker_read(p, dir);
    for (int j = 0; j < on; j++) {
        if (!old[j].mark)
            continue;
        for (int i = 0; i < p->n; i++)
            if (p->ent[i].dir == old[j].dir && !strcmp(p->ent[i].name, old[j].name)) {
                p->ent[i].mark = true;
                break;
            }
    }
    free(old);
    p->sel = -1;
}

/* The rows that show: ".." first (not at the root, nor while a name is being typed), then what starts with the typed name. idx[k] = -1 is "..". */
static inline int wlpicker_list(struct wlpicker *p, const char *base, const char *field, int *idx, int max)
{
    char dirtext[PATH_MAX];
    const char *filter;
    wlpicker_split(field, dirtext, sizeof(dirtext), &filter);
    wlpicker_load(p, base, dirtext);
    int n = 0;
    size_t fl = strlen(filter);
    for (int i = 0; i < p->n && fl; i++)                                        /* a name typed out in full (a file just picked): the whole folder shows */
        if (!strcmp(p->ent[i].name, filter))
            fl = 0;
    if (strcmp(p->dir, "/") && n < max && fl == 0)
        idx[n++] = -1;
    for (int i = 0; i < p->n && n < max; i++) {
        if (p->ent[i].name[0] == '.' && filter[0] != '.')
            continue;
        if (fl && strncasecmp(p->ent[i].name, filter, fl))
            continue;
        idx[n++] = i;
    }
    return n;
}

/* The field with the entry's name in place of the part after the last slash; a folder gets its slash. idx -1 = "..". */
static inline void wlpicker_put(struct wlpicker *p, char *field, size_t fsz, int idx)
{
    char dirtext[PATH_MAX], next[PATH_MAX + 260];
    const char *filter;
    wlpicker_split(field, dirtext, sizeof(dirtext), &filter);
    if (idx < 0) {                                                              /* ".." */
        size_t n = strlen(dirtext);
        if (n == 0)
            snprintf(next, sizeof(next), "../");
        else {
            const char *last = n >= 2 ? (const char *)memrchr(dirtext, '/', n - 1) : NULL;
            const char *comp = last ? last + 1 : dirtext;
            if (!strncmp(comp, "../", 3) || !strcmp(dirtext, "/") || !strcmp(dirtext, "~/"))
                snprintf(next, sizeof(next), "%s../", dirtext);
            else
                snprintf(next, sizeof(next), "%.*s", (int)(last ? last - dirtext + 1 : 0), dirtext);
        }
    } else {
        snprintf(next, sizeof(next), "%s%s%s", dirtext, p->ent[idx].name, p->ent[idx].dir ? "/" : "");
    }
    snprintf(field, fsz, "%.*s", (int)fsz - 1, next);
    wltext_end(field);
    p->sel = -1;
    p->top = 0;
}

static inline int wlpicker_choose(struct wlpicker *p, const char *base, char *field, size_t fsz, int row)
{
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    if (row < 0 || row >= n)
        return WLPICKER_NOTHING;
    int e = idx[row];
    bool file = e >= 0 && !p->ent[e].dir;
    wlpicker_put(p, field, fsz, e);
    return file ? WLPICKER_OPEN : WLPICKER_MOVED;
}

/* The keys that move the chosen row: Up / Down, and in the grid Left / Right once a row is chosen (before that they are the text field's). */
static inline bool wlpicker_arrow(const struct wlpicker *p, uint32_t ks)
{
    return ks == LM_KS_Up || ks == LM_KS_Down || (p->grid && p->sel >= 0 && (ks == LM_KS_Left || ks == LM_KS_Right));
}

/* How many items a moving key goes (0: it is no such key). */
static inline int wlpicker_step(const struct wlpicker *p, uint32_t ks)
{
    int page = p->grid ? p->cols * p->vis : 8;
    if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
        return ks == LM_KS_Page_Up ? -page : page;
    if (!wlpicker_arrow(p, ks))
        return 0;
    return ks == LM_KS_Up ? -p->cols : ks == LM_KS_Down ? p->cols : ks == LM_KS_Left ? -1 : 1;
}

/* The chosen row is brought into sight. */
static inline void wlpicker_see(struct wlpicker *p, int rows)
{
    int cols = p->cols > 0 ? p->cols : 1, vis = p->grid && p->vis > 0 ? p->vis : rows;
    int line = p->sel / cols, top = p->top / cols;
    if (line < top)
        top = line;
    if (line >= top + vis)
        top = line - vis + 1;
    p->top = (top > 0 ? top : 0) * cols;
}

/* Up / Down / PgUp / PgDn move the chosen row, Enter on a chosen row takes it (WLPICKER_OPEN: a file is in the field, the program accepts it). */
static inline int wlpicker_key(struct wlpicker *p, const char *base, char *field, size_t fsz, int rows, uint32_t ks)
{
    if (rows <= 0)
        return WLPICKER_NOTHING;
    if (ks == LM_KS_F1 + 4) {                                                   /* F5: the folder is read again */
        wlpicker_refresh(p);
        return WLPICKER_MOVED;
    }
    int delta = wlpicker_step(p, ks);
    if (delta) {
        int idx[WLPICKER_MAX_ENTRIES + 1];
        int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
        if (n == 0)
            return WLPICKER_MOVED;
        p->sel = p->sel < 0 ? (delta > 0 ? 0 : n - 1) : p->sel + delta;
        p->sel = p->sel < 0 ? 0 : p->sel > n - 1 ? n - 1 : p->sel;
        wlpicker_see(p, rows);
        return WLPICKER_MOVED;
    }
    if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && p->multi)
        for (int i = 0; i < p->n; i++)
            if (p->ent[i].mark)
                return WLPICKER_OPEN;                                           /* (the marked files are what is taken, wherever the row is) */
    if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && p->sel >= 0)
        return wlpicker_choose(p, base, field, fsz, p->sel);
    return WLPICKER_NOTHING;
}

/* ---- where things are ---- */

/* The layout of a list `wd` wide and `rows` rows high, in the view that is chosen. */
static inline void wlpicker_geom(struct wlpicker *p, int wd, int rows)
{
    int cols = p->grid ? (wd - lm_metrics.scrollbar_width - 8) / WLPICKER_CELL_W : 1;
    p->cols = cols > 0 ? cols : 1;
    p->vis = p->grid ? rows * WLPICKER_ROW_H / WLPICKER_CELL_H : rows;
    if (p->vis < 1)
        p->vis = 1;
}

/* `top` kept at the start of a line and within the n items. */
static inline void wlpicker_clamp(struct wlpicker *p, int n)
{
    int lines = (n + p->cols - 1) / p->cols, top = p->top / p->cols;
    top = top > lines - p->vis ? lines - p->vis : top;
    p->top = (top > 0 ? top : 0) * p->cols;
}

/* The item at (px, py) of the list, -1: none. */
static inline int wlpicker_at(const struct wlpicker *p, int x, int y, int wd, int n, double px, double py)
{
    int k;
    if (p->grid) {
        int cw = (wd - lm_metrics.scrollbar_width - 8) / p->cols, col = ((int)px - x - 4) / (cw > 0 ? cw : 1);
        int line = ((int)py - y - 4) / WLPICKER_CELL_H;
        if (col >= p->cols || line >= p->vis)
            return -1;
        k = p->top + line * p->cols + col;
    } else {
        k = p->top + ((int)py - y - 4) / WLPICKER_ROW_H;
    }
    return k >= 0 && k < n ? k : -1;
}

/* The scroll bar's thumb; false when everything shows. */
static inline bool wlpicker_thumb(const struct wlpicker *p, int y, int rows, int n, int *ty, int *th)
{
    int lines = (n + p->cols - 1) / p->cols, h = rows * WLPICKER_ROW_H;
    if (lines <= p->vis)
        return false;
    *th = h * p->vis / lines;
    *th = *th < 20 ? 20 : *th;
    *ty = y + 4 + (h - *th) * (p->top / p->cols) / (lines - p->vis);
    return true;
}

/* The button that changes the view, over the list's top right corner. */
static inline void wlpicker_view_button(int x, int y, int wd, int *bx, int *by, int *bw, int *bh)
{
    *bw = 22;
    *bh = 18;
    *bx = x + wd - lm_metrics.scrollbar_width - *bw - 4;
    *by = y + 6;
}

static inline bool wlpicker_inside(int x, int y, int wd, int rows, double px, double py)
{
    return px >= x && px < x + wd && py >= y + 4 && py < y + 4 + rows * WLPICKER_ROW_H;
}

/* ---- several files at once (multi) ---- */

static inline int wlpicker_marked(const struct wlpicker *p)
{
    int n = 0;
    for (int i = 0; i < p->n; i++)
        n += p->ent[i].mark;
    return n;
}

/* The whole path of the k-th marked file (in the list's order); false when there are not that many. */
static inline bool wlpicker_marked_path(const struct wlpicker *p, int k, char *out, size_t n)
{
    for (int i = 0; i < p->n; i++)
        if (p->ent[i].mark && !k--) {
            size_t len = strlen(p->dir);
            while (len && p->dir[len - 1] == '/')                       /* (the root, and a folder typed with its slash) */
                len--;
            snprintf(out, n, "%.*s/%s", (int)(len < n ? len : n), p->dir, p->ent[i].name);
            return true;
        }
    return false;
}

/* Marks the file of the list row `row` (a folder and ".." are never marked); `on` = 0 off, 1 on, 2 the other way. */
static inline void wlpicker_mark_row(struct wlpicker *p, const int *idx, int n, int row, int on)
{
    if (row < 0 || row >= n || idx[row] < 0 || p->ent[idx[row]].dir)
        return;
    p->ent[idx[row]].mark = on == 2 ? !p->ent[idx[row]].mark : on != 0;
}

/* A click with Ctrl (`range` false: the file is added or taken away) or Shift (`range` true: everything from the chosen row to here). The field stays. */
static inline int wlpicker_mark_click(struct wlpicker *p, const char *base, const char *field, int x, int y, int wd, int rows, double px, double py, bool range)
{
    if (rows <= 0 || !wlpicker_inside(x, y, wd, rows, px, py) || px >= x + wd - lm_metrics.scrollbar_width - 4)
        return WLPICKER_NOTHING;
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    wlpicker_geom(p, wd, rows);
    int row = wlpicker_at(p, x, y, wd, n, px, py);
    if (row < 0 || idx[row] < 0 || p->ent[idx[row]].dir)
        return WLPICKER_NOTHING;
    if (!wlpicker_marked(p))
        wlpicker_mark_row(p, idx, n, p->sel, 1);                                /* (the one that was chosen with a plain click comes along) */
    if (range && p->sel >= 0)
        for (int k = p->sel < row ? p->sel : row; k <= (p->sel < row ? row : p->sel); k++)
            wlpicker_mark_row(p, idx, n, k, 1);
    else
        wlpicker_mark_row(p, idx, n, row, 2);
    p->sel = row;
    p->click_ms = 0;
    return WLPICKER_MOVED;
}

/* Shift+Up / Down: the chosen row moves and the files it passes are marked. */
static inline int wlpicker_extend(struct wlpicker *p, const char *base, const char *field, int rows, uint32_t ks)
{
    if (rows <= 0 || !wlpicker_arrow(p, ks))
        return WLPICKER_NOTHING;
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    if (n == 0)
        return WLPICKER_MOVED;
    wlpicker_mark_row(p, idx, n, p->sel, 1);
    int from = p->sel < 0 ? 0 : p->sel, to = p->sel < 0 ? 0 : p->sel + wlpicker_step(p, ks);
    to = to < 0 ? 0 : to > n - 1 ? n - 1 : to;
    for (int k = from < to ? from : to; k <= (from < to ? to : from); k++)     /* (a line of the grid is passed whole) */
        wlpicker_mark_row(p, idx, n, k, 1);
    p->sel = to;
    wlpicker_see(p, rows);
    return WLPICKER_MOVED;
}

/* The keys of a list with several files: Shift+Up / Down (wlpicker_extend) and Ctrl+A, which marks every file that shows. When they are all
 * marked already, or the list has not been gone into (no row chosen, nothing marked), Ctrl+A is not the list's (NOTHING): the field gets it and
 * selects its text. */
static inline int wlpicker_multi_key(struct wlpicker *p, const char *base, const char *field, int rows, uint32_t ks, uint32_t mods)
{
    if (!p->multi || rows <= 0)
        return WLPICKER_NOTHING;
    if (mods & LM_MOD_CTRL) {
        if ((ks != 'a' && ks != 'A') || (p->sel < 0 && !wlpicker_marked(p)))
            return WLPICKER_NOTHING;
        int idx[WLPICKER_MAX_ENTRIES + 1];
        int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES), added = 0;
        for (int k = 0; k < n; k++)
            if (idx[k] >= 0 && !p->ent[idx[k]].dir && !p->ent[idx[k]].mark) {
                p->ent[idx[k]].mark = true;
                added++;
            }
        return added ? WLPICKER_MOVED : WLPICKER_NOTHING;
    }
    return mods & LM_MOD_SHIFT ? wlpicker_extend(p, base, field, rows, ks) : WLPICKER_NOTHING;
}

/* ---- painting ---- */

/* The icon of an entry, P x P: a folder, or a page with a band in the colour of its kind (made once and kept). */
static inline const uint32_t *wlpicker_icon(const char *name, bool dir, int P)
{
    static const struct { const char *ext; enum fic kind; } kinds[] = {
        { "mp4", FIC_VIDEO }, { "mkv", FIC_VIDEO }, { "avi", FIC_VIDEO }, { "mov", FIC_VIDEO }, { "webm", FIC_VIDEO },
        { "mp3", FIC_AUDIO }, { "flac", FIC_AUDIO }, { "ogg", FIC_AUDIO }, { "wav", FIC_AUDIO }, { "m4a", FIC_AUDIO }, { "mid", FIC_AUDIO }, { "midi", FIC_AUDIO },
        { "zip", FIC_ARCHIVE }, { "tar", FIC_ARCHIVE }, { "gz", FIC_ARCHIVE }, { "tgz", FIC_ARCHIVE }, { "xz", FIC_ARCHIVE }, { "bz2", FIC_ARCHIVE },
        { "7z", FIC_ARCHIVE }, { "rar", FIC_ARCHIVE }, { "deb", FIC_ARCHIVE }, { "rpm", FIC_ARCHIVE }, { "zst", FIC_ARCHIVE }, { "pdf", FIC_PDF },
        { "c", FIC_CODE }, { "h", FIC_CODE }, { "py", FIC_CODE }, { "sh", FIC_CODE }, { "js", FIC_CODE }, { "json", FIC_CODE }, { "xml", FIC_CODE },
        { "html", FIC_CODE }, { "css", FIC_CODE }, { "txt", FIC_TEXT }, { "md", FIC_TEXT }, { "conf", FIC_TEXT }, { "log", FIC_TEXT }, { "csv", FIC_TEXT },
    };
    static uint32_t *made[2][FIC_OTHER + 2];
    int which = 0, big = P > WLPICKER_SMALL;
    if (!dir) {
        const char *dot = strrchr(name, '.');
        enum fic k = wlpicker_picture(name) ? FIC_IMAGE : FIC_OTHER;
        for (size_t i = 0; dot && k == FIC_OTHER && i < sizeof(kinds) / sizeof(kinds[0]); i++)
            if (!strcasecmp(dot + 1, kinds[i].ext))
                k = kinds[i].kind;
        which = 1 + (int)k;
    }
    if (!made[big][which] && (made[big][which] = calloc((size_t)P * (size_t)P, 4))) {
        if (dir)
            ficon_folder(made[big][which], P, 0);
        else
            ficon_page(made[big][which], P, ficon_colour((enum fic)(which - 1)), false);
    }
    return made[big][which];
}

/* The picture of an entry: a picture file's own small copy once it is made, else the icon. */
static inline const uint32_t *wlpicker_face(struct wlpicker *p, int e, int P)
{
    const struct wlpicker_ent *c = e >= 0 ? &p->ent[e] : NULL;
    if (c && !c->dir && wlpicker_picture(c->name)) {
        char path[PATH_MAX + 260];
        snprintf(path, sizeof(path), "%.*s/%s", PATH_MAX - 1, p->dir, c->name);
        const uint32_t *t = fthumb_get(path, c->mtime, c->size, P);
        if (t)
            return t;
    }
    return wlpicker_icon(c ? c->name : "..", !c || c->dir, P);
}

static inline int64_t wlpicker_now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* What the window has to wait for: small pictures on their way, and the pointer resting on a picture. */
static inline int wlpicker_tick(void *arg)
{
    struct wlpicker *p = arg;
    if (fthumb_fresh())
        return 0;
    if (p->pop[0] && !p->popped) {
        int64_t left = p->pop_since + WLPICKER_POP_MS - wlpicker_now();
        if (left <= 0)
            return 0;
        return fthumb_busy() && left > 40 ? 40 : (int)left;
    }
    return fthumb_busy() ? 40 : -1;
}

/* The big picture beside the pointer, over whatever the card and the program have painted. */
static inline void wlpicker_pop(struct wlwin *w, void *arg)
{
    struct wlpicker *p = arg;
    if (!p->pop[0] || wlpicker_now() - p->pop_since < WLPICKER_POP_MS)
        return;
    p->popped = true;
    int x0 = 0, y0 = 0, wd = w->bw, ht = w->bh;                                 /* where there is room: the card's own window, else ours */
    if (w->cur_pane >= 0) {
        x0 = w->pane[w->cur_pane].x;
        y0 = w->pane[w->cur_pane].y;
        wd = w->pane[w->cur_pane].w;
        ht = w->pane[w->cur_pane].h;
    }
    int P = WLPICKER_POP;
    P = P > wd - 16 ? wd - 16 : P;
    P = P > ht - 16 ? ht - 16 : P;
    if (P < 80)
        return;
    const uint32_t *big = fthumb_get(p->pop, p->pop_mtime, p->pop_size, P);
    if (!big)
        return;                                                                 /* (not made yet: the next tick brings it) */
    int x = (int)p->px + 24, y = (int)p->py - P / 2;
    if (x + P > x0 + wd - 6)
        x = (int)p->px - 24 - P;
    x = x < x0 + 6 ? x0 + 6 : x;
    y = y > y0 + ht - P - 6 ? y0 + ht - P - 6 : y;
    y = y < y0 + 6 ? y0 + 6 : y;
    wlwin_round_fill(w, x - 1, y - 1, P + 2, P + 2, 12, lm_theme.accent);
    wlwin_round_fill(w, x, y, P, P, 11, lm_theme.background);
    wlwin_blit_px_over(w, x, y, big, P, P, P);
}

static inline void wlpicker_paint(struct wlwin *w, struct wlpicker *p, const char *base, const char *field, int x, int y, int wd, int rows,
                                  double px, double py, bool has_pointer)
{
    int idx[WLPICKER_MAX_ENTRIES + 1];
    if (wlwin_watch_hit(w))                                                     /* something was made, moved or removed in the folder shown */
        wlpicker_refresh(p);
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    wlwin_watch_frame(w, p->dir);                                               /* (watched while this list is painted) */
    wlpicker_geom(p, wd, rows);
    wlpicker_clamp(p, n);
    has_pointer = has_pointer && w->pointer_in;
    int ty = 0, th = 0, sbw = lm_metrics.scrollbar_width;
    bool bar = wlpicker_thumb(p, y, rows, n, &ty, &th);
    wlwin_round_fill(w, x, y, wd, rows * WLPICKER_ROW_H + 8, 10, lm_theme.background);
    if (n == 0)
        wlwin_text(w, x + 12, y + 8, "Nothing here starts like that", 1, lm_theme.text_dim, wd - 24);
    const char *tail = strrchr(field, '/');
    int over_at = has_pointer && wlpicker_inside(x, y, wd, rows, px, py) && px < x + wd - sbw - 2 ? wlpicker_at(p, x, y, wd, n, px, py) : -1;
    int cw = (wd - sbw - 8) / p->cols, marked = p->multi ? wlpicker_marked(p) : 0;
    fthumb_frame();
    for (int k = p->top; k < n && k < p->top + p->vis * p->cols; k++) {
        int e = idx[k], at = k - p->top;
        bool dir = e < 0 || p->ent[e].dir;
        bool named = e >= 0 && !marked && !strcmp(p->ent[e].name, tail ? tail + 1 : field);   /* the file in the field (the marks say it, if any) */
        bool mark = e >= 0 && p->ent[e].mark, on = k == p->sel || named, over = k == over_at;
        int rx = p->grid ? x + 4 + at % p->cols * cw : x + 4, ry = y + 4 + (p->grid ? at / p->cols * WLPICKER_CELL_H : at * WLPICKER_ROW_H);
        int rw = p->grid ? cw - 2 : wd - 8 - (bar ? sbw : 0), rh = p->grid ? WLPICKER_CELL_H - 2 : WLPICKER_ROW_H;
        if (mark)
            wlwin_round_fill(w, rx, ry + 1, rw, rh - 2, 10, lm_theme.btn_blue);
        else if (on || over)
            wlwin_round_fill(w, rx, ry, rw, rh, 11, on ? lm_theme.button_hover : lm_theme.panel_line);
        const char *name = e < 0 ? ".." : p->ent[e].name;
        uint32_t ink = mark ? lm_theme.on_colour : dir ? lm_theme.accent : lm_theme.text_soft;
        int P = p->grid ? WLPICKER_ICON : WLPICKER_SMALL;
        const uint32_t *face = wlpicker_face(p, e, P);
        if (p->grid) {
            if (face)
                wlwin_blit_px_over(w, rx + (rw - P) / 2, ry + 4, face, P, P, P);
            int tw = lm_font_text_width(name);
            wlwin_text(w, rx + (tw < rw - 8 ? (rw - tw) / 2 : 4), ry + P + 8, name, 1, ink, rw - 8);
        } else {
            if (face)
                wlwin_blit_px_over(w, x + 12, ry + (WLPICKER_ROW_H - P) / 2, face, P, P, P);
            wlwin_text(w, x + 38, ry + (WLPICKER_ROW_H - LM_FONT_H) / 2, name, 1, ink, wd - 60);
        }
    }
    if (bar)                                                                    /* a thin scroll bar */
        wlwin_round_fill(w, x + wd - sbw - 2, ty, sbw - 4, th, (sbw - 4) / 2, lm_theme.control);
    int bx, by, bw, bh;                                                         /* the view's button: it shows the other view */
    wlpicker_view_button(x, y, wd, &bx, &by, &bw, &bh);
    bool on_button = has_pointer && px >= bx && px < bx + bw && py >= by && py < by + bh;
    wlwin_round_fill(w, bx, by, bw, bh, 6, on_button ? lm_theme.button_hover : lm_theme.control);
    for (int i = 0; i < (p->grid ? 3 : 4); i++) {
        if (p->grid)
            wlwin_fill(w, bx + 5, by + 4 + i * 4, 12, 2, lm_theme.text_soft);
        else
            wlwin_fill(w, bx + 5 + i % 2 * 7, by + 3 + i / 2 * 7, 5, 5, lm_theme.text_soft);
    }

    /* the pointer resting on a picture shows it big */
    char path[PATH_MAX] = "";
    int e = over_at >= 0 && !on_button ? idx[over_at] : -1;
    if (e >= 0 && !p->ent[e].dir && p->sb_drag < 0 && wlpicker_picture(p->ent[e].name))
        snprintf(path, sizeof(path), "%.*s/%.255s", PATH_MAX - 258, p->dir, p->ent[e].name);
    if (strcmp(path, p->pop)) {
        snprintf(p->pop, sizeof(p->pop), "%s", path);
        p->pop_since = wlpicker_now();
        p->popped = false;
    }
    if (path[0]) {
        p->pop_mtime = p->ent[e].mtime;
        p->pop_size = p->ent[e].size;
    }
    p->px = px;
    p->py = py;
    w->over.paint = wlpicker_pop;
    w->over.tick = wlpicker_tick;
    w->over.arg = p;
    w->over.inx = w->inx;
    w->over.iny = w->iny;
}

/* ---- the pointer ---- */

/* A left button press at (px, py); `time_ms` and `dbl_ms` decide a double click. */
static inline int wlpicker_press(struct wlpicker *p, const char *base, char *field, size_t fsz, int x, int y, int wd, int rows, double px, double py,
                                 uint32_t time_ms, uint32_t dbl_ms)
{
    if (rows <= 0 || !wlpicker_inside(x, y, wd, rows, px, py))
        return WLPICKER_NOTHING;
    int bx, by, bw, bh;
    wlpicker_view_button(x, y, wd, &bx, &by, &bw, &bh);
    if (px >= bx && px < bx + bw && py >= by && py < by + bh) {                 /* the other view; the choice is kept */
        p->grid = !p->grid;
        wlpicker_geom(p, wd, rows);
        p->top = 0;
        if (p->sel >= 0)
            wlpicker_see(p, rows);
        wlpicker_view_save(p);
        return WLPICKER_MOVED;
    }
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    wlpicker_geom(p, wd, rows);
    int ty, th, row = wlpicker_at(p, x, y, wd, n, px, py);
    if (wlpicker_thumb(p, y, rows, n, &ty, &th) && px >= x + wd - lm_metrics.scrollbar_width - 4) {   /* the scroll bar: the thumb is dragged, the track pages */
        if (py >= ty && py < ty + th)
            p->sb_drag = (int)py - ty;
        else {
            p->top += (py < ty ? -p->vis : p->vis) * p->cols;
            wlpicker_clamp(p, n);
        }
        return WLPICKER_MOVED;
    }
    if (row < 0)
        return WLPICKER_NOTHING;
    for (int i = 0; i < p->n; i++)                                              /* a plain click starts over */
        p->ent[i].mark = false;
    bool dbl = time_ms - p->click_ms < dbl_ms;
    p->click_ms = time_ms;
    bool file = idx[row] >= 0 && !p->ent[idx[row]].dir, was = p->sel == row;
    wlpicker_put(p, field, fsz, idx[row]);
    if (file) {
        p->sel = row;                                                           /* (the list stays: the field has the whole name now) */
        if (dbl && was)
            return WLPICKER_OPEN;
    }
    return WLPICKER_MOVED;
}

/* The pointer moved: a held thumb follows it. True when something changed. */
static inline bool wlpicker_motion(struct wlpicker *p, const char *base, const char *field, int y, int rows, double py)
{
    if (p->sb_drag < 0 || rows <= 0)
        return p->pop[0] != 0;
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES), ty, th;
    if (wlpicker_thumb(p, y, rows, n, &ty, &th)) {
        int span = rows * WLPICKER_ROW_H - th, lines = (n + p->cols - 1) / p->cols;
        int top = (int)((py - y - 4 - p->sb_drag) * (lines - p->vis) / (span > 1 ? span : 1));
        p->top = (top > 0 ? top : 0) * p->cols;
        wlpicker_clamp(p, n);
    }
    return true;
}

static inline void wlpicker_wheel(struct wlpicker *p, int dir)
{
    p->top += (dir > 0 ? 1 : -1) * (p->grid ? p->cols : 3);
    if (p->top < 0)
        p->top = 0;
}

static inline void wlpicker_release(struct wlpicker *p)
{
    p->sb_drag = -1;
}

/* The `clist` and `crow` lines of a test dump; `xoff` is added to x (a program with a rail counts its list from the rail's edge). */
static inline void wlpicker_dump(FILE *f, struct wlpicker *p, const char *base, const char *field, int x, int y, int wd, int rows, int xoff)
{
    int idx[WLPICKER_MAX_ENTRIES + 1];
    int n = wlpicker_list(p, base, field, idx, WLPICKER_MAX_ENTRIES);
    fprintf(f, "clist %d %d %d %d csel=%d count=%d\n", x + xoff, y + 4, wd, rows * WLPICKER_ROW_H, p->sel, n);
    int bx, by, bw, bh;
    wlpicker_view_button(x, y, wd, &bx, &by, &bw, &bh);
    fprintf(f, "cview x=%d y=%d icons=%d cols=%d\n", bx + xoff, by, p->grid, p->cols);
    int shown = p->grid ? p->vis * p->cols : rows, cw = (wd - lm_metrics.scrollbar_width - 8) / (p->cols > 0 ? p->cols : 1);
    for (int k = p->top; k < n && k < p->top + shown; k++) {
        int at = k - p->top, ry = y + 4 + (p->grid ? at / p->cols * WLPICKER_CELL_H : at * WLPICKER_ROW_H);
        char col[24] = "";
        if (p->grid)
            snprintf(col, sizeof(col), "x=%d ", x + xoff + 4 + at % p->cols * cw);
        fprintf(f, "crow %d y=%d %sdir=%d %sname=%s\n", k, ry, col, idx[k] < 0 || p->ent[idx[k]].dir, idx[k] >= 0 && p->ent[idx[k]].mark ? "mark=1 " : "",
                idx[k] < 0 ? ".." : p->ent[idx[k]].name);                      /* (the extra words only where they say something) */
    }
}

#endif
