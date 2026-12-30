/* The rules of Nine Lives: see hop.h. */
#include "hop.h"
#include "../src/lang.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define DT (1.0 / HOP_HZ)

const struct hop_king hop_kings[HOP_KINGS] = {
    [HOP_K_RAT] = { 28, 16, 8 },
    [HOP_K_GULL] = { 32, 16, 10 },
    [HOP_K_PIKE] = { 44, 14, 10 },
    [HOP_K_VACUUM] = { 34, 26, 14 },
};

/* under water */
#define SWIM_SLOW 0.68                  /* of the speeds on land */
#define STROKE_V 158.0                  /* a press of the jump key: a stroke upward */
#define G_WATER 300.0
#define SINK_MAX 82.0

/* How Tom moves. Pixels, seconds. */
#define WALK_MAX 92.0
#define RUN_MAX 158.0
#define ACCEL 420.0
#define ACCEL_AIR 330.0
#define FRICTION 520.0
#define FRICTION_AIR 90.0
#define SKID 880.0
#define JUMP_V 292.0
#define JUMP_RUN_BONUS 0.20             /* of the speed along the ground, added to the jump */
#define G_RISE 640.0                    /* going up with the key held */
#define G_CUT 1700.0                    /* going up after the key was let go: a tap is a small hop */
#define G_FALL 1250.0
#define FALL_MAX 340.0
#define COYOTE (HOP_HZ * 9 / 100)       /* 90 ms */
#define BUFFER (HOP_HZ * 12 / 100)      /* 120 ms */
#define NUDGE 5                         /* a head that clips a corner by this much slides past it */
#define DEAD (HOP_HZ * 6 / 5)
#define MOUSE_V 32.0
#define MOUSE_WAKE 300.0                /* a mouse sleeps until Tom comes this near */
#define MOUSE_FLAT (HOP_HZ / 2)         /* how long a stomped one is seen */
#define STOMP_V 195.0                   /* the bounce off a mouse, */
#define STOMP_V_HELD 292.0              /* and with the jump key held */
#define SAFE (HOP_HZ * 3 / 2)           /* nothing hurts this long after a hit took his size */

static int tile_at(const struct hop_level *lv, int tx, int ty)
{
    if (tx < 0 || tx >= lv->cols)
        return HOP_STONE;               /* the level's ends are walls */
    if (ty < 0 || ty >= HOP_ROWS)
        return HOP_AIR;                 /* open above, a pit below */
    return lv->cell[ty][tx];
}

static bool is_box(int t) { return t == HOP_BOX || t == HOP_BOX_COIN || t == HOP_BOX_YARN || t == HOP_BOX_LIFE; }
static bool solid(int t) { return t == HOP_GROUND || t == HOP_BRICK || t == HOP_STONE || is_box(t); }

static int tile_of(double p) { return (int)floor(p / HOP_TILE); }

static bool rect_hits(const struct hop_level *lv, double x, double y, int w, int h)
{
    for (int ty = tile_of(y); ty <= tile_of(y + h - 0.001); ty++)
        for (int tx = tile_of(x); tx <= tile_of(x + w - 0.001); tx++)
            if (solid(tile_at(lv, tx, ty)))
                return true;
    return false;
}

