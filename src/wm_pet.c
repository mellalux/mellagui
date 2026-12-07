/* Part of the window manager (see wm_priv.h): Tom, the cat on the desktop.
 *
 * `mellagui-tom` is a program of its own, started while the setting `tom` is on. Its window (app id "mellagui.tom") stands on the bottom edge of the
 * first output, or above it where the program says (on the dock, or in the air on the way there). It has no frame, is on every workspace,
 * never focused and left out of every list (win_is_aux) and out of the ordinary pointer picking. Its input region is the shape of the cat: a left press
 * there picks him up (pet_press, a pointer grab of its own), everything else goes to what is behind. Where it is is the program's to say (mellagui_menu_v1 `place`: x from the floor's left end, y = how high above the
 * floor); the floor's width is the read-only setting `tom-span`, the dock that is out the read-only setting `tom-dock`.
 *
 * He is painted over the windows, the panel and the dock (pet_scene); menus, notifications, dialogs and the lock screen go over him, and he is
 * not shown over a full screen window or the overview. He can also stand on the windows: the program is told the stretches of window tops that
 * nothing covers (`ledges`) and says what he is on (`perch`); on a window he is placed from its frame's corner, so he rides along when it moves.
 */
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launchers.h"
#include "menu.h"
#include "seat.h"
#include "surface.h"
#include "lock.h"
#include "protocol.h"
#include "wm_priv.h"

bool win_is_pet(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.tom");
}

/* The floor: its left end, its width and the y a window stands on. false without an output. */
static bool floor_of(const struct lm_wm *wm, int32_t *x, int32_t *width, int32_t *y)
{
    struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
    if (!o)
        return false;
    *x = o->x;
    *width = o->width;
    *y = o->y + o->height;
    return true;
}

int lm_wm_tom_span(const struct lm_wm *wm)
{
    int32_t x, width, y;
    return wm && floor_of(wm, &x, &width, &y) ? width : 0;
}

/* "X0,X1,TOP": the ends of the row of icons of the dock that is out (along the floor) and how high their tops are above it; "0,0,0" without one. */
void lm_wm_tom_dock(const struct lm_wm *wm, char *out, size_t n)
{
    struct lm_output *o = wm ? dock_output(wm) : NULL;
    int x0 = 0, x1 = 0, top = 0;
    if (o && (!lm_dock.autohide || wm->dock_shown)) {
        struct dock_geo g;
        dock_geometry(o, &g);
        x0 = g.strip.x - o->x;
        x1 = x0 + g.strip.w;
        top = o->y + o->height - (g.icon_bottom - g.size);
    }
    snprintf(out, n, "%d,%d,%d", x0, x1, top);
}

#define PET_LEDGES 24
#define PET_HEADROOM 100                /* a window top needs this much below the panel for him to stand there */
#define PET_STAND 130                   /* a window above covers a stretch when it reaches into this much over it */
#define PET_NARROW 100                  /* a stretch narrower than this is no place for a cat */

static struct lm_window *pet_window(const struct lm_wm *wm)
{
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link)
        if (w->mapped && win_is_pet(w))
            return w;
    return NULL;
}

static bool shown_here(const struct lm_wm *wm, const struct lm_window *w)
{
    return w->mapped && !w->minimized && w->workspace == wm->workspace;
}

static struct lm_window *perch_window(const struct lm_wm *wm, int id)
{
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link)
        if (id > 0 && WIN(w)->id == id && shown_here(wm, w) && !win_is_aux(w))
            return w;
    return NULL;
}

#define PET_BESIDE 40                   /* a window's side can be climbed when there is this much screen beside it and no window above covers that strip */

