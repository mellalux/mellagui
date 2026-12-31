/*
 * mellagui-equalizer: the equalizer of the whole computer (the engine is client/eq.c; read eq.h).
 *
 *   mellagui-equalizer              the window: ten bands and a preamp, presets (built-in ones and the user's own), an On / Off switch
 *   mellagui-equalizer --background starts the filter when the saved state says On (the compositor runs it at start-up) and ends
 *   mellagui-equalizer --selftest   the curve, the presets and the filter's configuration, without a display
 *
 * Closing the window leaves the equalizer as it is: the filter is a process of its own. $MELLAGUI_EQ_DUMP=FILE: what the window shows, after every paint
 * (for the tests).
 */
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
#include "eq.h"
#include "eqfollow.h"
#include "eqspec.h"
#include "font.h"
#include "keymap.h"
#include "loop.h"
#include "mixer.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlwin.h"
#include "../src/lang.h"

#define WIN_W 720
#define WIN_H 560
#define PAD 18
#define HEAD_H 50
#define ROW_H 34
#define KNOB_W 24
#define KNOB_H 12
#define STEP_DB 0.5
#define PRE_W 72

enum item {
    I_BAND0 = 0, I_PRE = EQ_BANDS,
    I_ONOFF, I_PRESET, I_SAVE, I_DELETE, I_RESET, I_CARD, I_NOCLIP, I_VOLMUTE, I_VOL, I_BAL, I_MONO, I_WIDTH, I_DISCO,
    I_COUNT
};

struct rc { int x, y, w, h; };

struct app {
    struct wlwin win;
    struct eq e;
    bool avail;                         /* pipewire and pw-cli are there */
    char why[160];
    int vol_x, vol_w;                   /* the volume track (set when painted) */
    int hover, drag, sel;               /* an item / the item the keys change */
    double px, py;
    char msg[200];
    int64_t msg_ms;
    bool naming;                        /* the name of a new preset is being typed */
    char field[EQ_NAME];
    struct lm_loop *loop;
    struct lm_mixer *mixer;             /* the volume of the default output (src/mixer.c: pactl / wpctl / amixer) */
    char menu_names[EQ_USER_MAX + 32][EQ_NAME];
    int nmenu;
    char user[EQ_USER_MAX][EQ_NAME];
    int nuser;
    int64_t save_at, engine_ms, retry_ms, click_ms;
    int click_item;
    bool running;                       /* the filter process is there */
    bool card_on;                       /* the card on the desktop runs */
    bool disco_on;                      /* the disco ball (mellagui-disco) runs */
    long long stamp;                    /* equalizer.conf as this program wrote or read it last */
    int64_t card_ms;
    struct eqspec *spec;                /* the level of the sound in the bands (NULL: no picture) */
    int64_t spec_ms;
    double lastlev[EQ_BANDS];
    struct spark { float x, y, vx, vy, life; int band; } sparks[160];
    int nsparks;
};

static const char *g_dump;

/* the level meter's colours, always the usual ones: green, yellow towards the end, red at the top */
static uint32_t meter_colour(double t)
{
    const uint32_t green = 0x35c05a, yellow = 0xe8cf3a, red = 0xe8453c;
    return t < 0.7 ? lm_mix_rgb(green, yellow, t / 0.7) : lm_mix_rgb(yellow, red, (t - 0.7) / 0.3);
}

static double band_hue(int item) { return eqspec_band_hue(item == I_PRE ? -1 : item); }

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

static void say(struct app *a, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = lm_mono_ms();
    a->win.redraw = true;
}

/* ================================================================ geometry ================================================================ */

struct lay {
    struct rc onoff, preset, save, del, reset, card, noclip, volmute, vol, bal, mono, wid, disco;
    struct rc graph;                    /* the curve */
    int tx0, ty0, ty1;                  /* the sliders: the first column's left edge, the track's top and bottom */
    int colw;
    int foot_y;
};

static void layout(const struct app *a, struct lay *L)
{
    int bw = a->win.bw, bh = a->win.bh;
    L->onoff = (struct rc){ bw - PAD - 104, 10, 104, 30 };
    int y = HEAD_H + 4;
    L->preset = (struct rc){ PAD, y, 200, ROW_H };
    L->save = (struct rc){ PAD + 208, y, 100, ROW_H };
    L->del = (struct rc){ PAD + 316, y, 82, ROW_H };
    L->reset = (struct rc){ PAD + 406, y, 74, ROW_H };
    L->card = (struct rc){ PAD + 488, y, 138, ROW_H };
    int y3 = y + ROW_H + 8;                                             /* the second row: balance, mono, the clipping guard */
    int cw = lm_font_text_width(tr("Prevent clipping")) + 40;
    L->noclip = (struct rc){ bw - PAD - cw, y3, cw, ROW_H };
    L->bal = (struct rc){ PAD + 64, y3, 210, ROW_H };                   /* (the track is inside it, the reading after it) */
    int mw = lm_font_text_width(tr("Mono")) + 40;
    int y4 = y3 + ROW_H + 4;                                            /* the third row: the width (the same track as the balance's) and mono */
    L->wid = (struct rc){ L->bal.x, y4, L->bal.w, ROW_H };
    L->mono = (struct rc){ L->bal.x + L->bal.w + 70, y4, mw, ROW_H };
    int dw = lm_font_text_width(tr("Disco ball")) + 40;
    L->disco = (struct rc){ bw - PAD - dw, y4, dw, ROW_H };
    L->volmute = (struct rc){ PAD + 160, 10, 66, 30 };
    int vx = L->volmute.x + 66 + 10, vend = LM_MIN(vx + 300, L->onoff.x - 20 - 52);
    L->vol = (struct rc){ vx, 10, LM_MAX(60, vend - vx), 30 };             /* (the track is in the middle of it, the percent after it) */
    L->foot_y = bh - 34;
    L->tx0 = PAD + PRE_W + 14;
    L->colw = LM_MAX(34, (bw - PAD - L->tx0) / EQ_BANDS);
    int top = y4 + ROW_H + 12;
    int gh = LM_CLAMP((bh - top - 190) * 2 / 5, 70, 170);
    L->graph = (struct rc){ L->tx0, top, L->colw * EQ_BANDS, gh };
    L->ty0 = top + gh + 44;
    L->ty1 = L->foot_y - 44;
    if (L->ty1 < L->ty0 + 60)
        L->ty1 = L->ty0 + 60;
}

static struct rc item_rect(const struct app *a, int item)
{
    struct lay L;
    layout(a, &L);
    switch (item) {
    case I_ONOFF: return L.onoff;
    case I_PRESET: return L.preset;
    case I_SAVE: return L.save;
    case I_DELETE: return L.del;
    case I_RESET: return L.reset;
    case I_CARD: return L.card;
    case I_NOCLIP: return L.noclip;
    case I_VOLMUTE: return L.volmute;
    case I_VOL: return L.vol;
    case I_BAL: return L.bal;
    case I_MONO: return L.mono;
    case I_WIDTH: return L.wid;
    case I_DISCO: return L.disco;
    case I_PRE: return (struct rc){ PAD, L.ty0 - 28, PRE_W, L.ty1 - L.ty0 + 56 };
    default: return (struct rc){ L.tx0 + item * L.colw, L.ty0 - 28, L.colw, L.ty1 - L.ty0 + 56 };
    }
}

