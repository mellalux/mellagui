/*
 * mellagui-mahjong - mahjong solitaire for MellaGUI: take the tiles of the "turtle" away in pairs.
 *
 *   mellagui-mahjong [--seed N] [--size WxH]         a game (the seed names the deal: the same seed is the same game)
 *   mellagui-mahjong --selftest                      the rules without a display
 *   mellagui-mahjong --sheet FILE.ppm [W]            the 42 pictures of the tiles
 *
 * A tile is FREE when nothing lies on it and its left or its right side is open. Click a free tile, then the free tile that matches it (the same
 * picture; any flower takes any flower, any season any season) and both go. Every deal can be finished. Keys: U / Ctrl+Z takes a pair back, H shows a
 * pair, S mixes the tiles that are left (so that they can be finished again), D dims the tiles that are not free, N a new game, Esc lets a tile go,
 * F1 the help, Ctrl+Q quits. Wins and the best time are kept in $XDG_CONFIG_HOME/mellagui/mahjong.conf.
 *
 * $MELLAGUI_MAHJONG_DUMP=FILE writes the state after every paint for the tests; `--setup almost` is a game one pair from won and `--setup stuck`
 * one with no pair free (also for the tests).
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

/* ================================================================ the rules (no display needed) ================================================================ */

#define NT 144                                              /* tiles: and places of the layout */

/* A place: x and y in HALF tiles (a tile covers 2 x 2), z the layer. */
struct place {
    int8_t x, y, z;
};

static struct place g_place[NT];

/* The classic turtle: 87 + 36 + 16 + 4 + 1 places. */
static void layout_turtle(void)
{
    static const int8_t row0[8][2] = { { 1, 12 }, { 3, 10 }, { 2, 11 }, { 1, 12 }, { 1, 12 }, { 2, 11 }, { 3, 10 }, { 1, 12 } };
    int n = 0;
#define PUT(px, py, pz) g_place[n++] = (struct place){ (int8_t)(px), (int8_t)(py), (int8_t)(pz) }
    for (int r = 0; r < 8; r++)
        for (int c = row0[r][0]; c <= row0[r][1]; c++)
            PUT(2 * c, 2 * r, 0);
    PUT(0, 7, 0);                                           /* the head and the tail, half a row down */
    PUT(26, 7, 0);
    PUT(28, 7, 0);
    for (int r = 1; r <= 6; r++)
        for (int c = 4; c <= 9; c++)
            PUT(2 * c, 2 * r, 1);
    for (int r = 2; r <= 5; r++)
        for (int c = 5; c <= 8; c++)
            PUT(2 * c, 2 * r, 2);
    for (int r = 3; r <= 4; r++)
        for (int c = 6; c <= 7; c++)
            PUT(2 * c, 2 * r, 3);
    PUT(13, 7, 4);
#undef PUT
}

