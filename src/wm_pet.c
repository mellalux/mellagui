/* Part of the window manager (see wm_priv.h): Tom, the cat on the desktop.
 *
 * `mellagui-tom` is a program of its own, started while the setting `tom` is on; more of them can be started by hand, and every one is a cat of its
 * own (struct wm_pet: where it is, what it stands on, what its program was told), at most PET_MAX at once. A right press on a cat opens a menu: "Another
 * Tom" starts another cat; "Shut down" closes this one (the last one takes the setting `tom` off with it); "Shut down all cats" closes every one and
 * takes the setting off, and so does switching the setting off. Its window (app id "mellagui.tom") stands on the bottom edge of the
 * first output, or above it where the program says (on the dock, or in the air on the way there). It has no frame, is on every workspace,
 * never focused and left out of every list (win_is_aux) and out of the ordinary pointer picking. Its input region is the shape of the cat: a left press
 * there picks him up (pet_press, a pointer grab of its own) by the scruff - or by the tail, when it is on one of the rectangles his program says
 * his tail is in (`tail`; the program is told which with `grip`) - everything else goes to what is behind. Where it is is the program's to say (mellagui_menu_v1 `place`: x from the floor's left end, y = how high above the
 * floor); the floor's width is the read-only setting `tom-span`, the dock that is out the read-only setting `tom-dock`.
 *
 * He is painted over the windows, the panel and the dock (pet_scene; what lies on the floor - snow, tree, bowl, mouse hole - under the dock); menus, notifications, dialogs and the lock screen go over him, and he is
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
#include <time.h>
#include <unistd.h>

#include "launchers.h"
#include "menu.h"
#include "seat.h"
#include "surface.h"
#include "lock.h"
#include "settings.h"
#include "protocol.h"
#include "wm_priv.h"

bool win_is_pet(const struct lm_window *w)
{
    return w->app_id && (!strcmp(w->app_id, "mellagui.tom") || !strcmp(w->app_id, "mellagui.mouse") || !strcmp(w->app_id, "mellagui.mousehole") ||
                         !strcmp(w->app_id, "mellagui.disco") || !strcmp(w->app_id, "mellagui.tree") || !strcmp(w->app_id, "mellagui.bowl") ||
                         !strcmp(w->app_id, "mellagui.snow"));
}

/* The snow that lies on the floor (app id "mellagui.snow", client/tomsnow.h): a picture as wide as the floor, under the cats. */
static bool win_is_snow(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.snow");
}

/* The disco ball (app id "mellagui.disco", the equalizer's): painted over everything like a cat, hanging from the top of the first screen, under the panel,
 * in the middle. Neither a cat nor a mouse: it is not counted, takes no press and has no menu; its program ends it. */
static bool win_is_disco(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.disco");
}

/* The cats' Christmas tree (app id "mellagui.tree", client/tomtree.h): a picture like the mouse hole; a press where it takes input (the present) is told to it. */
static bool win_is_tree(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.tree");
}

/* ... and their food bowl (app id "mellagui.bowl", client/tombowl.h): the same kind of thing. */
static bool win_is_bowl(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.bowl");
}

/* The mouse hole of the hunt (app id "mellagui.mousehole"): a picture on the floor that the mice run into to get away. */
static bool win_is_hole(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.mousehole");
}

/* A mouse (app id "mellagui.mouse"): a pet window of its own kind - the cats' quarry. */
static bool win_is_mouse(const struct lm_window *w)
{
    return w->app_id && !strcmp(w->app_id, "mellagui.mouse");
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

/* How tall the window of the falling snow (client/tomsnow.h) is: the floor's screen, under the panel. */
int lm_wm_tom_snow(const struct lm_wm *wm)
{
    int32_t x, width, y;
    struct lm_output *o = wm && floor_of(wm, &x, &width, &y) ? lm_output_primary(wm->srv) : NULL;
    return o ? LM_MAX(o->height - LM_PANEL_HEIGHT, 100) : 0;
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

#define PET_MAX 10                      /* cats at once: one more is asked to close as it comes */
#define MOUSE_MAX 3                     /* mice at once (the same) */
#define PET_ALL (PET_MAX + MOUSE_MAX + 5)          /* (+ the mouse hole, the disco ball, the Christmas tree, the food bowl and the snow) */
#define CATCH_REACH 130                 /* a pounce gets a mouse whose middle is this near his middle along the floor ... */
#define CATCH_UP 80                     /* ... and no higher or lower than this */
#define HUNT_GAP_MS 9000                /* the hunt lets the next mouse out this long after one is caught or gone */
#define HUNT_MORE_MS 5000               /* with hunt-mice 2 or 3: while some are out, the next comes this long after the last one came */

/* What the wm keeps for one cat's window. */
struct wm_pet {
    int32_t x, y;                       /* where the window is wanted: from the floor's left end, and above the floor */
    int on, on_next;                    /* what he stands on: 0 floor (or in the air), a window's id (`perch`; applied by `place`) */
    char ledges[1400];                  /* the ledges its program was told last */
    int32_t ptr_x, ptr_y;               /* the `pointer` the program is to be told: from the floor, and whether it is on him */
    bool ptr_over, ptr_dirty;
    uint32_t ptr_ms;                    /* when it was last told */
    bool own;                           /* MellaGUI's own program (only such a one takes the pointer's buttons) */
    bool refused;                       /* one more than PET_MAX (MOUSE_MAX): asked to close, not a cat */
    bool mouse;                         /* a mouse, not a cat */
    bool hole;                          /* the mouse hole (neither): it is only painted */
    bool hang;                          /* he is at the disco ball (LM_PET_HANG): painted over it */
    bool tree;                          /* the Christmas tree or the food bowl (`hole` is set too: only painted, under the cats; a press where they take input is told to them) */
    bool bowl;                          /* ... the bowl */
    bool snow;                          /* ... or the snow on the floor (`tree` and `hole` are set too) */
    bool disco;                         /* the disco ball (neither): it is only painted, at the top of the screen */
    uint32_t born_ms;                   /* when it was mapped (a mouse that is gone within 2 s was not hunted: not counted as one that got away) */
    bool placed;                        /* the program has said where it is (`place`): until then it is not painted (it would flash in the corner it is mapped at) */
    bool quiet;                         /* a mouse closed on purpose (caught, hunt over): it did not get away */
    bool escaped;                       /* the mouse said it is in the hole / off the floor (place x <= LM_MOUSE_GONE_X): its end then is a getaway */
    char crowd[400];                    /* the `crowd` its program was told last */
    uint32_t crowd_ms;
    int32_t tail[LM_PET_TAIL_MAX][4];   /* where his tail is in the window (`tail`: x, y, w, h, surface pixels) */
    int ntail;
    bool by_tail;                       /* held: by the tail (LM_PET_TAIL_X/Y at the pointer), not by the scruff */
    uint32_t mail_uid;                  /* a letter he carries in his mouth: its UID (0 = none), its account, */
    int mail_acct;
    int32_t mail_left;                  /* ... how long he still carries it, ms of being seen */
    int32_t env[4];                     /* ... and where its envelope (or the camera's sign) is in the window (`envelope`: x, y, w, h; w = 0 not to be seen) */
    int mood, lap;                      /* LM_PET_MOOD_*; with MOOD_LAP the footing he is to lie on (a window's id | LM_PET_LAP, 0 none now) */
    int32_t watch_left;                 /* with MOOD_WATCH: how long he still watches, ms of being seen */
    char camera[40];                    /* ... and which camera it was */
    int32_t ball_x, ball_z;             /* the `ball` his program was told last (ball_x 0 and ball_z 0: nothing yet) */
};

static struct wm_pet *pet_of(struct lm_window *w)
{
    if (!WIN(w)->pet)
        WIN(w)->pet = calloc(1, sizeof(struct wm_pet));
    return WIN(w)->pet;
}

/* The cats on the screen, the lowest first (as they are painted); the disco ball last: it is over every cat and mouse. */
static int pets(const struct lm_wm *wm, struct lm_window **out)
{
    int n = 0;
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link)
        if (n < PET_ALL && w->mapped && win_is_pet(w) && WIN(w)->pet && !WIN(w)->pet->refused)
            out[n++] = w;
    for (int i = 0; i + 1 < n; i++)
        if (WIN(out[i])->pet->disco) {
            struct lm_window *ball = out[i];
            memmove(out + i, out + i + 1, sizeof(out[0]) * (size_t)(n - i - 1));
            out[n - 1] = ball;
            break;
        }
    for (int i = 1; i < n; i++)                         /* the snow is under all of them, whichever came first: the food bowl stands in front of it */
        if (WIN(out[i])->pet->snow) {
            struct lm_window *snow = out[i];
            memmove(out + 1, out, sizeof(out[0]) * (size_t)i);
            out[0] = snow;
            break;
        }
    for (int i = n - 1, end = n; i >= 0; i--)           /* ... except a cat that hangs from it */
        if (WIN(out[i])->pet->hang) {
            struct lm_window *cat = out[i];
            memmove(out + i, out + i + 1, sizeof(out[0]) * (size_t)(end - i - 1));
            out[end - 1] = cat;
            end--;
        }
    return n;
}

static uint32_t hunt_gap(void)
{
    static uint32_t gap;
    if (!gap) {
        const char *e = getenv("MELLAGUI_HUNT_GAP_MS");         /* (the tests) */
        gap = e && atoi(e) > 0 ? (uint32_t)atoi(e) : HUNT_GAP_MS;
    }
    return gap;
}

/* How many cats (mice = false) or mice there are. */
static int count_kind(const struct lm_wm *wm, bool mice)
{
    struct lm_window *all[PET_ALL];
    int k = 0;
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (!WIN(all[i])->pet->hole && !WIN(all[i])->pet->disco && WIN(all[i])->pet->mouse == mice)
            k++;
    return k;
}

static int count_discos(const struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    int k = 0;
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (WIN(all[i])->pet->disco)
            k++;
    return k;
}


static int count_holes(const struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    int k = 0;
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (WIN(all[i])->pet->hole && !WIN(all[i])->pet->tree)
            k++;
    return k;
}

bool pet_any(const struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    return pets(wm, all) > 0;
}

static bool shown_here(const struct lm_wm *wm, const struct lm_window *w)
{
    return w->mapped && !w->minimized && w->workspace == wm->workspace;
}

static struct lm_window *perch_window(const struct lm_wm *wm, int id)
{
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link)
        if (id > 0 && WIN(w)->id == (id & ~(LM_PET_STATUS | LM_PET_LAP)) && shown_here(wm, w) && !win_is_aux(w))
            return w;
    return NULL;
}

