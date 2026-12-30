#include "rooftop.h"
#include "../src/lang.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* a jump is a fixed row of steps: (steps along the jump's direction, steps down) */
static const int8_t ARC_JUMP[][2] = { { 1, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 }, { 1, 1 } };
static const int8_t ARC_LINE[][2] = { { 1, -1 }, { 0, -1 }, { 1, -1 }, { 1, 0 }, { 1, 1 } };

#define ARC_N 5

int roof_level_parse(struct roof_level *lv, const char *text, char *err, int errn)
{
    memset(lv, 0, sizeof(*lv));
    memset(lv->cell, ROOF_AIR, sizeof(lv->cell));
    lv->every = 24;
    lv->max = 5;
    const char *line[ROOF_ROWS];
    int len[ROOF_ROWS], n = 0;
    for (const char *s = text; *s;) {
        int l = (int)strcspn(s, "\n");
        if (*s == '@') {
            int v;
            if (l >= 6 && !strncmp(s, "@name ", 6) && l - 6 < ROOF_NAME_MAX)
                snprintf(lv->name, sizeof(lv->name), "%.*s", l - 6 - (s[l - 1] == '\r'), s + 6);
            else if (sscanf(s, "@every %d", &v) == 1 && v >= 4 && v <= 1000)
                lv->every = v;
            else if (sscanf(s, "@barrels %d", &v) == 1 && v >= 0 && v <= ROOF_MAX_BARRELS)
                lv->max = v;
            else
                return snprintf(err, (size_t)errn, tr("unknown setting: %.*s"), l, s), -1;
        } else {
            if (n == ROOF_ROWS)
                return snprintf(err, (size_t)errn, tr("more than %d rows"), ROOF_ROWS), -1;
            if (l && s[l - 1] == '\r')
                l--;
            if (l > ROOF_COLS)
                return snprintf(err, (size_t)errn, tr("row %d is wider than %d"), n + 1, ROOF_COLS), -1;
            line[n] = s;
            len[n++] = l;
        }
        s += strcspn(s, "\n");
        if (*s)
            s++;
    }
    int starts = 0, vanes = 0;
    for (int i = 0; i < n; i++) {
        int y = ROOF_ROWS - n + i;
        for (int x = 0; x < len[i]; x++) {
            char c = line[i][x] == ' ' ? ROOF_AIR : line[i][x];
            if (!c || !strchr(".=#-TH$^GV&SBURFDZ", c))
                return snprintf(err, (size_t)errn, tr("row %d has the unknown character '%c'"), i + 1, c), -1;
            if (c == ROOF_START) {
                lv->sx = x;
                lv->sy = y;
                starts++;
                c = ROOF_AIR;
            }
            vanes += c == ROOF_VANE;
            if (c == ROOF_HATCH) {
                if (lv->nhatches == ROOF_MAX_HATCHES)
                    return snprintf(err, (size_t)errn, tr("more than %d hatches"), ROOF_MAX_HATCHES), -1;
                lv->hatch[lv->nhatches].x = (int8_t)x;
                lv->hatch[lv->nhatches++].y = (int8_t)y;
            }
            lv->cell[y][x] = c;
        }
    }
    if (starts != 1 || !vanes)
        return snprintf(err, (size_t)errn, tr("a level needs one S and a &")), -1;
    return 0;
}

static char at(const struct roof_game *g, int x, int y)
{
    if (x < 0 || x >= ROOF_COLS)
        return ROOF_WALL;                                  /* the edges of the screen */
    if (y < 0)
        return ROOF_WALL;                                  /* and so is the top: a jump does not leave it */
    if (y >= ROOF_ROWS)
        return ROOF_AIR;                                   /* below the picture is the street */
    return g->cell[y][x];
}

static bool solid_char(char c) { return c == ROOF_TILE || c == ROOF_WALL || c == ROOF_LOOSE || c == ROOF_LINE; }
static bool solid(const struct roof_game *g, int x, int y)
{
    char c = at(g, x, y);
    return solid_char(c) || (c == ROOF_BLOCK && !g->off);
}

