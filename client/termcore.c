/*
 * termcore.c - the terminal itself: see termcore.h. It came out of mellagui-term.c so that the file manager can have a terminal inside its
 * window; the windows (and their tabs, rails, clipboard) stay with the programs.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <linux/input-event-codes.h>

#include "charwidth.h"
#include "font.h"
#include "keymap.h"
#include "termcore.h"
#include "theme.h"
#include "util.h"

#define DEFAULT_FG TERM_FG
#define DEFAULT_BG TERM_BG

static const uint32_t ANSI_BASE[16] = {                 /* without a scheme (the desktop's theme) */
    0x1d1f21, 0xcc6666, 0xb5bd68, 0xf0c674, 0x81a2be, 0xb294bb, 0x8abeb7, 0xc5c8c6,
    0x666666, 0xff7b7b, 0xc9e07a, 0xffd780, 0x9fc3e8, 0xd3a8e0, 0x9ee3da, 0xffffff,
};

const struct term_scheme *term_scheme;

/* The schemes the terminal offers (the published palettes of each; "mellagui" = the colours the terminal always had with the built-in theme). */
const struct term_scheme term_schemes[] = {
    { "MellaGUI", "mellagui", 0xd8dee9, 0x14171f, 0, { 0x1d1f21, 0xcc6666, 0xb5bd68, 0xf0c674, 0x81a2be, 0xb294bb, 0x8abeb7, 0xc5c8c6,
                                                       0x666666, 0xff7b7b, 0xc9e07a, 0xffd780, 0x9fc3e8, 0xd3a8e0, 0x9ee3da, 0xffffff }, false },
    { "Solarized Dark", "solarized-dark", 0x839496, 0x002b36, 0x93a1a1, { 0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
                                                                          0x002b36, 0xcb4b16, 0x586e75, 0x657b83, 0x839496, 0x6c71c4, 0x93a1a1, 0xfdf6e3 }, false },
    { "Solarized Light", "solarized-light", 0x657b83, 0xfdf6e3, 0x586e75, { 0x073642, 0xdc322f, 0x859900, 0xb58900, 0x268bd2, 0xd33682, 0x2aa198, 0xeee8d5,
                                                                            0x002b36, 0xcb4b16, 0x586e75, 0x657b83, 0x839496, 0x6c71c4, 0x93a1a1, 0xfdf6e3 }, true },
    { "Gruvbox Dark", "gruvbox-dark", 0xebdbb2, 0x282828, 0xebdbb2, { 0x282828, 0xcc241d, 0x98971a, 0xd79921, 0x458588, 0xb16286, 0x689d6a, 0xa89984,
                                                                      0x928374, 0xfb4934, 0xb8bb26, 0xfabd2f, 0x83a598, 0xd3869b, 0x8ec07c, 0xebdbb2 }, false },
    { "Gruvbox Light", "gruvbox-light", 0x3c3836, 0xfbf1c7, 0x3c3836, { 0xfbf1c7, 0xcc241d, 0x98971a, 0xd79921, 0x458588, 0xb16286, 0x689d6a, 0x7c6f64,
                                                                        0x928374, 0x9d0006, 0x79740e, 0xb57614, 0x076678, 0x8f3f71, 0x427b58, 0x3c3836 }, true },
    { "Dracula", "dracula", 0xf8f8f2, 0x282a36, 0xf8f8f2, { 0x21222c, 0xff5555, 0x50fa7b, 0xf1fa8c, 0xbd93f9, 0xff79c6, 0x8be9fd, 0xf8f8f2,
                                                            0x6272a4, 0xff6e6e, 0x69ff94, 0xffffa5, 0xd6acff, 0xff92df, 0xa4ffff, 0xffffff }, false },
    { "Nord", "nord", 0xd8dee9, 0x2e3440, 0xd8dee9, { 0x3b4252, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x88c0d0, 0xe5e9f0,
                                                      0x4c566a, 0xbf616a, 0xa3be8c, 0xebcb8b, 0x81a1c1, 0xb48ead, 0x8fbcbb, 0xeceff4 }, false },
    { "One Dark", "one-dark", 0xabb2bf, 0x282c34, 0x528bff, { 0x282c34, 0xe06c75, 0x98c379, 0xe5c07b, 0x61afef, 0xc678dd, 0x56b6c2, 0xabb2bf,
                                                              0x5c6370, 0xe06c75, 0x98c379, 0xe5c07b, 0x61afef, 0xc678dd, 0x56b6c2, 0xffffff }, false },
    { "Monokai", "monokai", 0xf8f8f2, 0x272822, 0xf8f8f0, { 0x272822, 0xf92672, 0xa6e22e, 0xf4bf75, 0x66d9ef, 0xae81ff, 0xa1efe4, 0xf8f8f2,
                                                            0x75715e, 0xf92672, 0xa6e22e, 0xf4bf75, 0x66d9ef, 0xae81ff, 0xa1efe4, 0xf9f8f5 }, false },
    { "Tango Light", "tango-light", 0x2e3436, 0xffffff, 0x2e3436, { 0x2e3436, 0xcc0000, 0x4e9a06, 0xc4a000, 0x3465a4, 0x75507b, 0x06989a, 0xd3d7cf,
                                                                    0x555753, 0xef2929, 0x8ae234, 0xfce94f, 0x729fcf, 0xad7fa8, 0x34e2e2, 0xeeeeec }, true },
    { "Green Screen", "green", 0x33ff66, 0x050a05, 0x33ff66, { 0x050a05, 0x1f8a3a, 0x33ff66, 0x7dff9a, 0x26b34a, 0x2ed158, 0x5cff85, 0x33ff66,
                                                               0x145c26, 0x29b84d, 0x66ff8c, 0xa3ffb8, 0x40e066, 0x52f07a, 0x8cffa8, 0xccffd9 }, false },
};
const int term_scheme_count = (int)(sizeof(term_schemes) / sizeof(term_schemes[0]));

const struct term_scheme *term_scheme_find(const char *id)
{
    for (int i = 0; i < term_scheme_count; i++)
        if (!strcmp(term_schemes[i].id, id))
            return &term_schemes[i];
    return NULL;
}

uint32_t term_rgb(uint32_t c)
{
    if (c == TERM_FG)
        return term_scheme ? term_scheme->fg : lm_theme.text_soft;
    if (c == TERM_BG)
        return term_scheme ? term_scheme->bg : lm_theme.background;
    if (c & TERM_ANSI)
        return (term_scheme ? term_scheme->ansi : ANSI_BASE)[c & 15];
    return c & 0xffffff;
}

static struct term_io *g_io;    /* the program whose output term_feed is working on (its replies and title belong to it) */

void term_write(int fd, const void *buf, size_t n)
{
    const char *p = buf;
    while (n > 0) {
        ssize_t k = write(fd, p, n);
        if (k < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN) {
                struct pollfd pf = { .fd = fd, .events = POLLOUT };
                poll(&pf, 1, 100);
                continue;
            }
            return;
        }
        p += k;
        n -= (size_t)k;
    }
}

