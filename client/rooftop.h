#ifndef MELLAGUI_ROOFTOP_H
#define MELLAGUI_ROOFTOP_H

/*
 * The rules of Rooftop Tom (mellagui-rooftop): one screen of roofs and ladders, barrels that roll down from the attic hatches, coins, and a weathervane to
 * reach before the bonus runs out. Values in, values out: no window, no clock. The world is a grid of characters and time goes in ticks: roof_tick() is one.
 * Tom takes a step every ROOF_STEP ticks and the barrels move every ROOF_ROLL, so both move evenly and the barrels are the slower.
 */

#include <stdbool.h>
#include <stdint.h>

#define ROOF_COLS 32
#define ROOF_ROWS 20
#define ROOF_MAX_BARRELS 12
#define ROOF_MAX_HATCHES 4
#define ROOF_LIVES 7                        /* a cat: the user's wish */
#define ROOF_BONUS 3000            /* what a level starts with; 10 go every ROOF_BONUS_TICKS, at 0 a life is lost */
#define ROOF_BONUS_TICKS 5
#define ROOF_STEP 3                /* ticks to a step of Tom; the bonus, the waits and death are counted in steps */
#define ROOF_ACC_STEP 6            /* Tom's speed is a rate per tick that adds up to this for a step: 2 is a step in 3 ticks; the boosts are 3, 4 and 5 (1.5, 2 and 2.5 times) */
#define ROOF_RATE_BASE 2
#define ROOF_BOOST_TICKS 150       /* how long a boost lasts, in ticks (not steps: the bonus and the barrels do not hurry with him) */
#define ROOF_ROLL 4                /* ticks to a move of the barrels */
#define ROOF_DEAD_TICKS 12
#define ROOF_PTS_COIN 100
#define ROOF_PTS_JUMP 200          /* for every barrel jumped over */

/* the characters of a level's text */
enum {
    ROOF_AIR = '.',
    ROOF_TILE = '=',               /* solid */
    ROOF_WALL = '#',               /* solid */
    ROOF_LOOSE = '-',              /* a loose tile: solid until it has been stepped off */
    ROOF_LINE = 'T',               /* a washing line: solid, throws whoever stands on it */
    ROOF_LADDER = 'H',
    ROOF_COIN = '$',
    ROOF_FIRE = '^',               /* a hot chimney pot: touching it costs a life */
    ROOF_DRAIN = 'G',              /* a barrel that gets here is gone */
    ROOF_HATCH = 'V',              /* barrels come out here */
    ROOF_VANE = '&',               /* the weathervane: the way out */
    ROOF_START = 'S',
    ROOF_BOOST = 'F',              /* a speed boost, the small one (1.5 times): whoever gets into the cell steps faster for a while */
    ROOF_BOOST2 = 'D',             /* ... twice as fast: he runs */
    ROOF_BOOST3 = 'Z',             /* ... two and a half times: he sprints */
    ROOF_BLOCK = 'B',              /* a red block: solid until the blue switch is touched; gone then, until the red switch is */
    ROOF_BLUE = 'U',               /* a blue switch: a plate in the cell, not solid; whoever gets into the cell (walking, jumping, falling) takes the red blocks away */
    ROOF_RED = 'R',                /* a red switch: the same, and the red blocks are back */
};

#define ROOF_NAME_MAX 40                        /* bytes, UTF-8 */

struct roof_level {
    char cell[ROOF_ROWS][ROOF_COLS];          /* without the S (air there) */
    int sx, sy;
    int nhatches;
    struct { int8_t x, y; } hatch[ROOF_MAX_HATCHES];
    char name[ROOF_NAME_MAX];                   /* "@name ...", may be empty */
    int every;                                  /* ticks between barrels, "@every N" */
    int max;                                    /* at most so many at once, "@barrels N" */
};

