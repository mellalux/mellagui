/* See patience.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "patience.h"

static uint32_t rnd(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

static int red(uint8_t c) { return pc_suit(c) == 1 || pc_suit(c) == 2; }
static uint8_t top(const struct ppile *p) { return p->c[p->n - 1]; }
static void put(struct ppile *p, uint8_t c) { if (p->n < PC_MAX) p->c[p->n++] = c; }

static int add_pile(struct pboard *b, int kind, float x, float y)
{
    struct ppile *p = &b->p[b->npiles];
    memset(p, 0, sizeof(*p));
    p->kind = (uint8_t)kind;
    p->x = x;
    p->y = y;
    return b->npiles++;
}

static int first_of(const struct pboard *b, int kind)
{
    for (int i = 0; i < b->npiles; i++)
        if (b->p[i].kind == kind)
            return i;
    return -1;
}

void patience_deal(struct pboard *b, int game, int level, uint32_t seed)
{
    memset(b, 0, sizeof(*b));
    b->game = game;
    b->level = level;
    b->seed = seed;
    uint8_t deck[PC_MAX];
    int n = game == PG_SPIDER ? 104 : 52;
    /* Spider: the level is the number of suits (Easy spades only, Medium spades and hearts; Hard and Random all four) */
    int suits = game != PG_SPIDER ? 4 : level == 1 ? 1 : level == 2 ? 2 : 4;
    for (int i = 0; i < n; i++)
        deck[i] = game != PG_SPIDER ? (uint8_t)i : (uint8_t)((i / 13 % suits) * 13 + i % 13);
    uint32_t s = seed * 2654435761u + 12345u + (uint32_t)game * 977u;
    for (int i = 0; i < 8; i++)
        rnd(&s);
    for (int i = n - 1; i > 0; i--) {
        int k = (int)(rnd(&s) % (uint32_t)(i + 1));
        uint8_t t = deck[i];
        deck[i] = deck[k];
        deck[k] = t;
    }
    int at = 0;
    if (game == PG_FREECELL) {
        int cells = level == 1 ? 5 : level == 3 ? 3 : 4;
        for (int i = 0; i < cells; i++)
            add_pile(b, PP_CELL, (float)i * (cells == 5 ? 0.8f : 1.0f), 0);
        for (int i = 0; i < 4; i++)
            add_pile(b, PP_FOUND, (float)(4 + i), 0);
        int col = b->npiles;
        for (int i = 0; i < 8; i++)
            add_pile(b, PP_COL, (float)i, 1);
        for (; at < n; at++)
            put(&b->p[col + at % 8], (uint8_t)(deck[at] | PC_UP));
    } else if (game == PG_SPIDER) {
        int stock = add_pile(b, PP_STOCK, 0, 0);
        add_pile(b, PP_DONE, 9, 0);
        int col = b->npiles;
        for (int i = 0; i < 10; i++)
            add_pile(b, PP_COL, (float)i, 1);
        for (; at < 54; at++)
            put(&b->p[col + at % 10], (uint8_t)(deck[at] | (at >= 44 ? PC_UP : 0)));
        for (; at < n; at++)
            put(&b->p[stock], deck[at]);
    } else {
        int stock = add_pile(b, PP_STOCK, game == PG_PYRAMID ? 0 : 3, game == PG_PYRAMID ? 0 : 2.65f);
        int waste = add_pile(b, PP_WASTE, game == PG_PYRAMID ? 6 : 4.5f, game == PG_PYRAMID ? 0 : 2.65f);
        int first = b->npiles;
        if (game == PG_PYRAMID) {
            for (int r = 0; r < 7; r++)
                for (int i = 0; i <= r; i++) {
                    int k = add_pile(b, PP_SLOT, 3.0f - (float)r * 0.5f + (float)i, (float)r * 0.45f);
                    if (r < 6) {
                        b->p[k].cover[0] = (uint8_t)(first + (r + 1) * (r + 2) / 2 + i + 1);
                        b->p[k].cover[1] = (uint8_t)(b->p[k].cover[0] + 1);
                    }
                }
        } else {
            static const int count[4] = { 3, 6, 9, 10 };
            for (int r = 0; r < 4; r++)
                for (int i = 0; i < count[r]; i++) {
                    float x = r == 0 ? 1.5f + 3.0f * (float)i : r == 1 ? 1.0f + (float)i + (float)(i / 2) : r == 2 ? 0.5f + (float)i : (float)i;
                    int k = add_pile(b, PP_SLOT, x, (float)r * 0.5f);
                    /* rows start at slot 0, 3, 9 and 18 */
                    int c = r == 0 ? 3 + 2 * i : r == 1 ? 9 + i + i / 2 : r == 2 ? 18 + i : -1;
                    if (c >= 0) {
                        b->p[k].cover[0] = (uint8_t)(first + c + 1);
                        b->p[k].cover[1] = (uint8_t)(first + c + 2);
                    }
                }
        }
        for (int i = first; i < b->npiles; i++)
            put(&b->p[i], (uint8_t)(deck[at++] | PC_UP));
        if (game == PG_TRIPEAKS) {                              /* (the peaks: only the front row lies face up) */
            for (int i = first; i < first + 18; i++)
                b->p[i].c[0] &= 0x7f;
            put(&b->p[waste], (uint8_t)(deck[at++] | PC_UP));
        }
        while (at < n)
            put(&b->p[stock], deck[at++]);
    }
}

