/* vecdoc.c - see vecdoc.h */
#include "vecdoc.h"
#include "deflate.h"
#include "img.h"
#include "vectext.h"
#include "vecbool.h"
#include "../src/lang.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define KAPPA 0.5522847498307936            /* of a quarter circle drawn with one cubic */
#define MAX_FLAT 2000000

/* ---- the objects ------------------------------------------------------------------------------------------------------------ */

struct vd_doc *vd_doc_new(int w, int h)
{
    struct vd_doc *d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    d->w = w < 1 ? 1 : w > VD_MAX_PAGE ? VD_MAX_PAGE : w;
    d->h = h < 1 ? 1 : h > VD_MAX_PAGE ? VD_MAX_PAGE : h;
    d->bg = 0xffffffffu;
    d->next_group = 1;
    d->nlayer = 1;
    snprintf(d->layer[0].name, sizeof(d->layer[0].name), tr("Layer 1"));
    return d;
}

struct vd_obj *vd_obj_new(void)
{
    struct vd_obj *o = calloc(1, sizeof(*o));
    if (!o)
        return NULL;
    o->stroke = 0xff000000u;
    o->width = 2;
    o->opacity = 1;
    o->round = true;
    return o;
}

void vd_clear_path(struct vd_obj *o)
{
    for (int i = 0; i < o->nsub; i++)
        free(o->sub[i].node);
    free(o->sub);
    o->sub = NULL;
    o->nsub = 0;
}

void vd_obj_free(struct vd_obj *o)
{
    if (!o)
        return;
    vd_clear_path(o);
    free(o->text);
    vd_image_unref(o->img);
    free(o);
}

struct vd_obj *vd_obj_copy(const struct vd_obj *o)
{
    struct vd_obj *c = malloc(sizeof(*c));
    if (!c)
        return NULL;
    *c = *o;
    if (o->text) {
        c->text = malloc(sizeof(*c->text));
        if (!c->text) {
            free(c);
            return NULL;
        }
        *c->text = *o->text;
    }
    if (c->img)
        c->img->ref++;
    c->sub = o->nsub ? calloc((size_t)o->nsub, sizeof(*c->sub)) : NULL;
    if (o->nsub && !c->sub) {
        vd_image_unref(c->img);
        free(c->text);
        free(c);
        return NULL;
    }
    for (int i = 0; i < o->nsub; i++) {
        struct vd_sub *s = &c->sub[i];
        *s = o->sub[i];
        s->cap = s->n;
        s->node = s->n ? malloc((size_t)s->n * sizeof(*s->node)) : NULL;
        if (s->n && !s->node) {
            c->nsub = i;
            vd_obj_free(c);
            return NULL;
        }
        if (s->n)
            memcpy(s->node, o->sub[i].node, (size_t)s->n * sizeof(*s->node));
    }
    return c;
}

bool vd_add(struct vd_doc *d, struct vd_obj *o)
{
    if (!o)
        return false;
    if (d->n == d->cap) {
        int cap = d->cap ? d->cap * 2 : 32;
        struct vd_obj **g = d->n < VD_MAX_OBJS ? realloc(d->obj, (size_t)cap * sizeof(*g)) : NULL;
        if (!g) {
            vd_obj_free(o);
            return false;
        }
        d->obj = g;
        d->cap = cap;
    }
    o->layer = o->layer < 0 ? 0 : o->layer >= d->nlayer ? d->nlayer - 1 : o->layer;
    int at = d->n;
    while (at && d->obj[at - 1]->layer > o->layer)
        at--;
    memmove(d->obj + at + 1, d->obj + at, (size_t)(d->n - at) * sizeof(*d->obj));
    d->obj[at] = o;
    d->n++;
    return true;
}

void vd_remove(struct vd_doc *d, int i)
{
    if (i < 0 || i >= d->n)
        return;
    vd_obj_free(d->obj[i]);
    memmove(d->obj + i, d->obj + i + 1, (size_t)(d->n - i - 1) * sizeof(*d->obj));
    d->n--;
}

void vd_doc_free(struct vd_doc *d)
{
    if (!d)
        return;
    for (int i = 0; i < d->n; i++)
        vd_obj_free(d->obj[i]);
    free(d->obj);
    free(d);
}

struct vd_doc *vd_doc_copy(const struct vd_doc *d)
{
    struct vd_doc *c = vd_doc_new(d->w, d->h);
    if (!c)
        return NULL;
    c->bg = d->bg;
    c->next_group = d->next_group;
    c->nguide = d->nguide;
    memcpy(c->guide, d->guide, sizeof(c->guide));
    c->nlayer = d->nlayer;
    c->active = d->active;
    memcpy(c->layer, d->layer, sizeof(c->layer));
    for (int i = 0; i < d->n; i++)
        if (!vd_add(c, vd_obj_copy(d->obj[i]))) {
            vd_doc_free(c);
            return NULL;
        }
    return c;
}

struct vd_sub *vd_sub_add(struct vd_obj *o)
{
    struct vd_sub *g = o->nsub < 10000 ? realloc(o->sub, (size_t)(o->nsub + 1) * sizeof(*g)) : NULL;
    if (!g)
        return NULL;
    o->sub = g;
    struct vd_sub *s = &o->sub[o->nsub++];
    memset(s, 0, sizeof(*s));
    return s;
}

bool vd_node_insert(struct vd_sub *s, int at, const struct vd_node *n)
{
    if (at < 0 || at > s->n || s->n >= VD_MAX_NODES)
        return false;
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 8;
        struct vd_node *g = realloc(s->node, (size_t)cap * sizeof(*g));
        if (!g)
            return false;
        s->node = g;
        s->cap = cap;
    }
    memmove(s->node + at + 1, s->node + at, (size_t)(s->n - at) * sizeof(*s->node));
    s->node[at] = *n;
    s->n++;
    return true;
}

bool vd_node_add(struct vd_sub *s, double x, double y)
{
    struct vd_node n = { { x, y }, { x, y }, { x, y }, false };
    return vd_node_insert(s, s->n, &n);
}

void vd_node_remove(struct vd_sub *s, int i)
{
    if (i < 0 || i >= s->n)
        return;
    memmove(s->node + i, s->node + i + 1, (size_t)(s->n - i - 1) * sizeof(*s->node));
    s->n--;
}

static struct vd_pt mix(struct vd_pt a, struct vd_pt b, double t)
{
    return (struct vd_pt){ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t };
}

static bool same(struct vd_pt a, struct vd_pt b) { return fabs(a.x - b.x) < 1e-9 && fabs(a.y - b.y) < 1e-9; }

static int seg_count(const struct vd_sub *s) { return s->n < 2 ? 0 : s->closed ? s->n : s->n - 1; }

int vd_split(struct vd_sub *s, int seg, double t)
{
    if (seg < 0 || seg >= seg_count(s))
        return -1;
    int j = (seg + 1) % s->n;
    struct vd_node *a = &s->node[seg], *b = &s->node[j], n;
    bool straight = same(a->out, a->p) && same(b->in, b->p);
    struct vd_pt p01 = mix(a->p, a->out, t), p12 = mix(a->out, b->in, t), p23 = mix(b->in, b->p, t);
    struct vd_pt q0 = mix(p01, p12, t), q1 = mix(p12, p23, t);
    n.p = straight ? mix(a->p, b->p, t) : mix(q0, q1, t);
    n.in = straight ? n.p : q0;
    n.out = straight ? n.p : q1;
    n.smooth = !straight;
    if (!straight) {
        a->out = p01;
        b->in = p23;
    }
    return vd_node_insert(s, seg + 1, &n) ? seg + 1 : -1;
}

void vd_toggle_smooth(struct vd_sub *s, int i)
{
    if (i < 0 || i >= s->n)
        return;
    struct vd_node *n = &s->node[i];
    if (n->smooth) {
        n->smooth = false;
        n->in = n->out = n->p;
        return;
    }
    bool has_prev = s->closed || i > 0, has_next = s->closed || i < s->n - 1;
    struct vd_pt prev = has_prev ? s->node[(i + s->n - 1) % s->n].p : n->p;
    struct vd_pt next = has_next ? s->node[(i + 1) % s->n].p : n->p;
    double dx = next.x - prev.x, dy = next.y - prev.y, len = hypot(dx, dy);
    if (len < 1e-9)
        return;
    dx /= len;
    dy /= len;
    double li = hypot(n->p.x - prev.x, n->p.y - prev.y) / 3, lo = hypot(next.x - n->p.x, next.y - n->p.y) / 3;
    n->in = (struct vd_pt){ n->p.x - dx * li, n->p.y - dy * li };
    n->out = (struct vd_pt){ n->p.x + dx * lo, n->p.y + dy * lo };
    n->smooth = true;
}

/* ---- shapes ----------------------------------------------------------------------------------------------------------------- */

static void node3(struct vd_sub *s, double x, double y, double ix, double iy, double ox, double oy, bool smooth)
{
    struct vd_node n = { { x, y }, { ix, iy }, { ox, oy }, smooth };
    vd_node_insert(s, s->n, &n);
}

static struct vd_sub *one_sub(struct vd_obj **o)
{
    *o = vd_obj_new();
    struct vd_sub *s = *o ? vd_sub_add(*o) : NULL;
    if (!s) {
        vd_obj_free(*o);
        *o = NULL;
    }
    return s;
}

static void rect_sub(struct vd_sub *s, double x, double y, double w, double h, double rx, double ry)
{
    s->closed = true;
    if (rx > w / 2)
        rx = w / 2;
    if (ry > h / 2)
        ry = h / 2;
    if (rx <= 0 || ry <= 0) {
        vd_node_add(s, x, y);
        vd_node_add(s, x + w, y);
        vd_node_add(s, x + w, y + h);
        vd_node_add(s, x, y + h);
        return;
    }
    double kx = rx * KAPPA, ky = ry * KAPPA, r = x + w, b = y + h;
    node3(s, x + rx, y, x + rx - kx, y, x + rx, y, false);
    node3(s, r - rx, y, r - rx, y, r - rx + kx, y, false);
    node3(s, r, y + ry, r, y + ry - ky, r, y + ry, false);
    node3(s, r, b - ry, r, b - ry, r, b - ry + ky, false);
    node3(s, r - rx, b, r - rx + kx, b, r - rx, b, false);
    node3(s, x + rx, b, x + rx, b, x + rx - kx, b, false);
    node3(s, x, b - ry, x, b - ry + ky, x, b - ry, false);
    node3(s, x, y + ry, x, y + ry, x, y + ry - ky, false);
}

static void ellipse_sub(struct vd_sub *s, double cx, double cy, double rx, double ry)
{
    double kx = rx * KAPPA, ky = ry * KAPPA;
    s->closed = true;
    node3(s, cx + rx, cy, cx + rx, cy - ky, cx + rx, cy + ky, true);
    node3(s, cx, cy + ry, cx + kx, cy + ry, cx - kx, cy + ry, true);
    node3(s, cx - rx, cy, cx - rx, cy + ky, cx - rx, cy - ky, true);
    node3(s, cx, cy - ry, cx - kx, cy - ry, cx + kx, cy - ry, true);
}

struct vd_obj *vd_rect(double x, double y, double w, double h, double r)
{
    struct vd_obj *o;
    struct vd_sub *s = one_sub(&o);
    if (s)
        rect_sub(s, x, y, w, h, r, r);
    if (o && r <= 0)
        o->round = false;
    return o;
}

struct vd_obj *vd_ellipse(double cx, double cy, double rx, double ry)
{
    struct vd_obj *o;
    struct vd_sub *s = one_sub(&o);
    if (s)
        ellipse_sub(s, cx, cy, rx, ry);
    return o;
}

struct vd_obj *vd_line(double x0, double y0, double x1, double y1)
{
    struct vd_obj *o;
    struct vd_sub *s = one_sub(&o);
    if (s) {
        vd_node_add(s, x0, y0);
        vd_node_add(s, x1, y1);
    }
    return o;
}

struct vd_obj *vd_polygon(double cx, double cy, double r, double angle, int sides, bool star, double inner)
{
    struct vd_obj *o;
    struct vd_sub *s = one_sub(&o);
    if (!s)
        return NULL;
    sides = sides < 3 ? 3 : sides > 100 ? 100 : sides;
    int n = star ? sides * 2 : sides;
    s->closed = true;
    for (int i = 0; i < n; i++) {
        double a = angle + 2 * M_PI * i / n, k = star && i % 2 ? r * inner : r;
        vd_node_add(s, cx + cos(a) * k, cy + sin(a) * k);
    }
    o->round = false;
    return o;
}

static double seg_dist(struct vd_pt p, struct vd_pt a, struct vd_pt b, double *tt)
{
    double dx = b.x - a.x, dy = b.y - a.y, l = dx * dx + dy * dy;
    double t = l > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / l : 0;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    if (tt)
        *tt = t;
    return hypot(p.x - a.x - dx * t, p.y - a.y - dy * t);
}

/* Ramer-Douglas-Peucker: keep[] marks the points that stay (a stack of ranges, no recursion). */
static void thin(const struct vd_pt *pt, int n, double tol, bool *keep)
{
    int *stack = malloc((size_t)n * 2 * sizeof(int)), top = 0;
    keep[0] = keep[n - 1] = true;
    if (!stack) {
        for (int i = 0; i < n; i++)
            keep[i] = true;
        return;
    }
    stack[top++] = 0;
    stack[top++] = n - 1;
    while (top) {
        int b = stack[--top], a = stack[--top], at = -1;
        double far = tol;
        for (int i = a + 1; i < b; i++) {
            double dist = seg_dist(pt[i], pt[a], pt[b], NULL);
            if (dist > far) {
                far = dist;
                at = i;
            }
        }
        if (at < 0)
            continue;
        keep[at] = true;
        /* every split adds one range to the stack: at most n of them at a time */
        stack[top++] = a;
        stack[top++] = at;
        stack[top++] = at;
        stack[top++] = b;
    }
    free(stack);
}

struct vd_obj *vd_freehand(const struct vd_pt *pt, int n, double tol)
{
    if (n < 2 || n > VD_MAX_NODES)
        return NULL;
    bool *keep = calloc((size_t)n, sizeof(*keep));
    struct vd_obj *o;
    struct vd_sub *s = one_sub(&o);
    if (!keep || !s) {
        free(keep);
        vd_obj_free(o);
        return NULL;
    }
    thin(pt, n, tol, keep);
    for (int i = 0; i < n; i++)
        if (keep[i])
            vd_node_add(s, pt[i].x, pt[i].y);
    free(keep);
    /* a line that ends where it began is closed */
    if (s->n > 3 && hypot(s->node[0].p.x - s->node[s->n - 1].p.x, s->node[0].p.y - s->node[s->n - 1].p.y) <= tol * 3) {
        vd_node_remove(s, s->n - 1);
        s->closed = true;
    }
    for (int i = 0; i < s->n; i++) {
        if (!s->closed && (i == 0 || i == s->n - 1))
            continue;
        struct vd_pt p = s->node[i].p, a = s->node[(i + s->n - 1) % s->n].p, b = s->node[(i + 1) % s->n].p;
        double ux = p.x - a.x, uy = p.y - a.y, vx = b.x - p.x, vy = b.y - p.y;
        if (ux * vx + uy * vy > 0)                  /* a sharp turn stays a corner */
            vd_toggle_smooth(s, i);
    }
    return o;
}

/* ---- flattening ------------------------------------------------------------------------------------------------------------- */

struct poly {
    struct vd_pt *pt;
    int n, cap;
};

