/* termpanel.c - see termpanel.h. */
#include <errno.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <linux/input-event-codes.h>

#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "termcore.h"
#include "termpanel.h"
#include "theme.h"
#include "util.h"

#define PAD 3
#define FOLLOW_WAIT 150                 /* ms a folder has to stay before the shell is taken there (walking through folders types one cd) */

struct termpanel {
    struct term t;
    struct term_io io;
    pid_t pid;
    bool running;
    int zoom;
    int x, y, w, h;                     /* the panel; the grid starts TP_HEAD down */
    int cols, rows;                     /* what fits */
    char title[128];
    /* following */
    char want[PATH_MAX], sent[PATH_MAX];        /* the folder the program shows; the one the shell was last started in or sent to */
    int64_t want_ms;
    bool want_new, typed;               /* the wait for `want` has not begun yet; something is on the shell's line */
    /* the mouse */
    bool selecting, bar_drag;
    int bar_grab;
    double wheel_acc;
    /* the grid's picture, in buffer pixels */
    uint32_t *img;
    size_t img_cap;
};

static int cell_w(const struct termpanel *p) { return LM_MAX((p->zoom * LM_FONT_W + 50) / 100, 1); }
static int cell_h(const struct termpanel *p) { return LM_MAX((p->zoom * LM_FONT_H + 50) / 100, 1); }
static int bar_w(void) { return lm_metrics.scrollbar_width; }
static int grid_y(const struct termpanel *p) { return p->y + TP_HEAD; }
static int grid_h(const struct termpanel *p) { return LM_MAX(p->h - TP_HEAD, 0); }

static void set_title(struct term_io *io, const char *s)
{
    struct termpanel *p = (struct termpanel *)(void *)((char *)io - offsetof(struct termpanel, io));
    snprintf(p->title, sizeof(p->title), "%s", s);
    for (char *c = p->title; *c; c++)
        if ((unsigned char)*c < 32 || *c == 127)
            *c = ' ';
}

struct termpanel *tp_new(void)
{
    struct termpanel *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    p->io.pty = -1;
    p->zoom = 100;
    p->cols = 80;
    p->rows = 10;
    return p;
}

bool tp_running(const struct termpanel *p) { return p && p->running; }
int tp_fd(const struct termpanel *p) { return tp_running(p) ? p->io.pty : -1; }
int tp_zoom(const struct termpanel *p) { return p->zoom; }
bool tp_dragging(const struct termpanel *p) { return p && (p->selecting || p->bar_drag); }

static void tell_size(struct termpanel *p)
{
    if (!p->running)
        return;
    struct winsize ws = { .ws_row = (unsigned short)p->t.rows, .ws_col = (unsigned short)p->t.cols,
                          .ws_xpixel = (unsigned short)(p->t.cols * cell_w(p)), .ws_ypixel = (unsigned short)(p->t.rows * cell_h(p)) };
    ioctl(p->io.pty, TIOCSWINSZ, &ws);
}

bool tp_start(struct termpanel *p, const char *dir)
{
    if (p->running)
        return true;
    memset(&p->io, 0, sizeof(p->io));
    p->io.title = set_title;
    term_init(&p->t, p->cols, p->rows);
    p->pid = 0;
    p->io.pty = term_spawn("terminal", p->cols, p->rows, NULL, dir, &p->pid);
    if (p->io.pty < 0) {
        term_free(&p->t);
        return false;
    }
    p->running = true;
    p->title[0] = 0;
    p->typed = p->selecting = p->bar_drag = false;
    snprintf(p->sent, sizeof(p->sent), "%s", dir ? dir : "");
    snprintf(p->want, sizeof(p->want), "%s", p->sent);
    p->want_new = false;
    tell_size(p);
    return true;
}

void tp_stop(struct termpanel *p)
{
    if (!p || !p->running)
        return;
    close(p->io.pty);
    p->io.pty = -1;
    if (p->pid > 0 && kill(p->pid, 0) == 0)
        kill(p->pid, SIGHUP);
    p->pid = 0;
    term_free(&p->t);
    p->running = p->selecting = p->bar_drag = false;
}

bool tp_read(struct termpanel *p, bool *changed)
{
    if (!tp_running(p))
        return true;
    unsigned char buf[16384];
    for (int i = 0; i < 64; i++) {                                      /* (a flood does not keep the window from its own work) */
        ssize_t n = read(p->io.pty, buf, sizeof(buf));
        if (n > 0) {
            term_feed(&p->t, &p->io, buf, (size_t)n);
            *changed = true;
            continue;
        }
        if (n == 0 || (errno != EAGAIN && errno != EINTR)) {
            tp_stop(p);
            *changed = true;
            return false;
        }
        break;
    }
    if (p->pid > 0 && kill(p->pid, 0) < 0 && errno == ESRCH) {          /* the shell is gone but something it left behind holds the terminal */
        tp_stop(p);
        *changed = true;
        return false;
    }
    return true;
}

