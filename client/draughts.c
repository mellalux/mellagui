/* draughts.c - the rules of the draughts game: see draughts.h. */
#include "draughts.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- the squares and the diagonals ---- */

/* ray[s][d] = the squares from s in direction d, nearest first (len[s][d] of them).
 * Directions: 0 = up right (towards rank 8, file h), 1 = up left, 2 = down right, 3 = down left; White's men go up (0, 1). */
static uint8_t ray[32][4][7];
static uint8_t len[32][4];
static uint64_t zob[4][32], zob_side;

int dr_rank(int s) { return s >> 2; }
int dr_file(int s) { return 2 * (s & 3) + ((s >> 2) & 1); }

int dr_square(int file, int rank)
{
    if (file < 0 || file > 7 || rank < 0 || rank > 7 || ((file + rank) & 1))
        return -1;
    return rank * 4 + file / 2;
}

void dr_square_name(int s, char out[3])
{
    out[0] = (char)('a' + dr_file(s));
    out[1] = (char)('1' + dr_rank(s));
    out[2] = 0;
}

int dr_square_parse(const char *t)
{
    if (!t || !t[0] || !t[1])
        return -1;
    int f = tolower((unsigned char)t[0]) - 'a', r = t[1] - '1';
    return dr_square(f, r);
}