struct roof_barrel {
    bool used;
    int8_t x, y, px, py;            /* now and a tick ago (for the picture) */
    int8_t dir;                     /* -1 / 1 */
    bool falling, climbing;
    bool counted;                   /* this jump has had its points for it */
};

struct roof_keys {
    bool left, right, up, down, jump;
};

enum { ROOF_EV_JUMP = 1, ROOF_EV_COIN = 2, ROOF_EV_OVER_BARREL = 4, ROOF_EV_DIED = 8, ROOF_EV_WON = 16, ROOF_EV_BOUNCE = 32, ROOF_EV_CRUMBLE = 64, ROOF_EV_OVER = 128,
       ROOF_EV_CAUGHT = 256, ROOF_EV_SWITCH = 512, ROOF_EV_BOOST = 1024 };       /* a jump ended by holding on to a ladder: the steering should stop (roof_order's direction is forgotten) */

struct roof_game {
    char cell[ROOF_ROWS][ROOF_COLS];          /* the level as it is now: coins taken, loose tiles gone */
    int x, y, px, py;
    int face;                       /* -1 / 1 */
    int jump, jdir, jkind;          /* the step of the jump being made (0 = none), its direction, 0 a jump or 1 a washing line's throw */
    int lives, score, bonus, ticks;
    bool caught;                    /* the last step was a jump that took hold of a ladder */
    int arc;                        /* which step of a jump the last step was (1..), 0 none: the landing step has jump 0 and this */
    int clock;                      /* roof_tick() calls since Tom was put at the start */
    int dead;                       /* ticks left until Tom is back at the start */
    bool won, over;
    int boost, rate;                /* ticks of speed boost left, and the rate it gives */
    int acc, since;                 /* the steps' running sum, and the ticks since the last step */
    bool off;                       /* the blue switch was touched last: the red blocks are gone */
    struct roof_barrel barrel[ROOF_MAX_BARRELS];
    int wait;                       /* ticks until the next barrel */
    int hatch;                      /* the hatch it comes from */
    uint32_t rng;
    int ev;                         /* ROOF_EV_* since the caller last cleared it */
};

/* Steering as in the old terminal game: a direction is given once and Tom goes on by himself. */
struct roof_pilot {
    int walk;                       /* -1 / 0 / 1: the way he goes along a floor */
    int climb;                      /* -1 up (waits, walking on, for a ladder), 1 down a ladder or else stop, 0 */
    bool jump;                      /* for the next step only */
};

/* Tom's rate this tick, and whether the next tick is a step of his */
static inline int roof_rate(const struct roof_game *g) { return g->boost ? g->rate : ROOF_RATE_BASE; }
static inline bool roof_step_next(const struct roof_game *g) { return g->acc + roof_rate(g) >= ROOF_ACC_STEP; }

void roof_order(struct roof_pilot *p, struct roof_keys pressed);
/* The keys of Tom's next step: call it once a step. */
struct roof_keys roof_steer(const struct roof_game *g, struct roof_pilot *p);

/* Reads ROOF_ROWS lines or fewer (air above them), each ROOF_COLS wide or shorter (air to the right); lines starting with '@' are settings.
 * Returns 0, or -1 with the reason in err. */
int roof_level_parse(struct roof_level *lv, const char *text, char *err, int errn);
/* A new game on a level: full lives, no score. */
void roof_start(struct roof_game *g, const struct roof_level *lv, uint32_t seed);
/* The next level: lives and score come along. */
void roof_next(struct roof_game *g, const struct roof_level *lv);
void roof_tick(struct roof_game *g, const struct roof_level *lv, struct roof_keys k);
/* Only Tom's own move (no barrels, no bonus, no dying): what roof_tick does first, and what roof_reachable searches with. */
void roof_move(struct roof_game *g, struct roof_keys k);
/* Can every coin and the weathervane be got to with no barrels about? (A washing line's throw counts in every direction.) On false, err says what is out of reach. */
bool roof_reachable(const struct roof_level *lv, char *err, int errn);

#endif
