/*
 * mellagui-stocks - shares, funds and crypto: the list you watch with the day's curves, a chart of one of them (a day .. five years), your holdings and
 * what they are worth in euros, searching for a name. The prices are Yahoo Finance's (stocks.h says how); the desktop card is `mellagui-gadget stocks`
 * and the rail's Card button puts it there and takes it away.
 *
 *   mellagui-stocks [--size WxH] [--view list|portfolio]
 *   mellagui-stocks --selftest            the parsers, the list and the alerts (stocks.c)
 *   mellagui-stocks --alerts              the price alerts' process without a window (stocks.h says how it runs)
 *
 * Keys: 1 the list, 2 the holdings, A / Ctrl+F add, H the holding of the chosen one, B its price alerts, Delete remove (Ctrl+Z puts it back), Up / Down choose,
 * Ctrl+Up / Down (or a drag of its row) move it in the list, Left / Right the chart's range, C the card, F5 or Ctrl+R fetch again, F1 help, Ctrl+Q.
 * $MELLAGUI_STOCKS_DUMP=FILE writes the state after every paint (tests).
 */
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "deskcard.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "stocks.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"
#include "../src/lang.h"

#define STAT_H 28
#define PAD 16
#define ROW_H 54
#define HEAD_H 44
#define FOUND_H 40

enum view { V_LIST, V_PORT, V_COUNT };
enum { B_LIST, B_PORT, B_ADD, B_CARD, B_REFRESH, B_HELP, B_COUNT };
enum prompt { P_NONE, P_ADD, P_HOLD, P_HELP, P_ALERT };

struct box { int x, y, w, h; };

struct app {
    struct wlwin win;
    struct wlclip clip;
    struct stocks st;
    enum view view;
    enum prompt prompt;
    int hover;                          /* the rail's button under the pointer */
    struct wlrail_anim ran;
    double px, py;
    bool has_pointer;
    int sel;                            /* the chosen row of the list */
    int range;
    int ltop;                           /* the list's first row (rows) */
    int ptop;                           /* the holdings' first row */
    int lsb_grab, psb_grab, fsb_grab;
    int chart_hover;                    /* the chart's point under the pointer, -1 */
    struct box chart_box;
    struct box rbtn[ST_RANGES];
    struct box curbtn[2];               /* the Holdings view's EUR / USD: the currency of the totals */
    struct box dbtn[3];                 /* the detail's Holding..., Remove and Alerts... */
    int dbtn_hover;
    int rdrag;                          /* the row held by the pointer (-1 none); past 6 px it is dragged to another place */
    bool rdrag_moved;
    double rdrag_y0;
    int list_px;                        /* the width the watchlist was dragged to (0: its share of the window); kept in stocks-window.conf */
    bool split_drag;
    uint32_t div_click_ms;              /* the last press on the divider (a double click puts it back) */
    char msg[200];
    int64_t msg_ms;
    /* the add card */
    char query[64];
    int64_t query_ms;                   /* when it was typed (the search waits for a pause) */
    int fsel, ftop, fc_hover, fc_down;
    /* the holding card */
    char qty[32], cost[32];
    int focus;                          /* 0 the quantity, 1 the price */
    int hc_hover, hc_down;
    /* the alerts card */
    char al[ST_ALERTS][32];             /* above, below, move */
    int afocus, ac_hover, ac_down;
    /* help */
    struct wlhelp help;
    int help_hover, help_down;
    /* undo of a remove */
    struct st_item removed;
    int removed_at;
    bool card_on;
    int64_t card_checked;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

static bool in_box(struct box b, double x, double y)
{
    return x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h;
}

static uint32_t up_colour(void) { return lm_theme.btn_green; }
static uint32_t down_colour(void) { return lm_theme.btn_red; }

static uint32_t change_colour(double d)
{
    return !isfinite(d) || fabs(d) < 1e-12 ? lm_theme.text_dim : d > 0 ? up_colour() : down_colour();
}

static const char *sel_sym(const struct app *a)
{
    return a->sel >= 0 && a->sel < a->st.n ? a->st.item[a->sel].sym : NULL;
}

/* "+1.23%" */
static void pct_text(double p, char *out, size_t n)
{
    if (!isfinite(p))
        snprintf(out, n, "-");
    else
        snprintf(out, n, "%+.2f%%", p);
}

/* An amount with groups and the sign of the totals' currency: "12 345.67 €" (no sign) or "+1 234.56 $". */
static void money_text(const char *cur_sign, double v, bool sign, char *out, size_t n)
{
    if (!isfinite(v)) {
        snprintf(out, n, "-");
        return;
    }
    char raw[64];
    snprintf(raw, sizeof(raw), "%.2f", fabs(v));
    char *dot = strchr(raw, '.');
    int whole = (int)(dot - raw);
    size_t o = 0;
    if (sign || v < 0)
        out[o++] = v < 0 ? '-' : '+';
    for (int i = 0; raw[i] && o + 6 < n; i++) {
        if (i > 0 && i < whole && (whole - i) % 3 == 0)
            out[o++] = ' ';
        out[o++] = raw[i];
    }
    snprintf(out + o, n - o, " %s", cur_sign);
}

/* ================================================================ the holdings in euros ================================================================ */

struct worth {
    double value, day, gain, paid;      /* euros; gain and paid only of holdings with a price paid */
    int known, held;                    /* holdings with a price and a rate / all holdings */
};

static bool holding_eur(const struct stocks *s, const struct st_item *it, double *value, double *day, double *gain)
{
    const struct st_quote *q = st_quote_of(s, it->sym);
    const struct st_meta *m = st_meta_of(s, it->sym);
    double rate = m ? st_eur(s, m->currency) / st_total_rate(s) : NAN;        /* (into the totals' currency) */
    if (!q || !isfinite(q->price) || !isfinite(rate))
        return false;
    *value = q->price * it->qty * rate;
    *day = isfinite(q->prev) ? (q->price - q->prev) * it->qty * rate : 0.0;
    *gain = it->cost > 0.0 ? (q->price - it->cost) * it->qty * rate : NAN;
    return true;
}

static struct worth worth_of(const struct stocks *s)
{
    struct worth w = { 0 };
    for (int i = 0; i < s->n; i++) {
        const struct st_item *it = &s->item[i];
        if (it->qty <= 0.0)
            continue;
        w.held++;
        double v, d, g;
        if (!holding_eur(s, it, &v, &d, &g))
            continue;
        w.known++;
        w.value += v;
        w.day += d;
        if (isfinite(g)) {
            w.gain += g;
            w.paid += v - g;
        }
    }
    return w;
}

/* ================================================================ drawing ================================================================ */

static int list_x(void) { return WLRAIL_W + 12; }
#define LIST_MIN 200                    /* the watchlist's width: dragged between these (the detail keeps DETAIL_MIN) */
#define DETAIL_MIN 300
#define DIVIDER_GRAB 4
static int list_w(const struct app *a)
{
    int most = LM_MAX(LIST_MIN, a->win.bw - PAD - 18 - DETAIL_MIN - list_x());
    int w = a->list_px > 0 ? a->list_px : LM_CLAMP((a->win.bw - WLRAIL_W) * 36 / 100, 260, 430);
    return LM_CLAMP(w, LIST_MIN, most);
}
/* the divider between the watchlist and the detail: the middle of the gap */
static int divider_x(const struct app *a) { return list_x() + list_w(a) + 9; }
static int list_y(void) { return HEAD_H + 6; }
static int list_rows(const struct app *a) { return LM_MAX(1, (a->win.bh - STAT_H - list_y() - 8) / ROW_H); }

static void list_sbar(const struct app *a, struct wlsbar *sb)
{
    int rows = list_rows(a);
    *sb = (struct wlsbar){ list_x() + list_w(a) - wlsbar_w(), list_y(), wlsbar_w(), rows * ROW_H, a->st.n, rows, a->ltop };
}

static int list_right(const struct app *a)
{
    struct wlsbar sb;
    list_sbar(a, &sb);
    return list_x() + list_w(a) - (wlsbar_on(&sb) ? wlsbar_w() + 4 : 0);
}

static int list_at(const struct app *a, double px, double py)
{
    if (px < list_x() || px >= list_right(a) || py < list_y() || py >= list_y() + list_rows(a) * ROW_H)
        return -1;
    int k = a->ltop + (int)((py - list_y()) / ROW_H);
    return k < a->st.n ? k : -1;
}

/* A small curve in a box: the points from t0 on (0 = all), coloured by where it ends against `ref`. */
static void spark(struct wlwin *w, int x, int y, int bw, int bh, const time_t *t, const float *c, int n, double ref)
{
    if (n < 2)
        return;
    double lo = c[0], hi = c[0];
    for (int i = 0; i < n; i++) {
        lo = fmin(lo, c[i]);
        hi = fmax(hi, c[i]);
    }
    if (isfinite(ref)) {
        lo = fmin(lo, ref);
        hi = fmax(hi, ref);
    }
    if (hi - lo < 1e-12)
        hi = lo + 1.0;
    double t0 = (double)t[0], t1 = (double)t[n - 1];
    if (t1 <= t0)
        t1 = t0 + 1.0;
    uint32_t col = change_colour(isfinite(ref) ? c[n - 1] - ref : c[n - 1] - c[0]);
    if (isfinite(ref)) {
        int ry = y + bh - 1 - (int)((ref - lo) / (hi - lo) * (bh - 1) + 0.5);
        for (int xx = x; xx < x + bw; xx += 4)
            wlwin_fill(w, xx, ry, 2, 1, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.6));
    }
    int px0 = -1, py0 = 0;
    for (int i = 0; i < n; i++) {
        int xx = x + (int)(((double)t[i] - t0) / (t1 - t0) * (bw - 1) + 0.5);
        int yy = y + bh - 1 - (int)((c[i] - lo) / (hi - lo) * (bh - 1) + 0.5);
        if (px0 >= 0)
            wlrail_line(w, px0, py0, xx, yy, 2, col);
        px0 = xx;
        py0 = yy;
    }
}

/* 0 no alerts, 1 all fired, 2 one waits */
static int alert_state(const struct stocks *s, int i)
{
    int st = 0;
    for (int k = 0; k < ST_ALERTS; k++) {
        double level = k == ST_ABOVE ? s->item[i].above : k == ST_BELOW ? s->item[i].below : s->item[i].move;
        if (level > 0.0)
            st = LM_MAX(st, st_alert_fired(s, i, k, time(NULL)) ? 1 : 2);
    }
    return st;
}

/* a bell about 10 px high centred on cx, cy */
static void bell(struct wlwin *w, int cx, int cy, uint32_t c)
{
    wlwin_round_fill(w, cx - 4, cy - 5, 9, 9, 4, c);
    wlwin_fill(w, cx - 4, cy - 1, 9, 4, c);
    wlwin_fill(w, cx - 6, cy + 3, 13, 2, c);
    wlwin_fill(w, cx - 1, cy + 5, 3, 2, c);
}

static void pill(struct wlwin *w, int right, int y, const char *t, uint32_t bg)
{
    int tw = lm_font_text_width(t) + 14;
    wlwin_round_fill(w, right - tw, y, tw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, bg);
    wlwin_text(w, right - tw + 7, y + 3, t, 1, lm_theme.on_colour, 0);
}

/* The width of a row's curve in a list this wide: none under 290 px, 64 at the usual width, up to 200 in a wide one (the name keeps about 150). */
static int spark_w(int lw)
{
    if (lw < 290)
        return 0;
    return LM_CLAMP(64 + (lw - 340) / 2, 48, 200);
}

/* The place of the total in the list's header: the right part, the room the title leaves (none without holdings or room). */
static struct box total_box(const struct app *a)
{
    const struct stocks *s = &a->st;
    bool any = false;
    for (int i = 0; i < s->n && !any; i++)
        any = s->item[i].qty > 0.0;
    if (!any)
        return (struct box){ 0, 0, 0, 0 };
    char head[64];
    snprintf(head, sizeof(head), tr("Watchlist  %d"), s->n);
    int x0 = list_x() + 4 + lm_font_text_width(head) + 24, right = list_x() + list_w(a) - 6;
    if (right - x0 < 70)
        return (struct box){ 0, 0, 0, 0 };
    return (struct box){ x0, (HEAD_H - LM_FONT_H) / 2, right - x0, LM_FONT_H + 4 };
}