static void reply(const void *buf, size_t n)            /* what the terminal answers to a program's question */
{
    if (g_io && g_io->pty >= 0)
        term_write(g_io->pty, buf, n);
}

static void modes_asked(struct term_io *io)             /* remember who asked, see term_modes_check() */
{
    io->m.pgrp = tcgetpgrp(io->pty);
}

void term_modes_check(struct term_io *tb)       /* a program that died without taking its modes back leaves a usable shell */
{
    if (tb->m.pgrp > 0 && kill(-tb->m.pgrp, 0) < 0 && errno == ESRCH)
        memset(&tb->m, 0, sizeof(tb->m));
}

static struct line line_new(int cols)
{
    struct line l = { .cells = calloc((size_t)cols, sizeof(struct cell)), .cols = cols };
    for (int i = 0; l.cells && i < cols; i++) {
        l.cells[i].cp = ' ';
        l.cells[i].fg = DEFAULT_FG;
        l.cells[i].bg = DEFAULT_BG;
    }
    return l;
}

static void line_clear(struct line *l, uint32_t fg, uint32_t bg)
{
    for (int i = 0; i < l->cols; i++)
        l->cells[i] = (struct cell){ ' ', fg, bg, 0 };
    l->wrapped = false;
}

static void screen_free(struct line *s, int rows)
{
    if (!s)
        return;
    for (int i = 0; i < rows; i++)
        free(s[i].cells);
    free(s);
}

/* NULL when there is no memory for all of it. */
static struct line *screen_new(int rows, int cols)
{
    struct line *s = calloc((size_t)rows, sizeof(*s));
    for (int i = 0; s && i < rows; i++) {
        s[i] = line_new(cols);
        if (!s[i].cells) {
            screen_free(s, i);
            return NULL;
        }
    }
    return s;
}

static void tabs_reset(struct term *t)
{
    memset(t->tabs, 0, sizeof(t->tabs));
    for (int i = 8; i < (int)sizeof(t->tabs); i += 8)
        t->tabs[i] = true;
}

static void term_reset(struct term *t)
{
    t->fg = DEFAULT_FG;
    t->bg = DEFAULT_BG;
    t->attr = 0;
    t->cx = t->cy = 0;
    t->wrap_pending = false;
    t->top = 0;
    t->bot = t->rows - 1;
    t->autowrap = true;
    t->cursor_visible = true;
    t->app_cursor = false;
    t->bracketed = false;
    t->origin = false;
    t->insert = false;
    t->ps = P_GROUND;
    t->utf_need = 0;
    tabs_reset(t);
    for (int i = 0; i < t->rows; i++)
        line_clear(&t->scr[i], t->fg, t->bg);
}

bool term_init(struct term *t, int cols, int rows)
{
    memset(t, 0, sizeof(*t));
    t->cols = cols;
    t->rows = rows;
    t->main_scr = screen_new(rows, cols);
    t->alt_scr = screen_new(rows, cols);
    t->scr = t->main_scr;
    t->sb = calloc(SCROLLBACK, sizeof(struct line));
    if (!t->main_scr || !t->alt_scr || !t->sb) {
        term_free(t);
        memset(t, 0, sizeof(*t));
        return false;
    }
    term_reset(t);
    return true;
}

static void sb_push(struct term *t, const struct line *l)
{
    if (t->alt_active)
        return;
    struct line *slot = &t->sb[t->sb_head];
    free(slot->cells);
    slot->cells = malloc((size_t)l->cols * sizeof(struct cell));
    if (slot->cells)
        memcpy(slot->cells, l->cells, (size_t)l->cols * sizeof(struct cell));
    slot->cols = slot->cells ? l->cols : 0;             /* (no memory: an empty line in the history) */
    slot->wrapped = l->wrapped;
    t->sb_head = (t->sb_head + 1) % SCROLLBACK;
    if (t->sb_count < SCROLLBACK)
        t->sb_count++;
    if (t->view_off > 0 && t->view_off < t->sb_count)
        t->view_off++;
}

static void scroll_up(struct term *t, int n)
{
    if (n > t->bot - t->top + 1)
        n = t->bot - t->top + 1;
    for (int k = 0; k < n; k++) {
        if (t->top == 0 && !t->alt_active)
            sb_push(t, &t->scr[0]);
        struct cell *first = t->scr[t->top].cells;
        for (int i = t->top; i < t->bot; i++)
            t->scr[i] = t->scr[i + 1];
        t->scr[t->bot].cells = first;
        line_clear(&t->scr[t->bot], t->fg, t->bg);
    }
}

static void scroll_down(struct term *t, int n)
{
    if (n > t->bot - t->top + 1)
        n = t->bot - t->top + 1;
    for (int k = 0; k < n; k++) {
        struct cell *last = t->scr[t->bot].cells;
        for (int i = t->bot; i > t->top; i--)
            t->scr[i] = t->scr[i - 1];
        t->scr[t->top].cells = last;
        line_clear(&t->scr[t->top], t->fg, t->bg);
    }
}

static void linefeed(struct term *t)
{
    if (t->cy == t->bot)
        scroll_up(t, 1);
    else if (t->cy < t->rows - 1)
        t->cy++;
}

static void blank_cell(struct cell *c)          /* empties a cell, keeping its colours */
{
    c->cp = ' ';
    c->attr &= (uint8_t)~(ATTR_WIDE | ATTR_CONT);
}

/* Cells x0..x1 of row y are about to change: a wide character with only one half inside goes altogether. */
static void split_wide(struct term *t, int y, int x0, int x1)
{
    struct cell *row = t->scr[y].cells;
    if (x0 > 0 && x0 < t->cols && (row[x0].attr & ATTR_CONT))
        blank_cell(&row[x0 - 1]);
    if (x1 >= 0 && x1 + 1 < t->cols && (row[x1].attr & ATTR_WIDE))
        blank_cell(&row[x1 + 1]);
}

/* A character that goes with the one before it: an accent, the "show as emoji" selector, a skin tone, a joined emoji. */
static bool join_char(struct term *t, uint32_t cp, int w)
{
    bool joined = g_io && g_io->zwj;
    if (g_io)
        g_io->zwj = cp == 0x200d;
    struct cell *row = t->scr[t->cy].cells;
    int x = t->wrap_pending ? t->cx : t->cx - 1;
    if (x > 0 && (row[x].attr & ATTR_CONT))
        x--;
    struct cell *prev = x >= 0 ? &row[x] : NULL;
    bool emoji = prev && (prev->attr & ATTR_WIDE) && prev->cp >= 0x2300;
    if (w == 2 && emoji && (joined || (cp >= 0x1f3fb && cp <= 0x1f3ff)))
        return true;
    if (w != 0)
        return false;
    if (!prev)
        return true;
    uint32_t both = lm_compose(prev->cp, cp);
    if (both) {
        prev->cp = both;
    } else if (cp == 0xfe0f && prev->cp >= 0x2100 && !(prev->attr & ATTR_WIDE) && !t->wrap_pending && x == t->cx - 1 && t->cx < t->cols) {
        split_wide(t, t->cy, t->cx, t->cx);                    /* a symbol shown as an emoji takes two cells */
        prev->attr |= ATTR_WIDE;
        row[t->cx] = (struct cell){ ' ', prev->fg, prev->bg, (uint8_t)((prev->attr & ~ATTR_WIDE) | ATTR_CONT) };
        if (t->cx == t->cols - 1)
            t->wrap_pending = true;
        else
            t->cx++;
    }
    return true;
}