int hop_level_parse(struct hop_level *lv, const char *text, char *err, int errn)
{
    int lines = 0;
    for (const char *p = text; *p; lines++) {
        const char *e = strchr(p, '\n');
        lines -= *p == '@';
        p = e ? e + 1 : p + strlen(p);
    }
    if (lines == 0 || lines > HOP_ROWS) {
        snprintf(err, (size_t)errn, tr("a level has 1 to %d lines, this one has %d"), HOP_ROWS, lines);
        return -1;
    }
    memset(lv, 0, sizeof(*lv));
    memset(lv->cell, HOP_AIR, sizeof(lv->cell));
    lv->sx = -1;
    lv->finish = -1;
    lv->nmice = lv->nfilips = 0;
    lv->water = false;
    lv->world = -1;
    lv->boss_tx = -1;
    int y = HOP_ROWS - lines;
    const char *p = text;
    for (int line = 1; *p; line++, y++) {
        if (*p == '@') {                                    /* a line about the level and not of it */
            static const char *const worlds[] = { "garden", "roofs", "aquarium", "cellar" };
            char word[32];
            if (sscanf(p, "@world %31s", word) == 1)
                for (int i = 0; i < 4; i++)
                    if (!strcmp(word, worlds[i]))
                        lv->world = i;
            if (!strncmp(p, "@water", 6))
                lv->water = true;
            const char *e = strchr(p, '\n');
            p = e ? e + 1 : p + strlen(p);
            y--;
            continue;
        }
        int x = 0;
        for (; *p && *p != '\n'; p++) {
            char c = *p;
            if (c == '\r')
                continue;
            if (x >= HOP_MAX_COLS) {
                snprintf(err, (size_t)errn, tr("line %d is wider than %d tiles"), line, HOP_MAX_COLS);
                return -1;
            }
            switch (c) {
            case ' ': case HOP_AIR: break;
            case 'S': lv->sx = x; lv->sy = y; break;
            case HOP_FINISH: lv->finish = x; lv->cell[y][x] = HOP_FINISH; break;
            case 'm': case 'g': case 'p': case 'd':
                if (lv->nmice == HOP_MAX_MICE) {
                    snprintf(err, (size_t)errn, tr("more than %d enemies"), HOP_MAX_MICE);
                    return -1;
                }
                lv->mouse[lv->nmice].tx = (int16_t)x;
                lv->mouse[lv->nmice].ty = (int16_t)y;
                lv->mouse[lv->nmice++].kind = c == 'g' ? HOP_E_GULL : c == 'p' ? HOP_E_FISH : c == 'd' ? HOP_E_DUST : HOP_E_MOUSE;
                break;
            case HOP_WATER: lv->water = true; break;
            case 'T':
                if (lv->nfilips == HOP_MAX_FILIPS) {
                    snprintf(err, (size_t)errn, tr("more than %d Filips"), HOP_MAX_FILIPS);
                    return -1;
                }
                lv->filip[lv->nfilips].tx = (int16_t)x;
                lv->filip[lv->nfilips++].ty = (int16_t)y;
                break;
            case 'K': case 'G': case 'N': case 'V':
                if (lv->boss_tx >= 0) {
                    snprintf(err, (size_t)errn, tr("there can be one boss (K, G, N or V)"));
                    return -1;
                }
                lv->boss_kind = c == 'G' ? HOP_K_GULL : c == 'N' ? HOP_K_PIKE : c == 'V' ? HOP_K_VACUUM : HOP_K_RAT;
                lv->boss_tx = x;
                lv->boss_ty = y;
                break;
            case HOP_BOX_COIN: case HOP_BOX_YARN: case HOP_BOX_LIFE: case HOP_POST: case HOP_SPIKE:
            case HOP_GROUND: case HOP_BRICK: case HOP_STONE: case HOP_PLANK: case HOP_FISH: case HOP_BOX: lv->cell[y][x] = (uint8_t)c; break;
            default:
                snprintf(err, (size_t)errn, tr("line %d, column %d: '%c' is not a tile (. # B X = ? C Y 9 o ^ ~ m g p d T K G N V P S F)"), line, x + 1, c);
                return -1;
            }
            x++;
        }
        if (*p)
            p++;
        if (x > lv->cols)
            lv->cols = x;
    }
    if (lv->sx < 0) {
        snprintf(err, (size_t)errn, tr("there is no S (where Tom starts)"));
        return -1;
    }
    return 0;
}

static void place(struct hop_game *g, const struct hop_level *lv)
{
    g->nmice = lv->nmice;                               /* the mice, Filip and the King are back where they began */
    for (int i = 0; i < lv->nmice; i++)
        g->mouse[i] = (struct hop_mouse){ .x = (float)(lv->mouse[i].tx * HOP_TILE + (HOP_TILE - HOP_MOUSE_W) / 2),
                                          .y = (float)((lv->mouse[i].ty + 1) * HOP_TILE - HOP_MOUSE_H), .dir = -1, .kind = (int8_t)lv->mouse[i].kind };
    for (int i = 0; i < lv->nmice; i++) {
        g->mouse[i].hx = g->mouse[i].x;
        g->mouse[i].hy = g->mouse[i].y;
    }
    g->nfilips = lv->nfilips;
    for (int i = 0; i < lv->nfilips; i++)
        g->filip[i] = (struct hop_filip){ .x = (float)(lv->filip[i].tx * HOP_TILE), .y = (float)((lv->filip[i].ty + 1) * HOP_TILE - HOP_FILIP_H) };
    g->boss = (struct hop_boss){ 0 };
    if (lv->boss_tx >= 0) {
        const struct hop_king *kg = &hop_kings[lv->boss_kind];
        float by = (float)((lv->boss_ty + 1) * HOP_TILE - kg->h);
        g->boss = (struct hop_boss){ .x = (float)(lv->boss_tx * HOP_TILE), .y = by, .hy = by, .dir = -1, .state = HOP_B_ASLEEP,
                                     .hp = (int8_t)kg->hp, .kind = (int8_t)lv->boss_kind };
    }
    memset(g->item, 0, sizeof(g->item));
    memset(g->ball, 0, sizeof(g->ball));
    g->carry = -1;
    g->big = false;
    g->safe = 0;
    g->hurt = false;
    int sx = g->post_tx >= 0 ? g->post_tx : lv->sx, sy = g->post_tx >= 0 ? g->post_ty : lv->sy;
    g->x = sx * HOP_TILE + (HOP_TILE - HOP_W) / 2;
    g->y = (sy + 1) * HOP_TILE - HOP_H;
    g->vx = g->vy = 0;
    g->face = 1;
    g->ground = g->skid = g->rising = false;
    g->coyote = g->buffer = g->dead = 0;
    g->walked = 0;
}

void hop_reset(struct hop_game *g, const struct hop_level *lv)
{
    memset(g, 0, sizeof(*g));
    g->lives = HOP_LIVES;
    g->post_tx = -1;
    place(g, lv);
}

void hop_next(struct hop_game *g, const struct hop_level *lv)
{
    int lives = g->lives, fish = g->fish, score = g->score, power = g->power;
    hop_reset(g, lv);
    g->lives = lives;
    g->fish = fish;
    g->score = score;
    g->power = power;
}

