/* vecbool.c - see vecbool.h */
#include "vecbool.h"
#include "../src/lang.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SEGS 6000                   /* of the shapes put in */
#define MAX_CUTS 60000
/* How close (page pixels) is the same place, and how far to each side of a piece one looks. Where outlines run very close to one another a
 * pair can fail; vb_combine then tries the next. */
static const struct { double near, side; } TRIES[] = { { 0.01, 0.03 }, { 0.002, 0.006 }, { 0.03, 0.09 }, { 0.0004, 0.0013 }, { 0.006, 0.0075 } };
static double NEAR, SIDE_STEP;
#define MAX_SHAPES 256

struct cubic { struct vd_pt p[4]; };

struct seg {
    struct cubic c;
    int shape;
    struct vd_box box;                  /* of the four points: the curve stays inside */
    struct vd_pt *flat;                 /* n + 1 points, at t = i / n */
    int n;
};

struct cut { int seg; double t; };

struct piece {
    struct cubic c;
    int from, to;                       /* vertices */
    bool keep, used;
};

struct work {
    struct seg *seg;
    int nseg, capseg;
    struct cut *cut;
    int ncut, capcut;
    struct piece *pc;
    int npc, cappc;
    struct vd_pt *v;
    int nv, capv;
    bool full;
};

static struct vd_pt at(const struct cubic *c, double t)
{
    double u = 1 - t, a = u * u * u, b = 3 * u * u * t, d = 3 * u * t * t, e = t * t * t;
    return (struct vd_pt){ a * c->p[0].x + b * c->p[1].x + d * c->p[2].x + e * c->p[3].x, a * c->p[0].y + b * c->p[1].y + d * c->p[2].y + e * c->p[3].y };
}

static struct vd_pt slope(const struct cubic *c, double t)
{
    double u = 1 - t, a = 3 * u * u, b = 6 * u * t, d = 3 * t * t;
    return (struct vd_pt){ a * (c->p[1].x - c->p[0].x) + b * (c->p[2].x - c->p[1].x) + d * (c->p[3].x - c->p[2].x),
                           a * (c->p[1].y - c->p[0].y) + b * (c->p[2].y - c->p[1].y) + d * (c->p[3].y - c->p[2].y) };
}

/* A straight segment: its handles lie on its ends. */
static bool straight(const struct cubic *c)
{
    return hypot(c->p[1].x - c->p[0].x, c->p[1].y - c->p[0].y) < 1e-9 && hypot(c->p[2].x - c->p[3].x, c->p[2].y - c->p[3].y) < 1e-9;
}

static void *room(void *a, int n, int *cap, size_t size, int max, bool *full)
{
    if (n < *cap)
        return a;
    int c = *cap ? *cap * 2 : 64;
    void *g = n < max ? realloc(a, (size_t)c * size) : NULL;
    if (!g) {
        *full = true;
        return a;
    }
    *cap = c;
    return g;
}

static void add_seg(struct work *w, struct vd_pt a, struct vd_pt b, struct vd_pt c, struct vd_pt d, int shape)
{
    if (hypot(d.x - a.x, d.y - a.y) < 1e-7 && hypot(b.x - a.x, b.y - a.y) < 1e-7 && hypot(c.x - a.x, c.y - a.y) < 1e-7)
        return;
    w->seg = room(w->seg, w->nseg, &w->capseg, sizeof(*w->seg), MAX_SEGS, &w->full);
    if (w->full)
        return;
    struct seg *s = &w->seg[w->nseg];
    *s = (struct seg){ .c = { { a, b, c, d } }, .shape = shape, .box = { a.x, a.y, a.x, a.y } };
    for (int i = 1; i < 4; i++) {
        s->box.x0 = fmin(s->box.x0, s->c.p[i].x);
        s->box.y0 = fmin(s->box.y0, s->c.p[i].y);
        s->box.x1 = fmax(s->box.x1, s->c.p[i].x);
        s->box.y1 = fmax(s->box.y1, s->c.p[i].y);
    }
    double m = fmax(hypot(a.x - 2 * b.x + c.x, a.y - 2 * b.y + c.y), hypot(b.x - 2 * c.x + d.x, b.y - 2 * c.y + d.y));
    double k = ceil(sqrt(0.75 * m / 0.003));
    s->n = straight(&s->c) ? 1 : !(k >= 2) ? 2 : k > 400 ? 400 : (int)k;
    s->flat = malloc((size_t)(s->n + 1) * sizeof(*s->flat));
    if (!s->flat) {
        w->full = true;
        return;
    }
    for (int i = 0; i <= s->n; i++)
        s->flat[i] = i == s->n ? d : at(&s->c, (double)i / s->n);
    w->nseg++;
}