static void fit(struct termpanel *p)
{
    p->cols = LM_CLAMP((p->w - 2 * PAD - bar_w()) / cell_w(p), 8, 500);
    p->rows = LM_CLAMP((grid_h(p) - 2 * PAD) / cell_h(p), 2, 200);
    if (p->running && (p->cols != p->t.cols || p->rows != p->t.rows)) {
        term_resize(&p->t, p->cols, p->rows);
        tell_size(p);
    }
}

void tp_place(struct termpanel *p, int x, int y, int w, int h)
{
    p->x = x;
    p->y = y;
    p->w = w;
    p->h = h;
    fit(p);
}

void tp_set_zoom(struct termpanel *p, int percent)
{
    p->zoom = LM_CLAMP(percent, 60, 300);
    if (p->w > 0)
        fit(p);
}

/* ---- the picture ---------------------------------------------------------------------------------------------------------- */

static bool bar_active(const struct termpanel *p) { return p->running && p->t.sb_count > 0 && !p->t.alt_active; }

static void bar_thumb(const struct termpanel *p, int *ty, int *th)
{
    int track = LM_MAX(grid_h(p), 1), total = LM_MAX(p->t.sb_count + p->t.rows, 1);
    *th = LM_CLAMP(track * p->t.rows / total, LM_MIN(24, track), track);
    *ty = grid_y(p) + (track - *th) * (p->t.sb_count - p->t.view_off) / LM_MAX(p->t.sb_count, 1);
}

void tp_paint(struct termpanel *p, struct wlwin *w, bool focused)
{
    if (p->w <= 0 || p->h <= 0)
        return;
    wlwin_fill(w, p->x, p->y, p->w, TP_HEAD, lm_theme.bar);
    wlwin_fill(w, p->x, p->y, p->w, focused ? 2 : 1, focused ? lm_theme.accent : lm_theme.control);
    int ty = p->y + (TP_HEAD - LM_FONT_H) / 2 + 1;
    wlwin_text(w, p->x + 8, ty, "Terminal", 1, focused ? lm_theme.bar_text_bright : lm_theme.bar_text, 0);
    int tx = p->x + 8 + lm_font_text_width("Terminal") + 14, room = p->x + p->w - 28 - tx;
    bool waiting = p->running && strcmp(p->want, p->sent) && p->typed;
    if (room > 40)
        wlwin_text(w, tx, ty, waiting ? "follows the folder after Enter (there is text on the line)" : p->title, 1, waiting ? lm_theme.accent : lm_theme.muted, room);
    wlwin_text(w, p->x + p->w - 18, ty, "x", 1, lm_theme.muted, 0);

    int gh = grid_h(p), k = wlwin_scale(w);
    if (gh <= 0)
        return;
    int pw = p->w * k, ph = gh * k;
    size_t need = (size_t)pw * (size_t)ph;
    if (need > p->img_cap) {
        free(p->img);
        p->img = malloc(need * 4);
        p->img_cap = p->img ? need : 0;
        if (!p->img)
            return;
    }
    for (size_t i = 0; i < need; i++)
        p->img[i] = lm_theme.background;
    if (p->running && p->cols * cell_w(p) + 2 * PAD <= p->w && p->rows * cell_h(p) + 2 * PAD <= gh)
        term_paint(&p->t, p->img, (size_t)pw, PAD * k, PAD * k, cell_w(p) * k, cell_h(p) * k, focused);
    wlwin_blit_px(w, p->x, grid_y(p), p->img, pw, ph, pw, p->x, grid_y(p), p->w, gh);
    wlwin_fill(w, p->x + p->w - bar_w(), grid_y(p), bar_w(), gh, lm_theme.bar);
    if (bar_active(p)) {
        int by, bh;
        bar_thumb(p, &by, &bh);
        wlwin_fill(w, p->x + p->w - bar_w() + 2, by + 1, bar_w() - 4, bh - 2, p->bar_drag ? lm_theme.button_hover : lm_theme.control);
    }
}

/* ---- keys and text -------------------------------------------------------------------------------------------------------- */

static bool at_prompt(const struct termpanel *p)
{
    return p->running && tcgetpgrp(p->io.pty) == p->pid && !p->t.alt_active;
}

