/* nn.c - see nn.h. */
#pragma GCC optimize("O3", "unroll-loops")

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nn.h"

#if defined(__x86_64__) && !defined(__SANITIZE_ADDRESS__)
#define FAST __attribute__((target_clones("avx", "default")))
#else
#define FAST
#endif

#define MAX_VALUES 1024
#define MAX_NODES 512
#define MAX_DIM (1 << 14)
#define MAX_ELEMS ((size_t)1 << 26)

enum op { OP_CONV, OP_BN, OP_PRELU, OP_RELU, OP_SIGMOID, OP_MAXPOOL, OP_RESIZE, OP_ADD, OP_SUB, OP_MUL, OP_GEMM, OP_FLATTEN, OP_RESHAPE, OP_TRANSPOSE,
          OP_DROPOUT, OP_N };
static const char *const OP_NAME[OP_N] = { "Conv", "BatchNormalization", "PRelu", "Relu", "Sigmoid", "MaxPool", "Resize", "Add", "Sub", "Mul", "Gemm",
                                           "Flatten", "Reshape", "Transpose", "Dropout" };
static const int OP_INS[OP_N] = { 2, 5, 2, 1, 1, 1, 3, 2, 2, 2, 3, 1, 2, 1, 1 };        /* how many inputs it must have */

struct val {
    char name[96];
    float *f;
    int64_t *i;                             /* a constant of whole numbers (a shape) */
    int dim[4], nd;
    size_t n;
    bool constant, keep;                    /* keep: an output */
    int last_use;
};

struct node {
    enum op op;
    int in[5], nin, out;
    int group, stride[2], pad[4], dil[2], kernel[2], perm[4], trans_b;
    float epsilon;
};

struct nn {
    struct val v[MAX_VALUES];
    struct node node[MAX_NODES];
    int nv, nn, input;
};

/* ---- the file: protocol buffers read by hand ------------------------------------------------------------------------------- */

struct pb {
    const uint8_t *p, *end;
};

static bool pb_varint(struct pb *b, uint64_t *v)
{
    *v = 0;
    for (int s = 0; s < 64 && b->p < b->end; s += 7) {
        uint8_t c = *b->p++;
        *v |= (uint64_t)(c & 127) << s;
        if (c < 128)
            return true;
    }
    return false;
}

/* The next field: its number and kind; a number lands in *num, bytes in *sub. false at the end or on nonsense. */
static bool pb_next(struct pb *b, int *field, int *wire, uint64_t *num, struct pb *sub)
{
    uint64_t key, n;
    if (b->p >= b->end || !pb_varint(b, &key))
        return false;
    *field = (int)(key >> 3);
    *wire = (int)(key & 7);
    *num = 0;
    sub->p = sub->end = b->p;
    if (*wire == 0)
        return pb_varint(b, num);
    if (*wire == 2) {
        if (!pb_varint(b, &n) || n > (uint64_t)(b->end - b->p))
            return false;
    } else if (*wire == 5 || *wire == 1) {
        n = *wire == 5 ? 4 : 8;
        if (n > (uint64_t)(b->end - b->p))
            return false;
    } else
        return false;
    sub->p = b->p;
    sub->end = b->p + n;
    b->p += n;
    if (*wire == 5) {
        uint32_t x;
        memcpy(&x, sub->p, 4);
        *num = x;
    }
    return true;
}

static void pb_string(const struct pb *s, char *out, size_t cap)
{
    size_t n = (size_t)(s->end - s->p);
    if (n >= cap)
        n = cap - 1;
    memcpy(out, s->p, n);
    out[n] = 0;
}

/* Whole numbers, one alone or packed. */
static int pb_ints(int wire, uint64_t num, struct pb s, int64_t *out, int max)
{
    if (wire == 0) {
        if (max > 0)
            out[0] = (int64_t)num;
        return max > 0;
    }
    int n = 0;
    uint64_t v;
    while (n < max && s.p < s.end && pb_varint(&s, &v))
        out[n++] = (int64_t)v;
    return n;
}