static void paint_list(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct stocks *s = &a->st;
    int x0 = list_x(), right = list_right(a);
    char head[64];
    snprintf(head, sizeof(head), tr("Watchlist  %d"), s->n);
    wlwin_text_bold(w, x0 + 4, (HEAD_H - LM_FONT_H) / 2 + 2, head, 1, lm_theme.text_bright, 0);
    struct box tb = total_box(a);                                       /* what all you hold is worth, in euros: a click opens the Holdings view */
    if (tb.w) {
        struct worth wo = worth_of(s);
        char v[64], t[96];
        money_text(st_total_sign(s), wo.value, false, v, sizeof(v));
        snprintf(t, sizeof(t), "%s%s", wo.known < wo.held ? "~" : "", v);
        bool hot = a->prompt == P_NONE && a->has_pointer && in_box(tb, a->px, a->py);
        wlwin_text_bold(w, tb.x + tb.w - lm_font_text_width(t), tb.y + 2, t, 1, hot ? lm_theme.accent : lm_theme.text_bright, 0);
        if (tb.w > lm_font_text_width(t) + lm_font_text_width(tr("Worth")) + 8)
            wlwin_text(w, tb.x, tb.y + 2, tr("Worth"), 1, lm_theme.text_dim, 0);
    }
    int rows = list_rows(a);
    a->ltop = LM_CLAMP(a->ltop, 0, LM_MAX(0, s->n - rows));
    if (!s->n) {
        wlwin_text(w, x0 + 4, list_y() + 10, tr("Nothing in the list yet."), 1, lm_theme.text, right - x0 - 8);
        wlwin_text(w, x0 + 4, list_y() + 34, tr("Press A to add a share, a fund or a coin."), 1, lm_theme.text_dim, right - x0 - 8);
        return;
    }
    for (int r = 0; r < rows && a->ltop + r < s->n; r++) {
        int i = a->ltop + r, y = list_y() + r * ROW_H;
        const struct st_item *it = &s->item[i];
        const struct st_quote *q = st_quote_of(s, it->sym);
        bool hot = a->prompt == P_NONE && a->has_pointer && list_at(a, a->px, a->py) == i;
        if (i == a->rdrag && a->rdrag_moved)                            /* the dragged row: brighter, with an accent edge */
            wlwin_round_fill(w, x0 - 1, y + 1, right - x0 + 2, ROW_H - 2, 9, lm_theme.accent);
        if (i == a->sel)
            wlwin_round_fill(w, x0, y + 2, right - x0, ROW_H - 4, 8, lm_mix_rgb(lm_theme.background, lm_theme.accent, a->rdrag_moved && i == a->rdrag ? 0.4 : 0.22));
        else if (hot)
            wlwin_round_fill(w, x0, y + 2, right - x0, ROW_H - 4, 8, lm_theme.button_hover);
        char price[40], pct[24];
        double chg = q && isfinite(q->prev) && q->prev != 0.0 ? (q->price - q->prev) / q->prev * 100.0 : NAN;
        st_price_text(s, it->sym, q ? q->price : NAN, price, sizeof(price));
        pct_text(chg, pct, sizeof(pct));
        int pw = LM_MAX(lm_font_text_width(price), lm_font_text_width("-00.00%") + 14);
        int spw = spark_w(right - x0);                                  /* (the curve grows with the list; a narrow one has none) */
        int tx = x0 + 10, sx = right - 10 - pw - 8 - spw, tw = (spw ? sx - 8 : sx + 8) - tx;
        wlwin_text_bold(w, tx, y + 8, it->sym, 1, lm_theme.text_bright, tw);
        int mx = tx + LM_MIN(lm_font_text_width(it->sym), tw) + 6;
        if (it->qty > 0.0) {                                            /* a holding: a small dot after the symbol */
            wlwin_round_fill(w, mx, y + 8 + LM_FONT_H / 2 - 3, 6, 6, 3, lm_theme.accent);
            mx += 10;
        }
        int alerts = alert_state(s, i);
        if (alerts)                                                     /* alerts: a small bell, bright while one waits */
            bell(w, mx + 5, y + 8 + LM_FONT_H / 2, alerts == 2 ? lm_theme.btn_amber_lit : lm_theme.text_dim);
        wlwin_text(w, tx, y + 8 + LM_FONT_H + 4, st_name(s, it->sym), 1, lm_theme.text_dim, tw);
        if (q && spw)
            spark(w, sx, y + 12, spw, ROW_H - 24, q->t, q->c, q->n, q->prev);
        wlwin_text(w, right - 10 - lm_font_text_width(price), y + 6, price, 1, lm_theme.text_bright, 0);
        pill(w, right - 10, y + 8 + LM_FONT_H + 2, pct, change_colour(chg));
    }
    struct wlsbar sb;
    list_sbar(a, &sb);
    wlsbar_paint(w, &sb, a->lsb_grab >= 0 || (a->has_pointer && a->prompt == P_NONE && wlsbar_has(&sb, a->px, a->py)));
}

/* The labels of the chart's time axis. */
static void time_label(time_t t, int range, char *out, size_t n)
{
    struct tm tm;
    localtime_r(&t, &tm);
    static const char *const MON[12] = { N_("Jan"), N_("Feb"), N_("Mar"), N_("Apr"), N_("May"), N_("Jun"), N_("Jul"), N_("Aug"), N_("Sep"), N_("Oct"), N_("Nov"), N_("Dec") };
    static const char *const WD[7] = { N_("Sun"), N_("Mon"), N_("Tue"), N_("Wed"), N_("Thu"), N_("Fri"), N_("Sat") };
    switch (range) {
    case ST_1D: snprintf(out, n, "%02d:%02d", tm.tm_hour, tm.tm_min); break;
    case ST_5D: snprintf(out, n, "%s %02d:%02d", WD[tm.tm_wday], tm.tm_hour, tm.tm_min); break;
    case ST_1M: snprintf(out, n, "%d %s", tm.tm_mday, MON[tm.tm_mon]); break;
    case ST_6M: case ST_1Y: snprintf(out, n, "%s %d", MON[tm.tm_mon], tm.tm_year + 1900); break;
    default: snprintf(out, n, "%d", tm.tm_year + 1900); break;
    }
}

/* The chart of the chosen one: the curve with its area, the line of the close before, the axis, the point under the pointer. */
static void paint_chart(struct app *a, struct box b)
{
    struct wlwin *w = &a->win;
    const struct st_chart *c = &a->st.chart;
    const char *sym = sel_sym(a);
    a->chart_box = b;
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 10, lm_mix_rgb(lm_theme.background, lm_theme.card, 0.6));
    bool ours = sym && !strcmp(c->sym, sym) && c->range == a->range;
    if (!ours || !c->ok || c->n < 2) {
        const char *t = !ours || !c->ok ? (st_busy(&a->st) ? tr("Fetching the chart...") : tr("No chart yet")) : tr("Too few prices for a chart in this range");
        wlwin_text(w, b.x + (b.w - lm_font_text_width(t)) / 2, b.y + b.h / 2 - LM_FONT_H / 2, t, 1, lm_theme.text_dim, 0);
        a->chart_hover = -1;
        return;
    }
    double ref = a->range == ST_1D && isfinite(c->prev) ? c->prev : c->c[0];
    double lo = c->c[0], hi = c->c[0];
    for (int i = 0; i < c->n; i++) {
        lo = fmin(lo, c->c[i]);
        hi = fmax(hi, c->c[i]);
    }
    if (a->range == ST_1D && isfinite(c->prev)) {
        lo = fmin(lo, c->prev);
        hi = fmax(hi, c->prev);
    }
    double span = hi - lo;
    if (span < 1e-12)
        span = fabs(hi) * 0.01 + 1e-6;
    lo -= span * 0.08;
    hi += span * 0.08;
    char lab_hi[40], lab_lo[40];
    st_price_text(&a->st, sym, hi - span * 0.08, lab_hi, sizeof(lab_hi));
    st_price_text(&a->st, sym, lo + span * 0.08, lab_lo, sizeof(lab_lo));
    int axis_w = LM_MAX(lm_font_text_width(lab_hi), lm_font_text_width(lab_lo)) + 14;
    int gx = b.x + 12, gy = b.y + 12, gw = b.w - 24 - axis_w, gh = b.h - 24 - LM_FONT_H - 8;
    if (gw < 40 || gh < 30)
        return;
    uint32_t col = change_colour(c->c[c->n - 1] - ref), grid = lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.25);
    /* the grid: four lines with their prices */
    for (int k = 0; k <= 3; k++) {
        int yy = gy + gh * k / 3;
        for (int xx = gx; xx < gx + gw; xx += 6)
            wlwin_fill(w, xx, yy, 3, 1, grid);
        char lab[40];
        st_price_text(&a->st, sym, hi - (hi - lo) * k / 3.0, lab, sizeof(lab));
        wlwin_text(w, gx + gw + 8, yy - LM_FONT_H / 2, lab, 1, lm_theme.text_dim, 0);
    }
    /* x of a point: by its place in the list (the nights and weekends take no room), y by its price */
#define PX(i) (gx + (int)((double)(i) / (c->n - 1) * (gw - 1) + 0.5))
#define PY(v) (gy + gh - 1 - (int)(((v) - lo) / (hi - lo) * (gh - 1) + 0.5))
    if (a->range == ST_1D && isfinite(c->prev)) {                       /* the close before: a dashed line */
        int ry = PY(c->prev);
        for (int xx = gx; xx < gx + gw; xx += 8)
            wlwin_fill(w, xx, ry, 4, 1, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.8));
    }
    uint32_t area = lm_mix_rgb(lm_mix_rgb(lm_theme.background, lm_theme.card, 0.6), col, 0.16);
    for (int i = 0; i + 1 < c->n; i++) {                                /* the area under the curve, column by column */
        int xa = PX(i), xb = PX(i + 1);
        for (int xx = xa; xx < xb || (xx == xa && xb == xa); xx++) {
            double f = xb > xa ? (double)(xx - xa) / (xb - xa) : 0.0;
            int yy = PY(c->c[i] + (c->c[i + 1] - c->c[i]) * f);
            wlwin_fill(w, xx, yy, 1, gy + gh - yy, area);
        }
    }
    for (int i = 0; i + 1 < c->n; i++)
        wlrail_line(w, PX(i), PY(c->c[i]), PX(i + 1), PY(c->c[i + 1]), 2, col);
    /* the time axis: up to five labels, as many as have room */
    char probe[32];
    time_label(c->t[c->n - 1], a->range, probe, sizeof(probe));
    int nlab = LM_CLAMP(gw / (lm_font_text_width(probe) + 24), 2, 5);
    for (int k = 0; k < nlab; k++) {
        int i = (c->n - 1) * k / (nlab - 1);
        char lab[32];
        time_label(c->t[i], a->range, lab, sizeof(lab));
        int lw = lm_font_text_width(lab), lx = PX(i) - lw / 2;
        lx = LM_CLAMP(lx, gx, gx + gw - lw);
        wlwin_text(w, lx, gy + gh + 8, lab, 1, lm_theme.text_dim, 0);
    }
    /* the point under the pointer */
    a->chart_hover = -1;
    if (a->prompt == P_NONE && a->has_pointer && a->px >= gx && a->px < gx + gw && a->py >= b.y && a->py < b.y + b.h) {
        int i = (int)((a->px - gx) / (double)(gw - 1) * (c->n - 1) + 0.5);
        i = LM_CLAMP(i, 0, c->n - 1);
        a->chart_hover = i;
        int xx = PX(i), yy = PY(c->c[i]);
        wlwin_fill(w, xx, gy, 1, gh, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.5));
        wlwin_round_fill(w, xx - 4, yy - 4, 9, 9, 4, col);
        char when[48], price[40], tip[100];
        struct tm tm;
        localtime_r(&c->t[i], &tm);
        strftime(when, sizeof(when), a->range <= ST_1M ? "%a %d %b %H:%M" : "%a %d %b %Y", &tm);
        st_price_text(&a->st, sym, c->c[i], price, sizeof(price));
        snprintf(tip, sizeof(tip), "%s   %s", when, price);
        int tw = lm_font_text_width(tip) + 16, tx = LM_CLAMP(xx - tw / 2, b.x + 4, b.x + b.w - tw - 4);
        wlwin_round_fill(w, tx, b.y + 4, tw, LM_FONT_H + 8, 6, lm_theme.bar_deep);
        wlwin_text(w, tx + 8, b.y + 8, tip, 1, lm_theme.bar_text_bright, 0);
    }