struct game {
    uint8_t face[NT];                                       /* the picture of the tile at each place (tileart.h's kinds) */
    uint8_t on[NT];                                         /* it is still there */
    int left;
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

static bool is_free_in(const uint8_t *on, int i)
{
    if (!on[i])
        return false;
    const struct place *p = &g_place[i];
    bool left = false, right = false;
    for (int k = 0; k < NT; k++) {
        if (!on[k] || k == i)
            continue;
        const struct place *q = &g_place[k];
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

static bool is_free(const struct game *g, int i) { return is_free_in(g->on, i); }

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
                if (is_free_in(on, i))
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

static void game_deal(struct game *g, uint32_t seed, int *order)
{
    memset(g, 0, sizeof(*g));
    g->seed = seed;
    g->left = NT;
    for (int i = 0; i < NT; i++) {
        g->face[i] = (uint8_t)(i < 136 ? i % 34 : 34 + (i - 136));      /* four of the 34, one of each flower and season */
        g->on[i] = 1;
    }
    uint32_t s = seed * 2654435761u + 12345u;
    for (int i = 0; i < 8; i++)
        rng_next(&s);
    arrange(g, &s, order);
}

static bool can_take(const struct game *g, int a, int b)
{
    return a != b && a >= 0 && b >= 0 && is_free(g, a) && is_free(g, b) && matches(g->face[a], g->face[b]);
}

static bool game_take(struct game *g, int a, int b)
{
    if (!can_take(g, a, b))
        return false;
    g->on[a] = g->on[b] = 0;
    g->left -= 2;
    g->moves++;
    return true;
}

/* The number of pairs that could be taken now, and (hint) a good one: one that lets the most other tiles free; all four of a picture free is best. */
static int game_pairs(const struct game *g, int *ha, int *hb)
{
    int fr[NT], nf = 0, count = 0, best = -1;
    for (int i = 0; i < NT; i++)
        if (is_free(g, i))
            fr[nf++] = i;
    for (int a = 0; a < nf; a++) {
        for (int b = a + 1; b < nf; b++) {
            if (!matches(g->face[fr[a]], g->face[fr[b]]))
                continue;
            count++;
            if (!ha)
                continue;
            uint8_t on[NT];
            memcpy(on, g->on, sizeof(on));
            on[fr[a]] = on[fr[b]] = 0;
            int score = 0, same = 0;
            for (int i = 0; i < NT; i++)
                score += is_free_in(on, i);
            for (int i = 0; i < nf; i++)
                same += matches(g->face[fr[a]], g->face[fr[i]]);
            score += same == 4 ? 1000 : 0;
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

enum prompt { P_NONE, P_NEW, P_WON, P_STUCK, P_HELP };
enum { B_NEW, B_UNDO, B_HINT, B_SHUFFLE, B_DIM, B_HELP, B_COUNT };
enum { T_BLOCKED, T_HOVER, T_SELECT, T_HINT, T_SHADOW, T_COUNT };

struct stats {
    int played, won, best;                                  /* best time in seconds, 0 = none yet */
    int dim;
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
    int sel;                                                /* the tile chosen, -1 = none */
    enum prompt prompt;
    int pc_hover, pc_down;
    bool timing, won, counted;
    int64_t t0, elapsed_ms;
    int shown_s;
    int hint_a, hint_b;
    int64_t hint_until;
    char msg[160];
    int64_t msg_ms;
    struct stats st;
    /* the pictures, made when first needed at the screen's own pixels */
    uint32_t *face[TA_KINDS], *tint[T_COUNT];
    int sfw, sfh, sd;
    uint32_t settings;                                      /* mellagui_settings_v1: the compositor plays the sounds (`card-sound`) */
};

static const char *g_dump;
static int g_order[NT];                                     /* the draw order of the places: bottom layer first, then from the top left */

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

static void stats_load(struct stats *s)
{
    memset(s, 0, sizeof(*s));
    s->dim = 1;
    char path[PATH_MAX];
    stats_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "played = %d", &v) == 1) s->played = v;
        else if (sscanf(line, "won = %d", &v) == 1) s->won = v;
        else if (sscanf(line, "best = %d", &v) == 1) s->best = v;
        else if (sscanf(line, "dim = %d", &v) == 1) s->dim = v != 0;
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
    fprintf(f, "played = %d\nwon = %d\nbest = %d\ndim = %d\n", s->played, s->won, s->best, s->dim);
    fclose(f);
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
    a->sel = -1;
    a->hint_until = 0;
    a->hint_a = a->hint_b = -1;
}

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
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
        if (!a->st.best || secs < a->st.best)
            a->st.best = secs ? secs : 1;
        stats_save(&a->st);
        open_prompt(a, P_WON);
        sound(a, "win");
    } else if (!game_pairs(&a->g, NULL, NULL)) {
        open_prompt(a, P_STUCK);
        sound(a, "no");
    }
}

static void do_take(struct app *a, int i, int j)
{
    struct game before = a->g;
    if (!game_take(&a->g, i, j))
        return;
    push_undo(a, &before);
    clock_start(a);
    sound(a, "place");
    after_move(a);
}

static void do_undo(struct app *a)
{
    if (a->nundo == 0) {
        say(a, "Nothing to take back");
        return;
    }
    if (a->won) {
        a->won = false;
        a->timing = true;
        a->t0 = now_ms();
    }
    a->prompt = P_NONE;
    a->g = a->undo[--a->nundo];
    clear_marks(a);
    sound(a, "draw");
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
        say(a, "No pair is free: mix the tiles (S) or take pairs back (U)");
    }
    a->win.redraw = true;
}

static void do_shuffle(struct app *a)
{
    if (!a->g.left)
        return;
    struct game before = a->g;
    uint32_t s = a->g.seed * 2654435761u + (uint32_t)(a->g.shuffles + 1) * 7919u + (uint32_t)a->g.left;
    if (!arrange(&a->g, &s, NULL)) {
        say(a, "These tiles cannot be finished however they are mixed: take some pairs back (U)");
        sound(a, "no");
        return;
    }
    a->g.shuffles++;
    push_undo(a, &before);
    clock_start(a);
    clear_marks(a);
    a->prompt = P_NONE;
    sound(a, "shuffle");
    a->win.redraw = true;
}

static void new_game(struct app *a, uint32_t seed)
{
    bool first = a->g.seed == 0;
    game_deal(&a->g, seed, NULL);
    if (!first)
        sound(a, "shuffle");
    a->nundo = 0;
    a->timing = a->won = a->counted = false;
    a->elapsed_ms = 0;
    a->over = -1;
    a->prompt = P_NONE;
    clear_marks(a);
    a->win.redraw = true;
}

static uint32_t fresh_seed(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (uint32_t)(ts.tv_nsec ^ (uint32_t)ts.tv_sec * 2654435761u ^ (uint32_t)getpid() << 7) % 1000000u + 1u;
}

/* ---- the geometry ---- */

struct lay {
    int tw, th, d;                                          /* a tile's face, and its thickness */
    int ox, oy;                                             /* where the place (0, 0) of the bottom layer is */
};

static void layout(const struct app *a, struct lay *L)
{
    int aw = a->win.bw - WLRAIL_W - 24, ah = a->win.bh - STAT_H - 24;
    /* 15 tiles wide and 8 high, plus the thickness of five layers (a tile is 3 : 4, its thickness a sixth of its width) */
    int tw = LM_MIN(aw * 6 / (15 * 6 + 5), ah * 6 / 69);
    tw = LM_CLAMP(tw, 24, 90);
    tw -= tw % 3;
    L->tw = tw;
    L->th = tw * 4 / 3;
    L->d = LM_MAX(4, tw / 6);
    int w = 15 * L->tw + 5 * L->d, h = 8 * L->th + 5 * L->d;
    L->ox = WLRAIL_W + 12 + (aw - w) / 2 + 4 * L->d;
    L->oy = 12 + (ah - h) / 2 + 4 * L->d;
}

static void tile_xy(const struct lay *L, int i, int *x, int *y)
{
    const struct place *p = &g_place[i];
    *x = L->ox + p->x * L->tw / 2 - p->z * L->d;
    *y = L->oy + p->y * L->th / 2 - p->z * L->d;
}

static int cmp_order(const void *a, const void *b)
{
    const struct place *p = &g_place[*(const int *)a], *q = &g_place[*(const int *)b];
    if (p->z != q->z)
        return p->z - q->z;
    if (p->x + p->y != q->x + q->y)                         /* a tile's thickness is covered by its neighbour to the right and below */
        return (p->x + p->y) - (q->x + q->y);
    return p->x - q->x;
}

static void order_init(void)
{
    layout_turtle();
    for (int i = 0; i < NT; i++)
        g_order[i] = i;
    qsort(g_order, NT, sizeof(g_order[0]), cmp_order);
}

/* The topmost tile whose face is under the point, -1 = none. */
static int hit(const struct app *a, double x, double y)
{
    struct lay L;
    layout(a, &L);
    for (int k = NT - 1; k >= 0; k--) {
        int i = g_order[k], tx, ty;
        if (!a->g.on[i])
            continue;
        tile_xy(&L, i, &tx, &ty);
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

static void paint_table(struct app *a)
{
    static const uint32_t tints[T_COUNT] = { 0x5c1a2230u, 0x40fff7c8u, 0x80ffc400u, 0x7a1fd1c1u, 0x55000000u };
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
    for (int k = 0; k < NT; k++) {
        int i = g_order[k], x, y;
        if (!a->g.on[i])
            continue;
        tile_xy(&L, i, &x, &y);
        int kind = a->g.face[i];
        if (!a->face[kind])
            a->face[kind] = tileart_tile(kind, fw, fh, d);
        if (a->tint[T_SHADOW])                              /* the shadow falls on what is lower; a neighbour in the same layer covers it */
            wlwin_blit_px_over(w, x + L.d * 3 / 2, y + L.d * 3 / 2, a->tint[T_SHADOW], fw, fh, fw);
        if (a->face[kind])
            wlwin_blit_px_over(w, x, y, a->face[kind], fw + d, fh + d, fw + d);
        int t = i == a->sel ? T_SELECT : hint && (i == a->hint_a || i == a->hint_b) ? T_HINT : i == a->over ? T_HOVER
                : a->st.dim && !is_free(&a->g, i) ? T_BLOCKED : -1;
        if (t < 0)
            continue;
        if (!a->tint[t])
            a->tint[t] = tileart_tint(fw, fh, tints[t]);
        if (a->tint[t])
            wlwin_blit_px_over(w, x, y, a->tint[t], fw, fh, fw);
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
    snprintf(line, sizeof(line), "Tiles %d   Free pairs %d   Time %s   Game %u", a->g.left, game_pairs(&a->g, NULL, NULL), t, a->g.seed);
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, COL_TEXT, w->bw - WLRAIL_W - 24);
    if (a->st.best)
        fmt_time(a->st.best, best, sizeof(best));
    snprintf(right, sizeof(right), "Won %d of %d   Best %s", a->st.won, a->st.played, best);
    int rw = lm_font_text_width(right);
    if (a->msg[0] && now_ms() - a->msg_ms < 6000)
        wlwin_text(w, WLRAIL_W + 12, y - 22, a->msg, 1, 0xfff3bfu, w->bw - WLRAIL_W - 24);
    if (w->bw - WLRAIL_W - 24 > rw + lm_font_text_width(line) + 20)
        wlwin_text(w, w->bw - rw - 12, y + (STAT_H - LM_FONT_H) / 2, right, 1, COL_DIM, rw);
}

/* ---- the rail ---- */

static void ic_new(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlrail_ic_new(w, cx, cy, c, bg);
}

static void ic_undo(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 4, cy - 5, 9, 2, c);
    wlrail_line(w, cx + 5, cy - 4, cx + 7, cy + 1, 2, c);
    wlrail_line(w, cx + 7, cy + 1, cx + 3, cy + 5, 2, c);
    wlrail_line(w, cx - 4, cy - 4, cx - 1, cy - 8, 2, c);
    wlrail_line(w, cx - 4, cy - 4, cx - 1, cy, 2, c);
}

static void ic_hint(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 5, cy - 8, 10, 10, 5, c);                  /* a bulb */
    wlwin_fill(w, cx - 3, cy + 2, 6, 2, c);
    wlwin_fill(w, cx - 2, cy + 5, 4, 2, c);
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

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "New game  N", "Take a pair back  U", "Show a pair  H", "Mix the tiles  S", "Dim blocked tiles  D", "Help  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_new, ic_undo, ic_hint, ic_shuffle, ic_dim, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_blue, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_blue_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO && a->nundo == 0) || ((i == B_HINT || i == B_SHUFFLE) && a->g.left == 0);
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = idle, .lit = i == B_DIM && a->st.dim, .gap = i == B_UNDO || i == B_DIM, .bottom = i == B_HELP };
    }
}