static int db_y(const struct app *a, double db)
{
    struct lay L;
    layout(a, &L);
    double t = (EQ_MAX_DB - db) / (2 * EQ_MAX_DB);
    return L.ty0 + (int)(t * (L.ty1 - L.ty0) + 0.5);
}

/* the level a pointer at y means: in steps of half a dB, and a click near the middle is the middle */
static double y_db(const struct app *a, double y)
{
    struct lay L;
    layout(a, &L);
    double t = clampd((y - L.ty0) / (double)(L.ty1 - L.ty0), 0, 1);
    double db = floor((EQ_MAX_DB - t * 2 * EQ_MAX_DB) / STEP_DB + 0.5) * STEP_DB;
    return fabs(db) < 0.3 ? 0 : db;
}

static bool in_rc(struct rc r, double x, double y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; }

static bool preset_is_user(const struct app *a)
{
    for (int i = 0; i < a->nuser; i++)
        if (!strcasecmp(a->user[i], a->e.preset))
            return true;
    return false;
}

static int hit(const struct app *a, double x, double y)
{
    for (int i = 0; i < I_COUNT; i++) {
        if (i == I_DELETE && !preset_is_user(a))
            continue;
        if (in_rc(item_rect(a, i), x, y))
            return i;
    }
    return -1;
}

/* ================================================================ the state ================================================================ */

static void vol_changed(void *data)
{
    ((struct app *)data)->win.redraw = true;
}

static bool vol_ok(const struct app *a)
{
    const struct lm_mixer_state *st = a->mixer ? lm_mixer_state(a->mixer) : NULL;
    return st && st->ready && st->backend != LM_MIXER_NONE;
}

static void vol_set(struct app *a, int percent)
{
    if (vol_ok(a))
        lm_mixer_set_master(a->mixer, LM_CLAMP(percent, 0, 100));
}

static int vol_now(const struct app *a) { return a->mixer ? lm_mixer_state(a->mixer)->volume : 0; }

static void changed(struct app *a);

/* the balance a pointer at x means: steps of 5, and near the middle it is the middle */
static int bal_at(const struct app *a, double x)
{
    struct lay L;
    layout(a, &L);
    double t = (x - (L.bal.x + 8)) / (double)(L.bal.w - 16);
    int v = (int)lround((t * 2 - 1) * 100 / 5.0) * 5;
    return LM_CLAMP(abs(v) <= 5 ? 0 : v, -100, 100);
}

static void bal_set(struct app *a, int v)
{
    v = LM_CLAMP(v, -100, 100);
    if (v == a->e.balance)
        return;
    a->e.balance = v;
    if (!a->e.enabled)
        say(a, tr("The balance, width and mono work while the equalizer is On"));
    changed(a);
}

/* the width a pointer at x means: 0 .. 200 in steps of 5, and near the middle (100) it is the middle */
static int width_at(const struct app *a, double x)
{
    struct lay L;
    layout(a, &L);
    double t = (x - (L.wid.x + 8)) / (double)(L.wid.w - 16);
    int v = (int)lround(t * 200 / 5.0) * 5;
    return LM_CLAMP(abs(v - 100) <= 5 ? 100 : v, 0, 200);
}

static void width_set(struct app *a, int v)
{
    v = LM_CLAMP(v, 0, 200);
    if (v == a->e.width)
        return;
    a->e.width = v;
    if (!a->e.enabled)
        say(a, tr("The balance, width and mono work while the equalizer is On"));
    changed(a);
}

static void mono_toggle(struct app *a)
{
    a->e.mono = !a->e.mono;
    if (!a->e.enabled)
        say(a, tr("The balance, width and mono work while the equalizer is On"));
    changed(a);
}

static double *level_of(struct app *a, int item) { return item == I_PRE ? &a->e.preamp : &a->e.gain[item]; }

static void users_read(struct app *a) { a->nuser = eq_user_list(a->user, EQ_USER_MAX); }

/* something about the sound changed: the filter gets it, the file follows in a moment */
static void changed(struct app *a)
{
    a->save_at = lm_mono_ms() + 400;
    if (a->e.enabled)
        eq_engine_apply(&a->e);
    a->win.redraw = true;
}

static void set_level(struct app *a, int item, double db)
{
    double *p = level_of(a, item);
    db = clampd(db, -EQ_MAX_DB, EQ_MAX_DB);
    if (fabs(*p - db) < 0.001)
        return;
    *p = db;
    changed(a);
}

static void use_preset(struct app *a, const char *name)
{
    double g[EQ_BANDS], p = 0;
    bool user;
    if (!eq_preset_find(name, g, &p, &user)) {
        say(a, tr("There is no preset %s"), name);
        return;
    }
    memcpy(a->e.gain, g, sizeof(g));
    a->e.preamp = p;
    snprintf(a->e.preset, sizeof(a->e.preset), "%s", name);
    for (int i = 0; i < eq_builtin_count(); i++)                    /* (a built-in one with its own spelling) */
        if (!strcasecmp(eq_builtin_name(i), name))
            snprintf(a->e.preset, sizeof(a->e.preset), "%s", eq_builtin_name(i));
    changed(a);
}

/* the presets in the order of the menu: the built-in ones, then the user's */
static void menu_build(struct app *a)
{
    a->nmenu = 0;
    for (int i = 0; i < eq_builtin_count(); i++)
        snprintf(a->menu_names[a->nmenu++], EQ_NAME, "%s", eq_builtin_name(i));
    for (int i = 0; i < a->nuser && a->nmenu < (int)(sizeof(a->menu_names) / sizeof(a->menu_names[0])); i++)
        snprintf(a->menu_names[a->nmenu++], EQ_NAME, "%s", a->user[i]);
}

static void preset_step(struct app *a, int dir)
{
    menu_build(a);
    int cur = -1;
    for (int i = 0; i < a->nmenu; i++)
        if (!strcasecmp(a->menu_names[i], a->e.preset))
            cur = i;
    int n = cur < 0 ? (dir > 0 ? 0 : a->nmenu - 1) : (cur + dir + a->nmenu) % a->nmenu;
    use_preset(a, a->menu_names[n]);
}

static void preset_menu(struct app *a)
{
    menu_build(a);
    char list[(EQ_USER_MAX + 32) * (EQ_NAME + 1)];
    size_t n = 0;
    list[0] = 0;
    for (int i = 0; i < a->nmenu; i++)
        n += (size_t)snprintf(list + n, sizeof(list) - n, "%s%s", i ? "\n" : "", a->menu_names[i]);
    if (!wlwin_menu(&a->win, list))
        preset_step(a, 1);                                          /* (no menu in this compositor: the next one) */
}

static void toggle(struct app *a)
{
    char err[200] = "";
    if (!a->e.enabled && !a->avail) {
        say(a, "%s", a->why);
        return;
    }
    a->e.enabled = !a->e.enabled;
    if (!eq_engine_sync(&a->e, err, sizeof(err))) {
        a->e.enabled = false;
        say(a, "%s", err);
    } else {
        say(a, "%s", a->e.enabled ? tr("The equalizer is on") : tr("The equalizer is off"));
    }
    a->running = eq_engine_pid() > 0;
    eq_save(&a->e);
    a->win.redraw = true;
}

