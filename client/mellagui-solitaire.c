/*
 * mellagui-solitaire - Klondike, FreeCell, Spider, Pyramid and TriPeaks for MellaGUI (the last four: their rules in patience.c, `--game`, the
 * rail's Game button or G).
 *
 *   mellagui-solitaire [--seed N] [--draw 1|3] [--level easy|medium|hard|random] [--size WxH]     a game (the seed names the deal)
 *   mellagui-solitaire --rate FIRST COUNT [--draw 1|3]          which level each of those deals is, and how long the solver took
 *   mellagui-solitaire --selftest                               the rules without a display
 *
 * Seven columns, a stock and a waste, four foundations (one a suit, Ace to King). Click the stock to turn a card (or three), drag a card or a
 * run of cards from the table, the waste or a foundation to where it goes; a double click (or the right button) sends a card to its foundation.
 * Keys: Space draws, U / Ctrl+Z takes a move back, H shows a move, F finishes a game that is won on the table, N a new game, 1 / 3 the number of
 * cards turned, L the difficulty, F1 the keys, Ctrl+Q quits. The window looks like the other programs: a rail of round drops at the left, theme colours, hidpi.
 *
 * Difficulty: Random deals whatever the shuffle gives (some deals cannot be won). For the others seeds are tried until one fits: Easy is won by a
 * player that never thinks ahead (game_greedy), Medium is not, but the solver finds a win quickly, Hard takes the solver a long search.
 *
 * Wins and the best time are kept in $XDG_CONFIG_HOME/mellagui/solitaire.conf.
 *
 * $MELLAGUI_SOLITAIRE_DUMP=FILE writes the state after every paint for the tests (the cards of every pile, where they are on the screen, the
 * move the hint would show); `--setup almost` deals a game that is one move from won (also for the tests).
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cardart.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "patience.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"
#include "cliutil.h"
#include "../src/lang.h"

/* ================================================================ the rules (no display needed) ================================================================ */

enum { SP, HE, DI, CL };                                    /* suits; hearts and diamonds are red */
enum { L_NONE, L_STOCK, L_WASTE, L_FOUND, L_TAB };

struct card {
    uint8_t rank;                                           /* 1 (Ace) .. 13 (King) */
    uint8_t suit;
    uint8_t up;
};

struct game {
    struct card stock[52], waste[52];
    int nstock, nwaste;
    struct card found[4][13];
    int nfound[4];                                          /* the foundation of suit s holds the cards of that suit */
    struct card tab[7][20];
    int ntab[7];
    int draw;                                               /* cards turned from the stock at a time: 1 or 3 */
    int moves;
    uint32_t seed;
};

struct loc {
    int kind;
    int i;                                                  /* the column, or the suit of a foundation */
    int j;                                                  /* the first card of a run in a column; -1 = the empty column */
};

static bool is_red(const struct card *c) { return c->suit == HE || c->suit == DI; }

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static void game_deal(struct game *g, uint32_t seed, int draw)
{
    memset(g, 0, sizeof(*g));
    g->seed = seed;
    g->draw = draw == 3 ? 3 : 1;
    struct card deck[52];
    for (int i = 0; i < 52; i++)
        deck[i] = (struct card){ (uint8_t)(i % 13 + 1), (uint8_t)(i / 13), 0 };
    uint32_t s = seed * 2654435761u + 12345u;
    for (int i = 0; i < 8; i++)
        rng_next(&s);                                       /* (a few turns so that near seeds do not start alike) */
    for (int i = 51; i > 0; i--) {
        int k = (int)(rng_next(&s) % (uint32_t)(i + 1));
        struct card t = deck[i];
        deck[i] = deck[k];
        deck[k] = t;
    }
    int at = 0;
    for (int col = 0; col < 7; col++) {
        for (int j = 0; j <= col; j++) {
            struct card c = deck[at++];
            c.up = j == col;
            g->tab[col][g->ntab[col]++] = c;
        }
    }
    while (at < 52)
        g->stock[g->nstock++] = deck[at++];
}

/* A game one move from won (for the tests): every foundation is at the Queen and the four Kings lie face up on the table. */
static void game_almost(struct game *g, int draw)
{
    memset(g, 0, sizeof(*g));
    g->draw = draw == 3 ? 3 : 1;
    for (int s = 0; s < 4; s++) {
        for (int r = 1; r <= 12; r++)
            g->found[s][g->nfound[s]++] = (struct card){ (uint8_t)r, (uint8_t)s, 1 };
        g->tab[s][0] = (struct card){ 13, (uint8_t)s, 1 };
        g->ntab[s] = 1;
    }
}

static struct card *loc_card(struct game *g, struct loc l)
{
    switch (l.kind) {
    case L_WASTE: return g->nwaste ? &g->waste[g->nwaste - 1] : NULL;
    case L_STOCK: return g->nstock ? &g->stock[g->nstock - 1] : NULL;
    case L_FOUND: return g->nfound[l.i] ? &g->found[l.i][g->nfound[l.i] - 1] : NULL;
    case L_TAB: return l.j >= 0 && l.j < g->ntab[l.i] ? &g->tab[l.i][l.j] : NULL;
    default: return NULL;
    }
}

static int loc_count(const struct game *g, struct loc l)
{
    return l.kind == L_TAB ? g->ntab[l.i] - l.j : 1;
}

static bool can_drop(struct game *g, struct loc from, struct loc to)
{
    struct card *first = loc_card(g, from);
    if (!first || !first->up || from.kind == L_STOCK)
        return false;
    int n = loc_count(g, from);
    if (to.kind == L_FOUND)
        return n == 1 && from.kind != L_FOUND && first->suit == to.i && first->rank == g->nfound[to.i] + 1;
    if (to.kind != L_TAB || (from.kind == L_TAB && from.i == to.i))
        return false;
    if (g->ntab[to.i] == 0)
        return first->rank == 13;
    const struct card *top = &g->tab[to.i][g->ntab[to.i] - 1];
    return top->up && is_red(top) != is_red(first) && top->rank == first->rank + 1;
}

static bool game_move(struct game *g, struct loc from, struct loc to)
{
    if (!can_drop(g, from, to))
        return false;
    int n = loc_count(g, from);
    struct card run[13];
    for (int k = 0; k < n; k++) {
        struct loc l = from;
        if (from.kind == L_TAB)
            l.j = from.j + k;
        run[k] = *loc_card(g, l);
    }
    switch (from.kind) {
    case L_WASTE: g->nwaste--; break;
    case L_FOUND: g->nfound[from.i]--; break;
    case L_TAB:
        g->ntab[from.i] = from.j;
        if (g->ntab[from.i] > 0)
            g->tab[from.i][g->ntab[from.i] - 1].up = 1;     /* the card that was under the run turns over */
        break;
    default: break;
    }
    for (int k = 0; k < n; k++) {
        if (to.kind == L_FOUND)
            g->found[to.i][g->nfound[to.i]++] = run[k];
        else
            g->tab[to.i][g->ntab[to.i]++] = run[k];
    }
    g->moves++;
    return true;
}

static bool game_draw(struct game *g)
{
    if (g->nstock > 0) {
        for (int k = 0; k < g->draw && g->nstock > 0; k++) {
            struct card c = g->stock[--g->nstock];
            c.up = 1;
            g->waste[g->nwaste++] = c;
        }
        g->moves++;
        return true;
    }
    if (g->nwaste > 0) {                                    /* the waste goes back, turned over, in the order it will come out again */
        while (g->nwaste > 0) {
            struct card c = g->waste[--g->nwaste];
            c.up = 0;
            g->stock[g->nstock++] = c;
        }
        g->moves++;
        return true;
    }
    return false;
}

static bool game_won(const struct game *g)
{
    for (int s = 0; s < 4; s++)
        if (g->nfound[s] != 13)
            return false;
    return true;
}

/* Nothing is hidden and nothing is left to draw: the rest is only moving cards up. */
static bool game_finishable(const struct game *g)
{
    if (g->nstock || g->nwaste || game_won(g))
        return false;
    for (int c = 0; c < 7; c++)
        for (int j = 0; j < g->ntab[c]; j++)
            if (!g->tab[c][j].up)
                return false;
    return true;
}

/* Where a card at `from` goes to a foundation (true), or to a column when `any` and no foundation takes it. */
static bool auto_target(struct game *g, struct loc from, bool any, struct loc *to)
{
    struct card *c = loc_card(g, from);
    if (!c || !c->up)
        return false;
    struct loc f = { L_FOUND, c->suit, 0 };
    if (can_drop(g, from, f)) {
        *to = f;
        return true;
    }
    if (!any)
        return false;
    for (int col = 0; col < 7; col++) {
        struct loc t = { L_TAB, col, 0 };
        if (g->ntab[col] > 0 && can_drop(g, from, t)) {     /* (a King is not moved to an empty column by a click: it would only shuffle) */
            *to = t;
            return true;
        }
    }
    return false;
}

/* One card up to a foundation from the waste or the top of a column; true when one moved (the finish). */
static bool game_finish_step(struct game *g)
{
    struct loc to;
    struct loc w = { L_WASTE, 0, 0 };
    if (g->nwaste && auto_target(g, w, false, &to))
        return game_move(g, w, to);
    for (int col = 0; col < 7; col++) {
        struct loc t = { L_TAB, col, g->ntab[col] - 1 };
        if (g->ntab[col] && auto_target(g, t, false, &to))
            return game_move(g, t, to);
    }
    return false;
}

struct hint {
    int kind;                                               /* 0 none, 1 a move, 2 turn the stock */
    struct loc from, to;
};

/* A move worth making: to a foundation first, then one that turns a hidden card over, then from the waste, then the stock. */
static struct hint game_hint(struct game *g)
{
    struct hint h = { 0, { 0, 0, 0 }, { 0, 0, 0 } };
    struct loc to;
    struct loc w = { L_WASTE, 0, 0 };
    if (g->nwaste && auto_target(g, w, false, &to))
        return (struct hint){ 1, w, to };
    for (int col = 0; col < 7; col++) {
        struct loc t = { L_TAB, col, g->ntab[col] - 1 };
        if (g->ntab[col] && auto_target(g, t, false, &to))
            return (struct hint){ 1, t, to };
    }
    for (int col = 0; col < 7; col++) {                     /* a run that uncovers a hidden card, or a King that takes a whole column to an empty one */
        for (int j = 0; j < g->ntab[col]; j++) {
            if (!g->tab[col][j].up)
                continue;
            struct loc from = { L_TAB, col, j };
            for (int d = 0; d < 7; d++) {
                struct loc dst = { L_TAB, d, 0 };
                if (!can_drop(g, from, dst))
                    continue;
                bool uncovers = j > 0 && !g->tab[col][j - 1].up;
                bool king_empty = g->ntab[d] == 0 && j > 0;
                if (uncovers || king_empty)
                    return (struct hint){ 1, from, dst };
            }
            break;                                          /* (only the first face up card of a column is the start of the longest run) */
        }
    }
    if (g->nwaste) {
        for (int d = 0; d < 7; d++) {
            struct loc dst = { L_TAB, d, 0 };
            if (can_drop(g, w, dst))
                return (struct hint){ 1, w, dst };
        }
    }
    for (int col = 0; col < 7; col++) {                     /* any other move on the table that gets somewhere (not a King from the top of an empty column) */
        for (int j = 0; j < g->ntab[col]; j++) {
            if (!g->tab[col][j].up)
                continue;
            struct loc from = { L_TAB, col, j };
            for (int d = 0; d < 7; d++) {
                struct loc dst = { L_TAB, d, 0 };
                if (g->ntab[d] > 0 && can_drop(g, from, dst) && j > 0)
                    return (struct hint){ 1, from, dst };
            }
        }
    }
    if (g->nstock > 0 || g->nwaste > 0)
        h.kind = 2;
    return h;
}

/* ================================================================ how hard a deal is (no display needed) ================================================================ */

enum { LV_RANDOM, LV_EASY, LV_MEDIUM, LV_HARD, LV_COUNT };
static const char *const LEVEL_NAMES[LV_COUNT] = { N_("Random"), N_("Easy"), N_("Medium"), N_("Hard") };

/* The solver's work is counted in positions: up to SOLVE_QUICK is a Medium deal, more (up to SOLVE_MAX) a Hard one; past that it gives up.
 * The limits are a count and not a time, so that a seed has the same level on every computer. */
#define SOLVE_QUICK 400
#define SOLVE_MAX 30000
#define SEEN_BITS 17

/* A player that never thinks ahead: a card up, a hidden card turned over, a card from the waste, else the stock. Every move but the stock's gets
 * somewhere, so it ends: with a win, or when the whole stock has gone by without a move. */