static void put_char(struct term *t, uint32_t cp)
{
    int w = lm_char_width(cp);
    if (join_char(t, cp, w))
        return;
    if (g_io)
        g_io->last_cp = cp;
    if (t->wrap_pending && t->autowrap) {
        t->scr[t->cy].wrapped = true;
        t->cx = 0;
        linefeed(t);
    }
    t->wrap_pending = false;
    if (w == 2 && t->cx == t->cols - 1) {                       /* no room for both halves */
        if (t->autowrap) {
            split_wide(t, t->cy, t->cx, t->cx);
            blank_cell(&t->scr[t->cy].cells[t->cx]);
            t->scr[t->cy].wrapped = true;
            t->cx = 0;
            linefeed(t);
        } else {
            t->cx--;
        }
    }
    struct cell *row = t->scr[t->cy].cells;
    if (t->insert && t->cx + w < t->cols) {
        split_wide(t, t->cy, t->cx, t->cx - 1);
        memmove(&row[t->cx + w], &row[t->cx], (size_t)(t->cols - t->cx - w) * sizeof(struct cell));
    } else {
        split_wide(t, t->cy, t->cx, t->cx + w - 1);
    }
    row[t->cx] = (struct cell){ cp, t->fg, t->bg, (uint8_t)(t->attr | (w == 2 ? ATTR_WIDE : 0)) };
    if (w == 2)
        row[t->cx + 1] = (struct cell){ ' ', t->fg, t->bg, (uint8_t)(t->attr | ATTR_CONT) };
    if (t->cx + w >= t->cols) {
        t->cx = t->cols - 1;
        t->wrap_pending = true;
    } else {
        t->cx += w;
    }
}

static void erase_cells(struct term *t, int y, int x0, int x1)
{
    split_wide(t, y, x0, LM_MIN(x1, t->cols - 1));
    for (int x = x0; x <= x1 && x < t->cols; x++)
        t->scr[y].cells[x] = (struct cell){ ' ', t->fg, t->bg, 0 };
}

static uint32_t palette256(int i)
{
    if (i < 16)
        return TERM_ANSI | (uint32_t)i;             /* (the scheme decides, when painted) */
    if (i < 232) {
        i -= 16;
        int r = i / 36, g = (i / 6) % 6, b = i % 6;
        static const int lv[6] = { 0, 95, 135, 175, 215, 255 };
        return (uint32_t)lv[r] << 16 | (uint32_t)lv[g] << 8 | (uint32_t)lv[b];
    }
    int v = 8 + (i - 232) * 10;
    return (uint32_t)v << 16 | (uint32_t)v << 8 | (uint32_t)v;
}

static int param(const struct term *t, int i, int def)
{
    if (i >= t->nparams || t->params[i] <= 0)
        return def;
    return t->params[i];
}

static void sgr(struct term *t)
{
    if (t->nparams == 0) {
        t->params[0] = 0;
        t->nparams = 1;
    }
    for (int i = 0; i < t->nparams; i++) {
        int p = t->params[i];
        if (p == 0) { t->fg = DEFAULT_FG; t->bg = DEFAULT_BG; t->attr = 0; }
        else if (p == 1) t->attr |= ATTR_BOLD;
        else if (p == 2) t->attr |= ATTR_DIM;
        else if (p == 3) t->attr |= ATTR_ITALIC;
        else if (p == 4) t->attr |= ATTR_UNDERLINE;
        else if (p == 7) t->attr |= ATTR_REVERSE;
        else if (p == 22) t->attr &= (uint8_t)~(ATTR_BOLD | ATTR_DIM);
        else if (p == 23) t->attr &= (uint8_t)~ATTR_ITALIC;
        else if (p == 24) t->attr &= (uint8_t)~ATTR_UNDERLINE;
        else if (p == 27) t->attr &= (uint8_t)~ATTR_REVERSE;
        else if (p >= 30 && p <= 37) t->fg = palette256(p - 30);
        else if (p == 39) t->fg = DEFAULT_FG;
        else if (p >= 40 && p <= 47) t->bg = palette256(p - 40);
        else if (p == 49) t->bg = DEFAULT_BG;
        else if (p >= 90 && p <= 97) t->fg = palette256(p - 90 + 8);
        else if (p >= 100 && p <= 107) t->bg = palette256(p - 100 + 8);
        else if (p == 38 || p == 48) {
            uint32_t *dst = p == 38 ? &t->fg : &t->bg;
            if (i + 1 < t->nparams && t->params[i + 1] == 5 && i + 2 < t->nparams) {
                *dst = palette256(LM_CLAMP(t->params[i + 2], 0, 255));
                i += 2;
            } else if (i + 1 < t->nparams && t->params[i + 1] == 2 && i + 4 < t->nparams) {
                *dst = (uint32_t)LM_CLAMP(t->params[i + 2], 0, 255) << 16 |
                       (uint32_t)LM_CLAMP(t->params[i + 3], 0, 255) << 8 |
                       (uint32_t)LM_CLAMP(t->params[i + 4], 0, 255);
                i += 4;
            }
        }
    }
}

static void switch_screen(struct term *t, bool alt)
{
    if (alt == t->alt_active)
        return;
    t->alt_active = alt;
    t->scr = alt ? t->alt_scr : t->main_scr;
    if (alt)
        for (int i = 0; i < t->rows; i++)
            line_clear(&t->scr[i], DEFAULT_FG, DEFAULT_BG);
    t->view_off = 0;
}

