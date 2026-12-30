/* Clicking by looking: with the gaze bubble on, what can be clicked and is looked at fills a bar in the bubble (config.osk_gaze_ms) and,
 * when it is full, gets a left click: the panel, window buttons, menus, the dock, the launcher and, unless the setting `gaze-click` is
 * off, any place in a program's window where the eyes rest (the compositor does not know which of its parts are buttons). The pointer
 * goes there for the click and back where it was. After a click nothing fills until the eyes have moved away. The on-screen keyboard
 * types by its own rules (wm_osk.c).
 *
 * The eyes are some centimetres off, so small things are first magnified (setting `gaze-zoom`): when they rest in a window, on a title
 * bar or on the panel for half the time, the bubble grows and shows what is under it LM_LENS_ZOOM times as big; looking at a place in
 * that picture for the whole time clicks the place it shows. Looking away closes it.
 *
 * Looking at the middle of the right edge brings the helper buttons (setting `gaze-helper`): Right click, Double click and Drag make the
 * next click that; looked at again, every click until looked at a third time. A drag takes hold where the click would go, the pointer
 * then follows the bubble, and resting the eyes lets go; resting where it was taken, or losing the eyes, puts it back. Which buttons
 * there are, on which edge, and buttons for a key or a program: the [gaze-helper] section of mellagui.conf. */
#include "wm_priv.h"
#include "lang.h"

#define GAZE_REST 40                /* in a window: the eyes "stay" while they are this near (px) */
#define GAZE_AWAY 80                /* after a click: this far before anything fills again */
#define GAZE_FLICKER_MS 150
#define LENS_LIMIT_MS 10000         /* a magnifying bubble nothing is picked from goes away */
#define BAR_REVEAL_MS 250
#define BAR_HIDE_MS 800             /* the helper buttons go this long after the eyes left them */

/* ---- the helper buttons' configuration ---------------------------------------------------------------------------------------- */

struct bar_button {
    char label[24];
    int mode;                       /* 1 right, 2 double, 3 drag; 0: a key or a command */
    uint32_t mods, code;            /* the key, */
    char cmd[200];                  /* or the command */
    char value[200];                /* as it is written */
};
static const struct bar_button bar_defaults[3] = { { N_("Right click"), 1, 0, 0, "", "@right" }, { N_("Double click"), 2, 0, 0, "", "@double" },
                                                 { N_("Drag"), 3, 0, 0, "", "@drag" } };
static struct bar_button bar_own[LM_GAZEBAR_MAX];
static int bar_own_n;
static bool bar_left;
static int bar_gen;

static const struct bar_button *bar_at(int i) { return bar_own_n ? &bar_own[i] : &bar_defaults[i]; }
int lm_gazebar_count(void) { return bar_own_n ? bar_own_n : 3; }
const char *lm_gazebar_label(int i) { return i >= 0 && i < lm_gazebar_count() ? bar_at(i)->label : ""; }
int lm_gazebar_mode(int i) { return i >= 0 && i < lm_gazebar_count() ? bar_at(i)->mode : 0; }

const char *lm_gazebar_value(int i) { return i >= 0 && i < lm_gazebar_count() ? bar_at(i)->value : ""; }
bool lm_gazebar_left(void) { return bar_left; }

void lm_gazebar_reset(void)
{
    bar_own_n = 0;
    bar_left = false;
    bar_gen++;
}

bool lm_gazebar_conf(const char *key, const char *value)
{
    if (!strcmp(key, "side")) {
        if (strcmp(value, "left") && strcmp(value, "right"))
            return false;
        bar_left = !strcmp(value, "left");
        return true;
    }
    struct bar_button b = { 0 };
    if (bar_own_n >= LM_GAZEBAR_MAX || !*key || strlen(key) >= sizeof(b.label) || !*value || strlen(value) >= sizeof(b.cmd))
        return false;
    strcpy(b.label, key);
    strcpy(b.value, value);
    if (!strcmp(value, "@right"))
        b.mode = 1;
    else if (!strcmp(value, "@double"))
        b.mode = 2;
    else if (!strcmp(value, "@drag"))
        b.mode = 3;
    else if (!strncmp(value, "@key ", 5)) {
        if (!lm_keys_parse_combo(value + 5, &b.mods, &b.code))
            return false;
    } else if (*value == '@') {
        return false;
    } else {
        strcpy(b.cmd, value);
    }
    bar_own[bar_own_n++] = b;
    bar_gen++;
    return true;
}