static bool supported(const struct roof_game *g, int x, int y)
{
    return at(g, x, y) == ROOF_LADDER || solid(g, x, y + 1) || at(g, x, y + 1) == ROOF_LADDER;
}

static uint32_t rnd(struct roof_game *g)
{
    g->rng ^= g->rng << 13;
    g->rng ^= g->rng >> 17;
    g->rng ^= g->rng << 5;
    return g->rng;
}

/* back to the start of the level (a new life, a new level) */
static void place(struct roof_game *g, const struct roof_level *lv)
{
    g->x = g->px = lv->sx;
    g->y = g->py = lv->sy;
    g->face = 1;
    g->jump = g->jdir = g->jkind = 0;
    g->dead = 0;
    g->off = false;
    g->boost = g->acc = g->since = 0;
    g->won = false;
    memset(g->barrel, 0, sizeof(g->barrel));
    g->wait = 8;
    g->hatch = 0;
    g->bonus = ROOF_BONUS;
    g->ticks = 0;
    g->clock = 0;
}

void roof_start(struct roof_game *g, const struct roof_level *lv, uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    memcpy(g->cell, lv->cell, sizeof(g->cell));
    g->lives = ROOF_LIVES;
    g->rng = seed ? seed : 1;
    place(g, lv);
}

void roof_next(struct roof_game *g, const struct roof_level *lv)
{
    memcpy(g->cell, lv->cell, sizeof(g->cell));
    place(g, lv);
}

/* one step of the jump; it ends itself when it lands or cannot go on */
static void jump_step(struct roof_game *g)
{
    g->arc = g->jump;
    const int8_t(*arc)[2] = g->jkind ? ARC_LINE : ARC_JUMP;
    int dx = arc[g->jump - 1][0] * g->jdir, dy = arc[g->jump - 1][1];
    int nx = g->x + dx, ny = g->y + dy;
    if (solid(g, nx, ny)) {
        if (dx && !solid(g, g->x, ny)) {                    /* a wall ahead: straight up or down it */
            nx = g->x;
            g->jdir = 0;
        } else if (dy && !solid(g, nx, g->y)) {             /* a floor or a ceiling: on along it, the jump is over */
            ny = g->y;
            g->x = nx;
            g->jump = 0;
            return;
        } else {
            g->jump = 0;
            return;
        }
    }
    g->x = nx;
    g->y = ny;
    if (at(g, nx, ny) == ROOF_LADDER) {                    /* a jump into a ladder ends on it */
        g->jump = 0;
        g->caught = true;
        g->ev |= ROOF_EV_CAUGHT;
    } else if (g->jump == ARC_N || (dy > 0 && supported(g, g->x, g->y)))
        g->jump = 0;
    else
        g->jump++;
}

void roof_move(struct roof_game *g, struct roof_keys k)
{
    int dir = (k.right ? 1 : 0) - (k.left ? 1 : 0);
    int ox = g->x, oy = g->y;
    g->px = ox;
    g->py = oy;
    g->caught = false;
    g->arc = 0;
    if (dir && !g->jump)
        g->face = dir;
    if (g->jump) {
        if (dir && !g->jkind)                               /* steered in the air too: a jump straight up can be turned either way (a washing
                                                             * line's throw cannot) */
            g->jdir = g->face = dir;
        jump_step(g);
    } else if (!supported(g, g->x, g->y)) {
        g->y++;                                             /* falling, straight down */
    } else if (at(g, g->x, g->y + 1) == ROOF_LINE) {
        g->jkind = 1;
        g->jdir = (int)(rnd(g) % 3) - 1;
        if (g->jdir)
            g->face = g->jdir;
        g->jump = 1;
        g->ev |= ROOF_EV_BOUNCE;
        jump_step(g);
    } else if (k.jump && (solid(g, g->x, g->y + 1) || (at(g, g->x, g->y) != ROOF_LADDER && at(g, g->x, g->y + 1) == ROOF_LADDER)) &&
               !solid(g, g->x, g->y - 1)) {                /* from a floor or from the top of a ladder, not half way up one */
        g->jkind = 0;
        g->jdir = dir;
        g->jump = 1;
        g->ev |= ROOF_EV_JUMP;
        jump_step(g);
    } else if (k.up && at(g, g->x, g->y) == ROOF_LADDER && !solid(g, g->x, g->y - 1)) {
        g->y--;
    } else if (k.down && at(g, g->x, g->y + 1) == ROOF_LADDER) {
        g->y++;
    } else if (dir && !solid(g, g->x + dir, g->y)) {
        g->x += dir;
    }
    char here = at(g, g->x, g->y);                          /* a switch is a plate in the cell: any way into it presses it */
    if ((here == ROOF_BLUE && !g->off) || (here == ROOF_RED && g->off)) {
        g->off = here == ROOF_BLUE;
        g->ev |= ROOF_EV_SWITCH;
    }
    /* a loose tile goes when it is stepped off sideways or jumped from */
    if ((g->x != ox || g->y < oy) && at(g, ox, oy + 1) == ROOF_LOOSE) {
        g->cell[oy + 1][ox] = ROOF_AIR;
        g->ev |= ROOF_EV_CRUMBLE;
    }
}