static int free_sides(const struct lm_wm *wm, const struct lm_output *o, const struct lm_window *w, const struct lm_rect *r)
{
    int sides = (r->x - o->x >= PET_BESIDE ? 1 : 0) | (o->x + o->width - (r->x + r->w) >= PET_BESIDE ? 2 : 0);
    struct lm_window *c;
    bool above = false;
    lm_list_for_each(c, &((struct lm_wm *)wm)->windows, link) {
        if (c == w) {
            above = true;
            continue;
        }
        if (!above || !shown_here(wm, c) || win_is_pet(c) || win_is_gadget(c) || win_is_desktop(c))
            continue;
        struct lm_rect q = frame_outer(c);
        struct lm_rect left = lm_rect_make(r->x - PET_BESIDE, r->y, PET_BESIDE + 6, r->h), right = lm_rect_make(r->x + r->w - 6, r->y, PET_BESIDE + 6, r->h);
        if (lm_rect_overlaps(&q, &left))
            sides &= ~1;
        if (lm_rect_overlaps(&q, &right))
            sides &= ~2;
    }
    return sides;
}

/* "id,wx,x0,x1,top,wr,bottom,sides;..." (menu.h `ledges`): for every ordinary window with room above it the stretches of its top that no window above covers. */
static void ledges_text(const struct lm_wm *wm, char *out, size_t n)
{
    out[0] = 0;
    struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
    if (!o || fullscreen_covers(wm, o))
        return;
    int count = 0;
    size_t len = 0;
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link) {
        if (!shown_here(wm, w) || win_is_aux(w) || (w->states & (LM_WINDOW_MAXIMIZED | LM_WINDOW_FULLSCREEN)))
            continue;
        struct lm_rect r = frame_outer(w);
        int top = r.y;
        if (top < o->y + LM_PANEL_HEIGHT + PET_HEADROOM || top > o->y + o->height - 40)
            continue;
        struct { int a, b; } seg[8] = { { LM_MAX(r.x, o->x), LM_MIN(r.x + r.w, o->x + o->width) } };
        int ns = 1;
        bool above = false;
        struct lm_window *c;
        lm_list_for_each(c, &((struct lm_wm *)wm)->windows, link) {
            if (c == w) {
                above = true;
                continue;
            }
            if (!above || !shown_here(wm, c) || win_is_pet(c) || win_is_gadget(c) || win_is_desktop(c))
                continue;
            struct lm_rect q = frame_outer(c);
            if (q.y >= top + 6 || q.y + q.h <= top - PET_STAND)
                continue;
            for (int i = 0, was = ns; i < was; i++) {               /* cut [q.x, q.x + q.w) out of every stretch */
                int a = seg[i].a, b = seg[i].b;
                if (q.x >= b || q.x + q.w <= a)
                    continue;
                seg[i].b = LM_MAX(q.x, a);                          /* what is left of it ... */
                if (q.x + q.w < b && ns < 8) {                      /* ... and what is right of it */
                    seg[ns].a = q.x + q.w;
                    seg[ns].b = b;
                    ns++;
                }
            }
        }
        int sides = free_sides(wm, o, w, &r);
        for (int i = 0; i < ns && count < PET_LEDGES; i++) {
            if (seg[i].b - seg[i].a < PET_NARROW)
                continue;
            int k = snprintf(out + len, n - len, "%d,%d,%d,%d,%d,%d,%d,%d;", WIN(w)->id, r.x - o->x, seg[i].a - o->x, seg[i].b - o->x, o->y + o->height - top,
                             r.x + r.w - o->x, o->y + o->height - (r.y + r.h), sides);
            if (k < 0 || (size_t)k >= n - len) {
                out[len] = 0;
                return;
            }
            len += (size_t)k;
            count++;
        }
    }
    struct lm_window *on = perch_window(wm, wm->pet_on);            /* no footing left on his window (too high, covered, maximized): still say */
    if (on) {                                                       /* where it is, with an empty stretch, so that he falls from there */
        char key[16];
        snprintf(key, sizeof(key), "%d,", wm->pet_on);
        size_t kl = strlen(key);
        for (const char *e = out; *e; e = strchr(e, ';') + 1)
            if (!strncmp(e, key, kl))
                return;
        struct lm_rect r = frame_outer(on);
        int k = snprintf(out + len, n - len, "%d,%d,0,0,%d,%d,%d,0;", wm->pet_on, r.x - o->x, o->y + o->height - r.y, r.x + r.w - o->x, o->y + o->height - (r.y + r.h));
        if (k < 0 || (size_t)k >= n - len)
            out[len] = 0;
    }
}