static void reset_all(struct app *a)
{
    use_preset(a, tr("Flat"));
}

static void card_toggle(struct app *a)
{
    int r = deskcard_toggle("equalizer", "300x150", "The equalizer on the desktop; written by mellagui-equalizer");
    a->card_on = r != 0;
    say(a, r == 0 ? tr("The equalizer card is off the desktop") : r == 1 ? tr("The equalizer is now a card on the desktop")
                                                                    : tr("The card shows now, but could not be saved for the next time"));
}

static void disco_toggle(struct app *a)
{
    if (eq_disco_pid() > 0) {
        eq_disco_stop();
        a->e.disco = false;
        a->disco_on = false;
        say(a, tr("The disco ball is off"));
    } else {
        a->e.disco = eq_disco_start();
        a->disco_on = a->e.disco;
        say(a, a->e.disco ? tr("The disco ball hangs on the screen") : tr("The disco ball could not be started"));
    }
    a->save_at = lm_mono_ms();
    a->win.redraw = true;
}

static void save_start(struct app *a)
{
    a->naming = true;
    a->field[0] = 0;
    if (preset_is_user(a))
        snprintf(a->field, sizeof(a->field), "%s", a->e.preset);
    a->win.redraw = true;
}

static void save_accept(struct app *a)
{
    char clean[EQ_NAME], err[160];
    if (!eq_user_save(a->field, a->e.gain, a->e.preamp, clean, err, sizeof(err))) {
        say(a, "%s", err);
        return;
    }
    a->naming = false;
    users_read(a);
    snprintf(a->e.preset, sizeof(a->e.preset), "%s", clean);
    eq_save(&a->e);
    say(a, tr("Saved the preset %s"), clean);
}

static void delete_preset(struct app *a)
{
    if (!preset_is_user(a))
        return;
    char name[EQ_NAME];
    snprintf(name, sizeof(name), "%s", a->e.preset);
    if (eq_user_delete(name)) {
        a->e.preset[0] = 0;
        users_read(a);
        eq_save(&a->e);
        say(a, tr("Deleted the preset %s"), name);
    }
}

/* ================================================================ drawing ================================================================ */

static void fmt_db(char *out, size_t n, double db)
{
    if (fabs(db) < 0.05)
        snprintf(out, n, "0");
    else
        snprintf(out, n, "%+.1f", db);
}

static void fmt_freq(char *out, size_t n, int hz)
{
    if (hz >= 1000)
        snprintf(out, n, "%dk", hz / 1000);
    else
        snprintf(out, n, "%d", hz);
}

static void center_text(struct wlwin *w, int cx, int y, const char *s, uint32_t rgb)
{
    wlwin_text(w, cx - lm_font_text_width(s) / 2, y, s, 1, rgb, 0);
}

static void paint_button(struct app *a, int item, const char *text, bool avail)
{
    struct wlwin *w = &a->win;
    struct rc r = item_rect(a, item);
    uint32_t bg = !avail ? lm_mix_rgb(lm_theme.button, lm_theme.background, 0.5) : a->hover == item ? lm_theme.button_hover : lm_theme.button;
    wlwin_drop(w, r.x, r.y, r.w, r.h, lm_button_radius(r.h / 2), bg);
    wlwin_text(w, r.x + (r.w - lm_font_text_width(text)) / 2, r.y + (r.h - LM_FONT_H) / 2, text, 1, avail ? lm_theme.text : lm_theme.text_dim, r.w - 8);
}

static void paint_curve(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    struct rc g = L->graph;
    wlwin_round_fill(w, g.x - 6, g.y - 6, g.w + 12, g.h + 12, 8, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.07));
    int pad = 6, inner = g.h - 2 * pad;
    uint32_t grid = lm_mix_rgb(lm_theme.background, lm_theme.text, 0.16);
    for (int db = -12; db <= 12; db += 6) {                         /* the levels */
        int y = g.y + pad + (int)((EQ_MAX_DB - db) / (2 * EQ_MAX_DB) * inner);
        wlwin_fill(w, g.x, y, g.w, 1, db == 0 ? lm_mix_rgb(lm_theme.background, lm_theme.text, 0.35) : grid);
        char t[8];
        fmt_db(t, sizeof(t), db);
        wlwin_text_small(w, g.x - lm_font_text_width(t) * 8 / 10 - 8, y - 6, t, 0.8, lm_theme.text_dim, 0);
    }
    for (int i = 0; i < EQ_BANDS; i++)                              /* the bands' middles */
        wlwin_fill(w, g.x + i * L->colw + L->colw / 2, g.y, 1, g.h, grid);
    uint32_t fillc = lm_mix_rgb(lm_theme.background, lm_theme.accent, a->e.enabled ? 0.28 : 0.12);
    uint32_t linec = a->e.enabled ? lm_theme.accent : lm_theme.text_dim;
    int zero = g.y + pad + inner / 2, prev = -1000;
    for (int px = 0; px < g.w; px++) {
        double hz = 31.0 * pow(2.0, (px - L->colw / 2.0) / L->colw);
        double db = clampd(eq_response_db(&a->e, hz), -EQ_MAX_DB, EQ_MAX_DB);
        int y = g.y + pad + (int)((EQ_MAX_DB - db) / (2 * EQ_MAX_DB) * inner + 0.5);
        int y0 = LM_MIN(y, zero), y1 = LM_MAX(y, zero);
        wlwin_fill(w, g.x + px, y0, 1, y1 - y0 + 1, fillc);
        int s0 = prev == -1000 ? y : LM_MIN(y, prev), s1 = prev == -1000 ? y : LM_MAX(y, prev);
        wlwin_fill(w, g.x + px, s0 - 1, 1, s1 - s0 + 3, linec);
        prev = y;
    }
}

