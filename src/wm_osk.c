/* Part of the window manager (see wm_priv.h): the on-screen keyboard */
#include "wm_priv.h"

/* ---- the on-screen keyboard ------------------------------------------------------------------------------------------------- */

bool osk_phys_down(const struct lm_wm *wm, uint32_t code)
{
    return code < 24 * 32 && ((wm->osk_phys[code / 32] >> (code % 32)) & 1u);
}

/* Puts floating window `w` at a geometry (the client is asked for the size when it differs) and repaints both places. */
static void osk_place(struct lm_wm *wm, struct lm_window *w, int32_t x, int32_t y, int32_t cw, int32_t ch)
{
    struct lm_rect before = frame_outer(w);
    w->x = x;
    w->y = y;
    if (cw != w->width || ch != w->height) {
        clamp_size(w, &cw, &ch);
        send_configure(wm, w, cw, ch);
    }
    damage_rect(wm, &before);
    damage_frame(wm, w);
    update_outputs(wm, w);
}

void lm_wm_osk_layout_changed(struct lm_wm *wm)
{
    bool avoid = wm->srv->config.osk_avoid && wm->osk_open;
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        struct wm_win *ww = WIN(w);
        if (w->states & (LM_WINDOW_MAXIMIZED | LM_WINDOW_FULLSCREEN)) {
            ww->osk_moved = false;
            if (w->states & LM_WINDOW_MAXIMIZED)
                apply_state(wm, w);                              /* the usable area is another one now */
            continue;
        }
        if (!w->mapped || w->parent || win_is_gadget(w) || win_is_desktop(w) || win_is_pet(w))        /* (the desktop cards stay where they are: the keyboard lies over them) */
            continue;
        int32_t bx = w->x, by = w->y, bw = w->width, bh = w->height;        /* the geometry the user gave it */
        if (ww->osk_moved) {
            bool same_pos = w->x == ww->osk_ax && w->y == ww->osk_ay;
            bool same_size = (w->width == ww->osk_aw && w->height == ww->osk_ah) || (w->width == ww->osk_ow && w->height == ww->osk_oh);
            if (same_pos && same_size) {
                bx = ww->osk_ox;
                by = ww->osk_oy;
                bw = ww->osk_ow;
                bh = ww->osk_oh;
            } else {
                ww->osk_moved = false;                           /* it was moved or resized since: that is the new original */
            }
        }
        int32_t nx = bx, ny = by, nw = bw, nh = bh;
        if (avoid) {
            struct lm_rect ua;
            lm_wm_usable_area(wm, bx + bw / 2, by + bh / 2, &ua);
            int32_t bottom = ua.y + ua.h - LM_BORDER_WIDTH, top = ua.y + LM_TITLEBAR_HEIGHT;
            if (by + bh > bottom) {                              /* its lower edge is under the keyboard (or the screen's edge): up, and smaller if it must */
                ny = LM_MAX(bottom - bh, top);
                if (ny + bh > bottom)
                    nh = bottom - ny;
            } else if (by < top) {                               /* the keyboard is at the top: down */
                ny = top;
                if (ny + bh > bottom)
                    nh = bottom - ny;
            }
            if (nh < bh)
                clamp_size(w, &nw, &nh);
        }
        bool differs = nx != bx || ny != by || nw != bw || nh != bh;
        if (differs && !ww->osk_moved) {
            ww->osk_moved = true;
            ww->osk_ox = bx;
            ww->osk_oy = by;
            ww->osk_ow = bw;
            ww->osk_oh = bh;
        }
        if (differs) {
            ww->osk_ax = nx;
            ww->osk_ay = ny;
            ww->osk_aw = nw;
            ww->osk_ah = nh;
            osk_place(wm, w, nx, ny, nw, nh);
        } else if (ww->osk_moved) {                              /* nothing is in its way any more: back where it was */
            ww->osk_moved = false;
            osk_place(wm, w, bx, by, bw, bh);
        }
    }
    damage_all(wm);
}