static void poly_add(struct poly *p, double x, double y)
{
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 64;
        struct vd_pt *g = p->n < MAX_FLAT ? realloc(p->pt, (size_t)cap * sizeof(*g)) : NULL;
        if (!g)
            return;
        p->pt = g;
        p->cap = cap;
    }
    p->pt[p->n++] = (struct vd_pt){ x, y };
}

/* How many straight pieces keep a cubic within `tol`. */
static int cubic_steps(struct vd_pt p0, struct vd_pt p1, struct vd_pt p2, struct vd_pt p3, double tol)
{
    double ax = p0.x - 2 * p1.x + p2.x, ay = p0.y - 2 * p1.y + p2.y, bx = p1.x - 2 * p2.x + p3.x, by = p1.y - 2 * p2.y + p3.y;
    double m = fmax(hypot(ax, ay), hypot(bx, by));
    double k = ceil(sqrt(0.75 * m / (tol > 0 ? tol : 0.25)));
    return !(k >= 1) ? 1 : k > 500 ? 500 : (int)k;
}

static struct vd_pt cubic_at(struct vd_pt p0, struct vd_pt p1, struct vd_pt p2, struct vd_pt p3, double t)
{
    double u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
    return (struct vd_pt){ a * p0.x + b * p1.x + c * p2.x + d * p3.x, a * p0.y + b * p1.y + c * p2.y + d * p3.y };
}

/* The sub-path as a polyline in (ox + x * scale, oy + y * scale); a closed one does not repeat its first point. */
static void flatten(const struct vd_sub *s, double scale, double ox, double oy, double tol, struct poly *out)
{
    out->n = 0;
    if (!s->n)
        return;
    poly_add(out, ox + s->node[0].p.x * scale, oy + s->node[0].p.y * scale);
    for (int i = 0; i < seg_count(s); i++) {
        const struct vd_node *a = &s->node[i], *b = &s->node[(i + 1) % s->n];
        struct vd_pt p0 = { ox + a->p.x * scale, oy + a->p.y * scale }, p1 = { ox + a->out.x * scale, oy + a->out.y * scale };
        struct vd_pt p2 = { ox + b->in.x * scale, oy + b->in.y * scale }, p3 = { ox + b->p.x * scale, oy + b->p.y * scale };
        int k = same(a->out, a->p) && same(b->in, b->p) ? 1 : cubic_steps(p0, p1, p2, p3, tol);
        for (int j = 1; j <= k; j++) {
            struct vd_pt p = cubic_at(p0, p1, p2, p3, (double)j / k);
            if (fabs(p.x - out->pt[out->n - 1].x) > 1e-7 || fabs(p.y - out->pt[out->n - 1].y) > 1e-7)
                poly_add(out, p.x, p.y);
        }
    }
    if (s->closed && out->n > 1 && hypot(out->pt[0].x - out->pt[out->n - 1].x, out->pt[0].y - out->pt[out->n - 1].y) < 1e-6)
        out->n--;
}

static struct vd_mat mul(struct vd_mat m, struct vd_mat n)       /* n first, then m */
{
    return (struct vd_mat){ m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d, m.b * n.c + m.d * n.d,
                            m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f };
}

/* The outline of a kept rectangle from what it is made of. */
static void rr_build(struct vd_obj *o)
{
    vd_clear_path(o);
    struct vd_sub *s = vd_sub_add(o);
    if (!s)
        return;
    rect_sub(s, 0, 0, o->rr.w, o->rr.h, o->rr.r, o->rr.r);
    const struct vd_mat *m = &o->rr.m;
    for (int i = 0; i < s->n; i++) {
        struct vd_pt *p[3] = { &s->node[i].p, &s->node[i].in, &s->node[i].out };
        for (int k = 0; k < 3; k++)
            *p[k] = (struct vd_pt){ m->a * p[k]->x + m->c * p[k]->y + m->e, m->b * p[k]->x + m->d * p[k]->y + m->f };
    }
}

/* Stretching goes into the sides, so that the corners stay round; a skew stays in the matrix. */
static void rr_move(struct vd_obj *o, struct vd_mat by)
{
    struct vd_rrect *r = &o->rr;
    r->m = mul(by, r->m);
    double sx = hypot(r->m.a, r->m.b), sy = hypot(r->m.c, r->m.d);
    if (sx > 1e-9 && sy > 1e-9 && fabs(r->m.a * r->m.c + r->m.b * r->m.d) <= 1e-6 * sx * sy) {
        r->w *= sx;
        r->h *= sy;
        r->r *= fmin(sx, sy);
        r->m.a /= sx;
        r->m.b /= sx;
        r->m.c /= sy;
        r->m.d /= sy;
    }
    rr_build(o);
}

struct vd_obj *vd_rrect_make(double x, double y, double w, double h, double r)
{
    struct vd_obj *o = vd_obj_new();
    if (!o)
        return NULL;
    o->rr = (struct vd_rrect){ true, w, h, fmin(fmax(r, 0), fmin(w, h) / 2), { 1, 0, 0, 1, x, y } };
    o->round = r > 0;
    rr_build(o);
    if (!o->nsub) {
        vd_obj_free(o);
        return NULL;
    }
    return o;
}

void vd_rrect_radius(struct vd_obj *o, double r)
{
    if (!o->rr.on)
        return;
    o->rr.r = fmin(fmax(r, 0), fmin(o->rr.w, o->rr.h) / 2);
    if (o->rr.r > 0)
        o->round = true;
    rr_build(o);
}

void vd_image_unref(struct vd_image *im)
{
    if (!im || --im->ref > 0)
        return;
    free(im->px);
    free(im->file);
    free(im);
}

struct vd_image *vd_image_new(const uint8_t *file, size_t len, const char **why)
{
    bool png = len > 8 && !memcmp(file, "\x89PNG", 4), jpg = len > 4 && file[0] == 0xff && file[1] == 0xd8;
    *why = tr("Only PNG and JPEG pictures can be placed");
    if (!png && !jpg)
        return NULL;
    *why = tr("The picture is too big");
    if (len > 24u << 20)
        return NULL;
    struct lm_image dec = { 0 };
    char err[128];
    if (lm_img_decode_alpha(file, len, &dec, err, sizeof(err)) != 0 || dec.w < 1 || dec.h < 1) {
        *why = tr("The picture cannot be read");
        return NULL;
    }
    struct vd_image *im = (long long)dec.w * dec.h <= 40000000 ? calloc(1, sizeof(*im)) : NULL;
    uint8_t *copy = im ? malloc(len) : NULL;
    if (!copy) {
        free(im);
        lm_img_free(&dec);
        return NULL;
    }
    memcpy(copy, file, len);
    *im = (struct vd_image){ 1, dec.w, dec.h, dec.px, copy, len };
    return im;
}

struct vd_obj *vd_image_obj(struct vd_image *im, double x, double y, double w, double h)
{
    struct vd_obj *o = im ? vd_rect(x, y, w, h, 0) : NULL;
    if (!o) {
        vd_image_unref(im);
        return NULL;
    }
    o->img = im;
    o->im = (struct vd_mat){ w / im->w, 0, 0, h / im->h, x, y };
    o->stroke = 0;
    return o;
}

bool vd_image_colour(const struct vd_obj *o, double x, double y, uint32_t *c)
{
    const struct vd_mat *m = &o->im;
    double det = m->a * m->d - m->b * m->c;
    if (!o->img || !(fabs(det) > 1e-12))
        return false;
    double u = (m->d * (x - m->e) - m->c * (y - m->f)) / det, v = (m->a * (y - m->f) - m->b * (x - m->e)) / det;
    if (!(u >= 0 && v >= 0 && u < o->img->w && v < o->img->h))
        return false;
    *c = o->img->px[(size_t)v * (size_t)o->img->w + (size_t)u];
    return true;
}

void vd_transform(struct vd_obj *o, struct vd_mat m)
{
    if (o->text)
        o->text->m = mul(m, o->text->m);
    if (o->grad.type)
        o->grad.m = mul(m, o->grad.m);
    if (o->sgrad.type)
        o->sgrad.m = mul(m, o->sgrad.m);
    if (o->img)
        o->im = mul(m, o->im);
    for (int i = 0; i < o->nsub; i++)
        for (int j = 0; j < o->sub[i].n; j++) {
            struct vd_node *n = &o->sub[i].node[j];
            struct vd_pt *p[3] = { &n->p, &n->in, &n->out };
            for (int k = 0; k < 3; k++) {
                double x = p[k]->x, y = p[k]->y;
                p[k]->x = m.a * x + m.c * y + m.e;
                p[k]->y = m.b * x + m.d * y + m.f;
            }
        }
    if (o->rr.on)
        rr_move(o, m);                                  /* (built again, in place of the points moved above) */
}

bool vd_bounds(const struct vd_obj *o, struct vd_box *b)
{
    struct poly p = { 0 };
    *b = (struct vd_box){ 1e18, 1e18, -1e18, -1e18 };
    for (int i = 0; i < o->nsub; i++) {
        flatten(&o->sub[i], 1, 0, 0, 0.1, &p);
        for (int j = 0; j < p.n; j++) {
            b->x0 = fmin(b->x0, p.pt[j].x);
            b->y0 = fmin(b->y0, p.pt[j].y);
            b->x1 = fmax(b->x1, p.pt[j].x);
            b->y1 = fmax(b->y1, p.pt[j].y);
        }
    }
    free(p.pt);
    return b->x0 <= b->x1;
}

bool vd_hit(const struct vd_obj *o, double x, double y, double tol)
{
    if (o->text) {                                      /* the space between two letters is the text too */
        struct vd_box b;
        return vd_bounds(o, &b) && x >= b.x0 - tol && x <= b.x1 + tol && y >= b.y0 - tol && y <= b.y1 + tol;
    }
    struct poly p = { 0 };
    int wind = 0, cross = 0;
    double near = 1e18, reach = tol + (o->stroke >> 24 || o->sgrad.type ? o->width / 2 : 0);
    for (int i = 0; i < o->nsub; i++) {
        flatten(&o->sub[i], 1, 0, 0, 0.2, &p);
        for (int j = 0; j < p.n; j++) {
            struct vd_pt a = p.pt[j], b = p.pt[(j + 1) % p.n];
            if (j + 1 < p.n || o->sub[i].closed)
                near = fmin(near, seg_dist((struct vd_pt){ x, y }, a, b, NULL));
            if ((a.y <= y) != (b.y <= y) && a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x) > x) {
                wind += b.y > a.y ? 1 : -1;
                cross++;
            }
        }
    }
    free(p.pt);
    return near <= reach || ((o->fill >> 24 || o->grad.type || o->img) && (o->evenodd ? cross & 1 : wind != 0));
}

bool vd_nearest(const struct vd_obj *o, double x, double y, double tol, int *sub, int *seg, double *t)
{
    double best = tol;
    bool found = false;
    for (int i = 0; i < o->nsub; i++) {
        const struct vd_sub *s = &o->sub[i];
        for (int k = 0; k < seg_count(s); k++) {
            const struct vd_node *a = &s->node[k], *b = &s->node[(k + 1) % s->n];
            struct vd_pt last = a->p;
            for (int j = 1; j <= 64; j++) {
                struct vd_pt q = cubic_at(a->p, a->out, b->in, b->p, j / 64.0);
                double u, dist = seg_dist((struct vd_pt){ x, y }, last, q, &u);
                if (dist <= best) {
                    best = dist;
                    *sub = i;
                    *seg = k;
                    *t = (j - 1 + u) / 64.0;
                    found = true;
                }
                last = q;
            }
        }
    }
    return found;
}

/* ---- painting: signed area coverage ----------------------------------------------------------------------------------------- */

struct cov {
    float *a;                   /* (w + 2) x h: the change of coverage from each pixel to the next */
    int w, h;
};

/* An edge inside 0 <= x <= w. */
static void cov_line(struct cov *c, double x0, double y0, double x1, double y1)
{
    if (y0 == y1)
        return;
    double dir = 1;
    if (y0 > y1) {
        double t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dir = -1;
    }
    double dxdy = (x1 - x0) / (y1 - y0), x = x0;
    if (y0 < 0) {
        x -= y0 * dxdy;
        y0 = 0;
    }
    if (y1 > c->h)
        y1 = c->h;
    for (int y = (int)y0; y < c->h && y < y1; y++) {
        float *row = c->a + (size_t)y * (size_t)(c->w + 2);
        double dy = fmin(y + 1.0, y1) - fmax((double)y, y0);
        double xnext = x + dxdy * dy, d = dy * dir;
        double a = fmin(x, xnext), b = fmax(x, xnext);
        a = a < 0 ? 0 : a > c->w ? c->w : a;
        b = b < 0 ? 0 : b > c->w ? c->w : b;
        int i0 = (int)a, i1 = (int)ceil(b);
        if (i1 <= i0 + 1) {
            double mid = 0.5 * (a + b) - i0;
            row[i0] += (float)(d - d * mid);
            row[i0 + 1] += (float)(d * mid);
        } else {
            double s = 1.0 / (b - a), f0 = a - i0, f1 = b - i1 + 1;
            double a0 = 0.5 * s * (1 - f0) * (1 - f0), am = 0.5 * s * f1 * f1;
            row[i0] += (float)(d * a0);
            if (i1 == i0 + 2) {
                row[i0 + 1] += (float)(d * (1 - a0 - am));
            } else {
                double a1 = s * (1.5 - f0);
                row[i0 + 1] += (float)(d * (a1 - a0));
                for (int i = i0 + 2; i < i1 - 1; i++)
                    row[i] += (float)(d * s);
                double a2 = a1 + (i1 - i0 - 3) * s;
                row[i1 - 1] += (float)(d * (1 - a2 - am));
            }
            row[i1] += (float)(d * am);
        }
        x = xnext;
    }
}

/* Any edge: what is left of the picture counts as lying on its left side, what is right of it does not count. */
static void cov_edge(struct cov *c, double x0, double y0, double x1, double y1)
{
    if (!(isfinite(x0) && isfinite(y0) && isfinite(x1) && isfinite(y1)))
        return;
    if ((y0 <= 0 && y1 <= 0) || (y0 >= c->h && y1 >= c->h))
        return;
    double cuts[4] = { 0, 1, 1, 1 };
    int n = 1;
    for (int k = 0; k < 2; k++) {
        double edge = k ? c->w : 0;
        if ((x0 - edge) * (x1 - edge) < 0)
            cuts[n++] = (edge - x0) / (x1 - x0);
    }
    if (n == 3 && cuts[1] > cuts[2]) {
        double t = cuts[1]; cuts[1] = cuts[2]; cuts[2] = t;
    }
    cuts[n] = 1;
    for (int k = 0; k < n; k++) {
        double ax = x0 + (x1 - x0) * cuts[k], ay = y0 + (y1 - y0) * cuts[k];
        double bx = x0 + (x1 - x0) * cuts[k + 1], by = y0 + (y1 - y0) * cuts[k + 1];
        ax = ax < 0 ? 0 : ax > c->w ? c->w : ax;
        bx = bx < 0 ? 0 : bx > c->w ? c->w : bx;
        cov_line(c, ax, ay, bx, by);
    }
}

/* A closed polygon, its edges all in the same sense (so that overlapping pieces of a stroke add up). */
static void cov_piece(struct cov *c, const struct vd_pt *p, int n)
{
    double area = 0;
    for (int i = 0; i < n; i++)
        area += p[i].x * p[(i + 1) % n].y - p[(i + 1) % n].x * p[i].y;
    if (fabs(area) < 1e-9)
        return;
    for (int i = 0; i < n; i++) {
        struct vd_pt a = p[i], b = p[(i + 1) % n];
        if (area > 0)
            cov_edge(c, a.x, a.y, b.x, b.y);
        else
            cov_edge(c, b.x, b.y, a.x, a.y);
    }
}