bool patience_uncovered(const struct pboard *b, int pile)
{
    const struct ppile *p = &b->p[pile];
    for (int k = 0; k < 2; k++)
        if (p->cover[k] && b->p[p->cover[k] - 1].n)
            return false;
    return true;
}

/* FreeCell moves one card at a time; a run goes as far as the free places allow. */
static int run_limit(const struct pboard *b, int to)
{
    int cells = 0, cols = 0;
    for (int i = 0; i < b->npiles; i++) {
        if (b->p[i].kind == PP_CELL && !b->p[i].n)
            cells++;
        if (b->p[i].kind == PP_COL && !b->p[i].n && i != to)
            cols++;
    }
    return (cells + 1) << cols;
}

bool patience_movable(const struct pboard *b, int pile, int idx)
{
    if (pile < 0 || pile >= b->npiles)
        return false;
    const struct ppile *p = &b->p[pile];
    if (idx < 0 || idx >= p->n || !(p->c[idx] & PC_UP) || p->kind == PP_STOCK || p->kind == PP_DONE || p->kind == PP_FOUND)
        return false;
    if (b->game == PG_PYRAMID || b->game == PG_TRIPEAKS)
        return idx == p->n - 1 && (p->kind == PP_WASTE ? b->game == PG_PYRAMID : patience_uncovered(b, pile));
    for (int i = idx; i + 1 < p->n; i++) {
        uint8_t a = p->c[i], c = p->c[i + 1];
        if (pc_rank(a) != pc_rank(c) + 1 || (b->game == PG_SPIDER ? pc_suit(a) != pc_suit(c) : red(a) == red(c)))
            return false;
    }
    return true;
}

bool patience_can(const struct pboard *b, struct pmove m)
{
    if (m.from < 0 || m.from >= b->npiles || m.to >= b->npiles)
        return false;
    const struct ppile *f = &b->p[m.from];
    if (f->kind == PP_STOCK) {
        if (b->game == PG_SPIDER) {                                     /* a card to every column; none may be empty */
            for (int i = 0; i < b->npiles; i++)
                if (b->p[i].kind == PP_COL && !b->p[i].n)
                    return false;
            return f->n > 0;
        }
        return f->n > 0 || (b->game == PG_PYRAMID && b->passes < 2 && b->p[first_of(b, PP_WASTE)].n > 0);
    }
    if (!patience_movable(b, m.from, m.idx))
        return false;
    uint8_t c = f->c[m.idx];
    int count = f->n - m.idx;
    if (b->game == PG_PYRAMID) {
        if (m.to < 0)
            return pc_rank(c) == 13;
        const struct ppile *t = &b->p[m.to];
        return m.to != m.from && t->n && patience_movable(b, m.to, t->n - 1) && pc_rank(c) + pc_rank(top(t)) == 13;
    }
    if (b->game == PG_TRIPEAKS) {
        const struct ppile *w = &b->p[first_of(b, PP_WASTE)];
        if (m.to >= 0 && b->p[m.to].kind != PP_WASTE)
            return false;
        int d = abs(pc_rank(c) - pc_rank(top(w)));
        return f->kind == PP_SLOT && (d == 1 || d == 12);
    }
    if (m.to < 0 || m.to == m.from)
        return false;
    const struct ppile *t = &b->p[m.to];
    if (t->kind == PP_CELL)
        return count == 1 && !t->n;
    if (t->kind == PP_FOUND)                                            /* the four foundations stand in the order of the suits, from column 4 */
        return count == 1 && pc_suit(c) == (int)t->x - 4 && pc_rank(c) == t->n + 1;
    if (t->kind != PP_COL)
        return false;
    if (b->game == PG_FREECELL && count > run_limit(b, m.to))
        return false;
    if (!t->n)
        return true;
    return pc_rank(top(t)) == pc_rank(c) + 1 && (b->game == PG_SPIDER || red(top(t)) != red(c));
}