static int value(struct nn *net, const char *name)
{
    for (int i = 0; i < net->nv; i++)
        if (!strcmp(net->v[i].name, name))
            return i;
    if (net->nv >= MAX_VALUES)
        return -1;
    snprintf(net->v[net->nv].name, sizeof(net->v[0].name), "%s", name);
    net->v[net->nv].last_use = -1;
    return net->nv++;
}

static bool load_tensor(struct nn *net, struct pb t)
{
    char name[96] = "";
    int64_t dim[8], type = 1;
    int nd = 0, field, wire;
    uint64_t num;
    struct pb s, raw = { 0 }, floats = { 0 }, longs = { 0 };
    while (pb_next(&t, &field, &wire, &num, &s)) {
        if (field == 1)
            nd += pb_ints(wire, num, s, dim + nd, 8 - nd);
        else if (field == 2)
            type = (int64_t)num;
        else if (field == 4)
            floats = s;
        else if (field == 7)
            longs = s;
        else if (field == 8)
            pb_string(&s, name, sizeof(name));
        else if (field == 9)
            raw = s;
    }
    int at = value(net, name);
    if (at < 0 || nd > 4 || (type != 1 && type != 7))
        return false;
    struct val *v = &net->v[at];
    size_t n = 1;
    for (int k = 0; k < nd; k++) {
        if (dim[k] < 0 || dim[k] > (int64_t)MAX_ELEMS || (dim[k] && n > MAX_ELEMS / (size_t)dim[k]))
            return false;
        v->dim[k] = (int)dim[k];
        n *= (size_t)dim[k];
    }
    v->nd = nd;
    v->n = n;
    v->constant = true;
    if (v->f || v->i)
        return false;
    if (type == 1) {
        struct pb from = raw.p ? raw : floats;
        if (n && (!from.p || (size_t)(from.end - from.p) != n * 4))
            return false;
        v->f = malloc(n * 4 + 4);
        if (v->f && n)
            memcpy(v->f, from.p, n * 4);
        return v->f != NULL;
    }
    v->i = calloc(n + 1, 8);
    if (!v->i)
        return false;
    if (raw.p) {
        if ((size_t)(raw.end - raw.p) != n * 8)
            return false;
        memcpy(v->i, raw.p, n * 8);
        return true;
    }
    return pb_ints(2, 0, longs, v->i, (int)n) == (int)n;
}

static bool load_node(struct nn *net, struct pb t, char *err, size_t cap)
{
    if (net->nn >= MAX_NODES)
        return false;
    struct node *n = &net->node[net->nn];
    *n = (struct node){ .out = -1, .group = 1, .stride = { 1, 1 }, .dil = { 1, 1 }, .kernel = { 1, 1 }, .epsilon = 1e-5f };
    char op[32] = "", name[96];
    int field, wire, outs = 0;
    uint64_t num;
    struct pb s;
    while (pb_next(&t, &field, &wire, &num, &s)) {
        if (field == 1 && n->nin < 5) {
            pb_string(&s, name, sizeof(name));
            if ((n->in[n->nin++] = value(net, name)) < 0)
                return false;
        } else if (field == 2 && !outs++) {
            pb_string(&s, name, sizeof(name));
            if ((n->out = value(net, name)) < 0)
                return false;
        } else if (field == 4)
            pb_string(&s, op, sizeof(op));
        else if (field == 5) {
            char what[40] = "";
            int64_t list[4] = { 0 }, one = 0;
            int nl = 0, f2, w2;
            float real = 0;
            uint64_t m;
            struct pb a = s, u;
            while (pb_next(&a, &f2, &w2, &m, &u)) {
                if (f2 == 1)
                    pb_string(&u, what, sizeof(what));
                else if (f2 == 2) {
                    uint32_t x = (uint32_t)m;
                    memcpy(&real, &x, 4);
                } else if (f2 == 3)
                    one = (int64_t)m;
                else if (f2 == 8)
                    nl += pb_ints(w2, m, u, list + nl, 4 - nl);
            }
            for (int k = 0; k < 4; k++)
                if (list[k] < 0 || list[k] > 64)
                    list[k] = 0;
            if (!strcmp(what, "group"))
                n->group = one > 0 && one < MAX_DIM ? (int)one : 1;
            else if (!strcmp(what, "strides"))
                n->stride[0] = (int)list[0], n->stride[1] = (int)list[1];
            else if (!strcmp(what, "pads"))
                for (int k = 0; k < 4; k++)
                    n->pad[k] = (int)list[k];
            else if (!strcmp(what, "dilations"))
                n->dil[0] = (int)list[0], n->dil[1] = (int)list[1];
            else if (!strcmp(what, "kernel_shape"))
                n->kernel[0] = (int)list[0], n->kernel[1] = (int)list[1];
            else if (!strcmp(what, "perm"))
                for (int k = 0; k < 4; k++)
                    n->perm[k] = (int)list[k];
            else if (!strcmp(what, "epsilon"))
                n->epsilon = real;
            else if (!strcmp(what, "transB"))
                n->trans_b = one != 0;
        }
    }
    int k = 0;
    while (k < OP_N && strcmp(op, OP_NAME[k]))
        k++;
    if (k == OP_N || n->out < 0 || n->nin < OP_INS[k] || n->stride[0] < 1 || n->stride[1] < 1 || n->dil[0] < 1 || n->dil[1] < 1 || n->kernel[0] < 1 ||
        n->kernel[1] < 1) {
        snprintf(err, cap, "an operation that is not known here: %s", op);
        return false;
    }
    n->op = (enum op)k;
    net->nn++;
    return true;
}