#undef PX
#undef PY
}

static void detail_stat(struct wlwin *w, int x, int y, int cw, const char *label, const char *value)
{
    wlwin_text(w, x, y, label, 1, lm_theme.text_dim, cw);
    wlwin_text(w, x, y + LM_FONT_H + 4, value, 1, lm_theme.text, cw);
}

static void paint_detail(struct app *a)
{
    struct wlwin *w = &a->win;
    struct stocks *s = &a->st;
    int x = list_x() + list_w(a) + 18, right = w->bw - PAD, cw = right - x;
    a->dbtn[0] = a->dbtn[1] = a->dbtn[2] = (struct box){ 0, 0, 0, 0 };
    for (int r = 0; r < ST_RANGES; r++)
        a->rbtn[r] = (struct box){ 0, 0, 0, 0 };
    a->chart_box = (struct box){ 0, 0, 0, 0 };
    const char *sym = sel_sym(a);
    if (!sym || cw < 200)
        return;
    const struct st_item *it = &s->item[a->sel];
    const struct st_quote *q = st_quote_of(s, sym);
    const struct st_meta *m = st_meta_of(s, sym);
    int y = 14;
    /* the buttons, at the top right beside the name */
    const char *labels[3] = { it->qty > 0.0 ? N_("Holding...  H") : N_("I have some...  H"), N_("Remove  Del"), N_("Alerts...  B") };
    bool compact = cw < 660;                                            /* narrow: round buttons with pictures */
    int bx2 = right;
    static const int ORDER[3] = { 1, 0, 2 };                            /* (from the right: Remove, Holding..., Alerts...) */
    for (int o = 0; o < 3; o++) {
        int k = ORDER[o];
        int bw = compact ? 26 : lm_font_text_width(tr(labels[k])) + 24;
        bx2 -= bw;
        a->dbtn[k] = (struct box){ bx2, y, bw, 26 };
        bool hot = a->prompt == P_NONE && a->has_pointer && in_box(a->dbtn[k], a->px, a->py);
        uint32_t fill = k == 1 ? lm_theme.btn_grey : k == 2 ? lm_theme.btn_amber : lm_theme.btn_blue;
        if (!compact) {
            wlcard_drop(w, bx2, y, bw, 26, fill, hot, false, tr(labels[k]), lm_theme.on_colour);
        } else {
            wlwin_round_fill(w, bx2, y, 26, 26, 13, hot ? lm_mix_rgb(fill, 0xffffff, 0.2) : fill);
            int cx = bx2 + 13, cy = y + 13;
            if (k == 2) {
                bell(w, cx, cy - 1, lm_theme.on_colour);
            } else if (k) {                                             /* a cross */
                wlrail_line(w, cx - 5, cy - 5, cx + 4, cy + 4, 2, lm_theme.on_colour);
                wlrail_line(w, cx - 5, cy + 4, cx + 4, cy - 5, 2, lm_theme.on_colour);
            } else {                                                    /* a pencil */
                wlrail_line(w, cx - 5, cy + 4, cx + 4, cy - 5, 3, lm_theme.on_colour);
                wlwin_fill(w, cx - 6, cy + 5, 3, 2, lm_theme.on_colour);
            }
        }
        bx2 -= 8;
    }
    wlwin_text_sized(w, x, y, st_name(s, sym), 1.4, true, lm_theme.text_bright, bx2 - 10 - x);
    y += (int)(LM_FONT_H * 1.4) + 6;
    char line[200];
    int open = st_open(s, sym, time(NULL));
    snprintf(line, sizeof(line), "%s%s%s%s%s%s", sym, m && m->exchange[0] ? "   " : "", m ? m->exchange : "", m && m->currency[0] ? "   " : "",
             m ? m->currency : "", open == 1 ? tr("   Market open") : open == 0 ? tr("   Market closed") : "");
    if (it->above > 0.0 || it->below > 0.0 || it->move > 0.0) {      /* the alerts that wait */
        char al[120] = "", v[40];
        size_t o = 0;
        for (int k = 0; k < ST_ALERTS; k++) {
            double level = k == ST_ABOVE ? it->above : k == ST_BELOW ? it->below : it->move;
            if (level <= 0.0 || st_alert_fired(s, a->sel, k, time(NULL)))
                continue;
            if (k == ST_MOVE)
                snprintf(v, sizeof(v), "%.10g%%", level);
            else
                st_price_text(s, sym, level, v, sizeof(v));
            o += (size_t)snprintf(al + o, sizeof(al) - o, "%s%s %s", o ? ", " : "", k == ST_ABOVE ? "above" : k == ST_BELOW ? "below" : "move", v);
            if (o >= sizeof(al))
                break;
        }
        size_t l = strlen(line);
        if (al[0] && l < sizeof(line))
            snprintf(line + l, sizeof(line) - l, tr("   Alert %s"), al);
    }
    if (m && !m->name[0] && !m->currency[0])
        snprintf(line, sizeof(line), tr("%s   Yahoo Finance does not know this symbol"), sym);
    wlwin_text(w, x, y, line, 1, lm_theme.text_dim, cw);
    y += LM_FONT_H + 12;
    /* the price, big, and the day's change */
    char price[40], chg[80], pct[24];
    double p = q ? q->price : NAN, prev = q ? q->prev : NAN, d = p - prev;
    st_price_text(s, sym, p, price, sizeof(price));
    double big = w->bh < 560 ? 1.7 : 2.2;                              /* (a low window: a smaller price, more room for the chart) */
    wlwin_text_sized(w, x, y, price, big, true, lm_theme.text_bright, 0);
    int bx = x + wlwin_text_sized_w(w, price, big, true) + 14;
    char dtxt[40];
    st_price_text(s, sym, fabs(d), dtxt, sizeof(dtxt));
    pct_text(isfinite(prev) && prev != 0.0 ? d / prev * 100.0 : NAN, pct, sizeof(pct));
    snprintf(chg, sizeof(chg), tr("%s%s  (%s)  today"), isfinite(d) ? (d < 0 ? "-" : "+") : "", isfinite(d) ? dtxt : "-", pct);
    wlwin_text_bold(w, bx, y + (int)(LM_FONT_H * big) - LM_FONT_H - 6 * big / 2.2, chg, 1, change_colour(d), right - bx);
    y += (int)(LM_FONT_H * big) + 14;
    /* the ranges and the change over the one shown */
    int rx = x, rpad = 20, rgap = 6, rtotal = 0;
    for (int r = 0; r < ST_RANGES; r++)
        rtotal += lm_font_text_width(st_range_name(r)) + rpad + rgap;
    if (rtotal > cw) {                                                  /* (narrow: closer together) */
        rpad = 10;
        rgap = 3;
    }
    for (int r = 0; r < ST_RANGES; r++) {
        const char *t = st_range_name(r);
        int bw = lm_font_text_width(t) + rpad;
        a->rbtn[r] = (struct box){ rx, y, bw, 24 };
        bool hot = a->prompt == P_NONE && a->has_pointer && in_box(a->rbtn[r], a->px, a->py);
        wlwin_round_fill(w, rx, y, bw, 24, 12, r == a->range ? lm_theme.accent : hot ? lm_theme.button_hover : lm_theme.button);
        wlwin_text(w, rx + rpad / 2, y + (24 - LM_FONT_H) / 2, t, 1, r == a->range ? lm_theme.on_colour : lm_theme.text, 0);
        rx += bw + rgap;
    }
    const struct st_chart *c = &s->chart;
    if (!strcmp(c->sym, sym) && c->range == a->range && c->ok && c->n >= 2) {
        double first = a->range == ST_1D && isfinite(c->prev) ? c->prev : c->c[0], last = c->c[c->n - 1];
        char rp[24], t[64];
        pct_text(first != 0.0 ? (last - first) / first * 100.0 : NAN, rp, sizeof(rp));
        snprintf(t, sizeof(t), "%s in %s", rp, st_range_name(a->range));
        if (rx + 10 + lm_font_text_width(t) < right)
            wlwin_text_bold(w, right - lm_font_text_width(t), y + (24 - LM_FONT_H) / 2, t, 1, change_colour(last - first), 0);
    }
    y += 34;
    /* the chart takes what the facts below leave */
    int ncol = cw >= 600 ? 4 : 2, lines = 4 / ncol, fact_h = 2 * LM_FONT_H + 12;      /* the facts: four in a row, or two rows of two when narrow */
    int room = w->bh - STAT_H - 12 - y - 14, block = lines * fact_h + 4, min_chart = 110;
    bool held = it->qty > 0.0, show_hold = held && room - block >= min_chart;    /* a low window: the market's facts go first, then the holding */
    bool show_facts = room - block - (show_hold ? block : 0) >= min_chart;
    int ch = LM_MAX(60, room - (show_facts ? block : 0) - (show_hold ? block : 0));
    paint_chart(a, (struct box){ x, y, cw, ch });
    y += ch + 14;
    /* the facts: four columns */
    int col = cw / ncol;
#define FX(k) (x + ((k) % ncol) * col)
#define FY(k) (y + ((k) / ncol) * fact_h)
    char v1[96], v2[96], v3[64], v4[64], lo[40], hi[40];
    st_price_text(s, sym, m ? m->day_lo : NAN, lo, sizeof(lo));
    st_price_text(s, sym, m ? m->day_hi : NAN, hi, sizeof(hi));
    snprintf(v1, sizeof(v1), "%s - %s", lo, hi);
    st_price_text(s, sym, m ? m->lo52 : NAN, lo, sizeof(lo));
    st_price_text(s, sym, m ? m->hi52 : NAN, hi, sizeof(hi));
    snprintf(v2, sizeof(v2), "%s - %s", lo, hi);
    st_price_text(s, sym, prev, v3, sizeof(v3));
    double vol = m ? m->volume : NAN;
    if (!isfinite(vol) || vol <= 0)
        snprintf(v4, sizeof(v4), "-");
    else if (vol >= 1e9)
        snprintf(v4, sizeof(v4), "%.2f bn", vol / 1e9);
    else if (vol >= 1e6)
        snprintf(v4, sizeof(v4), "%.2f M", vol / 1e6);
    else
        snprintf(v4, sizeof(v4), "%.0f", vol);
    if (!show_facts)
        goto holding;
    detail_stat(w, FX(0), FY(0), col - 10, tr("Day's range"), v1);
    detail_stat(w, FX(1), FY(1), col - 10, tr("52 weeks"), v2);
    detail_stat(w, FX(2), FY(2), col - 10, tr("Previous close"), v3);
    detail_stat(w, FX(3), FY(3), col - 10, trc("stocks", "Volume"), v4);
    y += lines * fact_h + 4;
holding:
    /* the holding */
    if (show_hold) {
        double v, dd, g;
        char a1[96], a2[64], a3[64], a4[96];
        char cost[40];
        st_price_text(s, sym, it->cost, cost, sizeof(cost));
        snprintf(a1, sizeof(a1), "%.10g%s%s", it->qty, it->cost > 0.0 ? " at " : "", it->cost > 0.0 ? cost : "");
        if (holding_eur(s, it, &v, &dd, &g)) {
            money_text(st_total_sign(s), v, false, a2, sizeof(a2));
            money_text(st_total_sign(s), dd, true, a3, sizeof(a3));
            if (isfinite(g)) {
                char gp[24];
                double paid = v - g;
                pct_text(paid > 0.0 ? g / paid * 100.0 : NAN, gp, sizeof(gp));
                char ge[40];
                money_text(st_total_sign(s), g, true, ge, sizeof(ge));
                snprintf(a4, sizeof(a4), "%s  %s", ge, gp);
            } else {
                snprintf(a4, sizeof(a4), tr("no price paid"));
            }
        } else {
            snprintf(a2, sizeof(a2), "-");
            snprintf(a3, sizeof(a3), "-");
            snprintf(a4, sizeof(a4), "-");
        }
        detail_stat(w, FX(0), FY(0), col - 10, tr("You have"), a1);
        detail_stat(w, FX(1), FY(1), col - 10, tr("Worth"), a2);
        wlwin_text(w, FX(2), FY(2), tr("Today"), 1, lm_theme.text_dim, col - 10);
        wlwin_text(w, FX(2), FY(2) + LM_FONT_H + 4, a3, 1, change_colour(holding_eur(s, it, &v, &dd, &g) ? dd : NAN), col - 10);
        wlwin_text(w, FX(3), FY(3), tr("Gain"), 1, lm_theme.text_dim, col - 10);
        wlwin_text(w, FX(3), FY(3) + LM_FONT_H + 4, a4, 1, change_colour(isfinite(g) ? g : NAN), col - 10);
#undef FX
#undef FY
    }
}