static void cov_disc(struct cov *c, struct vd_pt at, double r)
{
    struct vd_pt p[64];
    int n = (int)(r * 2) + 8;
    n = n > 64 ? 64 : n;
    if (at.x + r < 0 || at.y + r < 0 || at.x - r > c->w || at.y - r > c->h)
        return;
    for (int i = 0; i < n; i++)
        p[i] = (struct vd_pt){ at.x + cos(2 * M_PI * i / n) * r, at.y + sin(2 * M_PI * i / n) * r };
    cov_piece(c, p, n);
}

static void cov_stroke(struct cov *c, const struct vd_pt *p, int n, bool closed, double half, bool round)
{
    if (n == 1) {
        if (round)
            cov_disc(c, p[0], half);
        return;
    }
    int segs = closed ? n : n - 1;
    for (int i = 0; i < segs; i++) {
        struct vd_pt a = p[i], b = p[(i + 1) % n];
        double len = hypot(b.x - a.x, b.y - a.y);
        if (len < 1e-9)
            continue;
        double nx = -(b.y - a.y) / len * half, ny = (b.x - a.x) / len * half;
        struct vd_pt q[4] = { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
        cov_piece(c, q, 4);
    }
    for (int i = 0; i < n; i++) {
        if (!closed && (i == 0 || i == n - 1)) {
            if (round)
                cov_disc(c, p[i], half);
            continue;
        }
        struct vd_pt a = p[(i + n - 1) % n], v = p[i], b = p[(i + 1) % n];
        double l1 = hypot(v.x - a.x, v.y - a.y), l2 = hypot(b.x - v.x, b.y - v.y);
        if (l1 < 1e-9 || l2 < 1e-9)
            continue;
        double ux = (v.x - a.x) / l1, uy = (v.y - a.y) / l1, wx = (b.x - v.x) / l2, wy = (b.y - v.y) / l2;
        double cross = ux * wy - uy * wx, dot = ux * wx + uy * wy;
        if (fabs(cross) < 1e-6 && dot > 0)
            continue;                                           /* straight on: nothing to fill */
        if (round && dot < 0.95) {
            cov_disc(c, v, half);
            continue;
        }
        double s = cross > 0 ? -half : half;                    /* the outer side of the turn */
        struct vd_pt p1 = { v.x - uy * s, v.y + ux * s }, p2 = { v.x - wy * s, v.y + wx * s };
        struct vd_pt q[4] = { v, p1, p2, p2 };
        int qn = 3;
        /* the mitre point, unless it would stick out more than 4 half widths */
        if (!round && 1 + dot > 0.125 && fabs(cross) > 1e-6) {
            double t = ((p2.x - p1.x) * wy - (p2.y - p1.y) * wx) / cross;
            q[2] = (struct vd_pt){ p1.x + ux * t, p1.y + uy * t };
            q[3] = p2;
            qn = 4;
        }
        cov_piece(c, q, qn);
    }
}

/* The outline cut into the dashes of `pat` (pixels; on, off ...), each stroked as a line of its own. */
static void cov_dashed(struct cov *c, const struct vd_pt *p, int n, bool closed, double half, bool round, const double *pat, int np, double off)
{
    double total = 0;
    for (int i = 0; i < np; i++)
        total += pat[i];
    if (!(total >= 0.5) || n < 2) {
        cov_stroke(c, p, n, closed, half, round);
        return;
    }
    struct vd_pt *run = malloc((size_t)(n + 2) * sizeof(*run));
    if (!run)
        return;
    double at = fmod(off, total);
    if (at < 0)
        at += total;
    int k = 0;
    while (at >= pat[k] && at > 0) {
        at -= pat[k];
        k = (k + 1) % np;
    }
    double left = pat[k] - at;                  /* of the dash or gap begun */
    int m = 0, segs = closed ? n : n - 1;
    long steps = 0;
    if (!(k & 1))
        run[m++] = p[0];
    for (int i = 0; i < segs && steps < 1000000; i++) {
        struct vd_pt a = p[i], b = p[(i + 1) % n];
        double len = hypot(b.x - a.x, b.y - a.y), done = 0;
        while (len - done >= left && steps++ < 1000000) {
            done += left;
            struct vd_pt q = len > 0 ? (struct vd_pt){ a.x + (b.x - a.x) * done / len, a.y + (b.y - a.y) * done / len } : a;
            if (!(k & 1)) {
                run[m++] = q;
                cov_stroke(c, run, m, false, half, round);
                m = 0;
            } else {
                run[0] = q;
                m = 1;
            }
            k = (k + 1) % np;
            left = pat[k];
        }
        left -= len - done;
        if (!(k & 1) && len > done && m < n + 1)
            run[m++] = b;
    }
    if (!(k & 1) && m > 1)
        cov_stroke(c, run, m, false, half, round);
    free(run);
}

/* Source over destination, both straight alpha. */
static uint32_t over(uint32_t dst, uint32_t src, unsigned a)
{
    if (a >= 255)
        return src | 0xff000000u;
    unsigned da = dst >> 24, ra = a + da * (255 - a) / 255;
    if (!ra)
        return 0;
    unsigned kd = da * (255 - a) / 255;
    unsigned r = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * kd) / ra;
    unsigned g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * kd) / ra;
    unsigned b = ((src & 255) * a + (dst & 255) * kd) / ra;
    return ra << 24 | r << 16 | g << 8 | b;
}

uint32_t vd_grad_colour(const struct vd_grad *g, double t)
{
    if (g->n < 1)
        return 0;
    if (!(t > g->stop[0].at))
        return g->stop[0].c;
    for (int i = 1; i < g->n; i++)
        if (t <= g->stop[i].at) {
            double span = g->stop[i].at - g->stop[i - 1].at, k = span > 0 ? (t - g->stop[i - 1].at) / span : 1;
            uint32_t a = g->stop[i - 1].c, b = g->stop[i].c, out = 0;
            for (int s = 0; s < 32; s += 8)
                out |= (uint32_t)(((a >> s) & 255) + ((int)((b >> s) & 255) - (int)((a >> s) & 255)) * k + 0.5) << s;
            return out;
        }
    return g->stop[g->n - 1].c;
}

/* A gradient made ready for painting: pixel (x, y) of the picture lies at (u, v) of its plane. */
struct shade {
    int type;
    double a, b, c, d, e, f;
    uint32_t lut[512];
    const struct vd_image *img;             /* type SHADE_IMAGE: (u, v) is a pixel of the picture */
    int samples;                            /* a side: more when the picture is made smaller */
};

#define SHADE_IMAGE 3

static uint32_t image_at(const struct vd_image *im, double u, double v)
{
    u = u - 0.5 > 0 ? u - 0.5 < im->w - 1 ? u - 0.5 : im->w - 1 : 0;
    v = v - 0.5 > 0 ? v - 0.5 < im->h - 1 ? v - 0.5 : im->h - 1 : 0;
    int x = (int)u, y = (int)v, x1 = x + 1 < im->w ? x + 1 : x, y1 = y + 1 < im->h ? y + 1 : y;
    double fx = u - x, fy = v - y;
    const uint32_t *a = im->px + (size_t)y * (size_t)im->w, *b = im->px + (size_t)y1 * (size_t)im->w;
    uint32_t out = 0;
    for (int s = 0; s < 32; s += 8) {
        double top = ((a[x] >> s) & 255) * (1 - fx) + ((a[x1] >> s) & 255) * fx, bot = ((b[x] >> s) & 255) * (1 - fx) + ((b[x1] >> s) & 255) * fx;
        out |= (uint32_t)(top * (1 - fy) + bot * fy + 0.5) << s;
    }
    return out;
}

static uint32_t image_sample(const struct shade *s, double gx, double gy)
{
    unsigned sum[4] = { 0 };
    int n = s->samples;
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            double x = gx + (i + 0.5) / n - 0.5, y = gy + (j + 0.5) / n - 0.5;
            uint32_t c = image_at(s->img, s->a * x + s->c * y + s->e, s->b * x + s->d * y + s->f);
            for (int k = 0; k < 4; k++)
                sum[k] += (c >> 8 * k) & 255;
        }
    return sum[0] / (n * n) | sum[1] / (n * n) << 8 | sum[2] / (n * n) << 16 | sum[3] / (n * n) << 24;
}

static bool shade_plane(struct shade *s, const struct vd_mat *m, double scale, double ox, double oy)
{
    double det = m->a * m->d - m->b * m->c;
    if (!(fabs(det) > 1e-12))
        return false;
    double ia = m->d / det, ib = -m->b / det, ic = -m->c / det, id = m->a / det;
    s->a = ia / scale;
    s->b = ib / scale;
    s->c = ic / scale;
    s->d = id / scale;
    s->e = -(ia * (ox / scale + m->e) + ic * (oy / scale + m->f));
    s->f = -(ib * (ox / scale + m->e) + id * (oy / scale + m->f));
    return true;
}

static bool shade_make(struct shade *s, const struct vd_grad *g, double scale, double ox, double oy)
{
    if (!shade_plane(s, &g->m, scale, ox, oy))
        return false;
    s->type = g->type;
    for (int i = 0; i < 512; i++)
        s->lut[i] = vd_grad_colour(g, i / 511.0);
    return true;
}

/* Lays `colour` (or the gradient) where the coverage says and clears the coverage. */
static void cov_paint(struct cov *c, uint32_t *px, int stride, int x0, int y0, uint32_t colour, const struct shade *sh, double opacity, bool evenodd)
{
    double alpha = (colour >> 24) * opacity;
    for (int y = 0; y < c->h; y++) {
        float *row = c->a + (size_t)y * (size_t)(c->w + 2), acc = 0;
        uint32_t *out = px + (size_t)(y0 + y) * (size_t)stride + x0;
        for (int x = 0; x < c->w; x++) {
            acc += row[x];
            float v = fabsf(acc);
            if (evenodd) {
                v = fmodf(v, 2.0f);
                if (v > 1)
                    v = 2 - v;
            } else if (v > 1) {
                v = 1;
            }
            if (sh && sh->type == SHADE_IMAGE && v > 0.001f) {
                colour = image_sample(sh, x0 + x + 0.5, y0 + y + 0.5);
                alpha = (colour >> 24) * opacity;
            } else if (sh && v > 0.001f) {
                double gx = x0 + x + 0.5, gy = y0 + y + 0.5;
                double u = sh->a * gx + sh->c * gy + sh->e;
                if (sh->type == VD_RADIAL) {
                    double w = sh->b * gx + sh->d * gy + sh->f;
                    u = sqrt(u * u + w * w);
                }
                colour = sh->lut[u > 0 ? u < 1 ? (int)(u * 511 + 0.5) : 511 : 0];
                alpha = (colour >> 24) * opacity;
            }
            unsigned a = (unsigned)(v * alpha + 0.5);
            if (a)
                out[x] = over(out[x], colour, a);
        }
        memset(row, 0, (size_t)(c->w + 2) * sizeof(*row));
    }
}

void vd_render_obj(const struct vd_obj *o, uint32_t *px, int w, int h, int stride, double scale, double ox, double oy)
{
    bool fill = o->fill >> 24 || o->grad.type || o->img, stroke = (o->stroke >> 24 || o->sgrad.type) && o->width > 0;
    if ((!fill && !stroke) || o->opacity <= 0 || scale <= 0)
        return;
    /* the part of the picture the object can touch: the box of all anchors and handles, grown by the stroke and its mitres */
    double x0 = 1e18, y0 = 1e18, x1 = -1e18, y1 = -1e18;
    for (int i = 0; i < o->nsub; i++)
        for (int j = 0; j < o->sub[i].n; j++) {
            const struct vd_node *n = &o->sub[i].node[j];
            x0 = fmin(x0, fmin(n->p.x, fmin(n->in.x, n->out.x)));
            y0 = fmin(y0, fmin(n->p.y, fmin(n->in.y, n->out.y)));
            x1 = fmax(x1, fmax(n->p.x, fmax(n->in.x, n->out.x)));
            y1 = fmax(y1, fmax(n->p.y, fmax(n->in.y, n->out.y)));
        }
    double half = stroke ? o->width * scale / 2 : 0, pad = (o->round ? half : half * 4) + 2;
    double bx0 = floor(ox + x0 * scale - pad), by0 = floor(oy + y0 * scale - pad);
    double bx1 = ceil(ox + x1 * scale + pad), by1 = ceil(oy + y1 * scale + pad);
    int cx0 = bx0 > 0 ? (bx0 < w ? (int)bx0 : w) : 0, cy0 = by0 > 0 ? (by0 < h ? (int)by0 : h) : 0;
    int cx1 = bx1 < w ? (bx1 > 0 ? (int)bx1 : 0) : w, cy1 = by1 < h ? (by1 > 0 ? (int)by1 : 0) : h;
    if (cx1 <= cx0 || cy1 <= cy0)
        return;
    struct cov c = { NULL, cx1 - cx0, cy1 - cy0 };
    c.a = calloc((size_t)(c.w + 2) * (size_t)c.h, sizeof(*c.a));
    if (!c.a)
        return;
    struct poly p = { 0 };
    for (int pass = 0; pass < 2; pass++) {
        if (pass ? !stroke : !fill)
            continue;
        for (int i = 0; i < o->nsub; i++) {
            flatten(&o->sub[i], scale, ox - cx0, oy - cy0, 0.2, &p);
            if (!p.n)
                continue;
            if (!pass) {
                for (int j = 0; j < p.n; j++) {
                    struct vd_pt a = p.pt[j], b = p.pt[(j + 1) % p.n];
                    cov_edge(&c, a.x, a.y, b.x, b.y);
                }
            } else if (o->ndash) {
                double pat[VD_DASHES];
                for (int j = 0; j < o->ndash; j++)         /* (a dot needs a round end to be seen) */
                    pat[j] = (!(j & 1) && !o->round && o->dash[j] <= 0 ? 1 : o->dash[j]) * o->width * scale;
                cov_dashed(&c, p.pt, p.n, o->sub[i].closed, half, o->round, pat, o->ndash, o->dash_off * o->width * scale);
            } else {
                cov_stroke(&c, p.pt, p.n, o->sub[i].closed, half, o->round);
            }
        }
        struct shade sh;
        const struct vd_grad *g = pass ? &o->sgrad : &o->grad;
        bool graded = g->type && shade_make(&sh, g, scale, ox, oy);
        uint32_t flat = g->type && !graded ? vd_grad_colour(g, 1) : pass ? o->stroke : o->fill;
        if (!pass && o->img) {
            graded = shade_plane(&sh, &o->im, scale, ox, oy);
            sh.type = SHADE_IMAGE;
            sh.img = o->img;
            double step = hypot(sh.a, sh.b);
            sh.samples = step > 3 ? 4 : step > 1.5 ? 2 : 1;
            flat = 0xff808080u;
        }
        cov_paint(&c, px, stride, cx0, cy0, flat, graded ? &sh : NULL, o->opacity, !pass && o->evenodd);
    }
    free(p.pt);
    free(c.a);
}

void vd_sort(struct vd_doc *d)
{
    for (int i = 1; i < d->n; i++) {                    /* (nearly in order already) */
        struct vd_obj *o = d->obj[i];
        int k = i;
        for (; k && d->obj[k - 1]->layer > o->layer; k--)
            d->obj[k] = d->obj[k - 1];
        d->obj[k] = o;
    }
}