bool tp_key(struct termpanel *p, uint32_t code, uint32_t mods)
{
    if (!tp_running(p))
        return false;
    if (term_view_key(&p->t, code, mods))
        return true;
    bool shell = at_prompt(p);                                          /* (looked at before the key goes: Enter starts a program) */
    int did = term_key(&p->t, &p->io, code, mods);
    if (did & TERM_KEY_SENT) {
        bool ctrl = mods & LM_MOD_CTRL;
        if (code == KEY_ENTER || code == KEY_KPENTER || (ctrl && code == KEY_C)) {
            p->typed = false;
            p->want_new = true;                                         /* the command gets a moment before the shell is looked at */
        } else if (shell && !(ctrl && code == KEY_L)) {
            p->typed = true;
        }
    }
    return (did & TERM_KEY_REDRAW) != 0;
}

void tp_paste(struct termpanel *p, const char *text, size_t len)
{
    if (!tp_running(p) || !len)
        return;
    bool shell = at_prompt(p);
    bool ends = !p->t.bracketed && (text[len - 1] == '\n' || text[len - 1] == '\r');
    term_paste(&p->t, p->io.pty, text, len);
    if (ends) {
        p->typed = false;
        p->want_new = true;
    } else if (shell) {
        p->typed = true;
    }
}

char *tp_selection(const struct termpanel *p) { return tp_running(p) ? term_selection_text(&p->t) : NULL; }
bool tp_has_selection(const struct termpanel *p) { return tp_running(p) && p->t.sel_active; }

/* ---- the mouse ------------------------------------------------------------------------------------------------------------ */

int tp_hit(const struct termpanel *p, int x, int y)
{
    if (!p || p->h <= 0 || x < p->x || x >= p->x + p->w || y < p->y || y >= p->y + p->h)
        return TP_OUT;
    if (y < grid_y(p))
        return x >= p->x + p->w - 28 ? TP_CLOSE : TP_TITLE;
    return x >= p->x + p->w - bar_w() ? TP_BAR : TP_GRID;
}

static void cell_at(const struct termpanel *p, int x, int y, int *col, int *row)
{
    *col = LM_CLAMP((x - p->x - PAD) / cell_w(p), 0, p->t.cols - 1);
    *row = LM_CLAMP((y - grid_y(p) - PAD) / cell_h(p), 0, p->t.rows - 1);
}

void tp_press(struct termpanel *p, int x, int y)
{
    if (!tp_running(p))
        return;
    struct term *t = &p->t;
    if (tp_hit(p, x, y) == TP_BAR) {
        if (!bar_active(p))
            return;
        int ty, th;
        bar_thumb(p, &ty, &th);
        if (y >= ty && y < ty + th) {
            p->bar_drag = true;
            p->bar_grab = y - ty;
        } else {
            int page = LM_MAX(t->rows - 1, 1);
            t->view_off = LM_CLAMP(t->view_off + (y < ty ? page : -page), 0, t->sb_count);
        }
        return;
    }
    cell_at(p, x, y, &t->sel_x0, &t->sel_y0);
    t->sel_x1 = t->sel_x0;
    t->sel_y1 = t->sel_y0;
    t->sel_dragging = p->selecting = true;
    t->sel_active = false;
}

void tp_motion(struct termpanel *p, int x, int y)
{
    if (!tp_running(p))
        return;
    if (p->bar_drag) {
        int ty, th;
        bar_thumb(p, &ty, &th);
        int room = LM_MAX(grid_h(p) - th, 1), pos = LM_CLAMP(y - p->bar_grab - grid_y(p), 0, room);
        p->t.view_off = LM_CLAMP(p->t.sb_count - pos * p->t.sb_count / room, 0, p->t.sb_count);
    } else if (p->selecting) {
        cell_at(p, x, y, &p->t.sel_x1, &p->t.sel_y1);
    }
}

char *tp_release(struct termpanel *p)
{
    if (!tp_running(p))
        return NULL;
    p->bar_drag = false;
    if (!p->selecting)
        return NULL;
    p->selecting = false;
    struct term *t = &p->t;
    t->sel_dragging = false;
    t->sel_active = t->sel_x0 != t->sel_x1 || t->sel_y0 != t->sel_y1;
    return t->sel_active ? term_selection_text(t) : NULL;
}

void tp_wheel(struct termpanel *p, double travel, int x, int y, uint32_t mods)
{
    if (!tp_running(p) || travel == 0)
        return;
    struct term *t = &p->t;
    term_modes_check(&p->io);
    if ((p->io.m.mouse & MOUSE_ON) && !(mods & LM_MOD_SHIFT)) {         /* a program that watches the mouse scrolls its own view */
        int col, row;
        cell_at(p, x, y, &col, &row);
        term_wheel(&p->io, &p->wheel_acc, travel, col, row, mods);
    } else if (!t->alt_active) {
        int lines = (int)(travel / 15.0 * 3.0);
        if (!lines)
            lines = travel > 0 ? 1 : -1;
        t->view_off = LM_CLAMP(t->view_off - lines, 0, t->sb_count);
    } else {
        const char *s = travel > 0 ? "\033[B\033[B\033[B" : "\033[A\033[A\033[A";
        term_write(p->io.pty, s, strlen(s));
    }
}