static void paint_slider(struct app *a, const struct lay *L, int item)
{
    struct wlwin *w = &a->win;
    struct rc r = item_rect(a, item);
    int cx = r.x + r.w / 2, y0 = L->ty0, y1 = L->ty1, yz = db_y(a, 0);
    double v = *level_of(a, item);
    int yv = db_y(a, v);
    if (a->sel == item)
        wlwin_round_fill(w, r.x + 2, r.y, r.w - 4, r.h, 8, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.07));
    if (a->spec) {                                                  /* the sound in this band: a bar that rises from the bottom, a peak that falls slowly */
        double lv = item == I_PRE ? eqspec_total(a->spec) : eqspec_level(a->spec, item);
        double pk = item == I_PRE ? lv : eqspec_peak(a->spec, item);
        int bx = r.x + 7, bwid = r.w - 14, yb = y1 - (int)(lv * (y1 - y0));
        uint32_t hc = eqspec_hue_rgb(band_hue(item), 0.75, 1.0);
        for (int y = yb; y < y1; y += 2) {
            double t = (y - yb) / (double)LM_MAX(1, y1 - yb);          /* 0 at the top of the bar, 1 at its foot */
            wlwin_fill(w, bx, y, bwid, LM_MIN(2, y1 - y), lm_mix_rgb(lm_theme.background, hc, 0.62 - 0.42 * t));
        }
        if (pk > 0.02)
            wlwin_fill(w, bx, y1 - (int)(pk * (y1 - y0)) - 1, bwid, 2, lm_mix_rgb(hc, 0xffffff, 0.45));
    }
    wlwin_fill(w, cx - 2, y0, 4, y1 - y0 + 1, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.22));
    wlwin_fill(w, cx - 9, yz, 18, 1, lm_theme.text_dim);
    uint32_t col = a->e.enabled ? lm_theme.accent : lm_theme.text_dim;
    wlwin_fill(w, cx - 2, LM_MIN(yv, yz), 4, abs(yv - yz) + 1, col);
    wlwin_round_fill(w, cx - KNOB_W / 2, yv - KNOB_H / 2, KNOB_W, KNOB_H, lm_button_radius(KNOB_H / 2), a->drag == item ? lm_theme.button_down : lm_theme.text);
    char t[16];
    fmt_db(t, sizeof(t), v);
    center_text(w, cx, y0 - 26, t, fabs(v) < 0.05 ? lm_theme.text_dim : lm_theme.text_bright);
    if (item == I_PRE)
        center_text(w, cx, y1 + 14, tr("Preamp"), lm_theme.text);
    else {
        fmt_freq(t, sizeof(t), eq_freq[item]);
        center_text(w, cx, y1 + 14, t, lm_theme.text);
    }
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    struct lay L;
    layout(a, &L);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    wlwin_text_sized(w, PAD, 12, tr("Equalizer"), 1.4, true, lm_theme.accent, 0);
    /* the switch */
    {
        struct rc r = L.onoff;
        bool on = a->e.enabled;
        wlwin_round_fill(w, r.x, r.y, r.w, r.h, r.h / 2, on ? lm_theme.accent : lm_mix_rgb(lm_theme.button, lm_theme.background, 0.2));
        int kx = on ? r.x + r.w - r.h + 3 : r.x + 3;
        wlwin_round_fill(w, kx, r.y + 3, r.h - 6, r.h - 6, (r.h - 6) / 2, on ? lm_theme.ink : lm_theme.text);
        const char *t = on ? tr("On") : tr("Off");
        int tw = lm_font_text_width(t);
        wlwin_text(w, on ? r.x + (r.w - r.h - tw) / 2 + 6 : r.x + r.h + (r.w - r.h - tw) / 2 - 6, r.y + (r.h - LM_FONT_H) / 2, t, 1, on ? lm_theme.ink : lm_theme.text, 0);
    }
    /* the volume of the output: a mute button, a slider, the percent */
    {
        bool ok = vol_ok(a), mute = ok && lm_mixer_state(a->mixer)->mute;
        int vol = vol_now(a);
        struct rc m = L.volmute, r = L.vol;
        wlwin_drop(w, m.x, m.y, m.w, m.h, lm_button_radius(m.h / 2), mute ? lm_theme.alert : a->hover == I_VOLMUTE ? lm_theme.button_hover : lm_theme.button);
        const char *t = mute ? tr("Muted") : trc("sound", "Volume");
        wlwin_text(w, m.x + (m.w - lm_font_text_width(t)) / 2, m.y + (m.h - LM_FONT_H) / 2, t, 1, mute ? lm_theme.ink : ok ? lm_theme.text : lm_theme.text_dim, m.w - 6);
        int tx = r.x + 8, tw = r.w - 8, ty = r.y + r.h / 2;
        a->vol_x = tx;
        a->vol_w = tw;
        uint32_t fill = !ok ? lm_theme.text_dim : mute ? lm_mix_rgb(lm_theme.button, lm_theme.background, 0.2) : lm_theme.accent;
        uint32_t trk = lm_mix_rgb(lm_theme.button, lm_theme.background, 0.35);
        if (a->spec) {                                              /* the sound of the two channels behind the slider: left above, right below, green .. yellow .. red */
            for (int ch = 0; ch < 2; ch++) {
                int by = ty - 11 + ch * 12, lw = (int)(tw * eqspec_channel(a->spec, ch)), pk = (int)(tw * eqspec_channel_peak(a->spec, ch));
                wlwin_round_fill(w, tx, by, tw, 10, 4, trk);
                for (int x = 0; x < lw; x++)
                    wlwin_fill(w, tx + x, by + 1, 1, 8, meter_colour((double)x / (tw > 1 ? tw - 1 : 1)));
                if (pk > 1 && pk < tw)
                    wlwin_fill(w, tx + pk - 1, by, 2, 10, lm_mix_rgb(meter_colour((double)pk / tw), 0xffffff, 0.5));
            }
            wlwin_fill(w, tx, ty - 2, tw, 4, trk);
        } else {
            wlwin_round_fill(w, tx, ty - 3, tw, 6, 3, trk);
        }
        int fw = tw * vol / 100;
        if (ok && fw > 0)
            wlwin_round_fill(w, tx, ty - 1, LM_MAX(2, fw), 2, 1, fill);          /* (the volume: a thin line through the middle) */
        int kx = tx + fw;
        if (ok)
            wlwin_round_fill(w, kx - 8, ty - 8, 16, 16, 8, a->hover == I_VOL || a->drag == I_VOL ? lm_theme.text_bright : lm_theme.text);
        char pc[16];
        snprintf(pc, sizeof(pc), ok ? "%d%%" : "-", vol);
        wlwin_text(w, r.x + r.w + 8, r.y + (r.h - LM_FONT_H) / 2, pc, 1, ok ? lm_theme.text : lm_theme.text_dim, 0);
    }
    /* the second row: the balance (the middle is a notch), the reading, mono */
    {
        struct rc r = L.bal;
        wlwin_text(w, PAD, r.y + (r.h - LM_FONT_H) / 2, tr("Balance"), 1, a->e.enabled ? lm_theme.text : lm_theme.text_dim, 0);
        int tx = r.x + 8, tw = r.w - 16, ty = r.y + r.h / 2, mid = tx + tw / 2;
        int kx = mid + (int)(tw / 2.0 * a->e.balance / 100.0);
        uint32_t fill = a->e.enabled ? lm_theme.accent : lm_theme.text_dim;
        wlwin_round_fill(w, tx, ty - 3, tw, 6, 3, lm_mix_rgb(lm_theme.button, lm_theme.background, 0.35));
        if (kx != mid)
            wlwin_fill(w, LM_MIN(kx, mid), ty - 3, abs(kx - mid), 6, fill);          /* from the middle to where it is */
        wlwin_fill(w, mid - 1, ty - 9, 2, 18, lm_theme.text_dim);
        wlwin_round_fill(w, kx - 8, ty - 8, 16, 16, 8, a->hover == I_BAL || a->drag == I_BAL ? lm_theme.text_bright : lm_theme.text);
        char rd[24];
        if (!a->e.balance)
            snprintf(rd, sizeof(rd), tr("Centre"));
        else
            snprintf(rd, sizeof(rd), "%s %d%%", a->e.balance < 0 ? tr("Left") : tr("Right"), abs(a->e.balance));
        wlwin_text(w, r.x + r.w + 8, r.y + (r.h - LM_FONT_H) / 2, rd, 1, a->e.balance ? lm_theme.text : lm_theme.text_dim, 0);
        struct rc m = L.mono;
        int bx = m.x + 4, by = m.y + (m.h - 18) / 2;
        wlwin_round_fill(w, bx, by, 18, 18, 4, a->e.mono ? lm_theme.accent : lm_mix_rgb(lm_theme.button, lm_theme.background, 0.2));
        if (a->e.mono) {
            wlwin_fill(w, bx + 4, by + 9, 3, 3, lm_theme.ink);
            wlwin_fill(w, bx + 6, by + 11, 3, 3, lm_theme.ink);
            for (int k = 0; k < 6; k++)
                wlwin_fill(w, bx + 8 + k, by + 10 - k, 2, 3, lm_theme.ink);
        }
        wlwin_text(w, bx + 28, m.y + (m.h - LM_FONT_H) / 2, tr("Mono"), 1, lm_theme.text, 0);
    }
    {                                                               /* the disco ball: a ball on the screen while it is lit */
        struct rc m = L.disco;
        int bx = m.x + 4, by = m.y + (m.h - 18) / 2;
        wlwin_round_fill(w, bx, by, 18, 18, 4, a->disco_on ? lm_theme.accent : lm_mix_rgb(lm_theme.button, lm_theme.background, 0.2));
        if (a->disco_on) {
            wlwin_fill(w, bx + 4, by + 9, 3, 3, lm_theme.ink);
            wlwin_fill(w, bx + 6, by + 11, 3, 3, lm_theme.ink);
            for (int k = 0; k < 6; k++)
                wlwin_fill(w, bx + 8 + k, by + 10 - k, 2, 3, lm_theme.ink);
        }
        wlwin_text(w, bx + 28, m.y + (m.h - LM_FONT_H) / 2, tr("Disco ball"), 1, lm_theme.text, 0);
    }
    {                                                               /* the width: the middle (100 %) is as it is; to the left narrower, to the right wider */
        struct rc r = L.wid;
        bool live = a->e.enabled && !a->e.mono;
        wlwin_text(w, PAD, r.y + (r.h - LM_FONT_H) / 2, tr("Width"), 1, live ? lm_theme.text : lm_theme.text_dim, 0);
        int tx = r.x + 8, tw = r.w - 16, ty = r.y + r.h / 2, mid = tx + tw / 2;
        int kx = tx + (int)(tw * a->e.width / 200.0);
        wlwin_round_fill(w, tx, ty - 3, tw, 6, 3, lm_mix_rgb(lm_theme.button, lm_theme.background, 0.35));
        if (kx != mid)
            wlwin_fill(w, LM_MIN(kx, mid), ty - 3, abs(kx - mid), 6, live ? lm_theme.accent : lm_theme.text_dim);
        wlwin_fill(w, mid - 1, ty - 9, 2, 18, lm_theme.text_dim);
        wlwin_round_fill(w, kx - 8, ty - 8, 16, 16, 8, a->hover == I_WIDTH || a->drag == I_WIDTH ? lm_theme.text_bright : lm_theme.text);
        char rd[24];
        if (a->e.width == 100)
            snprintf(rd, sizeof(rd), tr("Normal"));
        else
            snprintf(rd, sizeof(rd), "%d%%", a->e.width);
        wlwin_text(w, r.x + r.w + 8, r.y + (r.h - LM_FONT_H) / 2, rd, 1, a->e.width != 100 ? lm_theme.text : lm_theme.text_dim, 0);
    }
    /* the presets */
    {
        struct rc r = L.preset;
        wlwin_drop(w, r.x, r.y, r.w, r.h, lm_button_radius(r.h / 2), a->hover == I_PRESET ? lm_theme.button_hover : lm_theme.button);
        char name[EQ_NAME + 16];
        if (!a->e.preset[0])
            snprintf(name, sizeof(name), tr("Custom"));
        else if (!eq_matches_preset(&a->e))
            snprintf(name, sizeof(name), "%s (changed)", a->e.preset);
        else
            snprintf(name, sizeof(name), "%s", a->e.preset);
        wlwin_text(w, r.x + 14, r.y + (r.h - LM_FONT_H) / 2, name, 1, lm_theme.text, r.w - 44);
        int ax = r.x + r.w - 22, ay = r.y + r.h / 2 - 2;                /* a small triangle: a list opens */
        for (int k = 0; k < 5; k++)
            wlwin_fill(w, ax + k, ay + k, 11 - 2 * k, 1, lm_theme.text);
    }
    paint_button(a, I_SAVE, tr("Save as..."), true);
    paint_button(a, I_DELETE, tr("Delete"), preset_is_user(a));
    paint_button(a, I_RESET, tr("Reset"), true);
    {                                                               /* the card on the desktop: lit while it runs */
        struct rc r = L.card;
        uint32_t bg = a->card_on ? lm_theme.accent : a->hover == I_CARD ? lm_theme.button_hover : lm_theme.button;
        wlwin_drop(w, r.x, r.y, r.w, r.h, lm_button_radius(r.h / 2), bg);
        const char *t = tr("Desktop card");
        wlwin_text(w, r.x + (r.w - lm_font_text_width(t)) / 2, r.y + (r.h - LM_FONT_H) / 2, t, 1, a->card_on ? lm_theme.ink : lm_theme.text, r.w - 8);
    }
    {
        struct rc r = L.noclip;
        int bx = r.x + 4, by = r.y + (r.h - 18) / 2;
        wlwin_round_fill(w, bx, by, 18, 18, 4, a->e.noclip ? lm_theme.accent : lm_mix_rgb(lm_theme.button, lm_theme.background, 0.2));
        if (a->e.noclip) {
            wlwin_fill(w, bx + 4, by + 9, 3, 3, lm_theme.ink);
            wlwin_fill(w, bx + 6, by + 11, 3, 3, lm_theme.ink);
            for (int k = 0; k < 6; k++)
                wlwin_fill(w, bx + 8 + k, by + 10 - k, 2, 3, lm_theme.ink);
        }
        wlwin_text(w, bx + 28, r.y + (r.h - LM_FONT_H) / 2, tr("Prevent clipping"), 1, lm_theme.text, 0);
    }
    paint_curve(a, &L);
    for (int i = 0; i <= I_PRE; i++)
        paint_slider(a, &L, i);
    for (int i = 0; i < a->nsparks; i++) {                          /* the fireworks: sparks thrown up by a band that jumps */
        const struct spark *k = &a->sparks[i];
        uint32_t hc = lm_mix_rgb(eqspec_hue_rgb(band_hue(k->band), 0.55, 1.0), 0xffffff, 0.3);
        int sz = k->life > 0.35f ? 4 : 3;
        wlwin_fill(w, (int)k->x - sz / 2, (int)k->y - sz / 2, sz, sz, lm_mix_rgb(lm_theme.background, hc, LM_MIN(1.0, k->life * 1.8)));
    }
    /* the foot: what is going on, or the name being typed */
    int fy = L.foot_y;
    wlwin_fill(w, PAD, fy - 8, w->bw - 2 * PAD, 1, lm_theme.border);
    if (a->naming) {
        char line[EQ_NAME + 8];
        snprintf(line, sizeof(line), "%s", a->field);
        wlwin_text(w, PAD, fy + 2, tr("Name of the preset:"), 1, lm_theme.text_dim, 0);
        int x = PAD + lm_font_text_width(tr("Name of the preset:")) + 10;
        wlwin_round_fill(w, x - 6, fy - 3, 300, LM_FONT_H + 10, 6, lm_mix_rgb(lm_theme.background, lm_theme.text, 0.1));
        wlwin_text(w, x, fy + 2, line, 1, lm_theme.text_bright, 280);
        wlwin_fill(w, x + lm_font_text_width(line) + 1, fy + 1, 2, LM_FONT_H + 2, lm_theme.accent);
        wlwin_text(w, x + 312, fy + 2, tr("Enter saves, Esc cancels"), 1, lm_theme.text_dim, 0);
    } else {
        const char *status;
        if (!a->avail)
            status = a->why;
        else if (!a->e.enabled)
            status = tr("Off: the sound is played as it is");
        else if (!a->running)
            status = tr("On, but the filter is not running yet");
        else
            status = tr("On: all the sound of this computer goes through the equalizer");
        bool msg = a->msg[0] && lm_mono_ms() - a->msg_ms < 5000;
        wlwin_text(w, PAD, fy + 2, msg ? a->msg : status, 1, msg ? lm_theme.text_bright : lm_theme.text_dim, w->bw - 2 * PAD);
        if (!msg) {
            const char *keys = tr("Arrows: change a band   0: level it   Page Up / Down: presets   Space: on / off   + / -: volume   M: mute   [ ]: balance   , .: width   O: mono   D: disco");
            int kw = lm_font_text_width(keys);
            if (kw < w->bw - 2 * PAD - lm_font_text_width(status) - 30)
                wlwin_text(w, w->bw - PAD - kw, fy + 2, keys, 1, lm_theme.text_dim, 0);
        }
    }
    if (g_dump) {
        FILE *f = fopen(g_dump, "w");
        if (f) {
            fprintf(f, "state card=%d enabled=%d changed=%d preamp=%.2f noclip=%d running=%d avail=%d naming=%d sel=%d peak=%.2f effective=%.2f user=%d\n",
                    a->card_on, a->e.enabled, a->e.preset[0] && !eq_matches_preset(&a->e), a->e.preamp, a->e.noclip, a->running, a->avail, a->naming, a->sel,
                    eq_peak_db(&a->e), eq_effective_preamp(&a->e), preset_is_user(a));
            fprintf(f, "current %s\n", a->e.preset);
            for (int i = 0; i <= I_PRE; i++) {
                struct rc r = item_rect(a, i);
                fprintf(f, "band %d %d %.2f %d %d %d %d %d\n", i, i == I_PRE ? 0 : eq_freq[i], *level_of(a, i), r.x + r.w / 2, db_y(a, *level_of(a, i)), r.x, r.y, r.h);
            }
            fprintf(f, "spec on=%d sparks=%d\n", a->spec != NULL, a->nsparks);
            for (int i = 0; a->spec && i < EQ_BANDS; i++)
                fprintf(f, "level %d %.3f\n", i, eqspec_level(a->spec, i));
            fprintf(f, "bal balance=%d width=%d mono=%d disco=%d x=%d w=%d\n", a->e.balance, a->e.width, a->e.mono, a->disco_on, L.bal.x + 8, L.bal.w - 16);
            fprintf(f, "vol ok=%d volume=%d mute=%d x=%d w=%d left=%.3f right=%.3f\n", vol_ok(a), vol_now(a), a->mixer ? lm_mixer_state(a->mixer)->mute : 0, a->vol_x, a->vol_w,
                    a->spec ? eqspec_channel(a->spec, 0) : 0.0, a->spec ? eqspec_channel(a->spec, 1) : 0.0);
            fprintf(f, "track %d %d %d\n", L.ty0, db_y(a, 0), L.ty1);
            static const char *const names[] = { "onoff", "preset", "save", "delete", "reset", "card", "noclip", "volmute", "volume", "balance", "mono", "width", "disco" };
            for (int i = I_ONOFF; i < I_COUNT; i++) {
                struct rc r = item_rect(a, i);
                fprintf(f, "btn %s %d %d %d %d\n", names[i - I_ONOFF], r.x, r.y, r.w, r.h);
            }
            for (int i = 0; i < a->nmenu; i++)
                fprintf(f, "preset %s\n", a->menu_names[i]);
            for (int i = 0; i < a->nuser; i++)
                fprintf(f, "user %s\n", a->user[i]);
            fprintf(f, "engine node=%d sent=%d\n", eq_engine_node(), eq_engine_sent());
            fprintf(f, "field %s\nmsg %s\nok\n", a->field, a->msg);
            fclose(f);
        }
    }
}