/* ---- the holdings ---- */

static int port_y(void) { return HEAD_H + 96; }
static int port_rows(const struct app *a) { return LM_MAX(1, (a->win.bh - STAT_H - port_y() - 30 - 8) / 34); }

static int held(const struct app *a, int *idx, int max)
{
    int n = 0;
    for (int i = 0; i < a->st.n && n < max; i++)
        if (a->st.item[i].qty > 0.0)
            idx[n++] = i;
    return n;
}

static void port_sbar(const struct app *a, struct wlsbar *sb)
{
    int idx[ST_MAX], n = held(a, idx, ST_MAX), rows = port_rows(a);
    *sb = (struct wlsbar){ a->win.bw - PAD - wlsbar_w(), port_y() + 30, wlsbar_w(), rows * 34, n, rows, a->ptop };
}

static int port_at(const struct app *a, double px, double py)
{
    int idx[ST_MAX], n = held(a, idx, ST_MAX), rows = port_rows(a), y0 = port_y() + 30;
    if (px < list_x() || px >= a->win.bw - PAD - wlsbar_w() - 4 || py < y0 || py >= y0 + rows * 34)
        return -1;
    int k = a->ptop + (int)((py - y0) / 34);
    return k < n ? idx[k] : -1;
}

static void paint_port(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct stocks *s = &a->st;
    int x = list_x() + 4, right = w->bw - PAD, cw = right - x;
    wlwin_text_bold(w, x, (HEAD_H - LM_FONT_H) / 2 + 2, tr("Holdings"), 1, lm_theme.text_bright, 0);
    {                                                                   /* the currency of the totals: EUR | USD */
        static const char *const CUR[2] = { "EUR", "USD" };
        int bx = right;
        for (int k = 1; k >= 0; k--) {
            int bw = lm_font_text_width(CUR[k]) + 20;
            bx -= bw;
            a->curbtn[k] = (struct box){ bx, (HEAD_H - 24) / 2, bw, 24 };
            bool on = !strcmp(st_total_cur(s), CUR[k]);
            bool hot = a->prompt == P_NONE && a->has_pointer && in_box(a->curbtn[k], a->px, a->py);
            wlwin_round_fill(w, bx, a->curbtn[k].y, bw, 24, 12, on ? lm_theme.accent : hot ? lm_theme.button_hover : lm_theme.button);
            wlwin_text(w, bx + 10, a->curbtn[k].y + (24 - LM_FONT_H) / 2, CUR[k], 1, on ? lm_theme.on_colour : lm_theme.text, 0);
            bx -= 4;
        }
        wlwin_text(w, bx - lm_font_text_width(tr("Show in")) - 6, (HEAD_H - LM_FONT_H) / 2 + 2, tr("Show in"), 1, lm_theme.text_dim, 0);
    }
    struct worth wo = worth_of(s);
    int idx[ST_MAX], n = held(a, idx, ST_MAX);
    if (!n) {
        wlwin_text(w, x, HEAD_H + 16, tr("No holdings yet. Choose a stock in the list and press H to say how many you have and what you paid."), 1,
                   lm_theme.text_dim, cw);
        return;
    }
    /* the totals */
    char v[64], d[64], g[64], gp[24], dp[24];
    money_text(st_total_sign(s), wo.value, false, v, sizeof(v));
    money_text(st_total_sign(s), wo.day, true, d, sizeof(d));
    money_text(st_total_sign(s), wo.gain, true, g, sizeof(g));
    pct_text(wo.value - wo.day > 0.0 ? wo.day / (wo.value - wo.day) * 100.0 : NAN, dp, sizeof(dp));
    pct_text(wo.paid > 0.0 ? wo.gain / wo.paid * 100.0 : NAN, gp, sizeof(gp));
    int ty = HEAD_H + 4;
    wlwin_text(w, x, ty, tr("Worth"), 1, lm_theme.text_dim, 0);
    wlwin_text_sized(w, x, ty + LM_FONT_H + 4, v, 1.8, true, lm_theme.text_bright, cw / 3);
    int c2 = x + cw / 3, c3 = x + 2 * cw / 3;
    wlwin_text(w, c2, ty, tr("Today"), 1, lm_theme.text_dim, 0);
    char line[100];
    snprintf(line, sizeof(line), "%s  %s", d, dp);
    wlwin_text_bold(w, c2, ty + LM_FONT_H + 10, line, 1, change_colour(wo.day), cw / 3 - 10);
    wlwin_text(w, c3, ty, tr("Gain on the price paid"), 1, lm_theme.text_dim, 0);
    snprintf(line, sizeof(line), "%s  %s", wo.paid > 0.0 ? g : "-", wo.paid > 0.0 ? gp : "");
    wlwin_text_bold(w, c3, ty + LM_FONT_H + 10, line, 1, change_colour(wo.paid > 0.0 ? wo.gain : NAN), cw / 3 - 10);
    if (wo.known < wo.held) {
        snprintf(line, sizeof(line), tr("%d of %d without a price or a rate yet"), wo.held - wo.known, wo.held);
        wlwin_text(w, x, ty + LM_FONT_H * 3 + 6, line, 1, lm_theme.text_dim, cw);
    }
    /* the share of each: a bar of colours */
    static const uint32_t PAL[8] = { 0x4c8dff, 0x34a853, 0xf2a93b, 0xd9534f, 0x9b6ad6, 0x2bb3c0, 0xe46fa8, 0x8c9e3a };
    int by = port_y() - 22, bxp = x;
    double total = wo.value > 0.0 ? wo.value : 1.0;
    for (int k = 0; k < n; k++) {
        double vv, dd, gg;
        if (!holding_eur(s, &s->item[idx[k]], &vv, &dd, &gg) || vv <= 0.0)
            continue;
        int bw = (int)(vv / total * cw + 0.5);
        if (k == n - 1)
            bw = LM_MAX(0, x + cw - bxp);
        wlwin_fill(w, bxp, by, bw, 8, PAL[k % 8]);
        bxp += bw;
    }
    /* the table */
    int y0 = port_y(), cols[7] = { x, x + cw * 30 / 100, x + cw * 42 / 100, x + cw * 54 / 100, x + cw * 66 / 100, x + cw * 79 / 100, x + cw * 90 / 100 };
    static const char *const HEADS[7] = { "", N_("Quantity"), N_("Paid"), N_("Price"), N_("Worth"), N_("Today"), N_("Gain") };
    for (int k = 1; k < 7; k++)
        wlwin_text(w, cols[k], y0 + 6, tr(HEADS[k]), 1, lm_theme.text_dim, 0);
    wlwin_fill(w, x, y0 + 26, cw, 1, lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.3));
    int rows = port_rows(a);
    a->ptop = LM_CLAMP(a->ptop, 0, LM_MAX(0, n - rows));
    for (int r = 0; r < rows && a->ptop + r < n; r++) {
        int i = idx[a->ptop + r], y = y0 + 30 + r * 34;
        const struct st_item *it = &s->item[i];
        const struct st_quote *q = st_quote_of(s, it->sym);
        if (a->prompt == P_NONE && a->has_pointer && port_at(a, a->px, a->py) == i)
            wlwin_round_fill(w, x - 6, y, cw - wlsbar_w() - 2, 32, 6, lm_theme.button_hover);
        wlwin_round_fill(w, x, y + 12, 8, 8, 4, PAL[(a->ptop + r) % 8]);
        wlwin_text_bold(w, x + 14, y + 8, it->sym, 1, lm_theme.text_bright, cols[1] - x - 24);
        char t[64];
        snprintf(t, sizeof(t), "%.10g", it->qty);
        wlwin_text(w, cols[1], y + 8, t, 1, lm_theme.text, cols[2] - cols[1] - 6);
        st_price_text(s, it->sym, it->cost > 0.0 ? it->cost : NAN, t, sizeof(t));
        wlwin_text(w, cols[2], y + 8, t, 1, lm_theme.text, cols[3] - cols[2] - 6);
        st_price_text(s, it->sym, q ? q->price : NAN, t, sizeof(t));
        wlwin_text(w, cols[3], y + 8, t, 1, lm_theme.text, cols[4] - cols[3] - 6);
        double vv, dd, gg;
        bool ok = holding_eur(s, it, &vv, &dd, &gg);
        money_text(st_total_sign(s), ok ? vv : NAN, false, t, sizeof(t));
        wlwin_text(w, cols[4], y + 8, t, 1, lm_theme.text, cols[5] - cols[4] - 6);
        money_text(st_total_sign(s), ok ? dd : NAN, true, t, sizeof(t));
        wlwin_text(w, cols[5], y + 8, t, 1, change_colour(ok ? dd : NAN), cols[6] - cols[5] - 6);
        double paid = ok && isfinite(gg) ? vv - gg : NAN;
        pct_text(isfinite(paid) && paid > 0.0 ? gg / paid * 100.0 : NAN, t, sizeof(t));
        wlwin_text(w, cols[6], y + 8, t, 1, change_colour(ok ? gg : NAN), right - wlsbar_w() - cols[6] - 6);
    }
    struct wlsbar sb;
    port_sbar(a, &sb);
    wlsbar_paint(w, &sb, a->psb_grab >= 0 || (a->has_pointer && a->prompt == P_NONE && wlsbar_has(&sb, a->px, a->py)));
}

static void stat_line(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[300], when[32] = "";
    time_t latest = 0;
    for (int i = 0; i < 4; i++)
        if (a->st.spark_mtime[i] > latest)
            latest = a->st.spark_mtime[i];
    if (latest > 0) {
        struct tm tm;
        localtime_r(&latest, &tm);
        snprintf(when, sizeof(when), tr("   Prices of %02d:%02d"), tm.tm_hour, tm.tm_min);
    }
    snprintf(line, sizeof(line), tr("Yahoo Finance%s%s%s   Delayed prices, not advice"), when, a->st.failed ? tr("   The last fetch failed") : "",
             st_busy(&a->st) ? tr("   Fetching...") : "");
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, lm_theme.text_soft, w->bw - WLRAIL_W - 24);
}

/* ---- the rail ---- */

static void ic_list(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 3; k++) {
        wlwin_fill(w, cx - 8, cy - 6 + k * 6, 3, 3, c);
        wlwin_fill(w, cx - 3, cy - 6 + k * 6, 11, 3, c);
    }
}

