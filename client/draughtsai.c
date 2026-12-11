/* draughtsai.c - the search and the evaluation of the draughts game: see draughtsai.h. */
#include "draughtsai.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAN 100
#define KING 300

enum { TT_EXACT = 1, TT_LOWER = 2, TT_UPPER = 3 };

struct tt_entry {
    uint64_t key;
    uint64_t move;                          /* mv_id of the best move, 0 none */
    int16_t score;
    uint8_t depth, flag;
    uint8_t age;
};

struct drai {
    struct tt_entry *tt;
    size_t mask;
    uint8_t age;
    int stop;                               /* atomic */
    bool stopped;
    int64_t nodes, deadline, t0;
    struct drai_limits lim;
    uint64_t killer[DRAI_MAXPLY][2];
    int history[32][32];
    uint64_t path[DRAI_MAXPLY + 8];         /* the keys on the way from the root */
    const uint64_t *game;
    int ngame;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint64_t mv_id(const struct dr_move *m)
{
    return (uint64_t)m->from | (uint64_t)m->to << 5 | (uint64_t)m->promote << 10 | (uint64_t)m->taken << 11 | 1ull << 63;
}

struct drai *drai_new(int tt_mb)
{
    struct drai *a = calloc(1, sizeof(*a));
    if (!a)
        return NULL;
    size_t n = 1;
    while (n * 2 * sizeof(struct tt_entry) <= (size_t)(tt_mb > 0 ? tt_mb : 1) << 20)
        n *= 2;
    a->tt = calloc(n, sizeof(struct tt_entry));
    if (!a->tt) {
        free(a);
        return NULL;
    }
    a->mask = n - 1;
    return a;
}

void drai_free(struct drai *a)
{
    if (!a)
        return;
    free(a->tt);
    free(a);
}

void drai_clear(struct drai *a)
{
    memset(a->tt, 0, (a->mask + 1) * sizeof(struct tt_entry));
    memset(a->killer, 0, sizeof(a->killer));
    memset(a->history, 0, sizeof(a->history));
    a->age = 0;
}

void drai_stop(struct drai *a)
{
    __atomic_store_n(&a->stop, 1, __ATOMIC_RELAXED);
}

/* ---- the evaluation ---- */

/* hundredths of a man a white man earns on rank r (a black one counts the ranks from its side) */
static const int k_advance[8] = { 0, 3, 6, 10, 15, 22, 30, 0 };

static int sq_rank(int s) { return s >> 2; }
static int sq_file(int s) { return 2 * (s & 3) + ((s >> 2) & 1); }

/* the middle (d4 e5 c5 f4), the main diagonal a1-h8 and the two double diagonals (g1-a7, h2-b8): closed under turning the board round */
static uint32_t mask_of(const char *const *names)
{
    uint32_t m = 0;
    for (int i = 0; names[i]; i++)
        m |= dr_bit(dr_square_parse(names[i]));
    return m;
}

static uint32_t g_middle, g_main, g_double, g_guard[2], g_edge;

__attribute__((constructor)) static void eval_tables(void)
{
    static const char *const middle[] = { "d4", "e5", "c5", "f4", NULL };
    static const char *const main_[] = { "a1", "b2", "c3", "d4", "e5", "f6", "g7", "h8", NULL };
    static const char *const dbl[] = { "g1", "f2", "e3", "d4", "c5", "b6", "a7", "h2", "g3", "f4", "e5", "d6", "c7", "b8", NULL };
    static const char *const gw[] = { "c1", "e1", NULL }, *const gb[] = { "f8", "d8", NULL };
    g_middle = mask_of(middle);
    g_main = mask_of(main_);
    g_double = mask_of(dbl);
    g_guard[DR_WHITE] = mask_of(gw);
    g_guard[DR_BLACK] = mask_of(gb);
    for (int s = 0; s < 32; s++)
        if (sq_file(s) == 0 || sq_file(s) == 7)
            g_edge |= dr_bit(s);
}

static int pc(uint32_t v) { return __builtin_popcount(v); }

/* from White's side */
static int eval_white(const struct dr_pos *p)
{
    int men[2] = { pc(p->man[0]), pc(p->man[1]) }, kings[2] = { pc(p->king[0]), pc(p->king[1]) };
    int mat[2] = { men[0] * MAN + kings[0] * KING, men[1] * MAN + kings[1] * KING };
    int total = men[0] + men[1] + kings[0] + kings[1];
    int score = mat[0] - mat[1];
    /* trading down is good for the side that is ahead */
    score += (mat[0] - mat[1]) * (24 - total) / 48;
    for (int side = 0; side < 2; side++) {
        int sgn = side == DR_WHITE ? 1 : -1, s_term = 0;
        for (uint32_t b = p->man[side]; b; b &= b - 1) {
            int s = __builtin_ctz(b);
            int r = side == DR_WHITE ? sq_rank(s) : 7 - sq_rank(s);
            s_term += k_advance[r];
        }
        s_term += 5 * pc(p->man[side] & g_middle);
        s_term -= 4 * pc(p->man[side] & g_edge);
        if (total > 10 && !kings[side ^ 1])
            s_term += 8 * pc(p->man[side] & g_guard[side]);
        s_term += 12 * pc(p->king[side] & g_main) + 5 * pc(p->king[side] & g_double);
        /* a side with kings against one without is far better than the count says */
        if (kings[side] && !kings[side ^ 1] && men[side ^ 1])
            s_term += 30;
        score += sgn * s_term;
    }
    return score;
}

int drai_eval(const struct dr_pos *p)
{
    int v = eval_white(p);
    return p->side == DR_WHITE ? v : -v;
}

static int noisy_eval(const struct drai *a, const struct dr_pos *p)
{
    int v = drai_eval(p);
    if (a->lim.noise > 0) {
        uint64_t h = (p->key ^ (uint64_t)a->lim.seed * 0x9e3779b97f4a7c15ull) * 0xbf58476d1ce4e5b9ull;
        h ^= h >> 29;
        v += (int)(h % (uint64_t)(2 * a->lim.noise + 1)) - a->lim.noise;
    }
    return v;
}

/* ---- the search ---- */

static bool time_up(struct drai *a)
{
    if (a->stopped)
        return true;
    if ((a->nodes & 1023) == 0) {
        if (__atomic_load_n(&a->stop, __ATOMIC_RELAXED) || (a->lim.time_ms > 0 && now_ms() >= a->deadline) ||
            (a->lim.nodes > 0 && a->nodes >= a->lim.nodes))
            a->stopped = true;
    }
    return a->stopped;
}

static int to_tt(int v, int ply) { return v > DRAI_WIN_MAX ? v + ply : v < -DRAI_WIN_MAX ? v - ply : v; }
static int from_tt(int v, int ply) { return v > DRAI_WIN_MAX ? v - ply : v < -DRAI_WIN_MAX ? v + ply : v; }

static bool repeated(const struct drai *a, uint64_t key, int ply)
{
    for (int i = ply - 2; i >= 0; i -= 2)
        if (a->path[i] == key)
            return true;
    /* the game before the root: the positions with the same side to move */
    for (int i = a->ngame - 1 - (ply & 1 ? 1 : 2); i >= 0; i -= 2)
        if (a->game[i] == key)
            return true;
    return false;
}

/* the moves in a good order: the table's move, captures that take more, killers, history */
static void order(struct drai *a, struct dr_move *ms, int n, uint64_t ttm, int ply)
{
    int key[DR_MAX_MOVES];
    for (int i = 0; i < n; i++) {
        uint64_t id = mv_id(&ms[i]);
        int k = a->history[ms[i].from][ms[i].to];
        if (id == ttm)
            k = 1 << 30;
        else if (ms[i].taken)
            k = (1 << 24) + pc(ms[i].taken) * 1000 + (ms[i].promote ? 500 : 0);
        else if (ply < DRAI_MAXPLY && (id == a->killer[ply][0] || id == a->killer[ply][1]))
            k = (1 << 22) + (id == a->killer[ply][0]);
        else if (ms[i].promote)
            k = (1 << 21);
        key[i] = k;
    }
    for (int i = 1; i < n; i++) {                           /* insertion sort, highest first */
        struct dr_move m = ms[i];
        int k = key[i], j = i - 1;
        while (j >= 0 && key[j] < k) {
            ms[j + 1] = ms[j];
            key[j + 1] = key[j];
            j--;
        }
        ms[j + 1] = m;
        key[j + 1] = k;
    }
}

static int quiesce(struct drai *a, const struct dr_pos *p, int alpha, int beta, int ply, int threat_left)
{
    a->nodes++;
    if (time_up(a))
        return 0;
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(p, ms);
    if (!n)
        return -DRAI_WIN + ply;
    if (ply >= DRAI_MAXPLY)
        return noisy_eval(a, p);
    if (!ms[0].taken) {
        /* nothing to take: the position as it stands - unless the other side threatens to take, then one more ply of every move */
        if (threat_left <= 0 || !dr_can_capture(p, p->side ^ 1))
            return noisy_eval(a, p);
        threat_left--;
    } else {
        order(a, ms, n, 0, ply);
    }
    int best = -DRAI_INF;
    for (int i = 0; i < n; i++) {
        struct dr_pos q = *p;
        dr_make(&q, &ms[i]);
        int v = -quiesce(a, &q, -beta, -alpha, ply + 1, threat_left);
        if (a->stopped)
            return 0;
        if (v > best) {
            best = v;
            if (v > alpha)
                alpha = v;
            if (alpha >= beta)
                break;
        }
    }
    return best;
}

static int search(struct drai *a, const struct dr_pos *p, int depth, int alpha, int beta, int ply)
{
    bool plain = (a->lim.flags & DRAI_PLAIN) != 0;
    a->nodes++;
    if (time_up(a))
        return 0;
    if (ply < DRAI_MAXPLY + 8)
        a->path[ply] = p->key;
    if (ply > 0 && !plain && repeated(a, p->key, ply))
        return 0;
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(p, ms);
    if (!n)
        return -DRAI_WIN + ply;
    if (depth <= 0 || ply >= DRAI_MAXPLY - 2)
        return plain ? drai_eval(p) : quiesce(a, p, alpha, beta, ply, 2);
    /* the table */
    struct tt_entry *e = &a->tt[p->key & a->mask];
    uint64_t ttm = 0;
    if (e->key == p->key) {
        ttm = e->move;
        if (ply > 0 && (plain ? e->depth == depth : e->depth >= depth)) {
            int v = from_tt(e->score, ply);
            if (e->flag == TT_EXACT || (e->flag == TT_LOWER && v >= beta) || (e->flag == TT_UPPER && v <= alpha))
                return v;
        }
    }
    if (n == 1 && !plain && ply < DRAI_MAXPLY / 2)
        depth++;                                            /* a forced move costs no depth */
    order(a, ms, n, ttm, ply);
    int alpha0 = alpha, best = -DRAI_INF;
    uint64_t best_id = 0;
    for (int i = 0; i < n; i++) {
        struct dr_pos q = *p;
        dr_make(&q, &ms[i]);
        int v;
        if (i == 0) {
            v = -search(a, &q, depth - 1, -beta, -alpha, ply + 1);
        } else {
            v = -search(a, &q, depth - 1, -alpha - 1, -alpha, ply + 1);
            if (v > alpha && v < beta && !a->stopped)
                v = -search(a, &q, depth - 1, -beta, -alpha, ply + 1);
        }
        if (a->stopped)
            return 0;
        if (v > best) {
            best = v;
            best_id = mv_id(&ms[i]);
            if (v > alpha)
                alpha = v;
            if (alpha >= beta) {
                if (!ms[i].taken && ply < DRAI_MAXPLY) {
                    if (a->killer[ply][0] != best_id) {
                        a->killer[ply][1] = a->killer[ply][0];
                        a->killer[ply][0] = best_id;
                    }
                    int *h = &a->history[ms[i].from][ms[i].to];
                    *h += depth * depth;
                    if (*h > 1 << 20)
                        for (int x = 0; x < 32; x++)
                            for (int y = 0; y < 32; y++)
                                a->history[x][y] /= 2;
                }
                break;
            }
        }
    }
    if (e->key != p->key || e->depth <= depth || e->age != a->age) {
        e->key = p->key;
        e->move = best_id;
        e->score = (int16_t)to_tt(best, ply);
        e->depth = (uint8_t)(depth > 255 ? 255 : depth);
        e->flag = best <= alpha0 ? TT_UPPER : best >= beta ? TT_LOWER : TT_EXACT;
        e->age = a->age;
    }
    return best;
}

int drai_search(struct drai *a, const struct dr_pos *pos, const uint64_t *hist, int nhist, const struct drai_limits *lim, struct drai_result *res,
                drai_info_fn info, void *ud)
{
    memset(res, 0, sizeof(*res));
    a->lim = *lim;
    a->stop = 0;
    a->stopped = false;
    a->nodes = 0;
    a->t0 = now_ms();
    a->deadline = a->t0 + lim->time_ms;
    a->game = hist;
    a->ngame = hist ? nhist : 0;
    a->age++;
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(pos, ms);
    if (!n) {
        res->score = -DRAI_WIN;
        return 0;
    }
    res->has = true;
    res->best = ms[0];
    if (n == 1 && !(lim->flags & DRAI_PLAIN) && lim->depth == 0) {
        res->depth = 1;                                     /* the only move: no need to think */
        res->score = drai_eval(pos);
        res->time_ms = (int)(now_ms() - a->t0);
        return 0;
    }
    int maxd = lim->depth > 0 ? lim->depth : DRAI_MAXPLY - 8;
    for (int d = 1; d <= maxd; d++) {
        int v = search(a, pos, d, -DRAI_INF, DRAI_INF, 0);
        if (a->stopped && d > 1)
            break;                                          /* (a depth that was not finished tells nothing sure) */
        struct tt_entry *e = &a->tt[pos->key & a->mask];
        if (e->key == pos->key && e->move) {
            for (int i = 0; i < n; i++)
                if (mv_id(&ms[i]) == e->move) {
                    res->best = ms[i];
                    break;
                }
        }
        res->score = v;
        res->depth = d;
        res->nodes = a->nodes;
        res->time_ms = (int)(now_ms() - a->t0);
        if (info)
            info(res, ud);
        if (a->stopped)
            break;
        if (v > DRAI_WIN_MAX || v < -DRAI_WIN_MAX) {
            if (lim->depth == 0 && d >= DRAI_WIN - (v > 0 ? v : -v) + 2)
                break;                                      /* the end is seen: deeper finds nothing new */
        }
        if (lim->time_ms > 0 && now_ms() - a->t0 > lim->time_ms * 45 / 100)
            break;                                          /* a new depth would not finish */
    }
    res->nodes = a->nodes;
    res->time_ms = (int)(now_ms() - a->t0);
    return 0;
}

/* ---- the levels ---- */

static const struct {
    const char *name;
    int depth, time_ms, noise;
} k_levels[] = {
    { "Beginner", 1, 0, 150 }, { "Casual", 2, 0, 90 }, { "Easy", 4, 0, 50 }, { "Moderate", 6, 0, 25 },
    { "Fair", 0, 300, 10 }, { "Good", 0, 1000, 0 }, { "Strong", 0, 3000, 0 },
};
#define N_LEVELS ((int)(sizeof(k_levels) / sizeof(k_levels[0])))

int drai_level_count(void) { return N_LEVELS; }

void drai_level(int level, struct drai_limits *lim)
{
    memset(lim, 0, sizeof(*lim));
    if (level < 1)
        level = 1;
    if (level > N_LEVELS)
        level = N_LEVELS;
    lim->depth = k_levels[level - 1].depth;
    lim->time_ms = k_levels[level - 1].time_ms;
    lim->noise = k_levels[level - 1].noise;
}

const char *drai_level_name(int level)
{
    return level >= 1 && level <= N_LEVELS ? k_levels[level - 1].name : "?";
}
