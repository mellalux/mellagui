/*
 * wlarea.c - the multi-line text area (wlarea.h says how it is used).
 */
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "keymap.h"
#include "wlarea.h"
#include "wlclip.h"
#include "wlwin.h"

#define LH (LM_FONT_H + 4)

void wlarea_init(struct wlarea *a)
{
    memset(a, 0, sizeof(*a));
    a->want_x = -1;
    a->max = 1u << 20;
}

void wlarea_free(struct wlarea *a)
{
    free(a->text);
    free(a->ln);
    memset(a, 0, sizeof(*a));
}

static bool room(struct wlarea *a, size_t more)
{
    if (a->len + more + 1 <= a->cap)
        return true;
    size_t nc = a->cap ? a->cap : 256;
    while (nc < a->len + more + 1)
        nc *= 2;
    char *nt = realloc(a->text, nc);
    if (!nt)
        return false;
    a->text = nt;
    a->cap = nc;
    return true;
}

void wlarea_set(struct wlarea *a, const char *text)
{
    size_t n = strlen(text);
    a->len = 0;
    if (room(a, n)) {
        memcpy(a->text, text, n);
        a->len = n;
        a->text[n] = 0;
    } else if (a->text) {
        a->text[0] = 0;
    }
    a->cur = a->len;
    a->top = 0;
    a->want_x = -1;
    a->lw = 0;
}

/* The width in pixels of text[from, to) (a line is short: a copy on the stack). */
static int span_w(const char *t, size_t from, size_t to)
{
    char tmp[1100];
    size_t n = to > from ? to - from : 0;
    if (n > sizeof(tmp) - 1)
        n = sizeof(tmp) - 1;
    memcpy(tmp, t + from, n);
    tmp[n] = 0;
    return lm_font_text_width(tmp);
}

static void layout(struct wlarea *a, int width)
{
    if (a->lw == width && a->ln)
        return;
    a->lw = width;
    a->nln = 0;
    const char *t = a->text ? a->text : "";
    size_t n = a->len, p = 0;
    while (p <= n) {
        size_t e = p;
        while (e < n && t[e] != '\n')
            e++;
        size_t q = p;
        do {
            size_t rest = e - q;
            size_t fit = rest;
            if (rest) {
                char tmp[1024];
                size_t take = rest < sizeof(tmp) - 1 ? rest : sizeof(tmp) - 1;
                while (take && take < rest && ((unsigned char)t[q + take] & 0xc0) == 0x80)
                    take--;
                memcpy(tmp, t + q, take);
                tmp[take] = 0;
                int f = lm_font_fit(tmp, width);
                fit = f <= 0 ? 1 : (size_t)f;
                if (fit < rest) {                               /* back to the last blank, when there is one */
                    size_t b = fit;
                    while (b > 0 && t[q + b - 1] != ' ')
                        b--;
                    if (b > 0)
                        fit = b;
                }
            }
            if (a->nln == a->lcap) {
                int nc = a->lcap ? a->lcap * 2 : 128;
                struct wlarea_line *nl = realloc(a->ln, sizeof(*nl) * (size_t)nc);
                if (!nl)
                    return;
                a->ln = nl;
                a->lcap = nc;
            }
            size_t len = fit;
            size_t nx = q + fit;
            bool last = nx >= e;
            while (!last && len > 0 && t[q + len - 1] == ' ')    /* (spaces typed at the end of a line stay: the caret moves over them) */
                len--;
            if (last)
                nx = e < n ? e + 1 : e + 1;                     /* past the line end (or the end of the text) */
            a->ln[a->nln++] = (struct wlarea_line){ (int)q, (int)len, (int)nx };
            q += fit;
            if (!last)
                while (q < e && t[q] == ' ')
                    q++;
            if (a->nln > 100000)
                return;
            if (last)
                break;
        } while (q < e);
        p = e + 1;
    }
}

int wlarea_lines(struct wlarea *a, int width)
{
    layout(a, width);
    return a->nln;
}

/* The line the byte `pos` is on. */
static int line_of(const struct wlarea *a, size_t pos)
{
    int li = 0;
    for (int i = 0; i < a->nln; i++) {
        if ((size_t)a->ln[i].off <= pos)
            li = i;
        else
            break;
    }
    return li;
}