/* ================================================================ events ================================================================ */

static void press(struct app *a, int item, uint32_t time_ms)
{
    switch (item) {
    case I_ONOFF: toggle(a); break;
    case I_PRESET: preset_menu(a); break;
    case I_SAVE: save_start(a); break;
    case I_DELETE: delete_preset(a); break;
    case I_RESET: reset_all(a); break;
    case I_CARD: card_toggle(a); break;
    case I_NOCLIP:
        a->e.noclip = !a->e.noclip;
        changed(a);
        break;
    case I_MONO: mono_toggle(a); break;
    case I_DISCO: disco_toggle(a); break;
    case I_WIDTH:
        if (a->click_item == I_WIDTH && (int64_t)time_ms - a->click_ms < lm_metrics.double_click_ms) {
            width_set(a, 100);                                      /* a double click: as it is */
            a->click_item = -1;
            break;
        }
        a->click_item = I_WIDTH;
        a->click_ms = time_ms;
        a->drag = I_WIDTH;
        width_set(a, width_at(a, a->px));
        break;
    case I_BAL:
        if (a->click_item == I_BAL && (int64_t)time_ms - a->click_ms < lm_metrics.double_click_ms) {
            bal_set(a, 0);                                          /* a double click: the middle */
            a->click_item = -1;
            break;
        }
        a->click_item = I_BAL;
        a->click_ms = time_ms;
        a->drag = I_BAL;
        bal_set(a, bal_at(a, a->px));
        break;
    case I_VOLMUTE:
        if (vol_ok(a))
            lm_mixer_toggle_master_mute(a->mixer);
        break;
    case I_VOL:
        a->drag = I_VOL;
        vol_set(a, lm_mixer_slider_value(a->vol_x, a->vol_w, a->px));
        break;
    default:                                                        /* a slider: a double click levels it, else it follows the pointer */
        a->sel = item;
        if (a->click_item == item && (int64_t)time_ms - a->click_ms < lm_metrics.double_click_ms) {
            set_level(a, item, 0);
            a->click_item = -1;
            break;
        }
        a->click_item = item;
        a->click_ms = time_ms;
        a->drag = item;
        set_level(a, item, y_db(a, a->py));
        break;
    }
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    int h;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->drag = -1;
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        h = hit(a, a->px, a->py);
        if (h != a->hover) { a->hover = h; w->redraw = true; }
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        if (a->hover >= 0) { a->hover = -1; w->redraw = true; }
        break;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (a->drag == I_WIDTH) {
            width_set(a, width_at(a, a->px));
            w->redraw = true;
            break;
        }
        if (a->drag == I_BAL) {
            bal_set(a, bal_at(a, a->px));
            w->redraw = true;
            break;
        }
        if (a->drag == I_VOL) {
            vol_set(a, lm_mixer_slider_value(a->vol_x, a->vol_w, a->px));
            w->redraw = true;
            break;
        }
        if (a->drag >= 0) {
            set_level(a, a->drag, y_db(a, a->py));
            break;
        }
        h = hit(a, a->px, a->py);
        if (h != a->hover) { a->hover = h; w->redraw = true; }
        break;
    case LM_WL_POINTER_EVT_BUTTON:
        if (args[2].u != 272)
            break;
        if (args[3].u == 1) {
            h = hit(a, a->px, a->py);
            if (a->naming && h != -1 && h < I_ONOFF)
                a->naming = false;
            if (h >= 0)
                press(a, h, args[1].u);
        } else if (a->drag >= 0) {
            if (a->drag != I_VOL && a->drag != I_BAL && a->drag != I_WIDTH)
                a->save_at = lm_mono_ms();
            a->drag = -1;
            w->redraw = true;
        }
        break;
    case LM_WL_POINTER_EVT_AXIS:                                    /* the wheel: half a dB a step on a slider, a preset on the preset button */
        if (args[1].u == 0) {
            double v = lm_fixed_to_double(args[2].f);
            h = hit(a, a->px, a->py);
            if (v == 0)
                break;
            if (h == I_WIDTH) {
                width_set(a, a->e.width + (v < 0 ? 5 : -5));
            } else if (h == I_BAL) {
                bal_set(a, a->e.balance + (v < 0 ? -5 : 5));
            } else if (h == I_VOL || h == I_VOLMUTE) {
                vol_set(a, vol_now(a) + (v < 0 ? 5 : -5));
            } else if (h >= 0 && h <= I_PRE) {
                set_level(a, h, *level_of(a, h) + (v < 0 ? STEP_DB : -STEP_DB));
                a->sel = h;
            } else if (h == I_PRESET) {
                preset_step(a, v < 0 ? -1 : 1);
            }
            w->redraw = true;
        }
        break;
    }
}

