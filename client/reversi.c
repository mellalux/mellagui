#include "reversi.h"
#include "../src/lang.h"

#include <stdio.h>
#include <string.h>

#define NOT_A 0xfefefefefefefefeull          /* everything but column a (bit 0 of every byte) */
#define NOT_H 0x7f7f7f7f7f7f7f7full

/* every bit one step in direction d (0..7), what leaves the board is dropped */
static inline uint64_t shift(uint64_t b, int d)
{
    switch (d) {
    case 0: return (b << 1) & NOT_A;         /* east */
    case 1: return (b >> 1) & NOT_H;         /* west */
    case 2: return b << 8;
    case 3: return b >> 8;
    case 4: return (b << 9) & NOT_A;
    case 5: return (b << 7) & NOT_H;
    case 6: return (b >> 7) & NOT_A;
    default: return (b >> 9) & NOT_H;
    }
}

static uint64_t moves_of(uint64_t own, uint64_t opp)
{
    uint64_t empty = ~(own | opp), m = 0;
    for (int d = 0; d < 8; d++) {
        uint64_t t = shift(own, d) & opp;
        for (int i = 0; i < 5; i++)
            t |= shift(t, d) & opp;
        m |= shift(t, d) & empty;
    }
    return m;
}

static uint64_t flips_of(uint64_t own, uint64_t opp, int sq)
{
    uint64_t at = 1ull << sq, all = 0;
    if ((own | opp) & at)
        return 0;
    for (int d = 0; d < 8; d++) {
        uint64_t run = 0, t = shift(at, d);
        while (t & opp) {
            run |= t;
            t = shift(t, d);
        }
        if (t & own)
            all |= run;
    }
    return all;
}

void rv_start(struct rv_pos *p)
{
    p->disc[RV_BLACK] = 1ull << 28 | 1ull << 35;            /* e4 and d5 */
    p->disc[RV_WHITE] = 1ull << 27 | 1ull << 36;            /* d4 and e5 */
    p->side = RV_BLACK;
}

uint64_t rv_moves(const struct rv_pos *p) { return moves_of(p->disc[p->side], p->disc[!p->side]); }

uint64_t rv_flips(const struct rv_pos *p, int sq)
{
    return sq < 0 || sq > 63 ? 0 : flips_of(p->disc[p->side], p->disc[!p->side], sq);
}

bool rv_play(struct rv_pos *p, int sq)
{
    uint64_t f = rv_flips(p, sq);
    if (!f)
        return false;
    p->disc[p->side] |= f | 1ull << sq;
    p->disc[!p->side] &= ~f;
    if (moves_of(p->disc[!p->side], p->disc[p->side]))
        p->side = !p->side;
    return true;
}

bool rv_over(const struct rv_pos *p)
{
    return !moves_of(p->disc[0], p->disc[1]) && !moves_of(p->disc[1], p->disc[0]);
}

int rv_count(const struct rv_pos *p, int colour) { return __builtin_popcountll(p->disc[colour]); }

void rv_name(int sq, char out[3])
{
    out[0] = (char)('a' + sq % 8);
    out[1] = (char)('1' + sq / 8);
    out[2] = 0;
}