static void turn_top(struct ppile *p)
{
    if (p->kind == PP_COL && p->n)
        p->c[p->n - 1] |= PC_UP;
}

/* Spider: King down to Ace of one suit at the foot of a column goes away. */
static void take_suits(struct pboard *b)
{
    int done = first_of(b, PP_DONE);
    for (int i = 0; i < b->npiles; i++) {
        struct ppile *p = &b->p[i];
        if (p->kind != PP_COL || p->n < 13 || pc_rank(p->c[p->n - 13]) != 13 || !patience_movable(b, i, p->n - 13))
            continue;
        p->n -= 13;
        put(&b->p[done], p->c[p->n]);
        turn_top(p);
    }
}

bool patience_move(struct pboard *b, struct pmove m)
{
    if (!patience_can(b, m))
        return false;
    struct ppile *f = &b->p[m.from];
    int w = first_of(b, PP_WASTE);
    if (f->kind == PP_STOCK) {
        if (b->game == PG_SPIDER) {
            for (int i = 0; i < b->npiles && f->n; i++)
                if (b->p[i].kind == PP_COL)
                    put(&b->p[i], (uint8_t)(f->c[--f->n] | PC_UP));
            take_suits(b);
        } else if (f->n) {
            put(&b->p[w], (uint8_t)(f->c[--f->n] | PC_UP));
        } else {                                                        /* (the pyramid's waste goes back, twice) */
            while (b->p[w].n)
                put(f, (uint8_t)(b->p[w].c[--b->p[w].n] & 0x7f));
            b->passes++;
        }
    } else if (b->game == PG_PYRAMID) {
        f->n--;
        if (m.to >= 0)
            b->p[m.to].n--;
    } else if (b->game == PG_TRIPEAKS) {
        put(&b->p[w], f->c[--f->n]);
    } else {
        struct ppile *t = &b->p[m.to];
        for (int i = m.idx; i < f->n; i++)
            put(t, f->c[i]);
        f->n = (uint8_t)m.idx;
        turn_top(f);
        if (b->game == PG_SPIDER)
            take_suits(b);
    }
    if (b->game == PG_TRIPEAKS)                                         /* a card that nothing lies on any more turns over */
        for (int i = 0; i < b->npiles; i++)
            if (b->p[i].kind == PP_SLOT && b->p[i].n && patience_uncovered(b, i))
                b->p[i].c[0] |= PC_UP;
    b->moves++;
    return true;
}

bool patience_won(const struct pboard *b)
{
    for (int i = 0; i < b->npiles; i++) {
        const struct ppile *p = &b->p[i];
        if (((b->game == PG_PYRAMID || b->game == PG_TRIPEAKS) && p->kind == PP_SLOT && p->n) ||
            (b->game == PG_SPIDER && p->kind == PP_COL && p->n) || (b->game == PG_SPIDER && p->kind == PP_STOCK && p->n) ||
            (b->game == PG_FREECELL && (p->kind == PP_COL || p->kind == PP_CELL) && p->n))
            return false;
    }
    return true;
}

bool patience_auto(const struct pboard *b, int pile, int idx, struct pmove *m)
{
    *m = (struct pmove){ pile, idx, -1 };
    if (!patience_movable(b, pile, idx))
        return false;
    if (b->game == PG_PYRAMID || b->game == PG_TRIPEAKS)                /* (a pair of the pyramid is chosen by the player) */
        return patience_can(b, *m);
    static const int order[3] = { PP_FOUND, PP_COL, PP_CELL };
    uint8_t c = b->p[pile].c[idx];
    for (int k = 0; k < 3; k++) {
        int best = -1, score = -1;
        for (int t = 0; t < b->npiles; t++) {
            m->to = t;
            if (b->p[t].kind != order[k] || !patience_can(b, *m))
                continue;
            /* a column of the same suit before another one, another card before an empty place */
            int sc = !b->p[t].n ? 0 : pc_suit(top(&b->p[t])) == pc_suit(c) ? 2 : 1;
            if (sc > score) {
                score = sc;
                best = t;
            }
        }
        if (best >= 0) {
            m->to = best;
            return true;
        }
    }
    return false;
}