void nn_free(struct nn *net)
{
    if (!net)
        return;
    for (int i = 0; i < net->nv; i++) {
        free(net->v[i].f);
        free(net->v[i].i);
    }
    free(net);
}

struct nn *nn_load(const char *path, char *err, size_t cap)
{
    snprintf(err, cap, "cannot read %s", path);
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    long size = -1;
    if (!fseek(f, 0, SEEK_END))
        size = ftell(f);
    uint8_t *data = size > 0 && size < (200L << 20) && !fseek(f, 0, SEEK_SET) ? malloc((size_t)size) : NULL;
    bool got = data && fread(data, 1, (size_t)size, f) == (size_t)size;
    fclose(f);
    struct nn *net = got ? calloc(1, sizeof(*net)) : NULL;
    if (!net) {
        free(data);
        return NULL;
    }
    net->input = -1;
    snprintf(err, cap, "%s is not a network this program can run", path);
    struct pb whole = { data, data + size }, graph = { 0 }, s;
    int field, wire;
    uint64_t num;
    while (pb_next(&whole, &field, &wire, &num, &s))
        if (field == 7)
            graph = s;
    bool ok = graph.p != NULL;
    struct pb g = graph;
    while (ok && pb_next(&g, &field, &wire, &num, &s))           /* the constants first: an "input" that is one of them is none */
        if (field == 5)
            ok = load_tensor(net, s);
    g = graph;
    while (ok && pb_next(&g, &field, &wire, &num, &s)) {
        if (field == 1)
            ok = load_node(net, s, err, cap);
        else if (field == 11 || field == 12) {
            struct pb a = s, u;
            char name[96] = "";
            int f2, w2;
            uint64_t m;
            while (pb_next(&a, &f2, &w2, &m, &u))
                if (f2 == 1)
                    pb_string(&u, name, sizeof(name));
            int at = value(net, name);
            if (at < 0)
                ok = false;
            else if (field == 12)
                net->v[at].keep = true;
            else if (!net->v[at].constant)
                net->input = at;
        }
    }
    free(data);
    for (int i = 0; ok && i < net->nn; i++)
        for (int k = 0; k < net->node[i].nin; k++)
            net->v[net->node[i].in[k]].last_use = i;
    if (!ok || net->input < 0 || !net->nn) {
        nn_free(net);
        return NULL;
    }
    return net;
}

/* ---- the operations ------------------------------------------------------------------------------------------------------- */