/* ---- following the folder ------------------------------------------------------------------------------------------------- */

/* UTF-8 without control characters: nothing a shell's line editor could take for a key. */
static bool typable(const char *s)
{
    const unsigned char *c = (const unsigned char *)s;
    while (*c) {
        if (*c < 32 || *c == 127)
            return false;
        int more = *c < 0x80 ? 0 : (*c & 0xe0) == 0xc0 && *c >= 0xc2 ? 1 : (*c & 0xf0) == 0xe0 ? 2 : (*c & 0xf8) == 0xf0 && *c <= 0xf4 ? 3 : -1;
        if (more < 0)
            return false;
        uint32_t cp = more ? *c & (0x3f >> more) : *c;
        for (c++; more; more--, c++) {
            if ((*c & 0xc0) != 0x80)
                return false;
            cp = cp << 6 | (*c & 0x3f);
        }
        if (cp >= 0x80 && cp < 0xa0)                                    /* (the C1 controls) */
            return false;
    }
    return true;
}

/* The `cd` line for `dir`, in single quotes; false when it does not fit. */
static bool cd_line(const char *dir, char *out, size_t n)
{
    size_t k = (size_t)snprintf(out, n, "\005\025 cd -- '");
    for (const char *c = dir; *c; c++) {
        if (k + 8 >= n)
            return false;
        if (*c == '\'') {
            memcpy(out + k, "'\\''", 4);
            k += 4;
        } else {
            out[k++] = *c;
        }
    }
    if (k + 3 >= n)
        return false;
    memcpy(out + k, "'\r", 3);
    return true;
}

void tp_follow(struct termpanel *p, const char *dir)
{
    if (!tp_running(p) || !strcmp(p->want, dir))
        return;
    snprintf(p->want, sizeof(p->want), "%s", dir);
    p->want_new = true;
}

bool tp_tick(struct termpanel *p, int64_t now)
{
    if (!tp_running(p) || !strcmp(p->want, p->sent))
        return false;
    if (p->want_new) {
        p->want_new = false;
        p->want_ms = now;
    }
    if (now - p->want_ms < FOLLOW_WAIT || p->typed || !at_prompt(p))
        return true;
    struct stat st;
    char real[PATH_MAX], link[64], cwd[PATH_MAX];
    snprintf(link, sizeof(link), "/proc/%d/cwd", (int)p->pid);
    ssize_t k = readlink(link, cwd, sizeof(cwd) - 1);
    cwd[k > 0 ? k : 0] = 0;
    if (typable(p->want) && stat(p->want, &st) == 0 && S_ISDIR(st.st_mode) && realpath(p->want, real) && strcmp(real, cwd)) {
        static char line[4 * PATH_MAX + 32];
        if (cd_line(p->want, line, sizeof(line))) {
            term_write(p->io.pty, line, strlen(line));
            p->t.view_off = 0;
        }
    }
    snprintf(p->sent, sizeof(p->sent), "%s", p->want);                  /* (also when it cannot be: it is not tried for ever) */
    return false;
}

/* ---- the tests ------------------------------------------------------------------------------------------------------------ */

static size_t put_utf8(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    int n = cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (int i = n - 1; i > 0; i--, cp >>= 6)
        out[i] = (char)(0x80 | (cp & 0x3f));
    out[0] = (char)((0xff << (8 - n)) | cp);
    return (size_t)n;
}

void tp_dump(const struct termpanel *p, FILE *f)
{
    if (!tp_running(p))
        return;
    char link[64], cwd[PATH_MAX];
    snprintf(link, sizeof(link), "/proc/%d/cwd", (int)p->pid);
    ssize_t k = readlink(link, cwd, sizeof(cwd) - 1);
    cwd[k > 0 ? k : 0] = 0;
    fprintf(f, "termrect %d %d %d %d cols=%d rows=%d zoom=%d typed=%d\n", p->x, p->y, p->w, p->h, p->t.cols, p->t.rows, p->zoom, p->typed ? 1 : 0);
    fprintf(f, "termcwd %s\n", cwd);
    for (int row = 0; row < p->t.rows; row++) {
        char text[2048];
        size_t n = 0;
        for (int col = 0; col < p->t.cols && n + 5 < sizeof(text); col++) {
            const struct cell *c = term_cell_at_view(&p->t, row, col);
            if (c && (c->attr & ATTR_CONT))
                continue;
            n += put_utf8(c ? c->cp : ' ', text + n);
        }
        while (n && text[n - 1] == ' ')
            n--;
        if (n)
            fprintf(f, "termline %d %.*s\n", row, (int)n, text);
    }
}