/* Is the on-screen key `k` lit by a key held on the real keyboard? A modifier key lights for either of its two keys. */
static bool osk_key_held(const struct lm_wm *wm, const struct lm_osk_key *k)
{
    switch (k->kind) {
    case LM_OSK_SHIFT: return osk_phys_down(wm, KEY_LEFTSHIFT) || osk_phys_down(wm, KEY_RIGHTSHIFT);
    case LM_OSK_CTRL: return osk_phys_down(wm, KEY_LEFTCTRL) || osk_phys_down(wm, KEY_RIGHTCTRL);
    case LM_OSK_SUPER: return osk_phys_down(wm, KEY_LEFTMETA) || osk_phys_down(wm, KEY_RIGHTMETA);
    case LM_OSK_HIDE: return false;
    default: return k->code && osk_phys_down(wm, k->code);
    }
}

/* Gives the keymap lookups (lm_keymap_keysym) the configured layouts and the active group, for labels and the launcher form. */
void keymap_sync(const struct lm_wm *wm)
{
    int layouts[LM_KBD_MAX_LAYOUTS], n = wm->srv->config.kbd_nlayouts;
    if (n < 1 || n > LM_KBD_MAX_LAYOUTS)
        n = 0;
    for (int i = 0; i < n; i++)
        layouts[i] = wm->srv->config.kbd_layouts[i];
    lm_keymap_set_groups(layouts, n);
    if (wm->srv->seat)
        lm_keymap_client_group(lm_seat_group(wm->srv->seat));
}

bool osk_geo(const struct lm_wm *wm, struct lm_osk_geo *g)
{
    if (!wm->osk_open || !wm->srv->backend)
        return false;
    struct lm_output *o = lm_output_primary(wm->srv);
    if (!o)
        return false;
    struct lm_rect r = lm_output_rect(o);
    if (wm->osk_pin)
        lm_osk_pin_geometry(&r, g);                              /* the lock screen asks for a PIN: a number pad */
    else
        lm_osk_geometry(&r, &wm->osk_pl, g);
    return true;
}

void osk_damage(struct lm_wm *wm)
{
    struct lm_osk_geo g;
    if (osk_geo(wm, &g))
        damage_rect(wm, &g.card);
    damage_panels(wm);
    modkeys_damage(wm);                                         /* (they keep above the keyboard) */
}

void osk_info(const struct lm_wm *wm, const struct lm_osk_geo *g, struct lm_osk_info *oi)
{
    memset(oi, 0, sizeof(*oi));
    oi->rect = g->card;
    oi->n = g->n;
    keymap_sync(wm);
    uint32_t locks = wm->srv->input ? lm_input_locks(wm->srv->input) : 0;
    uint32_t label_mods = wm->osk_latched;                      /* the labels show what the next key would give: also with a real Shift / AltGr held */
    if (osk_phys_down(wm, KEY_LEFTSHIFT) || osk_phys_down(wm, KEY_RIGHTSHIFT))
        label_mods |= LM_MOD_SHIFT;
    if (osk_phys_down(wm, KEY_RIGHTALT) && wm->srv->config.kbd_nlayouts > 1)
        label_mods |= LM_MOD_ALTGR;
    for (int i = 0; i < g->n; i++) {
        const struct lm_osk_key *k = &g->key[i];
        oi->key[i].rect = k->rect;
        oi->key[i].kind = (int)k->kind;
        oi->key[i].row = k->row;
        oi->key[i].code = k->code;
        lm_osk_label(k, label_mods, locks, oi->key[i].label);
        uint32_t st = 0;
        if (i == wm->osk_hover)
            st |= LM_OSK_KEY_HOVER;
        if (i == wm->osk_down || osk_key_held(wm, k))
            st |= LM_OSK_KEY_DOWN;
        if ((lm_osk_kind_mod(k->kind) & wm->osk_latched) || (k->kind == LM_OSK_CAPS && (locks & LM_MOD_CAPS)))
            st |= LM_OSK_KEY_ON;
        oi->key[i].state = st;
        oi->key[i].eye = i == wm->osk_eye_key ? wm->osk_eye_pct : 0;
    }
}