/* A window that wobbles is painted as a springy mesh that trails behind its place: how far the mesh's top edge is from there at screen column `x`. */
static void wobble_offset(const struct lm_wm *wm, const struct lm_window *on, int32_t x, int32_t *dx, int32_t *dy)
{
    const struct wm_wobble *wb = &wm->wb;
    *dx = *dy = 0;
    if (!wb->active || wb->win != on || wb->ghost.w <= 0)
        return;
    float left = (float)(on->x + wb->off_x), u = ((float)x - left) / (float)wb->ghost.w * (float)WB_COLS;
    u = u < 0.0f ? 0.0f : u > (float)WB_COLS ? (float)WB_COLS : u;
    int i = LM_MIN((int)u, WB_COLS - 1);
    float f = u - (float)i, top = (float)(on->y + wb->off_y), cell = (float)wb->ghost.w / (float)WB_COLS;
    float x0 = wb->x[i] - (left + cell * (float)i), x1 = wb->x[i + 1] - (left + cell * (float)(i + 1));
    float y0 = wb->y[i] - top, y1 = wb->y[i + 1] - top;
    *dx = (int32_t)lroundf(x0 + (x1 - x0) * f);
    *dy = (int32_t)lroundf(y0 + (y1 - y0) * f);
}

/* Puts the window where it belongs: from the floor's left end and above the floor, or from the corner of the window he stands on. */
static void pet_put(struct lm_wm *wm, struct lm_window *w)
{
    int32_t fx, fw, fy;
    if (wm->pet_held || !floor_of(wm, &fx, &fw, &fy))
        return;
    int32_t x, y;
    struct lm_window *on = perch_window(wm, wm->pet_on);
    if (on) {
        struct lm_rect r = frame_outer(on);
        x = r.x + wm->pet_x;
        y = r.y - w->height - wm->pet_y;
        int32_t dx, dy;
        wobble_offset(wm, on, x + w->width / 2, &dx, &dy);
        x += dx;
        y += dy;
    } else if (wm->pet_on > 0) {
        return;                                                     /* (his window has gone: he stays where he was until the program says) */
    } else {
        x = fx + LM_CLAMP(wm->pet_x, -w->width / 2, LM_MAX(fw - w->width / 2, 0));      /* (his middle stays on the screen) */
        y = fy - w->height - LM_MAX(wm->pet_y, 0);
    }
    if (x == w->x && y == w->y)
        return;
    struct lm_rect before = frame_outer(w);
    w->x = x;
    w->y = y;
    if (w->mapped) {
        damage_rect(wm, &before);
        damage_frame(wm, w);
        update_outputs(wm, w);
    }
}

void pet_follow(struct lm_wm *wm)
{
    struct lm_window *w = wm->pet_pid > 0 && !wm->pet_held ? pet_window(wm) : NULL;
    if (!w)
        return;
    pet_put(wm, w);
}

/* Is he to be seen now? (Not over a full screen video, nor the overview, nor a locked screen.) */
static bool pet_shown(const struct lm_wm *wm, const struct lm_window *w)
{
    struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
    return w && win_visible(wm, w) && !wm->ov.open && !(o && fullscreen_covers(wm, o)) && !lm_lock_active(wm->srv->lock);
}

bool lm_wm_tom_hidden(const struct lm_wm *wm)
{
    return wm && wm->pet_hidden;
}

unsigned lm_wm_tom_notes(const struct lm_wm *wm)
{
    return wm ? wm->pet_notes : 0;
}

/* ---- picked up by the scruff -------------------------------------------------------------------------------------------- */

/* Tells the program where its window is: held (the user carries it) or just let go. */
static void pet_tell(struct lm_wm *wm, struct lm_window *w, bool held)
{
    int32_t fx, fw, fy;
    if (floor_of(wm, &fx, &fw, &fy))
        lm_menu_held(wm->srv, w->surface->resource->client, held, w->x - fx, fy - (w->y + w->height));
}

