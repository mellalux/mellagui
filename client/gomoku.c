/* gomoku.c - five in a row: the rules and the computer player (see gomoku.h). */
#include "gomoku.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- tables: the lines of five, the lines through each point, the keys ---- */

static int16_t W[GM_WINDOWS][5];
static int16_t CW[GM_CELLS][20];
static uint8_t NCW[GM_CELLS];
static uint64_t Z[GM_CELLS][3];
/* what a line of five that one colour has to itself is worth, by its stones */
static const int32_t TAB[6] = { 0, 1, 12, 120, 1500, 60000 };

static uint64_t splitmix(uint64_t *s)
{
    uint64_t z = (*s += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

__attribute__((constructor)) static void tables(void)
{
    static const int D[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } };
    int n = 0;
    for (int d = 0; d < 4; d++)
        for (int y = 0; y < GM_N; y++)
            for (int x = 0; x < GM_N; x++) {
                int ex = x + 4 * D[d][0], ey = y + 4 * D[d][1];
                if (ex < 0 || ex >= GM_N || ey < 0 || ey >= GM_N)
                    continue;
                for (int k = 0; k < 5; k++) {
                    int p = gm_at(x + k * D[d][0], y + k * D[d][1]);
                    W[n][k] = (int16_t)p;
                    CW[p][NCW[p]++] = (int16_t)n;
                }
                n++;
            }
    uint64_t s = 0x6d656c6c61ull;
    for (int p = 0; p < GM_CELLS; p++)
        for (int c = 1; c < 3; c++)
            Z[p][c] = splitmix(&s);
}

/* ---- the board ---- */

static void contrib(struct gm_game *g, int w, int sign)
{
    int a = g->wc[w][1], b = g->wc[w][2];
    if (a && !b) {
        g->score[1] += sign * TAB[a];
        if (a == 4)
            g->fours[1] += (int16_t)sign;
    } else if (b && !a) {
        g->score[2] += sign * TAB[b];
        if (b == 4)
            g->fours[2] += (int16_t)sign;
    }
}

static void stone(struct gm_game *g, int p, int c, bool add)
{
    for (int i = 0; i < NCW[p]; i++) {
        int w = CW[p][i];
        contrib(g, w, -1);
        g->wc[w][c] = (uint8_t)(g->wc[w][c] + (add ? 1 : -1));
        contrib(g, w, 1);
    }
    int x = gm_x(p), y = gm_y(p);
    for (int dy = -2; dy <= 2; dy++)
        for (int dx = -2; dx <= 2; dx++) {
            int q = gm_at(x + dx, y + dy);
            if (q >= 0)
                g->near[q] = (uint8_t)(g->near[q] + (add ? 1 : -1));
        }
    g->b[p] = add ? (uint8_t)c : GM_EMPTY;
    g->key ^= Z[p][c];
}

void gm_init(struct gm_game *g, int rule)
{
    memset(g, 0, sizeof(*g));
    g->rule = rule == GM_EXACT ? GM_EXACT : GM_FREESTYLE;
    g->side = GM_BLACK;
    g->win_from = g->win_to = -1;
}

bool gm_five_at(const struct gm_game *g, int p, int *from, int *to)
{
    if (p < 0 || p >= GM_CELLS || !g->b[p])
        return false;
    static const int D[4][2] = { { 1, 0 }, { 0, 1 }, { 1, 1 }, { 1, -1 } };
    int c = g->b[p], x = gm_x(p), y = gm_y(p);
    for (int d = 0; d < 4; d++) {
        int back = 0, fwd = 0;
        while (gm_at(x - (back + 1) * D[d][0], y - (back + 1) * D[d][1]) >= 0 && g->b[gm_at(x - (back + 1) * D[d][0], y - (back + 1) * D[d][1])] == c)
            back++;
        while (gm_at(x + (fwd + 1) * D[d][0], y + (fwd + 1) * D[d][1]) >= 0 && g->b[gm_at(x + (fwd + 1) * D[d][0], y + (fwd + 1) * D[d][1])] == c)
            fwd++;
        int len = back + fwd + 1;
        if (g->rule == GM_EXACT ? len == 5 : len >= 5) {
            if (from)
                *from = gm_at(x - back * D[d][0], y - back * D[d][1]);
            if (to)
                *to = gm_at(x + fwd * D[d][0], y + fwd * D[d][1]);
            return true;
        }
    }
    return false;
}

int gm_play(struct gm_game *g, int p)
{
    if (p < 0 || p >= GM_CELLS || g->b[p] || g->winner)
        return -1;
    stone(g, p, g->side, true);
    g->moves[g->n++] = (int16_t)p;
    if (gm_five_at(g, p, &g->win_from, &g->win_to))
        g->winner = g->side;
    else if (g->n == GM_CELLS)
        g->winner = GM_DRAW;
    g->side = 3 - g->side;
    return 0;
}

int gm_undo(struct gm_game *g)
{
    if (!g->n)
        return -1;
    int p = g->moves[--g->n], c = g->b[p];
    stone(g, p, c, false);
    g->side = c;
    g->winner = 0;
    g->win_from = g->win_to = -1;
    return 0;
}

void gm_name(int p, char out[4])
{
    if (p < 0 || p >= GM_CELLS) {
        strcpy(out, "-");
        return;
    }
    out[0] = (char)('a' + gm_x(p));
    int r = gm_y(p) + 1;
    if (r >= 10) {
        out[1] = '1';
        out[2] = (char)('0' + r - 10);
        out[3] = 0;
    } else {
        out[1] = (char)('0' + r);
        out[2] = 0;
    }
}

int gm_parse(const char *s)
{
    if (!s || s[0] < 'a' || s[0] >= 'a' + GM_N || s[1] < '1' || s[1] > '9')
        return -1;
    int r = s[1] - '0';
    if (s[2]) {
        if (s[2] < '0' || s[2] > '9' || s[3] || r != 1)
            return -1;
        r = 10 + s[2] - '0';
    }
    return r >= 1 && r <= GM_N ? gm_at(s[0] - 'a', r - 1) : -1;
}

/* ---- the computer ---- */

#define TT_BITS 19
#define MAXPLY 80
enum { TT_EXACT = 1, TT_LOWER, TT_UPPER };

struct tt {
    uint64_t key;
    int32_t score;
    int16_t move;
    int8_t depth;
    uint8_t flag;
};

struct gmai {
    struct tt *tt;
    int stop;                               /* atomic */
    int64_t nodes, node_limit, t0;
    int time_ms;
    bool out;                               /* this iteration was cut short */
    struct gm_game g;
    int16_t killer[MAXPLY + 2];
};

static int64_t clock_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct gmai *gmai_new(void)
{
    struct gmai *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    a->tt = calloc((size_t)1 << TT_BITS, sizeof(struct tt));
    if (!a->tt) {
        free(a);
        return NULL;
    }
    return a;
}

void gmai_free(struct gmai *a)
{
    if (!a)
        return;
    free(a->tt);
    free(a);
}

void gmai_clear(struct gmai *a) { memset(a->tt, 0, sizeof(struct tt) << TT_BITS); }
void gmai_stop(struct gmai *a) { __atomic_store_n(&a->stop, 1, __ATOMIC_RELAXED); }

int gmai_eval(const struct gm_game *g)
{
    int s = g->side, o = 3 - s;
    return g->score[s] + g->score[s] / 8 - g->score[o];
}

static void put(struct gm_game *g, int p, int c) { stone(g, p, c, true); }
static void take(struct gm_game *g, int p, int c) { stone(g, p, c, false); }

/* the empty points that make five for c (a line of four with one gap); by the exact rule only those that really make five */
static int wins_for(struct gm_game *g, int c, int16_t *out, int max)
{
    int n = 0;
    if (!g->fours[c])
        return 0;
    for (int w = 0; w < GM_WINDOWS && n < max; w++) {
        if (g->wc[w][c] != 4 || g->wc[w][3 - c])
            continue;
        int e = -1;
        for (int k = 0; k < 5; k++)
            if (!g->b[W[w][k]])
                e = W[w][k];
        bool dup = false;
        for (int i = 0; i < n; i++)
            dup |= out[i] == e;
        if (dup || e < 0)
            continue;
        if (g->rule == GM_EXACT) {
            put(g, e, c);
            bool ok = gm_five_at(g, e, NULL, NULL);
            take(g, e, c);
            if (!ok)
                continue;
        }
        out[n++] = (int16_t)e;
    }
    return n;
}

/* how good p is for s: what it makes and what it blocks */
static int32_t heur(const struct gm_game *g, int p, int s)
{
    int o = 3 - s;
    int32_t v = 0;
    for (int i = 0; i < NCW[p]; i++) {
        int w = CW[p][i], m = g->wc[w][s], q = g->wc[w][o];
        if (!q)
            v += TAB[m + 1] - TAB[m];
        if (!m)
            v += (TAB[q + 1] - TAB[q]) * 4 / 5;
    }
    return v;
}

struct cand {
    int16_t p;
    int32_t h;
};

static int cmp_cand(const void *x, const void *y)
{
    int32_t a = ((const struct cand *)x)->h, b = ((const struct cand *)y)->h;
    return a < b ? 1 : a > b ? -1 : ((const struct cand *)x)->p - ((const struct cand *)y)->p;
}

static int gen(const struct gm_game *g, int s, struct cand *c, int first, int killer)
{
    int n = 0;
    if (!g->n) {
        c[0] = (struct cand){ (int16_t)gm_at(GM_N / 2, GM_N / 2), 0 };
        return 1;
    }
    for (int p = 0; p < GM_CELLS; p++)
        if (!g->b[p] && g->near[p]) {
            int32_t h = heur(g, p, s);
            if (p == first)
                h = INT32_MAX;
            else if (p == killer)
                h += 50;
            c[n++] = (struct cand){ (int16_t)p, h };
        }
    qsort(c, (size_t)n, sizeof(*c), cmp_cand);
    return n;
}

static bool out_of_time(struct gmai *a)
{
    if (a->out)
        return true;
    if (__atomic_load_n(&a->stop, __ATOMIC_RELAXED) || (a->node_limit && a->nodes >= a->node_limit) ||
        ((a->nodes & 1023) == 0 && a->time_ms && clock_ms() - a->t0 >= a->time_ms))
        a->out = true;
    return a->out;
}

static int search(struct gmai *a, int depth, int alpha, int beta, int ply)
{
    struct gm_game *g = &a->g;
    a->nodes++;
    if (out_of_time(a))
        return 0;
    if (g->n == GM_CELLS)
        return 0;
    int s = g->side, o = 3 - s;
    int16_t blk[8];
    if (wins_for(g, s, blk, 1))
        return GMAI_WIN - ply - 1;
    int nb = wins_for(g, o, blk, 8);
    if (nb >= 2)
        return -(GMAI_WIN - ply - 2);
    if ((depth <= 0 && !nb) || ply >= MAXPLY)
        return gmai_eval(g);
    struct tt *t = &a->tt[g->key & ((1u << TT_BITS) - 1)];
    int ttmove = -1;
    if (t->key == g->key) {
        ttmove = t->move;
        if (t->depth >= depth) {
            int sc = t->score;
            if (sc > GMAI_WIN_MAX)
                sc -= ply;
            else if (sc < -GMAI_WIN_MAX)
                sc += ply;
            if (t->flag == TT_EXACT || (t->flag == TT_LOWER && sc >= beta) || (t->flag == TT_UPPER && sc <= alpha))
                return sc;
        }
    }
    struct cand c[GM_CELLS];
    int n, next = depth - 1;
    if (nb == 1) {                                                      /* the other side's four: blocked, and looked at one ply more */
        c[0] = (struct cand){ blk[0], 0 };
        n = 1;
        next = depth > 0 ? depth : 0;
    } else {
        n = gen(g, s, c, ttmove, a->killer[ply]);
        int k = depth >= 6 ? 8 : depth >= 4 ? 10 : 14;
        if (n > k)
            n = k;
    }
    int best = -GMAI_WIN * 2, bmove = c[0].p, a0 = alpha;
    for (int i = 0; i < n; i++) {
        int p = c[i].p, sc;
        put(g, p, s);
        g->side = o;
        g->n++;
        if (gm_five_at(g, p, NULL, NULL)) {
            sc = GMAI_WIN - ply - 1;
        } else if (i == 0) {
            sc = -search(a, next, -beta, -alpha, ply + 1);
        } else {
            sc = -search(a, next, -alpha - 1, -alpha, ply + 1);
            if (sc > alpha && sc < beta)
                sc = -search(a, next, -beta, -alpha, ply + 1);
        }
        g->n--;
        g->side = s;
        take(g, p, s);
        if (a->out)
            return 0;
        if (sc > best) {
            best = sc;
            bmove = p;
        }
        if (sc > alpha)
            alpha = sc;
        if (alpha >= beta) {
            a->killer[ply] = (int16_t)p;
            break;
        }
    }
    int store = best > GMAI_WIN_MAX ? best + ply : best < -GMAI_WIN_MAX ? best - ply : best;
    *t = (struct tt){ g->key, store, (int16_t)bmove, (int8_t)(depth > 0 ? depth : 0), (uint8_t)(best <= a0 ? TT_UPPER : best >= beta ? TT_LOWER : TT_EXACT) };
    return best;
}

/* ---- a win by continuous fours ---- */

/* the points that make a four for s (in a line of five with three of s and nothing of the other) */
static int four_makers(const struct gm_game *g, int s, int16_t *out)
{
    uint8_t seen[GM_CELLS] = { 0 };
    int n = 0;
    for (int w = 0; w < GM_WINDOWS; w++) {
        if (g->wc[w][s] != 3 || g->wc[w][3 - s])
            continue;
        for (int k = 0; k < 5; k++) {
            int p = W[w][k];
            if (!g->b[p] && !seen[p]) {
                seen[p] = 1;
                out[n++] = (int16_t)p;
            }
        }
    }
    return n;
}

static bool vcf(struct gm_game *g, int s, int depth, int *budget, int *first)
{
    int o = 3 - s;
    int16_t w[8], makers[GM_CELLS];
    if (--*budget < 0 || depth <= 0)
        return false;
    if (wins_for(g, s, w, 1)) {                                         /* five now */
        if (first)
            *first = w[0];
        return true;
    }
    if (wins_for(g, o, w, 1))
        return false;                                                   /* the other side has a four: it must be blocked, not this */
    int n = four_makers(g, s, makers);
    int16_t mine[GM_CELLS];
    memcpy(mine, makers, (size_t)n * sizeof(int16_t));
    for (int i = 0; i < n; i++) {
        int p = mine[i];
        put(g, p, s);
        bool won = gm_five_at(g, p, NULL, NULL);
        int nw = won ? 0 : wins_for(g, s, w, 8);
        bool ok = won || nw >= 2;
        if (!ok && nw == 1 && !g->b[w[0]]) {
            int q = w[0];
            put(g, q, o);
            int16_t ow[2];
            ok = !gm_five_at(g, q, NULL, NULL) && !wins_for(g, o, ow, 1) && vcf(g, s, depth - 1, budget, NULL);
            take(g, q, o);
        }
        take(g, p, s);
        if (ok) {
            if (first)
                *first = p;
            return true;
        }
        if (*budget < 0)
            return false;
    }
    return false;
}

int gmai_vcf(const struct gm_game *g0, int budget)
{
    struct gm_game g = *g0;
    int first = -1;
    if (g.winner)
        return -1;
    return vcf(&g, g.side, 14, &budget, &first) ? first : -1;
}

/* ---- the root ---- */

static int noise_of(uint32_t seed, uint64_t key, int p, int amp)
{
    if (!amp)
        return 0;
    uint64_t s = key ^ ((uint64_t)seed << 32) ^ (uint64_t)p * 0x9e3779b97f4a7c15ull;
    return (int)(splitmix(&s) % (uint64_t)(2 * amp + 1)) - amp;
}

int gmai_search(struct gmai *a, const struct gm_game *g, const struct gmai_limits *lim, struct gmai_result *res, gmai_info_fn info, void *ud)
{
    memset(res, 0, sizeof(*res));
    res->move = -1;
    __atomic_store_n(&a->stop, 0, __ATOMIC_RELAXED);
    a->t0 = clock_ms();
    a->nodes = 0;
    a->node_limit = lim->nodes;
    a->time_ms = lim->time_ms;
    a->out = false;
    memset(a->killer, -1, sizeof(a->killer));
    a->g = *g;
    struct gm_game *b = &a->g;
    if (b->winner || b->n == GM_CELLS)
        return 0;
    int s = b->side, o = 3 - s;
    res->has = true;
    int16_t w[8];
    if (wins_for(b, s, w, 1)) {                                         /* five now */
        res->move = w[0];
        res->score = GMAI_WIN - 1;
        res->depth = 1;
        goto done;
    }
    int nb = wins_for(b, o, w, 8);
    if (nb) {                                                           /* the other side's four: blocked (two of them: lost anyway) */
        res->move = w[0];
        res->score = nb >= 2 ? -(GMAI_WIN - 2) : 0;
        res->depth = 1;
        goto done;
    }
    if (lim->vcf) {
        int v = gmai_vcf(b, 20000);
        if (v >= 0) {
            res->move = v;
            res->vcf = true;
            res->score = GMAI_WIN_MAX + 1;
            res->depth = 1;
            goto done;
        }
    }
    struct cand c[GM_CELLS];
    int n = gen(b, s, c, -1, -1);
    if (n > 24)
        n = 24;
    int score[GM_CELLS];
    int maxd = lim->depth > 0 ? lim->depth : 60;
    int bestmove = c[0].p, bestscore = 0;
    for (int d = 1; d <= maxd; d++) {
        int alpha = -GMAI_WIN * 2, beta = GMAI_WIN * 2, dbest = -GMAI_WIN * 2, dmove = c[0].p;
        for (int i = 0; i < n; i++) {
            int p = c[i].p, sc;
            put(b, p, s);
            b->side = o;
            b->n++;
            if (gm_five_at(b, p, NULL, NULL))
                sc = GMAI_WIN - 1;
            else if (lim->noise || i == 0)
                sc = -search(a, d - 1, -beta, -(lim->noise ? -GMAI_WIN * 2 : alpha), 1);
            else {
                sc = -search(a, d - 1, -alpha - 1, -alpha, 1);
                if (sc > alpha && !a->out)
                    sc = -search(a, d - 1, -beta, -alpha, 1);
            }
            b->n--;
            b->side = s;
            take(b, p, s);
            if (a->out)
                break;
            score[i] = sc;
            int nsc = sc > GMAI_WIN_MAX || sc < -GMAI_WIN_MAX ? sc : sc + noise_of(lim->seed, b->key, p, lim->noise);
            if (nsc > dbest) {
                dbest = nsc;
                dmove = p;
            }
            if (sc > alpha)
                alpha = sc;
        }
        if (a->out && d > 1)
            break;                                                      /* (a depth cut short is not used) */
        bestmove = dmove;
        bestscore = dbest;
        res->depth = d;
        /* the next depth looks at the best of this one first */
        for (int i = 0; i < n; i++)
            if (c[i].p == dmove) {
                struct cand t = c[i];
                memmove(&c[1], &c[0], (size_t)i * sizeof(c[0]));
                c[0] = t;
                break;
            }
        (void)score;
        res->move = bestmove;
        res->score = bestscore;
        res->nodes = a->nodes;
        res->time_ms = (int)(clock_ms() - a->t0);
        if (info)
            info(res, ud);
        if (a->out || bestscore > GMAI_WIN_MAX || bestscore < -GMAI_WIN_MAX)
            break;
        if (lim->time_ms && clock_ms() - a->t0 > lim->time_ms * 45 / 100)
            break;
    }
    res->move = bestmove;
    res->score = bestscore;
done:
    res->nodes = a->nodes;
    res->time_ms = (int)(clock_ms() - a->t0);
    return 0;
}

/* ---- levels ---- */

static const struct {
    const char *name;
    int depth, time_ms, noise;
    bool vcf;
} LEVELS[] = {
    { "Beginner", 1, 0, 900, false },
    { "Casual", 2, 0, 250, false },
    { "Easy", 3, 0, 80, false },
    { "Moderate", 4, 0, 20, true },
    { "Good", 0, 700, 0, true },
    { "Strong", 0, 2500, 0, true },
};

int gmai_level_count(void) { return (int)(sizeof(LEVELS) / sizeof(LEVELS[0])); }

void gmai_level(int level, struct gmai_limits *lim)
{
    memset(lim, 0, sizeof(*lim));
    if (level < 1)
        level = 1;
    if (level > gmai_level_count())
        level = gmai_level_count();
    lim->depth = LEVELS[level - 1].depth;
    lim->time_ms = LEVELS[level - 1].time_ms;
    lim->noise = LEVELS[level - 1].noise;
    lim->vcf = LEVELS[level - 1].vcf;
}

const char *gmai_level_name(int level)
{
    return level >= 1 && level <= gmai_level_count() ? LEVELS[level - 1].name : "?";
}