static void osk_inject(struct lm_wm *wm, uint32_t code, bool pressed)
{
    if (!wm->srv->input || !code)
        return;
    struct lm_input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = LM_INPUT_KEY;
    ev.u.key.code = code;
    ev.u.key.pressed = pressed;
    lm_input_inject(wm->srv->input, &ev);
}

static const enum lm_osk_kind osk_mod_kinds[5] = { LM_OSK_SHIFT, LM_OSK_CTRL, LM_OSK_ALT, LM_OSK_ALTGR, LM_OSK_SUPER };

/* The held key comes up (and the modifiers that were pressed with it): the pointer let go, or the keyboard closes. */
void osk_release(struct lm_wm *wm)
{
    if (wm->osk_down < 0)
        return;
    wm->osk_down = -1;
    osk_inject(wm, wm->osk_down_code, false);
    for (int i = 4; i >= 0; i--)
        if (wm->osk_down_mods & lm_osk_kind_mod(osk_mod_kinds[i]))
            osk_inject(wm, lm_osk_kind_code(osk_mod_kinds[i]), false);
    wm->osk_down_code = wm->osk_down_mods = 0;
    osk_damage(wm);
}

void osk_set(struct lm_wm *wm, bool open)
{
    if (open == wm->osk_open)
        return;
    if (open) {
        wm->osk_open = true;
        wm->osk_latched = 0;
        wm->osk_hover = wm->osk_down = -1;
        wm->osk_eye_key = -1;
        wm->osk_eye_pct = 0;
    } else {
        osk_release(wm);
        osk_damage(wm);                                         /* (while the geometry is still known) */
        wm->osk_open = false;
        wm->osk_latched = 0;
        wm->hover_osk = false;
        wm->osk_hover = -1;
        wm->osk_drag = 0;
    }
    osk_damage(wm);
    if (lm_lock_active(wm->srv->lock))
        damage_all(wm);                                         /* (the lock screen: no windows to move, the button changes) */
    else
        lm_wm_osk_layout_changed(wm);                           /* the windows make room for it / come back */
    if (!lm_lock_active(wm->srv->lock) && wm->osk_keep != open) {      /* (the lock screen's keyboard is not the session's) */
        wm->osk_keep = open;
        gadgets_save(wm);
    }
}

/* Typing by looking: while the gaze bubble is on, a key that is looked at fills a bar and is typed when it is full (config.osk_gaze_ms). Once typed it is
 * not typed again before the eyes have left it. The gaze trembles: a key is held on to within a third of its size around it, and for a moment outside
 * that. Not on the lock screen. */
void osk_gaze(struct lm_wm *wm, bool looking, double x, double y)
{
    struct lm_osk_geo g;
    int ix = (int)lround(x), iy = (int)lround(y), now_on = -1, was = wm->osk_eye_key;
    bool usable = looking && !lm_lock_active(wm->srv->lock) && osk_geo(wm, &g);
    uint64_t now = lm_now_ms();
    if (usable && was >= 0 && was < g.n) {
        struct lm_rect r = g.key[was].rect;
        struct lm_rect held = lm_rect_make(r.x - r.w / 3, r.y - r.h / 3, r.w + 2 * (r.w / 3), r.h + 2 * (r.h / 3));
        if (lm_rect_contains(&held, ix, iy))
            now_on = was;
    }
    for (int i = 0; usable && now_on < 0 && i < g.n; i++)
        if (lm_rect_contains(&g.key[i].rect, ix, iy))
            now_on = i;
    if (usable && was >= 0 && now_on != was && now - wm->osk_eye_seen < 150)
        return;                                                 /* (a flicker of the gaze) */
    int pct = 0;
    if (now_on >= 0) {
        wm->osk_eye_seen = now;
        if (now_on != was)
            wm->osk_eye_since = now;
        pct = now_on == was && wm->osk_eye_pct == 100 ? 100 : (int)LM_MIN((now - wm->osk_eye_since) * 100 / (uint64_t)LM_MAX(wm->srv->config.osk_gaze_ms, 1), 100);
    }
    bool type = pct == 100 && (now_on != was || wm->osk_eye_pct < 100);
    if (now_on == was && pct == wm->osk_eye_pct)
        return;
    wm->osk_eye_key = now_on;
    wm->osk_eye_pct = pct;
    osk_damage(wm);
    if (type) {
        osk_press(wm, now_on);
        osk_release(wm);                                        /* (a tap: nothing repeats) */
    }
}