void roof_order(struct roof_pilot *p, struct roof_keys k)
{
    if (k.left || k.right) {
        p->walk = k.right ? 1 : -1;
        p->climb = 0;
    }
    if (k.up)
        p->climb = -1;
    if (k.down)
        p->climb = 1;
    if (k.jump)
        p->jump = true;
}

struct roof_keys roof_steer(const struct roof_game *g, struct roof_pilot *p)
{
    struct roof_keys k = { .jump = p->jump };
    p->jump = false;
    if (p->climb > 0) {
        if (at(g, g->x, g->y + 1) == ROOF_LADDER)
            k.down = true;
        else
            p->climb = 0;                                   /* no way down: stop */
        p->walk = 0;
    } else if (p->climb < 0) {
        if (at(g, g->x, g->y) == ROOF_LADDER && !solid(g, g->x, g->y - 1)) {
            k.up = true;
            p->walk = 0;
        } else if (!p->walk) {
            p->climb = 0;                                   /* at the top */
        }
    }
    k.left = p->walk < 0;
    k.right = p->walk > 0;
    return k;
}

static void die(struct roof_game *g)
{
    g->dead = ROOF_DEAD_TICKS;
    g->boost = 0;
    g->jump = 0;
    g->lives--;
    g->ev |= ROOF_EV_DIED;
    /* everything stands still for the scuffle: without this the picture would play each one's last move over and over */
    g->px = g->x;
    g->py = g->y;
    for (int i = 0; i < ROOF_MAX_BARRELS; i++) {
        g->barrel[i].px = g->barrel[i].x;
        g->barrel[i].py = g->barrel[i].y;
    }
}

static void spawn(struct roof_game *g, const struct roof_level *lv)
{
    if (!lv->nhatches || --g->wait > 0)
        return;
    g->wait = lv->every - (int)(rnd(g) % (uint32_t)(lv->every / 4 + 1));
    int live = 0;
    for (int i = 0; i < ROOF_MAX_BARRELS; i++)
        live += g->barrel[i].used;
    if (live >= lv->max)
        return;
    for (int i = 0; i < ROOF_MAX_BARRELS; i++) {
        struct roof_barrel *b = &g->barrel[i];
        if (b->used)
            continue;
        int h = g->hatch++ % lv->nhatches;
        *b = (struct roof_barrel){ .used = true, .x = lv->hatch[h].x, .y = lv->hatch[h].y, .px = lv->hatch[h].x, .py = lv->hatch[h].y,
                                    .dir = rnd(g) & 1 ? 1 : -1, .falling = true };
        return;
    }
}