FAST static void add4(float *restrict o, const float *restrict a, const float *restrict b, const float *restrict c, const float *restrict d, float wa,
                      float wb, float wc, float wd, int n)
{
    for (int i = 0; i < n; i++)
        o[i] += wa * a[i] + wb * b[i] + wc * c[i] + wd * d[i];
}

FAST static void add1(float *restrict o, const float *restrict a, float w, int n)
{
    for (int i = 0; i < n; i++)
        o[i] += w * a[i];
}

static void add_skip(float *restrict o, const float *restrict a, float w, int n, int step)
{
    for (int i = 0; i < n; i++)
        o[i] += w * a[(size_t)i * (size_t)step];
}

struct conv {
    int c, h, w, m, oh, ow, kh, kw, group, sy, sx, dy, dx, pt, pl;
};

static void convolve(const struct conv *q, const float *restrict in, const float *restrict weight, const float *restrict bias, float *restrict out)
{
    int per_in = q->c / q->group, per_out = q->m / q->group;
    size_t plane = (size_t)q->h * (size_t)q->w, oplane = (size_t)q->oh * (size_t)q->ow;
    bool point = q->kh == 1 && q->kw == 1 && q->sy == 1 && q->sx == 1 && !q->pt && !q->pl && q->oh == q->h && q->ow == q->w;
    for (int m = 0; m < q->m; m++) {
        float *o = out + (size_t)m * oplane;
        float start = bias ? bias[m] : 0;
        for (size_t i = 0; i < oplane; i++)
            o[i] = start;
        int first = (m / per_out) * per_in;
        const float *w = weight + (size_t)m * (size_t)per_in * (size_t)q->kh * (size_t)q->kw;
        if (point) {                        /* 1 x 1: a plain sum over the planes, four at a time */
            int k = 0;
            for (; k + 4 <= per_in; k += 4) {
                const float *a = in + (size_t)(first + k) * plane;
                add4(o, a, a + plane, a + 2 * plane, a + 3 * plane, w[k], w[k + 1], w[k + 2], w[k + 3], (int)oplane);
            }
            for (; k < per_in; k++)
                add1(o, in + (size_t)(first + k) * plane, w[k], (int)oplane);
            continue;
        }
        for (int k = 0; k < per_in; k++) {
            const float *a = in + (size_t)(first + k) * plane;
            for (int ky = 0; ky < q->kh; ky++)
                for (int kx = 0; kx < q->kw; kx++) {
                    float v = *w++;
                    int offx = kx * q->dx - q->pl;
                    int x0 = offx >= 0 ? 0 : (-offx + q->sx - 1) / q->sx;
                    int x1 = q->w - offx <= 0 ? 0 : (q->w - offx + q->sx - 1) / q->sx;
                    if (x1 > q->ow)
                        x1 = q->ow;
                    if (x1 <= x0)
                        continue;
                    for (int y = 0; y < q->oh; y++) {
                        int iy = y * q->sy + ky * q->dy - q->pt;
                        if (iy < 0 || iy >= q->h)
                            continue;
                        const float *row = a + (size_t)iy * (size_t)q->w + x0 * q->sx + offx;
                        float *to = o + (size_t)y * (size_t)q->ow + x0;
                        if (q->sx == 1)
                            add1(to, row, v, x1 - x0);
                        else
                            add_skip(to, row, v, x1 - x0, q->sx);
                    }
                }
        }
    }
}

static bool shaped(struct val *v, const int *dim, int nd)
{
    size_t n = 1;
    for (int k = 0; k < nd; k++) {
        if (dim[k] < 1 || n > MAX_ELEMS / (size_t)dim[k])
            return false;
        v->dim[k] = dim[k];
        n *= (size_t)dim[k];
    }
    v->nd = nd;
    v->n = n;
    free(v->f);
    v->f = malloc(n * sizeof(float));
    return v->f != NULL;
}

