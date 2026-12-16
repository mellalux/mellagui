#ifndef MELLAGUI_HOP_H
#define MELLAGUI_HOP_H

/*
 * The rules of Nine Lives (mellagui-hop), a side-on platform game: a level of tiles and Tom's body in it. Values in, values out: no window, no clock and
 * no I/O, so the selftest (and its solver, which copies a whole game to try a move) needs nothing else.
 *
 * Lengths are game pixels (a tile is HOP_TILE of them), y grows down. Time goes in fixed steps of 1 / HOP_HZ seconds: hop_step() is one of them, the
 * window calls it as many times as the clock asks for, so the jump is the same on a slow machine.
 */

#include <stdbool.h>
#include <stdint.h>

#define HOP_TILE 16
#define HOP_ROWS 15
#define HOP_MAX_COLS 512
#define HOP_HZ 120
#define HOP_MAX_MICE 128
#define HOP_LIVES 9
#define HOP_FISH_LIFE 50        /* this many fish give a lost life back */

/* a mouse's box */
#define HOP_MOUSE_W 12
#define HOP_MOUSE_H 9

/* what things are worth */
#define HOP_PTS_FISH 100
#define HOP_PTS_MOUSE 200
#define HOP_PTS_LIFE 500        /* for every life left at the flag */

/* Tom's box, small and grown */
#define HOP_W 10
#define HOP_H 15
#define HOP_BIG_W 12
#define HOP_BIG_H 24
enum { HOP_SMALL, HOP_BIG, HOP_YARN };         /* what he is; HOP_YARN is big and throws balls of yarn */

#define HOP_MAX_FILIPS 8
#define HOP_FILIP_W 16
#define HOP_FILIP_H 10
#define HOP_MAX_ITEMS 4
#define HOP_MAX_BALLS 2
#define HOP_BALL 6
#define HOP_PTS_POWER 500
#define HOP_PTS_BOSS 2000

/* what a level is made of; the same characters as in the text of a level */
enum {
    HOP_AIR = '.',
    HOP_GROUND = '#',           /* earth with grass on top */
    HOP_BRICK = 'B',
    HOP_STONE = 'X',
    HOP_PLANK = '=',            /* solid only from above: jumped through from below */
    HOP_FINISH = 'F',           /* reaching its column ends the level */
    HOP_FISH = 'o',             /* taken by touching it */
    HOP_BOX = '?',              /* a cardboard box: solid, gives a fish when hit from below */
    HOP_BOX_COIN = 'C',         /* a box with the cat coin that makes Tom big, */
    HOP_BOX_YARN = 'Y',         /* with a ball of yarn (he throws them), */
    HOP_BOX_LIFE = '9',         /* with a life */
    HOP_POST = 'P',             /* a checkpoint: once touched, a lost life starts from here */
    HOP_SPIKE = '^',            /* bites what touches it: a sea urchin, a mousetrap */
    HOP_WATER = '~',            /* one anywhere and the whole level is under water */
};

struct hop_level {
    int cols;
    int sx, sy;                 /* the tile Tom starts in */
    int finish;                 /* the column of the F, -1 = none */
    uint8_t cell[HOP_ROWS][HOP_MAX_COLS];
    int nmice;                  /* the m's of the text */
    struct { int16_t tx, ty; uint8_t kind; } mouse[HOP_MAX_MICE];
    int nfilips;                /* the T's */
    struct { int16_t tx, ty; } filip[HOP_MAX_FILIPS];
    int boss_tx, boss_ty, boss_kind;    /* K, G, N or V; boss_tx -1 = none; the flag cannot be taken while he stands */
    bool water;
    int world;                  /* how it looks, from an "@world" line: 0..3 garden, roofs, aquarium, cellar; -1 = not said */
};

/* the small enemies, all in one list (the list is called the mice after the first of them): m, g, p, d */
enum { HOP_E_MOUSE, HOP_E_GULL, HOP_E_FISH, HOP_E_DUST };

enum { HOP_M_ASLEEP, HOP_M_WALK, HOP_M_FLAT, HOP_M_KNOCKED, HOP_M_GONE };

struct hop_mouse {
    float x, y, vy;
    float hx, hy;               /* where it began: a gull and a fish go to and fro round it */
    int32_t age;                /* steps it has been awake */
    int8_t dir, state, kind;
    int16_t t;                  /* steps in this state (flat, knocked) */
};

enum { HOP_F_REST, HOP_F_CARRIED, HOP_F_SLIDE, HOP_F_GONE };