#define PET_BESIDE 40                   /* a window's side can be climbed when there is this much screen beside it and no window above covers that strip */
#define STATUS_SINK 4                   /* on a window's status bar (its bottom, inside it: LM_PET_STATUS) his paws are this far above the window's bottom */
#define STATUS_TALL 200                 /* ... a window this tall at least (a sitting cat fits in it) */

/* The line footing `id` is on window `w`: its frame's top or, with LM_PET_STATUS, its status bar. */
static int line_top(const struct lm_window *w, int id)
{
    if (id & LM_PET_LAP)
        return w->y + w->height * 3 / 5;
    if (id & LM_PET_STATUS)
        return w->y + w->height - STATUS_SINK;
    return frame_outer(w).y;
}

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

/* "id,wx,x0,x1,top,wr,bottom,sides;..." (menu.h `ledges`, for the cat that stands on window `stands`): for every ordinary window with room above it the stretches of its top that no window above covers. */
/* Window `w`'s stretches of the line `status` (its status bar) or not (its top) into `out`; false when `out` is full. */
static bool ledges_of(const struct lm_wm *wm, const struct lm_output *o, struct lm_window *w, bool status, bool snow, char *out, size_t n, size_t *len, int *count)
{
    struct lm_rect r = frame_outer(w);
    int id = WIN(w)->id | (status ? LM_PET_STATUS : 0), top = line_top(w, id);
    if (top < o->y + LM_PANEL_HEIGHT + (status ? 0 : snow ? 6 : PET_HEADROOM) || top > o->y + o->height - 40 || (status ? w->height < STATUS_TALL : (w->states & LM_WINDOW_MAXIMIZED)))
        return true;                                            /* (a top with no room above it, or a maximized one: no footing) */
    struct { int a, b; } seg[8] = { { LM_MAX(r.x, o->x), LM_MIN(r.x + r.w, o->x + o->width) } };
    if (status) {                                               /* (the status bar: inside the window, not on its frame) */
        seg[0].a = LM_MAX(w->x, o->x);
        seg[0].b = LM_MIN(w->x + w->width, o->x + o->width);
    }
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
        if (q.y >= top + 6 || q.y + q.h <= top - (snow ? 14 : PET_STAND))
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
    int sides = status ? 32 : free_sides(wm, o, w, &r);          /* (32: a status bar, no side of it is climbed to) */
    for (int i = 0; i < ns && *count < PET_LEDGES; i++) {
        if (seg[i].b - seg[i].a < (snow ? 24 : PET_NARROW))
            continue;
        int k = snprintf(out + *len, n - *len, "%d,%d,%d,%d,%d,%d,%d,%d;", id, r.x - o->x, seg[i].a - o->x, seg[i].b - o->x, o->y + o->height - top,
                         r.x + r.w - o->x, o->y + o->height - (r.y + r.h), sides);
        if (k < 0 || (size_t)k >= n - *len) {
            out[*len] = 0;
            return false;
        }
        *len += (size_t)k;
        (*count)++;
    }
    return true;
}