/* A press on key `i`: modifiers latch for the next key, Hide closes, anything else is typed (pressed now, released with the pointer). */
void osk_press(struct lm_wm *wm, int i)
{
    struct lm_osk_geo g;
    if (!osk_geo(wm, &g) || i < 0 || i >= g.n)
        return;
    const struct lm_osk_key *k = &g.key[i];
    uint32_t mod = lm_osk_kind_mod(k->kind);
    if (k->kind == LM_OSK_HIDE) {
        osk_set(wm, false);
    } else if (mod) {
        wm->osk_latched ^= mod;
        osk_damage(wm);
    } else {
        osk_release(wm);
        wm->osk_down = i;
        wm->osk_down_code = k->code;
        wm->osk_down_mods = wm->osk_latched;
        wm->osk_latched = 0;
        for (int m = 0; m < 5; m++)
            if (wm->osk_down_mods & lm_osk_kind_mod(osk_mod_kinds[m]))
                osk_inject(wm, lm_osk_kind_code(osk_mod_kinds[m]), true);
        osk_inject(wm, k->code, true);
        osk_damage(wm);
    }
}

bool osk_pick(const struct lm_wm *wm, int ix, int iy, struct lm_pick *out)
{
    struct lm_osk_geo g;
    if (lm_lock_active(wm->srv->lock) || !osk_geo(wm, &g) || !lm_rect_contains(&g.card, ix, iy))
        return false;
    out->kind = LM_PICK_OSK;
    out->rect = g.card;
    int m = lm_osk_margin();
    uint32_t edges = 0;                                         /* the right and the bottom margin resize (both: the corner) */
    if (ix >= g.card.x + g.card.w - m)
        edges |= LM_EDGE_RIGHT;
    if (iy >= g.card.y + g.card.h - m)
        edges |= LM_EDGE_BOTTOM;
    if (edges) {
        out->kind = LM_PICK_OSK_GRIP;
        out->edges = edges;
        return true;
    }
    for (int i = 0; i < g.n; i++)
        if (lm_rect_contains(&g.key[i].rect, ix, iy)) {
            out->kind = LM_PICK_OSK_KEY;
            out->index = i;
        }
    return true;
}

/* Dragging the keyboard: its margin moves it, its right / bottom margin resizes it (the top left corner stays where it is). The place is
 * pinned at the first press, so from then on it stays where the user put it. */
void osk_drag_begin(struct lm_wm *wm, int kind, uint32_t edges)
{
    struct lm_osk_geo g;
    if (!osk_geo(wm, &g) || !wm->srv->seat)
        return;
    osk_release(wm);
    wm->osk_start.x = g.card.x;
    wm->osk_start.y = g.card.y;
    wm->osk_start.w = g.card.w;
    wm->osk_start.kh = g.kh;
    wm->osk_pl = wm->osk_start;
    wm->osk_drag = kind;
    wm->osk_drag_edges = edges;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    wm->osk_press_x = (int)px;
    wm->osk_press_y = (int)py;
}