static bool game_greedy(struct game g)
{
    int idle = 0;
    while (idle <= 60) {
        if (game_finish_step(&g)) {
            idle = 0;
            continue;
        }
        bool moved = false;
        for (int col = 0; col < 7 && !moved; col++) {
            int j = 0;
            while (j < g.ntab[col] && !g.tab[col][j].up)
                j++;
            if (j == 0 || j == g.ntab[col])
                continue;
            for (int d = 0; d < 7 && !moved; d++)
                moved = game_move(&g, (struct loc){ L_TAB, col, j }, (struct loc){ L_TAB, d, 0 });
        }
        for (int d = 0; d < 7 && !moved; d++)
            moved = game_move(&g, (struct loc){ L_WASTE, 0, 0 }, (struct loc){ L_TAB, d, 0 });
        if (moved) {
            idle = 0;
            continue;
        }
        if (!game_draw(&g))
            break;
        idle++;
    }
    return game_won(&g);
}

struct solver {
    uint64_t *seen;                                         /* the positions met, by hash (0 = free) */
    int nodes;
};

struct smove {
    uint8_t draws;                                          /* turns of the stock before the move */
    struct loc from, to;
};

static uint64_t mix64(uint64_t h, uint64_t v)
{
    h ^= v + 0x9e3779b97f4a7c15u + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdu;
    return h ^ (h >> 33);
}

/* The order of the columns does not matter; with one card turned at a time neither does the place in the stock. */
static uint64_t game_hash(const struct game *g)
{
    uint64_t cols[7];
    for (int c = 0; c < 7; c++) {
        uint64_t h = 1;
        for (int j = 0; j < g->ntab[c]; j++)
            h = mix64(h, (uint64_t)(g->tab[c][j].suit * 13 + g->tab[c][j].rank) * 2 + g->tab[c][j].up);
        int k = c;
        for (; k > 0 && cols[k - 1] > h; k--)
            cols[k] = cols[k - 1];
        cols[k] = h;
    }
    uint64_t h = 2;
    for (int c = 0; c < 7; c++)
        h = mix64(h, cols[c]);
    for (int i = 0; i < g->nwaste; i++)
        h = mix64(h, (uint64_t)(g->waste[i].suit * 13 + g->waste[i].rank));
    for (int i = g->nstock - 1; i >= 0; i--)
        h = mix64(h, (uint64_t)(g->stock[i].suit * 13 + g->stock[i].rank));
    if (g->draw == 3)
        h = mix64(h, 100u + (uint64_t)g->nwaste);
    for (int s = 0; s < 4; s++)
        h = mix64(h, (uint64_t)g->nfound[s]);
    return h ? h : 1;
}

static bool solver_new_position(struct solver *sv, uint64_t h)
{
    size_t mask = ((size_t)1 << SEEN_BITS) - 1, i = (size_t)h & mask;
    while (sv->seen[i]) {
        if (sv->seen[i] == h)
            return false;
        i = (i + 1) & mask;
    }
    sv->seen[i] = h;
    return true;
}

/* A card that no card on the table can still need under it: it goes up at once. */
static bool safe_up(const struct game *g, const struct card *c)
{
    int a = is_red(c) ? g->nfound[SP] : g->nfound[HE], b = is_red(c) ? g->nfound[CL] : g->nfound[DI];
    return c->rank <= LM_MIN(a, b) + 2;
}

/* The moves worth trying, the most promising first. */
static int solver_moves(struct game *g, struct smove *m, int max)
{
    int n = 0;
#define ADD(d, f, t) do { if (n < max) m[n++] = (struct smove){ (uint8_t)(d), (f), (t) }; } while (0)
    /* every card the stock can bring to the top of the waste, and after how many turns */
    struct game t = *g;
    bool met[53] = { false };
    struct { struct card c; int draws; } talon[64];
    int nt = 0;
    for (int draws = 0; draws < 64; draws++) {
        if (met[t.nwaste])
            break;
        met[t.nwaste] = true;
        if (t.nwaste) {
            talon[nt].c = t.waste[t.nwaste - 1];
            talon[nt++].draws = draws;
        }
        if (!game_draw(&t))
            break;
    }
    for (int col = 0; col < 7; col++) {                     /* up from the table */
        if (!g->ntab[col])
            continue;
        const struct card *c = &g->tab[col][g->ntab[col] - 1];
        if (c->rank == g->nfound[c->suit] + 1)
            ADD(0, ((struct loc){ L_TAB, col, g->ntab[col] - 1 }), ((struct loc){ L_FOUND, c->suit, 0 }));
    }
    for (int i = 0; i < nt; i++)                            /* up from the stock */
        if (talon[i].c.rank == g->nfound[talon[i].c.suit] + 1)
            ADD(talon[i].draws, ((struct loc){ L_WASTE, 0, 0 }), ((struct loc){ L_FOUND, talon[i].c.suit, 0 }));
    for (int col = 0; col < 7; col++) {                     /* runs: turning a card over, emptying a column, freeing a card that goes up */
        for (int j = 0; j < g->ntab[col]; j++) {
            if (!g->tab[col][j].up)
                continue;
            bool under_up = j > 0 && g->tab[col][j - 1].up;
            if (under_up && g->tab[col][j - 1].rank != g->nfound[g->tab[col][j - 1].suit] + 1)
                continue;
            struct loc from = { L_TAB, col, j };
            bool empty_done = false;
            for (int d = 0; d < 7; d++) {
                struct loc to = { L_TAB, d, 0 };
                if (!can_drop(g, from, to))
                    continue;
                if (g->ntab[d] == 0) {
                    if (j == 0 || empty_done)               /* a King that already has a column to itself; the empty columns are all alike */
                        continue;
                    empty_done = true;
                }
                ADD(0, from, to);
            }
        }
    }
    for (int i = 0; i < nt; i++) {                          /* from the stock to the table */
        struct game at = *g;
        for (int k = 0; k < talon[i].draws; k++)
            game_draw(&at);
        bool empty_done = false;
        for (int d = 0; d < 7; d++) {
            struct loc from = { L_WASTE, 0, 0 }, to = { L_TAB, d, 0 };
            if (!can_drop(&at, from, to))
                continue;
            if (g->ntab[d] == 0) {
                if (empty_done)
                    continue;
                empty_done = true;
            }
            ADD(talon[i].draws, from, to);
        }
    }
#undef ADD
    return n;
}

/* 1 = a win was found, 0 = there is none this way, -1 = given up */
static int solve_from(struct solver *sv, struct game *g)
{
    for (bool again = true; again;) {
        again = false;
        for (int col = 0; col < 7; col++) {
            if (!g->ntab[col])
                continue;
            struct card c = g->tab[col][g->ntab[col] - 1];
            if (c.rank == g->nfound[c.suit] + 1 && safe_up(g, &c))
                again |= game_move(g, (struct loc){ L_TAB, col, g->ntab[col] - 1 }, (struct loc){ L_FOUND, c.suit, 0 });
        }
    }
    if (game_won(g))
        return 1;
    if (!solver_new_position(sv, game_hash(g)))
        return 0;
    if (++sv->nodes >= SOLVE_MAX)
        return -1;
    struct smove m[80];
    int n = solver_moves(g, m, 80);
    for (int i = 0; i < n; i++) {
        struct game next = *g;
        for (int k = 0; k < m[i].draws; k++)
            game_draw(&next);
        if (!game_move(&next, m[i].from, m[i].to))
            continue;
        int r = solve_from(sv, &next);
        if (r)
            return r;
    }
    return 0;
}

/* The level of a deal; LV_RANDOM = none of the three (no win was found). */
static int game_level(const struct game *deal, int *nodes)
{
    if (nodes)
        *nodes = 0;
    if (game_greedy(*deal))
        return LV_EASY;
    struct solver sv = { calloc((size_t)1 << SEEN_BITS, sizeof(uint64_t)), 0 };
    if (!sv.seen)
        return LV_RANDOM;
    struct game g = *deal;
    int r = solve_from(&sv, &g);
    free(sv.seen);
    if (nodes)
        *nodes = sv.nodes;
    return r != 1 ? LV_RANDOM : sv.nodes <= SOLVE_QUICK ? LV_MEDIUM : LV_HARD;
}

/* The first seed at or after `seed` whose deal is of the level; false when none of `tries` was. */
static bool find_seed(uint32_t *seed, int draw, int level, int tries)
{
    for (int i = 0; i < tries; i++) {
        struct game g;
        uint32_t s = *seed + (uint32_t)i;
        game_deal(&g, s ? s : 1, draw);
        if (level == LV_EASY ? game_greedy(g) : game_level(&g, NULL) == level) {       /* (Easy needs no solver) */
            *seed = g.seed;
            return true;
        }
    }
    return false;
}

/* ================================================================ the window ================================================================ */

#define STAT_H 24
#define MAX_UNDO 2000
#define MAX_PUNDO 600

enum prompt { P_NONE, P_NEW, P_WON, P_HELP };
enum { B_GAME, B_NEW, B_UNDO, B_HINT, B_DRAW, B_LEVEL, B_FINISH, B_HELP, B_COUNT };

struct stats {
    int played[PG_COUNT], won[PG_COUNT], best[PG_COUNT];    /* by game; best time in seconds, 0 = none yet */
    int game;                                               /* PG_* */
    int draw;
    int level;                                              /* LV_* wanted for new games */
};

struct app {
    struct wlwin win;
    struct game g;
    struct game *undo;
    int nundo, cap;
    double px, py;
    bool has_pointer;
    int hover;                                              /* the rail item under the pointer */
    struct wlrail_anim ran;
    /* a press on a card: it becomes a drag when the pointer moves */
    bool press;
    int press_button;
    struct loc pressed;
    double press_x, press_y;
    bool dragging;
    struct card drag[13];
    int ndrag;
    double dox, doy;                                        /* where in the card the pointer took it */
    uint32_t click_ms;
    struct loc click_loc;
    enum prompt prompt;
    int pc_hover, pc_down;
    bool timing, won;
    int64_t t0, elapsed_ms;
    int shown_s;                                            /* the second the status line showed last */
    struct hint hint;
    int64_t hint_until;
    bool finishing;
    int64_t next_finish;
    char msg[160];
    int64_t msg_ms;
    struct stats st;
    bool counted;                                           /* this game is in `played` */
    int level;                                              /* LV_* this deal was chosen as */
    int game;                                               /* PG_*: the one on the table */
    int next_game_kind;                                     /* PG_* that the question deals */
    int page;                                               /* of the help */
    int menu;                                               /* which menu is open: 0 difficulty, 1 game */
    struct pboard pb;                                       /* the table of every game but Klondike */
    struct pboard *pundo;                                   /* MAX_PUNDO of them */
    int sel;                                                /* the pyramid: the card chosen first (a pile), -1 none */
    int drag_pile, drag_idx;
    /* the cards as pictures (cardart.h), made when first needed at the size of the screen's own pixels */
    uint32_t *face[52], *back, *suit[4];
    int spw, sph, ssz;                                      /* the size they were made at */
    uint32_t settings;                                      /* mellagui_settings_v1: the compositor plays the sounds (`card-sound`) */
    int64_t last_sound_ms;
    bool drag_stock;                                        /* the cards in the hand come off the stock */
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

#define COL_BAR (lm_theme.bar)
#define COL_TEXT (lm_theme.text_soft)
#define COL_DIM (lm_theme.text_dim)
#define COL_ACCENT (lm_theme.accent)

/* the table and the cards are literals on purpose: a green felt and white cards whatever the theme */
#define FELT 0x1d6b43u
#define FELT_DARK 0x155735u
#define FELT_LIGHT 0x2a8a58u

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

/* The compositor plays them (write-only setting card-sound: draw place shuffle win no), so they follow Settings > Sound > Sound feedback and the chosen output.
 * Never more than about ten a second: the finish moves a card every 70 ms and each sound is a player of its own. */
static void sound(struct app *a, const char *name)
{
    int64_t now = now_ms();
    if (!a->settings || !a->win.c || (now - a->last_sound_ms < 90 && strcmp(name, "win") && strcmp(name, "shuffle")))
        return;
    a->last_sound_ms = now;
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "card-sound" }, { .s = name });
    wlc_flush(a->win.c);
}

static const char *const GAME_NAMES[PG_COUNT] = { N_("Klondike"), N_("FreeCell"), N_("Spider"), N_("Pyramid"), N_("TriPeaks") };
static const char *const GAME_KEYS[PG_COUNT] = { "klondike", "freecell", "spider", "pyramid", "tripeaks" };

/* ---- the file with the wins ---- */