static void add_cut(struct work *w, int seg, double t)
{
    if (!(t > 1e-6 && t < 1 - 1e-6))
        return;
    w->cut = room(w->cut, w->ncut, &w->capcut, sizeof(*w->cut), MAX_CUTS, &w->full);
    if (!w->full)
        w->cut[w->ncut++] = (struct cut){ seg, t };
}

/* The parameter of a straight segment's point that lies `k` of the way along it (at() of one is not even in t). */
static double line_t(double k)
{
    k = k < 0 ? 0 : k > 1 ? 1 : k;
    double lo = 0, hi = 1;
    for (int i = 0; i < 50; i++) {
        double m = (lo + hi) / 2;
        if (m * m * (3 - 2 * m) < k)
            lo = m;
        else
            hi = m;
    }
    return (lo + hi) / 2;
}

/* Where the curves cross: found on their flat lines, then made exact. Running along one another is not crossing (ends() sees to that). */
static void cross(struct work *w, int i, int j)
{
    const struct seg *a = &w->seg[i], *b = &w->seg[j];
    for (int x = 0; x < a->n; x++) {
        struct vd_pt p = a->flat[x], r = { a->flat[x + 1].x - p.x, a->flat[x + 1].y - p.y };
        if (fmin(p.x, p.x + r.x) > b->box.x1 + NEAR || fmax(p.x, p.x + r.x) < b->box.x0 - NEAR || fmin(p.y, p.y + r.y) > b->box.y1 + NEAR ||
            fmax(p.y, p.y + r.y) < b->box.y0 - NEAR)
            continue;
        for (int y = 0; y < b->n; y++) {
            struct vd_pt q = b->flat[y], s = { b->flat[y + 1].x - q.x, b->flat[y + 1].y - q.y };
            double den = r.x * s.y - r.y * s.x, len = hypot(r.x, r.y) * hypot(s.x, s.y);
            if (!(fabs(den) > 1e-6 * len))
                continue;
            double u = ((q.x - p.x) * s.y - (q.y - p.y) * s.x) / den, v = ((q.x - p.x) * r.y - (q.y - p.y) * r.x) / den;
            if (u < -1e-9 || u > 1 + 1e-9 || v < -1e-9 || v > 1 + 1e-9)
                continue;
            bool la = straight(&a->c), lb = straight(&b->c);
            double t = la ? line_t(u) : (x + u) / a->n, z = lb ? line_t(v) : (y + v) / b->n;
            for (int k = 0; k < 8; k++) {           /* Newton, on the curves themselves */
                struct vd_pt e = at(&a->c, t), f = at(&b->c, z), de = slope(&a->c, t), df = slope(&b->c, z);
                double d = de.x * -df.y + df.x * de.y;
                if (!(fabs(d) > 1e-9))
                    break;
                double dt = ((f.x - e.x) * -df.y + df.x * (f.y - e.y)) / d, dz = (de.x * (f.y - e.y) - de.y * (f.x - e.x)) / d;
                if (fabs(dt) > 0.2 || fabs(dz) > 0.2)
                    break;
                t = fmin(fmax(t + dt, 0), 1);
                z = fmin(fmax(z + dz, 0), 1);
            }
            add_cut(w, i, t);
            add_cut(w, j, z);
        }
    }
}

/* An end of one segment lying on another splits it: T joints, and edges that run along one another. */
static void ends(struct work *w, int i, int j)
{
    const struct seg *a = &w->seg[i], *b = &w->seg[j];
    for (int e = 0; e < 2; e++) {
        struct vd_pt p = a->c.p[e ? 3 : 0];
        if (p.x < b->box.x0 - NEAR || p.x > b->box.x1 + NEAR || p.y < b->box.y0 - NEAR || p.y > b->box.y1 + NEAR)
            continue;
        double best = NEAR, where = -1;
        for (int y = 0; y < b->n; y++) {
            struct vd_pt q = b->flat[y], s = { b->flat[y + 1].x - q.x, b->flat[y + 1].y - q.y };
            double l = s.x * s.x + s.y * s.y, v = l > 0 ? ((p.x - q.x) * s.x + (p.y - q.y) * s.y) / l : 0;
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            double d = hypot(p.x - q.x - s.x * v, p.y - q.y - s.y * v);
            if (d < best) {
                best = d;
                where = straight(&b->c) ? line_t(v) : (y + v) / b->n;
            }
        }
        if (where >= 0)
            add_cut(w, j, where);
    }
}