/* ---- the cards of the questions ---- */

static const char *const HELP_LINES[] = {
    "Take all the tiles away, two matching ones at a time.",
    "A tile is free when nothing lies on it and its left or",
    "its right side is open.",
    "The same pictures match. Any flower takes any flower,",
    "and any season (in a ring) any season.",
    "Click a free tile, then its pair. Esc lets a tile go.",
    "U or Ctrl+Z takes back, H shows a pair, S mixes the",
    "tiles left, D dims the blocked ones, N a new game.",
};

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    *nb = a->prompt == P_HELP ? 1 : a->prompt == P_STUCK ? 3 : 2;
    c->w = LM_MIN(a->prompt == P_HELP ? 540 : 440, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 250 : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    const char *title = a->prompt == P_NEW ? "New game" : a->prompt == P_WON ? "You won!" : a->prompt == P_STUCK ? "No pair is free" : "How to play";
    wlcard_frame(w, &c, c.w, c.h, title, COL_ACCENT, lm_theme.background, lm_theme.text_bright);
    char line[160] = "", line2[120] = "";
    const char *labels[3] = { "Cancel", "OK", "" };
    uint32_t cols[3] = { lm_theme.btn_grey, lm_theme.btn_blue, lm_theme.btn_blue };
    if (a->prompt == P_NEW) {
        snprintf(line, sizeof(line), "Give this game up and deal a new one?");
        labels[1] = "New game";
        cols[1] = lm_theme.btn_green;
    } else if (a->prompt == P_WON) {
        char t[16];
        fmt_time(elapsed_s(a), t, sizeof(t));
        snprintf(line, sizeof(line), "The table is empty in %s.", t);
        snprintf(line2, sizeof(line2), "Won %d of %d games.", a->st.won, a->st.played);
        labels[0] = "Close";
        labels[1] = "New game";
        cols[1] = lm_theme.btn_green;
    } else if (a->prompt == P_STUCK) {
        snprintf(line, sizeof(line), "%d tiles are left.", a->g.left);
        snprintf(line2, sizeof(line2), "Mix them, or take pairs back.");
        labels[0] = "Close";
        labels[1] = "Take back";
        labels[2] = "Mix";
        cols[2] = lm_theme.btn_green;
    } else {
        labels[0] = "Close";
        cols[0] = lm_theme.btn_blue;
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + (int)i * (LM_FONT_H + 4), HELP_LINES[i], 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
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
    if (p == P_HELP || which == 0)
        return;
    if (p == P_STUCK) {
        if (which == 1)
            do_undo(a);
        else
            do_shuffle(a);
        return;
    }
    new_game(a, fresh_seed());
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
    fprintf(f, "state left=%d pairs=%d moves=%d time=%d won=%d seed=%u prompt=%d undo=%d sel=%d dim=%d shuffles=%d played=%d wins=%d\n", a->g.left, pairs, a->g.moves,
            elapsed_s(a), a->won, a->g.seed, (int)a->prompt, a->nundo, a->sel, a->st.dim, a->g.shuffles, a->st.played, a->st.won);
    struct lay L;
    layout(a, &L);
    for (int i = 0; i < NT; i++) {
        if (!a->g.on[i])
            continue;
        int x, y;
        tile_xy(&L, i, &x, &y);
        fprintf(f, "tile %d kind=%d x=%d y=%d w=%d h=%d z=%d free=%d\n", i, a->g.face[i], x, y, L.tw, L.th, g_place[i].z, is_free(&a->g, i));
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
    static const char *const names[B_COUNT] = { "New", "Undo", "Hint", "Shuffle", "Dim", "Help" };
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

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NEW:
        if (a->g.moves > 0 && !a->won)
            open_prompt(a, P_NEW);
        else
            new_game(a, fresh_seed());
        break;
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

static void click_tile(struct app *a, int i)
{
    if (i < 0) {
        a->sel = -1;
    } else if (!is_free(&a->g, i)) {
        say(a, "That tile is not free: it needs nothing on it and an open left or right side");
        sound(a, "no");
    } else if (a->sel == i) {
        a->sel = -1;
    } else if (a->sel >= 0 && can_take(&a->g, a->sel, i)) {
        do_take(a, a->sel, i);
    } else {
        a->sel = i;                                         /* another picture: that one is chosen now */
        a->hint_until = 0;
        sound(a, "draw");
    }
    a->win.redraw = true;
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
        a->over = i >= 0 && is_free(&a->g, i) ? i : -1;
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
    } else if (button == 273) {
        a->sel = -1;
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
            a->prompt = P_NONE;
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_accept(a, a->prompt == P_STUCK ? 2 : 1);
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
    else if (ks == LM_KS_Escape)
        a->sel = -1;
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
    for (int i = 0; i < NT; i++)                            /* no two places overlap in a layer */
        for (int k = i + 1; k < NT; k++)
            CHECK(g_place[i].z != g_place[k].z || abs(g_place[i].x - g_place[k].x) >= 2 || abs(g_place[i].y - g_place[k].y) >= 2, "places %d and %d overlap", i, k);
    for (uint32_t seed = 1; seed <= 200 && bad < 10; seed++) {          /* every deal is the whole set, and the order it was made in finishes it */
        struct game g;
        int order[NT], seen[TA_KINDS] = { 0 };
        game_deal(&g, seed, order);
        for (int i = 0; i < NT; i++)
            seen[g.face[i]]++;
        for (int k = 0; k < TA_KINDS; k++)
            CHECK(seen[k] == (k < 34 ? 4 : 1), "deal %u: kind %d is there %d times", seed, k, seen[k]);
        for (int k = 0; k < NT; k += 2) {
            if (k == 60) {                                  /* mixed in the middle: still finishable, the same pictures */
                uint32_t s = seed + 99;
                int before[36] = { 0 }, after[36] = { 0 }, rest[NT];
                for (int i = 0; i < NT; i++)
                    if (g.on[i])
                        before[group_of(g.face[i])]++;
                CHECK(arrange(&g, &s, rest), "deal %u: the mix failed", seed);
                for (int i = 0; i < NT; i++)
                    if (g.on[i])
                        after[group_of(g.face[i])]++;
                CHECK(!memcmp(before, after, sizeof(before)), "deal %u: the mix changed the pictures", seed);
                memcpy(order + k, rest, (size_t)(NT - k) * sizeof(order[0]));
            }
            CHECK(game_take(&g, order[k], order[k + 1]), "deal %u: pair %d cannot be taken", seed, k / 2);
        }
        CHECK(g.left == 0 && g.moves == NT / 2, "deal %u: %d tiles left", seed, g.left);
    }
    struct game a, b;
    game_deal(&a, 7, NULL);
    game_deal(&b, 7, NULL);
    CHECK(!memcmp(&a, &b, sizeof(a)), "the same seed is not the same deal");
    game_deal(&b, 8, NULL);
    CHECK(memcmp(a.face, b.face, sizeof(a.face)) != 0, "two seeds gave the same deal");
    CHECK(matches(34, 37) && matches(38, 41) && !matches(37, 38) && !matches(0, 1), "what matches what");
    /* free: the ends of a row, not the middle; nothing under another */
    CHECK(is_free(&a, 0) && !is_free(&a, 1) && is_free(&a, 11), "the ends of the first row");
    CHECK(is_free(&a, NT - 1) && !is_free(&a, NT - 2), "the top tile, and the one under it");
    /* one on the other cannot be mixed into a game that ends */
    memset(&a, 0, sizeof(a));
    a.on[NT - 1] = a.on[NT - 2] = 1;
    a.left = 2;
    uint32_t s = 5;
    CHECK(!arrange(&a, &s, NULL) && !game_pairs(&a, NULL, NULL), "a tile on its pair");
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
    order_init();
    uint32_t seed = 0;
    int win_w = 1040, win_h = 740, setup = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && i + 1 < argc)
            return write_sheet(argv[i + 1], i + 2 < argc ? LM_CLAMP(atoi(argv[i + 2]), 30, 400) : 90);
        if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            seed = (uint32_t)strtoul(argv[++i], NULL, 10);
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 300 || win_h < 300) {
                fprintf(stderr, "mellagui-mahjong: --size wants a size like 1040x740\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--setup") && i + 1 < argc && (!strcmp(argv[i + 1], "almost") || !strcmp(argv[i + 1], "stuck"))) {
            setup = !strcmp(argv[++i], "almost") ? 1 : 2;
        } else {
            fprintf(stderr, "usage: mellagui-mahjong [--seed N] [--size WxH] | --selftest | --sheet FILE.ppm [W]\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_MAHJONG_DUMP");
    static struct app a;
    stats_load(&a.st);
    a.hover = a.over = a.sel = a.hint_a = a.hint_b = -1;
    a.pc_hover = a.pc_down = -1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-mahjong", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Mahjong", "mellagui.mahjong", win_w, win_h, 640, 480) < 0)
        return 1;
    new_game(&a, seed ? seed : fresh_seed());
    if (setup) {                                            /* for the tests: a few tiles of the first row only */
        memset(a.g.on, 0, sizeof(a.g.on));
        if (setup == 1) {
            a.g.on[0] = a.g.on[1] = 1;
            a.g.face[0] = a.g.face[1] = 0;
            a.g.left = 2;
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
        int64_t ends[2] = { a.hint_until, a.msg[0] ? a.msg_ms + 6000 : 0 };    /* the hint and the message go away by themselves */
        for (int k = 0; k < 2; k++) {
            if (!ends[k])
                continue;
            int left = (int)LM_MAX(1, ends[k] - now);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        if (!wlwin_step(&a.win, timeout))
            break;
        now = now_ms();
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
    sprites_free(&a);
    wlwin_destroy(&a.win);
    return 0;
}