static void stats_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/solitaire.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/solitaire.conf", h && *h ? h : ".");
}

static void stats_load(struct stats *s)
{
    memset(s, 0, sizeof(*s));
    s->draw = 1;
    char path[PATH_MAX];
    stats_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        char key[32];
        int v;
        if (sscanf(line, "%31s = %d", key, &v) != 2)
            continue;
        if (!strcmp(key, "draw")) s->draw = v == 3 ? 3 : 1;
        else if (!strcmp(key, "level")) s->level = v >= 0 && v < LV_COUNT ? v : LV_RANDOM;
        else if (!strcmp(key, "game")) s->game = v >= 0 && v < PG_COUNT ? v : PG_KLONDIKE;
        else {
            int g = PG_KLONDIKE;                            /* "played" is Klondike's, "spider.played" another's */
            char *k = key, *dot = strchr(key, '.');
            if (dot) {
                *dot = 0;
                for (g = PG_COUNT - 1; g > 0 && strcmp(key, GAME_KEYS[g]); g--)
                    ;
                if (!g)
                    continue;
                k = dot + 1;
            }
            if (!strcmp(k, "played")) s->played[g] = v;
            else if (!strcmp(k, "won")) s->won[g] = v;
            else if (!strcmp(k, "best")) s->best[g] = v;
        }
    }
    fclose(f);
}

static void stats_save(const struct stats *s)
{
    char path[PATH_MAX], dir[PATH_MAX];
    stats_path(path, sizeof(path));
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        for (char *p = dir + 1; *p; p++) {
            if (*p == '/') {
                *p = 0;
                mkdir(dir, 0700);
                *p = '/';
            }
        }
        mkdir(dir, 0700);
    }
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "played = %d\nwon = %d\nbest = %d\ndraw = %d\nlevel = %d\ngame = %d\n", s->played[0], s->won[0], s->best[0], s->draw, s->level, s->game);
    for (int g = 1; g < PG_COUNT; g++)
        if (s->played[g])
            fprintf(f, "%s.played = %d\n%s.won = %d\n%s.best = %d\n", GAME_KEYS[g], s->played[g], GAME_KEYS[g], s->won[g], GAME_KEYS[g], s->best[g]);
    fclose(f);
}

/* ---- undo ---- */

static void push_undo(struct app *a)
{
    if (a->nundo == a->cap) {
        if (a->cap >= MAX_UNDO) {
            memmove(a->undo, a->undo + 1, (size_t)(a->cap - 1) * sizeof(a->undo[0]));
            a->nundo--;
        } else {
            int nc = a->cap ? a->cap * 2 : 64;
            struct game *n = realloc(a->undo, (size_t)nc * sizeof(a->undo[0]));
            if (!n)
                return;
            a->undo = n;
            a->cap = nc;
        }
    }
    a->undo[a->nundo++] = a->g;
}

static int elapsed_s(const struct app *a)
{
    int64_t ms = a->elapsed_ms + (a->timing ? now_ms() - a->t0 : 0);
    return (int)(ms / 1000);
}

static void clock_start(struct app *a)
{
    if (!a->timing && !a->won) {
        a->timing = true;
        a->t0 = now_ms();
    }
    if (!a->counted) {
        a->counted = true;
        a->st.played[a->game]++;
        stats_save(&a->st);
    }
}

static void check_won(struct app *a)
{
    if (a->won || !(a->game ? patience_won(&a->pb) : game_won(&a->g)))
        return;
    a->won = true;
    a->finishing = false;
    int secs = elapsed_s(a);
    if (a->timing) {
        a->elapsed_ms += now_ms() - a->t0;
        a->timing = false;
    }
    a->st.won[a->game]++;
    if (!a->st.best[a->game] || secs < a->st.best[a->game])
        a->st.best[a->game] = secs ? secs : 1;
    stats_save(&a->st);
    a->prompt = P_WON;
    a->pc_hover = a->pc_down = -1;
    sound(a, "win");
}

static void new_game(struct app *a, uint32_t seed, int draw)
{
    bool first = a->nundo == 0 && a->g.seed == 0 && a->pb.seed == 0;  /* (the deal when the window opens is silent) */
    a->game = a->next_game_kind = a->st.game;
    if (a->game)
        patience_deal(&a->pb, a->game, a->st.level, seed);
    else
        game_deal(&a->g, seed, draw);
    a->sel = -1;
    if (!first && a->settings)
        sound(a, "shuffle");
    a->nundo = 0;
    a->press = a->dragging = a->drag_stock = false;
    a->timing = a->won = a->finishing = a->counted = false;
    a->elapsed_ms = 0;
    a->hint.kind = 0;
    a->hint_until = 0;
    a->prompt = P_NONE;
    a->win.redraw = true;
}

/* A new game of the level wanted: seeds are tried until one fits. */
static void next_game(struct app *a, int draw)
{
    uint32_t seed = cli_fresh_seed();
    int level = a->st.level;
    bool found = level == LV_RANDOM || (a->st.game ? patience_find_seed(&seed, a->st.game, level, 20000) : find_seed(&seed, draw, level, 3000));
    if (!found) {
        say(a, tr("No %s deal was found: this one is random"), tr(LEVEL_NAMES[level]));
        level = LV_RANDOM;
    }
    new_game(a, seed, draw);
    a->level = level;
}

/* ---- what a move does to the game state of the window ---- */

static void after_move(struct app *a)
{
    a->hint.kind = 0;
    a->hint_until = 0;
    check_won(a);
    a->win.redraw = true;
}

static bool do_move(struct app *a, struct loc from, struct loc to)
{
    struct game saved = a->g;
    if (!game_move(&a->g, from, to))
        return false;
    struct game after = a->g;
    a->g = saved;
    push_undo(a);
    a->g = after;
    clock_start(a);
    after_move(a);
    if (!a->won)
        sound(a, "place");
    return true;
}

/* ---- the other games: a move is a copy kept for undo ---- */

static bool p_do(struct app *a, struct pmove m)
{
    if (!patience_can(&a->pb, m))
        return false;
    if (!a->pundo && !(a->pundo = malloc(MAX_PUNDO * sizeof(a->pundo[0]))))
        return false;
    if (a->nundo == MAX_PUNDO)
        memmove(a->pundo, a->pundo + 1, (size_t)--a->nundo * sizeof(a->pundo[0]));
    a->pundo[a->nundo++] = a->pb;
    bool turn = a->pb.p[m.from].kind == PP_STOCK;
    patience_move(&a->pb, m);
    a->sel = -1;
    clock_start(a);
    after_move(a);
    if (!a->won)
        sound(a, turn ? "draw" : "place");
    return true;
}

static int p_stock(const struct pboard *b)
{
    for (int i = 0; i < b->npiles; i++)
        if (b->p[i].kind == PP_STOCK)
            return i;
    return -1;
}

static void p_turn(struct app *a)
{
    int s = p_stock(&a->pb);
    if (s < 0 || !p_do(a, (struct pmove){ s, 0, -1 }))
        say(a, a->game == PG_SPIDER && s >= 0 && a->pb.p[s].n ? tr("Every column needs a card before the next row") : tr("There is nothing to turn"));
}

/* A foundation takes its cards by itself at the end (FreeCell). */
static bool p_finish_step(struct app *a, bool apply)
{
    struct pmove m[PC_MOVES];
    int n = patience_moves(&a->pb, m, PC_MOVES);
    for (int i = 0; i < n; i++)
        if (m[i].to >= 0 && a->pb.p[m[i].to].kind == PP_FOUND) {
            if (apply)
                patience_move(&a->pb, m[i]);
            return true;
        }
    return false;
}

/* Nothing but moving up is left: every column goes down in rank from its top. */
static bool p_finishable(const struct pboard *b)
{
    if (b->game != PG_FREECELL || patience_won(b))
        return false;
    for (int i = 0; i < b->npiles; i++)
        if (b->p[i].kind == PP_COL)
            for (int k = 0; k + 1 < b->p[i].n; k++)
                if (pc_rank(b->p[i].c[k]) < pc_rank(b->p[i].c[k + 1]))
                    return false;
    return true;
}

static void do_draw(struct app *a)
{
    if (a->game) {
        p_turn(a);
        return;
    }
    struct game saved = a->g;
    if (!game_draw(&a->g)) {
        say(a, tr("The stock and the waste are empty"));
        return;
    }
    struct game after = a->g;
    a->g = saved;
    push_undo(a);
    a->g = after;
    clock_start(a);
    after_move(a);
    sound(a, "draw");
}

static void do_undo(struct app *a)
{
    if (a->nundo == 0) {
        say(a, tr("Nothing to take back"));
        return;
    }
    if (a->won) {
        a->won = false;                                     /* a game that was won goes on from the move before */
        a->prompt = P_NONE;
        a->timing = true;
        a->t0 = now_ms();
    }
    if (a->game)
        a->pb = a->pundo[--a->nundo];
    else
        a->g = a->undo[--a->nundo];
    a->sel = -1;
    a->finishing = false;
    sound(a, "draw");
    a->hint.kind = 0;
    a->win.redraw = true;
}

static void do_hint(struct app *a)
{
    if (a->game) {
        struct pmove m[PC_MOVES];
        int n = patience_moves(&a->pb, m, PC_MOVES);
        a->hint.kind = 0;
        if (!n) {
            say(a, tr("No move is left: take some back (U) or start a new game (N)"));
            return;
        }
        a->hint.kind = a->pb.p[m[0].from].kind == PP_STOCK ? 2 : 1;
        a->hint.from = (struct loc){ 0, m[0].from, m[0].idx };
        a->hint.to = (struct loc){ 0, m[0].to, 0 };
        a->hint_until = now_ms() + 3000;
        a->win.redraw = true;
        return;
    }
    a->hint = game_hint(&a->g);
    a->hint_until = now_ms() + 3000;
    if (a->hint.kind == 0)
        say(a, tr("No move is left: take some back (U) or start a new game (N)"));
    else if (a->hint.kind == 2)
        say(a, tr("Nothing to move on the table: turn the stock"));
    a->win.redraw = true;
}

static void start_finish(struct app *a)
{
    if (a->game ? !p_finishable(&a->pb) : !game_finishable(&a->g)) {
        say(a, tr("The finish is for when every card is face up and the stock is empty"));
        return;
    }
    if (a->game) {
        struct pmove m[PC_MOVES];
        if (patience_moves(&a->pb, m, PC_MOVES) && (a->pundo || (a->pundo = malloc(MAX_PUNDO * sizeof(a->pundo[0]))))) {
            if (a->nundo == MAX_PUNDO)
                a->nundo--;
            a->pundo[a->nundo++] = a->pb;
        }
    } else
        push_undo(a);
    clock_start(a);
    a->finishing = true;
    a->next_finish = now_ms();
}

/* ---- the geometry ---- */

struct lay {
    int x[7];
    int cw, ch, top_y, tab_y;
};

static void layout(const struct app *a, struct lay *L)
{
    int ox = WLRAIL_W + 14, aw = a->win.bw - ox - 14, gap = 12;
    int cw = (aw - 6 * gap) / 7;
    int avail_h = a->win.bh - STAT_H - 16;
    int cw_h = (avail_h - 20) * 100 / (140 * 2 + 40);       /* two card heights and the fan have to fit in the height too */
    cw = LM_CLAMP(LM_MIN(cw, LM_MAX(cw_h, 56)), 56, 120);
    cw -= cw % 5;                                           /* 5 : 7, so a picture of the card has no rounding in it */
    L->cw = cw;
    L->ch = cw * 7 / 5;
    int total = 7 * cw + 6 * gap;
    int start = ox + (aw - total) / 2;
    for (int i = 0; i < 7; i++)
        L->x[i] = start + i * (cw + gap);
    L->top_y = 14;
    L->tab_y = L->top_y + L->ch + 20;
}

/* The tops of the cards of a column (a column that is long is squeezed so that it ends above the status line). */
static void col_ys(const struct app *a, const struct lay *L, int col, int *ys)
{
    const struct game *g = &a->g;
    int n = g->ntab[col], du = LM_MAX(24, L->ch / 4), dd = LM_MAX(8, L->ch / 9);
    int avail = a->win.bh - STAT_H - 6 - L->tab_y - L->ch, total = 0;
    for (int j = 0; j + 1 < n; j++)
        total += g->tab[col][j].up ? du : dd;
    double f = total > avail && total > 0 ? (double)avail / total : 1.0;
    if (f < 0.4)
        f = 0.4;
    int y = L->tab_y;
    for (int j = 0; j < n; j++) {
        ys[j] = y;
        y += (int)((g->tab[col][j].up ? du : dd) * f + 0.5);
    }
}

