/* Clicking by looking: with the gaze bubble on, what can be clicked and is looked at fills a bar in the bubble (config.osk_gaze_ms) and,
 * when it is full, gets a left click: the panel, window buttons, menus, the dock, the launcher and, unless the setting `gaze-click` is
 * off, any place in a program's window where the eyes rest (the compositor does not know which of its parts are buttons). The pointer
 * goes there for the click and back where it was. After a click nothing fills until the eyes have moved away. The on-screen keyboard
 * types by its own rules (wm_osk.c).
 *
 * The eyes are some centimetres off, so small things are first magnified (setting `gaze-zoom`): when they rest in a window, on a title
 * bar or on the panel for half the time, the bubble grows and shows what is under it LM_LENS_ZOOM times as big; looking at a place in
 * that picture for the whole time clicks the place it shows. Looking away closes it. */
#include "wm_priv.h"

#define GAZE_REST 40                /* in a window: the eyes "stay" while they are this near (px) */
#define GAZE_AWAY 80                /* after a click: this far before anything fills again */
#define GAZE_FLICKER_MS 150
#define LENS_LIMIT_MS 10000         /* a magnifying bubble nothing is picked from goes away */

/* The small things: clicked through the magnifying bubble (when it is on). The dock, the launcher, menus and cards are big enough. */
static bool gaze_small(const struct lm_wm *wm, const struct lm_pick *p)
{
    if (!wm->srv->config.gaze_zoom || wm->launcher_open || wm->ov.open)
        return false;
    switch (p->kind) {
    case LM_PICK_SURFACE: return wm->srv->config.gaze_click;
    case LM_PICK_TITLEBAR: case LM_PICK_CLOSE: case LM_PICK_MAXIMIZE: case LM_PICK_MINIMIZE: case LM_PICK_PANEL:
    case LM_PICK_PANEL_LAUNCHER: case LM_PICK_PANEL_CLOCK: case LM_PICK_PANEL_POWER: case LM_PICK_PANEL_OSK: case LM_PICK_PANEL_QUICK:
    case LM_PICK_PANEL_LAYOUT: case LM_PICK_PANEL_STICKY: case LM_PICK_PANEL_MAGNIFIER: case LM_PICK_PANEL_WORKSPACE:
    case LM_PICK_PANEL_TASK: case LM_PICK_PANEL_TRAY:
        return true;
    default: return false;
    }
}

static void lens_damage(struct lm_wm *wm)
{
    struct lm_rect r = lm_rect_make(wm->lens_cx - LM_LENS_R - 8, wm->lens_cy - LM_LENS_R - 8, 2 * LM_LENS_R + 16, 2 * LM_LENS_R + 16);
    damage_rect(wm, &r);
    damage_rect(wm, &wm->gaze_rect);
}

static void lens_close(struct lm_wm *wm)
{
    if (!wm->lens_px)
        return;
    lens_damage(wm);
    free(wm->lens_px);
    wm->lens_px = NULL;
    wm->gaze_pct = 0;
    wm->gaze_rect = lm_rect_make((int)lround(wm->gaze_x) - LM_GAZE_BOX, (int)lround(wm->gaze_y) - LM_GAZE_BOX, 2 * LM_GAZE_BOX, 2 * LM_GAZE_BOX);
    damage_rect(wm, &wm->gaze_rect);
}