static uint64_t splitmix(uint64_t *x)
{
    uint64_t z = (*x += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

__attribute__((constructor)) static void tables(void)
{
    static const int df[4] = { 1, -1, 1, -1 }, dk[4] = { 1, 1, -1, -1 };
    for (int s = 0; s < 32; s++)
        for (int d = 0; d < 4; d++) {
            int f = dr_file(s), r = dr_rank(s), n = 0;
            for (;;) {
                f += df[d];
                r += dk[d];
                int t = dr_square(f, r);
                if (t < 0)
                    break;
                ray[s][d][n++] = (uint8_t)t;
            }
            len[s][d] = (uint8_t)n;
        }
    uint64_t x = 0x6b616265u;                                   /* "kabe" */
    for (int k = 0; k < 4; k++)
        for (int s = 0; s < 32; s++)
            zob[k][s] = splitmix(&x);
    zob_side = splitmix(&x);
}

static int popcount(uint32_t v) { return __builtin_popcount(v); }

/* the rank where a man of `side` becomes a king */
static uint32_t last_rank(int side) { return side == DR_WHITE ? 0xf0000000u : 0x0000000fu; }

/* ---- positions ---- */

uint64_t dr_key(const struct dr_pos *p)
{
    uint64_t k = p->side ? zob_side : 0;
    for (int s = 0; s < 32; s++) {
        uint32_t b = dr_bit(s);
        if (p->man[0] & b) k ^= zob[0][s];
        if (p->king[0] & b) k ^= zob[1][s];
        if (p->man[1] & b) k ^= zob[2][s];
        if (p->king[1] & b) k ^= zob[3][s];
    }
    return k;
}

void dr_start(struct dr_pos *p)
{
    memset(p, 0, sizeof(*p));
    p->man[DR_WHITE] = 0x00000fffu;
    p->man[DR_BLACK] = 0xfff00000u;
    p->side = DR_WHITE;
    p->key = dr_key(p);
}

int dr_at(const struct dr_pos *p, int s)
{
    uint32_t b = dr_bit(s);
    return (p->man[0] & b) ? DR_WMAN : (p->king[0] & b) ? DR_WKING : (p->man[1] & b) ? DR_BMAN : (p->king[1] & b) ? DR_BKING : DR_EMPTY;
}

int dr_count(const struct dr_pos *p, int side)
{
    return popcount(p->man[side] | p->king[side]);
}

int dr_set_fen(struct dr_pos *p, const char *fen, const char **err)
{
    const char *dummy;
    if (!err)
        err = &dummy;
    struct dr_pos q;
    memset(&q, 0, sizeof(q));
    while (*fen == ' ' || *fen == '"' || *fen == '[')
        fen++;
    char c = (char)toupper((unsigned char)*fen);
    if (c != 'W' && c != 'B') {
        *err = "it does not start with W or B (the side to move)";
        return -1;
    }
    q.side = c == 'W' ? DR_WHITE : DR_BLACK;
    fen++;
    while (*fen == ':') {
        fen++;
        char who = (char)toupper((unsigned char)*fen);
        if (who != 'W' && who != 'B') {
            *err = "a part does not start with W or B";
            return -1;
        }
        int side = who == 'W' ? DR_WHITE : DR_BLACK;
        fen++;
        while (*fen && *fen != ':' && *fen != '"' && *fen != ']' && *fen != ' ' && *fen != '\n') {
            bool king = false;
            if (*fen == 'K' || *fen == 'k') {
                king = true;
                fen++;
            }
            int s = dr_square_parse(fen);
            if (s < 0) {
                *err = "a square is not a dark square of the board (a1 .. h8)";
                return -1;
            }
            fen += 2;
            uint32_t b = dr_bit(s);
            if ((q.man[0] | q.man[1] | q.king[0] | q.king[1]) & b) {
                *err = "a square is given twice";
                return -1;
            }
            if (!king && (last_rank(side) & b)) {
                *err = "a man stands on the rank where it would be a king";
                return -1;
            }
            if (king)
                q.king[side] |= b;
            else
                q.man[side] |= b;
            if (*fen == ',')
                fen++;
            else if (*fen && *fen != ':' && *fen != '"' && *fen != ']' && *fen != ' ' && *fen != '\n') {
                *err = "squares are separated by commas";
                return -1;
            }
        }
    }
    while (*fen == ' ' || *fen == '"' || *fen == ']' || *fen == '\n' || *fen == '.')
        fen++;
    if (*fen) {
        *err = "something follows the position";
        return -1;
    }
    if (dr_count(&q, 0) > 12 || dr_count(&q, 1) > 12) {
        *err = "a side has more than 12 pieces";
        return -1;
    }
    q.key = dr_key(&q);
    *p = q;
    return 0;
}

static void fen_side(const struct dr_pos *p, int side, char *out, int n, int *at)
{
    int k = snprintf(out + *at, (size_t)(n - *at), ":%c", side == DR_WHITE ? 'W' : 'B');
    *at += k > 0 ? k : 0;
    bool first = true;
    for (int s = 0; s < 32 && *at < n - 6; s++) {
        uint32_t b = dr_bit(s);
        if (!((p->man[side] | p->king[side]) & b))
            continue;
        char nm[3];
        dr_square_name(s, nm);
        k = snprintf(out + *at, (size_t)(n - *at), "%s%s%s", first ? "" : ",", (p->king[side] & b) ? "K" : "", nm);
        *at += k > 0 ? k : 0;
        first = false;
    }
}

void dr_fen(const struct dr_pos *p, char *out, int n)
{
    if (n < 2)
        return;
    int at = snprintf(out, (size_t)n, "%c", p->side == DR_WHITE ? 'W' : 'B');
    fen_side(p, DR_WHITE, out, n, &at);
    fen_side(p, DR_BLACK, out, n, &at);
}

/* ---- the moves ---- */

struct gen {
    struct dr_move *out;
    int n;
    int from, side;
    bool king;                          /* the piece was a king when the move began */
    uint32_t occ, enemy;                /* occ without the moving piece; the taken ones stay in it */
    uint8_t path[DR_MAX_PATH];
};

bool dr_move_same(const struct dr_move *a, const struct dr_move *b)
{
    return a->from == b->from && a->n == b->n && a->taken == b->taken && !memcmp(a->path, b->path, a->n);
}

static void emit(struct gen *g, int n, uint32_t taken, bool promote)
{
    if (g->n >= DR_MAX_MOVES || n < 1)
        return;
    int to = g->path[n - 1];
    /* two ways to the same square over the same pieces end in the same position: one move (the first way found) */
    for (int i = 0; i < g->n; i++) {
        const struct dr_move *o = &g->out[i];
        if (o->from == g->from && o->to == to && o->taken == taken && o->promote == promote)
            return;
    }
    struct dr_move *m = &g->out[g->n++];
    memset(m, 0, sizeof(*m));
    m->from = (uint8_t)g->from;
    m->to = (uint8_t)to;
    m->n = (uint8_t)n;
    m->taken = taken;
    m->promote = promote;
    m->king = g->king;
    memcpy(m->path, g->path, (size_t)n);
}

/* can a king on s take something (with `taken` already jumped)? */
static bool king_can_take(const struct gen *g, int s, uint32_t taken)
{
    for (int d = 0; d < 4; d++) {
        int k = 0, L = len[s][d];
        while (k < L && !(g->occ & dr_bit(ray[s][d][k])))
            k++;
        if (k >= L - 1)
            continue;
        int v = ray[s][d][k];
        if ((g->enemy & dr_bit(v)) && !(taken & dr_bit(v)) && !(g->occ & dr_bit(ray[s][d][k + 1])))
            return true;
    }
    return false;
}

static void king_takes(struct gen *g, int s, uint32_t taken, int n, bool promote);

static void man_takes(struct gen *g, int s, uint32_t taken, int n)
{
    bool found = false;
    for (int d = 0; d < 4; d++) {
        if (len[s][d] < 2)
            continue;
        int v = ray[s][d][0], l = ray[s][d][1];
        if (!(g->enemy & dr_bit(v)) || (taken & dr_bit(v)) || (g->occ & dr_bit(l)) || n >= DR_MAX_PATH)
            continue;
        found = true;
        g->path[n] = (uint8_t)l;
        if (last_rank(g->side) & dr_bit(l))
            king_takes(g, l, taken | dr_bit(v), n + 1, true);      /* a king now, and it goes on as one */
        else
            man_takes(g, l, taken | dr_bit(v), n + 1);
    }
    if (!found && n > 0)
        emit(g, n, taken, false);
}

static void king_takes(struct gen *g, int s, uint32_t taken, int n, bool promote)
{
    bool found = false;
    for (int d = 0; d < 4; d++) {
        int k = 0, L = len[s][d];
        while (k < L && !(g->occ & dr_bit(ray[s][d][k])))
            k++;
        if (k >= L - 1)
            continue;
        int v = ray[s][d][k];
        if (!(g->enemy & dr_bit(v)) || (taken & dr_bit(v)))
            continue;
        uint8_t land[7];
        int nl = 0;
        for (int j = k + 1; j < L && !(g->occ & dr_bit(ray[s][d][j])); j++)
            land[nl++] = ray[s][d][j];
        if (!nl || n >= DR_MAX_PATH)
            continue;
        found = true;
        uint32_t nt = taken | dr_bit(v);
        bool more[7], any = false;
        for (int i = 0; i < nl; i++) {
            more[i] = king_can_take(g, land[i], nt);
            any = any || more[i];
        }
        for (int i = 0; i < nl; i++) {
            g->path[n] = land[i];
            if (any) {
                if (more[i])                                    /* it must land where it can take more */
                    king_takes(g, land[i], nt, n + 1, promote);
            } else {
                emit(g, n + 1, nt, promote);
            }
        }
    }
    if (!found && n > 0)
        emit(g, n, taken, promote);                             /* (a man that became a king on its last jump) */
}

bool dr_can_capture(const struct dr_pos *p, int side)
{
    struct gen g;
    memset(&g, 0, sizeof(g));
    uint32_t all = p->man[0] | p->man[1] | p->king[0] | p->king[1];
    g.enemy = p->man[side ^ 1] | p->king[side ^ 1];
    for (uint32_t b = p->man[side]; b; b &= b - 1) {
        int s = __builtin_ctz(b);
        for (int d = 0; d < 4; d++) {
            if (len[s][d] < 2)
                continue;
            if ((g.enemy & dr_bit(ray[s][d][0])) && !(all & dr_bit(ray[s][d][1])))
                return true;
        }
    }
    for (uint32_t b = p->king[side]; b; b &= b - 1) {
        int s = __builtin_ctz(b);
        g.occ = all & ~dr_bit(s);
        if (king_can_take(&g, s, 0))
            return true;
    }
    return false;
}

int dr_gen(const struct dr_pos *p, struct dr_move *out)
{
    struct gen g;
    memset(&g, 0, sizeof(g));
    g.out = out;
    g.side = p->side;
    uint32_t all = p->man[0] | p->man[1] | p->king[0] | p->king[1];
    g.enemy = p->man[p->side ^ 1] | p->king[p->side ^ 1];
    uint32_t own = p->man[p->side] | p->king[p->side];
    if (dr_can_capture(p, p->side)) {
        for (uint32_t b = own; b; b &= b - 1) {
            int s = __builtin_ctz(b);
            g.from = s;
            g.king = (p->king[p->side] & dr_bit(s)) != 0;
            g.occ = all & ~dr_bit(s);
            if (g.king)
                king_takes(&g, s, 0, 0, false);
            else
                man_takes(&g, s, 0, 0);
        }
        return g.n;
    }
    int fwd0 = p->side == DR_WHITE ? 0 : 2;
    for (uint32_t b = p->man[p->side]; b; b &= b - 1) {
        int s = __builtin_ctz(b);
        g.from = s;
        g.king = false;
        for (int d = fwd0; d < fwd0 + 2; d++) {
            if (!len[s][d] || (all & dr_bit(ray[s][d][0])))
                continue;
            g.path[0] = ray[s][d][0];
            emit(&g, 1, 0, (last_rank(p->side) & dr_bit(ray[s][d][0])) != 0);
        }
    }
    for (uint32_t b = p->king[p->side]; b; b &= b - 1) {
        int s = __builtin_ctz(b);
        g.from = s;
        g.king = true;
        for (int d = 0; d < 4; d++)
            for (int k = 0; k < len[s][d] && !(all & dr_bit(ray[s][d][k])); k++) {
                g.path[0] = ray[s][d][k];
                emit(&g, 1, 0, false);
            }
    }
    return g.n;
}

void dr_make(struct dr_pos *p, const struct dr_move *m)
{
    int s = p->side, o = s ^ 1;
    uint32_t fb = dr_bit(m->from), tb = dr_bit(m->to);
    bool king = (p->king[s] & fb) != 0;
    p->key ^= zob[s * 2 + (king ? 1 : 0)][m->from];
    p->man[s] &= ~fb;
    p->king[s] &= ~fb;
    for (uint32_t t = m->taken; t; t &= t - 1) {
        int v = __builtin_ctz(t);
        if (p->man[o] & dr_bit(v))
            p->key ^= zob[o * 2][v];
        else if (p->king[o] & dr_bit(v))
            p->key ^= zob[o * 2 + 1][v];
    }
    p->man[o] &= ~m->taken;
    p->king[o] &= ~m->taken;
    bool now_king = king || m->promote;
    if (now_king)
        p->king[s] |= tb;
    else
        p->man[s] |= tb;
    p->key ^= zob[s * 2 + (now_king ? 1 : 0)][m->to];
    p->side = o;
    p->key ^= zob_side;
}

void dr_move_text(const struct dr_move *m, char *out, int n)
{
    char nm[3];
    dr_square_name(m->from, nm);
    int at = snprintf(out, (size_t)n, "%s", nm);
    for (int i = 0; i < m->n && at < n - 4; i++) {
        dr_square_name(m->path[i], nm);
        int k = snprintf(out + at, (size_t)(n - at), "%c%s", m->taken ? ':' : '-', nm);
        at += k > 0 ? k : 0;
    }
}

int dr_move_parse(const struct dr_pos *p, const char *text, struct dr_move *out, const char **err)
{
    const char *dummy;
    if (!err)
        err = &dummy;
    int sq[DR_MAX_PATH + 1], ns = 0;
    const char *t = text;
    while (*t == ' ')
        t++;
    while (*t && ns <= DR_MAX_PATH) {
        int s = dr_square_parse(t);
        if (s < 0) {
            *err = "not a square of the board";
            return -1;
        }
        sq[ns++] = s;
        t += 2;
        if (*t == '-' || *t == ':' || *t == 'x' || *t == 'X')
            t++;
        else
            break;
    }
    while (*t == ' ' || *t == '\n')
        t++;
    if (*t || ns < 2) {
        *err = "a move is written like c3-d4 or c3:e5:g3";
        return -1;
    }
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(p, ms), found = -1, count = 0;
    for (int i = 0; i < n; i++) {
        const struct dr_move *m = &ms[i];
        if (m->from != sq[0] || m->to != sq[ns - 1])
            continue;
        if (ns > 2) {
            if (ns - 1 != m->n)
                continue;
            bool same = true;
            for (int k = 0; k < m->n; k++)
                same = same && m->path[k] == sq[k + 1];
            if (!same)
                continue;
        }
        found = i;
        count++;
    }
    if (count == 0) {
        *err = n && ms[0].taken ? "not a legal move (a capture is compulsory)" : "not a legal move";
        return -1;
    }
    if (count > 1) {
        *err = "more than one capture goes there: give every square it lands on";
        return -1;
    }
    *out = ms[found];
    return 0;
}

uint64_t dr_perft(const struct dr_pos *p, int depth)
{
    struct dr_move ms[DR_MAX_MOVES];
    int n = dr_gen(p, ms);
    if (depth <= 1)
        return depth == 1 ? (uint64_t)n : 1;
    uint64_t total = 0;
    for (int i = 0; i < n; i++) {
        struct dr_pos q = *p;
        dr_make(&q, &ms[i]);
        total += dr_perft(&q, depth - 1);
    }
    return total;
}

/* ---- a game ---- */

static int game_room(struct dr_game *g, int need)
{
    if (need <= g->cap)
        return 0;
    int cap = g->cap ? g->cap * 2 : 128;
    while (cap < need)
        cap *= 2;
    struct dr_ply *ply = realloc(g->ply, (size_t)cap * sizeof(*ply));
    if (!ply)
        return -1;
    g->ply = ply;
    struct dr_pos *pa = realloc(g->pos_at, (size_t)(cap + 1) * sizeof(*pa));
    if (!pa)
        return -1;
    g->pos_at = pa;
    uint64_t *h = realloc(g->hist, (size_t)(cap + 1) * sizeof(*h));
    if (!h)
        return -1;
    g->hist = h;
    g->cap = cap;
    return 0;
}

int dr_game_init(struct dr_game *g, const char *fen, const char **err)
{
    memset(g, 0, sizeof(*g));
    if (fen) {
        if (dr_set_fen(&g->start, fen, err) < 0)
            return -1;
    } else {
        dr_start(&g->start);
    }
    if (game_room(g, 1) < 0)
        return -1;
    g->pos = g->start;
    g->pos_at[0] = g->start;
    g->hist[0] = g->start.key;
    return 0;
}

void dr_game_free(struct dr_game *g)
{
    free(g->ply);
    free(g->pos_at);
    free(g->hist);
    memset(g, 0, sizeof(*g));
}

int dr_game_play(struct dr_game *g, const struct dr_move *m)
{
    if (game_room(g, g->n + 2) < 0)
        return -1;
    struct dr_ply *pl = &g->ply[g->n];
    pl->m = *m;
    dr_move_text(m, pl->text, sizeof(pl->text));
    dr_make(&g->pos, m);
    g->n++;
    g->pos_at[g->n] = g->pos;
    g->hist[g->n] = g->pos.key;
    return 0;
}

int dr_game_undo(struct dr_game *g)
{
    if (g->n == 0)
        return -1;
    g->n--;
    g->pos = g->pos_at[g->n];
    return 0;
}

int dr_game_quiet_kings(const struct dr_game *g)
{
    int k = 0;
    for (int i = g->n - 1; i >= 0 && g->ply[i].m.king && !g->ply[i].m.taken; i--)
        k++;
    return k;
}

/* three kings or more (and nothing else needed) against one lone king: the side that has them, else -1 */
static int odds_side(const struct dr_pos *p)
{
    for (int s = 0; s < 2; s++) {
        int o = s ^ 1;
        if (!p->man[o] && popcount(p->king[o]) == 1 && popcount(p->king[s]) >= 3)
            return s;
    }
    return -1;
}

int dr_game_odds_plies(const struct dr_game *g)
{
    int s = odds_side(&g->pos);
    if (s < 0)
        return -1;
    int i = g->n;
    while (i > 0 && odds_side(&g->pos_at[i - 1]) == s)
        i--;
    return g->n - i;
}

enum dr_status dr_game_status(const struct dr_game *g)
{
    struct dr_move ms[DR_MAX_MOVES];
    if (dr_gen(&g->pos, ms) == 0)
        return DR_LOST;
    int same = 0;
    for (int i = g->n; i >= 0; i -= 2)
        if (g->hist[i] == g->pos.key && ++same >= 3)
            return DR_DRAW_REPETITION;
    if (dr_game_odds_plies(g) >= 30)                      /* (before the kings' rule: here only kings move anyway, this is the reason to name) */
        return DR_DRAW_ODDS;
    if (dr_game_quiet_kings(g) >= 30)
        return DR_DRAW_KINGS;
    return DR_ONGOING;
}