static void set_mode(struct term *t, bool on)
{
    for (int i = 0; i < t->nparams; i++) {
        int p = t->params[i];
        if (t->priv_marker == '?') {
            switch (p) {
            case 1: t->app_cursor = on; break;
            case 6: t->origin = on; t->cx = 0; t->cy = on ? t->top : 0; break;
            case 7: t->autowrap = on; break;
            case 25: t->cursor_visible = on; break;
            case 47: case 1047: switch_screen(t, on); break;
            case 1048:
                if (on) { t->saved_cx = t->cx; t->saved_cy = t->cy; }
                else { t->cx = t->saved_cx; t->cy = t->saved_cy; }
                break;
            case 1049:
                if (on) { t->saved_cx = t->cx; t->saved_cy = t->cy; switch_screen(t, true); }
                else { switch_screen(t, false); t->cx = t->saved_cx; t->cy = t->saved_cy; }
                break;
            case 2004: t->bracketed = on; break;
            case 1000: case 1002: case 1003: case 1006:
                if (g_io) {
                    uint8_t bit = p == 1000 ? MOUSE_1000 : p == 1002 ? MOUSE_1002 : p == 1003 ? MOUSE_1003 : MOUSE_SGR;
                    g_io->m.mouse = (uint8_t)(on ? g_io->m.mouse | bit : g_io->m.mouse & ~bit);
                    if (on)
                        modes_asked(g_io);
                }
                break;
            }
        } else if (p == 4) {
            t->insert = on;
        }
    }
}

/* The keyboard protocol of kitty (https://sw.kovidgoyal.net/kitty/keyboard-protocol/), of which we speak flag 1: keys that
 * the old way cannot tell apart (Shift+Enter, Esc, Ctrl+letter) are sent as CSI code ; modifiers u. */
static void kbd_command(struct term *t)
{
    struct term_io *tb = g_io;
    if (!tb)
        return;
    int s = t->alt_active ? 1 : 0, n = tb->m.kbd_n[s];
    int flags = (t->nparams ? t->params[0] : 0) & 1;
    if (t->priv_marker == '?') {
        char buf[16];
        int l = snprintf(buf, sizeof(buf), "\033[?%du", n ? tb->m.kbd[s][n - 1] : 0);
        reply(buf, (size_t)l);
        return;
    }
    if (t->priv_marker == '>') {                                /* push */
        if (n == KBD_DEPTH) {
            memmove(&tb->m.kbd[s][0], &tb->m.kbd[s][1], KBD_DEPTH - 1);
            n--;
        }
        tb->m.kbd[s][n++] = (uint8_t)flags;
        modes_asked(tb);
    } else if (t->priv_marker == '<') {                         /* pop */
        n = LM_MAX(n - param(t, 0, 1), 0);
    } else if (t->priv_marker == '=') {                         /* change the flags in force */
        int how = param(t, 1, 1);
        if (!n)
            tb->m.kbd[s][n++] = 0;
        uint8_t *f = &tb->m.kbd[s][n - 1];
        *f = (uint8_t)(how == 2 ? *f | flags : how == 3 ? *f & ~flags : flags);
        modes_asked(tb);
    }
    tb->m.kbd_n[s] = (uint8_t)n;
}

static void csi_dispatch(struct term *t, char final)
{
    int n;
    /* A prefix makes it another command: CSI ? u (a keyboard protocol query) is not "restore the cursor", CSI > 4 m is not a colour.
     * Of those only the '?' forms below are ours ('c' looks at the prefix itself). */
    if (t->priv_marker && final == 'u') {
        kbd_command(t);
        return;
    }
    if (t->priv_marker && final != 'c' && !(t->priv_marker == '?' && strchr("hlJKn", final)))
        return;
    switch (final) {
    case 'b':                                                   /* repeat the character before (ncurses programs use it) */
        if (g_io && g_io->last_cp)
            for (n = LM_MIN(param(t, 0, 1), t->cols * t->rows); n > 0; n--)
                put_char(t, g_io->last_cp);
        break;
    case 'A': t->cy = LM_MAX(t->cy - param(t, 0, 1), t->cy >= t->top ? t->top : 0); t->wrap_pending = false; break;
    case 'B': t->cy = LM_MIN(t->cy + param(t, 0, 1), t->cy <= t->bot ? t->bot : t->rows - 1); t->wrap_pending = false; break;
    case 'C': t->cx = LM_MIN(t->cx + param(t, 0, 1), t->cols - 1); t->wrap_pending = false; break;
    case 'D': t->cx = LM_MAX(t->cx - param(t, 0, 1), 0); t->wrap_pending = false; break;
    case 'E': t->cx = 0; t->cy = LM_MIN(t->cy + param(t, 0, 1), t->rows - 1); t->wrap_pending = false; break;
    case 'F': t->cx = 0; t->cy = LM_MAX(t->cy - param(t, 0, 1), 0); t->wrap_pending = false; break;
    case 'G': case '`': t->cx = LM_CLAMP(param(t, 0, 1) - 1, 0, t->cols - 1); t->wrap_pending = false; break;
    case 'H': case 'f': {
        int r = param(t, 0, 1) - 1, c = param(t, 1, 1) - 1;
        if (t->origin)
            r += t->top;
        t->cy = LM_CLAMP(r, 0, t->rows - 1);
        t->cx = LM_CLAMP(c, 0, t->cols - 1);
        t->wrap_pending = false;
        break;
    }
    case 'd': t->cy = LM_CLAMP(param(t, 0, 1) - 1, 0, t->rows - 1); t->wrap_pending = false; break;
    case 'J':
        n = t->nparams ? t->params[0] : 0;
        if (n == 0) {
            erase_cells(t, t->cy, t->cx, t->cols - 1);
            for (int y = t->cy + 1; y < t->rows; y++) erase_cells(t, y, 0, t->cols - 1);
        } else if (n == 1) {
            for (int y = 0; y < t->cy; y++) erase_cells(t, y, 0, t->cols - 1);
            erase_cells(t, t->cy, 0, t->cx);
        } else if (n == 2 || n == 3) {
            for (int y = 0; y < t->rows; y++) erase_cells(t, y, 0, t->cols - 1);
            if (n == 3) { t->sb_count = 0; t->view_off = 0; }
        }
        break;
    case 'K':
        n = t->nparams ? t->params[0] : 0;
        if (n == 0) erase_cells(t, t->cy, t->cx, t->cols - 1);
        else if (n == 1) erase_cells(t, t->cy, 0, t->cx);
        else if (n == 2) erase_cells(t, t->cy, 0, t->cols - 1);
        break;
    case 'L':
        if (t->cy >= t->top && t->cy <= t->bot) {
            int save = t->top;
            t->top = t->cy;
            scroll_down(t, param(t, 0, 1));
            t->top = save;
        }
        break;
    case 'M':
        if (t->cy >= t->top && t->cy <= t->bot) {
            int save = t->top;
            t->top = t->cy;
            int sbc = t->sb_count;
            scroll_up(t, param(t, 0, 1));
            t->sb_count = sbc; /* deleting lines inside a region never feeds the scrollback */
            t->top = save;
        }
        break;
    case '@': {
        n = LM_MIN(param(t, 0, 1), t->cols - t->cx);
        struct cell *row = t->scr[t->cy].cells;
        memmove(&row[t->cx + n], &row[t->cx], (size_t)(t->cols - t->cx - n) * sizeof(struct cell));
        erase_cells(t, t->cy, t->cx, t->cx + n - 1);
        break;
    }
    case 'P': {
        n = LM_MIN(param(t, 0, 1), t->cols - t->cx);
        struct cell *row = t->scr[t->cy].cells;
        memmove(&row[t->cx], &row[t->cx + n], (size_t)(t->cols - t->cx - n) * sizeof(struct cell));
        erase_cells(t, t->cy, t->cols - n, t->cols - 1);
        break;
    }
    case 'X': erase_cells(t, t->cy, t->cx, t->cx + param(t, 0, 1) - 1); break;
    case 'S': scroll_up(t, param(t, 0, 1)); break;
    case 'T': scroll_down(t, param(t, 0, 1)); break;
    case 'm': sgr(t); break;
    case 'r': {
        int top = param(t, 0, 1) - 1, bot = param(t, 1, t->rows) - 1;
        if (top < 0) top = 0;
        if (bot >= t->rows) bot = t->rows - 1;
        if (top < bot) {
            t->top = top;
            t->bot = bot;
        }
        t->cx = 0;
        t->cy = t->origin ? t->top : 0;
        t->wrap_pending = false;
        break;
    }
    case 's': t->saved_cx = t->cx; t->saved_cy = t->cy; break;
    case 'u': t->cx = t->saved_cx; t->cy = t->saved_cy; t->wrap_pending = false; break;
    case 'h': set_mode(t, true); break;
    case 'l': set_mode(t, false); break;
    case 'c':
        if (t->priv_marker == 0 || t->priv_marker == '?')
            reply("\033[?6c", 5);
        break;
    case 'n':
        if (t->nparams && t->params[0] == 5) {
            reply("\033[0n", 4);
        } else if (t->nparams && t->params[0] == 6) {
            char buf[32];
            int l = snprintf(buf, sizeof(buf), "\033[%d;%dR", t->cy + 1 - (t->origin ? t->top : 0), t->cx + 1);
            reply(buf, (size_t)l);
        }
        break;
    case 'g':
        if (!t->nparams || t->params[0] == 0) t->tabs[t->cx] = false;
        else if (t->params[0] == 3) memset(t->tabs, 0, sizeof(t->tabs));
        break;
    case 'q': case 't': break;
    default: break;
    }
}