int gaze_bar_gen(void) { return bar_gen; }

/* A button that does something at once: its key with the modifiers held, or its program. */
static void bar_do(struct lm_wm *wm, const struct bar_button *b)
{
    if (*b->cmd) {
        lm_server_spawn(wm->srv, b->cmd);
        return;
    }
    static const struct { uint32_t mod, code; } held[] = { { LM_MOD_CTRL, KEY_LEFTCTRL }, { LM_MOD_ALT, KEY_LEFTALT },
                                                           { LM_MOD_SHIFT, KEY_LEFTSHIFT }, { LM_MOD_SUPER, KEY_LEFTMETA } };
    if (!wm->srv->input)
        return;
    struct lm_input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = LM_INPUT_KEY;
    for (int down = 1; down >= 0; down--) {
        for (int i = 0; down && i < 4; i++)
            if (b->mods & held[i].mod) {
                ev.u.key.code = held[i].code;
                ev.u.key.pressed = true;
                lm_input_inject(wm->srv->input, &ev);
            }
        ev.u.key.code = b->code;
        ev.u.key.pressed = down != 0;
        lm_input_inject(wm->srv->input, &ev);
    }
    for (int i = 3; i >= 0; i--)
        if (b->mods & held[i].mod) {
            ev.u.key.code = held[i].code;
            ev.u.key.pressed = false;
            lm_input_inject(wm->srv->input, &ev);
        }
}

struct lm_rect gaze_bar_rect(const struct lm_wm *wm)
{
    struct lm_output *o = lm_output_primary(wm->srv);
    if (!o)
        return lm_rect_make(0, 0, 0, 0);
    struct lm_rect or = lm_output_rect(o);
    int h = lm_gazebar_count() * (LM_GAZEBAR_H + LM_GAZEBAR_GAP) - LM_GAZEBAR_GAP;
    return lm_rect_make(bar_left ? or.x + 8 : or.x + or.w - LM_GAZEBAR_W - 8, or.y + (or.h - h) / 2, LM_GAZEBAR_W, h);
}

static void bar_damage(struct lm_wm *wm)
{
    struct lm_rect r = gaze_bar_rect(wm);
    damage_rect(wm, &r);
}

bool gaze_bar_pick(const struct lm_wm *wm, int ix, int iy, struct lm_pick *out)
{
    if (!wm->bar_shown || (wm->gaze != 1 && wm->gaze != 2) || lm_lock_active(wm->srv->lock))
        return false;
    struct lm_rect r = gaze_bar_rect(wm);
    if (!lm_rect_contains(&r, ix, iy) || (iy - r.y) % (LM_GAZEBAR_H + LM_GAZEBAR_GAP) >= LM_GAZEBAR_H)
        return false;
    out->kind = LM_PICK_GAZEBAR;
    out->index = (iy - r.y) / (LM_GAZEBAR_H + LM_GAZEBAR_GAP);
    out->rect = r;
    return true;
}

void gaze_bar_press(struct lm_wm *wm, int i)
{
    if (i < 0 || i >= lm_gazebar_count())
        return;
    int mode = lm_gazebar_mode(i);
    if (!mode) {
        bar_do(wm, bar_at(i));
        return;
    }
    if (wm->bar_mode != mode) {
        wm->bar_mode = mode;
        wm->bar_locked = false;
    } else if (!wm->bar_locked) {
        wm->bar_locked = true;
    } else {
        wm->bar_mode = 0;
        wm->bar_locked = false;
    }
    bar_damage(wm);
}