/* menu.h `ledges`: the tops of the windows first, then their status bars (when there is room for them in the list). */
static void ledges_text(const struct lm_wm *wm, int stands, int lap, bool snow, char *out, size_t n)
{
    out[0] = 0;
    struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
    if (!o || fullscreen_covers(wm, o))
        return;
    int count = 0;
    size_t len = 0;
    struct lm_window *w = perch_window(wm, lap);
    if (w) {                                                    /* his place on the user's work comes first: nothing crowds it out */
        struct lm_rect r = frame_outer(w);
        int k = snprintf(out, n, "%d,%d,%d,%d,%d,%d,%d,32;", lap, r.x - o->x, w->x - o->x, w->x + w->width - o->x, o->y + o->height - line_top(w, lap),
                         r.x + r.w - o->x, o->y + o->height - (r.y + r.h));
        if (k > 0 && (size_t)k < n) {
            len = (size_t)k;
            count++;
        }
    }
    for (int status = 0; status < (snow ? 1 : 2); status++)     /* (snow: every top that is seen, however little is over it) */
        lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link) {
            if (!shown_here(wm, w) || win_is_aux(w) || (w->states & LM_WINDOW_FULLSCREEN))
                continue;
            if (!ledges_of(wm, o, w, status, snow, out, n, &len, &count))
                return;
        }
    struct lm_window *on = perch_window(wm, stands);                /* no footing left on his window (too high, covered, maximized): still say */
    if (on) {                                                       /* where it is, with an empty stretch, so that he falls from there */
        char key[16];
        snprintf(key, sizeof(key), "%d,", stands);
        size_t kl = strlen(key);
        for (const char *e = out; *e; e = strchr(e, ';') + 1)
            if (!strncmp(e, key, kl))
                return;
        struct lm_rect r = frame_outer(on);
        int k = snprintf(out + len, n - len, "%d,%d,0,0,%d,%d,%d,0;", stands, r.x - o->x, o->y + o->height - line_top(on, stands), r.x + r.w - o->x,
                         o->y + o->height - (r.y + r.h));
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

/* How far over the floor the window's bottom edge is when the program says `z`. Every program draws its feet a little above its window's bottom edge (the
 * cat's paws 14 px, the mice and their hole 8, the tree 2): on the floor the cats and the mice stand that much lower, so all of them are on one line; on the
 * way up (to the dock, in a jump) the difference goes. */
static int32_t pet_bottom(const struct wm_pet *pet, int32_t z)
{
    int sink = pet->tree || pet->disco ? 0 : pet->mouse || pet->hole ? 4 : 10;
    z = LM_MAX(z, 0);
    return z - LM_MAX(sink - z / 4, 0);
}

/* And back: the `z` that puts a window where this one is (one that was carried there), or he would jump by the sink when he is let go. */
static int32_t pet_height(const struct wm_pet *pet, int32_t bottom)
{
    int32_t z = 0;
    while (pet_bottom(pet, z) < bottom && z < 64)
        z++;
    return z < 64 ? z : bottom;
}

/* Puts the window where it belongs: from the floor's left end and above the floor, or from the corner of the window he stands on. */
static void pet_put(struct lm_wm *wm, struct lm_window *w)
{
    int32_t fx, fw, fy;
    struct wm_pet *pet = WIN(w)->pet;
    if (!pet || wm->pet_held == w || !floor_of(wm, &fx, &fw, &fy))
        return;
    int32_t x, y;
    if (pet->disco) {                                               /* hung from the top: in the middle of the first screen, under the panel */
        struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
        if (!o)
            return;
        x = o->x + (o->width - w->width) / 2;
        y = o->y + LM_PANEL_HEIGHT;
        if (x != w->x || y != w->y) {
            struct lm_rect before = frame_outer(w);
            w->x = x;
            w->y = y;
            if (w->mapped) {
                damage_rect(wm, &before);
                damage_frame(wm, w);
                update_outputs(wm, w);
            }
        }
        return;
    }
    struct lm_window *on = perch_window(wm, pet->on);
    if (on) {
        struct lm_rect r = frame_outer(on);
        x = r.x + pet->x;
        y = line_top(on, pet->on) - w->height - pet->y;      /* (the line he stands on: the frame's top or the status bar) */
        int32_t dx = 0, dy = 0;
        if (!(pet->on & (LM_PET_STATUS | LM_PET_LAP)))                             /* (the mesh's top edge: a status bar is not on it) */
            wobble_offset(wm, on, x + w->width / 2, &dx, &dy);
        x += dx;
        y += dy;
    } else if (pet->on > 0) {
        return;                                                     /* (his window has gone: he stays where he was until the program says) */
    } else {
        x = fx + LM_CLAMP(pet->x, -w->width / 2, LM_MAX(fw - w->width / 2, 0));         /* (his middle stays on the screen) */
        y = fy - w->height - pet_bottom(pet, pet->y);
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
    struct lm_window *all[PET_ALL];
    for (int i = 0, n = pets(wm, all); i < n; i++)
        pet_put(wm, all[i]);
}

/* Is he to be seen now? (Not over a full screen video, nor the overview, nor a locked screen.) */
static bool pet_shown(const struct lm_wm *wm, const struct lm_window *w)
{
    struct lm_output *o = wm->srv->backend ? lm_output_primary(wm->srv) : NULL;
    const struct wm_pet *pet = w ? WIN((struct lm_window *)w)->pet : NULL;
    return w && win_visible(wm, w) && (!pet || pet->placed) && !wm->ov.open && !(o && fullscreen_covers(wm, o)) && !lm_lock_active(wm->srv->lock);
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
        lm_menu_held(wm->srv, w->surface->resource->client, held, w->x - fx, pet_height(WIN(w)->pet, fy - (w->y + w->height)));
}

static void pet_carry(struct lm_wm *wm, struct lm_window *w, double px, double py)
{
    bool mouse = win_is_mouse(w), tail = WIN(w)->pet->by_tail;
    int32_t ax = mouse ? LM_MOUSE_SCRUFF_X : tail ? LM_PET_TAIL_X : LM_PET_SCRUFF_X, ay = mouse ? LM_MOUSE_SCRUFF_Y : tail ? LM_PET_TAIL_Y : LM_PET_SCRUFF_Y;
    int32_t x = (int32_t)px - ax, y = (int32_t)py - ay;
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
    lm_seat_set_cursor_override(wm->srv->seat, LM_CURSOR_NONE);
    struct lm_window *w = wm->pet_held;
    wm->pet_held = NULL;
    int32_t fx, fw, fy;
    struct wm_pet *pet = WIN(w)->pet;
    if (!w->mapped || !floor_of(wm, &fx, &fw, &fy))
        return;
    pet->on = pet->on_next = 0;
    pet->x = w->x - fx;
    pet->y = pet_height(pet, fy - (w->y + w->height));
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
    if (wm->pet_held && wm->pet_held->mapped)
        pet_carry(wm, wm->pet_held, x, y);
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
    struct wm_pet *pet = WIN(w)->pet;
    pet->ptr_dirty = false;
    pet->ptr_ms = now;
    lm_menu_pointer(wm->srv, w->surface->resource->client, pet->ptr_x, pet->ptr_y, pet->ptr_over);
}

void pet_pointer(struct lm_wm *wm, const struct lm_pick *pick)
{
    struct lm_window *all[PET_ALL];
    int n = wm->srv->seat ? pets(wm, all) : 0;
    int32_t fx, fw, fy;
    if (!n || !floor_of(wm, &fx, &fw, &fy))
        return;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    uint32_t now = lm_now_msec32();
    bool taken = false;
    for (int i = n - 1; i >= 0; i--) {                              /* the top one first: only one is stroked */
        struct lm_window *w = all[i];
        struct wm_pet *pet = WIN(w)->pet;
        if (wm->pet_held == w || !pet->own || pet->disco || !pet_shown(wm, w))     /* (a cat behind the ball is still stroked) */
            continue;
        bool over = !wm->pet_held && !taken && pet_under(wm, w, pick, PET_STROKE_REACH), changed = over != pet->ptr_over;
        taken = taken || over;
        pet->ptr_x = (int32_t)px - fx;
        pet->ptr_y = fy - (int32_t)py;
        pet->ptr_over = over;
        pet->ptr_dirty = true;
        if (changed || now - pet->ptr_ms >= 30)
            pet_pointer_send(wm, w, now);                           /* (what is held back goes out with the next tick) */
    }
}

/* The cat right under the pointer, NULL none. */
/* The cat (or mouse) under the pointer; the disco ball only when it is its menu that is asked for (a left press goes through it). */
static struct lm_window *pet_hit(struct lm_wm *wm, const struct lm_pick *pick, bool menu)
{
    struct lm_window *all[PET_ALL];
    int n = wm->srv->seat ? pets(wm, all) : 0;
    for (int i = 0; i < n && !menu; i++)                /* the closed present takes its press even with a cat in front of it */
        if (WIN(all[i])->pet->own && WIN(all[i])->pet->tree && pet_under(wm, all[i], pick, 0))
            return all[i];
    for (int i = n - 1; i >= 0; i--)
        if (WIN(all[i])->pet->own && (menu ? !WIN(all[i])->pet->tree : !WIN(all[i])->pet->disco) && pet_under(wm, all[i], pick, 0))
            return all[i];
    return NULL;
}

/* He is painted over the other cats from now on. */
static void pet_to_top(struct lm_wm *wm, struct lm_window *w)
{
    struct lm_window *all[PET_ALL];
    int n = pets(wm, all);
    if (n < 2 || all[n - 1] == w)
        return;
    lm_list_remove(&w->link);
    lm_list_insert(&all[n - 1]->link, &w->link);
    damage_frame(wm, w);
}

/* ---- the mail he brings ------------------------------------------------------------------------------------------------- */

#define PET_MAIL_MS 180000              /* he carries a letter this long (of being seen), then lets it be */

static void pet_mail_drop(struct lm_wm *wm, struct lm_window *w)
{
    struct wm_pet *pet = WIN(w)->pet;
    if (!pet->mail_uid)
        return;
    pet->mail_uid = 0;
    pet->env[2] = 0;
    lm_menu_mail(wm->srv, w->surface->resource->client, -1);
}

/* A card for a new letter came up: one cat takes it in his mouth (the one who has a letter already, else the first). */
void pet_mail(struct lm_wm *wm, int acct, uint32_t uid, uint32_t rgb)
{
    struct lm_window *all[PET_ALL], *cat = NULL;
    for (int i = 0, n = pets(wm, all); i < n; i++) {
        struct wm_pet *pet = WIN(all[i])->pet;
        if (!pet->own || pet->mouse || pet->hole || pet->disco)
            continue;
        if (pet->mail_uid) {
            cat = all[i];
            break;
        }
        if (!cat)
            cat = all[i];
    }
    if (!cat || !uid)
        return;
    struct wm_pet *pet = WIN(cat)->pet;
    pet->mail_uid = uid;
    pet->mail_acct = acct;
    pet->mail_left = PET_MAIL_MS;
    lm_menu_mail(wm->srv, cat->surface->resource->client, (int32_t)(rgb ? rgb & 0xffffff : 0xd0453a));
}

/* The letter is being opened some other way (its card was clicked): the cat lets go of it. */
void pet_mail_opened(struct lm_wm *wm, int acct, uint32_t uid)
{
    struct lm_window *all[PET_ALL];
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (WIN(all[i])->pet->mail_uid == uid && WIN(all[i])->pet->mail_acct == acct)
            pet_mail_drop(wm, all[i]);
}

void lm_wm_envelope_surface(struct lm_wm *wm, struct lm_surface *surface, int32_t x, int32_t y, int32_t width, int32_t height)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (w->surface != surface || !win_is_pet(w) || !pet_of(w))
            continue;
        int32_t *e = WIN(w)->pet->env;
        bool ok = width > 0 && height > 0 && width <= 4096 && height <= 4096 && x >= -4096 && x <= 4096 && y >= -4096 && y <= 4096;
        e[0] = ok ? x : 0;
        e[1] = ok ? y : 0;
        e[2] = ok ? width : 0;
        e[3] = ok ? height : 0;
    }
}

