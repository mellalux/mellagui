/* Part of the window manager (see wm_priv.h): Tom, the cat on the desktop.
 *
 * `mellagui-tom` is a program of its own, started while the setting `tom` is on. Its window (app id "mellagui.tom") stands on the bottom edge of the
 * first output, or above it where the program says (on the dock, or in the air on the way there). It has no frame, lies above the desktop's icons and the gadget cards
 * and under every ordinary window, is on every workspace, never focused and left out of every list (win_is_aux); it takes no pointer input of its
 * own (an empty input region). Where it is is the program's to say (mellagui_menu_v1 `place`: x from the floor's left end, y = how high above the
 * floor); the floor's width is the read-only setting `tom-span`, the dock that is out the read-only setting `tom-dock`.
 */
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "launchers.h"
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

/* Puts the window where it belongs: `pet_x` from the floor's left end and `pet_y` above it, never past either end. */
static void pet_put(struct lm_wm *wm, struct lm_window *w)
{
    int32_t fx, fw, fy;
    if (!floor_of(wm, &fx, &fw, &fy))
        return;
    int32_t x = fx + LM_CLAMP(wm->pet_x, 0, LM_MAX(fw - w->width, 0)), y = fy - w->height - wm->pet_y;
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

bool pet_place(struct lm_wm *wm, struct lm_surface *surface, int32_t x, int32_t y)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (w->surface != surface || !win_is_pet(w))
            continue;
        wm->pet_x = LM_CLAMP(x, 0, 100000);
        wm->pet_y = LM_CLAMP(y, 0, 2000);
        if (w->mapped)
            pet_put(wm, w);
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
    pet_put(wm, w);
    struct lm_window *c, *under = NULL;                         /* above the desktop and the cards, under everything else */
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
    if (pet_alive(wm))
        kill(-wm->pet_pid, SIGTERM);                            /* the whole process group: the shell and the program */
    wm->pet_pid = 0;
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
    wm->pet_pid = lm_server_spawn(wm->srv, cmd);
    if (wm->pet_pid < 0)
        wm->pet_pid = 0;
}