static int waste_x(const struct app *a, const struct lay *L, int k, int shown)   /* the k-th of `shown` fanned cards of the waste */
{
    (void)shown;
    return L->x[1] + k * (a->g.draw == 3 ? L->cw / 4 : 0);
}

static int waste_shown(const struct app *a)
{
    return a->g.draw == 3 ? LM_MIN(a->g.nwaste, 3) : LM_MIN(a->g.nwaste, 1);
}

static bool in_rect(double x, double y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

/* What is under a point. A card of a column counts for the part of it that shows. */
static struct loc hit(const struct app *a, double x, double y)
{
    struct lay L;
    layout(a, &L);
    const struct game *g = &a->g;
    struct loc none = { L_NONE, 0, 0 };
    if (in_rect(x, y, L.x[0], L.top_y, L.cw, L.ch))
        return (struct loc){ L_STOCK, 0, 0 };
    int shown = waste_shown(a);
    if (shown && in_rect(x, y, waste_x(a, &L, shown - 1, shown), L.top_y, L.cw, L.ch))
        return (struct loc){ L_WASTE, 0, 0 };
    for (int s = 0; s < 4; s++)
        if (in_rect(x, y, L.x[3 + s], L.top_y, L.cw, L.ch))
            return (struct loc){ L_FOUND, s, 0 };
    for (int col = 0; col < 7; col++) {
        int ys[20], n = g->ntab[col];
        col_ys(a, &L, col, ys);
        if (n == 0) {
            if (in_rect(x, y, L.x[col], L.tab_y, L.cw, L.ch))
                return (struct loc){ L_TAB, col, -1 };
            continue;
        }
        for (int j = n - 1; j >= 0; j--) {
            int h = j == n - 1 ? L.ch : ys[j + 1] - ys[j];
            if (in_rect(x, y, L.x[col], ys[j], L.cw, h))
                return (struct loc){ L_TAB, col, j };
        }
    }
    return none;
}

/* Where a dragged card is dropped: the column or foundation under its middle. */
static struct loc drop_target(const struct app *a, double x, double y)
{
    struct lay L;
    layout(a, &L);
    double cx = x - a->dox + L.cw / 2.0, cy = y - a->doy + L.ch / 2.0;
    int best = -1;
    double bd = 1e9;
    for (int i = 0; i < 7; i++) {
        double d = fabs(cx - (L.x[i] + L.cw / 2.0));
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    if (bd > L.cw * 0.75 + 6)
        return (struct loc){ L_NONE, 0, 0 };
    if (cy < L.tab_y - 10 && best >= 3)
        return (struct loc){ L_FOUND, best - 3, 0 };
    if (cy >= L.tab_y - 10)
        return (struct loc){ L_TAB, best, 0 };
    return (struct loc){ L_NONE, 0, 0 };
}

/* ---- painting the cards ---- */

/* ---- the cards as pictures ---- */

static void sprites_free(struct app *a)
{
    for (int i = 0; i < 52; i++) {
        free(a->face[i]);
        a->face[i] = NULL;
    }
    free(a->back);
    a->back = NULL;
    for (int i = 0; i < 4; i++) {
        free(a->suit[i]);
        a->suit[i] = NULL;
    }
}

/* The pictures are made at the buffer's own pixels, so they are sharp on a scaled screen; a new size starts them again. */
static void sprites_check(struct app *a, const struct lay *L)
{
    int sc = wlwin_scale(&a->win), pw = L->cw * sc, ph = L->ch * sc, ssz = L->cw / 3 * sc;
    if (pw != a->spw || ph != a->sph || ssz != a->ssz) {
        sprites_free(a);
        a->spw = pw;
        a->sph = ph;
        a->ssz = ssz;
    }
}

static const uint32_t *face_sprite(struct app *a, const struct card *c)
{
    int i = c->suit * 13 + c->rank - 1;
    if (!a->face[i])
        a->face[i] = cardart_face(c->rank, c->suit, a->spw, a->sph);
    return a->face[i];
}

static void draw_card_face(struct app *a, int x, int y, const struct card *c)
{
    const uint32_t *px = face_sprite(a, c);
    if (px)
        wlwin_blit_px_over(&a->win, x, y, px, a->spw, a->sph, a->spw);
}

static void draw_card_back(struct app *a, int x, int y)
{
    if (!a->back)
        a->back = cardart_back(a->spw, a->sph);
    if (a->back)
        wlwin_blit_px_over(&a->win, x, y, a->back, a->spw, a->sph, a->spw);
}

static void draw_slot(struct app *a, int x, int y, int cw, int ch, int suit, bool recycle)
{
    struct wlwin *w = &a->win;
    wlwin_round_fill(w, x, y, cw, ch, 7, FELT_LIGHT);
    wlwin_round_fill(w, x + 2, y + 2, cw - 4, ch - 4, 6, FELT);
    if (suit >= 0) {                                        /* the suit of the foundation, faint */
        if (!a->suit[suit])
            a->suit[suit] = cardart_suit(suit, a->ssz, FELT_LIGHT);
        int sz = a->ssz / wlwin_scale(w);
        if (a->suit[suit])
            wlwin_blit_px_over(w, x + (cw - sz) / 2, y + (ch - sz) / 2, a->suit[suit], a->ssz, a->ssz, a->ssz);
    }
    if (recycle) {                                          /* a ring: the stock is empty, a click turns the waste over */
        int r = cw / 5, cx = x + cw / 2, cy = y + ch / 2;
        for (int dy = -r; dy <= r; dy++) {
            int half = (int)sqrt((double)(r * r - dy * dy)), inner = (int)sqrt((double)LM_MAX((r - 3) * (r - 3) - dy * dy, 0));
            if (abs(dy) >= r - 3)
                wlwin_fill(w, cx - half, cy + dy, 2 * half + 1, 1, FELT_LIGHT);
            else {
                wlwin_fill(w, cx - half, cy + dy, half - inner, 1, FELT_LIGHT);
                wlwin_fill(w, cx + inner, cy + dy, half - inner, 1, FELT_LIGHT);
            }
        }
    }
}

static void hint_box(struct wlwin *w, int x, int y, int cw, int h, uint32_t rgb)
{
    wlwin_fill(w, x - 3, y - 3, cw + 6, 3, rgb);
    wlwin_fill(w, x - 3, y + h, cw + 6, 3, rgb);
    wlwin_fill(w, x - 3, y, 3, h, rgb);
    wlwin_fill(w, x + cw, y, 3, h, rgb);
}

static bool hidden_by_drag(const struct app *a, int kind, int i, int j)
{
    if (!a->dragging)
        return false;
    const struct loc *p = &a->pressed;
    if (p->kind != kind)
        return false;
    if (kind == L_TAB)
        return p->i == i && j >= p->j;
    if (kind == L_FOUND)
        return p->i == i && j == a->g.nfound[i] - 1;
    return kind == L_WASTE && j == a->g.nwaste - 1;
}

/* ---- the other games' table ---- */

struct play { int ox, step, cw, ch, top; };

static void p_layout(const struct app *a, struct play *L)
{
    int ox = WLRAIL_W + 14, aw = a->win.bw - ox - 14, avail = a->win.bh - STAT_H - 16;
    int cols = a->game == PG_FREECELL ? 8 : a->game == PG_PYRAMID ? 7 : 10;
    int gap = cols == 10 ? 8 : 12;
    int cw = (aw - (cols - 1) * gap) / cols;
    /* the height in card heights: two rows and fans for the columns, the whole figure for the pyramid and the peaks */
    int need100 = a->game == PG_PYRAMID ? 380 : a->game == PG_TRIPEAKS ? 370 : 330;
    cw = LM_CLAMP(LM_MIN(cw, avail * 100 / need100 * 5 / 7), 40, 120);
    cw -= cw % 5;
    L->cw = cw;
    L->ch = cw * 7 / 5;
    L->step = cw + gap;
    L->ox = ox + (aw - (cols * cw + (cols - 1) * gap)) / 2;
    L->top = 14;
}

/* Where card k of a pile is drawn (k may be n: the place itself). */
static void p_card_at(const struct app *a, const struct play *L, int pile, int k, int *x, int *y)
{
    const struct ppile *p = &a->pb.p[pile];
    *x = L->ox + (int)(p->x * (float)L->step + 0.5f);
    *y = L->top + (p->y >= 1 && p->kind == PP_COL ? L->ch + 20 : (int)(p->y * (float)L->ch + 0.5f));
    if (p->kind == PP_DONE)
        return;
    if (p->kind == PP_COL) {
        int du = LM_MAX(18, L->ch / 4), dd = LM_MAX(6, L->ch / 10), total = 0;
        for (int j = 0; j + 1 < p->n; j++)
            total += p->c[j] & PC_UP ? du : dd;
        int room = a->win.bh - STAT_H - 6 - *y - L->ch;
        double f = total > room && total > 0 ? (double)LM_MAX(room, 0) / total : 1.0;
        if (f < 0.3)
            f = 0.3;
        for (int j = 0; j < k && j < p->n; j++)
            *y += (int)((p->c[j] & PC_UP ? du : dd) * f + 0.5);
    }
}

/* The pile and card under a point; false when there is none. idx -1: an empty place. */
static bool p_hit(const struct app *a, double px, double py, int *pile, int *idx)
{
    struct play L;
    p_layout(a, &L);
    for (int i = a->pb.npiles - 1; i >= 0; i--) {                       /* the last pile lies on the others */
        const struct ppile *p = &a->pb.p[i];
        if (p->kind == PP_SLOT && !p->n)
            continue;
        for (int k = LM_MAX(p->n - 1, 0); k >= 0; k--) {
            int x, y;
            p_card_at(a, &L, i, k, &x, &y);
            if (in_rect(px, py, x, y, L.cw, L.ch)) {
                *pile = i;
                *idx = p->n ? k : -1;
                return true;
            }
            if (p->kind != PP_COL)
                break;
        }
    }
    return false;
}

static void p_card(struct app *a, int x, int y, uint8_t c)
{
    if (!(c & PC_UP)) {
        draw_card_back(a, x, y);
        return;
    }
    struct card card = { (uint8_t)pc_rank(c), (uint8_t)pc_suit(c), 1 };
    draw_card_face(a, x, y, &card);
}

static void p_frame(struct wlwin *w, int x, int y, int cw, int ch, uint32_t col)
{
    for (int k = 0; k < 3; k++) {
        wlwin_fill(w, x - 3 + k, y - 3 + k, cw + 6 - 2 * k, 1, col);
        wlwin_fill(w, x - 3 + k, y + ch + 2 - k, cw + 6 - 2 * k, 1, col);
        wlwin_fill(w, x - 3 + k, y - 3 + k, 1, ch + 6 - 2 * k, col);
        wlwin_fill(w, x + cw + 2 - k, y - 3 + k, 1, ch + 6 - 2 * k, col);
    }
}

static void p_paint(struct app *a)
{
    struct wlwin *w = &a->win;
    struct play L;
    p_layout(a, &L);
    struct lay sizes = { .cw = L.cw, .ch = L.ch };
    sprites_check(a, &sizes);
    wlwin_fill(w, WLRAIL_W, 0, w->bw - WLRAIL_W, w->bh - STAT_H, FELT);
    for (int i = 0; i < a->pb.npiles; i++) {
        const struct ppile *p = &a->pb.p[i];
        int x, y, n = p->n;
        p_card_at(a, &L, i, 0, &x, &y);
        if (a->dragging && i == a->drag_pile)
            n = a->drag_idx;
        if (p->kind != PP_SLOT && !n) {
            draw_slot(a, x, y, L.cw, L.ch, p->kind == PP_FOUND ? (int)p->x - 4 : -1, p->kind == PP_STOCK && a->game == PG_PYRAMID && a->pb.passes < 2);
            continue;
        }
        if (p->kind == PP_STOCK || p->kind == PP_DONE) {               /* a pile: some thickness */
            int deep = p->kind == PP_STOCK ? LM_MIN((n - 1) / (a->game == PG_SPIDER ? 10 : 8), 4) : n - 1;
            for (int k = 0; k <= deep; k++) {
                if (p->kind == PP_STOCK)
                    draw_card_back(a, x + k * 2, y + k * 2);
                else
                    p_card(a, x - (deep - k) * (L.cw / 5), y, (uint8_t)(p->c[k] | PC_UP));
            }
            continue;
        }
        for (int k = p->kind == PP_COL ? 0 : LM_MAX(n - 1, 0); k < n; k++) {
            int cx, cy;
            p_card_at(a, &L, i, k, &cx, &cy);
            p_card(a, cx, cy, p->c[k]);
        }
    }
    if (a->sel >= 0 && a->pb.p[a->sel].n) {
        int x, y;
        p_card_at(a, &L, a->sel, a->pb.p[a->sel].n - 1, &x, &y);
        p_frame(w, x, y, L.cw, L.ch, 0xfff3bfu);
    }
    if (a->hint.kind && now_ms() < a->hint_until) {
        for (int e = 0; e < 2; e++) {
            int pile = e ? a->hint.to.i : a->hint.from.i;
            if (pile < 0 || (e && a->hint.kind == 2))
                continue;
            int x, y, k = e ? LM_MAX(a->pb.p[pile].n - 1, 0) : LM_MAX(a->hint.from.j, 0);
            if (a->pb.p[pile].kind != PP_COL)
                k = 0;
            p_card_at(a, &L, pile, k, &x, &y);
            p_frame(w, x, y, L.cw, L.ch, 0xffd43bu);
        }
    }
    if (a->dragging)
        for (int k = a->drag_idx; k < a->pb.p[a->drag_pile].n; k++)
            p_card(a, (int)(a->px - a->dox), (int)(a->py - a->doy) + (k - a->drag_idx) * LM_MAX(18, L.ch / 4), a->pb.p[a->drag_pile].c[k]);
}

/* A click on a card that was not dragged. */
static void p_click(struct app *a, int pile, int idx, bool right, uint32_t t)
{
    const struct ppile *p = &a->pb.p[pile];
    struct pmove m;
    if (p->kind == PP_STOCK) {
        p_turn(a);
        return;
    }
    if (idx < 0 || !patience_movable(&a->pb, pile, idx)) {
        a->sel = -1;
        return;
    }
    if (a->game == PG_PYRAMID) {                                        /* a King goes alone; else one card, then its partner */
        if (p_do(a, (struct pmove){ pile, idx, -1 }))
            return;
        if (a->sel >= 0 && a->sel != pile && p_do(a, (struct pmove){ pile, idx, a->sel }))
            return;
        a->sel = a->sel == pile ? -1 : pile;
        return;
    }
    if (a->game == PG_TRIPEAKS) {
        if (patience_auto(&a->pb, pile, idx, &m))
            p_do(a, m);
        else
            sound(a, "no");
        return;
    }
    bool dbl = t - a->click_ms < (uint32_t)lm_metrics.double_click_ms && a->click_loc.i == pile && a->click_loc.j == idx;
    a->click_ms = dbl ? 0 : t;
    a->click_loc = (struct loc){ 0, pile, idx };
    if (!dbl && !right)
        return;
    if (patience_auto(&a->pb, pile, idx, &m))
        p_do(a, m);
    else
        say(a, tr("That card has nowhere to go")), sound(a, "no");
}

static void p_button(struct app *a, uint32_t button, uint32_t state, uint32_t t)
{
    if (state == 1) {
        int pile, idx;
        if ((button != 272 && button != 273) || !p_hit(a, a->px, a->py, &pile, &idx))
            return;
        struct play L;
        p_layout(a, &L);
        a->press = true;
        a->press_button = (int)button;
        a->drag_pile = pile;
        a->drag_idx = idx;
        a->press_x = a->px;
        a->press_y = a->py;
        int x, y;
        p_card_at(a, &L, pile, LM_MAX(idx, 0), &x, &y);
        a->dox = a->px - x;
        a->doy = a->py - y;
        return;
    }
    if (a->dragging && button == 272) {
        a->dragging = a->press = false;
        struct play L;
        p_layout(a, &L);
        double cx = a->px - a->dox + L.cw / 2.0, cy = a->py - a->doy + L.ch / 2.0, best = 1e9;
        int to = -1;
        for (int i = 0; i < a->pb.npiles; i++) {                        /* the nearest place the cards may go */
            struct pmove m = { a->drag_pile, a->drag_idx, i };
            if (!patience_can(&a->pb, m) || a->pb.p[i].kind == PP_STOCK)
                continue;
            int x, y;
            p_card_at(a, &L, i, LM_MAX(a->pb.p[i].n - 1, 0), &x, &y);
            double dx = fabs(cx - (x + L.cw / 2.0)), dy = fabs(cy - (y + L.ch / 2.0));
            if (dx < L.cw * 0.8 && dy < L.ch * 0.9 && dx + dy < best) {
                best = dx + dy;
                to = i;
            }
        }
        if (to >= 0)
            p_do(a, (struct pmove){ a->drag_pile, a->drag_idx, to });
    } else if (a->press && button == (uint32_t)a->press_button) {
        a->press = false;
        p_click(a, a->drag_pile, a->drag_idx, button == 273, t);
    }
}

static void paint_table(struct app *a)
{
    struct wlwin *w = &a->win;
    struct lay L;
    layout(a, &L);
    sprites_check(a, &L);
    const struct game *g = &a->g;
    wlwin_fill(w, WLRAIL_W, 0, w->bw - WLRAIL_W, w->bh, FELT);
    wlwin_fill(w, WLRAIL_W, 0, 3, w->bh, FELT_DARK);
    /* stock: a pile with some thickness; the cards in the hand are not in it, the one under them shows */
    int in_pile = g->nstock - (a->dragging && a->drag_stock ? a->ndrag : 0);
    if (in_pile > 0) {
        int layers = LM_MIN(3, (in_pile + 7) / 8);
        for (int k = layers - 1; k >= 0; k--)
            draw_card_back(a, L.x[0] + k * 2, L.top_y + k * 2);
    } else {
        draw_slot(a, L.x[0], L.top_y, L.cw, L.ch, -1, g->nwaste > 0);
    }
    /* waste */
    int shown = waste_shown(a);
    if (!shown || (a->dragging && a->pressed.kind == L_WASTE && shown == 1 && g->nwaste == 1))
        draw_slot(a, L.x[1], L.top_y, L.cw, L.ch, -1, false);
    if (a->dragging && a->pressed.kind == L_WASTE && g->draw == 1 && g->nwaste >= 2)        /* the card under the one in the hand */
        draw_card_face(a, L.x[1], L.top_y, &g->waste[g->nwaste - 2]);
    for (int k = 0; k < shown; k++) {
        int idx = g->nwaste - shown + k;
        if (hidden_by_drag(a, L_WASTE, 0, idx))
            continue;
        draw_card_face(a, waste_x(a, &L, k, shown), L.top_y, &g->waste[idx]);
    }
    /* foundations */
    for (int s = 0; s < 4; s++) {
        int n = g->nfound[s];
        draw_slot(a, L.x[3 + s], L.top_y, L.cw, L.ch, s, false);
        if (n && !hidden_by_drag(a, L_FOUND, s, n - 1))
            draw_card_face(a, L.x[3 + s], L.top_y, &g->found[s][n - 1]);
        else if (n > 1)
            draw_card_face(a, L.x[3 + s], L.top_y, &g->found[s][n - 2]);
    }
    /* the table */
    for (int col = 0; col < 7; col++) {
        int ys[20], n = g->ntab[col];
        col_ys(a, &L, col, ys);
        if (n == 0)
            draw_slot(a, L.x[col], L.tab_y, L.cw, L.ch, -1, false);
        for (int j = 0; j < n; j++) {
            if (hidden_by_drag(a, L_TAB, col, j))
                break;
            if (g->tab[col][j].up)
                draw_card_face(a, L.x[col], ys[j], &g->tab[col][j]);
            else
                draw_card_back(a, L.x[col], ys[j]);
        }
    }
    /* the hint: a frame round what to move and where to */
    if (a->hint.kind && now_ms() < a->hint_until) {
        uint32_t hc = 0xffd43bu;
        if (a->hint.kind == 2) {
            hint_box(w, L.x[0], L.top_y, L.cw, L.ch, hc);
        } else {
            struct loc f = a->hint.from, t = a->hint.to;
            if (f.kind == L_WASTE && shown)
                hint_box(w, waste_x(a, &L, shown - 1, shown), L.top_y, L.cw, L.ch, hc);
            else if (f.kind == L_TAB) {
                int ys[20];
                col_ys(a, &L, f.i, ys);
                hint_box(w, L.x[f.i], ys[f.j], L.cw, ys[g->ntab[f.i] - 1] + L.ch - ys[f.j], hc);
            }
            if (t.kind == L_FOUND)
                hint_box(w, L.x[3 + t.i], L.top_y, L.cw, L.ch, hc);
            else if (t.kind == L_TAB) {
                int ys[20], n = g->ntab[t.i];
                col_ys(a, &L, t.i, ys);
                hint_box(w, L.x[t.i], n ? ys[n - 1] : L.tab_y, L.cw, L.ch, hc);
            }
        }
    }
    /* the cards in the hand */
    if (a->dragging) {
        int n = a->ndrag;
        for (int k = 0; k < n; k++) {
            int x = (int)(a->px - a->dox) + (a->drag_stock ? k * 6 : 0), y = (int)(a->py - a->doy) + (a->drag_stock ? 0 : k * LM_MAX(24, L.ch / 4));
            if (a->drag[k].up)
                draw_card_face(a, x, y, &a->drag[k]);
            else
                draw_card_back(a, x, y);
        }
    }
}

static void fmt_time(int s, char *out, size_t n)
{
    snprintf(out, n, "%d:%02d", s / 60, s % 60);
}

static void paint_status(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, COL_BAR);
    char t[16], line[200];
    a->shown_s = elapsed_s(a);
    fmt_time(a->shown_s, t, sizeof(t));
    if (a->game) {
        int st = p_stock(&a->pb), left = st >= 0 ? a->pb.p[st].n : -1;
        char stock[24] = "";
        if (left >= 0)
            snprintf(stock, sizeof(stock), tr("Stock %d   "), left);
        snprintf(line, sizeof(line), tr("%s   Moves %d   Time %s   %sGame %u   %s"), tr(GAME_NAMES[a->game]), a->pb.moves, t, stock, a->pb.seed, tr(LEVEL_NAMES[a->level]));
    } else
        snprintf(line, sizeof(line), tr("Moves %d   Time %s   Stock %d   Game %u   Turn %d   %s"), a->g.moves, t, a->g.nstock, a->g.seed, a->g.draw, tr(LEVEL_NAMES[a->level]));
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, COL_TEXT, w->bw - WLRAIL_W - 24);
    char right[100];
    char best[16] = "-";
    if (a->st.best[a->game])
        fmt_time(a->st.best[a->game], best, sizeof(best));
    snprintf(right, sizeof(right), tr("Won %d of %d   Best %s"), a->st.won[a->game], a->st.played[a->game], best);
    int rw = lm_font_text_width(right);
    if (a->msg[0] && now_ms() - a->msg_ms < 6000)
        wlwin_text(w, WLRAIL_W + 12, y - 22, a->msg, 1, 0xfff3bfu, w->bw - WLRAIL_W - 24);
    else if (w->bw - WLRAIL_W - 24 > rw + lm_font_text_width(line) + 20)
        wlwin_text(w, w->bw - rw - 12, y + (STAT_H - LM_FONT_H) / 2, right, 1, COL_DIM, rw);
}