int rv_from_name(const char *s)
{
    if (!s || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8' || s[2])
        return -1;
    return (s[1] - '1') * 8 + (s[0] - 'a');
}

uint64_t rv_perft(const struct rv_pos *p, int depth)
{
    if (depth <= 0)
        return 1;
    uint64_t m = rv_moves(p), n = 0;
    while (m) {
        struct rv_pos q = *p;
        rv_play(&q, __builtin_ctzll(m));
        m &= m - 1;
        n += rv_perft(&q, depth - 1);
    }
    return n;
}

/* ---- the computer ---- */

/* what a square is worth: corners are never lost, the squares beside an empty corner give it away */
static const int8_t WEIGHT[64] = {
    100, -25, 10, 5, 5, 10, -25, 100,
    -25, -45, -2, -2, -2, -2, -45, -25,
    10, -2, 3, 1, 1, 3, -2, 10,
    5, -2, 1, 1, 1, 1, -2, 5,
    5, -2, 1, 1, 1, 1, -2, 5,
    10, -2, 3, 1, 1, 3, -2, 10,
    -25, -45, -2, -2, -2, -2, -45, -25,
    100, -25, 10, 5, 5, 10, -25, 100,
};

#define WIN 100000

static int evaluate(uint64_t own, uint64_t opp)
{
    static const int corner[4] = { 0, 7, 56, 63 };
    int score = 0;
    uint64_t taken = own | opp;
    for (uint64_t b = own; b; b &= b - 1)
        score += WEIGHT[__builtin_ctzll(b)];
    for (uint64_t b = opp; b; b &= b - 1)
        score -= WEIGHT[__builtin_ctzll(b)];
    for (int c = 0; c < 4; c++) {                           /* beside a corner that is taken the penalty is gone */
        if (!(taken & 1ull << corner[c]))
            continue;
        int dx = corner[c] % 8 ? -1 : 1, dy = corner[c] / 8 ? -8 : 8;
        int near[3] = { corner[c] + dx, corner[c] + dy, corner[c] + dx + dy };
        for (int k = 0; k < 3; k++) {
            if (own & 1ull << near[k])
                score -= WEIGHT[near[k]];
            if (opp & 1ull << near[k])
                score += WEIGHT[near[k]];
        }
    }
    score += 8 * (__builtin_popcountll(moves_of(own, opp)) - __builtin_popcountll(moves_of(opp, own)));       /* freedom to move */
    return score;
}

/* negamax with alpha-beta; `exact` = to the end of the game, the score is the disc difference */
static int search(uint64_t own, uint64_t opp, int depth, int alpha, int beta, bool exact, bool passed)
{
    uint64_t m = moves_of(own, opp);
    if (!m) {
        if (passed || !moves_of(opp, own)) {                /* the end: the empty squares are the winner's */
            int a = __builtin_popcountll(own), b = __builtin_popcountll(opp), diff = a - b;
            if (diff > 0)
                diff += 64 - a - b;
            else if (diff < 0)
                diff -= 64 - a - b;
            return diff > 0 ? WIN + diff : diff < 0 ? -WIN + diff : 0;
        }
        return -search(opp, own, depth, -beta, -alpha, exact, true);
    }
    if (!exact && depth <= 0)
        return evaluate(own, opp);
    int best = -2 * WIN;
    while (m) {
        int sq = -1, w = -1000;                             /* good squares first: more is cut off */
        for (uint64_t t = m; t; t &= t - 1) {
            int s = __builtin_ctzll(t);
            if (WEIGHT[s] > w) {
                w = WEIGHT[s];
                sq = s;
            }
        }
        m &= ~(1ull << sq);
        uint64_t f = flips_of(own, opp, sq);
        int v = -search(opp & ~f, own | f | 1ull << sq, depth - 1, -beta, -alpha, exact, false);
        if (v > best)
            best = v;
        if (v > alpha)
            alpha = v;
        if (alpha >= beta)
            break;
    }
    return best;
}

const char *rv_level_name(int level)
{
    static const char *const names[RV_LEVELS] = { N_("Beginner"), N_("Easy"), N_("Medium"), N_("Strong"), N_("Very strong") };
    return level >= 1 && level <= RV_LEVELS ? names[level - 1] : "";
}

int rv_best(const struct rv_pos *p, int level, uint32_t seed)
{
    static const int depth[RV_LEVELS] = { 1, 2, 3, 6, 8 };
    static const int noise[RV_LEVELS] = { 90, 30, 10, 0, 0 };       /* how far the weak levels misjudge a move */
    static const int solve[RV_LEVELS] = { 0, 0, 6, 10, 13 };        /* with this many empty squares or fewer: to the end */
    level = level < 1 ? 1 : level > RV_LEVELS ? RV_LEVELS : level;
    uint64_t own = p->disc[p->side], opp = p->disc[!p->side], m = moves_of(own, opp);
    bool exact = 64 - __builtin_popcountll(own | opp) <= solve[level - 1];
    int best = -1, score = -4 * WIN;
    uint32_t x = seed * 2654435761u + 7u;
    while (m) {
        int sq = __builtin_ctzll(m);
        m &= m - 1;
        uint64_t f = flips_of(own, opp, sq);
        int v = -search(opp & ~f, own | f | 1ull << sq, depth[level - 1] - 1, -2 * WIN, 2 * WIN, exact, false);
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        if (noise[level - 1] && !exact)
            v += (int)(x % (uint32_t)(2 * noise[level - 1] + 1)) - noise[level - 1];
        else
            v = v * 4 + (int)(x % 4u);                      /* equal moves: not always the same one */
        if (best < 0 || v > score) {                        /* the first one always: when every move loses, one is still played */
            score = v;
            best = sq;
        }
    }
    return best;
}
