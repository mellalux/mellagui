/*
 * mellagui-mahjong - mahjong solitaire for MellaGUI: take a pile of tiles away in pairs.
 *
 *   mellagui-mahjong [--seed N] [--layout NAME] [--size WxH]
 *                                                    a game (the same seed and layout is the same game; random makes its shape from the seed)
 *   mellagui-mahjong --selftest                      the rules without a display
 *   mellagui-mahjong --sheet FILE.ppm [W]            the 42 pictures of the tiles
 *
 * A tile is FREE when nothing lies on it and its left or its right side is open. Under the table are four BOXES: a click takes a free tile into one.
 * When a box holds the same picture already (any flower takes any flower, any season any season) both go. Four different pictures in the boxes send
 * them back to the table, which is mixed. Every deal can be finished. Keys: U / Ctrl+Z takes a click back, H shows a pair, S mixes the tiles that are
 * left (so that they can be finished again), D dims the tiles that are not free, L chooses the layout, N a new game, F1 the help, Ctrl+Q quits. Wins,
 * the layout and the best time of each layout are kept in $XDG_CONFIG_HOME/mellagui/mahjong.conf, a game that is not finished in mahjong.save beside
 * it: the next window goes on with it (unless --seed, --layout or --setup ask for something else).
 *
 * $MELLAGUI_MAHJONG_DUMP=FILE writes the state after every paint for the tests; `--setup almost` is a game one pair from won and `--setup stuck`
 * one with no pair free, `--setup boxes` one with four different pictures to put in the boxes (also for the tests).
 */
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "tileart.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"
#include "cliutil.h"
#include "../src/lang.h"

/* ================================================================ the rules (no display needed) ================================================================ */

#define NT 144                                              /* tiles in a full set: the most a layout has */
#define NB 4                                                /* boxes a tile can wait in; a spot is a place (0 .. NT - 1) or NT + the box */

/* A place: x and y in HALF tiles (a tile covers 2 x 2), z the layer. */
struct place {
    int8_t x, y, z;
};

enum { L_QUICK, L_BRIDGE, L_PYRAMID, L_TURTLE,
       L_CROSS, L_DIAMOND, L_FORTRESS, L_TOWERS, L_BUTTERFLY, L_FRAME, L_STAIRS, L_GATE, L_HOURGLASS, L_CASTLE,
       L_RANDOM, NL };                                      /* (at most 16: the compositor's menu) */

/* A layout: its places (always a multiple of four, so the tiles are whole sets of four pictures) and how far they reach. */
struct shape {
    const char *key, *name;
    struct place p[NT];
    int n;
    int w, h, layers;                                       /* in half tiles, and the number of layers */
    int order[NT];                                          /* the draw order of the places: bottom layer first, then from the top left */
};

static struct shape g_shape[NL] = {
    [L_QUICK] = { .key = "quick", .name = N_("Quick") },
    [L_BRIDGE] = { .key = "bridge", .name = N_("Bridge") },
    [L_PYRAMID] = { .key = "pyramid", .name = N_("Pyramid") },
    [L_TURTLE] = { .key = "turtle", .name = N_("Turtle") },
    [L_CROSS] = { .key = "cross", .name = N_("Cross") },
    [L_DIAMOND] = { .key = "diamond", .name = N_("Diamond") },
    [L_FORTRESS] = { .key = "fortress", .name = N_("Fortress") },
    [L_TOWERS] = { .key = "towers", .name = N_("Towers") },
    [L_BUTTERFLY] = { .key = "butterfly", .name = N_("Butterfly") },
    [L_FRAME] = { .key = "frame", .name = N_("Frame") },
    [L_STAIRS] = { .key = "stairs", .name = N_("Stairs") },
    [L_GATE] = { .key = "gate", .name = N_("Gate") },
    [L_HOURGLASS] = { .key = "hourglass", .name = N_("Hourglass") },
    [L_CASTLE] = { .key = "castle", .name = N_("Castle") },
    [L_RANDOM] = { .key = "random", .name = N_("Random") },     /* made from the game's seed (random_shape) */
};

static void put(struct shape *s, int x, int y, int z)
{
    s->p[s->n++] = (struct place){ (int8_t)x, (int8_t)y, (int8_t)z };
    s->w = LM_MAX(s->w, x + 2);
    s->h = LM_MAX(s->h, y + 2);
    s->layers = LM_MAX(s->layers, z + 1);
}

/* a block of cols x rows tiles side by side, its first one at (x, y) in half tiles */
static void block(struct shape *s, int x, int y, int cols, int rows, int z)
{
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++)
            put(s, x + 2 * c, y + 2 * r, z);
}

/*
 * The other layouts are drawn as the top left QUARTER, the other three are its mirrors (so the tiles are always whole sets of four): a figure is the
 * number of tiles on top of each other there, '.' none. The last character of the last row is the middle of the table.
 */
#define QW 7
#define QH 4

static const char *const QUARTERS[L_RANDOM - L_CROSS][QH] = {
    [L_CROSS - L_CROSS] = { "....11", "....12", "111123", "111234" },
    [L_DIAMOND - L_CROSS] = { "....1", "..112", "11223", "12234" },
    [L_FORTRESS - L_CROSS] = { "32222", "21111", "21.23", "21.34" },
    [L_TOWERS - L_CROSS] = { "44..11", "44..11", "111111", "....11" },
    [L_BUTTERFLY - L_CROSS] = { "11.....", "122...1", "1233..2", "12332.2" },
    [L_FRAME - L_CROSS] = { "222222", "2.....", "2.1111", "2.1.33" },
    [L_STAIRS - L_CROSS] = { "1234", "1234", "1234" },
    [L_GATE - L_CROSS] = { "333333", "22....", "22....", "22.111" },
    [L_HOURGLASS - L_CROSS] = { "222222", ".11112", "...123", "....34" },
    [L_CASTLE - L_CROSS] = { "4.3.2.1", "1111111", "1111111", "1.1.1.1" },
};

static const struct shape *g_sorting;

static int cmp_order(const void *a, const void *b)
{
    const struct place *p = &g_sorting->p[*(const int *)a], *q = &g_sorting->p[*(const int *)b];
    if (p->z != q->z)
        return p->z - q->z;
    if (p->x + p->y != q->x + q->y)                         /* a tile's thickness is covered by its neighbour to the right and below */
        return (p->x + p->y) - (q->x + q->y);
    return p->x - q->x;
}

static void sort_shape(struct shape *s)
{
    for (int i = 0; i < s->n; i++)
        s->order[i] = i;
    g_sorting = s;
    qsort(s->order, (size_t)s->n, sizeof(s->order[0]), cmp_order);
}

/* The quarter's heights and its three mirrors as places, pushed against the left and the top edge. */
static void mirrored(struct shape *s, uint8_t h[QH][QW], int qw, int qh)
{
    s->n = s->w = s->h = s->layers = 0;
    int left = qw, top = qh;
    for (int y = 0; y < qh; y++)
        for (int x = 0; x < qw; x++)
            if (h[y][x]) {
                left = LM_MIN(left, x);
                top = LM_MIN(top, y);
            }
    for (int z = 0; z < 8; z++)
        for (int y = 0; y < 2 * qh; y++)
            for (int x = 0; x < 2 * qw; x++)
                if (h[y < qh ? y : 2 * qh - 1 - y][x < qw ? x : 2 * qw - 1 - x] > z)
                    put(s, 2 * (x - left), 2 * (y - top), z);
}

static void shapes_init(void)
{
    for (int l = L_CROSS; l < L_RANDOM; l++) {
        uint8_t h[QH][QW] = { { 0 } };
        int qw = 0, qh = 0;
        for (; qh < QH && QUARTERS[l - L_CROSS][qh]; qh++) {
            const char *row = QUARTERS[l - L_CROSS][qh];
            qw = (int)strlen(row);
            for (int x = 0; x < qw; x++)
                h[qh][x] = row[x] == '.' ? 0 : (uint8_t)(row[x] - '0');
        }
        mirrored(&g_shape[l], h, qw, qh);
    }

    struct shape *s = &g_shape[L_QUICK];                    /* 32 + 12 + 4 = 48 */
    block(s, 0, 0, 8, 4, 0);
    block(s, 2, 2, 6, 2, 1);
    block(s, 4, 3, 4, 1, 2);

    s = &g_shape[L_BRIDGE];                                 /* two towers of 12 + 6 + 2 and a bridge of 12 + 4 = 56 */
    for (int side = 0; side <= 18; side += 18) {
        block(s, side, 0, 3, 4, 0);
        block(s, side, 2, 3, 2, 1);
        block(s, side + 2, 2, 1, 2, 2);
    }
    block(s, 6, 2, 6, 2, 0);
    block(s, 8, 3, 4, 1, 1);

    s = &g_shape[L_PYRAMID];                                /* 60 + 32 + 12 + 4 = 108 */
    block(s, 0, 0, 10, 6, 0);
    block(s, 2, 2, 8, 4, 1);
    block(s, 4, 4, 6, 2, 2);
    block(s, 6, 5, 4, 1, 3);

    s = &g_shape[L_TURTLE];                                 /* the classic: 87 + 36 + 16 + 4 + 1 = 144 */
    static const int8_t row0[8][2] = { { 1, 12 }, { 3, 10 }, { 2, 11 }, { 1, 12 }, { 1, 12 }, { 2, 11 }, { 3, 10 }, { 1, 12 } };
    for (int r = 0; r < 8; r++)
        block(s, 2 * row0[r][0], 2 * r, row0[r][1] - row0[r][0] + 1, 1, 0);
    put(s, 0, 7, 0);                                        /* the head and the tail, half a row down */
    put(s, 26, 7, 0);
    put(s, 28, 7, 0);
    block(s, 8, 2, 6, 6, 1);
    block(s, 10, 4, 4, 4, 2);
    block(s, 12, 6, 2, 2, 3);
    put(s, 13, 7, 4);

    for (int l = 0; l < L_RANDOM; l++)
        sort_shape(&g_shape[l]);
}