/* ---- the rail ---- */

static void ic_new(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlrail_ic_new(w, cx, cy, c, bg);
}

static void ic_finish(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 2; k++) {                                       /* two chevrons: on, on */
        int x = cx - 7 + k * 6;
        wlrail_line(w, x, cy - 6, x + 5, cy, 2, c);
        wlrail_line(w, x + 5, cy, x, cy + 6, 2, c);
    }
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Choose the game  G"), N_("New game  N"), N_("Take a move back  U"), N_("Show a move  H"), N_("Cards turned  1 / 3"), N_("Difficulty  L"), N_("Finish the game  F"), N_("Keys  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { NULL, ic_new, wlrail_ic_undo, wlrail_ic_hint, NULL, NULL, ic_finish, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_slate, lm_theme.btn_blue, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_green_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_slate_lit, lm_theme.btn_blue_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->x = 0;
    L->y0 = 0;
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO && a->nundo == 0) || (i == B_FINISH && !(a->game ? p_finishable(&a->pb) : game_finishable(&a->g)));
        L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i], .text = i == B_GAME ? (const char *[]){ "K", "F", "S", "P", "T" }[a->game] : i == B_DRAW ? (a->g.draw == 3 ? "3" : "1") : i == B_LEVEL ? (const char *[]){ "R", "E", "M", "H" }[a->st.level] : i == B_HELP ? "?" : NULL,
                                         .base = base[i], .lite = lite[i], .show = !(i == B_DRAW && a->game) && !(i == B_FINISH && a->game > PG_FREECELL), .idle = idle, .lit = i == B_FINISH && a->finishing,
                                         .gap = i == B_NEW || i == B_UNDO || i == B_DRAW, .bottom = i == B_HELP };
    }
}