void osk_drag_motion(struct lm_wm *wm)
{
    if (!wm->osk_drag || !wm->srv->seat || !wm->osk_open)
        return;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    int dx = (int)px - wm->osk_press_x, dy = (int)py - wm->osk_press_y;
    struct lm_osk_place p = wm->osk_start;
    if (wm->osk_drag == 1) {
        p.x += dx;
        p.y += dy;
    } else {
        if (wm->osk_drag_edges & LM_EDGE_RIGHT)
            p.w += dx;
        if (wm->osk_drag_edges & LM_EDGE_BOTTOM)
            p.kh = lm_osk_kh_for_h(lm_osk_card_h(wm->osk_start.kh) + dy);
    }
    osk_damage(wm);                                             /* the old place ... */
    wm->osk_pl = p;
    struct lm_osk_geo g;
    if (osk_geo(wm, &g)) {                                      /* ... the new one, kept inside the output and within the size limits */
        wm->osk_pl.x = g.card.x;
        wm->osk_pl.y = g.card.y;
        wm->osk_pl.w = g.card.w;
        wm->osk_pl.kh = g.kh;
    }
    osk_damage(wm);
}

void lm_wm_osk_reset(struct lm_wm *wm)
{
    osk_damage(wm);
    memset(&wm->osk_pl, 0, sizeof(wm->osk_pl));
    wm->osk_drag = 0;
    osk_damage(wm);
    gadgets_save(wm);
    lm_wm_osk_layout_changed(wm);
}

void lm_wm_osk_set(struct lm_wm *wm, bool open) { osk_set(wm, open); }

/* ---- the keyboard on the lock screen ------------------------------------------------------------------------------------------ */

/* The round button in the corner of the lock screen: the number pad for a PIN, the whole keyboard for a password. */
void lm_wm_lock_osk_toggle(struct lm_wm *wm)
{
    if (!lm_lock_active(wm->srv->lock))
        return;
    if (wm->osk_open) {
        osk_set(wm, false);
        wm->osk_pin = false;
    } else {
        wm->osk_pin = !strcmp(lm_lock_kind(wm->srv->lock), "pin");
        osk_set(wm, true);
    }
    damage_all(wm);
}

/* The lock screen has no windows to pick from, so its pointer (and touch) input comes here from the seat: `what` 0 = moved, 1 = pressed, 2 = let go. It
 * lights the keyboard button / key under the pointer, a press on the button shows / hides the keyboard, a press on a key types it. */
void lm_wm_lock_pointer(struct lm_wm *wm, double x, double y, int what)
{
    struct lm_output *o = lm_output_primary(wm->srv);
    if (!lm_lock_active(wm->srv->lock) || !o)
        return;
    struct lm_rect orect = lm_output_rect(o), kb = lm_lock_kbd_button(&orect);
    int ix = (int)floor(x), iy = (int)floor(y);
    bool shielded = wm->srv->saver && lm_saver_shields(wm->srv->saver);               /* the screensaver covers the lock card: no button there */
    bool over_btn = !shielded && lm_rect_contains(&kb, ix, iy);
    int hk = -1;
    struct lm_osk_geo g;
    struct lm_lock_info li;
    lm_lock_info(wm->srv->lock, o, &li);
    struct lm_rect again = lm_lock_retry_button(&orect, wm->osk_open && osk_geo(wm, &g) ? g.card.y : 0);
    bool over_again = !shielded && li.retry && lm_rect_contains(&again, ix, iy);
    if (over_again != wm->lock_retry_hover) {
        wm->lock_retry_hover = over_again;
        damage_all(wm);
    }
    if (!shielded && osk_geo(wm, &g))
        for (int i = 0; i < g.n; i++)
            if (lm_rect_contains(&g.key[i].rect, ix, iy))
                hk = i;
    if (over_btn != wm->lock_kbd_hover) {
        wm->lock_kbd_hover = over_btn;
        damage_all(wm);
    }
    if (hk != wm->osk_hover) {
        wm->osk_hover = hk;
        osk_damage(wm);
    }
    if (what == 1) {
        if (over_again)
            lm_lock_face_retry(wm->srv->lock);
        else if (over_btn)
            lm_wm_lock_osk_toggle(wm);
        else if (hk >= 0)
            osk_press(wm, hk);
    } else if (what == 2) {
        osk_release(wm);
    }
}
bool lm_wm_osk_is_open(const struct lm_wm *wm) { return wm->osk_open; }