static void ic_pie(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)     /* a pie with its top right quarter pulled out */
{
    (void)bg;
    for (int y = -8; y <= 8; y++)
        for (int x = -8; x <= 8; x++) {
            bool quarter = x > 0 && y < 0;
            int ox = quarter ? x - 2 : x, oy = quarter ? y + 2 : y;
            if (x * x + y * y <= 64 && (!quarter || (ox > 0 && oy < 0)))
                wlwin_fill(w, cx + x + (quarter ? 2 : 0), cy + y - (quarter ? 2 : 0), 1, 1, c);
        }
}

static void ic_add(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 7, cy - 1, 15, 3, c);
    wlwin_fill(w, cx - 1, cy - 7, 3, 15, c);
}

static void ic_card(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 7, 18, 14, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 5, 14, 10, 2, bg);
    wlrail_line(w, cx - 5, cy + 2, cx - 1, cy - 2, 1, c);
    wlrail_line(w, cx - 1, cy - 2, cx + 1, cy, 1, c);
    wlrail_line(w, cx + 1, cy, cx + 5, cy - 3, 1, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Watchlist  1"), N_("Holdings  2"), N_("Add a stock  A"), N_("Card on the desktop  C"), N_("Fetch again  F5"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_list, ic_pie, ic_add, ic_card, wlrail_ic_reload, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_purple, lm_theme.btn_green, lm_theme.btn_teal, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_purple_lit, lm_theme.btn_green_lit, lm_theme.btn_teal_lit, lm_theme.btn_slate_lit,
                                     lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .lit = (i < V_COUNT && (int)a->view == i) || (i == B_CARD && a->card_on), .gap = i == B_ADD,
                                         .bottom = i == B_HELP };
}

/* ---- the add card ---- */