static void press_button(struct app *a, int i);

/* ---- the cards of the questions ---- */

/* The help: a page for everything the games share, then one a game (in the order of PG_*). F1 opens the page of the game on the table. */
#define HELP_LINES 12
#define HELP_PAGES (PG_COUNT + 1)
static const char *const HELP[HELP_PAGES][HELP_LINES] = {
    { N_("The rail: choose the game, new game, take back, show a move,"),
      N_("cards turned (Klondike), difficulty, finish, help."),
      "",
      N_("G  choose the game        L  difficulty"),
      N_("N  new game               U or Ctrl+Z  take a move back"),
      N_("H  show a move            F  finish (Klondike, FreeCell)"),
      N_("F1  help                  Ctrl+Q  quit"),
      "",
      N_("The game number names a deal. Wins and the best time are"),
      N_("kept for every game separately. A change of game or of"),
      N_("difficulty in the middle of a game asks first.") },
    { N_("Goal: every card on the four foundations, Ace to King by suit."),
      "",
      N_("On the table a card goes on one of the other colour that is"),
      N_("one higher. A run moves as one. Only a King takes an empty"),
      "column.",
      N_("Click the stock to turn a card (1 and 3: how many at once)."),
      N_("The stock goes through as often as you like."),
      N_("Drag cards; double or right click sends one to its foundation."),
      "",
      N_("Easy: won without thinking ahead. Medium: needs some care."),
      N_("Hard: needs a long look ahead. Random: may not be winnable.") },
    { N_("Goal: every card on the foundations, Ace to King by suit."),
      N_("All cards lie face up: it is a game of thinking, not of luck."),
      "",
      N_("On the table a card goes on one of the other colour that is"),
      N_("one higher; any card takes an empty column."),
      N_("A free cell (top left) holds one card. A run moves when the"),
      N_("empty cells and columns are enough to move it card by card."),
      N_("Double or right click sends a card away, F finishes."),
      "",
      N_("Easy has 5 free cells, Medium and Random 4, Hard 3."),
      N_("A deal is not checked for whether it can be won.") },
    { N_("Goal: clear the table of two packs."),
      "",
      N_("A card goes on any card one higher, or to an empty column."),
      N_("Only a run of one suit moves together. A run from King down"),
      N_("to Ace of one suit leaves the table by itself."),
      N_("Click the stock (or Space) for a card on every column; no"),
      N_("column may be empty then."),
      "",
      N_("Tip: empty a column early, and keep suits together."),
      N_("Easy has 1 suit, Medium 2, Hard and Random 4."),
      N_("A deal is not checked for whether it can be won.") },
    { N_("Goal: clear the pyramid."),
      "",
      N_("Take away two cards that make 13: Ace 1, Jack 11, Queen 12."),
      N_("A King is 13 and goes alone."),
      N_("Only a card with nothing lying on it, or the top of the"),
      N_("waste, can be taken. Click one and then the other, or drag."),
      N_("Click the stock (or Space) to turn a card. When the stock is"),
      N_("empty, click its place: it goes through three times."),
      "",
      N_("Easy, Medium and Hard deals can be won; Random may not.") },
    { N_("Goal: clear the three peaks."),
      "",
      N_("Click a free card that is one higher or lower than the top"),
      N_("of the waste, suits do not matter. A King and an Ace are"),
      N_("neighbours. A card turns over when nothing lies on it."),
      N_("Click the stock (or Space) for a new card; it goes through"),
      N_("only once."),
      "",
      N_("Tip: the longer a chain of cards, the better. Look which"),
      N_("card opens the most before you take it."),
      N_("Easy, Medium and Hard deals can be won; Random may not.") },
};

static void open_help(struct app *a)
{
    a->prompt = P_HELP;
    a->page = a->game + 1;
    a->pc_hover = a->pc_down = -1;
}

static void turn_page(struct app *a, int by)
{
    a->page = (a->page + by + HELP_PAGES) % HELP_PAGES;
    a->win.redraw = true;
}

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    int ch = a->prompt == P_HELP ? 340 : 130;
    *nb = a->prompt == P_HELP ? 3 : 2;
    c->w = LM_MIN(a->prompt == P_HELP ? 540 : 440, a->win.bw - 16);
    c->h = LM_MIN(ch, a->win.bh - 16);
    wlcard_center(&a->win, c);
}