bool vd_usable(const struct vd_doc *d, const struct vd_obj *o)
{
    return !d->layer[o->layer].hidden && !d->layer[o->layer].locked;
}

bool vd_layer_add(struct vd_doc *d, int at, const char *name)
{
    if (d->nlayer >= VD_MAX_LAYERS)
        return false;
    at = at < 0 ? 0 : at > d->nlayer ? d->nlayer : at;
    char n[VD_LAYER_NAME];
    for (int k = d->nlayer + 1, taken = 1; !name && taken; k++) {
        snprintf(n, sizeof(n), tr("Layer %d"), k);
        taken = 0;
        for (int i = 0; i < d->nlayer; i++)
            taken = taken || !strcmp(d->layer[i].name, n);
    }
    for (int i = 0; i < d->n; i++)
        d->obj[i]->layer += d->obj[i]->layer >= at;
    memmove(d->layer + at + 1, d->layer + at, (size_t)(d->nlayer - at) * sizeof(*d->layer));
    memset(&d->layer[at], 0, sizeof(d->layer[at]));
    snprintf(d->layer[at].name, sizeof(d->layer[at].name), "%s", name ? name : n);
    d->nlayer++;
    d->active = at;
    return true;
}

void vd_layer_remove(struct vd_doc *d, int i)
{
    if (i < 0 || i >= d->nlayer || d->nlayer < 2)
        return;
    for (int k = d->n - 1; k >= 0; k--) {
        if (d->obj[k]->layer == i)
            vd_remove(d, k);
        else
            d->obj[k]->layer -= d->obj[k]->layer > i;
    }
    memmove(d->layer + i, d->layer + i + 1, (size_t)(d->nlayer - i - 1) * sizeof(*d->layer));
    d->nlayer--;
    if (d->active > i || d->active >= d->nlayer)
        d->active--;
}

void vd_layer_move(struct vd_doc *d, int i, int to)
{
    if (i < 0 || i >= d->nlayer || to < 0 || to >= d->nlayer || i == to)
        return;
    struct vd_layer moved = d->layer[i];
    int step = to > i ? 1 : -1;
    for (int k = i; k != to; k += step)
        d->layer[k] = d->layer[k + step];
    d->layer[to] = moved;
    for (int k = 0; k < d->n; k++) {
        int *l = &d->obj[k]->layer;
        if (*l == i)
            *l = to;
        else if (step > 0 ? *l > i && *l <= to : *l >= to && *l < i)
            *l -= step;
    }
    if (d->active == i)
        d->active = to;
    else if (step > 0 ? d->active > i && d->active <= to : d->active >= to && d->active < i)
        d->active -= step;
    vd_sort(d);
}

void vd_layer_merge_down(struct vd_doc *d, int i)
{
    if (i < 1 || i >= d->nlayer)
        return;
    for (int k = 0; k < d->n; k++)
        if (d->obj[k]->layer == i)
            d->obj[k]->layer = i - 1;
    vd_layer_remove(d, i);                              /* (empty now) */
    d->active = i - 1;
}

void vd_render(const struct vd_doc *d, uint32_t *px, int w, int h, int stride, double scale, double ox, double oy)
{
    for (int i = 0; i < d->n; i++)
        if (!d->layer[d->obj[i]->layer].hidden)
            vd_render_obj(d->obj[i], px, w, h, stride, scale, ox, oy);
}

/* ---- colours ---------------------------------------------------------------------------------------------------------------- */

static const struct { const char *name; uint32_t rgb; } NAMES[] = {
    { "black", 0x000000 }, { "white", 0xffffff }, { "red", 0xff0000 }, { "green", 0x008000 }, { "blue", 0x0000ff }, { "yellow", 0xffff00 },
    { "lime", 0x00ff00 }, { "cyan", 0x00ffff }, { "aqua", 0x00ffff }, { "magenta", 0xff00ff }, { "fuchsia", 0xff00ff }, { "gray", 0x808080 },
    { "grey", 0x808080 }, { "silver", 0xc0c0c0 }, { "maroon", 0x800000 }, { "navy", 0x000080 }, { "olive", 0x808000 }, { "purple", 0x800080 },
    { "teal", 0x008080 }, { "orange", 0xffa500 }, { "pink", 0xffc0cb }, { "brown", 0xa52a2a },
};

bool vd_color_parse(const char *s, uint32_t *out)
{
    while (isspace((unsigned char)*s))
        s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1]))
        n--;
    if (n == 4 && !strncasecmp(s, "none", 4)) {
        *out = 0;
        return true;
    }
    if (n == 11 && !strncasecmp(s, "transparent", 11)) {
        *out = 0;
        return true;
    }
    if (n && *s == '#') {
        unsigned v = 0;
        for (size_t i = 1; i < n; i++) {
            if (!isxdigit((unsigned char)s[i]) || n > 9)
                return false;
            v = v * 16 + (unsigned)(isdigit((unsigned char)s[i]) ? s[i] - '0' : (s[i] | 32) - 'a' + 10);
        }
        if (n == 4)
            *out = 0xff000000u | ((v >> 8 & 15) * 0x11) << 16 | ((v >> 4 & 15) * 0x11) << 8 | (v & 15) * 0x11;
        else if (n == 7)
            *out = 0xff000000u | v;
        else if (n == 9)
            *out = (v & 255) << 24 | v >> 8;
        else
            return false;
        return true;
    }
    if (n > 4 && !strncasecmp(s, "rgb", 3)) {
        const char *p = memchr(s, '(', n);
        double v[4] = { 0, 0, 0, 1 };
        int k = 0;
        while (p && k < 4) {
            char *end;
            p++;
            while (*p == ' ' || *p == ',' || *p == '/')
                p++;
            double x = strtod(p, &end);
            if (end == p)
                break;
            if (*end == '%') {
                x = k < 3 ? x * 2.55 : x / 100;
                end++;
            }
            v[k++] = x;
            p = *end == ')' ? NULL : end - 1;
        }
        if (k < 3)
            return false;
        uint32_t c = 0;
        for (int i = 0; i < 3; i++)
            c = c << 8 | (uint32_t)(v[i] < 0 ? 0 : v[i] > 255 ? 255 : v[i] + 0.5);
        *out = (uint32_t)((v[3] < 0 ? 0 : v[3] > 1 ? 1 : v[3]) * 255 + 0.5) << 24 | c;
        return true;
    }
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++)
        if (strlen(NAMES[i].name) == n && !strncasecmp(s, NAMES[i].name, n)) {
            *out = 0xff000000u | NAMES[i].rgb;
            return true;
        }
    return false;
}

void vd_color_text(uint32_t c, char *out, size_t n)
{
    if (!(c >> 24))
        snprintf(out, n, "none");
    else if (c >> 24 == 255)
        snprintf(out, n, "#%06x", c & 0xffffff);
    else
        snprintf(out, n, "#%06x%02x", c & 0xffffff, c >> 24);
}

/* ---- SVG out ---------------------------------------------------------------------------------------------------------------- */

struct str {
    char *s;
    size_t n, cap;
    bool bad;
};

static __attribute__((format(printf, 2, 3))) void add(struct str *s, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (k < 0 || s->bad)
        return;
    if (s->n + (size_t)k + 1 > s->cap) {
        size_t cap = (s->cap + (size_t)k + 1) * 2;
        char *g = realloc(s->s, cap);
        if (!g) {
            s->bad = true;
            return;
        }
        s->s = g;
        s->cap = cap;
    }
    memcpy(s->s + s->n, buf, (size_t)k + 1);
    s->n += (size_t)k;
}

/* A number with at most three decimals and no tail of zeros. */
static const char *num(double v, char out[32])
{
    snprintf(out, 32, "%.3f", fabs(v) < 0.0005 || !isfinite(v) ? 0.0 : v > 1e9 ? 1e9 : v < -1e9 ? -1e9 : v);
    char *p = out + strlen(out) - 1;
    while (*p == '0')
        *p-- = 0;
    if (*p == '.')
        *p = 0;
    return out;
}

static void add_pt(struct str *s, char cmd, struct vd_pt p)
{
    char a[32], b[32];
    if (cmd)
        add(s, "%c%s %s", cmd, num(p.x, a), num(p.y, b));
    else
        add(s, " %s %s", num(p.x, a), num(p.y, b));
}

static void add_paint(struct str *s, const char *what, uint32_t c)
{
    if (!(c >> 24)) {
        add(s, " %s=\"none\"", what);
        return;
    }
    add(s, " %s=\"#%06x\"", what, c & 0xffffff);
    if (c >> 24 != 255) {
        char a[32];
        add(s, " %s-opacity=\"%s\"", what, num((c >> 24) / 255.0, a));
    }
}

static void add_base64(struct str *s, const uint8_t *p, size_t n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = (n + 2) / 3 * 4;
    if (s->bad)
        return;
    if (s->n + need + 1 > s->cap) {
        size_t cap = (s->cap + need + 1) * 2;
        char *g = realloc(s->s, cap);
        if (!g) {
            s->bad = true;
            return;
        }
        s->s = g;
        s->cap = cap;
    }
    char *o = s->s + s->n;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        *o++ = t[v >> 18];
        *o++ = t[v >> 12 & 63];
        *o++ = i + 1 < n ? t[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? t[v & 63] : '=';
    }
    *o = 0;
    s->n += need;
}

static void add_escaped(struct str *s, const char *t)
{
    for (; *t; t++)
        if (*t == '&' || *t == '<' || *t == '>' || *t == '"' || (unsigned char)*t < 32)
            add(s, "&#%d;", (unsigned char)*t);
        else
            add(s, "%c", *t);
}

static void add_gradient(struct str *s, const struct vd_grad *g, char kind, int id)
{
    char a[32];
    bool radial = g->type == VD_RADIAL;
    add(s, "<%s id=\"%c%d\" gradientUnits=\"userSpaceOnUse\" %s", radial ? "radialGradient" : "linearGradient", kind, id,
        radial ? "cx=\"0\" cy=\"0\" r=\"1\"" : "x1=\"0\" y1=\"0\" x2=\"1\" y2=\"0\"");
    add(s, " gradientTransform=\"matrix(%.9g %.9g %.9g %.9g %.9g %.9g)\">", g->m.a, g->m.b, g->m.c, g->m.d, g->m.e, g->m.f);
    for (int i = 0; i < g->n; i++) {
        add(s, "<stop offset=\"%s\" stop-color=\"#%06x\"", num(g->stop[i].at, a), g->stop[i].c & 0xffffff);
        if (g->stop[i].c >> 24 != 255)
            add(s, " stop-opacity=\"%s\"", num((g->stop[i].c >> 24) / 255.0, a));
        add(s, "/>");
    }
    add(s, "</%s>\n", radial ? "radialGradient" : "linearGradient");
}

static void add_obj(struct str *s, const struct vd_obj *o, int id)
{
    char a[32];
    if (o->img) {
        add(s, "<image width=\"%d\" height=\"%d\" preserveAspectRatio=\"none\"", o->img->w, o->img->h);
        add(s, " transform=\"matrix(%.9g %.9g %.9g %.9g %.9g %.9g)\"", o->im.a, o->im.b, o->im.c, o->im.d, o->im.e, o->im.f);
        if (o->opacity < 1)
            add(s, " opacity=\"%s\"", num(o->opacity, a));
        add(s, " href=\"data:image/%s;base64,", o->img->file[0] == 0xff ? "jpeg" : "png");
        add_base64(s, o->img->file, o->img->len);
        add(s, "\"/>\n");
        return;                                             /* (an outline round a picture is not kept) */
    }
    if (o->grad.type)
        add_gradient(s, &o->grad, 'g', id);
    if (o->sgrad.type)
        add_gradient(s, &o->sgrad, 's', id);
    add(s, "<path d=\"");
    for (int i = 0; i < o->nsub; i++) {
        const struct vd_sub *u = &o->sub[i];
        if (!u->n)
            continue;
        add_pt(s, 'M', u->node[0].p);
        for (int k = 0; k < seg_count(u); k++) {
            const struct vd_node *p = &u->node[k], *q = &u->node[(k + 1) % u->n];
            if (same(p->out, p->p) && same(q->in, q->p)) {
                if (!(u->closed && k == u->n - 1))                  /* the closing straight line is what Z draws */
                    add_pt(s, 'L', q->p);
            } else {
                add_pt(s, 'C', p->out);
                add_pt(s, 0, q->in);
                add_pt(s, 0, q->p);
            }
        }
        if (u->closed)
            add(s, "Z");
    }
    add(s, "\"");
    if (o->grad.type)
        add(s, " fill=\"url(#g%d)\"", id);
    else
        add_paint(s, "fill", o->fill);
    if (o->sgrad.type)
        add(s, " stroke=\"url(#s%d)\"", id);
    else
        add_paint(s, "stroke", o->stroke);
    if (o->rr.on) {
        add(s, " data-rect=\"%.9g %.9g %.9g\"", o->rr.w, o->rr.h, o->rr.r);
        add(s, " data-matrix=\"%.9g %.9g %.9g %.9g %.9g %.9g\"", o->rr.m.a, o->rr.m.b, o->rr.m.c, o->rr.m.d, o->rr.m.e, o->rr.m.f);
    }
    if (o->ndash) {
        for (int i = 0; i < o->ndash; i++) {
            double v = !(i & 1) && !o->round && o->dash[i] <= 0 ? 1 : o->dash[i];
            add(s, "%s%s", i ? " " : " stroke-dasharray=\"", num(v * o->width, a));
        }
        add(s, "\"");
        if (o->dash_off != 0)
            add(s, " stroke-dashoffset=\"%s\"", num(o->dash_off * o->width, a));
    }
    add(s, " stroke-width=\"%s\"", num(o->width, a));
    if (o->round)
        add(s, " stroke-linecap=\"round\" stroke-linejoin=\"round\"");
    if (o->evenodd)
        add(s, " fill-rule=\"evenodd\"");
    if (o->opacity < 1)
        add(s, " opacity=\"%s\"", num(o->opacity, a));
    if (o->text) {
        const struct vd_text *t = o->text;
        add(s, " data-text=\"");
        add_escaped(s, t->s);
        add(s, "\" data-font=\"");
        add_escaped(s, t->family);
        add(s, "\" data-size=\"%s\"", num(t->size, a));
        add(s, " data-style=\"%s%s\" data-align=\"%d\"", t->bold ? "b" : "", t->italic ? "i" : "", t->align);
        add(s, " data-matrix=\"%.9g %.9g %.9g %.9g %.9g %.9g\"", t->m.a, t->m.b, t->m.c, t->m.d, t->m.e, t->m.f);
    }
    add(s, "/>\n");
}