static int caret_x(const struct wlarea *a, int li)
{
    size_t off = (size_t)a->ln[li].off;
    int x = span_w(a->text ? a->text : "", off, a->cur < off ? off : a->cur);
    return x > a->lw ? a->lw : x;                       /* (the blanks where a line was wrapped hang past its end) */
}

static void keep_in_view(struct wlarea *a, int width, int visible)
{
    layout(a, width);
    if (visible < 1)
        visible = 1;
    int li = line_of(a, a->cur);
    if (li < a->top)
        a->top = li;
    else if (li >= a->top + visible)
        a->top = li - visible + 1;
    int maxtop = a->nln > visible ? a->nln - visible : 0;
    if (a->top > maxtop)
        a->top = maxtop;
    if (a->top < 0)
        a->top = 0;
}

static size_t prev_char(const char *t, size_t p)
{
    if (!p)
        return 0;
    p--;
    while (p && ((unsigned char)t[p] & 0xc0) == 0x80)
        p--;
    return p;
}

static size_t next_char(const char *t, size_t n, size_t p)
{
    if (p >= n)
        return n;
    p++;
    while (p < n && ((unsigned char)t[p] & 0xc0) == 0x80)
        p++;
    return p;
}

static void insert(struct wlarea *a, const char *s, size_t n)
{
    if (!n || a->len + n > a->max || !room(a, n))
        return;
    memmove(a->text + a->cur + n, a->text + a->cur, a->len - a->cur + 1);
    memcpy(a->text + a->cur, s, n);
    a->len += n;
    a->cur += n;
    a->lw = 0;
    a->want_x = -1;
}

static void erase(struct wlarea *a, size_t from, size_t to)
{
    if (to <= from || !a->text)
        return;
    memmove(a->text + from, a->text + to, a->len - to + 1);
    a->len -= to - from;
    a->cur = from;
    a->lw = 0;
    a->want_x = -1;
}

/* The byte on line `li` nearest to the pixel column x. */
static size_t at_x(const struct wlarea *a, int li, int x)
{
    const struct wlarea_line *l = &a->ln[li];
    char tmp[1100];
    size_t n = (size_t)l->len < sizeof(tmp) - 1 ? (size_t)l->len : sizeof(tmp) - 1;
    memcpy(tmp, (a->text ? a->text : "") + l->off, n);
    tmp[n] = 0;
    int f = lm_font_fit(tmp, x + 1);                            /* (the character the column is in) */
    size_t p = (size_t)f > n ? n : (size_t)f;
    if (p < n) {                                                /* nearer to the next edge? */
        size_t nx = next_char(tmp, n, p);
        if (span_w(tmp, p, nx) / 2 + span_w(tmp, 0, p) < x)
            p = nx;
    }
    return (size_t)l->off + p;
}