static void name_key(struct app *a, uint32_t ks, const char *txt, int tl)
{
    size_t n = strlen(a->field);
    if (ks == LM_KS_Escape) {
        a->naming = false;
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        save_accept(a);
    } else if (ks == LM_KS_BackSpace) {
        while (n > 0 && (a->field[n - 1] & 0xc0) == 0x80)
            a->field[--n] = 0;
        if (n > 0)
            a->field[n - 1] = 0;
    } else if (tl > 0 && (unsigned char)txt[0] >= 32 && txt[0] != 127 && n + (size_t)tl < 40) {
        memcpy(a->field + n, txt, (size_t)tl);
        a->field[n + (size_t)tl] = 0;
    }
    a->win.redraw = true;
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
    if (a->naming) {
        name_key(a, ks, txt, tl);
        return;
    }
    double step = (w->mods & LM_MOD_SHIFT) ? 3 * STEP_DB : STEP_DB;
    if (ks == LM_KS_Escape)
        w->running = false;
    else if (ks == LM_KS_Left)
        a->sel = a->sel <= 0 ? I_PRE : a->sel == I_PRE ? EQ_BANDS - 1 : a->sel - 1;
    else if (ks == LM_KS_Right)
        a->sel = a->sel == I_PRE ? 0 : a->sel >= EQ_BANDS - 1 ? I_PRE : a->sel + 1;
    else if (ks == LM_KS_Up)
        set_level(a, a->sel, *level_of(a, a->sel) + step);
    else if (ks == LM_KS_Down)
        set_level(a, a->sel, *level_of(a, a->sel) - step);
    else if (ks == LM_KS_Home)
        a->sel = 0;
    else if (ks == LM_KS_End)
        a->sel = I_PRE;
    else if (ks == LM_KS_Page_Up)
        preset_step(a, -1);
    else if (ks == LM_KS_Page_Down)
        preset_step(a, 1);
    else if (ctrl && c == 's')
        save_start(a);
    else if (ks == LM_KS_Delete)
        delete_preset(a);
    else if (c == '0')
        set_level(a, a->sel, 0);
    else if (c == ' ')
        toggle(a);
    else if (c == 'p')
        preset_menu(a);
    else if (c == 'r')
        reset_all(a);
    else if (c == '[')
        bal_set(a, a->e.balance - 5);
    else if (c == ']')
        bal_set(a, a->e.balance + 5);
    else if (c == ',')
        width_set(a, a->e.width - 5);
    else if (c == '.')
        width_set(a, a->e.width + 5);
    else if (c == 'o')
        mono_toggle(a);
    else if (c == 'd')
        disco_toggle(a);
    else if (c == 'm' && vol_ok(a))
        lm_mixer_toggle_master_mute(a->mixer);
    else if (c == '-' || c == '_')
        vol_set(a, vol_now(a) - 5);
    else if (c == '+' || c == '=')
        vol_set(a, vol_now(a) + 5);
    else if (c == 'c') {
        a->e.noclip = !a->e.noclip;
        changed(a);
    } else if (c == 'k')
        card_toggle(a);
}