char *vd_svg_write(const struct vd_doc *d, size_t *len)
{
    struct str s = { 0 };
    /* a drawing with one ordinary layer says nothing about layers */
    bool layers = d->nlayer > 1 || d->layer[0].hidden || d->layer[0].locked || strcmp(d->layer[0].name, "Layer 1");
    add(&s, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<svg xmlns=\"http://www.w3.org/2000/svg\"%s width=\"%d\" height=\"%d\" viewBox=\"0 0 %d %d\">\n",
        layers ? " xmlns:inkscape=\"http://www.inkscape.org/namespaces/inkscape\"" : "", d->w, d->h, d->w, d->h);
    if (d->nguide) {
        add(&s, "<metadata data-guides=\"");
        for (int i = 0; i < d->nguide; i++) {
            char a[32];
            add(&s, "%s%c%s", i ? " " : "", d->guide[i].vertical ? 'v' : 'h', num(d->guide[i].at, a));
        }
        add(&s, "\"/>\n");
    }
    if (d->bg >> 24) {
        add(&s, "<rect data-page=\"1\" width=\"%d\" height=\"%d\"", d->w, d->h);
        add_paint(&s, "fill", d->bg);
        add(&s, "/>\n");
    }
    for (int l = 0, i = 0; l < d->nlayer; l++) {
        if (layers) {
            add(&s, "<g data-layer=\"");
            add_escaped(&s, d->layer[l].name);
            add(&s, "\" inkscape:groupmode=\"layer\" inkscape:label=\"");
            add_escaped(&s, d->layer[l].name);
            add(&s, "\"%s%s>\n", d->layer[l].locked ? " data-locked=\"1\"" : "", d->layer[l].hidden ? " display=\"none\"" : "");
        }
        int open = 0;
        for (; i < d->n && d->obj[i]->layer == l; i++) {
            int g = d->obj[i]->group;
            if (g != open) {
                if (open)
                    add(&s, "</g>\n");
                if (g)
                    add(&s, "<g data-group=\"%d\">\n", g);
                open = g;
            }
            add_obj(&s, d->obj[i], i + 1);
        }
        if (open)
            add(&s, "</g>\n");
        if (layers)
            add(&s, "</g>\n");
    }
    add(&s, "</svg>\n");
    if (s.bad) {
        free(s.s);
        return NULL;
    }
    *len = s.n;
    return s.s;
}

/* ---- SVG in ----------------------------------------------------------------------------------------------------------------- */

#define MAX_ATTR 64
#define MAX_DEPTH 64
#define MAX_CLIPS 4
#define MAX_TAGS 1000000                    /* elements read, those behind a <use> counted each time */
#define MAX_USE 8                           /* a <use> of a <use> of ... */
#define MAX_FILE_STOPS 1024

struct tag {
    char name[32];
    int na;
    struct { char k[32]; char *v; } a[MAX_ATTR];
    bool closing, self;
};

struct state {                      /* what a group hands down */
    struct vd_mat m;
    uint32_t fill, stroke;
    double width, opacity, fill_op, stroke_op;
    bool round, evenodd, hidden;
    int group;
    char grad[64], sgrad[64];       /* the ids of the gradients the fill and the stroke name, "" = a flat colour */
    double dash[VD_DASHES], dash_off;
    int ndash;
    int layer;                      /* 1 + the layer of the file this lies in, 0 = in none */
    int nclip;                      /* the clip paths it lies inside, each with the transform it was named under */
    struct { char id[40]; struct vd_mat m; } clip[MAX_CLIPS];
};

/* Where in the file an element with an id begins (for <use> and clip-path). */
struct ident {
    char id[40];
    const char *at;
};

/* What is kept while a file is read. */
struct reader {
    const char *buf, *end;
    struct vd_doc *d;
    int *skipped;
    struct grads *gs;
    struct ident *ids;
    int nids, seen, group;
    double vw, vh;
    bool loose;                     /* the top layer was made for objects that are in none */
    struct vd_obj *last;            /* the object added last */
};

/* A <linearGradient> / <radialGradient> as the file says it: what it does not say comes from the one it refers to. */
#define MAX_GRADS 2000

struct gdef {
    char id[64], href[64], at[5][24], units[24], spread[12], xform[160];       /* at: x1 y1 x2 y2, or cx cy r fx fy */
    bool radial, too_many;
    int n;
    struct gstop { double at; uint32_t c; } stop[VD_STOPS];
};

struct grads {
    struct gdef *g;
    int n;
};

static const char *tget(const struct tag *t, const char *k)
{
    for (int i = 0; i < t->na; i++)
        if (!strcmp(t->a[i].k, k))
            return t->a[i].v;
    return NULL;
}

static void tag_clear(struct tag *t)
{
    for (int i = 0; i < t->na; i++)
        free(t->a[i].v);
    t->na = 0;
}

static const char *skip_to(const char *p, const char *end, const char *what)
{
    size_t n = strlen(what);
    for (; p + n <= end; p++)
        if (!memcmp(p, what, n))
            return p + n;
    return end;
}

/* The next element or closing tag. NULL at the end. */
static const char *next_tag(const char *p, const char *end, struct tag *t)
{
    tag_clear(t);
    for (;;) {
        p = memchr(p, '<', (size_t)(end - p));
        if (!p || p + 1 >= end)
            return NULL;
        if (end - p >= 4 && !memcmp(p, "<!--", 4)) {
            p = skip_to(p + 4, end, "-->");
        } else if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            p = skip_to(p + 9, end, "]]>");
        } else if (p[1] == '?') {
            p = skip_to(p + 2, end, "?>");
        } else if (p[1] == '!') {
            int br = 0;
            for (p += 2; p < end && (br > 0 || *p != '>'); p++)
                br += *p == '[' ? 1 : *p == ']' && br > 0 ? -1 : 0;
        } else {
            break;
        }
    }
    p++;
    t->closing = *p == '/';
    if (t->closing)
        p++;
    size_t k = 0;
    while (p < end && !isspace((unsigned char)*p) && *p != '/' && *p != '>') {
        if (*p == ':')
            k = 0;                                              /* the name without its namespace */
        else if (k < sizeof(t->name) - 1)
            t->name[k++] = *p;
        p++;
    }
    t->name[k] = 0;
    t->self = false;
    while (p < end) {
        while (p < end && isspace((unsigned char)*p))
            p++;
        if (p >= end)
            return NULL;
        if (*p == '>')
            return p + 1;
        if (*p == '/') {
            t->self = true;
            p++;
            continue;
        }
        const char *ks = p;
        while (p < end && *p != '=' && *p != '>' && *p != '/' && !isspace((unsigned char)*p))
            p++;
        const char *ke = p;
        while (p < end && isspace((unsigned char)*p))
            p++;
        if (p >= end || *p != '=') {
            if (p == ks)
                p++;
            continue;
        }
        p++;
        while (p < end && isspace((unsigned char)*p))
            p++;
        if (p >= end || (*p != '"' && *p != '\''))
            continue;
        char q = *p++;
        const char *vs = p, *ve = memchr(p, q, (size_t)(end - p));
        if (!ve)
            return NULL;
        p = ve + 1;
        if (t->na < MAX_ATTR && (size_t)(ke - ks) < sizeof(t->a[0].k)) {
            char *v = strndup(vs, (size_t)(ve - vs));
            if (v) {
                memcpy(t->a[t->na].k, ks, (size_t)(ke - ks));
                t->a[t->na].k[ke - ks] = 0;
                t->a[t->na++].v = v;
            }
        }
    }
    return NULL;
}

/* A presentation value: the style="..." attribute wins over the attribute of the same name. */
static bool prop(const struct tag *t, const char *name, char *out, size_t cap)
{
    const char *st = tget(t, "style");
    size_t n = strlen(name);
    bool found = false;
    while (st && *st) {
        while (isspace((unsigned char)*st) || *st == ';')
            st++;
        const char *semi = strchr(st, ';'), *e = semi ? semi : st + strlen(st);
        const char *colon = memchr(st, ':', (size_t)(e - st));
        if (colon) {
            const char *ke = colon;
            while (ke > st && isspace((unsigned char)ke[-1]))
                ke--;
            if ((size_t)(ke - st) == n && !strncmp(st, name, n)) {
                snprintf(out, cap, "%.*s", (int)(e - colon - 1), colon + 1);
                found = true;                                   /* the last one wins */
            }
        }
        st = e;
    }
    if (found)
        return true;
    const char *v = tget(t, name);
    if (v)
        snprintf(out, cap, "%s", v);
    return v != NULL;
}

static double length(const char *s, double ref)
{
    char *end;
    double v = s ? strtod(s, &end) : 0;
    if (!s || end == s || !isfinite(v))
        return 0;
    if (*end == '%')
        return v * ref / 100;
    if (!strncmp(end, "mm", 2))
        return v * 96 / 25.4;
    if (!strncmp(end, "cm", 2))
        return v * 96 / 2.54;
    if (!strncmp(end, "in", 2))
        return v * 96;
    if (!strncmp(end, "pt", 2))
        return v * 96 / 72;
    if (!strncmp(end, "pc", 2))
        return v * 16;
    return v;
}

static bool next_num(const char **p, double *v)
{
    const char *s = *p;
    while (isspace((unsigned char)*s) || *s == ',')
        s++;
    if (!(isdigit((unsigned char)*s) || *s == '-' || *s == '+' || *s == '.'))
        return false;
    char *end;
    *v = strtod(s, &end);
    if (end == s || !isfinite(*v))
        return false;
    *p = end;
    return true;
}

static struct vd_mat transform(const char *s)
{
    struct vd_mat m = { 1, 0, 0, 1, 0, 0 };
    while (s && *s) {
        while (*s && !isalpha((unsigned char)*s))
            s++;
        const char *name = s;
        while (isalpha((unsigned char)*s))
            s++;
        size_t len = (size_t)(s - name);
        s = strchr(s, '(');
        if (!s || !len)
            break;
        s++;
        double v[6] = { 0 };
        int n = 0;
        while (n < 6 && next_num(&s, &v[n]))
            n++;
        struct vd_mat t = { 1, 0, 0, 1, 0, 0 };
        if (len == 6 && !strncmp(name, "matrix", 6) && n == 6)
            t = (struct vd_mat){ v[0], v[1], v[2], v[3], v[4], v[5] };
        else if (len == 9 && !strncmp(name, "translate", 9) && n)
            t = (struct vd_mat){ 1, 0, 0, 1, v[0], n > 1 ? v[1] : 0 };
        else if (len == 5 && !strncmp(name, "scale", 5) && n)
            t = (struct vd_mat){ v[0], 0, 0, n > 1 ? v[1] : v[0], 0, 0 };
        else if (len == 6 && !strncmp(name, "rotate", 6) && n) {
            double a = v[0] * M_PI / 180, co = cos(a), si = sin(a), cx = n > 2 ? v[1] : 0, cy = n > 2 ? v[2] : 0;
            t = (struct vd_mat){ co, si, -si, co, cx - co * cx + si * cy, cy - si * cx - co * cy };
        } else if (len == 5 && !strncmp(name, "skewX", 5) && n)
            t = (struct vd_mat){ 1, 0, tan(v[0] * M_PI / 180), 1, 0, 0 };
        else if (len == 5 && !strncmp(name, "skewY", 5) && n)
            t = (struct vd_mat){ 1, tan(v[0] * M_PI / 180), 0, 1, 0, 0 };
        m = mul(m, t);
        s = strchr(s, ')');
    }
    return m;
}

/* An elliptical arc from the end of `s` to (x, y) as cubics (the endpoint form of SVG, turned into a centre). */
static void arc_to(struct vd_sub *s, double rx, double ry, double rot, bool large, bool sweep, double x, double y)
{
    struct vd_pt from = s->node[s->n - 1].p;
    rx = fabs(rx);
    ry = fabs(ry);
    if (rx < 1e-9 || ry < 1e-9 || (fabs(from.x - x) < 1e-9 && fabs(from.y - y) < 1e-9)) {
        vd_node_add(s, x, y);
        return;
    }
    double phi = rot * M_PI / 180, co = cos(phi), si = sin(phi);
    double hx = (from.x - x) / 2, hy = (from.y - y) / 2, px = co * hx + si * hy, py = -si * hx + co * hy;
    double l = px * px / (rx * rx) + py * py / (ry * ry);
    if (l > 1) {
        rx *= sqrt(l);
        ry *= sqrt(l);
    }
    double num_ = rx * rx * ry * ry - rx * rx * py * py - ry * ry * px * px, den = rx * rx * py * py + ry * ry * px * px;
    double k = den > 0 && num_ > 0 ? sqrt(num_ / den) : 0;
    if (large == sweep)
        k = -k;
    double qx = k * rx * py / ry, qy = -k * ry * px / rx;
    double cx = co * qx - si * qy + (from.x + x) / 2, cy = si * qx + co * qy + (from.y + y) / 2;
    double a0 = atan2((py - qy) / ry, (px - qx) / rx), a1 = atan2((-py - qy) / ry, (-px - qx) / rx), da = a1 - a0;
    if (sweep && da < 0)
        da += 2 * M_PI;
    if (!sweep && da > 0)
        da -= 2 * M_PI;
    int n = (int)ceil(fabs(da) / (M_PI / 2) - 1e-6);
    n = n < 1 ? 1 : n > 4 ? 4 : n;
    double step = da / n, h = 4.0 / 3 * tan(step / 4);
    for (int i = 0; i < n; i++) {
        double t0 = a0 + step * i, t1 = t0 + step;
        double e0x = rx * cos(t0), e0y = ry * sin(t0), e1x = rx * cos(t1), e1y = ry * sin(t1);
        double d0x = -rx * sin(t0) * h, d0y = ry * cos(t0) * h, d1x = -rx * sin(t1) * h, d1y = ry * cos(t1) * h;
        struct vd_pt p1 = { cx + co * (e0x + d0x) - si * (e0y + d0y), cy + si * (e0x + d0x) + co * (e0y + d0y) };
        struct vd_pt p2 = { cx + co * (e1x - d1x) - si * (e1y - d1y), cy + si * (e1x - d1x) + co * (e1y - d1y) };
        struct vd_pt p3 = i == n - 1 ? (struct vd_pt){ x, y } : (struct vd_pt){ cx + co * e1x - si * e1y, cy + si * e1x + co * e1y };
        s->node[s->n - 1].out = p1;
        if (!vd_node_add(s, p3.x, p3.y))
            return;
        s->node[s->n - 1].in = p2;
    }
}

static void end_sub(struct vd_sub *s, bool closed)
{
    if (!s)
        return;
    s->closed = closed;
    if (closed && s->n > 2) {                               /* a last node on top of the first one is the same node */
        struct vd_node *a = &s->node[0], *b = &s->node[s->n - 1];
        if (hypot(a->p.x - b->p.x, a->p.y - b->p.y) < 0.002) {
            a->in = b->in;
            s->n--;
        }
    }
}