static bool step(struct nn *net, const struct node *n)
{
    struct val *a = &net->v[n->in[0]], *o = &net->v[n->out];
    const struct val *b = n->nin > 1 ? &net->v[n->in[1]] : NULL;
    if (!a->f || o->constant)
        return false;
    switch (n->op) {
    case OP_CONV: {
        const struct val *bias = n->nin > 2 ? &net->v[n->in[2]] : NULL;
        if (a->nd != 4 || b->nd != 4 || !b->f)
            return false;
        struct conv q = { .c = a->dim[1], .h = a->dim[2], .w = a->dim[3], .m = b->dim[0], .kh = b->dim[2], .kw = b->dim[3], .group = n->group,
                          .sy = n->stride[0], .sx = n->stride[1], .dy = n->dil[0], .dx = n->dil[1], .pt = n->pad[0], .pl = n->pad[1] };
        q.oh = (q.h + n->pad[0] + n->pad[2] - q.dy * (q.kh - 1) - 1) / q.sy + 1;
        q.ow = (q.w + n->pad[1] + n->pad[3] - q.dx * (q.kw - 1) - 1) / q.sx + 1;
        if (q.c % q.group || q.m % q.group || b->dim[1] != q.c / q.group || (bias && (!bias->f || bias->n != (size_t)q.m)))
            return false;
        int dim[4] = { 1, q.m, q.oh, q.ow };
        if (!shaped(o, dim, 4))
            return false;
        convolve(&q, a->f, b->f, bias ? bias->f : NULL, o->f);
        return true;
    }
    case OP_BN: {
        const struct val *g = &net->v[n->in[1]], *off = &net->v[n->in[2]], *mean = &net->v[n->in[3]], *var = &net->v[n->in[4]];
        size_t c = a->nd >= 2 ? (size_t)a->dim[1] : 0;
        if (!c || g->n != c || off->n != c || mean->n != c || var->n != c || !g->f || !off->f || !mean->f || !var->f || !shaped(o, a->dim, a->nd))
            return false;
        size_t each = a->n / c;
        for (size_t k = 0; k < c; k++) {
            float mul = g->f[k] / sqrtf(var->f[k] + n->epsilon), add = off->f[k] - mean->f[k] * mul;
            for (size_t i = 0; i < each; i++)
                o->f[k * each + i] = a->f[k * each + i] * mul + add;
        }
        return true;
    }
    case OP_PRELU: {
        size_t c = a->nd >= 2 ? (size_t)a->dim[1] : 0;
        if (!c || !b->f || (b->n != c && b->n != 1) || !shaped(o, a->dim, a->nd))
            return false;
        size_t each = a->n / c;
        for (size_t k = 0; k < c; k++) {
            float slope = b->f[b->n == 1 ? 0 : k];
            for (size_t i = k * each; i < (k + 1) * each; i++)
                o->f[i] = a->f[i] > 0 ? a->f[i] : a->f[i] * slope;
        }
        return true;
    }
    case OP_RELU:
    case OP_SIGMOID:
    case OP_DROPOUT:
    case OP_FLATTEN: {
        int flat[2] = { a->dim[0], (int)(a->n / (size_t)(a->dim[0] ? a->dim[0] : 1)) };
        if (!shaped(o, n->op == OP_FLATTEN ? flat : a->dim, n->op == OP_FLATTEN ? 2 : a->nd))
            return false;
        if (n->op == OP_RELU)
            for (size_t i = 0; i < a->n; i++)
                o->f[i] = a->f[i] > 0 ? a->f[i] : 0;
        else if (n->op == OP_SIGMOID)
            for (size_t i = 0; i < a->n; i++)
                o->f[i] = 1.0f / (1.0f + expf(-a->f[i]));
        else
            memcpy(o->f, a->f, a->n * sizeof(float));
        return true;
    }
    case OP_ADD:
    case OP_SUB:
    case OP_MUL: {
        if (!b->f || (b->n != a->n && b->n != 1) || !shaped(o, a->dim, a->nd))
            return false;
        for (size_t i = 0; i < a->n; i++) {
            float y = b->f[b->n == 1 ? 0 : i];
            o->f[i] = n->op == OP_ADD ? a->f[i] + y : n->op == OP_SUB ? a->f[i] - y : a->f[i] * y;
        }
        return true;
    }
    case OP_MAXPOOL: {
        if (a->nd != 4)
            return false;
        int h = a->dim[2], w = a->dim[3], kh = n->kernel[0], kw = n->kernel[1];
        int dim[4] = { 1, a->dim[1], (h + n->pad[0] + n->pad[2] - kh) / n->stride[0] + 1, (w + n->pad[1] + n->pad[3] - kw) / n->stride[1] + 1 };
        if (!shaped(o, dim, 4))
            return false;
        float *to = o->f;
        for (int c = 0; c < dim[1]; c++)
            for (int y = 0; y < dim[2]; y++)
                for (int x = 0; x < dim[3]; x++) {
                    float best = -INFINITY;
                    for (int ky = 0; ky < kh; ky++)
                        for (int kx = 0; kx < kw; kx++) {
                            int iy = y * n->stride[0] + ky - n->pad[0], ix = x * n->stride[1] + kx - n->pad[1];
                            if (iy >= 0 && iy < h && ix >= 0 && ix < w) {
                                float v = a->f[((size_t)c * (size_t)h + (size_t)iy) * (size_t)w + (size_t)ix];
                                best = v > best ? v : best;
                            }
                        }
                    *to++ = best;
                }
        return true;
    }
    case OP_RESIZE: {
        const struct val *scales = &net->v[n->in[2]];
        if (a->nd != 4 || !scales->f || scales->n != 4 || !(scales->f[2] >= 1 && scales->f[2] <= 8) || !(scales->f[3] >= 1 && scales->f[3] <= 8))
            return false;
        float sy = scales->f[2], sx = scales->f[3];
        int h = a->dim[2], w = a->dim[3];
        int dim[4] = { 1, a->dim[1], (int)((float)h * sy), (int)((float)w * sx) };
        if (!shaped(o, dim, 4))
            return false;
        float *to = o->f;
        for (int c = 0; c < dim[1]; c++)
            for (int y = 0; y < dim[2]; y++)
                for (int x = 0; x < dim[3]; x++)
                    *to++ = a->f[((size_t)c * (size_t)h + (size_t)((float)y / sy)) * (size_t)w + (size_t)((float)x / sx)];
        return true;
    }
    case OP_GEMM: {
        const struct val *c = &net->v[n->in[2]];
        if (a->nd != 2 || b->nd != 2 || !b->f || !n->trans_b || b->dim[1] != a->dim[1] || !c->f || c->n != (size_t)b->dim[0])
            return false;
        int dim[2] = { 1, b->dim[0] };
        if (!shaped(o, dim, 2))
            return false;
        for (int m = 0; m < dim[1]; m++) {
            const float *w = b->f + (size_t)m * (size_t)a->dim[1];
            double sum = c->f[m];
            for (int k = 0; k < a->dim[1]; k++)
                sum += (double)(w[k] * a->f[k]);
            o->f[m] = (float)sum;
        }
        return true;
    }
    case OP_RESHAPE: {
        if (!b->i || b->n < 1 || b->n > 4)
            return false;
        int dim[4], open = -1;
        size_t known = 1;
        for (size_t k = 0; k < b->n; k++) {
            int64_t d = b->i[k] == 0 && (int)k < a->nd ? a->dim[k] : b->i[k];
            if (d == -1 && open < 0)
                open = (int)k, d = 1;
            else if (d < 1 || d > (int64_t)a->n)
                return false;
            dim[k] = (int)d;
            known *= (size_t)d;
        }
        if (open >= 0)
            dim[open] = (int)(a->n / known);
        if (!shaped(o, dim, (int)b->n) || o->n != a->n)
            return false;
        memcpy(o->f, a->f, a->n * sizeof(float));
        return true;
    }
    case OP_TRANSPOSE: {
        if (a->nd != 4 || n->perm[0] != 0 || n->perm[1] != 2 || n->perm[2] != 3 || n->perm[3] != 1)
            return false;
        int c = a->dim[1], h = a->dim[2], w = a->dim[3], dim[4] = { 1, h, w, c };
        if (!shaped(o, dim, 4))
            return false;
        size_t plane = (size_t)h * (size_t)w;
        for (size_t p = 0; p < plane; p++)
            for (int k = 0; k < c; k++)
                o->f[p * (size_t)c + (size_t)k] = a->f[(size_t)k * plane + p];
        return true;
    }
    default:
        return false;
    }
}