static bool lens_open(struct lm_wm *wm, int x, int y)
{
    struct lm_output *o = lm_output_nearest(wm->srv, x, y);
    if (!o || !wm->srv->render)
        return false;
    struct lm_rect or = lm_output_rect(o);
    int half = LM_LENS_R / LM_LENS_ZOOM, w = 0, h = 0, kind = wm->gaze;
    if (or.w < 2 * LM_LENS_R || or.h < 2 * LM_LENS_R)
        return false;
    int sx = LM_MIN(LM_MAX(x, or.x + half), or.x + or.w - half), sy = LM_MIN(LM_MAX(y, or.y + half), or.y + or.h - half);
    struct lm_rect src = lm_rect_make(sx - half, sy - half, 2 * half, 2 * half);
    wm->gaze = 0;                                                   /* (the picture without the bubble in it) */
    wm->lens_px = lm_render_capture(wm->srv->render, &src, &w, &h);
    wm->gaze = kind;
    if (!wm->lens_px)
        return false;
    damage_rect(wm, &wm->gaze_rect);
    wm->lens_w = w, wm->lens_h = h;
    wm->lens_gen++;
    wm->lens_sx = sx, wm->lens_sy = sy;
    wm->lens_cx = LM_MIN(LM_MAX(x, or.x + LM_LENS_R), or.x + or.w - LM_LENS_R);
    wm->lens_cy = LM_MIN(LM_MAX(y, or.y + LM_LENS_R), or.y + or.h - LM_LENS_R);
    wm->lens_gx = x, wm->lens_gy = y;
    wm->lens_since = lm_now_ms();
    wm->gaze_rect = lm_rect_make(wm->lens_cx - LM_LENS_R, wm->lens_cy - LM_LENS_R, 2 * LM_LENS_R, 2 * LM_LENS_R);
    lens_damage(wm);
    return true;
}

static void gaze_click(struct lm_wm *wm, double x, double y);

/* The eyes are choosing in the magnifying bubble. */
static void lens_look(struct lm_wm *wm, bool looking, int ix, int iy)
{
    uint64_t now = lm_now_ms();
    if (!looking || lm_lock_active(wm->srv->lock) || now - wm->lens_since > LENS_LIMIT_MS ||
        hypot(ix - wm->lens_cx, iy - wm->lens_cy) > LM_LENS_R + 60) {
        wm->gaze_spent = looking;                                   /* (looked too long: not again from the same place) */
        wm->gaze_spent_x = ix, wm->gaze_spent_y = iy;
        wm->gaze_kind = 0;
        lens_close(wm);
        return;
    }
    if (abs(ix - wm->gaze_ax) > GAZE_REST || abs(iy - wm->gaze_ay) > GAZE_REST) {
        wm->gaze_ax = ix, wm->gaze_ay = iy;
        wm->gaze_since = now;
    }
    int pct = (int)LM_MIN((now - wm->gaze_since) * 100 / (uint64_t)LM_MAX(wm->srv->config.osk_gaze_ms, 1), 100);
    if (ix != wm->lens_gx || iy != wm->lens_gy || pct != wm->gaze_pct) {
        wm->lens_gx = ix, wm->lens_gy = iy;
        wm->gaze_pct = pct;
        lens_damage(wm);
    }
    if (pct < 100)
        return;
    double tx = wm->lens_sx + (double)(ix - wm->lens_cx) / LM_LENS_ZOOM, ty = wm->lens_sy + (double)(iy - wm->lens_cy) / LM_LENS_ZOOM;
    lens_close(wm);
    wm->gaze_spent = true;
    wm->gaze_spent_x = ix, wm->gaze_spent_y = iy;
    struct lm_pick pick = { 0 };
    lm_wm_pick(wm, tx, ty, &pick);
    if (pick.kind != LM_PICK_SURFACE || wm->srv->config.gaze_click)
        gaze_click(wm, tx, ty);
}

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
    if (wm->lens_px) {
        lens_look(wm, looking, ix, iy);
        return;
    }
    if (usable)
        lm_wm_pick(wm, x, y, &pick);
    const struct lm_window *win = NULL;
    bool small = usable && gaze_small(wm, &pick);
    if (small || (usable && gaze_clickable(wm, &pick))) {
        kind = small ? LM_PICK_SURFACE : pick.kind;                 /* (the small things are a place too: the bubble finds the thing) */
        win = small ? NULL : pick.window;
        if (kind == LM_PICK_SURFACE) {
            if (!small)
                win = pick.window;                              /* a place, not a thing: the same while the eyes stay near */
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
        int ms = small ? wm->srv->config.osk_gaze_ms / 2 : wm->srv->config.osk_gaze_ms;     /* (opening the bubble takes half) */
        pct = was == 100 ? 100 : (int)LM_MIN((now - wm->gaze_since) * 100 / (uint64_t)LM_MAX(ms, 1), 100);
    } else {
        wm->gaze_since = now;
    }
    if (pct == 100 && was < 100 && small) {
        gaze_bar(wm, 0);
        wm->gaze_since = now;
        lens_open(wm, ix, iy);
        return;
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