static void add_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(600, a->win.bw - 16);
    c->h = LM_MIN(560, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static int found_y(const struct wlcard *c) { return c->y + 104; }
static int found_rows(const struct wlcard *c) { return LM_MAX(1, (c->h - 104 - WLCARD_BTN_H - WLCARD_PAD - 14) / FOUND_H); }

static void found_sbar(const struct app *a, const struct wlcard *c, struct wlsbar *sb)
{
    int rows = found_rows(c);
    *sb = (struct wlsbar){ c->x + c->w - WLCARD_PAD - wlsbar_w() + 6, found_y(c), wlsbar_w(), rows * FOUND_H, a->st.nfound, rows, a->ftop };
}

static int found_at(const struct app *a, const struct wlcard *c, double px, double py)
{
    int rows = found_rows(c);
    if (px < c->x + WLCARD_PAD || px >= c->x + c->w - WLCARD_PAD - wlsbar_w() || py < found_y(c) || py >= found_y(c) + rows * FOUND_H)
        return -1;
    int k = a->ftop + (int)((py - found_y(c)) / FOUND_H);
    return k < a->st.nfound ? k : -1;
}

static struct box field_box(const struct wlcard *c)
{
    return (struct box){ c->x + WLCARD_PAD, c->y + 58, c->w - 2 * WLCARD_PAD, 30 };
}

static void paint_field(struct wlwin *w, struct box b, const char *text, bool focus)
{
    wlwin_round_fill(w, b.x, b.y, b.w, b.h, 6, focus ? lm_theme.accent : lm_mix_rgb(lm_theme.background, lm_theme.text_dim, 0.4));
    wlwin_round_fill(w, b.x + 1, b.y + 1, b.w - 2, b.h - 2, 5, lm_theme.field);
    wltext_paint(w, b.x + 8, b.y + (b.h - LM_FONT_H) / 2, b.w - 16, text, focus, lm_theme.text_bright, lm_theme.button_hover, lm_theme.accent);
}

static void paint_add(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    add_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Add a stock, a fund or a coin"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 38, tr("A name or a symbol: Apple, LHV, SAP.DE, bitcoin"), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    paint_field(w, field_box(&c), a->query, true);
    const struct stocks *s = &a->st;
    int rows = found_rows(&c), y0 = found_y(&c), rw = c.w - 2 * WLCARD_PAD - wlsbar_w() - 4;
    a->ftop = LM_CLAMP(a->ftop, 0, LM_MAX(0, s->nfound - rows));
    bool current = !strcmp(s->query, a->query) && a->query[0];
    if (!a->query[0]) {
        wlwin_text(w, c.x + WLCARD_PAD, y0 + 8, tr("USA: AAPL, NVDA   Tallinn: LHV1T.TL, TAL1T.TL   Germany: SAP.DE   Helsinki: NOKIA.HE   Crypto: BTC-USD"), 1,
                   lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    } else if (!current || a->query_ms) {
        wlwin_text(w, c.x + WLCARD_PAD, y0 + 8, tr("Searching..."), 1, lm_theme.text_dim, 0);
    } else if (!s->nfound) {
        wlwin_text(w, c.x + WLCARD_PAD, y0 + 8, s->search_failed ? tr("The search did not answer. Enter adds the text as a symbol.") :
                                                                 tr("Nothing found. Enter adds the text as a symbol."), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    }
    for (int r = 0; current && !a->query_ms && r < rows && a->ftop + r < s->nfound; r++) {
        int k = a->ftop + r, y = y0 + r * FOUND_H;
        const struct st_found *f = &s->found[k];
        bool there = st_find(s, f->sym) >= 0;
        if (k == a->fsel)
            wlwin_round_fill(w, c.x + WLCARD_PAD - 6, y, rw + 12, FOUND_H - 2, 6, lm_mix_rgb(lm_theme.background, lm_theme.accent, 0.25));
        wlwin_text_bold(w, c.x + WLCARD_PAD, y + 4, f->sym, 1, lm_theme.text_bright, 150);
        wlwin_text(w, c.x + WLCARD_PAD + 160, y + 4, f->name, 1, lm_theme.text, rw - 170);
        char sub[80];
        snprintf(sub, sizeof(sub), "%s%s%s%s", f->exchange, f->type[0] ? "   " : "", f->type, there ? tr("   already in the list") : "");
        wlwin_text(w, c.x + WLCARD_PAD + 160, y + 4 + LM_FONT_H + 2, sub, 1, lm_theme.text_dim, rw - 170);
    }
    struct wlsbar sb;
    found_sbar(a, &c, &sb);
    wlsbar_paint(w, &sb, a->fsb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    const char *labels[2] = { N_("Add"), N_("Close") };
    uint32_t cols[2] = { lm_theme.btn_green, lm_theme.btn_grey };
    wlcard_buttons(w, &c, labels, 2, cols, a->fc_hover, a->fc_down, lm_theme.on_colour);
}

/* ---- the holding card ---- */

static void hold_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(460, a->win.bw - 16);
    c->h = LM_MIN(300, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static struct box hold_field(const struct wlcard *c, int k)
{
    return (struct box){ c->x + WLCARD_PAD, c->y + 70 + k * 66, c->w - 2 * WLCARD_PAD, 30 };
}

static void paint_hold(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    hold_rect(a, &c);
    const char *sym = sel_sym(a);
    char title[80];
    snprintf(title, sizeof(title), tr("Your holding of %s"), sym ? sym : "?");
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    const struct st_meta *m = sym ? st_meta_of(&a->st, sym) : NULL;
    char l2[80];
    snprintf(l2, sizeof(l2), tr("Price paid a piece, the mean if you bought more than once (%s)"), m && m->currency[0] ? m->currency : tr("its currency"));
    const char *labels[2] = { N_("How many"), l2 };
    for (int k = 0; k < 2; k++) {
        struct box b = hold_field(&c, k);
        wlwin_text(w, b.x, b.y - LM_FONT_H - 6, labels[k], 1, lm_theme.text_dim, b.w);
        paint_field(w, b, k ? a->cost : a->qty, a->focus == k);
    }
    const char *bl[3] = { N_("Save"), N_("No holding"), N_("Cancel") };
    uint32_t cols[3] = { lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_grey };
    wlcard_buttons(w, &c, bl, 3, cols, a->hc_hover, a->hc_down, lm_theme.on_colour);
}

/* ---- the alerts card ---- */

static void alert_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(500, a->win.bw - 16);
    c->h = LM_MIN(366, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static struct box alert_field(const struct wlcard *c, int k)
{
    return (struct box){ c->x + WLCARD_PAD, c->y + 96 + k * 64, c->w - 2 * WLCARD_PAD, 30 };
}

static void paint_alert(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    alert_rect(a, &c);
    const char *sym = sel_sym(a);
    char title[80];
    snprintf(title, sizeof(title), tr("Price alerts of %s"), sym ? sym : "?");
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (!sym)
        return;
    const struct st_meta *m = st_meta_of(&a->st, sym);
    const struct st_quote *q = st_quote_of(&a->st, sym);
    const char *cur = m && m->currency[0] ? m->currency : tr("its currency");
    char now[200], price[40], pct[24];
    st_price_text(&a->st, sym, q ? q->price : NAN, price, sizeof(price));
    pct_text(q && isfinite(q->prev) && q->prev != 0.0 ? (q->price - q->prev) / q->prev * 100.0 : NAN, pct, sizeof(pct));
    snprintf(now, sizeof(now), tr("Now %s %s, today %s. A notification comes once; empty = no alert."), price, m && m->currency[0] ? m->currency : "", pct);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 40, now, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    for (int k = 0; k < ST_ALERTS; k++) {
        struct box b = alert_field(&c, k);
        char label[120];
        if (k == ST_MOVE)
            snprintf(label, sizeof(label), tr("When today's change is at least (per cent, up or down)"));
        else
            snprintf(label, sizeof(label), tr("When the price is at or %s (%s)"), k == ST_ABOVE ? "above" : "below", cur);
        bool fired = st_alert_fired(&a->st, a->sel, k, time(NULL));
        wlwin_text(w, b.x, b.y - LM_FONT_H - 6, label, 1, lm_theme.text_dim, b.w - (fired ? 130 : 0));
        if (fired) {                                                    /* (saved again with the same level it stays fired) */
            const char *t = k == ST_MOVE ? tr("Fired today") : tr("Fired");
            wlwin_text(w, b.x + b.w - lm_font_text_width(t), b.y - LM_FONT_H - 6, t, 1, lm_theme.btn_amber_lit, 0);
        }
        paint_field(w, b, a->al[k], a->afocus == k);
    }
    const char *bl[3] = { N_("Save"), N_("No alerts"), N_("Cancel") };
    uint32_t cols[3] = { lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_grey };
    wlcard_buttons(w, &c, bl, 3, cols, a->ac_hover, a->ac_down, lm_theme.on_colour);
}

/* ---- help ---- */

static const char *const HP_WELCOME[] = {
    "# Stocks",
    N_("The shares, funds and coins you follow, with today's price and curve, a chart of one of them from a day to five years, and what your holdings are "
    "worth in euros."),
    "",
    N_("- Watchlist: every symbol you added, its price, today's change and today's curve (the dashed line is yesterday's close). Click one to see its chart."),
    N_("- Holdings: the ones you have some of, what they are worth today in euros, today's change and your gain on what you paid."),
    N_("- A dot after a symbol in the list means you have some."),
    "",
    N_("The prices come from Yahoo Finance without a key; most markets' prices are 15 minutes or more late. This is not advice to buy or sell."),
};
static const char *const HP_KEYS[] = {
    "# Keys",
    "|1|Watchlist",
    "|2|Holdings",
    N_("|A  Ctrl+F|Add a stock, a fund or a coin"),
    N_("|H|Say how many of the chosen one you have and what you paid"),
    N_("|B|Price alerts of the chosen one"),
    N_("|Delete|Remove the chosen one from the list"),
    N_("|Ctrl+Z|Put back the one just removed"),
    N_("|Up  Down|Choose another"),
    N_("|Ctrl+Up  Ctrl+Down|Move the chosen one in the list (or drag its row)"),
    N_("|Drag the divider|The list wider or narrower (a double click puts it back)"),
    N_("|Left  Right|The chart's range: 1D 5D 1M 6M 1Y 5Y"),
    N_("|C|Put the stocks card on the desktop, or take it away"),
    N_("|F5  Ctrl+R|Fetch the prices again"),
    N_("|F1|This help"),
    N_("|Ctrl+Q|Quit"),
};
static const char *const HP_MORE[] = {
    "# Symbols",
    N_("The symbols are Yahoo Finance's: AAPL or NVDA on the American markets, SAP.DE on Xetra, NOKIA.HE in Helsinki, LHV1T.TL or TAL1T.TL on the Tallinn "
    "exchange, BTC-USD or ETH-EUR for coins. A search by name finds them: A, then type."),
    "# Price alerts",
    N_("B (or the bell button) sets up to three alerts for the chosen one: when the price is at or above a level, when it is at or below one, and when "
    "today's change from the last close is at least so many per cent, up or down. A notification card comes once for a level (change the level and it "
    "is armed again); the change alert once a day. A bell after a symbol in the list says it has alerts: bright while one waits."),
    N_("The alerts are watched by a small process without a window (mellagui-stocks --alerts) that this window starts and that goes on after the window is "
    "closed; it stops by itself when no alert waits. After MellaGUI starts again it is started by this window or by the stocks card on the desktop: "
    "put the card on the desktop (C) and the alerts are watched from the start of the session. Only prices of the last 15 minutes count."),
    "# Holdings in euros",
    N_("A holding is worth the price times how many you have, turned into euros at today's rate of its currency (fetched with the prices). The gain is "
    "counted from the price you paid, also at today's rate."),
    "# The desktop card",
    N_("C puts a card on the desktop with the first symbols of the list, their prices and curves, and today's change of your holdings; it stays there when "
    "MellaGUI starts again. A double click on it opens this window."),
    "# Where it is kept",
    N_("The list and the holdings: stocks.conf in the config folder (~/.config/mellagui). The prices: the cache folder (~/.cache/mellagui/stocks), shared "
    "with the card. The prices are fetched every minute while the window is open, the card's every two minutes."),
};
static const struct wlhelp_page HELP[] = {
    { N_("Stocks"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("More"), HP_MORE, WLHELP_N(HP_MORE) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(820, a->win.bw - 16);
    c->h = LM_MIN(540, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Stocks - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

/* ---- the whole picture ---- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    const struct stocks *s = &a->st;
    static const char *const VN[V_COUNT] = { "list", "portfolio" };
    static const char *const PN[5] = { "none", "add", "holding", "help", "alerts" };
    const char *sym = sel_sym(a);
    {
        struct box tb = total_box(a);
        fprintf(f, "total %d %d %d %d\n", tb.x, tb.y, tb.w, tb.h);
    }
    fprintf(f, "cur %s %d %d %d %d %d %d %d %d\n", st_total_cur(s), a->curbtn[0].x, a->curbtn[0].y, a->curbtn[0].w, a->curbtn[0].h, a->curbtn[1].x,
            a->curbtn[1].y, a->curbtn[1].w, a->curbtn[1].h);
    fprintf(f, "split x=%d list_w=%d spark=%d\n", divider_x(a), list_w(a), spark_w(list_right(a) - list_x()));
    fprintf(f, "state view=%s prompt=%s n=%d sel=%d sym=%s range=%s busy=%d card=%d failed=%d quotes=%d metas=%d armed=%d\n", VN[a->view], PN[a->prompt],
            s->n, a->sel, sym ? sym : "-", st_range_name(a->range), st_busy(s), a->card_on, s->failed, s->nq, s->nmeta, st_alerts_armed(s, time(NULL)));
    for (int i = 0; i < s->n; i++) {
        const struct st_quote *q = st_quote_of(s, s->item[i].sym);
        int r = i - a->ltop;
        bool shown = a->view == V_LIST && r >= 0 && r < list_rows(a);
        time_t now = time(NULL);
        fprintf(f, "row %d %s %d %d %d %d price=%.6g prev=%.6g qty=%.10g cost=%.10g above=%.10g below=%.10g move=%.10g fired=%c%c%c name=%s\n", i,
                s->item[i].sym, shown ? list_x() : -1, shown ? list_y() + r * ROW_H : -1, list_right(a) - list_x(), ROW_H, q ? q->price : NAN,
                q ? q->prev : NAN, s->item[i].qty, s->item[i].cost, s->item[i].above, s->item[i].below, s->item[i].move,
                st_alert_fired(s, i, ST_ABOVE, now) ? 'A' : '-', st_alert_fired(s, i, ST_BELOW, now) ? 'B' : '-', st_alert_fired(s, i, ST_MOVE, now) ? 'M' : '-',
                st_name(s, s->item[i].sym));
    }
    if (a->view == V_LIST && sym) {
        const struct st_chart *c = &s->chart;
        bool ours = !strcmp(c->sym, sym) && c->range == a->range && c->ok;
        fprintf(f, "chart %d %d %d %d n=%d hover=%d\n", a->chart_box.x, a->chart_box.y, a->chart_box.w, a->chart_box.h, ours ? c->n : 0, a->chart_hover);
        for (int r = 0; r < ST_RANGES; r++)
            fprintf(f, "rbtn %s %d %d %d %d\n", st_range_name(r), a->rbtn[r].x, a->rbtn[r].y, a->rbtn[r].w, a->rbtn[r].h);
        static const char *const DN[3] = { "holding", "remove", "alerts" };
        for (int k = 0; k < 3; k++)
            fprintf(f, "dbtn %s %d %d %d %d\n", DN[k], a->dbtn[k].x, a->dbtn[k].y, a->dbtn[k].w, a->dbtn[k].h);
    }
    struct worth wo = worth_of(s);
    fprintf(f, "worth value=%.2f day=%.2f gain=%.2f paid=%.2f known=%d held=%d\n", wo.value, wo.day, wo.gain, wo.paid, wo.known, wo.held);
    if (a->view == V_PORT) {
        int idx[ST_MAX], n = held(a, idx, ST_MAX), rows = port_rows(a);
        for (int r = 0; r < rows && a->ptop + r < n; r++)
            fprintf(f, "prow %d %s %d %d\n", idx[a->ptop + r], s->item[idx[a->ptop + r]].sym, list_x() + 20, port_y() + 30 + r * 34 + 16);
        struct wlsbar sb;
        port_sbar(a, &sb);
        fprintf(f, "sbar holdings %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
    } else {
        struct wlsbar sb;
        list_sbar(a, &sb);
        fprintf(f, "sbar list %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
    }
    if (a->prompt == P_ADD) {
        struct wlcard c;
        add_rect(a, &c);
        fprintf(f, "card %d %d %d %d\nquery %s\nsearched %s\n", c.x, c.y, c.w, c.h, a->query, s->query);
        int rows = found_rows(&c);
        for (int r = 0; r < rows && a->ftop + r < s->nfound; r++)
            fprintf(f, "found %d %s %d %d %s\n", a->ftop + r, s->found[a->ftop + r].sym, c.x + WLCARD_PAD + 10, found_y(&c) + r * FOUND_H + FOUND_H / 2,
                    a->ftop + r == a->fsel ? "*" : "-");
        struct wlsbar sb;
        found_sbar(a, &c, &sb);
        fprintf(f, "sbar found %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
    } else if (a->prompt == P_ALERT) {
        struct wlcard c;
        alert_rect(a, &c);
        fprintf(f, "card %d %d %d %d\nalerts above=%s below=%s move=%s focus=%d\n", c.x, c.y, c.w, c.h, a->al[0], a->al[1], a->al[2], a->afocus);
        for (int k = 0; k < 3; k++) {
            int bx, by, bw, bh;
            wlcard_button_rect(&c, k, 3, &bx, &by, &bw, &bh);
            fprintf(f, "cbtn %d %d %d\n", k, bx + bw / 2, by + bh / 2);
        }
    } else if (a->prompt == P_HOLD) {
        struct wlcard c;
        hold_rect(a, &c);
        fprintf(f, "card %d %d %d %d\nfields qty=%s cost=%s focus=%d\n", c.x, c.y, c.w, c.h, a->qty, a->cost, a->focus);
    }
    struct wlrail L;
    rails(a, &L);
    int ys[WLRAIL_MAX];
    wlrail_layout(&L, ys);
    for (int i = 0; i < L.n; i++)
        fprintf(f, "btn %d %d %d\n", i, L.x + WLRAIL_W / 2, ys[i] + WLRAIL_W / 2);
    if (a->msg[0] && now_ms() - a->msg_ms < 4000)
        fprintf(f, "msg %s\n", a->msg);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static bool over_divider(const struct app *a, double px, double py)
{
    return fabs(px - divider_x(a)) <= DIVIDER_GRAB && py >= HEAD_H && py < a->win.bh - STAT_H - 8;
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    if (a->view == V_LIST) {
        paint_list(a);
        paint_detail(a);
        int d = divider_x(a);
        bool hot = a->split_drag || (a->prompt == P_NONE && a->has_pointer && over_divider(a, a->px, a->py));
        if (hot)                                                        /* (it shows only under the pointer: drag it, a double click puts it back) */
            wlwin_fill(w, d - 1, HEAD_H, 3, w->bh - STAT_H - HEAD_H - 8, lm_theme.accent);
    } else {
        paint_port(a);
    }
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = lm_font_text_width(a->msg) + 28, x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - STAT_H - LM_FONT_H - 26;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, 0);
    }
    stat_line(a);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt == P_ADD)
        paint_add(a);
    else if (a->prompt == P_HOLD)
        paint_hold(a);
    else if (a->prompt == P_ALERT)
        paint_alert(a);
    else if (a->prompt == P_HELP)
        paint_help(a);
    write_dump(a);
}

/* ================================================================ doing ================================================================ */

static void choose(struct app *a, int i)
{
    if (a->st.n <= 0) {
        a->sel = -1;
        st_want_chart(&a->st, NULL, a->range);
        return;
    }
    a->sel = LM_CLAMP(i, 0, a->st.n - 1);
    int rows = list_rows(a);
    if (a->sel < a->ltop)
        a->ltop = a->sel;
    else if (a->sel >= a->ltop + rows)
        a->ltop = a->sel - rows + 1;
    st_want_chart(&a->st, a->st.item[a->sel].sym, a->range);
    a->win.redraw = true;
}

static void set_range(struct app *a, int r)
{
    a->range = LM_CLAMP(r, 0, ST_RANGES - 1);
    if (sel_sym(a))
        st_want_chart(&a->st, sel_sym(a), a->range);
    a->win.redraw = true;
}

static void card_toggle(struct app *a)
{
    int r = deskcard_toggle("stocks", "300x230", "The stocks you watch, on the desktop; written by mellagui-stocks");
    a->card_on = r != 0;
    say(a, r == 0 ? tr("The stocks card is off the desktop") : r == 1 ? tr("The stocks are now a card on the desktop") : tr("The card shows now, but could not be saved for the next time"));
}

static void open_add(struct app *a)
{
    a->prompt = P_ADD;
    a->query[0] = 0;
    a->query_ms = 0;
    a->fsel = 0;
    a->ftop = 0;
    a->fc_hover = a->fc_down = -1;
    st_search(&a->st, "");
    a->win.redraw = true;
}

static void add_symbol(struct app *a, const char *sym)
{
    int there = st_find(&a->st, sym);
    if (there >= 0) {
        a->prompt = P_NONE;
        a->view = V_LIST;
        choose(a, there);
        say(a, tr("%s is in the list already"), sym);
        return;
    }
    if (!st_add(&a->st, sym)) {
        say(a, a->st.n >= ST_MAX ? tr("The list is full (%d)") : tr("\"%s\" is not a symbol"), a->st.n >= ST_MAX ? ST_MAX : 0, sym);
        if (a->st.n < ST_MAX)
            say(a, tr("\"%s\" is not a symbol"), sym);
        return;
    }
    if (!st_save(&a->st))
        say(a, tr("The list could not be saved"));
    else
        say(a, "%s added", a->st.item[a->st.n - 1].sym);
    a->prompt = P_NONE;
    a->view = V_LIST;
    choose(a, a->st.n - 1);
}

static void add_chosen(struct app *a)
{
    const struct stocks *s = &a->st;
    bool current = !strcmp(s->query, a->query) && a->query[0] && !a->query_ms;
    if (current && s->nfound && a->fsel >= 0 && a->fsel < s->nfound)
        add_symbol(a, s->found[a->fsel].sym);
    else if (a->query[0])
        add_symbol(a, a->query);
}

static void open_hold(struct app *a)
{
    const char *sym = sel_sym(a);
    if (!sym)
        return;
    const struct st_item *it = &a->st.item[a->sel];
    a->prompt = P_HOLD;
    a->focus = 0;
    a->hc_hover = a->hc_down = -1;
    if (it->qty > 0.0)
        snprintf(a->qty, sizeof(a->qty), "%.10g", it->qty);
    else
        a->qty[0] = 0;
    if (it->cost > 0.0)
        snprintf(a->cost, sizeof(a->cost), "%.10g", it->cost);
    else
        a->cost[0] = 0;
    wltext_end(a->qty);
    wltext_end(a->cost);
    a->win.redraw = true;
}

/* A number as people write it: "1 234,5" or "1234.5". NAN when it is none. */
static double read_number(const char *t)
{
    char b[40];
    size_t o = 0;
    for (const char *c = t; *c && o + 1 < sizeof(b); c++) {
        if (*c == ' ' || *c == '\'')
            continue;
        b[o++] = *c == ',' ? '.' : *c;
    }
    b[o] = 0;
    if (!o)
        return 0.0;
    char *end;
    double v = strtod(b, &end);
    return *end || !isfinite(v) || v < 0.0 ? NAN : v;
}

static void hold_save(struct app *a, bool clear)
{
    if (a->sel < 0 || a->sel >= a->st.n)
        return;
    struct st_item *it = &a->st.item[a->sel];
    if (clear) {
        it->qty = it->cost = 0.0;
    } else {
        double q = read_number(a->qty), c = read_number(a->cost);
        if (isnan(q) || isnan(c)) {
            say(a, tr("Write numbers: 12 or 3.5 (a comma works too)"));
            return;
        }
        it->qty = q;
        it->cost = q > 0.0 ? c : 0.0;
    }
    a->prompt = P_NONE;
    say(a, st_save(&a->st) ? (it->qty > 0.0 ? tr("The holding of %s is kept") : tr("No holding of %s")) : tr("The list could not be saved"), it->sym);
}

static void open_alert(struct app *a)
{
    if (!sel_sym(a))
        return;
    const struct st_item *it = &a->st.item[a->sel];
    a->prompt = P_ALERT;
    a->afocus = 0;
    a->ac_hover = a->ac_down = -1;
    const double v[ST_ALERTS] = { it->above, it->below, it->move };
    for (int k = 0; k < ST_ALERTS; k++) {
        if (v[k] > 0.0)
            snprintf(a->al[k], sizeof(a->al[k]), "%.10g", v[k]);
        else
            a->al[k][0] = 0;
        wltext_end(a->al[k]);
    }
    a->win.redraw = true;
}

static void alert_save(struct app *a, bool clear)
{
    if (a->sel < 0 || a->sel >= a->st.n)
        return;
    struct st_item *it = &a->st.item[a->sel];
    double v[ST_ALERTS] = { 0.0, 0.0, 0.0 };
    if (!clear)
        for (int k = 0; k < ST_ALERTS; k++) {
            v[k] = read_number(a->al[k]);
            if (isnan(v[k])) {
                say(a, tr("Write numbers: 210 or 3.5 (a comma works too)"));
                return;
            }
        }
    if (!clear && v[ST_ABOVE] > 0.0 && v[ST_BELOW] > 0.0 && v[ST_BELOW] >= v[ST_ABOVE]) {
        say(a, tr("The lower price has to be below the higher one"));
        return;
    }
    it->above = v[ST_ABOVE];
    it->below = v[ST_BELOW];
    it->move = v[ST_MOVE];
    a->prompt = P_NONE;
    if (!st_save(&a->st)) {
        say(a, tr("The list could not be saved"));
        return;
    }
    bool any = it->above > 0.0 || it->below > 0.0 || it->move > 0.0;
    if (st_alerts_armed(&a->st, time(NULL)))
        st_alerts_spawn();
    say(a, any ? tr("The alerts of %s are kept: a notification comes when one is reached") : tr("No alerts of %s"), it->sym);
}

static void remove_chosen(struct app *a)
{
    if (a->sel < 0 || a->sel >= a->st.n)
        return;
    a->removed = a->st.item[a->sel];
    a->removed_at = a->sel;
    st_remove(&a->st, a->sel);
    st_save(&a->st);
    say(a, tr("%s removed. Ctrl+Z puts it back"), a->removed.sym);
    choose(a, LM_MIN(a->sel, a->st.n - 1));
}

static void undo_remove(struct app *a)
{
    if (!a->removed.sym[0] || a->st.n >= ST_MAX || st_find(&a->st, a->removed.sym) >= 0)
        return;
    int at = LM_CLAMP(a->removed_at, 0, a->st.n);
    memmove(&a->st.item[at + 1], &a->st.item[at], sizeof(a->st.item[0]) * (size_t)(a->st.n - at));
    a->st.item[at] = a->removed;
    a->st.n++;
    st_save(&a->st);
    say(a, tr("%s is back"), a->removed.sym);
    a->removed.sym[0] = 0;
    choose(a, at);
}

static void refresh(struct app *a)
{
    st_refresh(&a->st);
    say(a, tr("Fetching the prices again..."));
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_LIST: a->view = V_LIST; break;
    case B_PORT: a->view = V_PORT; break;
    case B_ADD: open_add(a); break;
    case B_CARD: card_toggle(a); break;
    case B_REFRESH: refresh(a); break;
    case B_HELP:
        a->prompt = P_HELP;
        a->help_hover = a->help_down = -1;
        wlhelp_open(&a->help);
        break;
    default: break;
    }
    a->win.redraw = true;
}

/* ================================================================ input ================================================================ */

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        wlhelp_motion(&a->help, &c, a->px, a->py);
        a->help_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->help_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlhelp_press(&a->help, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->help_down < 0)
        wlhelp_release(&a->help, &c, a->px, a->py);
    else if (a->help_down == k)
        a->prompt = P_NONE;
    a->help.grab = -1;
    a->help_down = -1;
}

static void add_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    add_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            a->ftop = LM_MAX(0, a->ftop + (lm_fixed_to_double(args[2].f) > 0 ? 2 : -2));
        return;
    }
    int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
    struct wlsbar sb;
    found_sbar(a, &c, &sb);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (a->fsb_grab >= 0) {
            a->ftop = wlsbar_drag(&sb, a->py, a->fsb_grab);
            return;
        }
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->fc_hover = k;
        int f = found_at(a, &c, a->px, a->py);
        if (f >= 0)
            a->fsel = f;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        int top = 0, r = wlsbar_press(&sb, a->px, a->py, &top, &a->fsb_grab);
        if (r) {
            if (r == 2) {
                a->ftop = top;
                a->fsb_grab = -1;
            }
            return;
        }
        struct box fb = field_box(&c);
        int f = found_at(a, &c, a->px, a->py);
        if (in_box(fb, a->px, a->py))
            wltext_click(a->query, (int)(a->px - fb.x - 8), false);
        else if (f >= 0 && !a->query_ms) {
            a->fsel = f;
            add_chosen(a);
        } else if (k >= 0)
            a->fc_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    a->fsb_grab = -1;
    if (a->fc_down >= 0 && a->fc_down == k) {
        if (k == 0)
            add_chosen(a);
        else
            a->prompt = P_NONE;
    }
    a->fc_down = -1;
}

static void hold_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    hold_rect(a, &c);
    a->win.redraw = true;
    int k = wlcard_button_at(&c, 3, (int)a->px, (int)a->py);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->hc_hover = k;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        for (int f = 0; f < 2; f++) {
            struct box b = hold_field(&c, f);
            if (in_box(b, a->px, a->py)) {
                a->focus = f;
                wltext_click(f ? a->cost : a->qty, (int)(a->px - b.x - 8), false);
                return;
            }
        }
        if (k >= 0)
            a->hc_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->hc_down >= 0 && a->hc_down == k) {
        if (k == 0)
            hold_save(a, false);
        else if (k == 1)
            hold_save(a, true);
        else
            a->prompt = P_NONE;
    }
    a->hc_down = -1;
}