static void take_fish(struct hop_game *g)
{
    g->score += HOP_PTS_FISH;
    if (++g->fish % HOP_FISH_LIFE == 0 && g->lives < HOP_LIVES) {
        g->lives++;
        g->ev |= HOP_EV_LIFE;
    }
}

static void use(struct hop_game *g, int tx, int ty) { g->used[ty][tx / 64] |= (uint64_t)1 << (tx % 64); }

static void knock(struct hop_game *g, struct hop_mouse *m)
{
    m->state = HOP_M_KNOCKED;
    m->t = 0;
    m->vy = -190;
    g->score += HOP_PTS_MOUSE;
    g->stomps++;
}

/* Tom's head has met the underside of the row ty: the box nearest the middle of his head opens, and a mouse standing on it goes flying */
static void head_hit(struct hop_game *g, const struct hop_level *lv, int ty)
{
    int best = -1;
    double mid = g->x + hop_w(g) / 2.0, far = 1e9;
    for (int tx = tile_of(g->x); tx <= tile_of(g->x + hop_w(g) - 0.001); tx++)
        if (solid(tile_at(lv, tx, ty)) && fabs((tx + 0.5) * HOP_TILE - mid) < far) {
            far = fabs((tx + 0.5) * HOP_TILE - mid);
            best = tx;
        }
    int kind = tile_at(lv, best, ty);
    if (best < 0 || !is_box(kind) || ty < 0 || hop_used(g, best, ty))
        return;
    use(g, best, ty);
    if (kind == HOP_BOX) {
        take_fish(g);
    } else {
        int slot = 0;
        for (int i = 0; i < HOP_MAX_ITEMS; i++)
            if (!g->item[i].kind) {
                slot = i;
                break;
            }
        g->item[slot] = (struct hop_item){ .x = (float)(best * HOP_TILE + 2), .y = (float)(ty * HOP_TILE), .kind = (uint8_t)kind };
    }
    g->bump_tx = best;
    g->bump_ty = ty;
    g->bump_t = 0;
    g->ev |= HOP_EV_BOX;
    for (int i = 0; i < g->nmice; i++) {
        struct hop_mouse *m = &g->mouse[i];
        if (m->state <= HOP_M_WALK && m->x + HOP_MOUSE_W > best * HOP_TILE && m->x < (best + 1) * HOP_TILE && fabs(m->y + HOP_MOUSE_H - ty * HOP_TILE) < 2)
            knock(g, m);
    }
}

static void move_x(struct hop_game *g, const struct hop_level *lv, double dx)
{
    int w = hop_w(g), h = hop_h(g);
    double nx = g->x + dx;
    if (!rect_hits(lv, nx, g->y, w, h)) {
        g->x = nx;
        return;
    }
    if (dx > 0)
        g->x = tile_of(nx + w - 0.001) * HOP_TILE - w;
    else
        g->x = (tile_of(nx) + 1) * HOP_TILE;
    g->vx = 0;
}

/* true when a plank's top lies between the feet before and after a fall */
static bool plank_under(const struct hop_level *lv, double x, int w, double feet0, double feet1, int *top)
{
    for (int ty = tile_of(feet0 - 0.001); ty <= tile_of(feet1); ty++) {
        if (ty * HOP_TILE < feet0 - 0.001 || ty * HOP_TILE > feet1)
            continue;
        for (int tx = tile_of(x); tx <= tile_of(x + w - 0.001); tx++)
            if (tile_at(lv, tx, ty) == HOP_PLANK) {
                *top = ty * HOP_TILE;
                return true;
            }
    }
    return false;
}

static void move_y(struct hop_game *g, const struct hop_level *lv, double dy)
{
    int w = hop_w(g), h = hop_h(g);
    double ny = g->y + dy;
    int top;
    if (dy > 0 && plank_under(lv, g->x, w, g->y + h, ny + h, &top) && !rect_hits(lv, g->x, top - h, w, h)) {
        g->y = top - h;
        g->vy = 0;
        g->ground = true;
        return;
    }
    if (!rect_hits(lv, g->x, ny, w, h)) {
        g->y = ny;
        return;
    }
    if (dy > 0) {
        g->y = tile_of(ny + h - 0.001) * HOP_TILE - h;
        g->ground = true;
    } else {
        for (int n = 1; n <= NUDGE; n++)                /* only a corner is in the way: slide round it */
            for (int s = -1; s <= 1; s += 2)
                if (!rect_hits(lv, g->x + s * n, ny, w, h)) {
                    g->x += s * n;
                    g->y = ny;
                    return;
                }
        head_hit(g, lv, tile_of(ny));
        g->y = (tile_of(ny) + 1) * HOP_TILE;
        g->rising = false;
    }
    g->vy = 0;
}

static double toward(double v, double target, double by)
{
    if (v < target)
        return v + by > target ? target : v + by;
    return v - by < target ? target : v - by;
}

static bool floor_at(const struct hop_level *lv, double x, int ty)
{
    int t = tile_at(lv, tile_of(x), ty);
    return solid(t) || t == HOP_PLANK;
}

