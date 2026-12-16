#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "list.h"
#include "log.h"
#include "protocol.h"
#include "seat.h"
#include "settings.h"
#include "surface.h"
#include "wm.h"

struct mbind {
    struct lm_list link;                /* in lm_menu.binds */
    struct lm_menu *menu;               /* NULL once the compositor is going away */
    struct lm_resource *res;
    bool allowed;
};

struct lm_menu {
    struct lm_server *srv;
    struct lm_global *global;
    struct lm_list binds;
    struct mbind *active;               /* the object whose menu is showing */
};

static void bind_destroy(struct lm_resource *res)
{
    struct mbind *b = res->data;
    if (!b)
        return;
    if (b->menu && b->menu->active == b) {                      /* the program went away: its menu goes, too */
        b->menu->active = NULL;
        if (b->menu->srv->wm)
            lm_wm_menu_cancel(b->menu->srv->wm);
    }
    lm_list_remove(&b->link);
    free(b);
    res->data = NULL;
}

static void req_destroy(struct lm_resource *res, const union lm_arg *args)
{
    (void)args;
    lm_resource_destroy(res);
}

static void req_popup(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    if (!b)
        return;
    struct lm_menu *m = b->menu;
    if (m && m->active) {                                       /* the older menu is replaced */
        struct mbind *old = m->active;
        m->active = NULL;
        if (m->srv->wm)
            lm_wm_menu_cancel(m->srv->wm);
        lm_resource_post(old->res, LM_MELLAGUI_MENU_V1_EVT_CLOSED);
    }
    char text[LM_MENU_MAX * 48 + 8];
    char labels[LM_MENU_MAX][48];
    const char *ptrs[LM_MENU_MAX];
    int n = 0;
    snprintf(text, sizeof(text), "%s", args[0].s ? args[0].s : "");
    for (char *save = NULL, *line = strtok_r(text, "\n", &save); line && n < LM_MENU_MAX; line = strtok_r(NULL, "\n", &save)) {
        snprintf(labels[n], sizeof(labels[n]), "%s", line);
        ptrs[n] = labels[n];
        n++;
    }
    if (!m || !b->allowed || !m->srv->wm || n == 0 || !lm_wm_menu_popup(m->srv->wm, ptrs, n)) {
        lm_resource_post(res, LM_MELLAGUI_MENU_V1_EVT_CLOSED);
        return;
    }
    m->active = b;
}

static void req_warp(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    if (!b || !b->allowed || !b->menu || !b->menu->srv->seat)
        return;
    lm_seat_pointer_warp_local(b->menu->srv->seat, res->client, args[0].i, args[1].i);
}

/* A program that is asked to show something by another one (the second `mellagui-view PATH` hands the path to the first and ends) brings its own window
 * forward: no token is needed, only MellaGUI's own programs may, and only for their own surface. */
static void req_raise(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_activate_surface(b->menu->srv->wm, s);
}

static void req_place(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_place_surface(b->menu->srv->wm, s, args[1].i, args[2].i);
}

static void req_perch(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_perch_surface(b->menu->srv->wm, s, args[1].i);
}

static void req_catch(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_catch_surface(b->menu->srv->wm, s);
}

static void req_tail(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_tail_surface(b->menu->srv->wm, s, args[1].s ? args[1].s : "");
}

static void req_envelope(struct lm_resource *res, const union lm_arg *args)
{
    struct mbind *b = res->data;
    struct lm_surface *s = args[0].r ? lm_surface_from_resource(args[0].r) : NULL;
    if (!b || !b->allowed || !b->menu || !s || !b->menu->srv->wm || args[0].r->client != res->client)
        return;
    lm_wm_envelope_surface(b->menu->srv->wm, s, args[1].i, args[2].i, args[3].i, args[4].i);
}

static const lm_request_fn handlers[] = {
    [LM_MELLAGUI_MENU_V1_REQ_DESTROY] = req_destroy,
    [LM_MELLAGUI_MENU_V1_REQ_POPUP] = req_popup,
    [LM_MELLAGUI_MENU_V1_REQ_WARP] = req_warp,
    [LM_MELLAGUI_MENU_V1_REQ_RAISE] = req_raise,
    [LM_MELLAGUI_MENU_V1_REQ_PLACE] = req_place,
    [LM_MELLAGUI_MENU_V1_REQ_PERCH] = req_perch,
    [LM_MELLAGUI_MENU_V1_REQ_CATCH] = req_catch,
    [LM_MELLAGUI_MENU_V1_REQ_TAIL] = req_tail,
    [LM_MELLAGUI_MENU_V1_REQ_ENVELOPE] = req_envelope,
};