static void alert_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    alert_rect(a, &c);
    a->win.redraw = true;
    int k = wlcard_button_at(&c, 3, (int)a->px, (int)a->py);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->ac_hover = k;
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        for (int f = 0; f < ST_ALERTS; f++) {
            struct box b = alert_field(&c, f);
            if (in_box(b, a->px, a->py)) {
                a->afocus = f;
                wltext_click(a->al[f], (int)(a->px - b.x - 8), false);
                return;
            }
        }
        if (k >= 0)
            a->ac_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->ac_down >= 0 && a->ac_down == k) {
        if (k == 0)
            alert_save(a, false);
        else if (k == 1)
            alert_save(a, true);
        else
            a->prompt = P_NONE;
    }
    a->ac_down = -1;
}

/* The pointer moved while it holds a row: past 6 px the row goes to the place under the pointer (the list's order, saved on release). */
static void row_drag_to(struct app *a)
{
    if (!a->rdrag_moved && fabs(a->py - a->rdrag_y0) < 6)
        return;
    a->rdrag_moved = true;
    int rows = list_rows(a), to;
    if (a->py < list_y())
        to = LM_MAX(0, a->ltop - 1);                                    /* (above the list: one up, it scrolls) */
    else
        to = a->ltop + (int)((a->py - list_y()) / ROW_H);
    to = LM_CLAMP(to, 0, a->st.n - 1);
    if (to >= a->ltop + rows)
        to = LM_MIN(a->st.n - 1, a->ltop + rows);                     /* (below: one down, it scrolls) */
    while (a->rdrag != to) {
        int d = to > a->rdrag ? 1 : -1;
        st_move(&a->st, a->rdrag, d);
        a->rdrag += d;
    }
    choose(a, a->rdrag);                                                /* (the chosen one follows; the list scrolls to it) */
}

/* A scroll bar of the page: true when it took the event. */
/* stocks-window.conf beside stocks.conf (stocks.h: st_wconf_get / put): list-width=PX, 0 = its share of the window; total=EUR|USD */
static void window_conf_read(struct app *a)
{
    char v[32];
    if (st_wconf_get(&a->st, "list-width", v, sizeof(v)))
        a->list_px = LM_CLAMP(atoi(v), 0, 4000);
}

static void window_conf_save(struct app *a)
{
    char v[16];
    snprintf(v, sizeof(v), "%d", a->list_px);
    st_wconf_put(&a->st, "list-width", v);
}

/* The divider between the watchlist and the detail: drag it, a double click puts it back. True when it took the event. */
static bool split_event(struct app *a, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION && a->split_drag) {
        int want = (int)a->px - 9 - list_x();
        a->list_px = LM_MAX(LIST_MIN, want);
        a->list_px = list_w(a);                                         /* (kept as it is shown: within the window's room) */
        a->div_click_ms = 0;                                            /* (a drag is no half of a double click) */
        a->win.redraw = true;
        return true;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return false;
    if (args[3].u == 0) {
        if (!a->split_drag)
            return false;
        a->split_drag = false;
        window_conf_save(a);
        a->win.redraw = true;
        return true;
    }
    if (!over_divider(a, a->px, a->py))
        return false;
    uint32_t t = now_ms();
    if (a->div_click_ms && t - a->div_click_ms < (uint32_t)lm_metrics.double_click_ms) {
        a->list_px = 0;
        a->div_click_ms = 0;
        window_conf_save(a);
    } else {
        a->div_click_ms = t;
        a->split_drag = true;
    }
    a->win.redraw = true;
    return true;
}