struct game {
    uint8_t shape;                                          /* L_* */
    uint8_t face[NT];                                       /* the picture of the tile at each place (tileart.h's kinds) */
    uint8_t on[NT];                                         /* it is still there */
    uint8_t box[NB];                                        /* the picture in a box + 1, 0 = empty */
    uint8_t from[NB];                                       /* the place it was taken from */
    int left;                                               /* tiles on the table (the boxes not counted) */
    int moves, shuffles;
    uint32_t seed;
};

static int group_of(int kind) { return kind < 34 ? kind : kind < 38 ? 34 : 35; }
static bool matches(int a, int b) { return group_of(a) == group_of(b); }

static uint32_t rng_next(uint32_t *s)
{
    uint32_t x = *s ? *s : 0x9e3779b9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static bool is_free_in(int shape, const uint8_t *on, int i)
{
    if (!on[i])
        return false;
    const struct shape *s = &g_shape[shape];
    const struct place *p = &s->p[i];
    bool left = false, right = false;
    for (int k = 0; k < s->n; k++) {
        if (!on[k] || k == i)
            continue;
        const struct place *q = &s->p[k];
        int dx = q->x - p->x, dy = q->y - p->y;
        if (abs(dy) >= 2)
            continue;
        if (q->z > p->z && abs(dx) < 2)
            return false;                                   /* something lies on it */
        if (q->z == p->z && dx == -2)
            left = true;
        if (q->z == p->z && dx == 2)
            right = true;
    }
    return !(left && right);
}

static bool is_free(const struct game *g, int i) { return is_free_in(g->shape, g->on, i); }

/*
 * Put the pictures that are on the table back on the same places so that the game CAN be finished: take the places apart two free ones at a time (the
 * order in which a player could do it) and give each such couple a matching pair of pictures. `order` (may be NULL) gets the places in that order.
 * False when no way was found (two tiles that are one on the other, say); the game is then as it was.
 */
static bool arrange(struct game *g, uint32_t *rng, int *order)
{
    uint8_t pics[NT], pairs[NT / 2][2];
    int n = 0, np = 0;
    for (int i = 0; i < NT; i++)
        if (g->on[i])
            pics[n++] = g->face[i];
    for (int i = n - 1; i > 0; i--) {                       /* (shuffled first: which flower goes with which is chance) */
        int k = (int)(rng_next(rng) % (uint32_t)(i + 1));
        uint8_t t = pics[i];
        pics[i] = pics[k];
        pics[k] = t;
    }
    uint8_t used[NT] = { 0 };
    for (int i = 0; i < n; i++) {
        if (used[i])
            continue;
        for (int j = i + 1; j < n; j++) {
            if (!used[j] && matches(pics[i], pics[j])) {
                used[i] = used[j] = 1;
                pairs[np][0] = pics[i];
                pairs[np][1] = pics[j];
                np++;
                break;
            }
        }
    }
    if (np * 2 != n)
        return false;
    for (int i = np - 1; i > 0; i--) {
        int k = (int)(rng_next(rng) % (uint32_t)(i + 1));
        uint8_t a = pairs[i][0], b = pairs[i][1];
        pairs[i][0] = pairs[k][0];
        pairs[i][1] = pairs[k][1];
        pairs[k][0] = a;
        pairs[k][1] = b;
    }
    for (int attempt = 0; attempt < 2000; attempt++) {
        uint8_t on[NT], face[NT];
        int seq[NT], done = 0;
        memcpy(on, g->on, sizeof(on));
        memcpy(face, g->face, sizeof(face));
        while (done < n) {
            int fr[NT], nf = 0;
            for (int i = 0; i < NT; i++)
                if (is_free_in(g->shape, on, i))
                    fr[nf++] = i;
            if (nf < 2)
                break;                                      /* a dead end: begin again */
            int a = (int)(rng_next(rng) % (uint32_t)nf), b = (int)(rng_next(rng) % (uint32_t)(nf - 1));
            if (b >= a)
                b++;
            face[fr[a]] = pairs[done / 2][0];
            face[fr[b]] = pairs[done / 2][1];
            seq[done++] = fr[a];
            seq[done++] = fr[b];
            on[fr[a]] = on[fr[b]] = 0;
        }
        if (done == n) {
            memcpy(g->face, face, sizeof(face));
            if (order)
                memcpy(order, seq, (size_t)n * sizeof(seq[0]));
            return true;
        }
    }
    return false;
}

/*
 * The Random layout of a seed: 18 .. 36 tiles in the quarter (72 .. 144 on the table). The bottom layer grows out from the middle, so it is one piece;
 * the rest is piled on it, more towards the middle. A shape that cannot be dealt so that it ends is thrown away for the next one.
 */
static void random_shape(uint32_t seed)
{
    struct shape *s = &g_shape[L_RANDOM];
    uint32_t r = seed * 2246822519u + 3266489917u;
    for (int i = 0; i < 8; i++)
        rng_next(&r);
    for (int attempt = 0; attempt < 50; attempt++) {
        int qw = 4 + (int)(rng_next(&r) % 4), qh = 3 + (int)(rng_next(&r) % 2);
        int total = 18 + (int)(rng_next(&r) % 19);
        int percent = 50 + (int)(rng_next(&r) % 35);       /* (not inside LM_MIN, which would draw twice) */
        int base = LM_MIN(total * percent / 100, qw * qh);
        uint8_t h[QH][QW] = { { 0 } };
        h[qh - 1][qw - 1] = 1;
        for (int n = 1; n < base; n++) {                    /* one of the empty cells beside a full one */
            int at[QH * QW], na = 0;
            for (int y = 0; y < qh; y++)
                for (int x = 0; x < qw; x++)
                    if (!h[y][x] && ((x > 0 && h[y][x - 1]) || (x < qw - 1 && h[y][x + 1]) || (y > 0 && h[y - 1][x]) || (y < qh - 1 && h[y + 1][x])))
                        at[na++] = y * QW + x;
            int c = at[(rng_next(&r) >> 8) % (uint32_t)na];
            h[c / QW][c % QW] = 1;
        }
        int n = base;
        for (int tries = 0; n < total && tries < 4000; tries++) {
            int x = (int)((rng_next(&r) >> 8) % (uint32_t)qw), y = (int)((rng_next(&r) >> 8) % (uint32_t)qh);
            int x2 = (int)((rng_next(&r) >> 8) % (uint32_t)qw), y2 = (int)((rng_next(&r) >> 8) % (uint32_t)qh);
            if (h[y2][x2] && (!h[y][x] || x2 + y2 > x + y)) {
                x = x2;
                y = y2;
            }
            if (h[y][x] && h[y][x] < 5) {
                h[y][x]++;
                n++;
            }
        }
        mirrored(s, h, qw, qh);
        struct game t = { .shape = L_RANDOM, .left = s->n };
        for (int i = 0; i < s->n; i++) {
            t.face[i] = (uint8_t)(i / 4 % 34);
            t.on[i] = 1;
        }
        uint32_t trial = r;
        if (arrange(&t, &trial, NULL))
            break;
    }
    sort_shape(s);
}

static void game_deal(struct game *g, int shape, uint32_t seed, int *order)
{
    if (shape == L_RANDOM)
        random_shape(seed);
    memset(g, 0, sizeof(*g));
    g->shape = (uint8_t)shape;
    g->seed = seed;
    g->left = g_shape[shape].n;
    uint32_t s = seed * 2654435761u + 12345u;
    for (int i = 0; i < 8; i++)
        rng_next(&s);
    int group[36];                                          /* the 34 pictures, the flowers, the seasons: four tiles each */
    for (int i = 0; i < 36; i++)
        group[i] = i;
    if (g->left < NT) {                                     /* a small layout: which sets of four are in it is chance */
        for (int i = 35; i > 0; i--) {
            int k = (int)(rng_next(&s) % (uint32_t)(i + 1)), t = group[i];
            group[i] = group[k];
            group[k] = t;
        }
    }
    for (int i = 0; i < g->left; i++) {
        int k = group[i / 4];
        g->face[i] = (uint8_t)(k < 34 ? k : 34 + (k - 34) * 4 + i % 4);
        g->on[i] = 1;
    }
    arrange(g, &s, order);
}

static int boxed(const struct game *g)
{
    int n = 0;
    for (int k = 0; k < NB; k++)
        n += g->box[k] != 0;
    return n;
}

static int kind_at(const struct game *g, int i) { return i < NT ? g->face[i] : g->box[i - NT] - 1; }

/* a free tile of the table, or a tile in a box */
static bool ready(const struct game *g, int i)
{
    return i >= 0 && (i < NT ? is_free(g, i) : i < NT + NB && g->box[i - NT]);
}

static bool can_take(const struct game *g, int a, int b)
{
    return a != b && ready(g, a) && ready(g, b) && (a < NT || b < NT) && matches(kind_at(g, a), kind_at(g, b));
}

static void lift(struct game *g, int i)
{
    if (i < NT) {
        g->on[i] = 0;
        g->left--;
    } else {
        g->box[i - NT] = 0;
    }
}

static bool game_take(struct game *g, int a, int b)
{
    if (!can_take(g, a, b))
        return false;
    lift(g, a);
    lift(g, b);
    g->moves++;
    return true;
}

/* The free tile at place i goes into the empty box k. When a box holds its picture already, both go: *with is that box's spot, else -1. */
static bool game_put(struct game *g, int i, int k, int *with)
{
    *with = -1;
    if (i < 0 || i >= NT || k < 0 || k >= NB || g->box[k] || !is_free(g, i))
        return false;
    for (int j = 0; j < NB; j++)
        if (g->box[j] && matches(g->face[i], g->box[j] - 1)) {
            *with = NT + j;
            return game_take(g, i, NT + j);
        }
    g->box[k] = (uint8_t)(g->face[i] + 1);
    g->from[k] = (uint8_t)i;
    lift(g, i);
    g->moves++;
    return true;
}

static bool overlaps(const struct place *p, const struct place *q) { return abs(p->x - q->x) < 2 && abs(p->y - q->y) < 2; }

/* Every tile in a box back on the table: on the place it came from, or lower when what was under that place has gone since (no tile floats). */
static void boxes_return(struct game *g)
{
    const struct shape *s = &g_shape[g->shape];
    for (int z = 0; z < s->layers; z++) {                   /* the lowest first: the ones above may stand on them */
        for (int k = 0; k < NB; k++) {
            if (!g->box[k] || s->p[g->from[k]].z != z)
                continue;
            int at = g->from[k];
            for (;;) {
                const struct place *p = &s->p[at];
                bool held = p->z == 0;
                int below = -1;
                for (int q = 0; q < s->n && !held; q++) {
                    if (s->p[q].z != p->z - 1 || !overlaps(p, &s->p[q]))
                        continue;
                    if (g->on[q])
                        held = true;
                    else
                        below = q;
                }
                if (held || below < 0)
                    break;
                at = below;
            }
            g->face[at] = (uint8_t)(g->box[k] - 1);
            g->on[at] = 1;
            g->left++;
            g->box[k] = 0;
        }
    }
}

/* The boxes back to the table and the whole of it mixed. False when it could not be mixed: the game is then as it was. */
static bool game_mix(struct game *g)
{
    struct game next = *g;
    boxes_return(&next);
    uint32_t s = g->seed * 2654435761u + (uint32_t)(g->shuffles + 1) * 7919u + (uint32_t)next.left;
    if (!arrange(&next, &s, NULL))
        return false;
    next.shuffles++;
    *g = next;
    return true;
}

/*
 * The number of pairs that could be taken now (a box's tile with a free one counts too), and (hint) a good one: one that lets the most other tiles
 * free; all four of a picture free is best, and emptying a box is worth much.
 */
static int game_pairs(const struct game *g, int *ha, int *hb)
{
    int fr[NT + NB], nf = 0, count = 0, best = -1;
    for (int i = 0; i < NT + NB; i++)
        if (ready(g, i))
            fr[nf++] = i;
    for (int a = 0; a < nf; a++) {
        for (int b = a + 1; b < nf; b++) {
            if (!can_take(g, fr[a], fr[b]))
                continue;
            count++;
            if (!ha)
                continue;
            struct game next = *g;
            game_take(&next, fr[a], fr[b]);
            int score = 0, same = 0;
            for (int i = 0; i < NT; i++)
                score += is_free(&next, i);
            for (int i = 0; i < nf; i++)
                same += matches(kind_at(g, fr[a]), kind_at(g, fr[i]));
            score += same == 4 ? 1000 : 0;
            score += fr[b] >= NT ? 500 : 0;
            if (score > best) {
                best = score;
                *ha = fr[a];
                *hb = fr[b];
            }
        }
    }
    return count;
}

/* ================================================================ the window ================================================================ */

#define STAT_H 24
#define MAX_UNDO 256
#define MAX_GONE 8
#define GONE_MS 800                                         /* how long a pair that was taken takes to fade away */
#define MIX_MS 900                                          /* the fourth tile is looked at this long before the table is mixed */

enum prompt { P_NONE, P_NEW, P_WON, P_HELP };
enum { B_NEW, B_LAYOUT, B_UNDO, B_HINT, B_SHUFFLE, B_DIM, B_HELP, B_COUNT };
enum { T_BLOCKED, T_HOVER, T_HINT, T_SHADOW, T_COUNT };

struct stats {
    int played, won;
    int best[NL];                                           /* best time in seconds of each layout, 0 = none yet */
    int dim, shape;
};

struct gone {                                               /* a tile that was just taken: only its picture is left, fading */
    int i, kind;
    int64_t t0;
};

struct app {
    struct wlwin win;
    struct game g;
    struct game undo[MAX_UNDO];
    int nundo;
    double px, py;
    int hover;                                              /* the rail item under the pointer */
    int over;                                               /* the free tile under the pointer, -1 = none */
    struct wlrail_anim ran;
    enum prompt prompt, later;                              /* later: the card that opens when the last tiles have faded */
    int want_shape;                                         /* the layout of the next new game */
    struct gone gone[MAX_GONE];
    int ngone;
    int64_t frame_ms;
    int pc_hover, pc_down;
    bool timing, won, counted;
    int64_t t0, elapsed_ms;
    int shown_s;
    int hint_a, hint_b;
    int64_t hint_until;
    int64_t mix_at;                                         /* the boxes are full: the mix comes then (0 = none waits) */
    char msg[160];
    int64_t msg_ms;
    struct stats st;
    /* the pictures, made when first needed at the screen's own pixels */
    uint32_t *face[TA_KINDS], *tint[T_COUNT];
    int sfw, sfh, sd;
    uint32_t settings;                                      /* mellagui_settings_v1: the compositor plays the sounds (`card-sound`) */
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

#define COL_BAR (lm_theme.bar)
#define COL_TEXT (lm_theme.text_soft)
#define COL_DIM (lm_theme.text_dim)
#define COL_ACCENT (lm_theme.accent)

/* the table is a literal on purpose: a blue-green cloth whatever the theme */
#define CLOTH 0x1d4e5cu
#define CLOTH_DARK 0x153b47u

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

/* The card games' sounds, played by the compositor (write-only setting card-sound): they follow Settings > Sound > Sound feedback. */
static void sound(struct app *a, const char *name)
{
    if (!a->settings || !a->win.c)
        return;
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "card-sound" }, { .s = name });
    wlc_flush(a->win.c);
}