static void barrel_move(struct roof_game *g, struct roof_barrel *b)
{
    b->px = b->x;
    b->py = b->y;
    if (at(g, b->x, b->y) == ROOF_DRAIN) {
        b->used = false;
        return;
    }
    bool floor = solid(g, b->x, b->y + 1);
    if (b->climbing) {
        if (!floor) {
            b->y++;
        } else {
            b->climbing = false;
            b->dir = rnd(g) & 1 ? 1 : -1;
        }
    } else if (!floor && at(g, b->x, b->y + 1) != ROOF_LADDER) {
        b->falling = true;
        b->y++;
    } else {
        if (b->falling) {
            b->falling = false;
            b->dir = rnd(g) & 1 ? 1 : -1;
        }
        if (at(g, b->x, b->y + 1) == ROOF_LADDER && (rnd(g) & 1)) {
            b->climbing = true;                             /* down the ladder */
            b->y++;
        } else {
            if (solid(g, b->x + b->dir, b->y))
                b->dir = (int8_t)-b->dir;
            if (!solid(g, b->x + b->dir, b->y))
                b->x = (int8_t)(b->x + b->dir);
        }
    }
    if (b->y >= ROOF_ROWS)
        b->used = false;
}

static bool hit(const struct roof_game *g)
{
    for (int i = 0; i < ROOF_MAX_BARRELS; i++) {
        const struct roof_barrel *b = &g->barrel[i];
        if (b->used && b->x == g->x && b->y == g->y)        /* they move one after the other: none passes through him */
            return true;
    }
    return false;
}

/* points for the barrels he is in the air over */
static void jumped_over(struct roof_game *g)
{
    for (int i = 0; i < ROOF_MAX_BARRELS; i++) {
        struct roof_barrel *b = &g->barrel[i];
        if (!g->jump)
            b->counted = false;
        else if (b->used && !b->counted && b->x == g->x && (b->y == g->y + 1 || b->y == g->y + 2) && !solid(g, g->x, g->y + 1)) {
            b->counted = true;
            g->score += ROOF_PTS_JUMP;
            g->ev |= ROOF_EV_OVER_BARREL;
        }
    }
}

/* a step of Tom and what goes with it */
static void step(struct roof_game *g, const struct roof_level *lv, struct roof_keys k)
{
    if (g->dead) {
        g->px = g->x;
        g->py = g->y;
        if (--g->dead == 0) {
            if (g->lives <= 0) {
                g->over = true;
                g->ev |= ROOF_EV_OVER;
            } else {
                place(g, lv);
            }
        }
        return;
    }
    g->ticks++;
    roof_move(g, k);
    if (g->y >= ROOF_ROWS || at(g, g->x, g->y) == ROOF_FIRE || hit(g)) {
        die(g);
        return;
    }
    jumped_over(g);
    if (at(g, g->x, g->y) == ROOF_COIN) {
        g->cell[g->y][g->x] = ROOF_AIR;
        g->score += ROOF_PTS_COIN;
        g->ev |= ROOF_EV_COIN;
    }
    char boost = at(g, g->x, g->y);
    if (boost == ROOF_BOOST || boost == ROOF_BOOST2 || boost == ROOF_BOOST3) {
        g->cell[g->y][g->x] = ROOF_AIR;
        g->rate = boost == ROOF_BOOST ? 3 : boost == ROOF_BOOST2 ? 4 : 5;
        g->boost = ROOF_BOOST_TICKS;
        g->ev |= ROOF_EV_BOOST;
    }
    if (at(g, g->x, g->y) == ROOF_VANE) {
        g->won = true;
        g->score += g->bonus;
        g->ev |= ROOF_EV_WON;
        return;
    }
}

/* the bonus runs by the clock, so that a boost does not eat it */
static void bonus_tick(struct roof_game *g)
{
    g->bonus -= 10;
    if (g->bonus <= 0) {
        g->bonus = 0;
        die(g);
    }
}