static void esc_dispatch(struct term *t, char c)
{
    switch (c) {
    case '7': t->saved_cx = t->cx; t->saved_cy = t->cy; t->saved_fg = t->fg; t->saved_bg = t->bg; t->saved_attr = t->attr; break;
    case '8': t->cx = t->saved_cx; t->cy = t->saved_cy; t->fg = t->saved_fg; t->bg = t->saved_bg; t->attr = t->saved_attr; t->wrap_pending = false; break;
    case 'D': linefeed(t); break;
    case 'E': t->cx = 0; linefeed(t); break;
    case 'M':
        if (t->cy == t->top) scroll_down(t, 1);
        else if (t->cy > 0) t->cy--;
        break;
    case 'H': t->tabs[t->cx] = true; break;
    case 'c':
        term_reset(t);
        if (g_io)
            memset(&g_io->m, 0, sizeof(g_io->m));
        break;
    default: break;
    }
}

static void title(const char *s)
{
    if (g_io && g_io->title)
        g_io->title(g_io, s);
}

static void feed(struct term *t, const unsigned char *buf, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        unsigned char b = buf[i];

        if (t->ps == P_OSC || t->ps == P_OSC_ESC) {
            /* not the 8 bit ST (0x9c): the text is UTF-8, where that byte is inside letters (U+2733 is e2 9c b3) */
            if (b == 0x07 || (t->ps == P_OSC_ESC && b == '\\')) {
                t->osc[t->osc_len] = 0;
                if (t->osc_len > 2 && (t->osc[0] == '0' || t->osc[0] == '2') && t->osc[1] == ';')
                    title(t->osc + 2);
                t->ps = P_GROUND;
            } else if (b == 0x1b) {
                t->ps = P_OSC_ESC;
            } else {
                t->ps = P_OSC;
                if (t->osc_len < (int)sizeof(t->osc) - 1)
                    t->osc[t->osc_len++] = (char)b;
            }
            continue;
        }
        if (t->ps == P_DCS) {
            if (b == 0x1b || b == 0x07)
                t->ps = b == 0x1b ? P_ESC_SKIP : P_GROUND;
            continue;
        }
        if (t->ps == P_ESC_SKIP) {
            t->ps = P_GROUND;
            continue;
        }

        if (b == 0x1b) { t->ps = P_ESC; t->inter = 0; continue; }
        if (b < 0x20 || b == 0x7f) {
            /* C0 controls work in every state except inside OSC/DCS */
            switch (b) {
            case 0x07: break;
            case 0x08: if (t->cx > 0) t->cx--; t->wrap_pending = false; break;
            case 0x09: {
                int x = t->cx + 1;
                while (x < t->cols - 1 && !t->tabs[x]) x++;
                t->cx = LM_MIN(x, t->cols - 1);
                t->wrap_pending = false;
                break;
            }
            case 0x0a: case 0x0b: case 0x0c: linefeed(t); t->wrap_pending = false; break;
            case 0x0d: t->cx = 0; t->wrap_pending = false; break;
            default: break;
            }
            continue;
        }

        switch (t->ps) {
        case P_ESC:
            if (b == '[') {
                t->ps = P_CSI;
                t->nparams = 0;
                t->priv_marker = 0;
                memset(t->params, 0, sizeof(t->params));
            } else if (b == ']') {
                t->ps = P_OSC;
                t->osc_len = 0;
            } else if (b == 'P' || b == '^' || b == '_' || b == 'X') {
                t->ps = P_DCS;
            } else if (b == '(' || b == ')' || b == '*' || b == '+' || b == '#' || b == '%') {
                t->ps = P_ESC_SKIP;      /* charset / DEC test designators: swallow one more byte */
            } else {
                esc_dispatch(t, (char)b);
                t->ps = P_GROUND;
            }
            break;
        case P_CSI:
            if (b >= '0' && b <= '9') {
                if (t->nparams == 0)
                    t->nparams = 1;
                if (t->nparams <= 32) {
                    int *p = &t->params[t->nparams - 1];
                    if (*p < 100000)
                        *p = *p * 10 + (b - '0');
                }
            } else if (b == ';') {
                if (t->nparams == 0)
                    t->nparams = 1;
                if (t->nparams < 32)
                    t->nparams++;
            } else if (b == ':') {
                /* sub-parameters (e.g. 38:2:r:g:b): treat as separators */
                if (t->nparams < 32)
                    t->nparams++;
            } else if (b == '?' || b == '>' || b == '<' || b == '=') {
                t->priv_marker = (char)b;
            } else if (b >= 0x20 && b <= 0x2f) {
                t->inter = (char)b;
            } else if (b >= 0x40 && b <= 0x7e) {
                if (!t->inter)
                    csi_dispatch(t, (char)b);
                t->ps = P_GROUND;
            } else {
                t->ps = P_GROUND;
            }
            break;
        default:
            /* ground: UTF-8 */
            if (t->utf_need > 0) {
                if ((b & 0xc0) == 0x80) {
                    t->utf_cp = (t->utf_cp << 6) | (b & 0x3f);
                    if (--t->utf_need == 0)
                        put_char(t, t->utf_cp);
                    continue;
                }
                t->utf_need = 0;
                put_char(t, 0xfffd);
            }
            if (b < 0x80) {
                put_char(t, b);
            } else if ((b & 0xe0) == 0xc0) {
                t->utf_cp = b & 0x1f; t->utf_need = 1;
            } else if ((b & 0xf0) == 0xe0) {
                t->utf_cp = b & 0x0f; t->utf_need = 2;
            } else if ((b & 0xf8) == 0xf0) {
                t->utf_cp = b & 0x07; t->utf_need = 3;
            } else {
                put_char(t, 0xfffd);
            }
        }
    }
}