/* ---- the file with the wins ---- */

static void stats_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/mahjong.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/mahjong.conf", h && *h ? h : ".");
}

/* the turtle's best time is `best` (as it was when there was only the turtle), the others best-quick ... */
static void best_key(int shape, char *out, size_t n)
{
    snprintf(out, n, "best%s%s", shape == L_TURTLE ? "" : "-", shape == L_TURTLE ? "" : g_shape[shape].key);
}

static void stats_load(struct stats *s)
{
    memset(s, 0, sizeof(*s));
    s->dim = 1;
    s->shape = L_TURTLE;
    char path[PATH_MAX];
    stats_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[128], key[32], val[32];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "%31s = %31s", key, val) != 2)
            continue;
        int v = atoi(val);
        if (!strcmp(key, "played")) s->played = v;
        else if (!strcmp(key, "won")) s->won = v;
        else if (!strcmp(key, "dim")) s->dim = v != 0;
        for (int l = 0; l < NL; l++) {
            char b[32];
            best_key(l, b, sizeof(b));
            if (!strcmp(key, b))
                s->best[l] = v;
            if (!strcmp(key, "layout") && !strcmp(val, g_shape[l].key))
                s->shape = l;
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
    fprintf(f, "played = %d\nwon = %d\ndim = %d\nlayout = %s\n", s->played, s->won, s->dim, g_shape[s->shape].key);
    for (int l = 0; l < NL; l++) {
        char b[32];
        best_key(l, b, sizeof(b));
        fprintf(f, "%s = %d\n", b, s->best[l]);
    }
    fclose(f);
}