bool wlarea_key(struct wlarea *a, struct wlclip *clip, uint32_t ks, uint32_t mods, int width, int visible)
{
    layout(a, width);
    const char *t = a->text ? a->text : "";
    bool ctrl = (mods & LM_MOD_CTRL) != 0;
    int li = a->nln ? line_of(a, a->cur) : 0;
    bool handled = true, vertical = false;
    if (ctrl && (ks == 'v' || ks == 'V')) {
        size_t n = 0;
        char *p = clip ? wlclip_paste(clip, &n) : NULL;
        if (p) {
            size_t o = 0;
            for (size_t i = 0; i < n; i++)
                if (p[i] != '\r' && ((unsigned char)p[i] >= 0x20 || p[i] == '\n' || p[i] == '\t'))
                    p[o++] = p[i];
            insert(a, p, o);
            free(p);
        }
    } else if (ctrl && (ks == 'c' || ks == 'C')) {
        if (clip && a->len)
            wlclip_copy(clip, t);
    } else if (ctrl && (ks == 'x' || ks == 'X')) {
        if (clip && a->len) {
            wlclip_copy(clip, t);
            erase(a, 0, a->len);
        }
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        insert(a, "\n", 1);
    } else if (ks == LM_KS_BackSpace) {
        erase(a, prev_char(t, a->cur), a->cur);
    } else if (ks == LM_KS_Delete) {
        erase(a, a->cur, next_char(t, a->len, a->cur));
    } else if (ks == LM_KS_Left) {
        a->cur = prev_char(t, a->cur);
        a->want_x = -1;
    } else if (ks == LM_KS_Right) {
        a->cur = next_char(t, a->len, a->cur);
        a->want_x = -1;
    } else if (ks == LM_KS_Home) {
        a->cur = ctrl ? 0 : (size_t)a->ln[li].off;
        a->want_x = -1;
    } else if (ks == LM_KS_End) {
        a->cur = ctrl ? a->len : (size_t)(a->ln[li].off + a->ln[li].len);
        a->want_x = -1;
    } else if (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        int step = ks == LM_KS_Up ? -1 : ks == LM_KS_Down ? 1 : ks == LM_KS_Page_Up ? -(visible > 1 ? visible - 1 : 1) : (visible > 1 ? visible - 1 : 1);
        int to = li + step;
        if (to < 0)
            to = 0;
        if (to >= a->nln)
            to = a->nln - 1;
        if (a->want_x < 0)
            a->want_x = caret_x(a, li);
        if (to == li && step < 0)
            a->cur = 0;
        else if (to == li && step > 0)
            a->cur = a->len;
        else
            a->cur = at_x(a, to, a->want_x);
        vertical = true;
    } else if (!ctrl && ks >= 0x20 && ks != 0x7f && !(ks >= 0xff00 && ks < 0xffff) && !(ks >= 0xfe00 && ks < 0xff00)) {
        char u[8];
        int l = lm_keysym_to_utf8(ks, u);
        if (l > 0)
            insert(a, u, (size_t)l);
        else
            handled = false;
    } else if (!ctrl && ks == LM_KS_Tab) {
        handled = false;
    } else {
        handled = false;
    }
    if (handled) {
        if (!vertical)
            a->want_x = a->want_x;                              /* (typing and the horizontal keys reset it above) */
        keep_in_view(a, width, visible);
    }
    return handled;
}

void wlarea_click(struct wlarea *a, int rx, int ry, int width)
{
    layout(a, width);
    if (!a->nln)
        return;
    int li = a->top + (ry < 0 ? 0 : ry / LH);
    if (li >= a->nln)
        li = a->nln - 1;
    a->cur = at_x(a, li, rx < 0 ? 0 : rx);
    a->want_x = -1;
}

void wlarea_wheel(struct wlarea *a, int lines, int width, int visible)
{
    layout(a, width);
    int maxtop = a->nln > visible ? a->nln - visible : 0;
    a->top += lines;
    if (a->top > maxtop)
        a->top = maxtop;
    if (a->top < 0)
        a->top = 0;
}

void wlarea_paint(struct wlarea *a, struct wlwin *w, int x, int y, int bw, int bh, bool focus, uint32_t fg, uint32_t caret)
{
    layout(a, bw);
    int vis = bh / LH;
    int maxtop = a->nln > vis ? a->nln - vis : 0;                       /* (only clamped: scrolling away from the caret is allowed) */
    if (a->top > maxtop)
        a->top = maxtop;
    if (a->top < 0)
        a->top = 0;
    const char *t = a->text ? a->text : "";
    int cli = a->nln ? line_of(a, a->cur) : 0;
    for (int i = a->top; i < a->nln && i < a->top + vis; i++) {
        int yy = y + (i - a->top) * LH;
        const struct wlarea_line *l = &a->ln[i];
        if (l->len > 0) {
            char tmp[1100];
            size_t n = (size_t)l->len < sizeof(tmp) - 1 ? (size_t)l->len : sizeof(tmp) - 1;
            memcpy(tmp, t + l->off, n);
            tmp[n] = 0;
            wlwin_text(w, x, yy + 2, tmp, 1, fg, bw + 4);
        }
        if (focus && i == cli)
            wlwin_fill(w, x + caret_x(a, i), yy + 1, 2, LM_FONT_H + 2, caret);
    }
}
