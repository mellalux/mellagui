/*
 * Gadgets: every desktop card of MellaGUI in one window, each with its switch.
 *
 * The first four cards have a setting each (`gadget`, `mixer`, `sysinfo`, `smart`: the compositor runs them), the rest are started here (deskcard.h:
 * gadgets/NAME.conf and a pid file). The gaze bubble is no card: its switch is on the Eyes card.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deskcard.h"
#include "font.h"
#include "protocol.h"
#include "theme.h"
#include "wlsbar.h"
#include "wlwin.h"

#define ROW_H 44
#define SW_W 56

enum how { SETTING, CARD };

static const struct item {
    enum how how;
    const char *name, *about, *key, *size;
} ITEMS[] = {
    { SETTING, "Clipboard", "The last things you copied", "gadget", NULL },
    { SETTING, "Mixer", "Volume of the outputs and programs", "mixer", NULL },
    { SETTING, "System", "Processor, memory, network", "sysinfo", NULL },
    { SETTING, "Smart home", "Switches of your devices", "smart", NULL },
    { CARD, "Weather", "The weather of your place", "weather", "270x190" },
    { CARD, "Music", "What plays now", "music", "300x128" },
    { CARD, "Electricity price", "The exchange price today", "price", "300x170" },
    { CARD, "Stocks", "The stocks you watch", "stocks", "300x230" },
    { CARD, "Equalizer", "The sound's ten bands", "equalizer", "300x150" },
    { CARD, "Mail", "Unread mail", "mail", "300x240" },
    { CARD, "Eyes", "What the eye tracker sees", "eyes", "340x270" },
};
#define N ((int)(sizeof(ITEMS) / sizeof(ITEMS[0])))

struct app {
    struct wlwin win;
    uint32_t settings;
    bool on[N];
    int top, grab, hover;               /* the list's first pixel; a held thumb (-1 = none) */
    double px, py;
    bool held;
};

static struct wlsbar bar(const struct app *a)
{
    return (struct wlsbar){ a->win.bw - wlsbar_w(), 0, wlsbar_w(), a->win.bh, N * ROW_H, a->win.bh, a->top };
}

static void scroll_to(struct app *a, int top)
{
    int max = N * ROW_H - a->win.bh;
    a->top = top > max ? (max > 0 ? max : 0) : top < 0 ? 0 : top;
    a->win.redraw = true;
}

/* The row whose switch is under the pointer, -1 = none. */
static int hit(const struct app *a)
{
    struct wlsbar s = bar(a);
    int right = a->win.bw - (wlsbar_on(&s) ? wlsbar_w() : 0) - 12, i = ((int)a->py + a->top) / ROW_H;
    return i >= 0 && i < N && a->px >= right - SW_W && a->px < right ? i : -1;
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    scroll_to(a, a->top);
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    struct wlsbar s = bar(a);
    int right = w->bw - (wlsbar_on(&s) ? wlsbar_w() : 0) - 12;
    for (int i = 0; i < N; i++) {
        int y = i * ROW_H - a->top;
        if (y + ROW_H <= 0 || y >= w->bh)
            continue;
        wlwin_text_bold(w, 14, y + 6, ITEMS[i].name, 1, lm_theme.text, right - SW_W - 24);
        wlwin_text(w, 14, y + 8 + LM_FONT_H, ITEMS[i].about, 1, lm_theme.text_dim, right - SW_W - 24);
        const char *label = a->on[i] ? "On" : "Off";
        uint32_t bg = a->on[i] ? lm_theme.accent : hit(a) == i ? lm_theme.control_hot : lm_theme.control;
        wlwin_round_fill(w, right - SW_W, y + 10, SW_W, 24, 12, bg);
        wlwin_text(w, right - SW_W + (SW_W - lm_font_text_width(label)) / 2, y + 10 + (24 - LM_FONT_H) / 2, label, 1, a->on[i] ? lm_theme.on_colour : lm_theme.text, 0);
    }
    wlsbar_paint(w, &s, a->grab >= 0);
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
        snprintf(comment, sizeof(comment), "%s, on the desktop; written by mellagui-gadgets", it->name);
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
        }
        w->redraw = true;
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        scroll_to(a, a->top + (lm_fixed_to_double(args[2].f) > 0 ? ROW_H : -ROW_H));
    }
    if (hit(a) != before)
        w->redraw = true;
}

int main(void)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGCHLD, SIG_DFL);           /* deskcard.c waits for its children */
    static const struct wlwin_ops ops = { .paint = paint, .global = on_global, .pointer = pointer };
    static struct app a = { .grab = -1, .px = -1 };
    if (wlwin_connect(&a.win, "mellagui-gadgets", &ops, &a) < 0)
        return 1;
    look(&a);
    if (wlwin_open(&a.win, "Gadgets", "mellagui.gadgets", 400, N * ROW_H, 320, 200) < 0)
        return 1;
    while (wlwin_step(&a.win, 700))
        look(&a);
    wlwin_destroy(&a.win);
    return 0;
}