/* The helper buttons come and go with the eyes; a chosen mode keeps them there. */
static void bar_look(struct lm_wm *wm, bool looking, int ix, int iy)
{
    uint64_t now = lm_now_ms();
    bool usable = looking && wm->srv->config.gaze_helper && !lm_lock_active(wm->srv->lock), show = false;
    struct lm_output *o = lm_output_primary(wm->srv);
    if (usable && o) {
        struct lm_rect or = lm_output_rect(o), r = gaze_bar_rect(wm);
        struct lm_rect near = lm_rect_make(r.x - (bar_left ? 8 : 60), r.y - 80, r.w + 68, r.h + 160);
        bool edge = (bar_left ? ix < or.x + or.w / 16 : ix >= or.x + or.w - or.w / 16) && lm_rect_contains(&near, ix, iy);
        if (!edge)
            wm->bar_low_since = 0;
        else if (!wm->bar_low_since)
            wm->bar_low_since = now;
        if (wm->bar_shown && lm_rect_contains(&near, ix, iy))
            wm->bar_seen = now;
        show = wm->srv->config.gaze_keep || wm->bar_mode || (wm->bar_shown ? now - wm->bar_seen < BAR_HIDE_MS : edge && now - wm->bar_low_since >= BAR_REVEAL_MS);
        if (show && !wm->bar_shown)
            wm->bar_seen = now;
    } else {
        wm->bar_low_since = 0;
        show = wm->bar_shown && wm->srv->config.gaze_keep && wm->srv->config.gaze_helper && !lm_lock_active(wm->srv->lock);  /* (a blink) */
    }
    if (show != wm->bar_shown) {
        wm->bar_shown = show;
        bar_damage(wm);
    }
}

bool gaze_bar_visible(const struct lm_wm *wm)
{
    return !lm_lock_active(wm->srv->lock) && (wm->bar_preview || (wm->bar_shown && (wm->gaze == 1 || wm->gaze == 2)));
}

static void preview_end(void *data) { lm_wm_gaze_preview(data, false); }

void lm_wm_gaze_preview(struct lm_wm *wm, bool on)
{
    if (!wm->bar_preview_timer)
        wm->bar_preview_timer = lm_loop_add_timer(wm->srv->loop, preview_end, wm);
    if (wm->bar_preview_timer)
        lm_timer_arm_ms(wm->bar_preview_timer, on ? 2500 : 0, 0);
    if (on != wm->bar_preview) {
        wm->bar_preview = on;
        bar_damage(wm);
    }
}

/* The bubble was switched on or off, or its setting changed. */
void gaze_bar_sync(struct lm_wm *wm)
{
    const struct lm_config *cfg = &wm->srv->config;
    bool on = (wm->gaze == 1 || wm->gaze == 2) && cfg->gaze_helper && !lm_lock_active(wm->srv->lock), show = wm->bar_shown;
    if (!on) {
        show = false;
        wm->bar_mode = 0, wm->bar_locked = false;
    } else if (cfg->gaze_keep) {
        show = true;
    }
    if (show != wm->bar_shown) {
        wm->bar_shown = show;
        bar_damage(wm);
    }
}

static void gaze_button(struct lm_wm *wm, uint32_t code, bool pressed)
{
    struct lm_input_event ev = { .type = LM_INPUT_POINTER_BUTTON, .time_ms = lm_now_msec32() };
    ev.u.button.code = code;
    ev.u.button.pressed = pressed;
    lm_seat_handle_input(wm->srv->seat, &ev);
}

/* Let go of what is held, at (x, y). */
static void drag_end(struct lm_wm *wm, double x, double y)
{
    struct lm_seat *seat = wm->srv->seat;
    wm->gaze_drag = false;
    struct lm_rect mark = lm_rect_make(wm->drag_fx - 16, wm->drag_fy - 16, 32, 32);
    damage_rect(wm, &mark);
    if (!seat)
        return;
    lm_seat_pointer_warp(seat, x, y);
    gaze_button(wm, BTN_LEFT, false);
    lm_seat_pointer_warp(seat, wm->drag_px, wm->drag_py);
}