/* ---- the game that is not finished ---- */

/*
 * mahjong.save: "mahjong 1", then "<layout> <seed> <milliseconds played> <positions>", then one line a position, the oldest of the undo first and the
 * table as it is now last: "<moves> <mixes> <a character a place>" ('.' = the tile is gone, else '0' + its picture).
 */
static void save_path(char *out, size_t n)
{
    stats_path(out, n);
    char *dot = strrchr(out, '.');
    if (dot)
        snprintf(dot, n - (size_t)(dot - out), ".save");
}

static void save_remove(void)
{
    char path[PATH_MAX];
    save_path(path, sizeof(path));
    unlink(path);
}

static void save_position(FILE *f, const struct game *g)
{
    char t[NT + 1];
    int n = g_shape[g->shape].n;
    for (int i = 0; i < n; i++)
        t[i] = g->on[i] ? (char)('0' + g->face[i]) : '.';
    t[n] = 0;
    fprintf(f, "%d %d %s", g->moves, g->shuffles, t);
    for (int k = 0; k < NB; k++)                            /* the boxes: picture + 1 : the place it came from */
        fprintf(f, " %d:%d", g->box[k], g->box[k] ? g->from[k] : 0);
    fputc('\n', f);
}

static bool load_position(FILE *f, struct game *g, int shape, uint32_t seed)
{
    char line[NT + 128], t[NT + 2];
    memset(g, 0, sizeof(*g));
    g->shape = (uint8_t)shape;
    g->seed = seed;
    int n = g_shape[shape].n, count[36] = { 0 };
    int b[NB] = { 0 }, from[NB] = { 0 };
    int got = fgets(line, sizeof(line), f) ? sscanf(line, "%d %d %145s %d:%d %d:%d %d:%d %d:%d", &g->moves, &g->shuffles, t, &b[0], &from[0], &b[1], &from[1],
                                                    &b[2], &from[2], &b[3], &from[3]) : 0;
    if ((got != 3 && got != 3 + 2 * NB) || (int)strlen(t) != n || g->moves < 0 || g->shuffles < 0)   /* 3: saved before there were boxes */
        return false;
    for (int i = 0; i < n; i++) {
        if (t[i] == '.')
            continue;
        if (t[i] < '0' || t[i] >= '0' + TA_KINDS)
            return false;
        g->face[i] = (uint8_t)(t[i] - '0');
        g->on[i] = 1;
        g->left++;
        count[group_of(g->face[i])]++;
    }
    for (int k = 0; k < NB; k++) {
        if (b[k] < 0 || b[k] > TA_KINDS || from[k] < 0 || from[k] >= n || (b[k] && g->on[from[k]]))
            return false;
        g->box[k] = (uint8_t)b[k];
        g->from[k] = (uint8_t)from[k];
        if (b[k])
            count[group_of(b[k] - 1)]++;
    }
    for (int k = 0; k < 36; k++)
        if (count[k] % 2)
            return false;                                   /* a picture without its pair: not a table this program made */
    return g->left > 0;
}

/* After every change of the table (and when the window closes): a game that is lost with the window is a game not saved. */
static void save_game(struct app *a)
{
    if (a->won || !a->counted)
        return;
    char path[PATH_MAX], tmp[PATH_MAX];
    save_path(path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, path);
    FILE *f = fopen(tmp, "w");                              /* (the folder is there: clock_start wrote the wins first) */
    if (!f)
        return;
    long long ms = (long long)(a->elapsed_ms + (a->timing ? now_ms() - a->t0 : 0));
    fprintf(f, "mahjong 1\n%s %u %lld %d\n", g_shape[a->g.shape].key, a->g.seed, ms, a->nundo + 1);
    for (int i = 0; i < a->nundo; i++)
        save_position(f, &a->undo[i]);
    save_position(f, &a->g);
    if (fclose(f) == 0)
        rename(tmp, path);
}

/* The saved game back on the table; false (and nothing changed) without one that can be read whole. The clock goes on with the next pair. */
static bool load_game(struct app *a)
{
    char path[PATH_MAX], line[128], key[16];
    save_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    unsigned seed = 0;
    long long ms = 0;
    int count = 0, shape = -1;
    bool ok = fgets(line, sizeof(line), f) && !strcmp(line, "mahjong 1\n") && fgets(line, sizeof(line), f)
              && sscanf(line, "%15s %u %lld %d", key, &seed, &ms, &count) == 4 && seed && ms >= 0 && count >= 1 && count <= MAX_UNDO + 1;
    for (int l = 0; ok && l < NL; l++)
        if (!strcmp(key, g_shape[l].key))
            shape = l;
    if (ok && shape == L_RANDOM)
        random_shape(seed);
    struct game *g = ok && shape >= 0 ? calloc((size_t)count, sizeof(*g)) : NULL;
    ok = g != NULL;
    for (int i = 0; ok && i < count; i++)
        ok = load_position(f, &g[i], shape, seed);
    fclose(f);
    if (ok) {
        a->nundo = count - 1;
        memcpy(a->undo, g, (size_t)a->nundo * sizeof(*g));
        a->g = g[count - 1];
        a->want_shape = shape;
        a->elapsed_ms = ms;
        a->counted = true;
    }
    free(g);
    return ok;
}

/* ---- the moves of the window ---- */

static void push_undo(struct app *a, const struct game *g)
{
    if (a->nundo == MAX_UNDO) {
        memmove(a->undo, a->undo + 1, (MAX_UNDO - 1) * sizeof(a->undo[0]));
        a->nundo--;
    }
    a->undo[a->nundo++] = *g;
}

static int elapsed_s(const struct app *a)
{
    return (int)((a->elapsed_ms + (a->timing ? now_ms() - a->t0 : 0)) / 1000);
}

static void clock_start(struct app *a)
{
    if (!a->timing && !a->won) {
        a->timing = true;
        a->t0 = now_ms();
    }
    if (!a->counted) {
        a->counted = true;
        a->st.played++;
        stats_save(&a->st);
    }
}

static void clear_marks(struct app *a)
{
    a->hint_until = 0;
    a->hint_a = a->hint_b = -1;
}

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

/* forget the pictures still fading and the card that waits for them (the table changes in another way) */
static void clear_gone(struct app *a)
{
    a->ngone = 0;
    a->later = P_NONE;
    a->mix_at = 0;
}

static void add_gone(struct app *a, int i, int kind)
{
    if (lm_metrics.animation_ms <= 0)                       /* [windows] animation-ms 0: nothing moves */
        return;
    if (a->ngone == MAX_GONE) {
        memmove(a->gone, a->gone + 1, (MAX_GONE - 1) * sizeof(a->gone[0]));
        a->ngone--;
    }
    a->gone[a->ngone++] = (struct gone){ i, kind, now_ms() };
}

static void after_move(struct app *a)
{
    clear_marks(a);
    a->over = -1;
    a->win.redraw = true;
    if (a->g.left == 0) {
        a->won = true;
        int secs = elapsed_s(a);
        if (a->timing) {
            a->elapsed_ms += now_ms() - a->t0;
            a->timing = false;
        }
        a->st.won++;
        int *best = &a->st.best[a->g.shape];
        if (!*best || secs < *best)
            *best = secs ? secs : 1;
        stats_save(&a->st);
        save_remove();
        a->later = P_WON;
        sound(a, "win");
    } else if (boxed(&a->g) == NB) {                        /* four different pictures (a pair would have gone) */
        a->mix_at = now_ms() + (lm_metrics.animation_ms > 0 ? MIX_MS : 0);
        say(a, tr("Four different tiles in the boxes: they go back and the table is mixed"));
    }
    if (a->later != P_NONE && !a->ngone) {
        open_prompt(a, a->later);
        a->later = P_NONE;
    }
}

static void do_put(struct app *a, int i, int k)
{
    struct game before = a->g;
    int with;
    if (!game_put(&a->g, i, k, &with))
        return;
    push_undo(a, &before);
    clock_start(a);
    sound(a, "place");
    if (with >= 0) {                                        /* its pair waited in a box */
        add_gone(a, i, kind_at(&before, i));
        add_gone(a, with, kind_at(&before, with));
    }
    after_move(a);
    save_game(a);
}

static void do_undo(struct app *a)
{
    if (a->nundo == 0) {
        say(a, tr("Nothing to take back"));
        return;
    }
    if (a->won) {
        a->won = false;
        a->timing = true;
        a->t0 = now_ms();
    }
    a->prompt = P_NONE;
    clear_gone(a);
    a->g = a->undo[--a->nundo];
    clear_marks(a);
    sound(a, "draw");
    save_game(a);
    a->win.redraw = true;
}