static void path_data(struct vd_obj *o, const char *d)
{
    struct vd_sub *s = NULL;
    double x = 0, y = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;
    char cmd = 0, last = 0;
    int total = 0;
    while (d && *d && total < 200000) {
        while (isspace((unsigned char)*d) || *d == ',')
            d++;
        if (!*d)
            break;
        if (isalpha((unsigned char)*d))
            cmd = *d++;
        else if (!cmd || cmd == 'Z' || cmd == 'z')
            break;
        char up = (char)toupper((unsigned char)cmd);
        bool rel = cmd != up;
        double v[7], bx = rel ? x : 0, by = rel ? y : 0;
        int want = up == 'M' || up == 'L' || up == 'T' ? 2 : up == 'H' || up == 'V' ? 1 : up == 'C' ? 6 : up == 'S' || up == 'Q' ? 4 : up == 'A' ? 7 : up == 'Z' ? 0 : -1;
        if (want < 0)
            break;
        int got = 0;
        while (got < want) {
            if (up == 'A' && (got == 3 || got == 4)) {      /* the two flags may stand with nothing between */
                while (isspace((unsigned char)*d) || *d == ',')
                    d++;
                if (*d != '0' && *d != '1')
                    break;
                v[got++] = *d++ == '1';
            } else if (!next_num(&d, &v[got])) {
                break;
            } else {
                got++;
            }
        }
        if (got < want)
            break;
        total++;
        if (up == 'Z') {
            end_sub(s, true);
            s = NULL;
            x = sx;
            y = sy;
            last = 'Z';
            continue;
        }
        if (up == 'M') {
            end_sub(s, false);
            s = vd_sub_add(o);
            x = sx = bx + v[0];
            y = sy = by + v[1];
            if (!s || !vd_node_add(s, x, y))
                break;
            cmd = rel ? 'l' : 'L';                          /* more pairs after a move are lines */
            last = 'M';
            continue;
        }
        if (!s) {                                           /* drawing goes on after Z: from where the closed one began */
            s = vd_sub_add(o);
            if (!s || !vd_node_add(s, x, y))
                break;
        }
        if (up == 'L' || up == 'H' || up == 'V') {
            x = up == 'V' ? x : bx + v[0];
            y = up == 'H' ? y : by + v[up == 'V' ? 0 : 1];
            vd_node_add(s, x, y);
        } else if (up == 'A') {
            x = bx + v[5];
            y = by + v[6];
            arc_to(s, v[0], v[1], v[2], v[3] != 0, v[4] != 0, x, y);
        } else {
            struct vd_pt c1, c2, p;
            if (up == 'C') {
                c1 = (struct vd_pt){ bx + v[0], by + v[1] };
                c2 = (struct vd_pt){ bx + v[2], by + v[3] };
                p = (struct vd_pt){ bx + v[4], by + v[5] };
                lcx = c2.x;
                lcy = c2.y;
            } else if (up == 'S') {
                bool sm = last == 'C' || last == 'S';
                c1 = (struct vd_pt){ sm ? 2 * x - lcx : x, sm ? 2 * y - lcy : y };
                c2 = (struct vd_pt){ bx + v[0], by + v[1] };
                p = (struct vd_pt){ bx + v[2], by + v[3] };
                lcx = c2.x;
                lcy = c2.y;
            } else {                                        /* Q and T: a quadratic is a cubic with its handles 2/3 of the way */
                struct vd_pt q;
                if (up == 'Q') {
                    q = (struct vd_pt){ bx + v[0], by + v[1] };
                    p = (struct vd_pt){ bx + v[2], by + v[3] };
                } else {
                    bool sm = last == 'Q' || last == 'T';
                    q = (struct vd_pt){ sm ? 2 * x - lcx : x, sm ? 2 * y - lcy : y };
                    p = (struct vd_pt){ bx + v[0], by + v[1] };
                }
                lcx = q.x;
                lcy = q.y;
                c1 = (struct vd_pt){ x + (q.x - x) * 2 / 3, y + (q.y - y) * 2 / 3 };
                c2 = (struct vd_pt){ p.x + (q.x - p.x) * 2 / 3, p.y + (q.y - p.y) * 2 / 3 };
            }
            s->node[s->n - 1].out = c1;
            if (!vd_node_add(s, p.x, p.y))
                break;
            s->node[s->n - 1].in = c2;
            x = p.x;
            y = p.y;
        }
        last = up;
    }
    end_sub(s, false);
    /* a node whose two handles lie opposite each other is a smooth one */
    for (int i = 0; i < o->nsub; i++)
        for (int j = 0; j < o->sub[i].n; j++) {
            struct vd_node *n = &o->sub[i].node[j];
            double ax = n->in.x - n->p.x, ay = n->in.y - n->p.y, bx2 = n->out.x - n->p.x, by2 = n->out.y - n->p.y;
            double la = hypot(ax, ay), lb = hypot(bx2, by2);
            n->smooth = la > 0.01 && lb > 0.01 && (ax * bx2 + ay * by2) / (la * lb) < -0.999;
        }
}