void lm_wm_tray_changed(struct lm_wm *wm)
{
    damage_panels(wm);
}

size_t lm_wm_tray_describe(struct lm_wm *wm, char *buf, size_t size)
{
    struct lm_output *o = lm_output_primary(wm->srv);
    struct lm_panel_info pi;
    size_t n = 0;
    if (!o || size == 0) {
        if (size)
            buf[0] = 0;
        return 0;
    }
    panel_info(wm, o, &pi);
    n += (size_t)snprintf(buf + n, size - n, "tray n=%d\n", pi.ntray);
    for (int i = 0; i < pi.ntray && n < size; i++) {
        char ic[24] = "-";
        if (pi.tray[i].icon)
            snprintf(ic, sizeof(ic), "%dx%d", pi.tray[i].icon->width, pi.tray[i].icon->height);
        n += (size_t)snprintf(buf + n, size - n, "item %d x=%d y=%d w=%d h=%d icon=%s text=%s\n", pi.tray[i].id, pi.tray[i].rect.x,
                              pi.tray[i].rect.y, pi.tray[i].rect.w, pi.tray[i].rect.h, ic, pi.tray[i].text);
        if ((pi.tray[i].color >> 24) && n < size)
            n += (size_t)snprintf(buf + n, size - n, "color %d #%06x\n", pi.tray[i].id, pi.tray[i].color & 0xffffffu);
    }
    return n < size ? n : size - 1;
}

size_t lm_wm_clock_describe(struct lm_wm *wm, char *buf, size_t size)
{
    struct lm_output *o = lm_output_primary(wm->srv);
    if (!o || size == 0) {
        if (size)
            buf[0] = 0;
        return 0;
    }
    struct lm_panel_info pi;
    panel_info(wm, o, &pi);
    struct lm_window *cw = calendar_window(wm);
    size_t n = (size_t)snprintf(buf, size, "clock x=%d y=%d w=%d h=%d tasks=%d calendar=%d text=%s\n", pi.clock.x, pi.clock.y, pi.clock.w, pi.clock.h,
                                pi.ntasks, !cw ? 0 : win_visible(wm, cw) ? 2 : 1, pi.clock_text);
    return n < size ? n : size - 1;
}

size_t lm_wm_osk_describe(struct lm_wm *wm, char *buf, size_t size)
{
    struct lm_osk_geo g;
    bool open = osk_geo(wm, &g);
    size_t n = (size_t)snprintf(buf, size, "osk open=%d latched=%u n=%d down=%d\n", open, wm->osk_latched, open ? g.n : 0, wm->osk_down);
    if (!open)
        return n;
    static struct lm_osk_info oi;
    osk_info(wm, &g, &oi);
    n += (size_t)snprintf(buf + n, size - n, "card x=%d y=%d w=%d h=%d\n", g.card.x, g.card.y, g.card.w, g.card.h);
    for (int i = 0; i < g.n && n < size; i++)
        n += (size_t)snprintf(buf + n, size - n, "key %d code=%u kind=%d x=%d y=%d w=%d h=%d on=%d held=%d label=%s\n", i, g.key[i].code,
                              (int)g.key[i].kind, g.key[i].rect.x, g.key[i].rect.y, g.key[i].rect.w, g.key[i].rect.h,
                              (oi.key[i].state & LM_OSK_KEY_ON) != 0, (oi.key[i].state & LM_OSK_KEY_DOWN) != 0, oi.key[i].label);
    return n;
}