int patience_moves(const struct pboard *b, struct pmove *m, int max)
{
    int n = 0, stock = first_of(b, PP_STOCK);
#define ADD(f, i, t) do { struct pmove mv = { (f), (i), (t) }; if (n < max && patience_can(b, mv)) m[n++] = mv; } while (0)
    if (b->game == PG_PYRAMID || b->game == PG_TRIPEAKS) {
        for (int i = b->npiles - 1; i >= 0; i--) {                      /* the front rows first */
            const struct ppile *p = &b->p[i];
            if (!p->n || p->kind == PP_STOCK)
                continue;
            ADD(i, p->n - 1, -1);
            if (b->game == PG_PYRAMID)
                for (int j = i - 1; j >= 0; j--)
                    if (b->p[j].n && b->p[j].kind != PP_STOCK)
                        ADD(i, p->n - 1, j);
        }
    } else {
        /* passes: up to a foundation; a run onto a card (of the same suit first); to an empty column; to a free cell */
        for (int pass = 0; pass < 5; pass++) {
            for (int f = 0; f < b->npiles; f++) {
                const struct ppile *p = &b->p[f];
                if (p->kind != PP_COL && p->kind != PP_CELL)
                    continue;
                for (int i = 0; i < p->n; i++) {
                    if (!patience_movable(b, f, i))
                        continue;
                    bool same_run = i > 0 && patience_movable(b, f, i - 1);
                    bool empty_done = false;
                    for (int t = 0; t < b->npiles; t++) {
                        const struct ppile *d = &b->p[t];
                        if (pass == 0 && d->kind == PP_FOUND)
                            ADD(f, i, t);
                        else if ((pass == 1 || pass == 2) && d->kind == PP_COL && d->n && !same_run) {
                            /* (a card that already lies on the right rank only moves to join its own suit) */
                            bool sits = b->game == PG_SPIDER && i > 0 && (p->c[i - 1] & PC_UP) && pc_rank(p->c[i - 1]) == pc_rank(p->c[i]) + 1;
                            if ((pc_suit(top(d)) == pc_suit(p->c[i])) == (pass == 1) && !(sits && pass == 2))
                                ADD(f, i, t);
                        } else if (pass == 3 && d->kind == PP_COL && !d->n && !empty_done && (i > 0 || p->kind == PP_CELL)) {
                            empty_done = true;
                            ADD(f, i, t);
                        } else if (pass == 4 && d->kind == PP_CELL && !d->n && !empty_done && p->kind == PP_COL) {
                            empty_done = true;
                            ADD(f, i, t);
                        }
                    }
                }
            }
        }
    }
    if (stock >= 0)
        ADD(stock, 0, -1);
#undef ADD
    return n;
}

/* ---- how hard a deal of the pyramid or the peaks is ---- */

#define QUICK 400
#define LIMIT 20000
#define SEEN (1u << 16)

static uint64_t hash(const struct pboard *b)
{
    uint64_t h = 1469598103934665603u + (uint64_t)b->passes;
    for (int i = 0; i < b->npiles; i++) {
        h = (h ^ b->p[i].n) * 1099511628211u;
        if (b->p[i].kind != PP_SLOT)
            for (int k = 0; k < b->p[i].n; k++)
                h = (h ^ (uint64_t)(b->p[i].c[k] & 0x7f)) * 1099511628211u;
    }
    return h ? h : 1;
}

static bool solve(const struct pboard *b, uint64_t *seen, int *nodes)
{
    if (patience_won(b))
        return true;
    uint64_t h = hash(b);
    size_t i = (size_t)h & (SEEN - 1);
    while (seen[i]) {
        if (seen[i] == h)
            return false;
        i = (i + 1) & (SEEN - 1);
    }
    seen[i] = h;
    if (++*nodes >= LIMIT)
        return false;
    struct pmove m[64];
    int n = patience_moves(b, m, 64);
    for (int k = 0; k < n && *nodes < LIMIT; k++) {
        struct pboard next = *b;
        patience_move(&next, m[k]);
        if (solve(&next, seen, nodes))
            return true;
    }
    return false;
}