/* &amp; &#10; and their kind; control characters other than the line's end are dropped. */
static void unescape(const char *in, char *out, size_t cap)
{
    static const struct { const char *n; char c; } E[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' } };
    size_t k = 0;
    while (*in && k + 5 < cap) {
        if (*in == '&' && in[1] == '#') {
            char *end;
            unsigned long cp = in[2] == 'x' ? strtoul(in + 3, &end, 16) : strtoul(in + 2, &end, 10);
            if (*end == ';' && cp < 0x110000) {
                if (cp == 10 || cp >= 32) {
                    if (cp < 0x80) {
                        out[k++] = (char)cp;
                    } else if (cp < 0x800) {
                        out[k++] = (char)(0xc0 | cp >> 6);
                        out[k++] = (char)(0x80 | (cp & 63));
                    } else if (cp < 0x10000) {
                        out[k++] = (char)(0xe0 | cp >> 12);
                        out[k++] = (char)(0x80 | (cp >> 6 & 63));
                        out[k++] = (char)(0x80 | (cp & 63));
                    } else {
                        out[k++] = (char)(0xf0 | cp >> 18);
                        out[k++] = (char)(0x80 | (cp >> 12 & 63));
                        out[k++] = (char)(0x80 | (cp >> 6 & 63));
                        out[k++] = (char)(0x80 | (cp & 63));
                    }
                }
                in = end + 1;
                continue;
            }
        }
        size_t i = 0;
        while (i < sizeof(E) / sizeof(E[0]) && strncmp(in, E[i].n, strlen(E[i].n)))
            i++;
        if (*in == '&' && i < sizeof(E) / sizeof(E[0])) {
            out[k++] = E[i].c;
            in += strlen(E[i].n);
        } else {
            out[k++] = *in++;
        }
    }
    out[k] = 0;
}

/* Our own text objects say what they were made from: kept, so that they can be typed into again (the outlines are in `d`). */
static void text_attrs(const struct tag *t, struct vd_obj *o)
{
    const char *s = tget(t, "data-text"), *mx = tget(t, "data-matrix");
    struct vd_text *x = s ? calloc(1, sizeof(*x)) : NULL;
    if (!x)
        return;
    unescape(s, x->s, sizeof(x->s));
    unescape(tget(t, "data-font") ? tget(t, "data-font") : "", x->family, sizeof(x->family));
    x->size = fmin(fmax(length(tget(t, "data-size"), 100), 1), 2000);
    const char *st = tget(t, "data-style");
    x->bold = st && strchr(st, 'b');
    x->italic = st && strchr(st, 'i');
    x->align = (int)fmin(fmax(length(tget(t, "data-align"), 2), 0), 2);
    x->m = (struct vd_mat){ 1, 0, 0, 1, 0, 0 };
    double v[6];
    int n = 0;
    while (mx && n < 6 && next_num(&mx, &v[n]))
        n++;
    if (n == 6)
        x->m = (struct vd_mat){ v[0], v[1], v[2], v[3], v[4], v[5] };
    o->text = x;
}

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void style_apply(const struct tag *t, struct state *st, int *skipped)
{
    char v[256];
    uint32_t c;
    for (int k = 0; k < 2; k++)
        if (prop(t, k ? "stroke" : "fill", v, sizeof(v))) {
            uint32_t *to = k ? &st->stroke : &st->fill;
            if (vd_color_parse(v, &c)) {
                *to = c;
                *(k ? st->sgrad : st->grad) = 0;
            } else if (strstr(v, "url(")) {
                const char *h = strchr(v, '#');
                *to = 0xff808080u;                          /* grey stands for what cannot be found */
                if (h)
                    snprintf(k ? st->sgrad : st->grad, sizeof(st->grad), "%.*s", (int)strcspn(h + 1, ")'\" "), h + 1);
                else
                    (*skipped)++;
            }
        }
    if (prop(t, "stroke-dasharray", v, sizeof(v))) {
        const char *s = v;
        double d, sum = 0;
        int n = 0;
        bool bad = false;
        while (next_num(&s, &d)) {
            while (isalpha((unsigned char)*s))              /* (px) */
                s++;
            if (n == VD_DASHES || d < 0) {
                bad = true;
                break;
            }
            st->dash[n++] = d;
            sum += d;
        }
        if (strchr(v, '%') || (n & 1 && n * 2 > VD_DASHES))
            bad = true;
        if (bad)
            (*skipped)++;
        else if (n & 1)                                     /* an odd list is said twice */
            for (int i = 0, m = n; i < m; i++)
                st->dash[n++] = st->dash[i];
        st->ndash = bad || !(sum > 0) ? 0 : n;
    }
    if (prop(t, "stroke-dashoffset", v, sizeof(v)))
        st->dash_off = length(v, 100);
    if (prop(t, "stroke-width", v, sizeof(v)))
        st->width = fmax(0, length(v, 100));
    if (prop(t, "opacity", v, sizeof(v)))
        st->opacity *= clamp01(length(v, 1));
    if (prop(t, "fill-opacity", v, sizeof(v)))
        st->fill_op = clamp01(length(v, 1));
    if (prop(t, "stroke-opacity", v, sizeof(v)))
        st->stroke_op = clamp01(length(v, 1));
    if (prop(t, "stroke-linejoin", v, sizeof(v)))
        st->round = strstr(v, "round") != NULL;
    else if (prop(t, "stroke-linecap", v, sizeof(v)))
        st->round = strstr(v, "round") != NULL;
    if (prop(t, "fill-rule", v, sizeof(v)))
        st->evenodd = strstr(v, "evenodd") != NULL;
    if (prop(t, "display", v, sizeof(v)) && strstr(v, "none"))
        st->hidden = true;
    if (prop(t, "visibility", v, sizeof(v)))
        st->hidden = strstr(v, "hidden") != NULL;
    if (tget(t, "transform"))
        st->m = mul(st->m, transform(tget(t, "transform")));
    if (prop(t, "mask", v, sizeof(v)) && strstr(v, "url("))
        (*skipped)++;
    if (prop(t, "clip-path", v, sizeof(v)) && strstr(v, "url(")) {
        const char *h = strchr(v, '#');
        if (h && st->nclip < MAX_CLIPS) {
            snprintf(st->clip[st->nclip].id, sizeof(st->clip[0].id), "%.*s", (int)strcspn(h + 1, ")'\" "), h + 1);
            st->clip[st->nclip++].m = st->m;
        } else {
            (*skipped)++;
        }
    }
}

static uint32_t with_alpha(uint32_t c, double a)
{
    return (uint32_t)((c >> 24) * a + 0.5) << 24 | (c & 0xffffff);
}

/* A file's gradient may have hundreds of stops (a converted PDF's shading): those are left out whose absence shows least. */
static void stops_keep(struct gdef *g, struct gstop *s, int n)
{
    double worst = 0;
    while (n > VD_STOPS) {
        int best = 1;
        double least = 1e9;
        for (int i = 1; i + 1 < n; i++) {
            double w = s[i + 1].at - s[i - 1].at, k = w > 0 ? (s[i].at - s[i - 1].at) / w : 0.5, err = 0;
            for (int sh = 0; sh < 32; sh += 8) {
                double a = s[i - 1].c >> sh & 255, b = s[i + 1].c >> sh & 255;
                err = fmax(err, fabs(a + (b - a) * k - (double)(s[i].c >> sh & 255)));
            }
            if (err < least) {
                least = err;
                best = i;
            }
        }
        worst = fmax(worst, least);
        memmove(s + best, s + best + 1, (size_t)(--n - best) * sizeof(*s));
    }
    g->n = n;
    memcpy(g->stop, s, (size_t)n * sizeof(*s));
    g->too_many = g->too_many || worst > 8;
}

static void grads_read(struct grads *gs, const char *p, const char *end, struct tag *t)
{
    struct gdef *cur = NULL;
    struct gstop *st = malloc(MAX_FILE_STOPS * sizeof(*st));
    int cap = 0, seen = 0, ns = 0;
    while (st && (p = next_tag(p, end, t)) && ++seen < MAX_TAGS) {
        bool lin = !strcmp(t->name, "linearGradient"), rad = !strcmp(t->name, "radialGradient");
        if (lin || rad) {
            if (cur)
                stops_keep(cur, st, ns);
            cur = NULL;
            ns = 0;
            if (t->closing || gs->n >= MAX_GRADS)
                continue;
            if (gs->n == cap) {
                struct gdef *g = realloc(gs->g, (size_t)(cap + 32) * sizeof(*g));
                if (!g)
                    break;
                gs->g = g;
                cap += 32;
            }
            struct gdef *g = &gs->g[gs->n++];
            memset(g, 0, sizeof(*g));
            g->radial = rad;
            const char *v;
            if ((v = tget(t, "id")))
                snprintf(g->id, sizeof(g->id), "%s", v);
            if (((v = tget(t, "href")) || (v = tget(t, "xlink:href"))) && *v == '#')
                snprintf(g->href, sizeof(g->href), "%s", v + 1);
            static const char *const names[2][5] = { { "x1", "y1", "x2", "y2", "" }, { "cx", "cy", "r", "fx", "fy" } };
            for (int i = 0; i < 5; i++)
                if ((v = tget(t, names[rad][i])))
                    snprintf(g->at[i], sizeof(g->at[i]), "%s", v);
            if ((v = tget(t, "gradientUnits")))
                snprintf(g->units, sizeof(g->units), "%s", v);
            if ((v = tget(t, "spreadMethod")))
                snprintf(g->spread, sizeof(g->spread), "%s", v);
            if ((v = tget(t, "gradientTransform")))
                snprintf(g->xform, sizeof(g->xform), "%s", v);
            if (!t->self)
                cur = g;
        } else if (cur && !t->closing && !strcmp(t->name, "stop")) {
            if (ns >= MAX_FILE_STOPS) {
                cur->too_many = true;
                continue;
            }
            char v[128];
            uint32_t c = 0xff000000u;
            double a = 1, at = 0;
            if (prop(t, "stop-color", v, sizeof(v)))
                vd_color_parse(v, &c);
            if (prop(t, "stop-opacity", v, sizeof(v)))
                a = fmin(fmax(length(v, 1), 0), 1);
            if (tget(t, "offset"))
                at = fmin(fmax(length(tget(t, "offset"), 1), 0), 1);
            if (ns && at < st[ns - 1].at)
                at = st[ns - 1].at;
            st[ns].at = at;
            st[ns++].c = (uint32_t)((c >> 24) * a + 0.5) << 24 | (c & 0xffffff);
        }
    }
    if (cur)
        stops_keep(cur, st, ns);                        /* (too_many of the last one too) */
    free(st);
}

static const struct gdef *grad_find(const struct grads *gs, const char *id)
{
    for (int i = 0; *id && i < gs->n; i++)
        if (!strcmp(gs->g[i].id, id))
            return &gs->g[i];
    return NULL;
}

/* The gradient `id` for the shape `o` (still in its own coordinates). False: there is no such gradient. */
static bool grad_apply(const struct grads *gs, const char *id, const struct vd_obj *o, struct vd_grad *out, double vw, double vh, double opacity, int *skipped)
{
    const struct gdef *first = grad_find(gs, id);
    if (!first)
        return false;
    struct gdef g = *first;
    const struct gdef *r = first;
    for (int depth = 0; depth < 8 && (r = grad_find(gs, r->href)); depth++) {
        for (int i = 0; i < 5; i++)
            if (!g.at[i][0] && r->radial == g.radial)
                memcpy(g.at[i], r->at[i], sizeof(g.at[i]));
        if (!g.units[0])
            memcpy(g.units, r->units, sizeof(g.units));
        if (!g.spread[0])
            memcpy(g.spread, r->spread, sizeof(g.spread));
        if (!g.xform[0])
            memcpy(g.xform, r->xform, sizeof(g.xform));
        if (!g.n) {
            memcpy(g.stop, r->stop, sizeof(g.stop));
            g.n = r->n;
            g.too_many = r->too_many;
        }
    }
    if (!g.n)
        return false;
    bool user = !strcmp(g.units, "userSpaceOnUse");
    double rw = user ? vw : 1, rh = user ? vh : 1;
#define GV(i, def, ref) (g.at[i][0] ? length(g.at[i], ref) : (def) * (ref))
    struct vd_mat base;
    if (g.radial) {
        double cx = GV(0, 0.5, rw), cy = GV(1, 0.5, rh), rr = GV(2, 0.5, rw);
        base = (struct vd_mat){ rr, 0, 0, rr, cx, cy };
        if ((g.at[3][0] && fabs(length(g.at[3], rw) - cx) > 1e-3) || (g.at[4][0] && fabs(length(g.at[4], rh) - cy) > 1e-3))
            (*skipped)++;                                   /* (a focus off the middle is not kept) */
    } else {
        double x1 = GV(0, 0, rw), y1 = GV(1, 0, rh), x2 = GV(2, 1, rw), y2 = GV(3, 0, rh);
        base = (struct vd_mat){ x2 - x1, y2 - y1, y1 - y2, x2 - x1, x1, y1 };
    }
#undef GV
    struct vd_mat m = mul(transform(g.xform), base);
    if (!user) {
        struct vd_box b;
        if (vd_bounds(o, &b))
            m = mul((struct vd_mat){ b.x1 - b.x0, 0, 0, b.y1 - b.y0, b.x0, b.y0 }, m);
    }
    out->type = g.radial ? VD_RADIAL : VD_LINEAR;
    out->m = m;
    out->n = g.n;
    for (int i = 0; i < g.n; i++) {
        out->stop[i].at = g.stop[i].at;
        out->stop[i].c = (uint32_t)((g.stop[i].c >> 24) * opacity + 0.5) << 24 | (g.stop[i].c & 0xffffff);
    }
    if (g.too_many || (g.spread[0] && strcmp(g.spread, "pad")))
        (*skipped)++;
    return true;
}

static void points_attr(struct vd_sub *s, const char *p)
{
    double x, y;
    while (p && s->n < VD_MAX_NODES && next_num(&p, &x) && next_num(&p, &y))
        if (!vd_node_add(s, x, y))
            break;
}

/* Our own rounded rectangle: taken back only when it still is what the path draws (another program may have changed the path). */
static void rect_attrs(const struct tag *t, struct vd_obj *o)
{
    const char *r = tget(t, "data-rect"), *m = tget(t, "data-matrix");
    struct vd_rrect rr = { .on = true };
    struct vd_box was, now;
    if (!r || !m || o->text || !(next_num(&r, &rr.w) && next_num(&r, &rr.h) && next_num(&r, &rr.r)) ||
        !(next_num(&m, &rr.m.a) && next_num(&m, &rr.m.b) && next_num(&m, &rr.m.c) && next_num(&m, &rr.m.d) && next_num(&m, &rr.m.e) && next_num(&m, &rr.m.f)) ||
        !(rr.w > 0 && rr.h > 0 && rr.w < 1e7 && rr.h < 1e7 && rr.r >= 0) || !vd_bounds(o, &was))
        return;
    struct vd_obj *c = vd_obj_new();
    if (!c)
        return;
    c->rr = rr;
    rr_build(c);
    if (vd_bounds(c, &now) && fabs(now.x0 - was.x0) < 0.5 && fabs(now.y0 - was.y0) < 0.5 && fabs(now.x1 - was.x1) < 0.5 && fabs(now.y1 - was.y1) < 0.5)
        o->rr = rr;
    vd_obj_free(c);
}

/* The bytes of a base64 text (malloc'd). */
static uint8_t *base64_bytes(const char *s, size_t *n)
{
    uint8_t *out = malloc(strlen(s) / 4 * 3 + 4);
    if (!out)
        return NULL;
    uint32_t v = 0;
    int bits = 0;
    *n = 0;
    for (; *s && *s != '='; s++) {
        int c = *s >= 'A' && *s <= 'Z' ? *s - 'A' : *s >= 'a' && *s <= 'z' ? *s - 'a' + 26 : *s >= '0' && *s <= '9' ? *s - '0' + 52 : *s == '+' ? 62 : *s == '/' ? 63 : -1;
        if (c < 0)
            continue;                                       /* (blanks and line ends) */
        v = v << 6 | (uint32_t)c;
        if ((bits += 6) >= 8)
            out[(*n)++] = (uint8_t)(v >> (bits -= 8));
    }
    return out;
}

static struct vd_obj *geometry(const struct tag *t, double vw, double vh);

static int ident_cmp(const void *a, const void *b) { return strcmp(((const struct ident *)a)->id, ((const struct ident *)b)->id); }

static const char *ident_find(const struct reader *r, const char *id)
{
    struct ident key;
    snprintf(key.id, sizeof(key.id), "%s", id);
    const struct ident *e = r->nids ? bsearch(&key, r->ids, (size_t)r->nids, sizeof(key), ident_cmp) : NULL;
    return e ? e->at : NULL;
}

static void idents_read(struct reader *r, struct tag *t)
{
    const char *p = r->buf;
    int cap = 0, seen = 0;
    while (p && ++seen < MAX_TAGS) {
        const char *lt = memchr(p, '<', (size_t)(r->end - p));
        if (!lt || !(p = next_tag(lt, r->end, t)))
            break;
        const char *id = t->closing ? NULL : tget(t, "id");
        if (!id || !*id || strlen(id) >= sizeof(r->ids->id))
            continue;
        if (r->nids == cap) {
            struct ident *n = realloc(r->ids, (size_t)(cap * 2 + 64) * sizeof(*n));
            if (!n)
                break;
            r->ids = n;
            cap = cap * 2 + 64;
        }
        /* (the '<' of this element: comments before it are passed over again by next_tag) */
        snprintf(r->ids[r->nids].id, sizeof(r->ids->id), "%s", id);
        r->ids[r->nids++].at = lt;
    }
    if (r->nids)
        qsort(r->ids, (size_t)r->nids, sizeof(*r->ids), ident_cmp);
}

/* The outline of the clip path `id`, on the page. NULL: there is none, or it is made of something else than shapes. */
static struct vd_obj *clip_shape(struct reader *r, const char *id, struct vd_mat m)
{
    const char *p = ident_find(r, id);
    struct tag *t = p ? calloc(1, sizeof(*t)) : NULL;
    struct vd_obj *c = NULL;
    if (t && (p = next_tag(p, r->end, t)) && !strcmp(t->name, "clipPath") && !t->self) {
        if (tget(t, "transform"))
            m = mul(m, transform(tget(t, "transform")));
        c = vd_obj_new();
        int seen = 0;
        while (c && (p = next_tag(p, r->end, t)) && ++seen < 1000) {
            if (t->closing) {
                if (!strcmp(t->name, "clipPath"))
                    break;
                continue;
            }
            struct vd_obj *one = geometry(t, r->vw, r->vh);
            if (!one) {
                vd_obj_free(c);
                c = NULL;
                break;
            }
            vd_transform(one, tget(t, "transform") ? mul(m, transform(tget(t, "transform"))) : m);
            const char *rule = tget(t, "clip-rule");
            c->evenodd = rule && strstr(rule, "evenodd");
            for (int i = 0; i < one->nsub; i++) {
                struct vd_sub *s = vd_sub_add(c);
                if (!s)
                    break;
                *s = one->sub[i];
                memset(&one->sub[i], 0, sizeof(one->sub[i]));
            }
            vd_obj_free(one);
        }
    }
    if (t) {
        tag_clear(t);
        free(t);
    }
    if (c && !c->nsub) {
        vd_obj_free(c);
        c = NULL;
    }
    return c;
}

/* Is the clip outline a plain upright rectangle (as a page's or a picture's frame is)? */
static bool upright_rect(const struct vd_obj *o, const struct vd_box *b)
{
    if (o->nsub != 1 || o->sub[0].n < 4 || o->sub[0].n > 5)
        return false;
    for (int i = 0; i < o->sub[0].n; i++) {
        const struct vd_node *n = &o->sub[0].node[i];
        if ((fabs(n->p.x - b->x0) > 0.01 && fabs(n->p.x - b->x1) > 0.01) || (fabs(n->p.y - b->y0) > 0.01 && fabs(n->p.y - b->y1) > 0.01) ||
            !same(n->in, n->p) || !same(n->out, n->p))
            return false;
    }
    return true;
}

/*
 * Draw has no clipping: a filled shape is cut to what shows of it. A line or a picture that sticks out stays whole and is counted.
 * NULL: nothing of the object shows.
 */
static struct vd_obj *clipped(struct reader *r, const struct state *st, struct vd_obj *o)
{
    for (int i = 0; o && i < st->nclip; i++) {
        struct vd_obj *c = clip_shape(r, st->clip[i].id, st->clip[i].m);
        struct vd_box cb, ob;
        if (!c || !vd_bounds(c, &cb) || !vd_bounds(o, &ob)) {
            (*r->skipped)++;
            vd_obj_free(c);
            continue;
        }
        double half = o->stroke >> 24 ? o->width / 2 : 0;
        if (ob.x1 + half <= cb.x0 || ob.x0 - half >= cb.x1 || ob.y1 + half <= cb.y0 || ob.y0 - half >= cb.y1) {
            vd_obj_free(o);
            o = NULL;
        } else if (upright_rect(c, &cb) && ob.x0 - half >= cb.x0 - 0.5 && ob.x1 + half <= cb.x1 + 0.5 && ob.y0 - half >= cb.y0 - 0.5 && ob.y1 + half <= cb.y1 + 0.5) {
            /* all of it shows */
        } else if (!o->img && !(o->stroke >> 24) && (o->fill >> 24 || o->grad.type)) {
            const struct vd_obj *two[2] = { o, c };
            const char *why = "";
            struct vd_obj *cut = vb_combine(two, 2, VB_INTERSECT, &why);
            if (cut) {
                cut->layer = o->layer;
                cut->group = o->group;
                vd_obj_free(o);
                o = cut;
            } else if (!strcmp(why, "Nothing would be left")) {
                vd_obj_free(o);
                o = NULL;
            } else {
                (*r->skipped)++;
            }
        } else {
            (*r->skipped)++;
        }
        vd_obj_free(c);
    }
    return o;
}

/* An object read, into the drawing. */
static void put(struct reader *r, const struct state *st, struct vd_obj *o)
{
    o = clipped(r, st, o);
    if (!o)
        return;
    if (vd_add(r->d, o))
        r->last = o;
    else
        (*r->skipped)++;
}

static void add_shape(struct reader *r, const struct state *st, struct vd_obj *o)
{
    struct vd_doc *d = r->d;
    const struct grads *gs = r->gs;
    int *skipped = r->skipped;
    if (!o)
        return;
    int nodes = 0;
    for (int i = 0; i < o->nsub; i++)
        nodes += o->sub[i].n;
    if (nodes < 1) {
        vd_obj_free(o);
        return;
    }
    o->fill = with_alpha(st->fill, st->fill_op);
    o->stroke = with_alpha(st->stroke, st->stroke_op);
    o->opacity = st->opacity;
    o->round = st->round;
    o->evenodd = st->evenodd;
    o->group = st->group;
    if (st->grad[0] && !grad_apply(gs, st->grad, o, &o->grad, d->w, d->h, st->fill_op, skipped))
        (*skipped)++;
    if (st->sgrad[0] && !grad_apply(gs, st->sgrad, o, &o->sgrad, d->w, d->h, st->stroke_op, skipped))
        (*skipped)++;
    if (st->ndash && st->width > 0) {
        o->ndash = st->ndash;
        for (int i = 0; i < st->ndash; i++)
            o->dash[i] = st->dash[i] / st->width;
        o->dash_off = st->dash_off / st->width;
    }
    /* the stroke is scaled by the transform as far as one number can say it */
    o->width = st->width * sqrt(fabs(st->m.a * st->m.d - st->m.b * st->m.c));
    vd_transform(o, st->m);
    o->layer = st->layer - 1;
    put(r, st, o);
}

/* An <image> that carries its picture; one that names another file is not followed. */
static void image_shape(struct reader *r, const struct tag *t, const struct state *st)
{
    int *skipped = r->skipped;
    double vw = r->vw, vh = r->vh;
    const char *h = tget(t, "href") ? tget(t, "href") : tget(t, "xlink:href"), *b = h && !strncmp(h, "data:image/", 11) ? strstr(h, ";base64,") : NULL;
    const char *why;
    size_t n = 0;
    uint8_t *file = b ? base64_bytes(b + 8, &n) : NULL;
    struct vd_image *im = file ? vd_image_new(file, n, &why) : NULL;
    free(file);
    if (!im) {
        (*skipped)++;
        return;
    }
    double w = length(tget(t, "width"), vw), hh = length(tget(t, "height"), vh), x = length(tget(t, "x"), vw), y = length(tget(t, "y"), vh);
    if (!(w > 0))
        w = im->w;
    if (!(hh > 0))
        hh = im->h;
    const char *par = tget(t, "preserveAspectRatio");
    if (!par || !strstr(par, "none")) {                     /* "meet": the whole picture, in the middle of the box */
        double k = fmin(w / im->w, hh / im->h);
        x += (w - im->w * k) / 2;
        y += (hh - im->h * k) / 2;
        w = im->w * k;
        hh = im->h * k;
    }
    struct vd_obj *o = vd_image_obj(im, x, y, w, hh);
    if (!o) {
        (*skipped)++;
        return;
    }
    o->opacity = st->opacity;
    vd_transform(o, st->m);
    o->layer = st->layer - 1;
    put(r, st, o);
}

/* The outline an element of a shape says, in its own coordinates; NULL: not a shape, or an empty one. */
static struct vd_obj *geometry(const struct tag *t, double vw, double vh)
{
    struct vd_obj *o = NULL;
    struct vd_sub *s;
    const char *n = t->name;
    if (!strcmp(n, "path")) {
        o = vd_obj_new();
        if (o)
            path_data(o, tget(t, "d"));
    } else if (!strcmp(n, "rect")) {
        double w = length(tget(t, "width"), vw), h = length(tget(t, "height"), vh);
        const char *ax = tget(t, "rx"), *ay = tget(t, "ry");
        double rx = length(ax ? ax : ay, vw), ry = length(ay ? ay : ax, vh);
        if (w > 0 && h > 0 && (s = one_sub(&o))) {
            double x = length(tget(t, "x"), vw), y = length(tget(t, "y"), vh);
            rect_sub(s, x, y, w, h, rx, ry);
            if (rx == ry)                                   /* its corners can still be changed */
                o->rr = (struct vd_rrect){ true, w, h, fmin(fmax(rx, 0), fmin(w, h) / 2), { 1, 0, 0, 1, x, y } };
        }
    } else if (!strcmp(n, "circle") || !strcmp(n, "ellipse")) {
        bool circle = n[0] == 'c';
        double rx = length(tget(t, circle ? "r" : "rx"), vw), ry = length(tget(t, circle ? "r" : "ry"), vh);
        if (rx > 0 && ry > 0 && (s = one_sub(&o)))
            ellipse_sub(s, length(tget(t, "cx"), vw), length(tget(t, "cy"), vh), rx, ry);
    } else if (!strcmp(n, "line")) {
        if ((s = one_sub(&o))) {
            vd_node_add(s, length(tget(t, "x1"), vw), length(tget(t, "y1"), vh));
            vd_node_add(s, length(tget(t, "x2"), vw), length(tget(t, "y2"), vh));
        }
    } else if (!strcmp(n, "polyline") || !strcmp(n, "polygon")) {
        if ((s = one_sub(&o))) {
            points_attr(s, tget(t, "points"));
            s->closed = !strcmp(n, "polygon");
        }
    }
    return o;
}

static void shape(struct reader *r, const struct tag *t, const struct state *st)
{
    struct vd_obj *o = geometry(t, r->vw, r->vh);
    if (o && !strcmp(t->name, "path")) {
        text_attrs(t, o);
        rect_attrs(t, o);
    }
    add_shape(r, st, o);
}

/* A <text> of another program: its characters (tags inside are dropped, blanks run together), set in a font we have. */
static const char *foreign_text(struct reader *r, const struct tag *t, const struct state *st, const char *p)
{
    struct vd_doc *d = r->d;
    const char *end = r->end;
    char raw[VD_TEXT_MAX], v[128];
    size_t k = 0;
    int depth = 1;
    while (p < end && depth) {
        if (*p == '<') {
            const char *q = memchr(p, '>', (size_t)(end - p));
            if (!q)
                return end;
            if (p[1] == '/')
                depth--;
            else if (p[1] != '!' && q[-1] != '/')
                depth++;
            p = q + 1;
            continue;
        }
        bool blank = isspace((unsigned char)*p);
        if (k + 1 < sizeof(raw) && !(blank && (!k || raw[k - 1] == ' ')))
            raw[k++] = blank ? ' ' : *p;
        p++;
    }
    while (k && raw[k - 1] == ' ')
        k--;
    raw[k] = 0;
    struct vd_obj *o = vd_obj_new();
    struct vd_text *x = o ? calloc(1, sizeof(*x)) : NULL;
    if (!x || !k) {
        free(x);
        vd_obj_free(o);
        return p;
    }
    o->text = x;
    unescape(raw, x->s, sizeof(x->s));
    x->size = prop(t, "font-size", v, sizeof(v)) ? fmin(fmax(length(v, 16), 1), 2000) : 16;
    if (prop(t, "font-family", v, sizeof(v))) {
        char *f = v;
        while (*f == ' ' || *f == '\'' || *f == '"')
            f++;
        f[strcspn(f, ",'\"")] = 0;
        snprintf(x->family, sizeof(x->family), "%.63s", f);
    }
    x->bold = prop(t, "font-weight", v, sizeof(v)) && (strstr(v, "bold") || atoi(v) >= 600);
    x->italic = prop(t, "font-style", v, sizeof(v)) && (strstr(v, "italic") || strstr(v, "oblique"));
    if (prop(t, "text-anchor", v, sizeof(v)))
        x->align = strstr(v, "middle") ? 1 : strstr(v, "end") ? 2 : 0;
    x->m = (struct vd_mat){ 1, 0, 0, 1, length(tget(t, "x"), d->w), length(tget(t, "y"), d->h) };
    if (vt_build(o))
        add_shape(r, st, o);
    else
        vd_obj_free(o);
    return p;
}

/* Where the next object read goes: its layer of the file, or one made for those outside (in the file's order). */
static void layer_for(struct vd_doc *d, struct state *st, bool *loose)
{
    if (st->layer)
        return;
    if (!*loose && d->nlayer < VD_MAX_LAYERS) {
        struct vd_layer *l = &d->layer[d->nlayer++];
        memset(l, 0, sizeof(*l));
        snprintf(l->name, sizeof(l->name), tr("Layer %d"), d->nlayer);
        *loose = true;
    }
    st->layer = d->nlayer;
}

char *vd_gzip(const char *in, size_t n, size_t *outn)
{
    size_t body = 0;
    uint8_t *z = lm_deflate_buf((const uint8_t *)in, n, 9, &body);
    uint8_t *out = z ? malloc(body + 18) : NULL;
    if (out) {
        static const uint8_t head[10] = { 0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 3 };
        uint32_t crc = lm_crc32(0, (const uint8_t *)in, n);
        memcpy(out, head, 10);
        memcpy(out + 10, z, body);
        for (int i = 0; i < 4; i++) {
            out[10 + body + i] = (uint8_t)(crc >> 8 * i);
            out[14 + body + i] = (uint8_t)((uint32_t)n >> 8 * i);
        }
        *outn = body + 18;
    }
    free(z);
    return (char *)out;
}

/* The inside of a gzip file (malloc'd, NUL ended), NULL: broken or bigger than `max`. */
static char *gunzip(const uint8_t *g, size_t len, size_t max, size_t *outlen)
{
    if (len < 18 || g[2] != 8)
        return NULL;
    int flg = g[3];
    size_t at = 10;
    if (flg & 4)
        at += 2 + (size_t)(g[10] | g[11] << 8);
    for (int bit = 8; bit <= 16; bit <<= 1)             /* a name, a comment */
        if (flg & bit) {
            while (at < len && g[at])
                at++;
            at++;
        }
    if (flg & 2)
        at += 2;
    if (at + 8 > len)
        return NULL;
    size_t size = (size_t)g[len - 4] | (size_t)g[len - 3] << 8 | (size_t)g[len - 2] << 16 | (size_t)g[len - 1] << 24;
    char *out = size <= max ? malloc(size + 1) : NULL;
    if (!out || lm_inflate_raw(g + at, len - at - 8, (uint8_t *)out, size) != 0) {
        free(out);
        return NULL;
    }
    out[size] = 0;
    *outlen = size;
    return out;
}

static struct vd_doc *svg_read(const char *buf, size_t len, int *skipped, char *err, size_t errsz);

struct vd_doc *vd_svg_read(const char *buf, size_t len, int *skipped, char *err, size_t errsz)
{
    if (len < 2 || (uint8_t)buf[0] != 0x1f || (uint8_t)buf[1] != 0x8b)
        return svg_read(buf, len, skipped, err, errsz);
    size_t n = 0;
    char *text = gunzip((const uint8_t *)buf, len, 64u << 20, &n);
    if (!text) {
        *skipped = 0;
        snprintf(err, errsz, tr("a broken (or too big) compressed file"));
        return NULL;
    }
    struct vd_doc *d = svg_read(text, n, skipped, err, errsz);
    free(text);
    return d;
}

/* The letters `o` become part of `run`. */
static void join(struct vd_doc *d, struct vd_obj *run, struct vd_obj *o)
{
    for (int i = 0; i < o->nsub; i++) {
        struct vd_sub *s = vd_sub_add(run);
        if (!s)
            return;
        *s = o->sub[i];
        memset(&o->sub[i], 0, sizeof(o->sub[i]));
    }
    for (int i = d->n - 1; i >= 0; i--)
        if (d->obj[i] == o) {
            vd_remove(d, i);
            break;
        }
}

/*
 * The elements from `p` on, inside `base`: to the end of the file, or (single) only the element there with what it holds, which is how a
 * <use> draws what it names.
 */
static void walk(struct reader *r, const char *p, const struct state *base, bool single, int nest)
{
    struct tag *t = calloc(1, sizeof(*t));
    struct state st[MAX_DEPTH];
    struct vd_doc *d = r->d;
    int *skipped = r->skipped;
    int depth = 0, unread = 0, hide = 0;
    bool begun = false;
    struct vd_obj *run = NULL;                  /* the letters being gathered */
    st[0] = *base;
    while (t && (p = next_tag(p, r->end, t)) && ++r->seen < MAX_TAGS) {
        if (hide) {                                             /* inside something that is not drawn */
            hide += t->closing ? -1 : t->self ? 0 : 1;
            continue;
        }
        if (t->closing) {
            run = NULL;
            if (unread > 0)
                unread--;
            else if (depth > 0)
                depth--;
            if (single && !depth)
                break;
            continue;
        }
        const char *n = t->name;
        bool first = single && !begun;                          /* the element a <use> names */
        begun = true;
        if (!strcmp(n, "g") || !strcmp(n, "a") || !strcmp(n, "svg") || !strcmp(n, "switch") || (first && !strcmp(n, "symbol"))) {
            run = NULL;
            if (t->self) {
                if (first)
                    break;
                continue;
            }
            if (depth + 1 >= MAX_DEPTH) {
                unread++;
                continue;
            }
            st[depth + 1] = st[depth];
            depth++;
            style_apply(t, &st[depth], skipped);
            const char *mode = tget(t, "inkscape:groupmode"), *name = tget(t, "data-layer");
            if ((name || (mode && !strcmp(mode, "layer"))) && !st[depth].layer && d->nlayer < VD_MAX_LAYERS) {
                if (!name)
                    name = tget(t, "inkscape:label");
                struct vd_layer *l = &d->layer[d->nlayer++];
                memset(l, 0, sizeof(*l));
                if (name)
                    unescape(name, l->name, sizeof(l->name));
                if (!l->name[0])
                    snprintf(l->name, sizeof(l->name), tr("Layer %d"), d->nlayer);
                l->locked = tget(t, "data-locked") != NULL;
                l->hidden = st[depth].hidden && !st[depth - 1].hidden;
                st[depth].hidden = st[depth - 1].hidden;        /* (a hidden layer's objects are kept) */
                st[depth].layer = d->nlayer;
                r->loose = false;
            }
            if (tget(t, "data-group") && !st[depth].group) {
                st[depth].group = ++r->group;
            }
            continue;
        }
        if (!strcmp(n, "path") || !strcmp(n, "rect") || !strcmp(n, "circle") || !strcmp(n, "ellipse") || !strcmp(n, "line") ||
            !strcmp(n, "polyline") || !strcmp(n, "polygon")) {
            struct state one = st[depth];
            style_apply(t, &one, skipped);
            if (tget(t, "data-page") && !d->n) {                /* our own page background */
                d->bg = with_alpha(one.fill, one.fill_op);
            } else if (!one.hidden) {
                layer_for(d, &one, &r->loose);
                shape(r, t, &one);
            } else {
                (*skipped)++;
            }
            if (single && !depth)
                break;
            run = NULL;
            if (!t->self)
                hide = 1;
            continue;
        }
        if (!strcmp(n, "use")) {
            struct state one = st[depth];
            style_apply(t, &one, skipped);
            const char *h = tget(t, "href") ? tget(t, "href") : tget(t, "xlink:href");
            const char *at = h && *h == '#' ? ident_find(r, h + 1) : NULL;
            if (!at || nest >= MAX_USE) {
                (*skipped)++;
            } else if (!one.hidden) {
                layer_for(d, &one, &r->loose);
                one.m = mul(one.m, (struct vd_mat){ 1, 0, 0, 1, length(tget(t, "x"), r->vw), length(tget(t, "y"), r->vh) });
                bool glyph = !strncmp(h, "#glyph", 6);
                r->last = NULL;
                walk(r, at, &one, true, nest + 1);
                /* the letters of a line of a converted PDF are one shape */
                struct vd_obj *o = r->last;
                if (glyph && !o)
                    ;                                   /* (a space has no outline) */
                else if (glyph && run && o != run && o->layer == run->layer && o->fill == run->fill && o->stroke == run->stroke && o->opacity == run->opacity &&
                    !o->grad.type && !run->grad.type)
                    join(d, run, o);
                else
                    run = glyph ? o : NULL;
            }
            if (single && !depth)
                break;
            if (!t->self)
                hide = 1;
            continue;
        }
        run = NULL;
        if (!strcmp(n, "image")) {
            struct state one = st[depth];
            style_apply(t, &one, skipped);
            if (!one.hidden) {
                layer_for(d, &one, &r->loose);
                image_shape(r, t, &one);
            } else {
                (*skipped)++;
            }
            if (single && !depth)
                break;
            if (!t->self)
                hide = 1;
            continue;
        }
        if (!strcmp(n, "metadata") && tget(t, "data-guides")) {
            const char *g = tget(t, "data-guides");
            while (*g && d->nguide < VD_MAX_GUIDES) {
                char kind = *g++;
                double at;
                if ((kind == 'v' || kind == 'h') && next_num(&g, &at)) {
                    d->guide[d->nguide].vertical = kind == 'v';
                    d->guide[d->nguide++].at = at;
                }
            }
        }
        if (!strcmp(n, "text") && !t->self) {
            struct state one = st[depth];
            style_apply(t, &one, skipped);
            if (!one.hidden)
                layer_for(d, &one, &r->loose), p = foreign_text(r, t, &one, p);
            else
                hide = 1;
            (*skipped)++;                                       /* the font and the spacing are ours: not the same file any more */
            continue;
        }
        /* everything else is not drawn and not kept */
        if (strcmp(n, "defs") && strcmp(n, "linearGradient") && strcmp(n, "radialGradient") && strcmp(n, "title") && strcmp(n, "desc") && strcmp(n, "metadata") && strcmp(n, "namedview") && strcmp(n, "symbol") && strcmp(n, "clipPath") && strcmp(n, "mask"))
            (*skipped)++;
        if (single && !depth)
            break;
        if (!t->self)
            hide = 1;
    }
    if (t) {
        tag_clear(t);
        free(t);
    }
}

static struct vd_doc *svg_read(const char *buf, size_t len, int *skipped, char *err, size_t errsz)
{
    const char *p = buf, *end = buf + len;
    struct tag *t = calloc(1, sizeof(*t));
    struct grads gs = { 0 };
    struct reader r = { .buf = buf, .end = end, .skipped = skipped, .gs = &gs };
    struct state base = { .m = { 1, 0, 0, 1, 0, 0 }, .fill = 0xff000000u, .width = 1, .opacity = 1, .fill_op = 1, .stroke_op = 1 };
    struct vd_doc *d = NULL;
    *skipped = 0;
    if (t) {
        grads_read(&gs, buf, end, t);
        idents_read(&r, t);
    }
    while (t && (p = next_tag(p, end, t)) && ++r.seen < MAX_TAGS) {
        if (t->closing || strcmp(t->name, "svg"))
            continue;
        double bx = 0, by = 0, bw = 0, bh = 0;
        const char *vb = tget(t, "viewBox");
        if (vb && !(next_num(&vb, &bx) && next_num(&vb, &by) && next_num(&vb, &bw) && next_num(&vb, &bh)))
            bw = bh = 0;
        double w = length(tget(t, "width"), bw > 0 ? bw : 512), h = length(tget(t, "height"), bh > 0 ? bh : 512);
        if (w <= 0)
            w = bw > 0 ? bw : 512;
        if (h <= 0)
            h = bh > 0 ? bh : 512;
        d = vd_doc_new((int)ceil(fmin(w, VD_MAX_PAGE)), (int)ceil(fmin(h, VD_MAX_PAGE)));
        if (!d)
            break;
        r.d = d;
        d->bg = 0;
        d->nlayer = 0;
        r.vw = bw > 0 ? bw : w;
        r.vh = bh > 0 ? bh : h;
        if (bw > 0 && bh > 0) {                             /* viewBox, "xMidYMid meet" */
            double k = fmin(d->w / bw, d->h / bh);
            base.m = (struct vd_mat){ k, 0, 0, k, (d->w - bw * k) / 2 - bx * k, (d->h - bh * k) / 2 - by * k };
        }
        style_apply(t, &base, skipped);
        if (!t->self)
            walk(&r, p, &base, false, 0);
        break;
    }
    free(gs.g);
    free(r.ids);
    if (t) {
        tag_clear(t);
        free(t);
    }
    if (!d) {
        snprintf(err, errsz, tr("not an SVG drawing"));
    } else {
        d->next_group = r.group + 1;
        if (!d->nlayer) {
            d->nlayer = 1;
            snprintf(d->layer[0].name, sizeof(d->layer[0].name), tr("Layer 1"));
        }
        d->active = d->nlayer - 1;
    }
    return d;
}
