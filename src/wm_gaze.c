/* Clicking by looking: with the gaze bubble on, what can be clicked and is looked at fills a bar in the bubble (config.osk_gaze_ms) and,
 * when it is full, gets a left click: the panel, window buttons, menus, the dock, the launcher and, unless the setting `gaze-click` is
 * off, any place in a program's window where the eyes rest (the compositor does not know which of its parts are buttons). The pointer
 * goes there for the click and back where it was. After a click nothing fills until the eyes have moved away. The on-screen keyboard
 * types by its own rules (wm_osk.c). */
#include "wm_priv.h"

#define GAZE_REST 40                /* in a window: the eyes "stay" while they are this near (px) */
#define GAZE_AWAY 80                /* after a click: this far before anything fills again */
#define GAZE_FLICKER_MS 150

/* What of `p` can be clicked by looking. */
static bool gaze_clickable(const struct lm_wm *wm, const struct lm_pick *p)
{
    if (wm->launcher_edit || wm->launcher_form)                     /* (changing and removing stay with the mouse) */
        return p->kind == LM_PICK_LAUNCHER_BUTTON && p->index == 1;
    switch (p->kind) {
    case LM_PICK_SURFACE: return wm->srv->config.gaze_click;
    case LM_PICK_CLOSE: case LM_PICK_MAXIMIZE: case LM_PICK_MINIMIZE:
    case LM_PICK_PANEL_LAUNCHER: case LM_PICK_ABOUT_BUTTON: case LM_PICK_LAUNCHER_ITEM: case LM_PICK_LAUNCHER_PAGE:
    case LM_PICK_LAUNCHER_BUTTON: case LM_PICK_PANEL_CLOCK: case LM_PICK_PANEL_POWER: case LM_PICK_POWER_BUTTON: case LM_PICK_MENU_ITEM:
    case LM_PICK_PANEL_OSK: case LM_PICK_PANEL_QUICK: case LM_PICK_PANEL_LAYOUT: case LM_PICK_PANEL_STICKY: case LM_PICK_PANEL_MAGNIFIER:
    case LM_PICK_PANEL_WORKSPACE: case LM_PICK_PANEL_TASK: case LM_PICK_PANEL_TRAY: case LM_PICK_DOCK_ITEM: case LM_PICK_SHOT_CARD:
    case LM_PICK_NOTIFY: case LM_PICK_OVERVIEW_ITEM: case LM_PICK_OVERVIEW_WS:
        return true;
    default: return false;
    }
}

static void gaze_click(struct lm_wm *wm, double x, double y)
{
    struct lm_seat *seat = wm->srv->seat;
    if (!seat)
        return;
    double px = 0, py = 0;
    lm_seat_pointer_position(seat, &px, &py);
    lm_seat_pointer_warp(seat, x, y);
    struct lm_input_event ev = { .type = LM_INPUT_POINTER_BUTTON, .time_ms = lm_now_msec32() };
    ev.u.button.code = BTN_LEFT;
    ev.u.button.pressed = true;
    lm_seat_handle_input(seat, &ev);
    ev.u.button.pressed = false;
    lm_seat_handle_input(seat, &ev);
    lm_seat_pointer_warp(seat, px, py);
}

static void gaze_bar(struct lm_wm *wm, int pct)
{
    if (pct != wm->gaze_pct) {
        wm->gaze_pct = pct;
        damage_rect(wm, &wm->gaze_rect);
    }
}

/* Where the eyes look (the bubble is on), or nowhere. */
void gaze_look(struct lm_wm *wm, bool looking, double x, double y)
{
    dock_gaze(wm, looking, x, y);
    int ix = (int)lround(x), iy = (int)lround(y), kind = 0, index = 0;
    uint64_t now = lm_now_ms();
    bool usable = looking && !lm_lock_active(wm->srv->lock);
    struct lm_pick pick = { 0 };
    if (usable)
        lm_wm_pick(wm, x, y, &pick);
    const struct lm_window *win = NULL;
    if (usable && gaze_clickable(wm, &pick)) {
        kind = pick.kind;
        win = pick.window;
        if (kind == LM_PICK_SURFACE) {                              /* a place, not a thing: the same while the eyes stay near */
            if (wm->gaze_kind == kind && wm->gaze_win == win && abs(ix - wm->gaze_ax) <= GAZE_REST && abs(iy - wm->gaze_ay) <= GAZE_REST)
                index = wm->gaze_index;
            else
                index = wm->gaze_index + 1;
        } else {
            index = pick.index;
        }
    }

    if (kind == LM_PICK_LAUNCHER_ITEM && wm->launcher_sel != index) {
        int old = wm->launcher_sel;
        wm->launcher_sel = index;
        launcher_damage_hover(wm, old, wm->launcher_hover_btn);
    }

    if (wm->gaze_spent && (!usable || abs(ix - wm->gaze_spent_x) > GAZE_AWAY || abs(iy - wm->gaze_spent_y) > GAZE_AWAY))
        wm->gaze_spent = false;
    bool same = kind == wm->gaze_kind && index == wm->gaze_index && win == wm->gaze_win;
    if (!same && usable && wm->gaze_kind && now - wm->gaze_seen < GAZE_FLICKER_MS)
        return;                                                     /* (a flicker of the gaze) */
    if (!same) {
        wm->gaze_since = now;
        wm->gaze_ax = ix, wm->gaze_ay = iy;
    }
    wm->gaze_kind = kind;
    wm->gaze_index = index;
    wm->gaze_win = win;
    int was = same ? wm->gaze_pct : 0, pct = 0;
    if (kind && !wm->gaze_spent) {
        wm->gaze_seen = now;
        pct = was == 100 ? 100 : (int)LM_MIN((now - wm->gaze_since) * 100 / (uint64_t)LM_MAX(wm->srv->config.osk_gaze_ms, 1), 100);
    } else {
        wm->gaze_since = now;
    }
    if (pct == 100 && was < 100) {
        wm->gaze_spent = true;
        wm->gaze_spent_x = ix, wm->gaze_spent_y = iy;
        gaze_bar(wm, 0);
        gaze_click(wm, x, y);
        return;
    }
    gaze_bar(wm, pct);
}