static int count_snows(const struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    int k = 0;
    for (int i = 0, n = pets(wm, all); i < n; i++)
        k += WIN(all[i])->pet->snow;
    return k;
}

static int count_props(const struct lm_wm *wm, bool bowl)
{
    struct lm_window *all[PET_ALL];
    int k = 0;
    for (int i = 0, n = pets(wm, all); i < n; i++)
        k += WIN(all[i])->pet->tree && !WIN(all[i])->pet->snow && WIN(all[i])->pet->bowl == bowl;
    return k;
}

/* ---- a camera saw something; the user has worked for long ------------------------------------------------------------------- */

#define PET_WATCH_MS 40000              /* he watches this long (of being seen) after the last alarm */
#define WORK_MS (2 * 3600 * 1000)       /* so long without a break, and a cat comes to lie on the work */
#define BREAK_MS (10 * 60 * 1000)       /* ... a break is this long without any input */
#define NAP_SNOOZE_MS (30 * 60 * 1000)  /* ... and a cat that was lifted off stays away this long */

static uint64_t boot_ms(void)           /* (counts while the computer sleeps: a night is a break) */
{
    struct timespec ts;
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return (uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000 + 1;
}

static uint64_t env_ms(const char *name, uint64_t def)      /* (the tests) */
{
    const char *e = getenv(name);
    return e && atoll(e) > 0 ? (uint64_t)atoll(e) : def;
}

void lm_wm_activity(struct lm_wm *wm)
{
    static uint64_t pause;
    if (!pause)
        pause = env_ms("MELLAGUI_TOM_BREAK_MS", BREAK_MS);
    uint64_t now = boot_ms();
    if (!wm->work_since || now - wm->work_last > pause)
        wm->work_since = now;
    wm->work_last = now;
}

static void pet_mood(struct lm_wm *wm, struct lm_window *w, int mood, int lap)
{
    struct wm_pet *pet = WIN(w)->pet;
    if (pet->mood == mood && pet->lap == lap)
        return;
    if (pet->mood == LM_PET_MOOD_WATCH && mood != LM_PET_MOOD_WATCH)
        pet->env[2] = 0;
    pet->mood = mood;
    pet->lap = lap;
    pet->ledges[0] = 0;
    lm_menu_mood(wm->srv, w->surface->resource->client, mood, lap);
}

static bool is_cat(const struct wm_pet *pet)
{
    return pet->own && !pet->mouse && !pet->hole && !pet->disco;
}

void pet_cctv(struct lm_wm *wm, const char *camera)
{
    struct lm_window *all[PET_ALL], *cat = NULL;
    for (int i = 0, n = pets(wm, all); i < n; i++) {
        struct wm_pet *pet = WIN(all[i])->pet;
        if (!is_cat(pet) || pet->mail_uid || pet->mood == LM_PET_MOOD_LAP || wm->pet_held == all[i])
            continue;
        if (pet->mood == LM_PET_MOOD_WATCH) {
            cat = all[i];
            break;
        }
        if (!cat)
            cat = all[i];
    }
    if (!cat)
        return;
    struct wm_pet *pet = WIN(cat)->pet;
    snprintf(pet->camera, sizeof(pet->camera), "%s", camera);
    pet->watch_left = PET_WATCH_MS;
    pet_mood(wm, cat, LM_PET_MOOD_WATCH, 0);
}

/* The window a cat would lie on: the one the user works in, when it is big enough to lie on. 0 none. */
static int lap_target(const struct lm_wm *wm)
{
    struct lm_window *w = wm->focused;
    if (!w || !shown_here(wm, w) || win_is_aux(w) || (w->states & LM_WINDOW_FULLSCREEN) || w->width < 300 || w->height < 260)
        return 0;
    return WIN(w)->id | LM_PET_LAP;
}

static void nap_step(struct lm_wm *wm, struct lm_window **all, int n)
{
    static uint64_t work, pause;
    if (!work) {
        work = env_ms("MELLAGUI_TOM_WORK_MS", WORK_MS);
        pause = env_ms("MELLAGUI_TOM_BREAK_MS", BREAK_MS);
    }
    uint64_t now = boot_ms();
    struct lm_window *napper = NULL, *free_cat = NULL;
    for (int i = 0; i < n; i++) {
        struct wm_pet *pet = WIN(all[i])->pet;
        if (!is_cat(pet))
            continue;
        if (pet->mood == LM_PET_MOOD_LAP && !napper)
            napper = all[i];
        else if (pet->mood == LM_PET_MOOD_NONE && !pet->mail_uid && !free_cat)
            free_cat = all[i];
    }
    bool rested = !wm->work_since || now - wm->work_last > pause;
    if (napper) {
        if (rested)
            pet_mood(wm, napper, LM_PET_MOOD_NONE, 0);          /* the user took the break: he has done his part */
        else
            pet_mood(wm, napper, LM_PET_MOOD_LAP, lap_target(wm));      /* (another window is worked in now: that one, then) */
    } else if (free_cat && !rested && now - wm->work_since >= work && now >= wm->nap_not_before && lap_target(wm) && wm->pet_held != free_cat) {
        pet_mood(wm, free_cat, LM_PET_MOOD_LAP, lap_target(wm));
    }
}

/* "Lie on my window" / "Get off my window" of the cat's menu. */
static void nap_toggle(struct lm_wm *wm, struct lm_window *w)
{
    struct wm_pet *pet = WIN(w)->pet;
    if (pet->mood == LM_PET_MOOD_LAP) {
        wm->nap_not_before = boot_ms() + NAP_SNOOZE_MS;
        pet_mood(wm, w, LM_PET_MOOD_NONE, 0);
    } else {
        lm_wm_activity(wm);
        pet_mood(wm, w, LM_PET_MOOD_LAP, lap_target(wm));
    }
}

bool pet_has_bowl(const struct lm_wm *wm)
{
    return count_props(wm, true) > 0;
}

bool pet_napping(const struct lm_window *w)
{
    return w && WIN((struct lm_window *)w)->pet && WIN((struct lm_window *)w)->pet->mood == LM_PET_MOOD_LAP;
}

/* Where the disco ball hangs, told to the cats when it changes. */
static void ball_send(struct lm_wm *wm, struct lm_window *w, struct lm_window **all, int n)
{
    struct wm_pet *pet = WIN(w)->pet;
    int32_t fx, fw, fy, x = -1, z = 0;
    if (!is_cat(pet) || !floor_of(wm, &fx, &fw, &fy))
        return;
    for (int i = 0; i < n; i++)
        if (WIN(all[i])->pet->disco && all[i]->width > 0) {
            x = all[i]->x + all[i]->width / 2 - fx;
            z = fy - (all[i]->y + all[i]->height - 8);              /* (its underside: the last rows are glow) */
        }
    if (pet->ball_x == x && pet->ball_z == z)
        return;
    pet->ball_x = x;
    pet->ball_z = z;
    lm_menu_ball(wm->srv, w->surface->resource->client, x, z);
}

/* A left press on the envelope opens the letter instead of picking the cat up. */
static bool pet_mail_press(struct lm_wm *wm, struct lm_window *w)
{
    struct wm_pet *pet = WIN(w)->pet;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    int32_t ox, oy;
    win_origin(w, &ox, &oy);
    double lx = px - ox - pet->env[0], ly = py - oy - pet->env[1];
    if ((!pet->mail_uid && pet->mood != LM_PET_MOOD_WATCH) || pet->env[2] <= 0 || lx < -4 || ly < -4 || lx >= pet->env[2] + 4 || ly >= pet->env[3] + 4)
        return false;
    wm->pet_env_down = true;
    if (pet->mood == LM_PET_MOOD_WATCH) {
        note_open_cctv(wm, pet->camera);
        pet_mood(wm, w, LM_PET_MOOD_NONE, 0);
    } else {
        note_open_mail(wm, pet->mail_acct, pet->mail_uid);
    }
    return true;
}

bool pet_press(struct lm_wm *wm, const struct lm_pick *pick)
{
    struct lm_window *w = wm->pet_held || wm->grab_kind != GRAB_NONE ? NULL : pet_hit(wm, pick, false);       /* (to be picked up he must be hit) */
    if (!w)
        return false;
    if (WIN(w)->pet->tree) {                        /* the present under the tree: nothing to pick up */
        wm->pet_env_down = true;
        double tx, ty;                              /* (where on it: the tree has parcels side by side) */
        lm_seat_pointer_position(wm->srv->seat, &tx, &ty);
        lm_menu_pointer(wm->srv, w->surface->resource->client, (int32_t)tx - w->x, (int32_t)ty - w->y, true);
        lm_menu_grip(wm->srv, w->surface->resource->client, 2);
        return true;
    }
    if (pet_mail_press(wm, w))
        return true;
    double px, py;
    lm_seat_pointer_position(wm->srv->seat, &px, &py);
    wm->pet_grab.ops = &pet_grab_ops;
    wm->pet_grab.data = wm;
    if (lm_seat_pointer_grab(wm->srv->seat, &wm->pet_grab) < 0)
        return false;
    struct wm_pet *pet = WIN(w)->pet;
    if (pet->mood != LM_PET_MOOD_NONE) {                            /* lifted off what he was at: that is over */
        if (pet->mood == LM_PET_MOOD_LAP)
            wm->nap_not_before = boot_ms() + NAP_SNOOZE_MS;
        pet_mood(wm, w, LM_PET_MOOD_NONE, 0);
    }
    int32_t ox, oy;
    win_origin(w, &ox, &oy);
    double lx = px - ox, ly = py - oy;
    pet->by_tail = false;
    for (int i = 0; i < pet->ntail && !pet->mouse; i++) {              /* (a little round the tail counts: it is thin) */
        const int32_t *r = pet->tail[i];
        if (lx >= r[0] - 3 && lx < r[0] + r[2] + 3 && ly >= r[1] - 3 && ly < r[1] + r[3] + 3)
            pet->by_tail = true;
    }
    lm_menu_grip(wm->srv, w->surface->resource->client, pet->by_tail ? 1 : 0);
    wm->pet_held = w;
    pet_to_top(wm, w);
    lm_seat_set_cursor_override(wm->srv->seat, LM_CURSOR_MOVE);
    pet_carry(wm, w, px, py);
    return true;
}

bool pet_menu_press(struct lm_wm *wm, const struct lm_pick *pick)
{
    struct lm_window *w = wm->pet_held || wm->grab_kind != GRAB_NONE ? NULL : pet_hit(wm, pick, true);
    if (!w)
        return false;
    if (WIN(w)->pet->disco)
        pet_disco_menu_open(wm, w);
    else if (!WIN(w)->pet->mouse)                                        /* (a mouse has no menu: the click is only not passed on) */
        pet_menu_open(wm, w);
    return true;
}

static void pet_spawn_command(struct lm_wm *wm, pid_t *pid)
{
    *pid = 0;
    if (getenv("MELLAGUI_NO_GADGET_PROCS"))                          /* (the fuzzer: no program may connect to it) */
        return;
    char cmd[PATH_MAX + 64];
    lm_launch_expand("mellagui-tom", cmd, sizeof(cmd));
    pid_t p = lm_server_spawn(wm->srv, cmd);
    *pid = p > 0 ? p : 0;
}

static void pet_spawn_mouse(struct lm_wm *wm)
{
    if (getenv("MELLAGUI_NO_GADGET_PROCS"))
        return;
    char cmd[PATH_MAX + 64];
    lm_launch_expand("mellagui-mouse", cmd, sizeof(cmd));
    lm_server_spawn(wm->srv, cmd);
    wm->mouse_spawned = lm_now_msec32();
}

bool pet_room(const struct lm_wm *wm)
{
    return count_kind(wm, false) < PET_MAX;
}

bool pet_hunting(const struct lm_wm *wm)
{
    return wm->pet_hunt;
}

int pet_hunt_mice(const struct lm_wm *wm)
{
    int n = wm->srv->config.hunt_mice;
    return n < 1 ? 1 : n > MOUSE_MAX ? MOUSE_MAX : n;
}

int pet_mice_away(const struct lm_wm *wm)
{
    return wm->srv->config.mice_away;
}

int lm_wm_mice_caught(const struct lm_wm *wm)
{
    return wm ? wm->srv->config.mice_caught : 0;
}

/* The score is a saved setting: one more caught / got away (the file is written a moment later). */
static void score_add(struct lm_wm *wm, const char *key, int now)
{
    char v[16];
    snprintf(v, sizeof(v), "%d", now < 1000000000 ? now + 1 : now);
    if (wm->srv->settings)
        lm_settings_set(wm->srv->settings, key, v);
}

/* The hunt is over (or never was): the mice and the hole go. */
static void pet_close_mice(struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (WIN(all[i])->pet->mouse || (WIN(all[i])->pet->hole && !WIN(all[i])->pet->tree)) {
            WIN(all[i])->pet->quiet = true;
            lm_wm_window_close(all[i]);
        }
    if (wm->hunt_hole != -1) {
        wm->hunt_hole = -1;
        lm_settings_changed(wm->srv->settings);
    }
}

/* The hunt begins: the hole is where the program is told by `tom-hole`, somewhere along the floor but not at its ends. */
static void pet_open_hole(struct lm_wm *wm)
{
    int span = lm_wm_tom_span(wm);
    if (span < 300)
        return;
    wm->hunt_hole = span * 15 / 100 + (int)((lm_now_msec32() * 2654435761u >> 8) % (uint32_t)(span * 70 / 100));
    lm_settings_changed(wm->srv->settings);
    if (getenv("MELLAGUI_NO_GADGET_PROCS"))
        return;
    char cmd[PATH_MAX + 64];
    lm_launch_expand("mellagui-mouse --hole", cmd, sizeof(cmd));
    lm_server_spawn(wm->srv, cmd);
    wm->hole_spawned = lm_now_msec32();
}

#define TREE_WIDE 180                   /* the Christmas tree's window (client/tomtree.h: TREE_W, TREE_H) */
#define TREE_HIGH 224

static int floor_room(const struct lm_wm *wm, int wide, int high, bool bowl);

/* Where the Christmas tree has room on the floor (its window's left edge, from the floor's left end): clear of the dock and of the desktop gadgets, as near
 * the dock's right end as there is (without a dock: the right corner). -1 nowhere. */
int lm_wm_tom_tree(const struct lm_wm *wm)
{
    return floor_room(wm, TREE_WIDE, TREE_HIGH, false);
}

/* ... and the food bowl: left of the dock, clear of the tree as well. */
int lm_wm_tom_bowl(const struct lm_wm *wm)
{
    return floor_room(wm, 112, 74, true);       /* (client/tombowl.h: BOWL_W, BOWL_H) */
}

static int floor_room(const struct lm_wm *wm, int wide, int high, bool bowl)
{
    int32_t fx, fw, fy;
    if (!wm || !floor_of(wm, &fx, &fw, &fy))
        return -1;
    struct { int a, b; } taken[24];
    int n = 0, x0 = 0, x1 = 0;
    struct lm_output *o = dock_output(wm);
    if (o) {                                            /* where the dock is, out or hidden: the tree does not jump as it comes and goes */
        struct dock_geo g;
        dock_geometry(o, &g);
        x0 = g.strip.x - o->x;
        x1 = x0 + g.strip.w;
    }
    if (x1 > x0) {
        taken[n].a = x0;
        taken[n++].b = x1;
    }
    int want = bowl ? (n ? x0 - wide - 6 : 30) : n ? x1 + 2 : fw - wide - 30;
    struct lm_window *w;
    lm_list_for_each(w, &((struct lm_wm *)wm)->windows, link)
        if (n < 24 && shown_here(wm, w) && (win_is_gadget(w) || (bowl && win_is_tree(w)))) {
            struct lm_rect r = frame_outer(w);
            if (r.y + r.h > fy - high && r.y < fy) {
                taken[n].a = r.x - fx;
                taken[n++].b = r.x + r.w - fx;
            }
        }
    int best = -1;
    for (int i = -1; i < 2 * n; i++) {
        int x = i < 0 ? want : i & 1 ? taken[i / 2].a - wide - 2 : taken[i / 2].b + 2;
        bool ok = x >= 0 && x + wide <= fw;
        for (int k = 0; k < n && ok; k++)
            ok = x + wide <= taken[k].a || x >= taken[k].b;
        if (ok && (best < 0 || abs(x - want) < abs(best - want)))
            best = x;
    }
    return best;
}

int lm_wm_tom_hole(const struct lm_wm *wm)
{
    return wm ? wm->hunt_hole : -1;
}

static void pet_close_all(struct lm_wm *wm)
{
    struct lm_window *all[PET_ALL];
    wm->pet_hunt = false;
    pet_close_mice(wm);
    for (int i = 0, n = pets(wm, all); i < n; i++)
        if (!WIN(all[i])->pet->mouse && !WIN(all[i])->pet->disco)
            lm_wm_window_close(all[i]);
}

void pet_menu_chosen(struct lm_wm *wm, int which)
{
    struct lm_window *w = wm->menu_window;
    wm->menu_window = NULL;
    if (!w)
        return;
    if (WIN(w)->pet && WIN(w)->pet->disco) {                        /* the ball's menu: the equalizer's program does what is asked (it keeps the state) */
        static const char *const cmd[] = { "mellagui-equalizer", "mellagui-equalizer --disco off", "mellagui-equalizer --spin slow", "mellagui-equalizer --spin normal",
                                           "mellagui-equalizer --spin fast", "mellagui-equalizer --colors equalizer", "mellagui-equalizer --colors theme",
                                           "mellagui-equalizer --colors screen", "mellagui-equalizer --colors silver", "mellagui-equalizer --colors gold" };
        if (which >= 0 && which < PET_DISCO_MENU_N && !getenv("MELLAGUI_NO_GADGET_PROCS")) {
            char line[PATH_MAX + 64];
            lm_launch_expand(cmd[which], line, sizeof(line));
            lm_server_spawn(wm->srv, line);
        }
        return;
    }
    if (which == 0) {                                               /* a cat like one started by hand: the setting does not know of it */
        pid_t pid;
        pet_spawn_command(wm, &pid);
        return;
    }
    if (which == 3) {                                               /* the mouse hunt: on lets the first mouse out soon, off sends them home */
        wm->pet_hunt = !wm->pet_hunt;
        if (wm->pet_hunt) {
            wm->hunt_at = lm_now_msec32() + 2500;                   /* (the hole first, then the first mouse comes out of it) */
            pet_open_hole(wm);
        } else {
            pet_close_mice(wm);
        }
        return;
    }
    if (which >= 4 && which <= 6) {                                 /* one, two or three mice at a time (saved); a hunt that is on lets the next out soon */
        char v[4];
        snprintf(v, sizeof(v), "%d", which - 3);
        if (wm->srv->settings)
            lm_settings_set(wm->srv->settings, "hunt-mice", v);
        return;
    }
    if (which == 7)
        return;
    if (which == 10) {
        if (WIN(w)->pet)
            lm_menu_grip(wm->srv, w->surface->resource->client, 3);
        return;
    }
    if (which == 9) {
        if (WIN(w)->pet)
            nap_toggle(wm, w);
        return;
    }
    if (which == 8) {                                               /* the score back to nothing */
        if (wm->srv->settings) {
            lm_settings_set(wm->srv->settings, "mice-caught", "0");
            lm_settings_set(wm->srv->settings, "mice-away", "0");
        }
        return;
    }
    if (which == 2 || count_kind(wm, false) <= 1) {                         /* all of them, or the last one: the setting goes off */
        pet_close_all(wm);
        if (wm->srv->settings)
            lm_settings_set(wm->srv->settings, "tom", "0");
        return;
    }
    pid_t pid = w->surface->resource->client->pid;
    if (wm->pet_pid > 0 && pid > 0 && getpgid(pid) == wm->pet_pid)
        wm->pet_pid = 0;                                            /* the setting's own goes, the others keep the setting on */
    lm_wm_window_close(w);
}

bool pet_scene(struct lm_wm *wm, const struct lm_rect *clip, bool floor, lm_scene_fn fn, void *data)
{
    struct lm_window *all[PET_ALL];
    for (int i = 0, n = pets(wm, all); i < n; i++) {
        struct lm_window *w = all[i];
        if (!pet_shown(wm, w) || floor != (win_is_snow(w) || win_is_tree(w) || win_is_bowl(w) || win_is_hole(w)))
            continue;
        int32_t ox, oy;
        win_origin(w, &ox, &oy);
        struct lm_rect r = frame_outer(w);
        if (clip && !lm_rect_overlaps(&r, clip))
            continue;
        struct lm_scene_item it;
        memset(&it, 0, sizeof(it));
        it.kind = LM_SCENE_SURFACE;
        it.u.surface.root = w->surface;
        it.u.surface.x = ox;
        it.u.surface.y = oy;
        if (!fn(&it, data))
            return false;
    }
    return true;
}

/* The others of the hunt for `w`: for a cat the mice, for a mouse the cats - "x,y,on,w;..." (menu.h `crowd`). */
static void crowd_send(struct lm_wm *wm, struct lm_window *w, struct lm_window **all, int n)
{
    struct wm_pet *pet = WIN(w)->pet;
    char now[sizeof(pet->crowd)];
    size_t len = 0;
    now[0] = 0;
    for (int i = 0; i < n && !pet->hole && !pet->disco; i++) {
        struct wm_pet *o = WIN(all[i])->pet;
        if (o->hole || o->disco || o->mouse == pet->mouse || o->quiet)
            continue;
        int k = snprintf(now + len, sizeof(now) - len, "%d,%d,%d,%d;", o->x, o->y, o->on, all[i]->width);
        if (k < 0 || (size_t)k >= sizeof(now) - len)
            break;
        len += (size_t)k;
    }
    if (!strcmp(now, pet->crowd))
        return;
    memcpy(pet->crowd, now, sizeof(pet->crowd));
    lm_menu_crowd(wm->srv, w->surface->resource->client, now);
}

/* The hunt, while it is on: a mouse is let out while fewer than hunt-mice are out and the pause since the last one is over; no cat, no hunt. */
/* How far the nearest cat of the floor is from `at` along it (a big number: none). */
static int cat_gap(struct lm_wm *wm, int at)
{
    struct lm_window *all[PET_ALL];
    int best = 1 << 20;
    for (int i = 0, n = pets(wm, all); i < n; i++) {
        struct wm_pet *p = WIN(all[i])->pet;
        if (p->mouse || p->hole || p->disco || p->on != 0 || wm->pet_held == all[i])
            continue;
        best = LM_MIN(best, abs(p->x + all[i]->width / 2 - at));
    }
    return best;
}

/* A mouse that comes out of a hole with a cat beside it has no time to live: it is in again at once. */
static bool hole_crowded(struct lm_wm *wm, int at)
{
    return at >= 0 && cat_gap(wm, at) < 320;
}

/* The hole is somewhere else, as far from the cats as the floor lets it be (8 tries). false: the floor is too short for that. */
static bool move_hole(struct lm_wm *wm)
{
    int span = lm_wm_tom_span(wm), best = -1, best_gap = 0;
    uint32_t r = lm_now_msec32() * 2654435761u;
    for (int i = 0; i < 8; i++) {
        r = r * 1664525u + 1013904223u;
        int at = span * 15 / 100 + (int)((r >> 8) % (uint32_t)(span * 70 / 100));
        int gap = cat_gap(wm, at);
        if (gap > best_gap) {
            best_gap = gap;
            best = at;
        }
    }
    if (best < 0 || best_gap < 320)
        return false;
    wm->hunt_hole = best;
    lm_settings_changed(wm->srv->settings);
    return true;
}

static void hunt_step(struct lm_wm *wm)
{
    if (!wm->pet_hunt)
        return;
    uint32_t now = lm_now_msec32();
    if (count_kind(wm, false) == 0) {
        wm->pet_hunt = false;
        pet_close_mice(wm);
        return;
    }
    if (wm->hunt_hole >= 0 && count_holes(wm) == 0 && now - wm->hole_spawned > 6000)       /* (the hole's program died) */
        pet_open_hole(wm);
    int out = count_kind(wm, true);
    if (out < pet_hunt_mice(wm) && (int32_t)(now - wm->hunt_at) >= 0 && now - wm->mouse_spawned > (out ? HUNT_MORE_MS : 4000)) {
        if (hole_crowded(wm, wm->hunt_hole) && move_hole(wm))
            return;                                             /* (a cat sits by the hole: the hole is somewhere else, the mouse comes next) */
        pet_spawn_mouse(wm);
    }
}

/* A cat pounced (menu.h `catch`): a mouse of the same footing close to his middle is caught - its window is closed and the cat is told. */
void lm_wm_catch_surface(struct lm_wm *wm, struct lm_surface *surface)
{
    struct lm_window *all[PET_ALL], *cat = NULL;
    int n = pets(wm, all);
    for (int i = 0; i < n; i++)
        if (all[i]->surface == surface && !WIN(all[i])->pet->mouse && !WIN(all[i])->pet->hole && !WIN(all[i])->pet->disco)
            cat = all[i];
    if (!cat)
        return;
    struct wm_pet *cp = WIN(cat)->pet;
    struct lm_window *best = NULL;
    int best_d = CATCH_REACH + 1;
    for (int i = 0; i < n; i++) {
        struct wm_pet *mp = WIN(all[i])->pet;
        if (!mp->mouse || mp->quiet || mp->on != cp->on || wm->pet_held == all[i] || abs(mp->y - cp->y) > CATCH_UP)
            continue;
        int d = abs((mp->x + all[i]->width / 2) - (cp->x + cat->width / 2));
        if (d < best_d) {
            best_d = d;
            best = all[i];
        }
    }
    if (!best)
        return;
    WIN(best)->pet->quiet = true;
    score_add(wm, "mice-caught", wm->srv->config.mice_caught);
    lm_menu_caught(wm->srv, surface->resource->client, wm->srv->config.mice_caught);
    lm_wm_window_close(best);
}

/* While a cat is there: tell its program when the window tops changed (soon again while they do: a window being dragged), and keep him on his perch. */
static void pet_tick(void *data)
{
    struct lm_wm *wm = data;
    struct lm_window *all[PET_ALL];
    int n = pets(wm, all);
    uint32_t next = 120;
    bool hidden = n && !pet_shown(wm, all[0]);                  /* nobody sees them: the programs need not draw */
    if (hidden != wm->pet_hidden) {
        wm->pet_hidden = hidden;
        lm_settings_changed(wm->srv->settings);
    }
    for (int i = 0; i < n; i++) {
        struct lm_window *w = all[i];
        struct wm_pet *pet = WIN(w)->pet;
        if (pet->disco) {
            pet_put(wm, w);                                         /* (the output changed: it hangs where it should) */
            continue;
        }
        char now[sizeof(pet->ledges)];
        ledges_text(wm, pet->on, pet->lap, pet->snow, now, sizeof(now));
        if (strcmp(now, pet->ledges)) {
            memcpy(pet->ledges, now, sizeof(pet->ledges));
            lm_menu_ledges(wm->srv, w->surface->resource->client, now);
            next = 33;
        }
        pet_put(wm, w);
        if (pet->mail_uid && !hidden && (pet->mail_left -= (int32_t)next) <= 0)
            pet_mail_drop(wm, w);
        if (pet->mood == LM_PET_MOOD_WATCH && !hidden && (pet->watch_left -= (int32_t)next) <= 0)
            pet_mood(wm, w, LM_PET_MOOD_NONE, 0);
        ball_send(wm, w, all, n);
        if (pet->ptr_dirty && wm->pet_held != w)
            pet_pointer_send(wm, w, lm_now_msec32());
        crowd_send(wm, w, all, n);
    }
    if (count_props(wm, true) && wm->grab_kind == GRAB_NONE) {
        int at = lm_wm_tom_bowl(wm);
        if (at != wm->bowl_x) {
            wm->bowl_x = at;
            lm_settings_changed(wm->srv->settings);
        }
    }
    if (count_props(wm, false) && wm->grab_kind == GRAB_NONE) {                /* a gadget came, went or was put elsewhere: the tree may have to move */
        int at = lm_wm_tom_tree(wm);
        if (at != wm->tree_x) {
            wm->tree_x = at;
            lm_settings_changed(wm->srv->settings);
        }
    }
    hunt_step(wm);
    nap_step(wm, all, n);
    if (n && wm->pet_timer)                                     /* (pet_map starts it again) */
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
        if (wm->srv->config.tom || pet_any(wm))                 /* (nobody else asks) */
            lm_settings_changed(wm->srv->settings);
    }
}