void term_feed(struct term *t, struct term_io *io, const unsigned char *buf, size_t n)
{
    struct term_io *before = g_io;
    g_io = io;
    feed(t, buf, n);
    g_io = before;
}

void term_resize(struct term *t, int cols, int rows)
{
    if (cols == t->cols && rows == t->rows)
        return;
    struct line *ns[2] = { screen_new(rows, cols), screen_new(rows, cols) };
    if (!ns[0] || !ns[1]) {                              /* no memory: the screen keeps its size */
        screen_free(ns[0], rows);
        screen_free(ns[1], rows);
        return;
    }
    for (int s = 0; s < 2; s++) {
        struct line *old = s == 0 ? t->main_scr : t->alt_scr;
        /* Keep the bottom of the old screen when it shrinks (so the cursor line stays visible). */
        int shift = 0;
        if (s == 0 && !t->alt_active)
            shift = t->cy >= rows ? t->cy - rows + 1 : 0;
        for (int y = 0; y < rows; y++) {
            int oy = y + shift;
            if (oy >= t->rows)
                break;
            memcpy(ns[s][y].cells, old[oy].cells, (size_t)LM_MIN(cols, t->cols) * sizeof(struct cell));
        }
        if (s == 0) {
            for (int y = 0; y < shift; y++)
                sb_push(t, &old[y]);
        }
        screen_free(old, t->rows);
    }
    t->main_scr = ns[0];
    t->alt_scr = ns[1];
    t->scr = t->alt_active ? t->alt_scr : t->main_scr;
    int shift = (!t->alt_active && t->cy >= rows) ? t->cy - rows + 1 : 0;
    t->cy -= shift;
    t->cols = cols;
    t->rows = rows;
    t->cx = LM_MIN(t->cx, cols - 1);
    t->cy = LM_CLAMP(t->cy, 0, rows - 1);
    t->top = 0;
    t->bot = rows - 1;
    t->wrap_pending = false;
    t->sel_active = false;
    t->view_off = LM_MIN(t->view_off, t->sb_count);
}

void term_free(struct term *t)
{
    screen_free(t->main_scr, t->rows);
    screen_free(t->alt_scr, t->rows);
    if (t->sb)
        for (int i = 0; i < SCROLLBACK; i++)
            free(t->sb[i].cells);
    free(t->sb);
}

/* Starts the shell (or `argv`) on a new pty of cols x rows in the folder `cwd` (NULL: where we are). Returns the master (non-blocking, close-on-exec),
 * -1 on failure; the program's pid in *child. */
int term_spawn(const char *name_, int cols, int rows, char *const *argv, const char *cwd, pid_t *child)
{
    int m = posix_openpt(O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (m < 0 || grantpt(m) < 0 || unlockpt(m) < 0) {
        perror("terminal: pty");
        return -1;
    }
    char name[128];
    if (ptsname_r(m, name, sizeof(name)) != 0) {
        perror("ptsname");
        return -1;
    }
    struct winsize ws = { .ws_row = (unsigned short)rows, .ws_col = (unsigned short)cols };
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return -1;
    }
    if (pid == 0) {
        setsid();
        static const int sigs[] = { SIGPIPE, SIGINT, SIGQUIT, SIGTERM, SIGHUP, SIGCHLD, SIGTSTP, SIGTTIN, SIGTTOU };     /* what the window's program ignores is not for the shell */
        for (size_t i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
            signal(sigs[i], SIG_DFL);
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, NULL);
        int s = open(name, O_RDWR);
        if (s < 0)
            _exit(127);
        ioctl(s, TIOCSCTTY, 0);
        ioctl(s, TIOCSWINSZ, &ws);
        dup2(s, 0);
        dup2(s, 1);
        dup2(s, 2);
        if (s > 2)
            close(s);
        close(m);
        setenv("TERM", "xterm-256color", 1);
        setenv("COLORTERM", "truecolor", 1);
        unsetenv("COLUMNS");
        unsetenv("LINES");
        if (cwd && *cwd && chdir(cwd) < 0)
            (void)!chdir(getenv("HOME") ? getenv("HOME") : "/");
        if (argv) {
            execvp(argv[0], argv);
            fprintf(stderr, "\r\n%s: cannot run %s: %s\r\n\r\nPress Enter to close this window.\r\n", name_, argv[0], strerror(errno));
            char ch;
            while (read(0, &ch, 1) > 0 && ch != '\n' && ch != '\r')
                ;
            _exit(127);
        }
        const char *shell = getenv("SHELL");
        if (!shell || !*shell)
            shell = "/bin/sh";
        const char *base = strrchr(shell, '/');
        char arg0[128];
        snprintf(arg0, sizeof(arg0), "-%s", base ? base + 1 : shell);
        execl(shell, arg0, (char *)NULL);
        execl("/bin/sh", "sh", (char *)NULL);
        _exit(127);
    }
    *child = pid;
    fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
    return m;
}

const struct cell *term_cell_at_view(const struct term *t, int row, int col)
{
    /* row: 0..rows-1 in the visible window, taking scrollback offset into account */
    int src = row - t->view_off;
    if (src >= 0)
        return &t->scr[src].cells[col];
    int back = -src;           /* 1 = newest scrollback line */
    if (back > t->sb_count)
        return NULL;
    int idx = (t->sb_head - back + SCROLLBACK) % SCROLLBACK;
    const struct line *l = &t->sb[idx];
    if (col >= l->cols)
        return NULL;
    return &l->cells[col];
}

bool term_selected(const struct term *t, int row, int col)
{
    bool moving = t->sel_dragging && (t->sel_x0 != t->sel_x1 || t->sel_y0 != t->sel_y1);       /* the selection shows while the button is still down */
    if (!t->sel_active && !moving)
        return false;
    int y0 = t->sel_y0, x0 = t->sel_x0, y1 = t->sel_y1, x1 = t->sel_x1;
    if (y0 > y1 || (y0 == y1 && x0 > x1)) {
        int ty = y0, tx = x0;
        y0 = y1; x0 = x1; y1 = ty; x1 = tx;
    }
    if (row < y0 || row > y1)
        return false;
    if (row == y0 && col < x0)
        return false;
    if (row == y1 && col > x1)
        return false;
    return true;
}

