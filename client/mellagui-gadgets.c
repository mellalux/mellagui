/*
 * Gadgets: every desktop card of MellaGUI in one window, a grid of icons; a click puts a card on the desktop or takes it away (a card that is on has a
 * lit tile and a tick, one that is off is faded). Resting the pointer on a tile says in a tooltip what that gadget is good for.
 *
 * The first four cards have a setting each (`gadget`, `mixer`, `sysinfo`, `smart`: the compositor runs them), the rest are started here (deskcard.h:
 * gadgets/NAME.conf and a pid file). The gaze bubble is no card: its switch is on the Eyes card.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "deskcard.h"
#include "util.h"
#include "dockicon.h"
#include "font.h"
#include "protocol.h"
#include "theme.h"
#include "wlsbar.h"
#include "wlwin.h"
#include "../src/lang.h"

#define TILE_W 116
#define TILE_H 104
#define PAD 10
#define TIP_MS 400                       /* the pointer rests this long on a tile before its tooltip */
#define TIP_W 260
#define ICON 58                         /* the picture's box; the disc's radius is 0.40 of it (room for its shadow) */

enum how { SETTING, CARD };

static const struct item {
    enum how how;
    int icon;
    const char *name, *about, *key, *size;
} ITEMS[] = {
    { SETTING, LM_DOCKICON_NOTE, N_("Clipboard"), N_("Keeps the last things you copied. Click an old one to have it back on the clipboard, so copying something new loses nothing."), "gadget", NULL },
    { SETTING, LM_DOCKICON_SPEAKER, N_("Mixer"), N_("Turn the sound up or down for each output and program without opening Settings, for example quieter music during a video call."), "mixer", NULL },
    { SETTING, LM_DOCKICON_MONITOR, N_("System"), N_("Shows how busy the processor, memory and network are. Handy when the computer feels slow or the fan gets loud."), "sysinfo", NULL },
    { SETTING, LM_DOCKICON_HOME, N_("Smart home"), N_("Switch your lamps, plugs and other smart devices straight from the desktop, without reaching for the phone."), "smart", NULL },
    { CARD, LM_DOCKICON_WEATHER, N_("Weather"), N_("The weather of your place at a glance: the temperature now and whether to take an umbrella."), "weather", "270x190" },
    { CARD, LM_DOCKICON_MUSIC, N_("Music"), N_("What is playing, with play, pause and skip at hand while you work in other windows."), "music", "300x128" },
    { CARD, LM_DOCKICON_BOLT, N_("Electricity"), N_("The price of electricity hour by hour, so you can wash or charge when it is cheap."), "price", "300x170" },
    { CARD, LM_DOCKICON_STOCKS, N_("Stocks"), N_("Keeps an eye on your shares and funds: today's price and how much it changed."), "stocks", "300x230" },
    { CARD, LM_DOCKICON_EQUALIZER, N_("Equalizer"), N_("Shapes the sound of the whole computer, more bass or clearer speech, with ready presets."), "equalizer", "300x150" },
    { CARD, LM_DOCKICON_MAIL, N_("Mail"), N_("Tells you about unread mail without the mail program being open."), "mail", "300x240" },
    { CARD, LM_DOCKICON_EYE, N_("Eyes"), N_("Shows what the eye tracker sees and how well you sit in front of it. Its gaze bubble follows where you look."), "eyes", "340x270" },
};
#define N ((int)(sizeof(ITEMS) / sizeof(ITEMS[0])))

struct app {
    struct wlwin win;
    uint32_t settings;
    bool on[N];
    int top, grab, hover;               /* the grid's first pixel; a held thumb (-1 = none); the tile under the pointer (-1 = none) */
    double px, py;
    int64_t since;                      /* when the pointer came onto the tile `hover` */
    bool tip, quiet;                    /* the tooltip shows; a click put it away until another tile */
    uint32_t *pic;                      /* the icons, straight ARGB, N pictures of side x side */
    int side;
};