static void do_hint(struct app *a)
{
    int i = -1, j = -1;
    clear_marks(a);
    if (a->g.left && game_pairs(&a->g, &i, &j)) {
        a->hint_a = i;
        a->hint_b = j;
        a->hint_until = now_ms() + 2500;
    } else if (a->g.left) {
        say(a, tr("No pair is free: put a tile in a box, or mix the tiles (S)"));
    }
    a->win.redraw = true;
}

static void do_shuffle(struct app *a)
{
    if (!a->g.left)
        return;
    struct game before = a->g;
    if (!game_mix(&a->g)) {
        say(a, tr("These tiles cannot be finished however they are mixed: take some pairs back (U)"));
        sound(a, "no");
        return;
    }
    push_undo(a, &before);
    clear_gone(a);
    clock_start(a);
    clear_marks(a);
    a->prompt = P_NONE;
    sound(a, "shuffle");
    save_game(a);
    a->win.redraw = true;
}

/* The mix that full boxes ask for. It is part of the move that filled them: one U takes both back. */
static void mix_boxes(struct app *a)
{
    a->mix_at = 0;
    if (!game_mix(&a->g)) {
        boxes_return(&a->g);                                /* nothing to mix them into: they only go back */
        say(a, tr("The tiles went back to the table: it could not be mixed"));
    }
    clear_marks(a);
    a->over = -1;
    sound(a, "shuffle");
    save_game(a);
    a->win.redraw = true;
}

static void new_game(struct app *a, uint32_t seed, int shape)
{
    bool first = a->g.seed == 0;
    game_deal(&a->g, shape, seed, NULL);
    if (!first) {                                           /* the player gave the old game up (the deal at the start leaves a saved one alone) */
        save_remove();
        sound(a, "shuffle");
    }
    a->want_shape = shape;
    a->nundo = 0;
    a->timing = a->won = a->counted = false;
    a->elapsed_ms = 0;
    a->over = -1;
    a->prompt = P_NONE;
    clear_marks(a);
    clear_gone(a);
    a->win.redraw = true;
}

/* the player chose it: the next window opens with this layout too */
static void new_game_of(struct app *a, int shape)
{
    if (a->st.shape != shape) {
        a->st.shape = shape;
        stats_save(&a->st);
    }
    new_game(a, cli_fresh_seed(), shape);
}

/* ---- the geometry ---- */

#define BOX_PAD 4
#define LM_MENU_ROOM (16 * 48)                               /* the list of layouts: 16 lines at most */

struct lay {
    int tw, th, d;                                          /* a tile's face, and its thickness */
    int ox, oy;                                             /* where the place (0, 0) of the bottom layer is */
    int bx, by, bstep;                                      /* the tile in the first box, and from one box to the next */
};

static void layout(const struct app *a, struct lay *L)
{
    const struct shape *s = &g_shape[a->g.shape];
    int aw = a->win.bw - WLRAIL_W - 24, ah = a->win.bh - STAT_H - 24;
    /* a tile is 3 : 4 and its thickness a sixth of its width: the width is s->w / 2 tiles and the thickness of every layer, the height likewise */
    /* under the table the row of the boxes: a tile with its thickness (9 sixths of its width) and BOX_PAD around */
    int tw = LM_MIN(aw * 6 / (3 * s->w + s->layers), (ah - 16) * 6 / (4 * s->h + s->layers + 9));
    tw = LM_CLAMP(tw, 24, 96);
    tw -= tw % 3;
    L->tw = tw;
    L->th = tw * 4 / 3;
    L->d = LM_MAX(4, tw / 6);
    int w = s->w * L->tw / 2 + s->layers * L->d, h = s->h * L->th / 2 + s->layers * L->d;
    int bh = L->th + L->d + 2 * BOX_PAD;
    int top = 12 + LM_MAX(0, (ah - h - bh - 8) / 2);
    L->ox = WLRAIL_W + 12 + (aw - w) / 2 + (s->layers - 1) * L->d;
    L->oy = top + (s->layers - 1) * L->d;
    L->bstep = L->tw + L->d + 2 * BOX_PAD + 8;
    L->bx = WLRAIL_W + 12 + (aw - (NB * L->bstep - 8)) / 2 + BOX_PAD;
    L->by = top + h + 8 + BOX_PAD;
}

static void tile_xy(const struct app *a, const struct lay *L, int i, int *x, int *y)
{
    if (i >= NT) {
        *x = L->bx + (i - NT) * L->bstep;
        *y = L->by;
        return;
    }
    const struct place *p = &g_shape[a->g.shape].p[i];
    *x = L->ox + p->x * L->tw / 2 - p->z * L->d;
    *y = L->oy + p->y * L->th / 2 - p->z * L->d;
}

/* The box, or the topmost tile whose face is under the point; -1 = none. */
static int hit(const struct app *a, double x, double y)
{
    struct lay L;
    layout(a, &L);
    for (int k = 0; k < NB; k++) {
        int bx = L.bx + k * L.bstep - BOX_PAD, by = L.by - BOX_PAD;
        if (x >= bx && x < bx + L.tw + L.d + 2 * BOX_PAD && y >= by && y < by + L.th + L.d + 2 * BOX_PAD)
            return NT + k;
    }
    for (int k = g_shape[a->g.shape].n - 1; k >= 0; k--) {
        int i = g_shape[a->g.shape].order[k], tx, ty;
        if (!a->g.on[i])
            continue;
        tile_xy(a, &L, i, &tx, &ty);
        if (x >= tx && x < tx + L.tw && y >= ty && y < ty + L.th)
            return i;
    }
    return -1;
}

/* ---- painting ---- */

static void sprites_free(struct app *a)
{
    for (int i = 0; i < TA_KINDS; i++) {
        free(a->face[i]);
        a->face[i] = NULL;
    }
    for (int i = 0; i < T_COUNT; i++) {
        free(a->tint[i]);
        a->tint[i] = NULL;
    }
}

/* A taken tile at `t` (0 .. 1 of its time): it lights up, swells, rises a little and fades away. */
static void paint_gone(struct app *a, const struct lay *L, const struct gone *g, double t)
{
    struct wlwin *w = &a->win;
    int sw = a->sfw + a->sd, sh = a->sfh + a->sd;
    if (!a->face[g->kind])
        a->face[g->kind] = tileart_tile(g->kind, a->sfw, a->sfh, a->sd);
    const uint32_t *src = a->face[g->kind];
    double scale = 1.0 + 0.3 * t, alpha = t < 0.4 ? 1.0 : 1.0 - (t - 0.4) / 0.6, light = t < 0.25 ? t * 4 : 1.0;
    int dw = (int)(sw * scale), dh = (int)(sh * scale);
    uint32_t *img = src && dw > 0 && dh > 0 ? malloc((size_t)dw * (size_t)dh * 4) : NULL;
    if (!img)
        return;
    uint32_t mix = (uint32_t)(light * 150);                 /* towards gold, of 256 */
    for (int j = 0; j < dh; j++) {
        const uint32_t *row = src + (size_t)(j * sh / dh) * (size_t)sw;
        for (int i = 0; i < dw; i++) {
            uint32_t p = row[i * sw / dw];
            uint32_t al = (uint32_t)((p >> 24) * alpha);
            uint32_t r = (((p >> 16) & 255) * (256 - mix) + 255 * mix) >> 8;
            uint32_t gr = (((p >> 8) & 255) * (256 - mix) + 214 * mix) >> 8;
            uint32_t b = ((p & 255) * (256 - mix) + 70 * mix) >> 8;
            img[(size_t)j * (size_t)dw + (size_t)i] = al << 24 | r << 16 | gr << 8 | b;
        }
    }
    int x, y, sc = wlwin_scale(w);
    tile_xy(a, L, g->i, &x, &y);
    x -= (dw - sw) / (2 * sc);
    y -= (dh - sh) / (2 * sc) + (int)(t * L->th / 5);
    wlwin_blit_px_over(w, x, y, img, dw, dh, dw);
    free(img);
}