static int vertex(struct work *w, struct vd_pt p)
{
    for (int i = w->nv - 1; i >= 0; i--)
        if (fabs(w->v[i].x - p.x) < 2 * NEAR && fabs(w->v[i].y - p.y) < 2 * NEAR)
            return i;
    w->v = room(w->v, w->nv, &w->capv, sizeof(*w->v), MAX_CUTS * 2, &w->full);
    if (w->full)
        return 0;
    w->v[w->nv] = p;
    return w->nv++;
}

/* The part of the curve from t0 to t1. */
static struct cubic part(const struct cubic *c, double t0, double t1)
{
    struct vd_pt a = at(c, t0), d = at(c, t1);
    if (straight(c))
        return (struct cubic){ { a, a, d, d } };
    struct vd_pt da = slope(c, t0), dd = slope(c, t1);
    double k = (t1 - t0) / 3;
    return (struct cubic){ { a, { a.x + da.x * k, a.y + da.y * k }, { d.x - dd.x * k, d.y - dd.y * k }, d } };
}

static void add_piece(struct work *w, struct cubic c)
{
    int from = vertex(w, c.p[0]), to = vertex(w, c.p[3]);
    struct vd_pt mid = at(&c, 0.5);
    if (from == to && hypot(mid.x - c.p[0].x, mid.y - c.p[0].y) < 3 * NEAR)
        return;
    /* the two ends move to the shared vertices, their handles with them */
    struct vd_pt a = w->v[from], d = w->v[to];
    c.p[1].x += a.x - c.p[0].x;
    c.p[1].y += a.y - c.p[0].y;
    c.p[2].x += d.x - c.p[3].x;
    c.p[2].y += d.y - c.p[3].y;
    c.p[0] = a;
    c.p[3] = d;
    mid = at(&c, 0.5);
    for (int i = 0; i < w->npc; i++) {                  /* the same edge of two shapes counts once */
        const struct piece *o = &w->pc[i];
        if ((o->from == from && o->to == to) || (o->from == to && o->to == from)) {
            struct vd_pt m = at(&o->c, 0.5);
            if (hypot(m.x - mid.x, m.y - mid.y) < 4 * NEAR)
                return;
        }
    }
    w->pc = room(w->pc, w->npc, &w->cappc, sizeof(*w->pc), MAX_CUTS, &w->full);
    if (!w->full)
        w->pc[w->npc++] = (struct piece){ .c = c, .from = from, .to = to };
}

/* Is (x, y) in the result? */
static bool inside(const struct work *w, const struct vd_obj *const *obj, int n, int op, double x, double y)
{
    int wind[MAX_SHAPES] = { 0 }, hits[MAX_SHAPES] = { 0 };
    for (int i = 0; i < w->nseg; i++) {
        const struct seg *s = &w->seg[i];
        if (y < s->box.y0 || y > s->box.y1 || x > s->box.x1)
            continue;
        for (int k = 0; k < s->n; k++) {
            struct vd_pt a = s->flat[k], b = s->flat[k + 1];
            if ((a.y <= y) != (b.y <= y) && a.x + (y - a.y) / (b.y - a.y) * (b.x - a.x) > x) {
                wind[s->shape] += b.y > a.y ? 1 : -1;
                hits[s->shape]++;
            }
        }
    }
    int count = 0;
    bool first = false;
    for (int i = 0; i < n; i++) {
        bool in = obj[i]->evenodd ? hits[i] & 1 : wind[i] != 0;
        count += in;
        if (!i)
            first = in;
    }
    return op == VB_UNION ? count > 0 : op == VB_SUBTRACT ? first && count == 1 : op == VB_INTERSECT ? count == n : count & 1;
}

static int by_cut(const void *x, const void *y)
{
    const struct cut *a = x, *b = y;
    return a->seg != b->seg ? a->seg - b->seg : a->t < b->t ? -1 : a->t > b->t;
}

static struct cubic turned(struct cubic c)
{
    return (struct cubic){ { c.p[3], c.p[2], c.p[1], c.p[0] } };
}