static int columns(const struct app *a) { return LM_MAX(1, (a->win.bw - 2 * PAD) / TILE_W); }
static int content_h(const struct app *a) { return (N + columns(a) - 1) / columns(a) * TILE_H + 2 * PAD; }
static int view_h(const struct app *a) { return a->win.bh; }

static struct wlsbar bar(const struct app *a)
{
    return (struct wlsbar){ a->win.bw - wlsbar_w(), 0, wlsbar_w(), view_h(a), content_h(a), view_h(a), a->top };
}

static void scroll_to(struct app *a, int top)
{
    int max = content_h(a) - view_h(a);
    top = top > max ? (max > 0 ? max : 0) : top < 0 ? 0 : top;
    if (top != a->top)
        a->top = top, a->win.redraw = true;
}

/* The grid's left edge: what the columns leave over is shared by the two sides. */
static int grid_x(const struct app *a)
{
    struct wlsbar s = bar(a);
    return LM_MAX(0, (a->win.bw - (wlsbar_on(&s) ? wlsbar_w() : 0) - columns(a) * TILE_W) / 2);
}

/* The tile under the pointer, -1 = none. */
static int hit(const struct app *a)
{
    int x = (int)a->px - grid_x(a), y = (int)a->py + a->top - PAD;
    if (a->px < 0 || a->py >= view_h(a) || x < 0 || y < 0 || x / TILE_W >= columns(a))
        return -1;
    int i = y / TILE_H * columns(a) + x / TILE_W;
    return i < N ? i : -1;
}

static void make_icons(struct app *a)
{
    int side = ICON * wlwin_scale(&a->win);
    if (side == a->side)
        return;
    free(a->pic);
    a->side = 0;
    a->pic = calloc((size_t)N * (size_t)side * (size_t)side, 4);
    if (!a->pic)
        return;
    a->side = side;
    float R = (float)side * 0.40f;
    for (int i = 0; i < N; i++)
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++) {
                uint32_t p = lm_dockicon_pixel(ITEMS[i].icon, (float)x + 0.5f - (float)side / 2, (float)y + 0.5f - (float)side / 2, R, 0.0f), al = p >> 24;
                if (!al)
                    continue;
                uint32_t r = ((p >> 16) & 255) * 255 / al, g = ((p >> 8) & 255) * 255 / al, b = (p & 255) * 255 / al;
                a->pic[((size_t)i * (size_t)side + (size_t)y) * (size_t)side + (size_t)x] =
                    (al << 24) | (LM_MIN(r, 255u) << 16) | (LM_MIN(g, 255u) << 8) | LM_MIN(b, 255u);
            }
}

static uint32_t mix(uint32_t a, uint32_t b, int pct)
{
    uint32_t r = 0;
    for (int s = 0; s < 24; s += 8)
        r |= ((((a >> s) & 255) * (uint32_t)(100 - pct) + ((b >> s) & 255) * (uint32_t)pct) / 100) << s;
    return r;
}

static void centred(struct wlwin *w, int cx, int y, const char *s, uint32_t col, int max)
{
    int tw = LM_MIN(lm_font_text_width(s), max);
    wlwin_text(w, cx - tw / 2, y, s, 1, col, max);
}

/* The lines of `s` broken at spaces to fit `width`: painted at (x, y) when `w` is given; returns how many there are. */
static int wrap(struct wlwin *w, int x, int y, const char *s, int width, uint32_t col)
{
    int lines = 0;
    while (*s) {
        char line[200];
        size_t n = 0, fit = 0;
        for (;;) {
            size_t e = n;
            while (s[e] == ' ')
                e++;
            while (s[e] && s[e] != ' ')
                e++;
            if (e == n || e >= sizeof(line))
                break;
            memcpy(line, s, e);
            line[e] = 0;
            if (fit && lm_font_text_width(line) > width)
                break;
            n = fit = e;
        }
        if (!fit)
            break;
        memcpy(line, s, fit);
        line[fit] = 0;
        if (w)
            wlwin_text(w, x, y + lines * (LM_FONT_H + 2), line, 1, col, width);
        lines++;
        s += fit;
        while (*s == ' ')
            s++;
    }
    return lines;
}