static uint32_t dim(uint32_t c)
{
    return ((c >> 17) & 0x7f) << 16 | ((c >> 9) & 0x7f) << 8 | ((c >> 1) & 0x7f);
}

static uint32_t brighten(uint32_t c)
{
    uint32_t r = LM_MIN(((c >> 16) & 255) + 40, 255u), g = LM_MIN(((c >> 8) & 255) + 40, 255u),
             b = LM_MIN((c & 255) + 40, 255u);
    return r << 16 | g << 8 | b;
}

void term_paint(const struct term *t, uint32_t *px, size_t stride, int left, int top, int cell_w, int ch, bool focused)
{
    for (int row = 0; row < t->rows; row++) {
        for (int col = 0; col < t->cols; col++) {
            const struct cell *c = term_cell_at_view(t, row, col);
            struct cell blank = { ' ', DEFAULT_FG, DEFAULT_BG, 0 };
            if (!c)
                c = &blank;
            int span = 1;
            uint32_t cp = c->cp;
            if (c->attr & ATTR_WIDE) {                          /* (half a wide character, cut by a resize, shows as nothing) */
                const struct cell *r = col + 1 < t->cols ? term_cell_at_view(t, row, col + 1) : NULL;
                if (r && (r->attr & ATTR_CONT))
                    span = 2;
                else
                    cp = ' ';
            }
            uint32_t fg = term_rgb(c->fg), bg = term_rgb(c->bg);
            if (c->attr & ATTR_BOLD)
                fg = brighten(fg);
            if (c->attr & ATTR_DIM)
                fg = dim(fg);
            bool rev = (c->attr & ATTR_REVERSE) != 0;
            bool cursor = t->view_off == 0 && t->cursor_visible && row == t->cy && t->cx >= col && t->cx < col + span;
            if (term_selected(t, row, col) || (span == 2 && term_selected(t, row, col + 1)))
                rev = !rev;
            bool block = cursor && focused && term_scheme && term_scheme->cursor;    /* the scheme's own cursor colour */
            if (cursor && focused && !block)
                rev = !rev;
            if (rev) {
                uint32_t tmp = fg;
                fg = bg;
                bg = tmp;
            }
            if (block) {
                fg = term_rgb(TERM_BG);
                bg = term_scheme->cursor;
            }
            int cw = cell_w * span;
            int x0 = left + col * cell_w, y0 = top + row * ch;       /* the grid is exact in the buffer's own pixels */
            bool bold = (c->attr & ATTR_BOLD) != 0;
            const uint8_t *g = span == 2 ? lm_font_cell_wide(cp, cw, ch, bold)
                                         : lm_font_cell_styled(cp, cw, ch, bold);       /* drawn at the cell's own size, whatever the zoom */
            for (int r = 0; r < ch; r++) {
                uint32_t *dst = px + (size_t)(y0 + r) * stride + (size_t)x0;
                const uint8_t *cov = g + (size_t)r * (size_t)cw;
                for (int x = 0; x < cw; x++)
                    dst[x] = cov[x] == 0 ? bg : cov[x] == 255 ? fg : lm_font_mix(bg, fg, cov[x]);
            }
            if (c->attr & ATTR_UNDERLINE) {
                int thick = LM_MAX(ch / LM_FONT_H, 1), uy = y0 + ch - 2 * thick;
                for (int r = 0; r < thick; r++)
                    for (int x = 0; x < cw; x++)
                        px[(size_t)(uy + r) * stride + (size_t)(x0 + x)] = fg;
            }
            if (cursor && !focused) {
                /* hollow cursor when unfocused */
                for (int x = 0; x < cw; x++) {
                    px[(size_t)y0 * stride + (size_t)(x0 + x)] = term_rgb(DEFAULT_FG);
                    px[(size_t)(y0 + ch - 1) * stride + (size_t)(x0 + x)] = term_rgb(DEFAULT_FG);
                }
                for (int r = 0; r < ch; r++) {
                    px[(size_t)(y0 + r) * stride + (size_t)x0] = term_rgb(DEFAULT_FG);
                    px[(size_t)(y0 + r) * stride + (size_t)(x0 + cw - 1)] = term_rgb(DEFAULT_FG);
                }
            }
            col += span - 1;
        }
    }
}

char *term_selection_text(const struct term *t)
{
    if (!t->sel_active)
        return NULL;
    int y0 = t->sel_y0, x0 = t->sel_x0, y1 = t->sel_y1, x1 = t->sel_x1;
    if (y0 > y1 || (y0 == y1 && x0 > x1)) {
        int ty = y0, tx = x0;
        y0 = y1; x0 = x1; y1 = ty; x1 = tx;
    }
    size_t cap = (size_t)(y1 - y0 + 1) * (size_t)(t->cols * 4 + 2) + 1;
    char *out = malloc(cap), *p = out;
    if (!out)
        return NULL;
    for (int y = y0; y <= y1; y++) {
        int xa = y == y0 ? x0 : 0, xb = y == y1 ? x1 : t->cols - 1;
        char *line_start = p;
        const struct cell *first = xa > 0 ? term_cell_at_view(t, y, xa) : NULL;
        if (first && (first->attr & ATTR_CONT))                 /* it starts on the right half: the whole character */
            xa--;
        for (int x = xa; x <= xb; x++) {
            const struct cell *c = term_cell_at_view(t, y, x);
            if (c && (c->attr & ATTR_CONT))
                continue;
            uint32_t cp = c ? c->cp : ' ';
            if (cp < 0x80) *p++ = (char)cp;
            else if (cp < 0x800) { *p++ = (char)(0xc0 | cp >> 6); *p++ = (char)(0x80 | (cp & 0x3f)); }
            else if (cp < 0x10000) { *p++ = (char)(0xe0 | cp >> 12); *p++ = (char)(0x80 | ((cp >> 6) & 0x3f)); *p++ = (char)(0x80 | (cp & 0x3f)); }
            else { *p++ = (char)(0xf0 | cp >> 18); *p++ = (char)(0x80 | ((cp >> 12) & 0x3f)); *p++ = (char)(0x80 | ((cp >> 6) & 0x3f)); *p++ = (char)(0x80 | (cp & 0x3f)); }
        }
        while (p > line_start && p[-1] == ' ')
            p--;
        if (y != y1)
            *p++ = '\n';
    }
    *p = 0;
    return out;
}

/* Send pasted text to the shell: bracketed when the application asked for it, else with \n as \r like xterm. */
void term_paste(const struct term *t, int fd, const char *buf, size_t len)
{
    if (!len)
        return;
    if (t->bracketed) {
        term_write(fd, "\033[200~", 6);
        term_write(fd, buf, len);
        term_write(fd, "\033[201~", 6);
        return;
    }
    char *tmp = malloc(len);
    if (!tmp)
        return;
    for (size_t i = 0; i < len; i++)
        tmp[i] = buf[i] == '\n' ? '\r' : buf[i];
    term_write(fd, tmp, len);
    free(tmp);
}