static void pet_carry(struct lm_wm *wm, struct lm_window *w, double px, double py)
{
    int32_t x = (int32_t)px - LM_PET_SCRUFF_X, y = (int32_t)py - LM_PET_SCRUFF_Y;
    if (x != w->x || y != w->y) {
        damage_frame(wm, w);
        w->x = x;
        w->y = y;
        update_outputs(wm, w);
        damage_frame(wm, w);
    }
    pet_tell(wm, w, true);
}

/* The hold is over (the button was let go, or the grab was taken away): he is where he is, and falls from there. */
static void pet_let_go(struct lm_wm *wm)
{
    if (!wm->pet_held)
        return;
    wm->pet_held = false;
    lm_seat_set_cursor_override(wm->srv->seat, LM_CURSOR_NONE);
    struct lm_window *w = pet_window(wm);
    int32_t fx, fw, fy;
    if (!w || !floor_of(wm, &fx, &fw, &fy))
        return;
    wm->pet_on = wm->pet_on_next = 0;
    wm->pet_x = w->x - fx;
    wm->pet_y = fy - (w->y + w->height);
    pet_tell(wm, w, false);
}

void pet_release(struct lm_wm *wm)
{
    if (!wm->pet_held)
        return;
    lm_seat_pointer_ungrab(wm->srv->seat, &wm->pet_grab);
    pet_let_go(wm);
}

static void pet_grab_motion(struct lm_pointer_grab *g, uint32_t time_ms, double x, double y)
{
    (void)time_ms;
    struct lm_wm *wm = g->data;
    struct lm_window *w = pet_window(wm);
    if (w)
        pet_carry(wm, w, x, y);
}

static void pet_grab_button(struct lm_pointer_grab *g, uint32_t time_ms, uint32_t button, bool pressed)
{
    (void)time_ms;
    if (!pressed && button == BTN_LEFT)
        pet_release(g->data);
}

static void pet_grab_cancel(struct lm_pointer_grab *g)
{
    pet_let_go(g->data);
}

static const struct lm_pointer_grab_ops pet_grab_ops = {
    .motion = pet_grab_motion,
    .button = pet_grab_button,
    .cancel = pet_grab_cancel,
};

#define PET_STROKE_REACH 16             /* a hand that strokes him need not be exactly on his fur */

/* Is the pointer on the cat himself (or within `reach` of him), with nothing painted over him there? */
static bool pet_under(struct lm_wm *wm, struct lm_window *w, const struct lm_pick *pick, int reach)
{
    if (!pet_shown(wm, w) || wm->launcher_open)
        return false;
    switch (pick->kind) {               /* what he is painted over; menus, dialogs and the keyboard are over him */
    case LM_PICK_ABOUT_BUTTON: case LM_PICK_ABOUT_CARD: case LM_PICK_ABOUT_BACKDROP:
    case LM_PICK_POWER_BUTTON: case LM_PICK_POWER_CARD: case LM_PICK_POWER_BACKDROP:
    case LM_PICK_MENU_ITEM: case LM_PICK_MENU: case LM_PICK_MENU_BACKDROP:
    case LM_PICK_OSK_KEY: case LM_PICK_OSK: case LM_PICK_OSK_GRIP:
    case LM_PICK_SHOT_CARD: case LM_PICK_NOTIFY:
        return false;
    default:
        break;
    }
    struct lm_popup *p;
    lm_list_for_each(p, &wm->popups, link)
        if (popup_visible(wm, p, 0))
            return false;               /* (a menu is open: the click is there to close it) */
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    int32_t ox, oy;
    win_origin(w, &ox, &oy);
    for (int dy = -reach; dy <= reach; dy += LM_MAX(reach, 1))
        for (int dx = -reach; dx <= reach; dx += LM_MAX(reach, 1))
            if (lm_surface_accepts_input(w->surface, px - ox + dx, py - oy + dy))
                return true;
    return false;
}