struct hop_filip {
    float x, y, vx, vy;
    int8_t state;
    int16_t t;                  /* steps in which Tom does not touch him again / until he is back */
};

struct hop_item {
    float x, y;
    int16_t t;                  /* steps since it left its box */
    uint8_t kind;               /* the box it came from, 0 = no item */
};

struct hop_ball {
    float x, y, vx, vy;
    int16_t t;                  /* steps it still lives, 0 = no ball */
};

enum { HOP_B_NONE, HOP_B_ASLEEP, HOP_B_AWAKE, HOP_B_DOWN };

enum { HOP_K_RAT, HOP_K_GULL, HOP_K_PIKE, HOP_K_VACUUM, HOP_KINGS };

struct hop_king { int w, h, hp; };
extern const struct hop_king hop_kings[HOP_KINGS];

struct hop_boss {
    float x, y, vy;
    float hy;                   /* the height he began at */
    int8_t dir, state, hp, kind;
    int16_t inv, t;
};

struct hop_keys {
    bool left, right, run, jump, fire;
};

enum { HOP_EV_JUMP = 1, HOP_EV_LAND = 2, HOP_EV_FELL = 4, HOP_EV_WON = 8, HOP_EV_BACK = 16, HOP_EV_FISH = 32, HOP_EV_BOX = 64, HOP_EV_STOMP = 128, HOP_EV_HURT = 256, HOP_EV_OVER = 512, HOP_EV_LIFE = 1024, HOP_EV_POWER = 2048, HOP_EV_SHRINK = 4096, HOP_EV_POST = 8192, HOP_EV_KICK = 16384, HOP_EV_THROW = 32768, HOP_EV_BOSS = 65536 };

struct hop_game {
    double x, y;                /* the top left corner of Tom's box */
    double vx, vy;
    int face;                   /* -1 left, 1 right */
    bool ground, skid;
    bool rising;                /* going up from a jump whose key is still held: the light gravity */
    bool jump_was;              /* the jump key in the step before */
    int coyote, buffer;         /* steps left in which a jump is still allowed after an edge / a press is still remembered */
    int dead;                   /* steps left until Tom is put back at the start, 0 = alive */
    bool won;
    int falls;                  /* lives lost to pits */
    int lives, fish, score, stomps;
    bool over;                  /* the ninth life is gone */
    bool hurt;                  /* this death is a mouse's doing (a pit otherwise): he is seen tumbling */
    int won_t;                  /* steps since the flag */
    int bump_tx, bump_ty, bump_t;   /* the box hit last and the steps since, for the picture */
    uint64_t used[HOP_ROWS][HOP_MAX_COLS / 64];   /* fish taken and boxes opened, a bit per tile */
    int nmice;
    struct hop_mouse mouse[HOP_MAX_MICE];
    int power;                  /* HOP_SMALL / HOP_BIG / HOP_YARN: what he is to be */
    bool big;                   /* the big box is his now (growing waits until there is room) */
    int safe;                   /* steps in which nothing hurts him, after a hit */
    bool fire_was;
    int post_tx, post_ty;       /* the checkpoint reached, -1 = none */
    int carry;                  /* the Filip in his paws, -1 = none */
    int nfilips;
    struct hop_filip filip[HOP_MAX_FILIPS];
    struct hop_item item[HOP_MAX_ITEMS];
    struct hop_ball ball[HOP_MAX_BALLS];
    struct hop_boss boss;
    int64_t steps;              /* steps of play (stops at the finish) */
    double walked;              /* pixels run on the ground, for the legs */
    int ev;                     /* HOP_EV_* since the window last looked */
};

/* Reads a level from text: up to HOP_ROWS lines (fewer: air above them), 'S' is the start. Returns 0, or -1 with the reason in err. */
int hop_level_parse(struct hop_level *lv, const char *text, char *err, int errn);
void hop_reset(struct hop_game *g, const struct hop_level *lv);
/* The next level: lives, fish, score and what Tom is come along, the rest is new. */
void hop_next(struct hop_game *g, const struct hop_level *lv);
static inline int hop_w(const struct hop_game *g) { return g->big ? HOP_BIG_W : HOP_W; }
static inline int hop_h(const struct hop_game *g) { return g->big ? HOP_BIG_H : HOP_H; }
static inline bool hop_used(const struct hop_game *g, int tx, int ty) { return g->used[ty][tx / 64] >> (tx % 64) & 1; }
void hop_step(struct hop_game *g, const struct hop_level *lv, struct hop_keys k);

#endif