bool term_view_key(struct term *t, uint32_t code, uint32_t mods)
{
    bool shift = mods & LM_MOD_SHIFT;
    if (shift && (code == KEY_PAGEUP || code == KEY_PAGEDOWN)) {
        int step = t->rows / 2;
        if (code == KEY_PAGEUP)
            t->view_off = LM_MIN(t->view_off + step, t->sb_count);
        else
            t->view_off = LM_MAX(t->view_off - step, 0);
        return true;
    }
    if (shift && (code == KEY_HOME || code == KEY_END) && !t->alt_active) {
        t->view_off = code == KEY_HOME ? t->sb_count : 0;
        return true;
    }

    return false;
}

int term_key(struct term *t, struct term_io *io, uint32_t code, uint32_t mods)
{
    bool shift = mods & LM_MOD_SHIFT, ctrl = mods & LM_MOD_CTRL, alt = mods & LM_MOD_ALT;
    /* Typing returns the view to the live screen. */
    int did = 0;
    if (t->view_off) {
        t->view_off = 0;
        did |= TERM_KEY_REDRAW;
    }
    if (t->sel_active) {
        t->sel_active = false;
        did |= TERM_KEY_REDRAW;
    }

    const char *seq = NULL;
    char buf[16];
    int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    term_modes_check(io);
    int screen = t->alt_active ? 1 : 0, depth = io->m.kbd_n[screen];
    if (depth && (io->m.kbd[screen][depth - 1] & 1)) {         /* the keyboard protocol: see kbd_command() */
        uint32_t k = code == KEY_ESC ? 27 : 0;
        if (mod > 1 && (code == KEY_ENTER || code == KEY_KPENTER)) k = 13;
        if (mod > 1 && code == KEY_TAB) k = 9;
        if (mod > 1 && code == KEY_BACKSPACE) k = 127;
        if (!k && (ctrl || alt)) {
            uint32_t base = lm_keymap_keysym(code, 0);
            if (base >= 32 && base < 127)
                k = base;
        }
        if (k) {
            if (mod > 1)
                snprintf(buf, sizeof(buf), "\033[%u;%du", k, mod);
            else
                snprintf(buf, sizeof(buf), "\033[%uu", k);
            term_write(io->pty, buf, strlen(buf));
            return did | TERM_KEY_SENT;
        }
    }
    char c1 = t->app_cursor ? 'O' : '[';
    switch (code) {
    case KEY_UP: case KEY_DOWN: case KEY_RIGHT: case KEY_LEFT: case KEY_HOME: case KEY_END: {
        char f = code == KEY_UP ? 'A' : code == KEY_DOWN ? 'B' : code == KEY_RIGHT ? 'C' :
                 code == KEY_LEFT ? 'D' : code == KEY_HOME ? 'H' : 'F';
        if (mod > 1)
            snprintf(buf, sizeof(buf), "\033[1;%d%c", mod, f);
        else
            snprintf(buf, sizeof(buf), "\033%c%c", c1, f);
        seq = buf;
        break;
    }
    case KEY_INSERT: seq = "\033[2~"; break;
    case KEY_DELETE: seq = "\033[3~"; break;
    case KEY_PAGEUP: seq = "\033[5~"; break;
    case KEY_PAGEDOWN: seq = "\033[6~"; break;
    case KEY_BACKSPACE: seq = ctrl ? "\x08" : "\x7f"; break;
    case KEY_TAB: seq = shift ? "\033[Z" : "\t"; break;
    case KEY_ENTER: case KEY_KPENTER: seq = "\r"; break;
    case KEY_ESC: seq = "\033"; break;
    default:
        if (code >= KEY_F1 && code <= KEY_F10) {
            static const char *fk[] = { "\033OP", "\033OQ", "\033OR", "\033OS", "\033[15~", "\033[17~",
                                        "\033[18~", "\033[19~", "\033[20~", "\033[21~" };
            seq = fk[code - KEY_F1];
        } else if (code == KEY_F11) seq = "\033[23~";
        else if (code == KEY_F12) seq = "\033[24~";
    }
    if (seq) {
        if (alt && seq[0] != '\033')
            term_write(io->pty, "\033", 1);
        term_write(io->pty, seq, strlen(seq));
        return did | TERM_KEY_SENT;
    }

    uint32_t ks = lm_keymap_keysym(code, mods);
    if (!ks)
        return did;
    if (ctrl) {
        uint32_t base = lm_keymap_keysym(code, 0);
        char ch = 0;
        if (base >= 'a' && base <= 'z') ch = (char)(base - 'a' + 1);
        else if (base == '[' ) ch = 0x1b;
        else if (base == '\\') ch = 0x1c;
        else if (base == ']') ch = 0x1d;
        else if (base == '6' || base == '^') ch = 0x1e;
        else if (base == '-' || base == '/') ch = 0x1f;
        else if (base == '2' || base == ' ') ch = 0;
        else if (base == '8') ch = 0x7f;
        if (ch != 0 || base == ' ' || base == '2') {
            if (alt)
                term_write(io->pty, "\033", 1);
            term_write(io->pty, &ch, 1);
            return did | TERM_KEY_SENT;
        }
    }
    char txt[8];
    int n = lm_keysym_to_utf8(ks, txt);
    if (n > 0) {
        if (alt)
            term_write(io->pty, "\033", 1);
        term_write(io->pty, txt, (size_t)n);
        did |= TERM_KEY_SENT;
    }
    return did;
}

/* The wheel, for a program that watches the mouse (it scrolls its own view): one button 64 / 65 report per notch at the pointer's cell.
 * Clicks and drags stay with the terminal (selection). */
void term_wheel(struct term_io *io, double *acc, double travel, int col, int row, uint32_t mods)
{
    *acc += travel;
    while ((*acc) >= 15.0 || (*acc) <= -15.0) {
        bool down = (*acc) > 0;
        (*acc) -= down ? 15.0 : -15.0;
        int b = (down ? 65 : 64) + ((mods & LM_MOD_ALT) ? 8 : 0);
        char buf[32];
        if (io->m.mouse & MOUSE_SGR) {
            int l = snprintf(buf, sizeof(buf), "\033[<%d;%d;%dM", b, col + 1, row + 1);
            term_write(io->pty, buf, (size_t)l);
        } else {                                        /* the old form: three bytes, each 32 more than its value */
            memcpy(buf, "\033[M", 3);
            buf[3] = (char)(32 + b);
            buf[4] = (char)(32 + LM_MIN(col + 1, 223));
            buf[5] = (char)(32 + LM_MIN(row + 1, 223));
            term_write(io->pty, buf, 6);
        }
    }
}