static void mouse_step(struct hop_mouse *m, const struct hop_game *g, const struct hop_level *lv)
{
    switch (m->state) {
    case HOP_M_ASLEEP:
        if (fabs(m->x - g->x) < MOUSE_WAKE)
            m->state = HOP_M_WALK;
        return;
    case HOP_M_FLAT:
        if (++m->t >= MOUSE_FLAT)
            m->state = HOP_M_GONE;
        return;
    case HOP_M_KNOCKED:
        m->vy += (float)(G_FALL * DT);
        m->y += (float)(m->vy * DT);
        if (++m->t >= HOP_HZ * 2)
            m->state = HOP_M_GONE;
        return;
    case HOP_M_GONE:
        return;
    default:
        break;
    }
    m->age++;
    if (m->kind == HOP_E_GULL || m->kind == HOP_E_FISH) {      /* to and fro, and up and down a little */
        bool gull = m->kind == HOP_E_GULL;
        double range = gull ? 48 : 64, v = gull ? 46 : 36, nx = m->x + m->dir * v * DT;
        if (fabs(nx - m->hx) > range || rect_hits(lv, nx, m->y, HOP_MOUSE_W, HOP_MOUSE_H))
            m->dir = (int8_t)-m->dir;
        else
            m->x = (float)nx;
        double ny = m->hy + (gull ? 12 : 9) * sin(m->age * DT * (gull ? 3.1 : 2.2));
        if (!rect_hits(lv, m->x, ny, HOP_MOUSE_W, HOP_MOUSE_H))
            m->y = (float)ny;
        return;
    }
    if (m->kind == HOP_E_DUST) {                        /* it hops, a couple of tiles each way */
        double nx = m->x + m->dir * 34 * DT;
        if (m->vy != 0) {
            if (fabs(nx - m->hx) > 40 || rect_hits(lv, nx, m->y, HOP_MOUSE_W, HOP_MOUSE_H))
                m->dir = (int8_t)-m->dir;
            else
                m->x = (float)nx;
        } else if (m->age % HOP_HZ == 0) {
            m->vy = -205;
        }
        if (m->vy == 0)
            return;
        double ny = m->y + m->vy * DT;
        if (!rect_hits(lv, m->x, ny, HOP_MOUSE_W, HOP_MOUSE_H)) {
            m->y = (float)ny;
            m->vy = (float)fmin(m->vy + 900 * DT, FALL_MAX);
        } else {
            if (m->vy > 0) {
                m->y = (float)(tile_of(ny + HOP_MOUSE_H - 0.001) * HOP_TILE - HOP_MOUSE_H);
                m->vy = 0;
            } else {
                m->vy = 1;
            }
        }
        if (m->y > HOP_ROWS * HOP_TILE + 32)
            m->state = HOP_M_GONE;
        return;
    }
    int below = tile_of(m->y + HOP_MOUSE_H + 0.5);
    bool stands = m->vy >= 0 && fabs(m->y + HOP_MOUSE_H - below * HOP_TILE) < 1 && (floor_at(lv, m->x, below) || floor_at(lv, m->x + HOP_MOUSE_W - 0.001, below));
    if (stands) {
        m->y = (float)(below * HOP_TILE - HOP_MOUSE_H);
        m->vy = 0;
        double nx = m->x + m->dir * MOUSE_V * DT, front = m->dir < 0 ? nx : nx + HOP_MOUSE_W - 0.001;
        if (solid(tile_at(lv, tile_of(front), tile_of(m->y + HOP_MOUSE_H - 1))) || !floor_at(lv, front, below))
            m->dir = (int8_t)-m->dir;                   /* a wall, or the end of what it walks on */
        else
            m->x = (float)nx;
    } else {
        m->vy = (float)fmin(m->vy + G_FALL * DT, FALL_MAX);
        double feet0 = m->y + HOP_MOUSE_H, feet1 = feet0 + m->vy * DT;
        int ty = tile_of(feet1);
        if (ty * HOP_TILE >= feet0 - 0.001 && (floor_at(lv, m->x, ty) || floor_at(lv, m->x + HOP_MOUSE_W - 0.001, ty)))
            m->y = (float)(ty * HOP_TILE - HOP_MOUSE_H);
        else
            m->y += (float)(m->vy * DT);
        if (m->y > HOP_ROWS * HOP_TILE + 32)
            m->state = HOP_M_GONE;
    }
}

static void die(struct hop_game *g, bool hurt)
{
    g->dead = DEAD;
    g->hurt = hurt;
    g->lives--;
    g->power = HOP_SMALL;
    if (g->carry >= 0)
        g->filip[g->carry].state = HOP_F_GONE;
    g->carry = -1;
    if (!hurt)
        g->falls++;
    g->ev |= hurt ? HOP_EV_HURT : HOP_EV_FELL;
}

/* something bit him: a big Tom gets small, a small one loses a life */
static void hit(struct hop_game *g)
{
    if (g->safe || g->won || g->dead)
        return;
    if (g->power == HOP_SMALL) {
        die(g, true);
        return;
    }
    g->power = HOP_SMALL;
    if (g->big) {
        g->big = false;
        g->x += (HOP_BIG_W - HOP_W) / 2;
        g->y += HOP_BIG_H - HOP_H;
    }
    g->safe = SAFE;
    g->ev |= HOP_EV_SHRINK;
}