/* The player that never thinks ahead: always the first of the moves. */
static bool greedy(struct pboard b)
{
    struct pmove m[64];
    for (int k = 0; k < 300 && !patience_won(&b); k++) {
        if (!patience_moves(&b, m, 64))
            return false;
        patience_move(&b, m[0]);
    }
    return patience_won(&b);
}

int patience_rate(const struct pboard *b)
{
    if (greedy(*b))
        return 1;
    uint64_t *seen = calloc(SEEN, sizeof(*seen));
    if (!seen)
        return 0;
    int nodes = 0;
    bool won = solve(b, seen, &nodes);
    free(seen);
    return !won ? 0 : nodes <= QUICK ? 2 : 3;
}

/* For FreeCell and Spider the level is in the rules of the deal (cells, suits), so any seed will do. */
bool patience_find_seed(uint32_t *seed, int game, int level, int tries)
{
    if (!level || (game != PG_PYRAMID && game != PG_TRIPEAKS))
        return true;
    for (int i = 0; i < tries; i++) {
        struct pboard b;
        uint32_t s = *seed + (uint32_t)i;
        patience_deal(&b, game, level, s ? s : 1);
        if (level == 1 ? greedy(b) : patience_rate(&b) == level) {
            *seed = b.seed;
            return true;
        }
    }
    return false;
}

/* ---- the test ---- */

int patience_selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    struct pboard b;
    for (int game = PG_FREECELL; game < PG_COUNT; game++) {
        for (int level = 0; level < 4; level++) {
            for (uint32_t seed = 1; seed <= 40; seed++) {
                patience_deal(&b, game, level, seed);
                int want = game == PG_SPIDER ? 104 : 52, count[52] = { 0 }, cards = 0;
                for (int i = 0; i < b.npiles; i++)
                    for (int k = 0; k < b.p[i].n; k++) {
                        count[b.p[i].c[k] & 0x7f]++;
                        cards++;
                    }
                CHECK(cards == want && b.npiles <= PC_PILES, "game %d: %d cards in %d piles", game, cards, b.npiles);
                if (game != PG_SPIDER)
                    for (int i = 0; i < 52; i++)
                        CHECK(count[i] == 1, "game %d: card %d %d times", game, i, count[i]);
                /* every move offered can be made and loses no card (Spider's finished suit keeps one of its thirteen) */
                for (int turn = 0; turn < 60; turn++) {
                    struct pmove m[PC_MOVES];
                    int n = patience_moves(&b, m, PC_MOVES);
                    if (!n || patience_won(&b))
                        break;
                    int before = 0, after = 0, k = (int)((seed * 31u + (uint32_t)turn * 7u) % (uint32_t)n);
                    for (int i = 0; i < b.npiles; i++)
                        before += b.p[i].n;
                    CHECK(patience_move(&b, m[k]), "game %d: a move offered is refused", game);
                    for (int i = 0; i < b.npiles; i++)
                        after += b.p[i].n;
                    CHECK(after == before || (game == PG_PYRAMID && after >= before - 2) || (game == PG_SPIDER && (before - after) % 12 == 0),
                          "game %d: %d cards became %d", game, before, after);
                    if (bad > 10)
                        return bad;
                }
            }
        }
    }
    for (int game = PG_PYRAMID; game <= PG_TRIPEAKS; game++)
        for (int level = 1; level <= 3; level++) {
            uint32_t seed = 1;
            CHECK(patience_find_seed(&seed, game, level, 20000), "game %d: no deal of level %d", game, level);
            patience_deal(&b, game, level, seed);
            CHECK(patience_rate(&b) == level, "game %d deal %u: not level %d", game, seed, level);
        }
    /* a finished suit of Spider leaves the table */
    patience_deal(&b, PG_SPIDER, 1, 1);
    int stock = first_of(&b, PP_STOCK), done = first_of(&b, PP_DONE), a = done + 1, c = done + 2;
    if (stock < 0 || done < 0)
        return bad + 1;
    b.p[stock].n = 0;
    for (int i = done + 1; i < b.npiles; i++)
        b.p[i].n = 0;
    for (int r = 13; r >= 2; r--)
        put(&b.p[a], (uint8_t)((r - 1) | PC_UP));
    put(&b.p[c], PC_UP);
    CHECK(patience_move(&b, (struct pmove){ c, 0, a }) && b.p[done].n == 1 && !b.p[a].n && patience_won(&b), "a finished suit of Spider");
    return bad;
}