bool nn_run(struct nn *net, const float *input, int c, int h, int w, char *err, size_t cap)
{
    struct val *in = &net->v[net->input];
    int dim[4] = { 1, c, h, w };
    snprintf(err, cap, "no memory for the picture");
    if (!shaped(in, dim, 4))
        return false;
    memcpy(in->f, input, in->n * sizeof(float));
    for (int i = 0; i < net->nn; i++) {
        const struct node *n = &net->node[i];
        if (!step(net, n)) {
            snprintf(err, cap, "the network stops at its %s number %d", OP_NAME[n->op], i);
            return false;
        }
        for (int k = 0; k < n->nin; k++) {                  /* what nobody needs any more is let go */
            struct val *v = &net->v[n->in[k]];
            if (v->last_use == i && !v->constant && !v->keep) {
                free(v->f);
                v->f = NULL;
            }
        }
    }
    return true;
}

const float *nn_output(const struct nn *net, const char *name, size_t *count)
{
    for (int i = 0; i < net->nv; i++)
        if (net->v[i].keep && !strcmp(net->v[i].name, name)) {
            if (count)
                *count = net->v[i].n;
            return net->v[i].f;
        }
    return NULL;
}

bool nn_selftest(void)
{
    static const int K[] = { 1, 3 }, S[] = { 1, 2 }, P[] = { 0, 1 }, G[] = { 1, 5, 10 }, SIZE[] = { 3, 7, 12 };
    bool good = true;
    unsigned seed = 1;
    for (int ki = 0; ki < 2; ki++)
        for (int si = 0; si < 2; si++)
            for (int pi = 0; pi < 2; pi++)
                for (int gi = 0; gi < 3; gi++)
                    for (int zi = 0; zi < 3; zi++) {
                        struct conv q = { .c = 10, .h = SIZE[zi], .w = SIZE[zi] + 2, .m = 10, .kh = K[ki], .kw = K[ki], .group = G[gi], .sy = S[si],
                                          .sx = S[si], .dy = 1, .dx = 1, .pt = P[pi], .pl = P[pi] };
                        q.oh = (q.h + 2 * q.pt - q.kh) / q.sy + 1;
                        q.ow = (q.w + 2 * q.pl - q.kw) / q.sx + 1;
                        float in[10 * 12 * 14], weight[10 * 10 * 9], bias[10], out[10 * 14 * 16];
                        for (size_t i = 0; i < sizeof(in) / 4; i++)
                            in[i] = (float)((seed = seed * 1103515245u + 12345u) >> 24) / 128.0f - 1;
                        for (size_t i = 0; i < sizeof(weight) / 4; i++)
                            weight[i] = (float)((seed = seed * 1103515245u + 12345u) >> 24) / 256.0f - 0.5f;
                        for (int i = 0; i < 10; i++)
                            bias[i] = (float)i / 10;
                        convolve(&q, in, weight, bias, out);
                        int per_in = q.c / q.group, per_out = q.m / q.group;
                        for (int m = 0; m < q.m; m++)
                            for (int y = 0; y < q.oh; y++)
                                for (int x = 0; x < q.ow; x++) {
                                    float sum = bias[m];
                                    for (int k = 0; k < per_in; k++)
                                        for (int ky = 0; ky < q.kh; ky++)
                                            for (int kx = 0; kx < q.kw; kx++) {
                                                int iy = y * q.sy + ky - q.pt, ix = x * q.sx + kx - q.pl;
                                                if (iy >= 0 && iy < q.h && ix >= 0 && ix < q.w)
                                                    sum += weight[((m * per_in + k) * q.kh + ky) * q.kw + kx] *
                                                           in[(((m / per_out) * per_in + k) * q.h + iy) * q.w + ix];
                                            }
                                    good &= fabsf(sum - out[(m * q.oh + y) * q.ow + x]) < 1e-3f;
                                }
                    }
    return good;
}