void gaze_drag_follow(struct lm_wm *wm)
{
    if (wm->gaze_drag && wm->gaze_drag_moved && wm->srv->seat)
        lm_seat_pointer_warp(wm->srv->seat, wm->gaze_x, wm->gaze_y);
}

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
    case LM_PICK_TITLEBAR: return wm->bar_mode != 0;                      /* (to be carried, or double clicked) */
    case LM_PICK_GAZEBAR:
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
    struct lm_pick pick = { 0 };
    lm_wm_pick(wm, x, y, &pick);
    int mode = pick.kind == LM_PICK_GAZEBAR ? 0 : wm->bar_mode;             /* (the helper buttons themselves: a plain click) */
    double px = 0, py = 0;
    lm_seat_pointer_position(seat, &px, &py);
    lm_seat_pointer_warp(seat, x, y);
    if (mode == 3) {                                                        /* take hold */
        wm->gaze_drag = true;
        wm->gaze_drag_moved = false;
        wm->drag_fx = (int)lround(x), wm->drag_fy = (int)lround(y);
        wm->drag_ex = (int)lround(wm->gaze_tx), wm->drag_ey = (int)lround(wm->gaze_ty);
        wm->drag_px = px, wm->drag_py = py;
        wm->gaze_ax = wm->drag_ex, wm->gaze_ay = wm->drag_ey;
        wm->gaze_since = lm_now_ms();
        gaze_button(wm, BTN_LEFT, true);
        struct lm_rect mark = lm_rect_make(wm->drag_fx - 16, wm->drag_fy - 16, 32, 32);
        damage_rect(wm, &mark);
    } else {
        for (int i = 0; i < (mode == 2 ? 2 : 1); i++) {
            gaze_button(wm, mode == 1 ? BTN_RIGHT : BTN_LEFT, true);
            gaze_button(wm, mode == 1 ? BTN_RIGHT : BTN_LEFT, false);
        }
        lm_seat_pointer_warp(seat, px, py);
    }
    if (mode && !wm->bar_locked) {
        wm->bar_mode = 0;
        wm->bar_seen = 0;                                                   /* (and the buttons go) */
        bar_damage(wm);
    }
}

static void gaze_bar(struct lm_wm *wm, int pct)
{
    if (pct != wm->gaze_pct) {
        wm->gaze_pct = pct;
        damage_rect(wm, &wm->gaze_rect);
    }
}

/* Something is held: the eyes carry it, and resting them puts it down. */
static void drag_look(struct lm_wm *wm, bool looking, int ix, int iy)
{
    uint64_t now = lm_now_ms();
    if (!looking || lm_lock_active(wm->srv->lock)) {
        wm->bar_mode = 0, wm->bar_locked = false;
        drag_end(wm, wm->drag_fx, wm->drag_fy);
        gaze_bar(wm, 0);
        return;
    }
    if (!wm->gaze_drag_moved && (abs(ix - wm->drag_ex) > GAZE_AWAY || abs(iy - wm->drag_ey) > GAZE_AWAY))
        wm->gaze_drag_moved = true;
    if (abs(ix - wm->gaze_ax) > GAZE_REST || abs(iy - wm->gaze_ay) > GAZE_REST) {
        wm->gaze_ax = ix, wm->gaze_ay = iy;
        wm->gaze_since = now;
    }
    int ms = LM_MAX(wm->srv->config.osk_gaze_ms, 1) * (wm->gaze_drag_moved ? 1 : 4);     /* (not moved yet: time to look where to) */
    int pct = (int)LM_MIN((now - wm->gaze_since) * 100 / (uint64_t)ms, 100);
    gaze_bar(wm, pct);
    if (pct < 100)
        return;
    wm->gaze_spent = true;
    wm->gaze_spent_x = ix, wm->gaze_spent_y = iy;
    wm->gaze_kind = 0;
    gaze_bar(wm, 0);
    if (wm->gaze_drag_moved)
        drag_end(wm, ix, iy);
    else
        drag_end(wm, wm->drag_fx, wm->drag_fy);
}

/* Where the eyes look (the bubble is on), or nowhere. */
void gaze_look(struct lm_wm *wm, bool looking, double x, double y)
{
    dock_gaze(wm, looking, x, y);
    int ix = (int)lround(x), iy = (int)lround(y), kind = 0, index = 0;
    uint64_t now = lm_now_ms();
    bool usable = looking && !lm_lock_active(wm->srv->lock);
    struct lm_pick pick = { 0 };
    if (wm->gaze_drag) {
        drag_look(wm, looking, ix, iy);
        return;
    }
    bar_look(wm, looking, ix, iy);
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