static bool sbar_event(struct app *a, struct wlsbar *sb, int *top, int *grab, uint32_t op, const union lm_arg *args)
{
    if (op == LM_WL_POINTER_EVT_MOTION && *grab >= 0) {
        *top = wlsbar_drag(sb, a->py, *grab);
        a->win.redraw = true;
        return true;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        *grab = -1;
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
        int t = 0, r = wlsbar_press(sb, a->px, a->py, &t, grab);
        if (r) {
            if (r == 2) {
                *top = t;
                *grab = -1;
            }
            a->win.redraw = true;
            return true;
        }
    }
    return false;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = -1;
        a->has_pointer = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        wlrail_release(&a->ran);
    if (a->prompt == P_HELP) {
        help_pointer(a, op, args);
        return;
    }
    if (a->prompt == P_ADD) {
        add_pointer(a, op, args);
        return;
    }
    if (a->prompt == P_HOLD) {
        hold_pointer(a, op, args);
        return;
    }
    if (a->prompt == P_ALERT) {
        alert_pointer(a, op, args);
        return;
    }
    if (a->rdrag >= 0) {                                                /* a row held */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            row_drag_to(a);
            w->redraw = true;
            return;
        }
        if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 0) {
            if (a->rdrag_moved && !st_save(&a->st))
                say(a, tr("The list could not be saved"));
            a->rdrag = -1;
            w->redraw = true;
            return;
        }
    }
    struct wlsbar sb;
    if (a->view == V_LIST) {
        list_sbar(a, &sb);
        if (sbar_event(a, &sb, &a->ltop, &a->lsb_grab, op, args))
            return;
    } else {
        port_sbar(a, &sb);
        if (sbar_event(a, &sb, &a->ptop, &a->psb_grab, op, args))
            return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        if (args[1].u != 0)
            return;
        if (a->view == V_LIST && a->px < list_x() + list_w(a))
            a->ltop = LM_MAX(0, a->ltop + (v > 0 ? 1 : -1));
        else if (a->view == V_LIST && in_box(a->chart_box, a->px, a->py))
            set_range(a, a->range + (v > 0 ? 1 : -1));
        else if (a->view == V_PORT)
            a->ptop = LM_MAX(0, a->ptop + (v > 0 ? 1 : -1));
        w->redraw = true;
        return;
    }
    if (a->view == V_LIST && split_event(a, op, args))
        return;
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->hover = wlrail_at(&L, a->px, a->py);
        w->redraw = true;                                               /* (the rows, the chart's point and the buttons follow the pointer) */
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272 || args[3].u != 1)
        return;
    int bi = wlrail_at(&L, a->px, a->py);
    if (bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        press_button(a, bi);
        return;
    }
    if (a->view == V_PORT) {
        for (int k = 0; k < 2; k++)
            if (in_box(a->curbtn[k], a->px, a->py)) {
                if (!st_total_set(&a->st, k ? "USD" : "EUR"))
                    say(a, tr("The choice could not be kept"));
                a->win.redraw = true;
                return;
            }
        int i = port_at(a, a->px, a->py);
        if (i >= 0) {
            a->view = V_LIST;
            choose(a, i);
        }
        return;
    }
    if (in_box(total_box(a), a->px, a->py)) {
        a->view = V_PORT;
        a->win.redraw = true;
        return;
    }
    int row = list_at(a, a->px, a->py);
    if (row >= 0) {
        choose(a, row);
        a->rdrag = row;                                                 /* (held: a drag moves it in the list) */
        a->rdrag_moved = false;
        a->rdrag_y0 = a->py;
        return;
    }
    for (int r = 0; r < ST_RANGES; r++)
        if (in_box(a->rbtn[r], a->px, a->py)) {
            set_range(a, r);
            return;
        }
    if (in_box(a->dbtn[0], a->px, a->py))
        open_hold(a);
    else if (in_box(a->dbtn[1], a->px, a->py))
        remove_chosen(a);
    else if (in_box(a->dbtn[2], a->px, a->py))
        open_alert(a);
}

static void field_key(struct app *a, char *buf, size_t max, uint32_t ks, const char *txt, int tl)
{
    if (wltext_edit(&a->clip, buf, max, ks, a->win.mods))
        return;
    (void)txt;
    (void)tl;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    txt[tl > 0 ? tl : 0] = 0;
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    if (ctrl && c == 'q') {
        w->running = false;
        return;
    }
    if (a->prompt == P_HELP) {
        struct wlcard hc;
        help_rect(a, &hc);
        if (ks == LM_KS_Escape || ks == LM_KS_F1 || ks == LM_KS_Return)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
        else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
        else if (c >= '1' && c <= '9')
            wlhelp_nav(&a->help, &hc, WLHELP_PAGE, c - '1');
        return;
    }
    if (a->prompt == P_ADD) {
        struct wlcard ac;
        add_rect(a, &ac);
        int rows = found_rows(&ac);
        if (ks == LM_KS_Escape) {
            a->prompt = P_NONE;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            if (a->query_ms) {                                          /* typed and not searched yet: search now, add when it answers */
                a->query_ms = 0;
                st_search(&a->st, a->query);
            } else {
                add_chosen(a);
            }
        } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
            a->fsel = LM_CLAMP(a->fsel + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(0, a->st.nfound - 1));
            if (a->fsel < a->ftop)
                a->ftop = a->fsel;
            else if (a->fsel >= a->ftop + rows)
                a->ftop = a->fsel - rows + 1;
        } else {
            char before[64];
            snprintf(before, sizeof(before), "%s", a->query);
            field_key(a, a->query, sizeof(a->query), ks, txt, tl);
            if (strcmp(before, a->query)) {
                a->query_ms = now_ms();
                a->fsel = 0;
                a->ftop = 0;
                if (!a->query[0]) {
                    a->query_ms = 0;
                    st_search(&a->st, "");
                }
            }
        }
        return;
    }
    if (a->prompt == P_ALERT) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            alert_save(a, false);
        else if (ks == LM_KS_Tab || ks == LM_KS_Down)
            a->afocus = (a->afocus + 1) % ST_ALERTS;
        else if (ks == LM_KS_Up)
            a->afocus = (a->afocus + ST_ALERTS - 1) % ST_ALERTS;
        else
            field_key(a, a->al[a->afocus], sizeof(a->al[0]), ks, txt, tl);
        return;
    }
    if (a->prompt == P_HOLD) {
        if (ks == LM_KS_Escape)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            hold_save(a, false);
        else if (ks == LM_KS_Tab || ks == LM_KS_Up || ks == LM_KS_Down)
            a->focus = !a->focus;
        else
            field_key(a, a->focus ? a->cost : a->qty, a->focus ? sizeof(a->cost) : sizeof(a->qty), ks, txt, tl);
        return;
    }
    if (ctrl) {
        if (c == 'r')
            refresh(a);
        else if (c == 'f')
            open_add(a);
        else if (c == 'z')
            undo_remove(a);
        else if ((ks == LM_KS_Up || ks == LM_KS_Down) && a->sel >= 0) {
            int d = ks == LM_KS_Up ? -1 : 1, to = a->sel + d;
            if (to >= 0 && to < a->st.n) {
                st_move(&a->st, a->sel, d);
                st_save(&a->st);
                choose(a, to);
            }
        }
        return;
    }
    if (c == '1')
        a->view = V_LIST;
    else if (c == '2')
        a->view = V_PORT;
    else if (c == 'a' || c == 'n')
        open_add(a);
    else if (c == 'h')
        open_hold(a);
    else if (c == 'b')
        open_alert(a);
    else if (c == 'c')
        card_toggle(a);
    else if (ks == LM_KS_Delete && a->view == V_LIST)
        remove_chosen(a);
    else if (ks == LM_KS_F1 + 4)
        refresh(a);
    else if (ks == LM_KS_F1) {
        a->prompt = P_HELP;
        a->help_hover = a->help_down = -1;
        wlhelp_open(&a->help);
    } else if (ks == LM_KS_Up || ks == LM_KS_Down)
        choose(a, a->sel + (ks == LM_KS_Up ? -1 : 1));
    else if (ks == LM_KS_Left || ks == LM_KS_Right)
        set_range(a, a->range + (ks == LM_KS_Left ? -1 : 1));
    else if (ks == LM_KS_Home)
        choose(a, 0);
    else if (ks == LM_KS_End)
        choose(a, a->st.n - 1);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    int bad = st_selftest();
    if (fabs(read_number("1 234,5") - 1234.5) > 1e-9 || read_number("") != 0.0 || !isnan(read_number("abc")) || !isnan(read_number("-3"))) {
        fprintf(stderr, "selftest: read_number\n");
        bad++;
    }
    char t[40];
    money_text("\xe2\x82\xac", -1234.567, true, t, sizeof(t));
    if (strcmp(t, "-1 234.57 \xe2\x82\xac")) {
        fprintf(stderr, "selftest: eur_text %s\n", t);
        bad++;
    }
    printf("mellagui-stocks selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* The first start: a list to begin with (one of each market), saved so that the card has it too. */
static void first_list(struct stocks *s)
{
    struct stat;
    if (access(s->conf, F_OK) == 0)
        return;
    static const char *const START[] = { "AAPL", "NVDA", "SAP.DE", "NOKIA.HE", "LHV1T.TL", "TAL1T.TL", "BTC-USD", "ETH-USD" };
    for (size_t i = 0; i < sizeof(START) / sizeof(START[0]); i++)
        st_add(s, START[i]);
    st_save(s);
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 1080, win_h = 720;
    enum view view = V_LIST;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--alerts"))
            return st_alerts_daemon();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else if (!strcmp(argv[i], "--view") && v) {
            view = !strcmp(v, "portfolio") ? V_PORT : V_LIST;
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-stocks [--size WxH] [--view list|portfolio] | --alerts | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_STOCKS_DUMP");
    signal(SIGCHLD, SIG_DFL);
    static struct app a;
    a.hover = -1;
    a.lsb_grab = a.psb_grab = a.fsb_grab = -1;
    a.chart_hover = -1;
    a.sel = -1;
    a.removed_at = -1;
    a.rdrag = -1;
    st_init(&a.st, 60);
    window_conf_read(&a);
    first_list(&a.st);
    if (st_alerts_armed(&a.st, time(NULL)))                             /* (the alerts' process: started if it does not run) */
        st_alerts_spawn();
    a.view = view;
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    a.card_on = deskcard_pid("stocks") != 0;
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .global = global_event };
    if (wlwin_connect(&a.win, "mellagui-stocks", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Stocks"), "mellagui.stocks", win_w, win_h, 640, 420) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    choose(&a, 0);
    while (a.win.running) {
        time_t now = time(NULL);
        if (st_tick(&a.st, now)) {
            if (a.sel >= a.st.n || (a.sel < 0 && a.st.n))
                choose(&a, a.sel < 0 ? 0 : a.st.n - 1);
            a.win.redraw = true;
        }
        int64_t ms = now_ms();
        if (a.prompt == P_ADD && a.query_ms && ms - a.query_ms >= 350) {     /* a pause in the typing: search */
            a.query_ms = 0;
            st_search(&a.st, a.query);
            a.win.redraw = true;
        }
        if (ms - a.card_checked > 3000) {
            a.card_checked = ms;
            bool on = deskcard_pid("stocks") != 0;
            if (on != a.card_on) {
                a.card_on = on;
                a.win.redraw = true;
            }
        }
        if (a.msg[0] && ms - a.msg_ms >= 4000 && ms - a.msg_ms < 4300)
            a.win.redraw = true;
        static time_t minute;
        if (now / 60 != minute) {                                      /* (the market's "open" changes with the clock) */
            minute = now / 60;
            a.win.redraw = true;
        }
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int want = st_busy(&a.st) || a.st.f_search.pid > 0 || a.query_ms ? 100 : 2000;
        if (a.msg[0] && ms - a.msg_ms < 4300)
            want = LM_MIN(want, 300);
        if (timeout < 0 || timeout > want)
            timeout = want;
        if (!wlwin_step(&a.win, timeout))
            break;
    }
    st_free(&a.st);
    wlwin_destroy(&a.win);
    return 0;
}