/* The way a curve leaves its start (dir 0) or arrives at its end (1). */
static double heading(const struct cubic *c, int end)
{
    for (int k = 1; k < 4; k++) {
        double dx = end ? c->p[3].x - c->p[3 - k].x : c->p[k].x - c->p[0].x, dy = end ? c->p[3].y - c->p[3 - k].y : c->p[k].y - c->p[0].y;
        if (hypot(dx, dy) > 1e-6)
            return atan2(dy, dx);
    }
    return 0;
}

/* The kept pieces (inside on their left) strung into outlines of `o`. False when one does not close. */
static bool string_up(struct work *w, struct vd_obj *o)
{
    for (int first = 0; first < w->npc; first++) {
        if (!w->pc[first].keep || w->pc[first].used)
            continue;
        struct vd_sub *sub = vd_sub_add(o);
        if (!sub)
            return false;
        sub->closed = true;
        int i = first, start = w->pc[first].from;
        struct vd_pt in = w->pc[first].c.p[0];
        for (;;) {
            struct piece *p = &w->pc[i];
            p->used = true;
            struct vd_node node = { p->c.p[0], in, p->c.p[1], false };
            if (!vd_node_insert(sub, sub->n, &node))
                return false;
            in = p->c.p[2];
            if (p->to == start)
                break;
            /* where several go on: the one that turns most towards the inside, so that touching outlines stay apart */
            double back = heading(&p->c, 1) + M_PI, best = 1e9;
            int next = -1;
            for (int k = 0; k < w->npc; k++) {
                const struct piece *q = &w->pc[k];
                if (!q->keep || q->used || q->from != p->to)
                    continue;
                double turn = fmod(back - heading(&q->c, 0) + 4 * M_PI, 2 * M_PI);
                if (turn < best) {
                    best = turn;
                    next = k;
                }
            }
            if (next < 0)
                return false;
            i = next;
        }
        sub->node[0].in = in;
    }
    return true;
}

/* A node in the middle of a straight run says nothing: it goes. Smooth ones are marked. */
static void tidy(struct vd_sub *s)
{
    for (int i = 0; i < s->n && s->n > 3; i++) {
        struct vd_node *n = &s->node[i], *a = &s->node[(i + s->n - 1) % s->n], *b = &s->node[(i + 1) % s->n];
        bool flat = hypot(n->in.x - n->p.x, n->in.y - n->p.y) < 1e-6 && hypot(n->out.x - n->p.x, n->out.y - n->p.y) < 1e-6 &&
                    hypot(a->out.x - a->p.x, a->out.y - a->p.y) < 1e-6 && hypot(b->in.x - b->p.x, b->in.y - b->p.y) < 1e-6;
        double ux = n->p.x - a->p.x, uy = n->p.y - a->p.y, vx = b->p.x - n->p.x, vy = b->p.y - n->p.y;
        if (flat && ux * vx + uy * vy >= 0 && fabs(ux * vy - uy * vx) <= NEAR * hypot(ux + vx, uy + vy)) {
            vd_node_remove(s, i);
            i--;
        }
    }
    for (int i = 0; i < s->n; i++) {
        struct vd_node *n = &s->node[i];
        double ax = n->in.x - n->p.x, ay = n->in.y - n->p.y, bx = n->out.x - n->p.x, by = n->out.y - n->p.y, la = hypot(ax, ay), lb = hypot(bx, by);
        n->smooth = la > 0.01 && lb > 0.01 && (ax * bx + ay * by) / (la * lb) < -0.999;
    }
}