/* The tooltip of the tile under the pointer: below it, above when there is no room there, inside the window. */
static void paint_tip(struct wlwin *w, struct app *a, int x0, int cols)
{
    const char *about = tr(ITEMS[a->hover].about), *act = a->on[a->hover] ? tr("Click to remove it") : tr("Click to show it");
    int tw = LM_MIN(TIP_W, w->bw - 8), inner = tw - 20;
    int h = (wrap(NULL, 0, 0, about, inner, 0) + 1) * (LM_FONT_H + 2) + 18;
    int tile_y = PAD + a->hover / cols * TILE_H - a->top;
    int x = x0 + a->hover % cols * TILE_W + TILE_W / 2 - tw / 2;
    x = LM_MAX(4, LM_MIN(x, w->bw - tw - 4));
    int y = tile_y + TILE_H - 6;
    if (y + h > w->bh - 4)
        y = tile_y - h + 2;
    y = LM_MAX(4, LM_MIN(y, w->bh - h - 4));
    wlwin_round_fill(w, x, y, tw, h, 10, mix(lm_theme.background, lm_theme.text, 30));
    wlwin_round_fill(w, x + 1, y + 1, tw - 2, h - 2, 9, mix(lm_theme.background, lm_theme.text, 8));
    int lines = wrap(w, x + 10, y + 8, about, inner, lm_theme.text);
    wlwin_text(w, x + 10, y + 12 + lines * (LM_FONT_H + 2), act, 1, lm_theme.text_dim, inner);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    make_icons(a);
    scroll_to(a, a->top);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    int cols = columns(a), x0 = grid_x(a);
    a->hover = hit(a);
    for (int i = 0; i < N; i++) {
        int x = x0 + i % cols * TILE_W, y = PAD + i / cols * TILE_H - a->top;
        if (y + TILE_H <= 0 || y >= view_h(a))
            continue;
        bool on = a->on[i], hot = a->hover == i;
        uint32_t tile = on ? mix(lm_theme.background, lm_theme.accent, hot ? 30 : 20) : hot ? mix(lm_theme.background, lm_theme.text, 10) : lm_theme.background;
        if (on)                                             /* a ring round a lit tile */
            wlwin_round_fill(w, x + 4, y + 2, TILE_W - 8, TILE_H - 6, 14, mix(lm_theme.background, lm_theme.accent, 70));
        wlwin_round_fill(w, x + 5, y + 3, TILE_W - 10, TILE_H - 8, 13, tile);
        int ix = x + (TILE_W - ICON) / 2, iy = y + 10;
        if (a->side)
            wlwin_blit_px_over(w, ix, iy, a->pic + (size_t)i * (size_t)a->side * (size_t)a->side, a->side, a->side, a->side);
        if (!on)                                            /* faded: a veil of the tile's colour over the icon */
            wlwin_shade(w, ix + 6, iy + 6, ICON - 12, ICON - 12, tile, 130);
        else {                                              /* a tick in a green disc at the icon's corner */
            int cx = ix + ICON - 9, cy = iy + 9;
            wlwin_round_fill(w, cx - 9, cy - 9, 18, 18, 9, lm_theme.ok);
            for (int k = 0; k < 4; k++)
                wlwin_fill(w, cx - 5 + k, cy - 1 + k, 2, 2, 0xffffff);
            for (int k = 0; k < 7; k++)
                wlwin_fill(w, cx - 2 + k, cy + 2 - k, 2, 2, 0xffffff);
        }
        centred(w, x + TILE_W / 2, y + TILE_H - 12 - LM_FONT_H, tr(ITEMS[i].name), on ? lm_theme.text : lm_theme.text_dim, TILE_W - 14);
    }
    struct wlsbar s = bar(a);
    wlsbar_paint(w, &s, a->grab >= 0);
    if (a->tip && a->hover >= 0)
        paint_tip(w, a, x0, cols);
}