static void menu_bind(struct lm_client *client, void *data, uint32_t version, uint32_t id)
{
    struct lm_menu *m = data;
    struct mbind *b = calloc(1, sizeof(*b));
    if (!b) {
        lm_client_post_no_memory(client);
        return;
    }
    b->menu = m;
    b->allowed = lm_settings_client_allowed(m->srv, client);
    if (!b->allowed)
        lm_warn("menu: client pid %d is not one of MellaGUI's programs, its menus stay closed", (int)client->pid);
    lm_list_append(&m->binds, &b->link);
    b->res = lm_resource_create(client, id, &lm_mellagui_menu_v1_interface, version, handlers, b, bind_destroy);
    if (!b->res) {
        lm_list_remove(&b->link);
        free(b);
    }
}

struct lm_menu *lm_menu_create(struct lm_server *srv)
{
    struct lm_menu *m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    m->srv = srv;
    lm_list_init(&m->binds);
    m->global = lm_global_create(srv, &lm_mellagui_menu_v1_interface, LM_MELLAGUI_MENU_V1_VERSION, menu_bind, m);
    if (!m->global) {
        free(m);
        return NULL;
    }
    return m;
}

void lm_menu_destroy(struct lm_menu *m)
{
    if (!m)
        return;
    struct mbind *b, *btmp;
    lm_list_for_each_safe(b, btmp, &m->binds, link) {         /* (their clients go later: off the list, which is freed here) */
        b->menu = NULL;
        lm_list_remove(&b->link);
    }
    if (m->global)
        lm_global_destroy(m->global);
    free(m);
}

void lm_menu_chosen(struct lm_server *srv, int index)
{
    struct lm_menu *m = srv->menu;
    if (!m || !m->active)
        return;
    struct mbind *b = m->active;
    m->active = NULL;
    lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_CHOSEN, (int32_t)index);
}

void lm_menu_closed(struct lm_server *srv)
{
    struct lm_menu *m = srv->menu;
    if (!m || !m->active)
        return;
    struct mbind *b = m->active;
    m->active = NULL;
    lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_CLOSED);
}

void lm_menu_ledges(struct lm_server *srv, struct lm_client *client, const char *list)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 3)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_LEDGES, list);
}

void lm_menu_held(struct lm_server *srv, struct lm_client *client, bool on, int32_t x, int32_t y)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 3)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_HELD, (int32_t)on, x, y);
}

void lm_menu_grip(struct lm_server *srv, struct lm_client *client, int32_t how)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 7)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_GRIP, how);
}

void lm_menu_mail(struct lm_server *srv, struct lm_client *client, int32_t rgb)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 8)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_MAIL, rgb);
}

static void post_two(struct lm_server *srv, struct lm_client *client, uint32_t event, int32_t a, int32_t b2)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 9)
            lm_resource_post(b->res, event, a, b2);
}

void lm_menu_mood(struct lm_server *srv, struct lm_client *client, int32_t kind, int32_t id)
{
    post_two(srv, client, LM_MELLAGUI_MENU_V1_EVT_MOOD, kind, id);
}

void lm_menu_ball(struct lm_server *srv, struct lm_client *client, int32_t x, int32_t z)
{
    post_two(srv, client, LM_MELLAGUI_MENU_V1_EVT_BALL, x, z);
}

void lm_menu_pointer(struct lm_server *srv, struct lm_client *client, int32_t x, int32_t y, bool over)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 4)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_POINTER, x, y, (int32_t)over);
}

void lm_menu_crowd(struct lm_server *srv, struct lm_client *client, const char *list)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 5)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_CROWD, list);
}

void lm_menu_look(struct lm_server *srv, uint32_t generation)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->version >= 6)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_LOOK, generation);
}

void lm_menu_caught(struct lm_server *srv, struct lm_client *client, int32_t count)
{
    struct lm_menu *m = srv->menu;
    if (!m)
        return;
    struct mbind *b;
    lm_list_for_each(b, &m->binds, link)
        if (b->allowed && b->res->client == client && b->res->version >= 5)
            lm_resource_post(b->res, LM_MELLAGUI_MENU_V1_EVT_CAUGHT, (int32_t)count);
}