static void pet_pointer_send(struct lm_wm *wm, struct lm_window *w, uint32_t now)
{
    wm->pet_ptr_dirty = false;
    wm->pet_ptr_ms = now;
    lm_menu_pointer(wm->srv, w->surface->resource->client, wm->pet_ptr_x, wm->pet_ptr_y, wm->pet_ptr_over);
}

void pet_pointer(struct lm_wm *wm, const struct lm_pick *pick)
{
    struct lm_window *w = wm->pet_pid > 0 && wm->srv->seat ? pet_window(wm) : NULL;
    int32_t fx, fw, fy;
    if (!w || wm->pet_held || !pet_shown(wm, w) || !floor_of(wm, &fx, &fw, &fy))
        return;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    bool over = pet_under(wm, w, pick, PET_STROKE_REACH), changed = over != wm->pet_ptr_over;
    wm->pet_ptr_x = (int32_t)px - fx;
    wm->pet_ptr_y = fy - (int32_t)py;
    wm->pet_ptr_over = over;
    wm->pet_ptr_dirty = true;
    uint32_t now = lm_now_msec32();
    if (changed || now - wm->pet_ptr_ms >= 30)
        pet_pointer_send(wm, w, now);                               /* (what is held back goes out with the next tick) */
}

bool pet_press(struct lm_wm *wm, const struct lm_pick *pick)
{
    struct lm_window *w = wm->pet_pid > 0 && wm->srv->seat ? pet_window(wm) : NULL;
    if (!w || wm->pet_held || wm->grab_kind != GRAB_NONE || !pet_under(wm, w, pick, 0))          /* (to be picked up he must be hit) */
        return false;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    wm->pet_grab.ops = &pet_grab_ops;
    wm->pet_grab.data = wm;
    if (lm_seat_pointer_grab(wm->srv->seat, &wm->pet_grab) < 0)
        return false;
    wm->pet_held = true;
    lm_seat_set_cursor_override(wm->srv->seat, LM_CURSOR_MOVE);
    pet_carry(wm, w, px, py);
    return true;
}

bool pet_scene(struct lm_wm *wm, const struct lm_rect *clip, lm_scene_fn fn, void *data)
{
    struct lm_window *w = pet_window(wm);
    if (!pet_shown(wm, w))
        return true;
    int32_t ox, oy;
    win_origin(w, &ox, &oy);
    struct lm_rect r = frame_outer(w);
    if (clip && !lm_rect_overlaps(&r, clip))
        return true;
    struct lm_scene_item it;
    memset(&it, 0, sizeof(it));
    it.kind = LM_SCENE_SURFACE;
    it.u.surface.root = w->surface;
    it.u.surface.x = ox;
    it.u.surface.y = oy;
    return fn(&it, data);
}

/* While he is there: tell the program when the window tops changed (soon again while they do: a window being dragged), and keep him on his perch. */
static void pet_tick(void *data)
{
    struct lm_wm *wm = data;
    struct lm_window *w = pet_window(wm);
    uint32_t next = 120;
    bool hidden = w && !pet_shown(wm, w);                       /* nobody sees him: the program need not draw */
    if (hidden != wm->pet_hidden) {
        wm->pet_hidden = hidden;
        lm_settings_changed(wm->srv->settings);
    }
    if (w) {
        char now[sizeof(wm->pet_ledges)];
        ledges_text(wm, now, sizeof(now));
        if (strcmp(now, wm->pet_ledges)) {
            memcpy(wm->pet_ledges, now, sizeof(wm->pet_ledges));
            lm_menu_ledges(wm->srv, w->surface->resource->client, now);
            next = 33;
        }
        pet_follow(wm);
        if (wm->pet_ptr_dirty && !wm->pet_held)
            pet_pointer_send(wm, w, lm_now_msec32());
    }
    if (wm->pet_timer)
        lm_timer_arm_ms(wm->pet_timer, next, 0);
}