static void paint_table(struct app *a)
{
    static const uint32_t tints[T_COUNT] = { 0x5c1a2230u, 0x40fff7c8u, 0x7a1fd1c1u, 0x55000000u };
    struct wlwin *w = &a->win;
    struct lay L;
    layout(a, &L);
    int sc = wlwin_scale(w), fw = L.tw * sc, fh = L.th * sc, d = L.d * sc;
    if (fw != a->sfw || fh != a->sfh || d != a->sd) {
        sprites_free(a);
        a->sfw = fw;
        a->sfh = fh;
        a->sd = d;
    }
    wlwin_fill(w, WLRAIL_W, 0, w->bw - WLRAIL_W, w->bh, CLOTH);
    wlwin_fill(w, WLRAIL_W, 0, 3, w->bh, CLOTH_DARK);
    bool hint = a->hint_until && now_ms() < a->hint_until;
    if (!a->tint[T_SHADOW])
        a->tint[T_SHADOW] = tileart_tint(fw, fh, tints[T_SHADOW]);
    for (int k = 0; k < g_shape[a->g.shape].n; k++) {
        int i = g_shape[a->g.shape].order[k], x, y;
        if (!a->g.on[i])
            continue;
        tile_xy(a, &L, i, &x, &y);
        int kind = a->g.face[i];
        if (!a->face[kind])
            a->face[kind] = tileart_tile(kind, fw, fh, d);
        if (a->tint[T_SHADOW])                              /* the shadow falls on what is lower; a neighbour in the same layer covers it */
            wlwin_blit_px_over(w, x + L.d * 3 / 2, y + L.d * 3 / 2, a->tint[T_SHADOW], fw, fh, fw);
        if (a->face[kind])
            wlwin_blit_px_over(w, x, y, a->face[kind], fw + d, fh + d, fw + d);
        int t = hint && (i == a->hint_a || i == a->hint_b) ? T_HINT : i == a->over ? T_HOVER
                : a->st.dim && !is_free(&a->g, i) ? T_BLOCKED : -1;
        if (t < 0)
            continue;
        if (!a->tint[t])
            a->tint[t] = tileart_tint(fw, fh, tints[t]);
        if (a->tint[t])
            wlwin_blit_px_over(w, x, y, a->tint[t], fw, fh, fw);
    }
    for (int k = 0; k < NB; k++) {
        int i = NT + k, x, y;
        tile_xy(a, &L, i, &x, &y);
        int bw = L.tw + L.d + 2 * BOX_PAD, bh = L.th + L.d + 2 * BOX_PAD;
        wlwin_round_fill(w, x - BOX_PAD, y - BOX_PAD, bw, bh, 8, a->over == i ? 0x4a8290u : 0x3a6b78u);   /* a rim and a hollow */
        wlwin_round_fill(w, x - BOX_PAD + 2, y - BOX_PAD + 2, bw - 4, bh - 4, 6, CLOTH_DARK);
        if (!a->g.box[k])
            continue;
        int kind = a->g.box[k] - 1;
        if (!a->face[kind])
            a->face[kind] = tileart_tile(kind, fw, fh, d);
        if (a->face[kind])
            wlwin_blit_px_over(w, x, y, a->face[kind], fw + d, fh + d, fw + d);
        int t = hint && (i == a->hint_a || i == a->hint_b) ? T_HINT : i == a->over ? T_HOVER : -1;
        if (t < 0)
            continue;
        if (!a->tint[t])
            a->tint[t] = tileart_tint(fw, fh, tints[t]);
        if (a->tint[t])
            wlwin_blit_px_over(w, x, y, a->tint[t], fw, fh, fw);
    }
    for (int k = 0; k < a->ngone; k++) {                    /* over everything: they are on their way off the table */
        double t = (double)(now_ms() - a->gone[k].t0) / GONE_MS;
        if (t < 1.0)
            paint_gone(a, &L, &a->gone[k], t < 0 ? 0 : t);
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
    char t[16], line[200], right[100], best[16] = "-";
    a->shown_s = elapsed_s(a);
    fmt_time(a->shown_s, t, sizeof(t));
    snprintf(line, sizeof(line), tr("%s   Tiles %d   Free pairs %d   Time %s   Game %u"), tr(g_shape[a->g.shape].name), a->g.left + boxed(&a->g), game_pairs(&a->g, NULL, NULL), t, a->g.seed);
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, COL_TEXT, w->bw - WLRAIL_W - 24);
    if (a->st.best[a->g.shape])
        fmt_time(a->st.best[a->g.shape], best, sizeof(best));
    snprintf(right, sizeof(right), tr("Won %d of %d   Best %s"), a->st.won, a->st.played, best);
    int rw = lm_font_text_width(right);
    if (a->msg[0] && now_ms() - a->msg_ms < 6000)
        wlwin_text(w, WLRAIL_W + 12, 4, a->msg, 1, 0xfff3bfu, w->bw - WLRAIL_W - 24);
    if (w->bw - WLRAIL_W - 24 > rw + lm_font_text_width(line) + 20)
        wlwin_text(w, w->bw - rw - 12, y + (STAT_H - LM_FONT_H) / 2, right, 1, COL_DIM, rw);
}

/* ---- the rail ---- */

static void ic_new(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlrail_ic_new(w, cx, cy, c, bg);
}

static void ic_shuffle(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int s = -1; s <= 1; s += 2) {                                  /* two arrows that cross */
        wlrail_line(w, cx - 7, cy - 4 * s, cx - 3, cy - 4 * s, 2, c);
        wlrail_line(w, cx - 3, cy - 4 * s, cx + 3, cy + 4 * s, 2, c);
        wlrail_line(w, cx + 3, cy + 4 * s, cx + 6, cy + 4 * s, 2, c);
        wlrail_line(w, cx + 7, cy + 4 * s, cx + 4, cy + 4 * s - 3, 2, c);
        wlrail_line(w, cx + 7, cy + 4 * s, cx + 4, cy + 4 * s + 3, 2, c);
    }
}

static void ic_dim(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 8, cy - 7, 9, 14, 2, c);                   /* a bright tile and a hollow one */
    wlwin_round_fill(w, cx + 2, cy - 7, 7, 14, 2, c);
    wlwin_fill(w, cx + 4, cy - 5, 3, 10, bg);
}

static void ic_layout(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 8, cy + 3, 16, 4, c);                            /* a pile of three layers */
    wlwin_fill(w, cx - 5, cy - 2, 10, 4, c);
    wlwin_fill(w, cx - 2, cy - 7, 4, 4, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("New game  N"), N_("Layout  L"), N_("Take back  U"), N_("Show a pair  H"), N_("Mix the tiles  S"), N_("Dim blocked tiles  D"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_new, ic_layout, wlrail_ic_undo, wlrail_ic_hint, ic_shuffle, ic_dim, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_blue, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_blue_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_blue_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO && a->nundo == 0) || ((i == B_HINT || i == B_SHUFFLE) && a->g.left == 0);
        L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = idle, .lit = i == B_DIM && a->st.dim, .gap = i == B_UNDO || i == B_DIM, .bottom = i == B_HELP };
    }
}

/* ---- the cards of the questions ---- */