void lm_wm_tail_surface(struct lm_wm *wm, struct lm_surface *surface, const char *list)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (w->surface != surface || !win_is_pet(w) || win_is_mouse(w) || !pet_of(w))
            continue;
        struct wm_pet *pet = WIN(w)->pet;
        int x, y, rw, rh, used;
        pet->ntail = 0;
        while (pet->ntail < LM_PET_TAIL_MAX && sscanf(list, "%d,%d,%d,%d%n", &x, &y, &rw, &rh, &used) == 4) {
            list += used;
            if (*list == ';')
                list++;
            if (rw > 0 && rh > 0 && rw <= 4096 && rh <= 4096 && abs(x) <= 4096 && abs(y) <= 4096) {
                int32_t *r = pet->tail[pet->ntail++];
                r[0] = x; r[1] = y; r[2] = rw; r[3] = rh;
            }
        }
    }
}

void lm_wm_perch_surface(struct lm_wm *wm, struct lm_surface *surface, int32_t on)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link)
        if (w->surface == surface && win_is_pet(w) && pet_of(w))
            WIN(w)->pet->on_next = LM_MAX(on, 0);
}

bool pet_place(struct lm_wm *wm, struct lm_surface *surface, int32_t x, int32_t y)
{
    struct lm_window *w;
    lm_list_for_each(w, &wm->windows, link) {
        if (w->surface != surface || !win_is_pet(w))
            continue;
        struct wm_pet *pet = pet_of(w);
        if (!pet || wm->pet_held == w)
            return true;                                            /* (the user carries him: the compositor says where) */
        if (pet->mouse && x <= LM_MOUSE_GONE_X) {                   /* "I am gone": the mouse is out of the world; it ends next */
            pet->escaped = true;
            return true;
        }
        pet->placed = true;
        bool hang = pet->on_next == LM_PET_HANG;
        if (hang != pet->hang) {
            pet->hang = hang;
            damage_frame(wm, w);
        }
        pet->on = hang ? 0 : pet->on_next;
        pet->x = LM_CLAMP(x, -100000, 100000);
        pet->y = LM_CLAMP(y, -4000, 4000);                         /* (climbing a tall window's side he is far below its top) */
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
    struct wm_pet *pet = pet_of(w);
    if (pet) {
        w->mapped = false;                                      /* (not to be counted itself) */
        pet->mouse = win_is_mouse(w);
        pet->born_ms = lm_now_msec32();
        pet->bowl = win_is_bowl(w);
        pet->snow = win_is_snow(w);
        pet->tree = win_is_tree(w) || pet->bowl || pet->snow;
        pet->hole = win_is_hole(w) || pet->tree;
        pet->disco = win_is_disco(w);
        if (pet->disco)
            pet->placed = true;                                 /* (it is placed by the compositor alone) */
        pet->refused = pet->disco ? count_discos(wm) >= 1 : pet->snow ? count_snows(wm) >= 1 : pet->tree ? count_props(wm, pet->bowl) >= 1 : pet->hole ? count_holes(wm) >= 1 : pet->mouse ? count_kind(wm, true) >= MOUSE_MAX : !pet_room(wm);
        w->mapped = true;
        if (pet->refused)
            lm_wm_window_close(w);
        pet->ledges[0] = 0;                                     /* (told again: the program may have missed them) */
        pet->own = lm_settings_client_allowed(wm->srv, w->surface->resource->client);
    }
    pet_put(wm, w);
    struct lm_window *c, *under = NULL;                         /* (in the window list, over the cats that were there; what else he is painted over is pet_scene's business) */
    lm_list_for_each(c, &wm->windows, link) {
        if (c == w)
            continue;
        if (!win_is_desktop(c) && !win_is_gadget(c) && !win_is_pet(c))
            break;
        if (pet && (pet->hole || pet->disco) && win_is_pet(c))              /* (the hole and the ball are under every cat and mouse) */
            break;
        under = c;
    }
    lm_list_remove(&w->link);
    lm_list_insert(under ? &under->link : &wm->windows, &w->link);
    update_outputs(wm, w);
    damage_frame(wm, w);
    refresh_pointer(wm);
    if (wm->pet_timer || (wm->pet_timer = lm_loop_add_timer(wm->srv->loop, pet_tick, wm)))
        lm_timer_arm_ms(wm->pet_timer, 120, 0);
}

void pet_gone(struct lm_wm *wm, struct lm_window *w)
{
    if (wm->pet_held == w)
        pet_release(wm);
    struct wm_pet *pet = win_is_pet(w) ? WIN(w)->pet : NULL;
    if (pet && pet->mouse && !pet->refused) {
        if (pet->escaped && !pet->quiet && lm_now_msec32() - pet->born_ms >= 2000)
            score_add(wm, "mice-away", wm->srv->config.mice_away);   /* it ran off the screen on its own: it got away */
        wm->hunt_at = lm_now_msec32() + hunt_gap();
    }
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

void pet_finish(struct lm_wm *wm)
{
    pet_release(wm);
    pet_stop(wm);
    if (wm->pet_timer) {
        lm_timer_destroy(wm->pet_timer);
        wm->pet_timer = NULL;
    }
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
        pet_close_all(wm);                                      /* those started by hand or by "Another Tom" too */
        return;
    }
    if (!pet_alive(wm))
        pet_spawn_command(wm, &wm->pet_pid);
}