static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    char help[64];
    snprintf(help, sizeof(help), "%s   %d / %d", a->page ? tr(GAME_NAMES[a->page - 1]) : tr("Help"), a->page + 1, HELP_PAGES);
    const char *title = a->prompt == P_NEW ? tr("New game") : a->prompt == P_WON ? tr("You won!") : help;
    wlcard_frame(w, &c, c.w, c.h, title, COL_ACCENT, lm_theme.background, lm_theme.text_bright);
    char line[160] = "", line2[120] = "";
    const char *labels[3] = { N_("Cancel"), "OK", N_("Close") };
    uint32_t cols[3] = { lm_theme.btn_grey, lm_theme.btn_blue, lm_theme.btn_blue };
    if (a->prompt == P_NEW) {
        snprintf(line, sizeof(line), tr("Give this game up and deal a new one?"));
        labels[1] = tr("New game");
        cols[1] = lm_theme.btn_green;
    } else if (a->prompt == P_WON) {
        char t[16];
        fmt_time(elapsed_s(a), t, sizeof(t));
        snprintf(line, sizeof(line), tr("%d moves in %s."), a->game ? a->pb.moves : a->g.moves, t);
        snprintf(line2, sizeof(line2), tr("Won %d of %d games."), a->st.won[a->game], a->st.played[a->game]);
        labels[0] = tr("Close");
        labels[1] = tr("New game");
        cols[1] = lm_theme.btn_green;
    } else {
        labels[0] = tr("Previous");
        labels[1] = tr("Next");
        cols[1] = lm_theme.btn_grey;
        for (int k = 0; k < HELP_LINES && HELP[a->page][k]; k++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + k * (LM_FONT_H + 4), tr(HELP[a->page][k]), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    if (line[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    if (line2[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line2, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    if (a->prompt == P_HELP) {
        if (which == 2)
            a->prompt = P_NONE;
        else
            turn_page(a, which ? 1 : -1);
        return;
    }
    if (which == 0) {
        a->prompt = P_NONE;
        a->st.game = a->next_game_kind = a->game;               /* (another game was asked for and refused) */
        stats_save(&a->st);
        return;
    }
    a->st.game = a->next_game_kind;
    stats_save(&a->st);
    next_game(a, a->st.draw);
}

/* ---- paint and the dump ---- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];                                         /* written beside and renamed: a test never reads half a file */
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    const struct game *g = &a->g;
    fprintf(f, "state moves=%d time=%d won=%d draw=%d level=%d want=%d seed=%u stock=%d waste=%d prompt=%d undo=%d finishing=%d played=%d wins=%d\n", g->moves, elapsed_s(a), a->won, g->draw,
            a->level, a->st.level, g->seed, g->nstock, g->nwaste, (int)a->prompt, a->nundo, a->finishing, a->st.played[a->game], a->st.won[a->game]);
    if (a->game) {                                                      /* the other games: their piles, and where the cards are */
        struct play P;
        p_layout(a, &P);
        fprintf(f, "game kind=%d seed=%u moves=%d piles=%d sel=%d cw=%d ch=%d\n", a->game, a->pb.seed, a->pb.moves, a->pb.npiles, a->sel, P.cw, P.ch);
        for (int i = 0; i < a->pb.npiles; i++) {
            const struct ppile *p = &a->pb.p[i];
            fprintf(f, "pile %d kind=%d n=%d cards", i, p->kind, p->n);
            for (int k = 0; k < p->n; k++) {
                int x, y;
                p_card_at(a, &P, i, k, &x, &y);
                if (p->c[k] & PC_UP)
                    fprintf(f, " %c%c@%d,%d", "A23456789TJQK"[pc_rank(p->c[k]) - 1], "SHDC"[pc_suit(p->c[k])], x, y);
                else
                    fprintf(f, " ??@%d,%d", x, y);
            }
            int x, y;
            p_card_at(a, &P, i, 0, &x, &y);
            fprintf(f, " at %d %d\n", x, y);
        }
    }
    struct lay L;
    layout(a, &L);
    fprintf(f, "lay cw=%d ch=%d\n", L.cw, L.ch);
    fprintf(f, "slot stock %d %d %d %d\n", L.x[0], L.top_y, L.cw, L.ch);
    int shown = waste_shown(a);
    fprintf(f, "slot waste %d %d %d %d\n", shown ? waste_x(a, &L, shown - 1, shown) : L.x[1], L.top_y, L.cw, L.ch);
    for (int s = 0; s < 4; s++) {
        fprintf(f, "found %d n=%d x=%d y=%d w=%d h=%d\n", s, g->nfound[s], L.x[3 + s], L.top_y, L.cw, L.ch);
    }
    fprintf(f, "waste");
    for (int k = 0; k < g->nwaste; k++)
        fprintf(f, " %c%c", "A23456789TJQK"[g->waste[k].rank - 1], "SHDC"[g->waste[k].suit]);
    fprintf(f, "\n");
    for (int col = 0; col < 7; col++) {
        int ys[20];
        col_ys(a, &L, col, ys);
        fprintf(f, "tab %d x=%d y=%d w=%d h=%d n=%d cards", col, L.x[col], g->ntab[col] ? ys[g->ntab[col] - 1] : L.tab_y, L.cw, L.ch, g->ntab[col]);
        for (int j = 0; j < g->ntab[col]; j++) {
            const struct card *c = &g->tab[col][j];
            if (c->up)
                fprintf(f, " %c%c@%d", "A23456789TJQK"[c->rank - 1], "SHDC"[c->suit], ys[j]);
            else
                fprintf(f, " ??@%d", ys[j]);
        }
        fprintf(f, "\n");
    }
    if (a->dragging) {                                                  /* the cards in the hand: where they came from, and what shows where they were */
        const char *from = a->drag_stock ? "stock" : a->pressed.kind == L_WASTE ? "waste" : a->pressed.kind == L_FOUND ? "found" : "tab";
        char under[8] = "none";
        const struct loc p = a->pressed;
        if (a->drag_stock)
            snprintf(under, sizeof(under), "%s", g->nstock - a->ndrag > 0 ? "back" : "empty");
        else if (p.kind == L_WASTE && g->draw == 1 && g->nwaste >= 2)
            snprintf(under, sizeof(under), "%c%c", "A23456789TJQK"[g->waste[g->nwaste - 2].rank - 1], "SHDC"[g->waste[g->nwaste - 2].suit]);
        else if (p.kind == L_FOUND && g->nfound[p.i] >= 2)
            snprintf(under, sizeof(under), "%c%c", "A23456789TJQK"[g->found[p.i][g->nfound[p.i] - 2].rank - 1], "SHDC"[p.i]);
        else if (p.kind == L_TAB && p.j > 0)
            snprintf(under, sizeof(under), "%s", g->tab[p.i][p.j - 1].up ? "face" : "back");
        fprintf(f, "hand from=%s n=%d under=%s\n", from, a->ndrag, under);
    }
    struct hint h = game_hint((struct game *)g);
    if (h.kind == 1)
        fprintf(f, "hint move from=%d,%d,%d to=%d,%d,%d\n", h.from.kind, h.from.i, h.from.j, h.to.kind, h.to.i, h.to.j);
    else
        fprintf(f, "hint %s\n", h.kind == 2 ? "draw" : "none");
    if (a->prompt == P_HELP)
        fprintf(f, "help page=%d\n", a->page);
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        for (int k = 0; k < nb; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, nb, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
    }
    struct wlrail R;
    rails(a, &R);
    int ys[WLRAIL_MAX];
    wlrail_layout(&R, ys);
    static const char *const names[B_COUNT] = { N_("Game"), N_("New"), N_("Undo"), N_("Hint"), N_("Draw"), N_("Level"), N_("Finish"), N_("Help") };
    for (int i = 0; i < R.n; i++)
        if (ys[i] >= 0)
            fprintf(f, "btn %s x=%d y=%d w=%d h=%d\n", names[i], R.x + (WLRAIL_W - WLRAIL_D) / 2, ys[i], WLRAIL_D, WLRAIL_D);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    if (a->game)
        p_paint(a);
    else
        paint_table(a);
    paint_status(a);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), COL_BAR, COL_BAR, COL_ACCENT, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- what the buttons and the pointer do ---- */

static int moves_made(const struct app *a) { return a->game ? a->pb.moves : a->g.moves; }
static void set_game(struct app *a, int game);

static void set_level(struct app *a, int level)
{
    a->st.level = level;
    stats_save(&a->st);
    if (moves_made(a) == 0 || a->won)
        next_game(a, a->st.draw);
    else {
        a->next_game_kind = a->game;
        a->prompt = P_NEW;
        a->pc_hover = a->pc_down = -1;
        say(a, tr("%s starts with the next new game"), tr(LEVEL_NAMES[level]));
    }
    a->win.redraw = true;
}

static const int LEVEL_ORDER[LV_COUNT] = { LV_EASY, LV_MEDIUM, LV_HARD, LV_RANDOM };

static void level_menu(struct app *a)
{
    char t[128];
    int n = 0;
    for (int i = 0; i < LV_COUNT; i++)
        n += snprintf(t + n, sizeof(t) - (size_t)n, "%s%s\n", tr(LEVEL_NAMES[LEVEL_ORDER[i]]), LEVEL_ORDER[i] == a->st.level ? "  *" : "");
    a->menu = 0;
    if (!wlwin_menu(&a->win, t))                            /* a compositor without menus: the next level */
        set_level(a, (a->st.level + 1) % LV_COUNT);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    wlrail_release(&a->ran);                                /* (the menu took the button's release) */
    if (a->menu == 1 && index >= 0 && index < PG_COUNT)
        set_game(a, index);
    else if (a->menu == 0 && index >= 0 && index < LV_COUNT)
        set_level(a, LEVEL_ORDER[index]);
    w->redraw = true;
}

static void set_game(struct app *a, int game)
{
    if (game == a->game)
        return;
    a->next_game_kind = game;
    if (moves_made(a) == 0 || a->won) {
        a->st.game = game;
        stats_save(&a->st);
        next_game(a, a->st.draw);
    } else {
        a->prompt = P_NEW;
        a->pc_hover = a->pc_down = -1;
    }
}

static void game_menu(struct app *a)
{
    char t[128];
    int n = 0;
    for (int i = 0; i < PG_COUNT; i++)
        n += snprintf(t + n, sizeof(t) - (size_t)n, "%s%s\n", tr(GAME_NAMES[i]), i == a->game ? "  *" : "");
    a->menu = 1;
    if (!wlwin_menu(&a->win, t))
        set_game(a, (a->game + 1) % PG_COUNT);
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_GAME: game_menu(a); break;
    case B_NEW:
        a->next_game_kind = a->game;
        if (moves_made(a) > 0 && !a->won) {
            a->prompt = P_NEW;
            a->pc_hover = a->pc_down = -1;
        } else
            next_game(a, a->st.draw);
        break;
    case B_UNDO: do_undo(a); break;
    case B_HINT: do_hint(a); break;
    case B_DRAW: {
        int d = a->g.draw == 3 ? 1 : 3;
        a->st.draw = d;
        stats_save(&a->st);
        if (a->g.moves == 0 || a->won)
            next_game(a, d);
        else {
            a->prompt = P_NEW;
            a->pc_hover = a->pc_down = -1;
            say(a, tr("Turn %d starts with the next new game"), d);
        }
        break;
    }
    case B_LEVEL: level_menu(a); break;
    case B_FINISH: start_finish(a); break;
    case B_HELP: open_help(a); break;
    default: break;
    }
    a->win.redraw = true;
}

static void send_up(struct app *a, struct loc from)
{
    struct loc to;
    if (auto_target(&a->g, from, true, &to))
        do_move(a, from, to);
    else
        say(a, tr("That card has nowhere to go")), sound(a, "no");
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))              /* the card is held by its title */
            return;
        int h = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
        if (h != a->pc_hover)                                           /* a picture only when the lit button changes */
            a->win.redraw = true;
        a->pc_hover = h;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->pc_down = k;
        else if (wlcard_drag_press(&a->win, &c, a->px, a->py))          /* the title: take hold of the card */
            ;
        else if (!wlcard_has(&c, (int)a->px, (int)a->py) && a->prompt != P_WON)
            a->prompt = P_NONE;
    } else {
        wlcard_drag_release(&a->win);
        if (a->pc_down >= 0 && a->pc_down == k)
            card_accept(a, k);
        a->pc_down = -1;
    }
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_LEAVE:
        a->has_pointer = false;
        a->hover = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        a->has_pointer = true;
        break;
    default: break;
    }
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int old_hover = a->hover;
        a->hover = wlrail_at(&L, a->px, a->py);
        if (a->game && a->press && !a->dragging && a->press_button == 272 && (fabs(a->px - a->press_x) > 5 || fabs(a->py - a->press_y) > 5) &&
            patience_movable(&a->pb, a->drag_pile, a->drag_idx) && a->game != PG_TRIPEAKS) {
            a->dragging = true;
            a->hint.kind = 0;
            a->sel = -1;
        }
        if (!a->game && a->press && !a->dragging && (fabs(a->px - a->press_x) > 5 || fabs(a->py - a->press_y) > 5) && a->press_button == 272) {
            struct loc p = a->pressed;
            struct card *first = loc_card(&a->g, p);
            if (p.kind == L_STOCK && a->g.nstock > 0) {                 /* the top of the stock comes off (three with Turn 3), the card under it shows */
                a->ndrag = LM_MIN(a->g.draw, a->g.nstock);
                for (int k = 0; k < a->ndrag; k++)
                    a->drag[k] = a->g.stock[a->g.nstock - 1 - k];
                a->dragging = a->drag_stock = true;
                a->hint.kind = 0;
            } else if (first && first->up && p.kind != L_STOCK) {              /* the cards leave their pile and follow the pointer */
                struct lay Ly;
                layout(a, &Ly);
                a->ndrag = loc_count(&a->g, p);
                for (int k = 0; k < a->ndrag; k++) {
                    struct loc l = p;
                    if (p.kind == L_TAB)
                        l.j = p.j + k;
                    a->drag[k] = *loc_card(&a->g, l);
                }
                a->dragging = true;
                a->hint.kind = 0;
            }
        }
        if (a->dragging || a->hover != old_hover)                       /* nothing on the table follows the pointer unless cards are held */
            w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u, state = args[3].u, t = args[1].u;
    if (state != 1) {
        wlrail_release(&a->ran);
        if (a->game) {
            p_button(a, button, state, t);
        } else if (a->dragging && a->drag_stock && button == 272) {            /* the stock's cards are let go over the waste (anywhere on the top row between): drawn */
            struct lay Ly;
            layout(a, &Ly);
            double cx = a->px - a->dox + Ly.cw / 2.0, cy = a->py - a->doy + Ly.ch / 2.0;
            a->dragging = a->drag_stock = a->press = false;
            if (cy < Ly.tab_y && cx > Ly.x[0] + Ly.cw * 0.75 && cx < Ly.x[3])
                do_draw(a);
        } else if (a->dragging && button == 272) {
            struct loc to = drop_target(a, a->px, a->py);
            struct loc from = a->pressed;
            a->dragging = false;
            a->press = false;
            if (to.kind != L_NONE && !do_move(a, from, to))
                say(a, tr("That card does not go there")), sound(a, "no");
        } else if (a->press && button == (uint32_t)a->press_button) {
            struct loc p = a->pressed;
            a->press = false;
            if (p.kind == L_STOCK) {
                do_draw(a);
            } else if (button == 273) {
                send_up(a, p);
            } else if (p.kind != L_NONE) {
                bool dbl = t - a->click_ms < (uint32_t)lm_metrics.double_click_ms && a->click_loc.kind == p.kind && a->click_loc.i == p.i && a->click_loc.j == p.j;
                a->click_ms = t;
                a->click_loc = p;
                if (dbl) {
                    send_up(a, p);
                    a->click_ms = 0;
                }
            }
        }
        w->redraw = true;
        return;
    }
    int bi = wlrail_at(&L, a->px, a->py);
    if (button == 272 && bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        if (!L.it[bi].idle)
            press_button(a, bi);
        return;
    }
    if (a->finishing)
        return;
    if (a->game) {
        p_button(a, button, state, t);
        w->redraw = true;
        return;
    }
    struct loc h = hit(a, a->px, a->py);
    if ((button == 272 || button == 273) && h.kind != L_NONE) {
        struct lay Ly;
        layout(a, &Ly);
        a->press = true;
        a->press_button = (int)button;
        a->pressed = h;
        a->press_x = a->px;
        a->press_y = a->py;
        int cx = Ly.x[0], cy = Ly.top_y;                                /* where in the card it was taken */
        if (h.kind == L_WASTE) {
            int shown = waste_shown(a);
            cx = waste_x(a, &Ly, shown - 1, shown);
        } else if (h.kind == L_FOUND) {
            cx = Ly.x[3 + h.i];
        } else if (h.kind == L_TAB) {
            int ys[20];
            col_ys(a, &Ly, h.i, ys);
            cx = Ly.x[h.i];
            cy = h.j >= 0 ? ys[h.j] : Ly.tab_y;
        }
        a->dox = a->px - cx;
        a->doy = a->py - cy;
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        if (a->prompt == P_HELP && (ks == LM_KS_Left || ks == LM_KS_Right))
            turn_page(a, ks == LM_KS_Right ? 1 : -1);
        else if (a->prompt == P_HELP && (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_F1))
            a->prompt = P_NONE;
        else if (ks == LM_KS_Escape || (c == 'n' && a->prompt == P_NEW))
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || (c == 'y' && a->prompt == P_NEW) || (a->prompt == P_WON && c == 'n'))
            card_accept(a, 1);
        return;
    }
    if (ctrl) {
        if (c == 'z')
            do_undo(a);
        else if (c == 'q')
            w->running = false;
        else if (c == 'n')
            press_button(a, B_NEW);
        return;
    }
    if (a->finishing)
        return;
    if (ks == LM_KS_F1)
        open_help(a);
    else if (c == ' ')
        do_draw(a);
    else if (c == 'u')
        do_undo(a);
    else if (c == 'h')
        do_hint(a);
    else if (c == 'f')
        start_finish(a);
    else if (c == 'l')
        level_menu(a);
    else if (c == 'g')
        game_menu(a);
    else if (c == 'n')
        press_button(a, B_NEW);
    else if ((c == '1' || c == '3') && !a->game) {
        int d = c == '3' ? 3 : 1;
        if (d != a->g.draw)
            press_button(a, B_DRAW);
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    (void)version;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

static bool close_event(struct wlwin *w)
{
    (void)w;
    return true;
}

/* ---- the rules' test ---- */

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    for (uint32_t seed = 1; seed <= 200; seed++) {                      /* every deal is the 52 cards once, and has the shape of a game */
        struct game g;
        game_deal(&g, seed, 1);
        int seen[52] = { 0 };
        int total = g.nstock;
        for (int i = 0; i < g.nstock; i++)
            seen[(g.stock[i].suit * 13) + g.stock[i].rank - 1]++;
        for (int c = 0; c < 7; c++) {
            CHECK(g.ntab[c] == c + 1, "column %d has %d cards", c, g.ntab[c]);
            total += g.ntab[c];
            for (int j = 0; j < g.ntab[c]; j++) {
                seen[(g.tab[c][j].suit * 13) + g.tab[c][j].rank - 1]++;
                CHECK(g.tab[c][j].up == (j == c), "face of card %d of column %d", j, c);
            }
        }
        CHECK(total == 52 && g.nstock == 24, "deal %u: %d cards, stock %d", seed, total, g.nstock);
        for (int i = 0; i < 52; i++)
            CHECK(seen[i] == 1, "deal %u: card %d seen %d times", seed, i, seen[i]);
    }
    struct game a, b;
    game_deal(&a, 7, 1);
    game_deal(&b, 7, 1);
    CHECK(!memcmp(&a, &b, sizeof(a)), "the same seed is not the same deal");
    game_deal(&b, 8, 1);
    CHECK(memcmp(&a, &b, sizeof(a)) != 0, "two seeds gave the same deal");
    /* drawing one and three cards, and the waste going back */
    game_deal(&a, 3, 3);
    CHECK(game_draw(&a) && a.nwaste == 3 && a.nstock == 21 && a.waste[2].up, "draw three");
    for (int i = 0; i < 7; i++)
        game_draw(&a);
    CHECK(a.nstock == 0 && a.nwaste == 24, "all drawn: %d / %d", a.nstock, a.nwaste);
    struct card first_waste = a.waste[0];
    CHECK(game_draw(&a) && a.nstock == 24 && a.nwaste == 0 && !a.stock[0].up, "the waste goes back");
    CHECK(a.stock[23].rank == first_waste.rank && a.stock[23].suit == first_waste.suit, "the waste goes back in the same order");
    /* what may go where */
    struct game g;
    memset(&g, 0, sizeof(g));
    g.tab[0][0] = (struct card){ 7, HE, 1 };
    g.ntab[0] = 1;
    g.tab[1][0] = (struct card){ 6, SP, 1 };
    g.ntab[1] = 1;
    g.tab[2][0] = (struct card){ 6, DI, 1 };
    g.ntab[2] = 1;
    g.tab[3][0] = (struct card){ 13, CL, 1 };
    g.ntab[3] = 1;
    struct loc c0 = { L_TAB, 0, 0 }, c1 = { L_TAB, 1, 0 }, c2 = { L_TAB, 2, 0 }, c4 = { L_TAB, 4, 0 };
    CHECK(can_drop(&g, c1, c0), "a black 6 on a red 7");
    CHECK(!can_drop(&g, c2, c0), "a red 6 on a red 7");
    CHECK(!can_drop(&g, c0, c1), "a 7 on a 6");
    struct loc k = { L_TAB, 3, 0 };
    CHECK(can_drop(&g, k, c4), "a King on an empty column");
    CHECK(!can_drop(&g, c1, c4), "a 6 on an empty column");
    /* a run moves whole, and the card under it turns over */
    memset(&g, 0, sizeof(g));
    g.tab[0][0] = (struct card){ 9, CL, 0 };
    g.tab[0][1] = (struct card){ 8, CL, 1 };
    g.tab[0][2] = (struct card){ 7, HE, 1 };
    g.ntab[0] = 3;
    g.tab[1][0] = (struct card){ 9, DI, 1 };
    g.ntab[1] = 1;
    struct loc run = { L_TAB, 0, 1 }, onto = { L_TAB, 1, 0 };
    CHECK(game_move(&g, run, onto) && g.ntab[1] == 3 && g.ntab[0] == 1 && g.tab[0][0].up && g.tab[1][2].rank == 7 && g.moves == 1, "moving a run");
    /* foundations: the suit, in order, one card at a time, and not from a run */
    memset(&g, 0, sizeof(g));
    g.tab[0][0] = (struct card){ 1, HE, 1 };
    g.tab[0][1] = (struct card){ 2, HE, 1 };
    g.ntab[0] = 2;
    struct loc ace = { L_TAB, 0, 0 }, two = { L_TAB, 0, 1 }, fh = { L_FOUND, HE, 0 }, fs = { L_FOUND, SP, 0 };
    CHECK(!can_drop(&g, ace, fh), "an Ace under a card goes up with it");
    CHECK(!can_drop(&g, two, fh), "a 2 before the Ace");
    g.tab[0][1].rank = 5;
    g.ntab[0] = 1;
    CHECK(!can_drop(&g, ace, fs) && game_move(&g, ace, fh) && g.nfound[HE] == 1, "an Ace to its own foundation");
    /* the hint finds the move up, the undo of the window is a copy of the game */
    game_almost(&g, 1);
    struct hint h = game_hint(&g);
    CHECK(h.kind == 1 && h.to.kind == L_FOUND, "the hint of the almost won game");
    CHECK(!game_won(&g) && game_finishable(&g), "the almost won game is not won, and can be finished");
    int steps = 0;
    while (game_finish_step(&g))
        steps++;
    CHECK(steps == 4 && game_won(&g), "the finish took %d steps", steps);
    /* a hint is always a move that is possible */
    for (uint32_t seed = 1; seed <= 300; seed++) {
        game_deal(&g, seed, seed % 2 ? 3 : 1);
        for (int turn = 0; turn < 120; turn++) {
            struct hint hh = game_hint(&g);
            if (hh.kind == 0)
                break;
            if (hh.kind == 2) {
                CHECK(game_draw(&g), "a hint to draw with nothing to draw");
            } else {
                CHECK(game_move(&g, hh.from, hh.to), "deal %u: the hint is no legal move", seed);
            }
            int cards = g.nstock + g.nwaste + g.nfound[0] + g.nfound[1] + g.nfound[2] + g.nfound[3];
            for (int c = 0; c < 7; c++)
                cards += g.ntab[c];
            CHECK(cards == 52, "deal %u: %d cards after %d moves", seed, cards, turn);
            if (bad > 10)
                return 1;
        }
    }
    /* the levels: each is found, is what it says, and a number keeps its level */
    for (int draw = 1; draw <= 3; draw += 2) {
        for (int level = LV_EASY; level <= LV_HARD; level++) {
            uint32_t seed = 1;
            CHECK(find_seed(&seed, draw, level, 3000), "no %s deal (turn %d)", LEVEL_NAMES[level], draw);
            game_deal(&g, seed, draw);
            int nodes;
            CHECK(game_level(&g, &nodes) == level, "deal %u is not %s the second time", seed, LEVEL_NAMES[level]);
            CHECK(game_greedy(g) == (level == LV_EASY), "deal %u: the simple player and %s", seed, LEVEL_NAMES[level]);
        }
    }
    bad += patience_selftest();
    printf("mellagui-solitaire selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* --sheet FILE.ppm [W]: all 52 cards (a row a suit, Ace to King) and the back on the felt, W pixels wide each (the tests count the marks on them) */
static int write_sheet(const char *path, int w)
{
    int h = w * 7 / 5, gap = 8, cols = 13, rows = 5, W = cols * (w + gap) + gap, H = rows * (h + gap) + gap;
    uint8_t *img = malloc((size_t)W * (size_t)H * 3);
    if (!img)
        return 1;
    for (int i = 0; i < W * H; i++) {
        img[3 * i] = (FELT >> 16) & 255;
        img[3 * i + 1] = (FELT >> 8) & 255;
        img[3 * i + 2] = FELT & 255;
    }
    for (int k = 0; k < 53; k++) {
        uint32_t *c = k < 52 ? cardart_face(k % 13 + 1, k / 13, w, h) : cardart_back(w, h);
        if (!c)
            return 1;
        int ox = gap + (k % 13) * (w + gap), oy = gap + (k / 13) * (h + gap);
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                uint32_t p = c[(size_t)y * (size_t)w + (size_t)x], a = p >> 24;
                uint8_t *d = img + 3 * ((size_t)(oy + y) * (size_t)W + (size_t)(ox + x));
                d[0] = (uint8_t)((((p >> 16) & 255) * a + d[0] * (255 - a)) / 255);
                d[1] = (uint8_t)((((p >> 8) & 255) * a + d[1] * (255 - a)) / 255);
                d[2] = (uint8_t)(((p & 255) * a + d[2] * (255 - a)) / 255);
            }
        }
        free(c);
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(img);
        return 1;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(img, 3, (size_t)W * (size_t)H, f);
    fclose(f);
    free(img);
    return 0;
}

static int rate(uint32_t first, int count, int draw)
{
    int n[LV_COUNT] = { 0 };
    double worst = 0, all = 0;
    for (int i = 0; i < count; i++) {
        struct game g;
        game_deal(&g, first + (uint32_t)i, draw);
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int nodes, level = game_level(&g, &nodes);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        double ms = (double)(t1.tv_sec - t0.tv_sec) * 1e3 + (double)(t1.tv_nsec - t0.tv_nsec) / 1e6;
        all += ms;
        worst = ms > worst ? ms : worst;
        n[level]++;
        printf("deal %u %s nodes=%d ms=%.1f\n", g.seed, level == LV_RANDOM ? "unsolved" : LEVEL_NAMES[level], nodes, ms);
    }
    printf("turn %d: easy %d medium %d hard %d unsolved %d, mean %.1f ms, worst %.1f ms\n", draw == 3 ? 3 : 1, n[LV_EASY], n[LV_MEDIUM], n[LV_HARD], n[LV_RANDOM],
           count > 0 ? all / count : 0, worst);
    return 0;
}

/* ---- main ---- */

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    uint32_t seed = 0;
    int draw = 0, level = -1, game = -1, win_w = 960, win_h = 700;
    bool almost = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && i + 1 < argc)
            return write_sheet(argv[i + 1], i + 2 < argc ? LM_CLAMP(atoi(argv[i + 2]), 40, 400) : 106);
        if (!strcmp(argv[i], "--rate") && i + 2 < argc) {
            uint32_t first = (uint32_t)strtoul(argv[i + 1], NULL, 10);
            int count = atoi(argv[i + 2]);
            int d = i + 4 < argc && !strcmp(argv[i + 3], "--draw") ? atoi(argv[i + 4]) : 1;
            return rate(first, count, d);
        } else if (!strcmp(argv[i], "--game") && i + 1 < argc) {
            const char *v = argv[++i];
            for (game = PG_COUNT - 1; game >= 0 && strcasecmp(v, GAME_KEYS[game]); game--)
                ;
            if (game < 0) {
                fprintf(stderr, "mellagui-solitaire: --game wants klondike, freecell, spider, pyramid or tripeaks\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--level") && i + 1 < argc) {
            const char *v = argv[++i];
            for (level = LV_COUNT - 1; level >= 0 && strcasecmp(v, LEVEL_NAMES[level]); level--)
                ;
            if (level < 0) {
                fprintf(stderr, "mellagui-solitaire: --level wants easy, medium, hard or random\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--draw") && i + 1 < argc) {
            draw = atoi(argv[++i]);
            if (draw != 1 && draw != 3) {
                fprintf(stderr, "mellagui-solitaire: --draw wants 1 or 3\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 300 || win_h < 300) {
                fprintf(stderr, "mellagui-solitaire: --size wants a size like 960x700\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--setup") && i + 1 < argc) {
            if (strcmp(argv[++i], "almost")) {
                fprintf(stderr, "mellagui-solitaire: --setup knows only 'almost'\n");
                return 2;
            }
            almost = true;
        } else {
            fprintf(stderr, "usage: mellagui-solitaire [--game klondike|freecell|spider|pyramid|tripeaks] [--seed N] [--draw 1|3] [--level easy|medium|hard|random] [--size WxH] | --rate FIRST COUNT | --selftest | --sheet FILE.ppm [W]\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_SOLITAIRE_DUMP");
    static struct app a;
    stats_load(&a.st);
    if (!draw)
        draw = a.st.draw;
    a.st.draw = draw;
    if (level >= 0)
        a.st.level = level;
    if (game >= 0)
        a.st.game = game;
    if (almost)
        a.st.game = PG_KLONDIKE;
    a.hover = -1;
    a.sel = -1;
    a.pc_hover = a.pc_down = -1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event, .close = close_event };
    if (wlwin_connect(&a.win, "mellagui-solitaire", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Solitaire"), "mellagui.solitaire", win_w, win_h, 640, 520) < 0)
        return 1;
    if (almost) {
        game_almost(&a.g, draw);
    } else if (seed) {
        new_game(&a, seed, draw);                           /* a game named by its number is dealt as it is */
    } else {
        next_game(&a, draw);
    }
    while (a.win.running) {
        int timeout = -1;
        struct wlrail L;
        rails(&a, &L);
        timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, timeout);
        int64_t now = now_ms();
        if (a.timing) {                                                 /* the clock in the status line: wake when the shown second is over */
            int64_t ms = a.elapsed_ms + (now - a.t0);
            int next = (int)(1000 - ms % 1000) + 5;
            if (timeout < 0 || timeout > next)
                timeout = next;
        }
        if (a.finishing)
            timeout = LM_MAX(1, (int)(a.next_finish - now));
        if (a.hint.kind && now < a.hint_until && (timeout < 0 || timeout > 400))
            timeout = 400;                                              /* the frame of a hint goes away by itself */
        if (a.msg[0]) {                                                 /* the message goes away 6 s after it came */
            int left = (int)LM_MAX(1, a.msg_ms + 6000 - now);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        if (!wlwin_step(&a.win, timeout))
            break;
        now = now_ms();
        if (a.finishing && now >= a.next_finish) {
            if (a.game ? p_finish_step(&a, true) : game_finish_step(&a.g)) {
                a.next_finish = now + 70;
                check_won(&a);
            } else {
                a.finishing = false;
            }
            a.win.redraw = true;
        }
        /* a picture only when something shown has changed: a redraw on every turn made the window repaint as fast as the compositor
         * released its buffers (each picture's release woke the loop, which asked for the next picture) - a whole core for a clock */
        if (a.timing && elapsed_s(&a) != a.shown_s)
            a.win.redraw = true;
        if (a.hint.kind && now >= a.hint_until)
            a.win.redraw = true;
        if (a.msg[0] && now - a.msg_ms >= 6000) {
            a.msg[0] = 0;
            a.win.redraw = true;
        }
        if (a.hint.kind && now >= a.hint_until)
            a.hint.kind = 0;
    }
    free(a.undo);
    free(a.pundo);
    wlwin_destroy(&a.win);
    return 0;
}