static const char *const HELP_LINES[] = {
    N_("Take all the tiles away, two matching ones at a time."),
    N_("A tile is free when nothing lies on it and its left or"),
    N_("its right side is open."),
    N_("Click a free tile: it goes into a box under the table."),
    N_("When a box holds the same picture already, both go."),
    N_("Any flower takes any flower, and any season (in a ring)"),
    N_("any season. Four different ones in the boxes go back"),
    N_("and the table is mixed."),
    N_("U or Ctrl+Z takes back, H shows a pair, S mixes the"),
    N_("tiles left, D dims the blocked ones, N a new game,"),
    N_("L another layout."),
};

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    *nb = a->prompt == P_HELP ? 1 : 2;
    c->w = LM_MIN(a->prompt == P_HELP ? 540 : 440, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 330 : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    const char *title = a->prompt == P_NEW ? tr("New game") : a->prompt == P_WON ? tr("You won!") : tr("How to play");
    wlcard_frame(w, &c, c.w, c.h, title, COL_ACCENT, lm_theme.background, lm_theme.text_bright);
    char line[160] = "", line2[120] = "";
    const char *labels[2] = { N_("Cancel"), "OK" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_blue };
    if (a->prompt == P_NEW) {
        snprintf(line, sizeof(line), tr("Give this game up and deal a new one?"));
        labels[1] = tr("New game");
        cols[1] = lm_theme.btn_green;
    } else if (a->prompt == P_WON) {
        char t[16];
        fmt_time(elapsed_s(a), t, sizeof(t));
        snprintf(line, sizeof(line), tr("The table is empty in %s."), t);
        snprintf(line2, sizeof(line2), tr("Won %d of %d games."), a->st.won, a->st.played);
        labels[0] = tr("Close");
        labels[1] = tr("New game");
        cols[1] = lm_theme.btn_green;
    } else {
        labels[0] = tr("Close");
        cols[0] = lm_theme.btn_blue;
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + (int)i * (LM_FONT_H + 4), tr(HELP_LINES[i]), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    if (line[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    if (line2[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line2, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    enum prompt p = a->prompt;
    a->prompt = P_NONE;
    a->win.redraw = true;
    if (p == P_HELP || which == 0) {
        a->want_shape = a->g.shape;                         /* another layout was asked for and not wanted after all */
        return;
    }
    new_game_of(a, p == P_NEW ? a->want_shape : a->g.shape);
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
    int ha = -1, hb = -1, pairs = game_pairs(&a->g, &ha, &hb);
    fprintf(f, "state layout=%d gone=%d left=%d pairs=%d moves=%d time=%d won=%d seed=%u prompt=%d undo=%d dim=%d shuffles=%d played=%d wins=%d boxed=%d\n", a->g.shape, a->ngone, a->g.left, pairs, a->g.moves,
            elapsed_s(a), a->won, a->g.seed, (int)a->prompt, a->nundo, a->st.dim, a->g.shuffles, a->st.played, a->st.won, boxed(&a->g));
    struct lay L;
    layout(a, &L);
    for (int i = 0; i < NT; i++) {
        if (!a->g.on[i])
            continue;
        int x, y;
        tile_xy(a, &L, i, &x, &y);
        fprintf(f, "tile %d kind=%d x=%d y=%d w=%d h=%d z=%d free=%d\n", i, a->g.face[i], x, y, L.tw, L.th, g_shape[a->g.shape].p[i].z, is_free(&a->g, i));
    }
    for (int k = 0; k < NB; k++) {
        int x, y;
        tile_xy(a, &L, NT + k, &x, &y);
        fprintf(f, "box %d kind=%d x=%d y=%d w=%d h=%d\n", k, a->g.box[k] - 1, x, y, L.tw, L.th);
    }
    if (pairs)
        fprintf(f, "hint %d %d\n", ha, hb);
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
    static const char *const names[B_COUNT] = { N_("New"), N_("Layout"), N_("Undo"), N_("Hint"), N_("Shuffle"), N_("Dim"), N_("Help") };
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

/* Another layout: at once before the first pair, else after the question. */
static void choose_shape(struct app *a, int shape)
{
    if (shape < 0 || shape >= NL || shape == a->g.shape)
        return;
    if (a->g.moves > 0 && !a->won) {
        a->want_shape = shape;
        open_prompt(a, P_NEW);
    } else {
        new_game_of(a, shape);
    }
}

/* the list at the pointer, drawn by the compositor; without it the next layout */
static void layout_menu(struct app *a)
{
    char t[LM_MENU_ROOM] = "";
    size_t n = 0;
    for (int l = 0; l < NL && n < sizeof(t); l++) {
        char size[24];
        snprintf(size, sizeof(size), "%s", tr("new every game"));
        if (l != L_RANDOM)
            snprintf(size, sizeof(size), "%d tiles", g_shape[l].n);
        int k = snprintf(t + n, sizeof(t) - n, "%s%s - %s%s", l ? "\n" : "", tr(g_shape[l].name), size, l == a->g.shape ? "  \xe2\x80\xa2" : "");
        n += k > 0 ? (size_t)k : 0;
    }
    if (!wlwin_menu(&a->win, t))
        choose_shape(a, (a->g.shape + 1) % NL);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    wlrail_release(&a->ran);                                /* (the menu took the button's release) */
    if (index >= 0)
        choose_shape(a, index);
    w->redraw = true;
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NEW:
        a->want_shape = a->g.shape;
        if (a->g.moves > 0 && !a->won)
            open_prompt(a, P_NEW);
        else
            new_game(a, cli_fresh_seed(), a->g.shape);
        break;
    case B_LAYOUT: layout_menu(a); break;
    case B_UNDO: do_undo(a); break;
    case B_HINT: do_hint(a); break;
    case B_SHUFFLE: do_shuffle(a); break;
    case B_DIM:
        a->st.dim = !a->st.dim;
        stats_save(&a->st);
        break;
    case B_HELP: open_prompt(a, P_HELP); break;
    default: break;
    }
    a->win.redraw = true;
}

/* A free tile goes into the first empty box; its pair takes it from there. */
static void click_tile(struct app *a, int i)
{
    if (a->mix_at || i < 0 || i >= NT)                      /* (nothing while a mix waits; a box itself does nothing) */
        return;
    if (!is_free(&a->g, i)) {
        say(a, tr("That tile is not free: it needs nothing on it and an open left or right side"));
        sound(a, "no");
        return;
    }
    for (int k = 0; k < NB; k++)
        if (!a->g.box[k]) {
            do_put(a, i, k);
            return;
        }
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        int h = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
        if (h != a->pc_hover)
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
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py) && a->prompt != P_WON)
            a->prompt = P_NONE;
    } else {
        wlcard_drag_release(&a->win);
        int down = a->pc_down;
        a->pc_down = -1;
        if (down >= 0 && down == k)
            card_accept(a, k);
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
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_LEAVE:
        a->hover = a->over = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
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
        int old_hover = a->hover, old_over = a->over;
        a->hover = wlrail_at(&L, a->px, a->py);
        int i = hit(a, a->px, a->py);
        a->over = i >= 0 && i < NT && is_free(&a->g, i) ? i : -1;
        if (a->hover != old_hover || a->over != old_over)   /* a picture only when something lit changes */
            w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u;
    if (args[3].u != 1) {
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    int bi = wlrail_at(&L, a->px, a->py);
    if (button == 272 && bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        if (!L.it[bi].idle)
            press_button(a, bi);
    } else if (button == 272) {
        click_tile(a, hit(a, a->px, a->py));
    }
    w->redraw = true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape)
            card_accept(a, 0);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_accept(a, 1);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'z')
            do_undo(a);
        else if (c == 'q')
            w->running = false;
        else if (c == 'n')
            press_button(a, B_NEW);
        return;
    }
    if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (c == 'u')
        press_button(a, B_UNDO);
    else if (c == 'h')
        press_button(a, B_HINT);
    else if (c == 's')
        press_button(a, B_SHUFFLE);
    else if (c == 'd')
        press_button(a, B_DIM);
    else if (c == 'n')
        press_button(a, B_NEW);
    else if (c == 'l')
        press_button(a, B_LAYOUT);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    (void)version;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

/* ---- the rules' test ---- */

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    static const int sizes[4] = { 48, 56, 108, 144 };
    for (int l = 0; l < NL; l++) {
        const struct shape *sh = &g_shape[l];
        if (l == L_RANDOM)
            random_shape(1);
        int n = sh->n;
        CHECK(l < 4 ? n == sizes[l] : n >= 72 && n <= NT && n % 4 == 0, "%s has %d places", sh->key, n);
        for (int i = 0; i < n; i++)                         /* no two places overlap in a layer */
            for (int k = i + 1; k < n; k++)
                CHECK(sh->p[i].z != sh->p[k].z || abs(sh->p[i].x - sh->p[k].x) >= 2 || abs(sh->p[i].y - sh->p[k].y) >= 2, "%s: places %d and %d overlap", sh->key, i, k);
        for (uint32_t seed = 1; seed <= 200 && bad < 10; seed++) {      /* every deal is whole sets of four, and the order it was made in finishes it */
            struct game g;
            int order[NT], seen[36] = { 0 }, sets = 0, half;
            game_deal(&g, l, seed, order);
            n = sh->n;                                      /* (the random layout changes with the seed) */
            half = n / 2 & ~1;
            CHECK(n >= 48 && n <= NT && n % 4 == 0, "%s deal %u has %d places", sh->key, seed, n);
            for (int i = 0; i < n; i++)
                seen[group_of(g.face[i])]++;
            for (int k = 0; k < 36; k++) {
                CHECK(seen[k] == 0 || seen[k] == 4, "%s deal %u: group %d is there %d times", sh->key, seed, k, seen[k]);
                sets += seen[k] == 4;
            }
            CHECK(sets * 4 == n && g.left == n, "%s deal %u: %d sets", sh->key, seed, sets);
            for (int k = 0; k < n; k += 2) {
                if (k == half) {                            /* mixed in the middle: still finishable, the same pictures */
                    uint32_t s = seed + 99;
                    int before[36] = { 0 }, after[36] = { 0 }, rest[NT];
                    for (int i = 0; i < n; i++)
                        if (g.on[i])
                            before[group_of(g.face[i])]++;
                    CHECK(arrange(&g, &s, rest), "%s deal %u: the mix failed", sh->key, seed);
                    for (int i = 0; i < n; i++)
                        if (g.on[i])
                            after[group_of(g.face[i])]++;
                    CHECK(!memcmp(before, after, sizeof(before)), "%s deal %u: the mix changed the pictures", sh->key, seed);
                    memcpy(order + k, rest, (size_t)(n - k) * sizeof(order[0]));
                }
                CHECK(game_take(&g, order[k], order[k + 1]), "%s deal %u: pair %d cannot be taken", sh->key, seed, k / 2);
            }
            CHECK(g.left == 0 && g.moves == n / 2, "%s deal %u: %d tiles left", sh->key, seed, g.left);
        }
    }
    struct game a, b;
    game_deal(&a, L_TURTLE, 7, NULL);
    game_deal(&b, L_TURTLE, 7, NULL);
    CHECK(!memcmp(&a, &b, sizeof(a)), "the same seed is not the same deal");
    game_deal(&b, L_TURTLE, 8, NULL);
    CHECK(memcmp(a.face, b.face, sizeof(a.face)) != 0, "two seeds gave the same deal");
    CHECK(matches(34, 37) && matches(38, 41) && !matches(37, 38) && !matches(0, 1), "what matches what");
    /* free: the ends of a row, not the middle; nothing under another */
    CHECK(is_free(&a, 0) && !is_free(&a, 1) && is_free(&a, 11), "the ends of the first row");
    CHECK(is_free(&a, NT - 1) && !is_free(&a, NT - 2), "the top tile, and the one under it");
    /* one on the other cannot be mixed into a game that ends */
    memset(&a, 0, sizeof(a));
    a.shape = L_TURTLE;
    a.on[NT - 1] = a.on[NT - 2] = 1;
    a.left = 2;
    uint32_t s = 5;
    CHECK(!arrange(&a, &s, NULL) && !game_pairs(&a, NULL, NULL), "a tile on its pair");
    /* the boxes: a pair goes, a different one stays, four different go back and the table is mixed */
    memset(&a, 0, sizeof(a));
    a.shape = L_TURTLE;
    a.seed = 3;
    for (int i = 0; i < 8; i++) {
        a.on[i] = 1;
        a.face[i] = (uint8_t)(i < 4 ? i : 7 - i);
    }
    a.left = 8;
    b = a;
    int with;
    CHECK(game_put(&b, 0, 0, &with) && with < 0 && boxed(&b) == 1 && b.left == 7, "a tile into a box");
    CHECK(game_put(&b, 7, 1, &with) && with == NT && !boxed(&b) && b.left == 6, "its pair takes it out");
    b = a;
    for (int k = 0; k < NB; k++)
        CHECK(game_put(&b, k, k, &with) && with < 0, "box %d", k);
    CHECK(boxed(&b) == NB && b.left == 4 && game_pairs(&b, NULL, NULL) == 2, "full boxes");
    CHECK(game_mix(&b) && !boxed(&b) && b.left == 8 && b.shuffles == 1, "full boxes go back");
    /* a tile whose support went while it waited comes down */
    memset(&b, 0, sizeof(b));
    b.shape = L_TURTLE;
    b.box[0] = 1;
    b.from[0] = NT - 1;
    boxes_return(&b);
    CHECK(b.left == 1 && !b.on[NT - 1] && g_shape[L_TURTLE].p[0].z == 0, "a tile left floating");
    printf("mellagui-mahjong selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

/* --sheet FILE.ppm [W]: the 42 tiles in rows of nine, W pixels wide each */
static int write_sheet(const char *path, int w)
{
    int h = w * 4 / 3, d = LM_MAX(4, w / 6), gap = 10, cols = 9, rows = 5, W = cols * (w + d + gap) + gap, H = rows * (h + d + gap) + gap;
    uint8_t *img = malloc((size_t)W * (size_t)H * 3);
    if (!img)
        return 1;
    for (int i = 0; i < W * H; i++) {
        img[3 * i] = (CLOTH >> 16) & 255;
        img[3 * i + 1] = (CLOTH >> 8) & 255;
        img[3 * i + 2] = CLOTH & 255;
    }
    for (int k = 0; k < TA_KINDS; k++) {
        uint32_t *c = tileart_tile(k, w, h, d);
        if (!c) {
            free(img);
            return 1;
        }
        int row = k < 27 ? k / 9 : k < 34 ? 3 : 4, col = k < 27 ? k % 9 : k < 34 ? k - 27 : k - 34;
        int ox = gap + col * (w + d + gap), oy = gap + row * (h + d + gap);
        for (int y = 0; y < h + d; y++) {
            for (int x = 0; x < w + d; x++) {
                uint32_t p = c[(size_t)y * (size_t)(w + d) + (size_t)x], al = p >> 24;
                uint8_t *o = img + 3 * ((size_t)(oy + y) * (size_t)W + (size_t)(ox + x));
                o[0] = (uint8_t)((((p >> 16) & 255) * al + o[0] * (255 - al)) / 255);
                o[1] = (uint8_t)((((p >> 8) & 255) * al + o[1] * (255 - al)) / 255);
                o[2] = (uint8_t)(((p & 255) * al + o[2] * (255 - al)) / 255);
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

/* ---- main ---- */

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    shapes_init();
    uint32_t seed = 0;
    int win_w = 1040, win_h = 740, setup = 0, shape = -1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && i + 1 < argc)
            return write_sheet(argv[i + 1], i + 2 < argc ? LM_CLAMP(atoi(argv[i + 2]), 30, 400) : 90);
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--layout") && i + 1 < argc) {
            const char *key = argv[++i];
            for (shape = NL - 1; shape >= 0 && strcmp(g_shape[shape].key, key); shape--)
                ;
            if (shape < 0) {
                fprintf(stderr, "mellagui-mahjong: --layout wants one of:");
                for (int l = 0; l < NL; l++)
                    fprintf(stderr, " %s", g_shape[l].key);
                fprintf(stderr, "\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 300 || win_h < 300) {
                fprintf(stderr, "mellagui-mahjong: --size wants a size like 1040x740\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--setup") && i + 1 < argc && (!strcmp(argv[i + 1], "almost") || !strcmp(argv[i + 1], "stuck") || !strcmp(argv[i + 1], "boxes"))) {
            i++;
            setup = !strcmp(argv[i], "almost") ? 1 : !strcmp(argv[i], "stuck") ? 2 : 3;
        } else {
            fprintf(stderr, "usage: mellagui-mahjong [--seed N] [--layout NAME] [--size WxH] | --selftest | --sheet FILE.ppm [W]\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_MAHJONG_DUMP");
    static struct app a;
    stats_load(&a.st);
    a.hover = a.over = a.hint_a = a.hint_b = -1;
    a.pc_hover = a.pc_down = -1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-mahjong", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Mahjong"), "mellagui.mahjong", win_w, win_h, 640, 480) < 0)
        return 1;
    if (!seed && shape < 0 && !setup && load_game(&a)) {
        say(&a, "Your last game goes on (N starts a new one)");
        if (boxed(&a.g) == NB)                              /* closed before the mix came */
            a.mix_at = now_ms() + MIX_MS;
    } else {
        new_game(&a, seed ? seed : cli_fresh_seed(), shape >= 0 ? shape : a.st.shape);
    }
    if (setup) {                                            /* for the tests: a few tiles of the first row only */
        memset(a.g.on, 0, sizeof(a.g.on));
        if (setup == 1) {
            a.g.on[0] = a.g.on[1] = 1;
            a.g.face[0] = a.g.face[1] = 0;
            a.g.left = 2;
        } else if (setup == 3) {
            for (int i = 0; i < 8; i++) {
                a.g.on[i] = 1;
                a.g.face[i] = (uint8_t)(i < 4 ? i : 7 - i);     /* 1 2 3 4 4 3 2 1 */
            }
            a.g.left = 8;
        } else {
            for (int i = 0; i < 4; i++) {
                a.g.on[i] = 1;
                a.g.face[i] = (uint8_t)(i % 2);             /* 1 2 1 2 in a row: the two ends differ */
            }
            a.g.left = 4;
        }
    }
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int64_t now = now_ms();
        if (a.timing) {                                     /* the clock in the status line: wake when the shown second is over */
            int next = (int)(1000 - (a.elapsed_ms + (now - a.t0)) % 1000) + 5;
            if (timeout < 0 || timeout > next)
                timeout = next;
        }
        int64_t ends[3] = { a.hint_until, a.msg[0] ? a.msg_ms + 6000 : 0, a.mix_at };    /* what happens by itself */
        for (int k = 0; k < 3; k++) {
            if (!ends[k])
                continue;
            int left = (int)LM_MAX(1, ends[k] - now);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        if (a.ngone && (timeout < 0 || timeout > 16))
            timeout = 16;
        if (!wlwin_step(&a.win, timeout))
            break;
        now = now_ms();
        if (a.ngone && now - a.frame_ms >= 15) {            /* a picture a frame while tiles fade (not one on every wake up) */
            a.frame_ms = now;
            while (a.ngone && now - a.gone[0].t0 >= GONE_MS) {
                memmove(a.gone, a.gone + 1, (size_t)(a.ngone - 1) * sizeof(a.gone[0]));
                a.ngone--;
            }
            if (!a.ngone && a.later != P_NONE) {
                open_prompt(&a, a.later);
                a.later = P_NONE;
            }
            a.win.redraw = true;
        }
        if (a.mix_at && now >= a.mix_at)
            mix_boxes(&a);
        if (a.timing && elapsed_s(&a) != a.shown_s)         /* a picture only when something shown has changed */
            a.win.redraw = true;
        if (a.hint_until && now >= a.hint_until) {
            a.hint_until = 0;
            a.win.redraw = true;
        }
        if (a.msg[0] && now - a.msg_ms >= 6000) {
            a.msg[0] = 0;
            a.win.redraw = true;
        }
    }
    save_game(&a);                                          /* (the time since the last pair) */
    sprites_free(&a);
    wlwin_destroy(&a.win);
    return 0;
}