/* The outputs or the dock changed (also: a hidden dock came out or went): the window is put again and the program learns what is there now. */
void pet_fit(struct lm_wm *wm)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link)
        if (win_is_pet(w))
            pet_put(wm, w);
    int span = lm_wm_tom_span(wm);
    char dock[sizeof(wm->pet_dock)];
    lm_wm_tom_dock(wm, dock, sizeof(dock));
    if (span != wm->pet_span || strcmp(dock, wm->pet_dock)) {
        wm->pet_span = span;
        memcpy(wm->pet_dock, dock, sizeof(wm->pet_dock));
        if (wm->srv->config.tom)                                /* (nobody else asks) */
            lm_settings_changed(wm->srv->settings);
    }
}

void lm_wm_perch_surface(struct lm_wm *wm, struct lm_surface *surface, int32_t on)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link)
        if (w->surface == surface && win_is_pet(w))
            wm->pet_on_next = LM_MAX(on, 0);
}

bool pet_place(struct lm_wm *wm, struct lm_surface *surface, int32_t x, int32_t y)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (w->surface != surface || !win_is_pet(w))
            continue;
        if (wm->pet_held)
            return true;                                            /* (the user carries him: the compositor says where) */
        wm->pet_on = wm->pet_on_next;
        wm->pet_x = LM_CLAMP(x, -100000, 100000);
        wm->pet_y = LM_CLAMP(y, -4000, 4000);                      /* (climbing a tall window's side he is far below its top) */
        if (w->mapped) {
            pet_put(wm, w);
        }
        return true;
    }
    return false;
}

void pet_map(struct lm_wm *wm, struct lm_window *w)
{
    WIN(w)->placed = true;
    w->mapped = true;
    w->workspace = wm->workspace;
    w->minimized = false;
    wm->pet_ledges[0] = 0;                                      /* (told again: the program may have missed them) */
    pet_put(wm, w);
    struct lm_window *c, *under = NULL;                         /* (in the window list; what he is painted over is pet_scene's business) */
    lm_list_for_each(c, &wm->windows, link) {
        if (c == w)
            continue;
        if (!win_is_desktop(c) && !win_is_gadget(c))
            break;
        under = c;
    }
    lm_list_remove(&w->link);
    lm_list_insert(under ? &under->link : &wm->windows, &w->link);
    update_outputs(wm, w);
    damage_frame(wm, w);
    refresh_pointer(wm);
}

/* ---- the program --------------------------------------------------------------------------------------------------------------- */

static bool pet_alive(const struct lm_wm *wm)
{
    return wm->pet_pid > 0 && kill(wm->pet_pid, 0) == 0;        /* (server.c reaps the children) */
}

void pet_stop(struct lm_wm *wm)
{
    pet_release(wm);
    if (wm->pet_timer) {
        lm_timer_destroy(wm->pet_timer);
        wm->pet_timer = NULL;
    }
    if (pet_alive(wm))
        kill(-wm->pet_pid, SIGTERM);                            /* the whole process group: the shell and the program */
    wm->pet_pid = 0;
    wm->pet_hidden = false;
}

/* Starts or ends the program, as the setting `tom` says (main.c once the compositor listens; the setting after that). */
void lm_wm_tom_sync(struct lm_wm *wm)
{
    if (!wm)
        return;
    wm->pet_span = lm_wm_tom_span(wm);
    lm_wm_tom_dock(wm, wm->pet_dock, sizeof(wm->pet_dock));
    if (!wm->srv->config.tom || wm->srv->config.kiosk) {
        pet_stop(wm);
        return;
    }
    if (pet_alive(wm) || getenv("MELLAGUI_NO_GADGET_PROCS"))         /* (the fuzzer: no program may connect to it) */
        return;
    char cmd[PATH_MAX + 64];
    lm_launch_expand("mellagui-tom", cmd, sizeof(cmd));
    wm->pet_on = wm->pet_on_next = 0;                           /* a new program starts on the floor (its `place` comes before its window is mapped) */
    wm->pet_x = wm->pet_y = 0;
    wm->pet_pid = lm_server_spawn(wm->srv, cmd);
    if (wm->pet_pid < 0)
        wm->pet_pid = 0;
    else if (!wm->pet_timer && (wm->pet_timer = lm_loop_add_timer(wm->srv->loop, pet_tick, wm)))
        lm_timer_arm_ms(wm->pet_timer, 120, 0);
}