/* What the cards and the ring are doing now (the settings come as events). */
static void look(struct app *a)
{
    for (int i = 0; i < N; i++) {
        if (ITEMS[i].how != CARD)
            continue;
        bool on = deskcard_pid(ITEMS[i].key) > 0;
        if (on != a->on[i])
            a->on[i] = on, a->win.redraw = true;
    }
}

static void press(struct app *a, int i)
{
    const struct item *it = &ITEMS[i];
    if (it->how == SETTING && a->settings) {
        WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = it->key }, { .s = a->on[i] ? "0" : "1" });
    } else if (it->how == CARD) {
        char comment[96];
        snprintf(comment, sizeof(comment), tr("%s, on the desktop; written by mellagui-gadgets"), it->name);
        a->on[i] = deskcard_toggle(it->key, it->size, comment) != 0;
        a->win.redraw = true;
    }
}

static void on_setting(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
    (void)c; (void)id;
    struct app *a = data;
    if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
        return;
    for (int i = 0; i < N; i++)
        if (ITEMS[i].how != CARD && !strcmp(args[0].s, ITEMS[i].key)) {
            bool on = !strcmp(args[1].s, "1");
            if (on != a->on[i])
                a->on[i] = on, a->win.redraw = true;
        }
}

static void on_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    (void)version;
    struct app *a = w->data;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, on_setting, a);
}

static void pointer(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    int before = hit(a);
    if (op == LM_WL_POINTER_EVT_ENTER || op == LM_WL_POINTER_EVT_MOTION) {
        int k = op == LM_WL_POINTER_EVT_ENTER ? 2 : 1;
        a->px = lm_fixed_to_double(args[k].f);
        a->py = lm_fixed_to_double(args[k + 1].f);
        if (a->grab >= 0) {
            struct wlsbar s = bar(a);
            scroll_to(a, wlsbar_drag(&s, a->py, a->grab));
        }
    } else if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->px = -1;
        a->tip = a->quiet = false;
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        struct wlsbar s = bar(a);
        int top = a->top, grab = -1;
        if (!args[3].u) {
            a->grab = -1;
        } else if (wlsbar_press(&s, a->px, a->py, &top, &grab)) {
            a->grab = grab;
            scroll_to(a, top);
        } else if (hit(a) >= 0) {
            press(a, hit(a));
            a->tip = false, a->quiet = true;
        }
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        scroll_to(a, a->top + (lm_fixed_to_double(args[2].f) > 0 ? TILE_H / 2 : -TILE_H / 2));
    }
    if (hit(a) != before) {
        a->since = lm_mono_ms();
        a->tip = a->quiet = false;
        w->redraw = true;
    }
}

int main(void)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGCHLD, SIG_DFL);           /* deskcard.c waits for its children */
    static const struct wlwin_ops ops = { .paint = paint, .global = on_global, .pointer = pointer };
    static struct app a = { .grab = -1, .hover = -1, .px = -1 };
    if (wlwin_connect(&a.win, "mellagui-gadgets", &ops, &a) < 0)
        return 1;
    look(&a);
    if (wlwin_open(&a.win, N_("Gadgets"), "mellagui.gadgets", 4 * TILE_W + 2 * PAD, 3 * TILE_H + 2 * PAD, TILE_W + 2 * PAD, TILE_H + 2 * PAD) < 0)
        return 1;
    a.win.title_key = N_("Gadgets");
    while (wlwin_step(&a.win, a.hover >= 0 && !a.tip && !a.quiet ? 50 : 700)) {
        look(&a);
        if (!a.tip && !a.quiet && a.px >= 0 && hit(&a) >= 0 && lm_mono_ms() - a.since >= TIP_MS)
            a.tip = true, a.win.redraw = true;
    }
    wlwin_destroy(&a.win);
    return 0;
}