void roof_tick(struct roof_game *g, const struct roof_level *lv, struct roof_keys k)
{
    if (g->over || g->won)
        return;
    g->clock++;
    g->acc += roof_rate(g);
    g->since++;
    if (g->boost)
        g->boost--;
    if (g->acc >= ROOF_ACC_STEP) {
        g->acc -= ROOF_ACC_STEP;
        g->since = 0;
        step(g, lv, k);
    }
    if (!g->dead && !g->won && !g->over && g->clock % ROOF_STEP == 0) {      /* the barrels' coming does not hurry with a boost */
        spawn(g, lv);
        if (hit(g))
            die(g);
    }
    if (!g->dead && !g->won && g->clock % (ROOF_STEP * ROOF_BONUS_TICKS) == 0)
        bonus_tick(g);
    if (g->dead || g->won || g->over || g->clock == 0 || g->clock % ROOF_ROLL)
        return;                                             /* (clock 0: he has just been put back) */
    for (int i = 0; i < ROOF_MAX_BARRELS; i++)
        if (g->barrel[i].used)
            barrel_move(g, &g->barrel[i]);
    if (hit(g)) {
        die(g);
        return;
    }
    jumped_over(g);
}

/* ---- the search: every place and state of a jump Tom can get into ---- */

#define NSTATE (ROOF_COLS * ROOF_ROWS * (ARC_N + 1) * 3 * 2 * 2)

static int state_of(const struct roof_game *g)
{
    int j = g->jump, d = j ? g->jdir + 1 : 0, k = j ? g->jkind : 0;
    return ((((g->y * ROOF_COLS + g->x) * (ARC_N + 1) + j) * 3 + d) * 2 + k) * 2 + g->off;
}

bool roof_reachable(const struct roof_level *lv, char *err, int errn)
{
    uint8_t *seen = calloc(NSTATE, 1);
    int *queue = malloc(NSTATE * sizeof(*queue));
    bool got[ROOF_ROWS][ROOF_COLS];
    memset(got, 0, sizeof(got));
    bool ok = seen && queue;
    if (ok) {
        static struct roof_game base, g;
        roof_start(&base, lv, 1);
        int head = 0, tail = 0;
        queue[tail++] = state_of(&base);
        seen[queue[0]] = 1;
        while (head < tail) {
            int s = queue[head++];
            int off = s % 2;
            s /= 2;
            int kind = s % 2, d = s / 2 % 3, j = s / 6 % (ARC_N + 1), cell = s / (6 * (ARC_N + 1));
            int x = cell % ROOF_COLS, y = cell / ROOF_COLS;
            got[y][x] = true;
            for (int in = 0; in < 18; in++) {           /* left / none / right, up / none / down, jump or not */
                g = base;
                g.x = x;
                g.y = y;
                g.jump = j;
                g.jdir = j ? d - 1 : 0;
                g.jkind = j ? kind : 0;
                g.off = off;
                g.rng = (uint32_t)(in * 2654435761u + 1);
                struct roof_keys k = { .left = in % 3 == 0, .right = in % 3 == 2, .up = in / 3 % 3 == 0, .down = in / 3 % 3 == 2, .jump = in >= 9 };
                /* standing on a washing line: take each of its three throws */
                if (!j && at(&g, x, y + 1) == ROOF_LINE && at(&g, x, y) != ROOF_LADDER) {
                    g.jump = 1;
                    g.jkind = 1;
                    g.jdir = in % 3 - 1;
                }
                roof_move(&g, k);
                if (g.y >= ROOF_ROWS || at(&g, g.x, g.y) == ROOF_FIRE)
                    continue;
                int t = state_of(&g);
                if (!seen[t]) {
                    seen[t] = 1;
                    queue[tail++] = t;
                }
            }
        }
        for (int y = 0; y < ROOF_ROWS && ok; y++) {
            for (int x = 0; x < ROOF_COLS && ok; x++) {
                if ((lv->cell[y][x] == ROOF_COIN || lv->cell[y][x] == ROOF_VANE) && !got[y][x]) {
                    snprintf(err, (size_t)errn, tr("the %c in column %d, row %d is out of reach"), lv->cell[y][x], x + 1, y + 1);
                    ok = false;
                }
            }
        }
    } else {
        snprintf(err, (size_t)errn, tr("out of memory"));
    }
    free(seen);
    free(queue);
    return ok;
}