static struct vd_obj *attempt(const struct vd_obj *const *obj, int n, int op, const char **why, bool *unclosed)
{
    struct work w = { 0 };
    struct vd_obj *o = NULL;
    *why = tr("Too much to work out");
    if (n < 2 || n > MAX_SHAPES) {
        *why = n < 2 ? tr("Select two shapes or more") : tr("Too many shapes at once");
        return NULL;
    }
    for (int i = 0; i < n; i++)
        if (obj[i]->img) {
            *why = tr("A picture cannot be joined or cut");
            goto done;
        }
    for (int i = 0; i < n && !w.full; i++) {
        int before = w.nseg;
        for (int k = 0; k < obj[i]->nsub; k++) {
            const struct vd_sub *s = &obj[i]->sub[k];
            for (int j = 0; j < s->n && s->n > 1; j++) {
                const struct vd_node *a = &s->node[j], *b = &s->node[(j + 1) % s->n];
                if (j == s->n - 1 && !s->closed)            /* an open outline is closed straight */
                    add_seg(&w, a->p, a->p, b->p, b->p, i);
                else
                    add_seg(&w, a->p, a->out, b->in, b->p, i);
            }
        }
        double area = 0;
        for (int k = before; k < w.nseg; k++)
            for (int j = 0; j < w.seg[k].n; j++) {
                struct vd_pt a = w.seg[k].flat[j], b = w.seg[k].flat[j + 1];
                area += fabs((a.x - w.seg[before].flat[0].x) * (b.y - w.seg[before].flat[0].y) - (b.x - w.seg[before].flat[0].x) * (a.y - w.seg[before].flat[0].y));
            }
        if (!w.full && !(area > 0.5)) {
            *why = tr("A line has no area to work with");
            goto done;
        }
    }
    for (int i = 0; i < w.nseg && !w.full; i++)
        for (int j = i + 1; j < w.nseg && !w.full; j++) {
            const struct vd_box *a = &w.seg[i].box, *b = &w.seg[j].box;
            if (a->x0 > b->x1 + NEAR || b->x0 > a->x1 + NEAR || a->y0 > b->y1 + NEAR || b->y0 > a->y1 + NEAR)
                continue;
            cross(&w, i, j);
            ends(&w, i, j);
            ends(&w, j, i);
        }
    if (w.ncut)
        qsort(w.cut, (size_t)w.ncut, sizeof(*w.cut), by_cut);
    for (int i = 0, k = 0; i < w.nseg && !w.full; i++) {
        double t = 0;
        for (; k < w.ncut && w.cut[k].seg == i; k++) {
            struct vd_pt a = at(&w.seg[i].c, t), b = at(&w.seg[i].c, w.cut[k].t);
            if (hypot(b.x - a.x, b.y - a.y) < 2 * NEAR)
                continue;
            add_piece(&w, part(&w.seg[i].c, t, w.cut[k].t));
            t = w.cut[k].t;
        }
        add_piece(&w, part(&w.seg[i].c, t, 1));
    }
    if (w.full)
        goto done;
    bool any = false;
    for (int i = 0; i < w.npc; i++) {
        struct piece *p = &w.pc[i];
        struct vd_pt m = at(&p->c, 0.5), d = slope(&p->c, 0.5);
        double l = hypot(d.x, d.y);
        if (!(l > 1e-9)) {
            d = (struct vd_pt){ p->c.p[3].x - p->c.p[0].x, p->c.p[3].y - p->c.p[0].y };
            l = hypot(d.x, d.y);
        }
        if (!(l > 1e-9))
            continue;
        double nx = -d.y / l * SIDE_STEP, ny = d.x / l * SIDE_STEP;
        bool left = inside(&w, obj, n, op, m.x + nx, m.y + ny), right = inside(&w, obj, n, op, m.x - nx, m.y - ny);
        p->keep = left != right;
        if (p->keep && right) {
            p->c = turned(p->c);
            int t = p->from; p->from = p->to; p->to = t;
        }
        any = any || p->keep;
    }
    if (!any) {
        *why = tr("Nothing would be left");
        goto done;
    }
    o = vd_obj_copy(obj[0]);
    if (o) {
        o->rr.on = false;
        vd_clear_path(o);
        free(o->text);
        o->text = NULL;
        o->evenodd = false;
        if (!string_up(&w, o)) {
            vd_obj_free(o);
            o = NULL;
            *why = tr("These outlines could not be worked out (try moving one a little)");
            *unclosed = true;
        } else {
            for (int i = 0; i < o->nsub; i++)
                tidy(&o->sub[i]);
        }
    }
done:
    for (int i = 0; i < w.nseg; i++)
        free(w.seg[i].flat);
    free(w.seg);
    free(w.cut);
    free(w.pc);
    free(w.v);
    return o;
}

struct vd_obj *vb_combine(const struct vd_obj *const *obj, int n, int op, const char **why)
{
    struct vd_obj *o = NULL;
    bool unclosed = true;
    for (size_t i = 0; !o && unclosed && i < sizeof(TRIES) / sizeof(TRIES[0]); i++) {
        NEAR = TRIES[i].near;
        SIDE_STEP = TRIES[i].side;
        unclosed = false;
        o = attempt(obj, n, op, why, &unclosed);
    }
    return o;
}