static void grow(struct hop_game *g, const struct hop_level *lv)
{
    if (g->big || g->power == HOP_SMALL)
        return;
    double y = g->y - (HOP_BIG_H - HOP_H);
    static const int try_x[] = { -1, 0, -2, 1, -3 };
    for (size_t i = 0; i < sizeof(try_x) / sizeof(try_x[0]); i++)
        if (!rect_hits(lv, g->x + try_x[i], y, HOP_BIG_W, HOP_BIG_H)) {
            g->x += try_x[i];
            g->y = y;
            g->big = true;
            return;
        }
}

#define LM_HOP_CLAMP(x, a, b) ((x) < (a) ? (a) : (x) > (b) ? (b) : (x))

static bool overlap(double ax, double ay, int aw, int ah, double bx, double by, int bw, int bh)
{
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static void boss_damage(struct hop_game *g, int n)
{
    struct hop_boss *b = &g->boss;
    if (b->state != HOP_B_AWAKE || b->inv)
        return;
    b->hp = (int8_t)(b->hp - n);
    g->ev |= HOP_EV_BOSS;
    if (b->hp <= 0) {
        b->hp = 0;
        b->state = HOP_B_DOWN;
        b->vy = -230;
        b->t = 0;
        g->score += HOP_PTS_BOSS;
    } else {
        b->inv = n > 1 ? HOP_HZ : HOP_HZ / 3;
    }
}

static void boss_step(struct hop_game *g, const struct hop_level *lv)
{
    struct hop_boss *b = &g->boss;
    const struct hop_king *kg = &hop_kings[b->kind];
    switch (b->state) {
    case HOP_B_ASLEEP:
        if (fabs(b->x - g->x) < 210) {
            b->state = HOP_B_AWAKE;
            b->t = 0;
        }
        return;
    case HOP_B_DOWN:
        if (b->t < HOP_HZ * 3) {
            b->t++;
            b->vy += (float)(G_FALL * DT);
            b->y += (float)(b->vy * DT);
        }
        return;
    case HOP_B_AWAKE:
        break;
    default:
        return;
    }
    if (b->inv)
        b->inv--;
    b->t++;
    double mid = b->x + kg->w / 2.0, tom = g->x + hop_w(g) / 2.0;
    int hurt = kg->hp - b->hp;
    double v = 0;
    switch (b->kind) {
    case HOP_K_RAT:
        v = 36 + 6 * hurt;
        break;
    case HOP_K_GULL:
        v = 52 + 4 * hurt;
        break;
    case HOP_K_PIKE:
        v = b->t % 300 >= 230 ? 150 : 38 + 3 * hurt;       /* every couple of seconds he darts */
        break;
    default:
        v = b->t % 480 >= 300 ? 0 : 30 + 2 * hurt;         /* the vacuum stands still while it sucks */
        break;
    }
    if (fabs(tom - mid) > 40 && !(b->kind == HOP_K_PIKE && b->t % 300 >= 230))     /* he turns only when Tom is well past him */
        b->dir = tom < mid ? -1 : 1;
    double nx = b->x + b->dir * v * DT;
    if (!rect_hits(lv, nx, b->y, kg->w, kg->h))
        b->x = (float)nx;
    else
        b->dir = (int8_t)-b->dir;

    if (b->kind == HOP_K_GULL || b->kind == HOP_K_PIKE) {
        double want;
        if (b->kind == HOP_K_GULL) {                    /* high up, and every few seconds down to the roof and up again */
            int c = b->t % 420;
            double dive = c < 250 ? 0 : sin((c - 250) / 170.0 * M_PI);
            want = b->hy - 84 * (1 - dive);
        } else {                                        /* he follows Tom's depth, slowly */
            want = b->y + LM_HOP_CLAMP(g->y - b->y, -34 * DT, 34 * DT);
        }
        if (want < 0)
            want = 0;
        if (!rect_hits(lv, b->x, want, kg->w, kg->h))
            b->y = (float)want;
        return;
    }
    if (b->kind == HOP_K_VACUUM && b->t % 480 >= 300 && !g->dead && !g->won) {
        double pull = (mid < tom ? -52 : 52) * DT, px = g->x + pull;
        if (fabs(tom - mid) < 190 && !rect_hits(lv, px, g->y, hop_w(g), hop_h(g)))
            g->x = px;
    }
    b->vy = (float)fmin(b->vy + G_FALL * DT, FALL_MAX);
    double ny = b->y + b->vy * DT;
    bool stands = false;
    if (!rect_hits(lv, b->x, ny, kg->w, kg->h)) {
        b->y = (float)ny;
    } else {
        if (b->vy > 0) {
            b->y = (float)(tile_of(ny + kg->h - 0.001) * HOP_TILE - kg->h);
            stands = true;
        }
        b->vy = 0;
    }
    if (b->kind == HOP_K_RAT && stands && b->t >= HOP_HZ * 2) {     /* every couple of seconds he leaps */
        b->t = 0;
        b->vy = -300;
    }
}

static void filip_step(struct hop_game *g, const struct hop_level *lv, int i)
{
    struct hop_filip *f = &g->filip[i];
    if (f->state == HOP_F_GONE) {
        if (++f->t >= HOP_HZ * 2)
            *f = (struct hop_filip){ .x = (float)(lv->filip[i].tx * HOP_TILE), .y = (float)((lv->filip[i].ty + 1) * HOP_TILE - HOP_FILIP_H) };
        return;
    }
    if (f->state == HOP_F_CARRIED) {
        f->x = (float)(g->face > 0 ? g->x + hop_w(g) - 5 : g->x + 5 - HOP_FILIP_W);
        f->y = (float)(g->y + hop_h(g) - HOP_FILIP_H - 2);
        return;
    }
    if (f->t > 0)
        f->t--;
    if (f->state == HOP_F_SLIDE) {
        double nx = f->x + f->vx * DT;
        if (rect_hits(lv, nx, f->y, HOP_FILIP_W, HOP_FILIP_H))
            f->vx = -f->vx;
        else
            f->x = (float)nx;
        f->vx = (float)toward(f->vx, 0, 45 * DT);
        if (fabsf(f->vx) < 30) {
            f->vx = 0;
            f->state = HOP_F_REST;
        }
    }
    f->vy = (float)fmin(f->vy + G_FALL * DT, FALL_MAX);
    double feet0 = f->y + HOP_FILIP_H, feet1 = feet0 + f->vy * DT;
    int ty = tile_of(feet1);
    if (ty * HOP_TILE >= feet0 - 0.001 && (floor_at(lv, f->x, ty) || floor_at(lv, f->x + HOP_FILIP_W - 0.001, ty))) {
        f->y = (float)(ty * HOP_TILE - HOP_FILIP_H);
        f->vy = 0;
    } else {
        f->y += (float)(f->vy * DT);
    }
    if (f->y > HOP_ROWS * HOP_TILE + 32) {
        f->state = HOP_F_GONE;
        f->t = 0;
        return;
    }
    if (f->state == HOP_F_SLIDE) {
        for (int k = 0; k < g->nmice; k++) {
            struct hop_mouse *m = &g->mouse[k];
            if (m->state == HOP_M_WALK && overlap(f->x, f->y, HOP_FILIP_W, HOP_FILIP_H, m->x, m->y, HOP_MOUSE_W, HOP_MOUSE_H))
                knock(g, m);
        }
        if (g->boss.state == HOP_B_AWAKE && overlap(f->x, f->y, HOP_FILIP_W, HOP_FILIP_H, g->boss.x, g->boss.y, hop_kings[g->boss.kind].w, hop_kings[g->boss.kind].h)) {
            boss_damage(g, 2);
            f->vx = (float)(f->x < g->boss.x ? -fabsf(f->vx) : fabsf(f->vx));
        }
    }
}

static void balls_step(struct hop_game *g, const struct hop_level *lv)
{
    for (int i = 0; i < HOP_MAX_BALLS; i++) {
        struct hop_ball *b = &g->ball[i];
        if (!b->t)
            continue;
        b->t--;
        b->x += (float)(b->vx * DT);
        if (rect_hits(lv, b->x, b->y, HOP_BALL, HOP_BALL)) {
            b->t = 0;
            continue;
        }
        b->vy = (float)fmin(b->vy + 900 * DT, FALL_MAX);
        double ny = b->y + b->vy * DT;
        int ty = tile_of(ny + HOP_BALL);
        if (rect_hits(lv, b->x, ny, HOP_BALL, HOP_BALL) || (b->vy > 0 && ty * HOP_TILE >= b->y + HOP_BALL - 0.001 && floor_at(lv, b->x + HOP_BALL / 2, ty)))
            b->vy = b->vy > 0 ? -175 : 0;
        else
            b->y = (float)ny;
        if (b->y > HOP_ROWS * HOP_TILE)
            b->t = 0;
        for (int k = 0; k < g->nmice && b->t; k++) {
            struct hop_mouse *m = &g->mouse[k];
            if (m->state == HOP_M_WALK && overlap(b->x, b->y, HOP_BALL, HOP_BALL, m->x, m->y, HOP_MOUSE_W, HOP_MOUSE_H)) {
                knock(g, m);
                b->t = 0;
            }
        }
        if (b->t && g->boss.state == HOP_B_AWAKE && overlap(b->x, b->y, HOP_BALL, HOP_BALL, g->boss.x, g->boss.y, hop_kings[g->boss.kind].w, hop_kings[g->boss.kind].h)) {
            boss_damage(g, 1);
            b->t = 0;
        }
    }
}

/* a thing that has left its box rises for a moment and then comes to Tom */
static void items_step(struct hop_game *g)
{
    for (int i = 0; i < HOP_MAX_ITEMS; i++) {
        struct hop_item *it = &g->item[i];
        if (!it->kind)
            continue;
        if (it->t < HOP_HZ * 10)
            it->t++;
        if (it->t < HOP_HZ / 2) {
            it->y -= (float)(40 * DT);
            continue;
        }
        double dx = g->x + hop_w(g) / 2.0 - (it->x + 6), dy = g->y + hop_h(g) / 2.0 - (it->y + 6), d = hypot(dx, dy);
        if (d > 9) {
            double v = (60 + it->t * 0.6) * DT;
            it->x += (float)(dx / d * v);
            it->y += (float)(dy / d * v);
            continue;
        }
        if (it->kind == HOP_BOX_COIN) {
            if (g->power == HOP_SMALL)
                g->power = HOP_BIG;
        } else if (it->kind == HOP_BOX_YARN) {
            g->power = HOP_YARN;
        } else if (g->lives < HOP_LIVES) {
            g->lives++;
            g->ev |= HOP_EV_LIFE;
        }
        g->score += HOP_PTS_POWER;
        g->ev |= HOP_EV_POWER;
        it->kind = 0;
    }
}

/* what Tom touches where he is now: fish, the checkpoint, Filip, the King and the mice */
static void touch(struct hop_game *g, const struct hop_level *lv, struct hop_keys k)
{
    int w = hop_w(g), h = hop_h(g);
    for (int ty = tile_of(g->y); ty <= tile_of(g->y + h - 0.001); ty++)
        for (int tx = tile_of(g->x); tx <= tile_of(g->x + w - 0.001); tx++)
            if (tile_at(lv, tx, ty) == HOP_FISH && !hop_used(g, tx, ty)) {
                use(g, tx, ty);
                take_fish(g);
                g->ev |= HOP_EV_FISH;
            }
    for (int ty = 0; ty < HOP_ROWS; ty++)               /* a checkpoint counts anywhere in its column: it cannot be jumped over */
        for (int tx = tile_of(g->x); tx <= tile_of(g->x + w - 0.001); tx++)
            if (tile_at(lv, tx, ty) == HOP_POST && tx > g->post_tx) {
                g->post_tx = tx;
                g->post_ty = ty;
                g->ev |= HOP_EV_POST;
            }

    bool falling = g->vy > 0, stomped = false, bitten = false, pricked = false;
    for (int ty = tile_of(g->y); ty <= tile_of(g->y + h - 0.001); ty++)             /* a spike is the lower half of its tile, a little in from the sides */
        for (int tx = tile_of(g->x); tx <= tile_of(g->x + w - 0.001); tx++)
            if (tile_at(lv, tx, ty) == HOP_SPIKE && overlap(g->x, g->y, w, h, tx * HOP_TILE + 3, ty * HOP_TILE + 8, HOP_TILE - 6, 8))
                pricked = true;
    for (int i = 0; i < g->nfilips; i++) {
        struct hop_filip *f = &g->filip[i];
        if ((f->state != HOP_F_REST && f->state != HOP_F_SLIDE) || f->t || !overlap(g->x, g->y, w, h, f->x, f->y, HOP_FILIP_W, HOP_FILIP_H))
            continue;
        if (f->state == HOP_F_SLIDE && falling && g->y + h - f->y < 7) {       /* a paw on his shell stops him */
            f->state = HOP_F_REST;
            f->vx = 0;
            f->t = HOP_HZ / 3;
            stomped = true;
        } else if (k.run && g->carry < 0) {
            f->state = HOP_F_CARRIED;
            f->vx = f->vy = 0;
            g->carry = i;
        } else if (f->state == HOP_F_REST) {
            f->state = HOP_F_SLIDE;
            f->vx = g->x + w / 2.0 < f->x + HOP_FILIP_W / 2.0 ? 190.f : -190.f;
            f->t = HOP_HZ / 3;
            g->ev |= HOP_EV_KICK;
        }
    }
    if (g->carry >= 0) {                                /* Filip in front of him is a shield */
        struct hop_filip *f = &g->filip[g->carry];
        for (int i = 0; i < g->nmice; i++) {
            struct hop_mouse *m = &g->mouse[i];
            if (m->state == HOP_M_WALK && overlap(f->x, f->y, HOP_FILIP_W, HOP_FILIP_H, m->x, m->y, HOP_MOUSE_W, HOP_MOUSE_H))
                knock(g, m);
        }
    }
    for (int i = 0; i < g->nmice; i++) {
        struct hop_mouse *m = &g->mouse[i];
        if (m->state != HOP_M_WALK || !overlap(g->x, g->y, w, h, m->x, m->y, HOP_MOUSE_W, HOP_MOUSE_H))
            continue;
        if (falling && g->y + h - m->y < 7) {
            m->state = HOP_M_FLAT;
            m->t = 0;
            g->score += HOP_PTS_MOUSE;
            g->stomps++;
            stomped = true;
        } else {
            bitten = true;
        }
    }
    struct hop_boss *b = &g->boss;
    if (b->state == HOP_B_AWAKE && overlap(g->x, g->y, w, h, b->x, b->y, hop_kings[b->kind].w, hop_kings[b->kind].h)) {
        if (falling && g->y + h - b->y < 9) {
            boss_damage(g, 2);
            stomped = true;
        } else if (!b->inv) {
            bitten = true;
        }
    }
    if (stomped) {                                      /* two at once are two stomps, and no bite */
        g->vy = k.jump ? -STOMP_V_HELD : -STOMP_V;
        g->rising = k.jump;
        g->ground = false;
        g->coyote = 0;
        g->ev |= HOP_EV_STOMP;
    } else if (bitten && g->vy >= 0) {
        hit(g);
    }
    if (pricked)
        hit(g);
}


void hop_step(struct hop_game *g, const struct hop_level *lv, struct hop_keys k)
{
    bool pressed = k.jump && !g->jump_was, fired = k.fire && !g->fire_was;
    g->jump_was = k.jump;
    g->fire_was = k.fire;
    if (g->won) {                                       /* he comes to rest, the keys do nothing */
        k = (struct hop_keys){ 0 };
        pressed = fired = false;
    }
    if (g->over)
        return;
    if (g->bump_t < HOP_HZ)
        g->bump_t++;
    if (g->dead) {
        if (--g->dead == 0) {
            if (g->lives <= 0) {
                g->over = true;
                g->ev |= HOP_EV_OVER;
            } else {
                place(g, lv);
                g->ev |= HOP_EV_BACK;
            }
        }
        g->steps++;
        return;
    }
    if (g->won)
        g->won_t++;
    else
        g->steps++;
    if (g->safe)
        g->safe--;
    grow(g, lv);
    if (g->carry >= 0 && !k.run) {                      /* Shift let go: Filip is off */
        struct hop_filip *f = &g->filip[g->carry];
        f->state = HOP_F_SLIDE;
        f->vx = (float)(g->face * 190);
        f->t = HOP_HZ / 3;
        if (rect_hits(lv, f->x, f->y, HOP_FILIP_W, HOP_FILIP_H))
            f->x = (float)(g->face > 0 ? g->x + hop_w(g) - HOP_FILIP_W : g->x);
        g->carry = -1;
        g->ev |= HOP_EV_KICK;
    }
    if (fired && g->power == HOP_YARN)
        for (int i = 0; i < HOP_MAX_BALLS; i++)
            if (!g->ball[i].t) {
                g->ball[i] = (struct hop_ball){ .x = (float)(g->x + (hop_w(g) - HOP_BALL) / 2.0), .y = (float)(g->y + 4), .vx = (float)(g->face * 215), .vy = 50, .t = HOP_HZ * 5 / 2 };
                g->ev |= HOP_EV_THROW;
                break;
            }
    for (int i = 0; i < g->nmice; i++)
        mouse_step(&g->mouse[i], g, lv);
    for (int i = 0; i < g->nfilips; i++)
        filip_step(g, lv, i);
    boss_step(g, lv);
    balls_step(g, lv);
    items_step(g);

    int dir = (int)k.right - (int)k.left;
    double max = (k.run ? RUN_MAX : WALK_MAX) * (lv->water ? SWIM_SLOW : 1);
    g->skid = g->ground && dir && g->vx * dir < -20;
    if (dir) {
        double a = g->skid ? SKID : g->ground ? ACCEL : ACCEL_AIR;
        if (g->vx * dir > max)                          /* faster than asked for (Shift was let go): slow down on the ground, keep it in the air */
            g->vx = toward(g->vx, dir * max, (g->ground ? FRICTION : 0) * DT);
        else
            g->vx = toward(g->vx, dir * max, a * DT);
        g->face = dir;                                  /* in the air too: his nose leads the way */
    } else {
        g->vx = toward(g->vx, 0, (g->ground ? FRICTION : FRICTION_AIR) * DT);
    }

    if (pressed)
        g->buffer = BUFFER;
    else if (g->buffer)
        g->buffer--;
    if (g->ground)
        g->coyote = COYOTE;
    else if (g->coyote)
        g->coyote--;
    if (lv->water) {
        if (pressed) {
            g->vy = -STROKE_V;
            g->ground = false;
            g->ev |= HOP_EV_JUMP;
        }
        g->buffer = g->coyote = 0;
        g->rising = false;
    }
    if (g->buffer && g->coyote) {
        g->vy = -(JUMP_V + JUMP_RUN_BONUS * fabs(g->vx));
        g->rising = k.jump;
        g->buffer = g->coyote = 0;
        g->ground = false;
        if (dir)
            g->face = dir;
        g->ev |= HOP_EV_JUMP;
    }
    if (!k.jump || g->vy >= 0)
        g->rising = false;

    double grav = lv->water ? G_WATER : g->vy >= 0 ? G_FALL : g->rising ? G_RISE : G_CUT;
    double fastest = lv->water ? SINK_MAX : FALL_MAX;
    g->vy += grav * DT;
    if (g->vy > fastest)
        g->vy = fastest;

    bool was = g->ground;
    double x0 = g->x;
    move_x(g, lv, g->vx * DT);
    g->ground = false;
    move_y(g, lv, g->vy * DT);
    if (lv->water && g->y < 0) {                        /* the top of the tank */
        g->y = 0;
        if (g->vy < 0)
            g->vy = 0;
    }
    if (g->ground) {
        g->walked += fabs(g->x - x0);
        if (!was)
            g->ev |= HOP_EV_LAND;
    }

    if (g->y > HOP_ROWS * HOP_TILE + 32) {
        die(g, false);
        return;
    }
    touch(g, lv, k);
    bool held = g->boss.state == HOP_B_ASLEEP || g->boss.state == HOP_B_AWAKE;
    if (!g->won && !g->dead && !held && lv->finish >= 0 && g->x + hop_w(g) > lv->finish * HOP_TILE + 6) {
        g->won = true;
        g->score += g->lives * HOP_PTS_LIFE;
        g->ev |= HOP_EV_WON;
    }
}