static bool win_close(struct wlwin *w)
{
    struct app *a = w->data;
    eq_save(&a->e);
    return true;
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    if (index >= 0 && index < a->nmenu)
        use_preset(a, a->menu_names[index]);
}

/* every so often: the pending save, the filter's reaping, and a filter that went away (PipeWire was restarted) */
static void spectrum_tick(struct app *a, int64_t now)
{
    if (!a->spec || now - a->spec_ms < 33)
        return;
    double dt = a->spec_ms ? (now - a->spec_ms) / 1000.0 : 0.033;
    a->spec_ms = now;
    bool changed = eqspec_update(a->spec);
    struct lay L;
    layout(a, &L);
    for (int b = 0; b < EQ_BANDS; b++) {
        double lv = eqspec_level(a->spec, b), jump = lv - a->lastlev[b];
        a->lastlev[b] = lv;
        if (jump > 0.1 && lv > 0.3) {                               /* a band that jumps throws sparks from the top of its bar */
            struct rc r = item_rect(a, b);
            int n = 2 + (int)(jump * 12);
            for (int k = 0; k < n && a->nsparks < (int)(sizeof(a->sparks) / sizeof(a->sparks[0])); k++) {
                struct spark *sp = &a->sparks[a->nsparks++];
                sp->band = b;
                sp->x = (float)(r.x + r.w / 2 + (random() % 17 - 8));
                sp->y = (float)(L.ty1 - lv * (L.ty1 - L.ty0));
                sp->vx = (float)(random() % 121 - 60);
                sp->vy = -(float)(70 + random() % 150);
                sp->life = 0.6f + (float)(random() % 40) / 100.0f;
            }
        }
    }
    for (int i = 0; i < a->nsparks;) {
        struct spark *sp = &a->sparks[i];
        sp->x += sp->vx * (float)dt;
        sp->y += sp->vy * (float)dt;
        sp->vy += 280.0f * (float)dt;
        sp->life -= (float)dt;
        if (sp->life <= 0 || sp->y > L.ty1)
            *sp = a->sparks[--a->nsparks];
        else
            i++;
    }
    if (changed || a->nsparks)
        a->win.redraw = true;
}

static void tick(struct app *a)
{
    int64_t now = lm_mono_ms();
    eq_engine_tick();
    spectrum_tick(a, now);
    if (a->save_at && now >= a->save_at) {
        a->save_at = 0;
        eq_save(&a->e);
        a->stamp = eq_conf_stamp();
    }
    if (now - a->card_ms >= 700) {
        a->card_ms = now;
        bool disco = eq_disco_pid() > 0;
        if (disco != a->disco_on) {
            a->disco_on = disco;
            a->win.redraw = true;
        }
        bool on = deskcard_pid("equalizer") != 0;
        if (on != a->card_on) {
            a->card_on = on;
            a->win.redraw = true;
        }
        long long st = eq_conf_stamp();                             /* the card (or another window) changed the state: take it */
        if (st != a->stamp && !a->save_at && a->drag < 0 && !a->naming) {
            eq_load(&a->e);
            a->stamp = st;
            a->win.redraw = true;
        }
    }
    if (now - a->engine_ms >= 1500) {
        a->engine_ms = now;
        bool run = eq_engine_pid() > 0;
        if (run != a->running) {
            a->running = run;
            a->win.redraw = true;
        }
        if (a->e.enabled && !run && a->avail && now - a->retry_ms >= 8000) {
            char err[200] = "";
            a->retry_ms = now;
            if (!eq_engine_sync(&a->e, err, sizeof(err)))
                say(a, "%s", err);
            a->running = eq_engine_pid() > 0;
            a->win.redraw = true;
        }
    }
    if (a->msg[0] && now - a->msg_ms >= 5000 && now - a->msg_ms < 5300)
        a->win.redraw = true;
}

int main(int argc, char **argv)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                                       /* (a parent that ignored it: the filter and pw-cli are waited for) */
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return eq_selftest() | eqspec_selftest();
    if (argc > 1 && !strcmp(argv[1], "--follow"))                   /* (started with the filter, ends with it) */
        return eq_follow_run();
    if (argc > 1 && !strcmp(argv[1], "--background")) {             /* start-up: the filter runs when the saved state says On */
        struct eq e;
        eq_load(&e);
        char err[200] = "";
        if (e.enabled && !eq_engine_sync(&e, err, sizeof(err)))
            fprintf(stderr, "mellagui-equalizer: %s\n", err);
        if (e.disco)
            eq_disco_start();                                       /* (the ball too, when it was left on) */
        return 0;
    }
    if (argc > 2 && (!strcmp(argv[1], "--disco") || !strcmp(argv[1], "--spin") || !strcmp(argv[1], "--colors"))) {   /* the disco ball's menu: do it, keep it, end */
        struct eq e;
        eq_load(&e);
        if (!strcmp(argv[1], "--disco")) {
            bool on = !strcmp(argv[2], "on") || (!strcmp(argv[2], "toggle") && eq_disco_pid() <= 0);
            if (!on && strcmp(argv[2], "off") && strcmp(argv[2], "toggle")) {
                fprintf(stderr, "usage: mellagui-equalizer --disco on|off|toggle\n");
                return 2;
            }
            e.disco = on;
            eq_save(&e);
            if (on)
                eq_disco_start();
            else
                eq_disco_stop();
        } else if (!strcmp(argv[1], "--colors")) {
            if (strcmp(argv[2], "equalizer") && strcmp(argv[2], "theme") && strcmp(argv[2], "screen") && strcmp(argv[2], "silver") && strcmp(argv[2], "gold")) {
                fprintf(stderr, "usage: mellagui-equalizer --colors equalizer|theme|screen|silver|gold\n");
                return 2;
            }
            e.colors = !strcmp(argv[2], "theme") ? 1 : !strcmp(argv[2], "screen") ? 2 : !strcmp(argv[2], "silver") ? 3 : !strcmp(argv[2], "gold") ? 4 : 0;
            eq_save(&e);
        } else {
            if (strcmp(argv[2], "slow") && strcmp(argv[2], "normal") && strcmp(argv[2], "fast")) {
                fprintf(stderr, "usage: mellagui-equalizer --spin slow|normal|fast\n");
                return 2;
            }
            e.spin = !strcmp(argv[2], "slow") ? 0 : !strcmp(argv[2], "fast") ? 2 : 1;
            eq_save(&e);
        }
        return 0;
    }
    if (argc > 1) {
        fprintf(stderr, "usage: mellagui-equalizer [--background | --selftest | --disco on|off|toggle | --spin slow|normal|fast | --colors equalizer|theme|screen|silver|gold]\n");
        return 2;
    }
    wlwin_hidpi();
    lm_theme_load_env();
    g_dump = getenv("MELLAGUI_EQ_DUMP");
    static struct app a;
    a.hover = a.drag = a.click_item = -1;
    a.sel = 5;
    eq_load(&a.e);
    users_read(&a);
    menu_build(&a);
    a.avail = eq_engine_available(a.why, sizeof(a.why));
    if (a.e.enabled && a.avail) {                                   /* it was left On: the filter is there (a PipeWire that was restarted lost it) */
        char err[200] = "";
        if (!eq_engine_sync(&a.e, err, sizeof(err)))
            say(&a, "%s", err);
    }
    a.running = eq_engine_pid() > 0;
    a.stamp = eq_conf_stamp();
    a.card_on = deskcard_pid("equalizer") != 0;
    a.disco_on = eq_disco_pid() > 0;
    if (a.e.disco && !a.disco_on)                                    /* it was left on: the ball hangs again */
        a.disco_on = eq_disco_start();
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .close = win_close, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-equalizer", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Equalizer"), "mellagui.equalizer", WIN_W, WIN_H, 700, 480) < 0)
        return 1;
    char pidp[512];                                                 /* the card finds the window by this (it does not start a second one) */
    snprintf(pidp, sizeof(pidp), "%s/mellagui-equalizer.pid", getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/tmp");
    FILE *pf = fopen(pidp, "w");
    if (pf) {
        fprintf(pf, "%d\n", (int)getpid());
        fclose(pf);
    }
    a.loop = lm_loop_create();
    a.mixer = lm_mixer_create(a.loop, vol_changed, &a);
    lm_mixer_set_active(a.mixer, true);
    a.spec = eqspec_start();                                        /* (the picture of the sound: only while the window is open) */
    srandom((unsigned)time(NULL));
    while (a.win.running && wlwin_step(&a.win, a.spec && (eqspec_alive(a.spec) || a.nsparks) ? 33 : 100))
        lm_loop_dispatch(a.loop, 0), tick(&a);
    lm_mixer_destroy(a.mixer);
    eqspec_free(a.spec);
    unlink(pidp);
    eq_save(&a.e);
    wlwin_destroy(&a.win);
    return 0;
}
