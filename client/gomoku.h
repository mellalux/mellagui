/* gomoku.h - five in a row on a 15 x 15 board: the rules and the computer player.
 *
 * Black moves first; the stones go on the empty points one at a time and stay. Whoever makes a row of five of their own (along a line, a column or
 * a diagonal) wins; a full board is a draw. Two rules: GM_FREESTYLE (five or more wins) and GM_EXACT (only exactly five: a row of six or more does
 * not win, the "standard gomoku" of the tournaments). Points are 0 .. 224, x + 15 * y, x the column a .. o from the left, y the row 1 .. 15 from the
 * bottom ("h8" is the middle).
 *
 * The game keeps, for every one of the 572 lines of five points on the board, how many stones of each colour it holds; the evaluation is a sum over
 * them (a line of five that only one colour uses is worth more the more stones it has), updated when a stone is put down or taken back.
 *
 * The computer (gmai_*): negamax with alpha-beta in the principal variation form, iterative deepening and a transposition table; the moves are the
 * empty points near stones, ordered by what they make and what they block, the best few looked at. A four (one move from five) is answered by force:
 * a win in one is taken, a four of the other side is blocked (two of them = lost). At the root it also looks for a win by continuous fours (VCF: every
 * move a four, the other side always forced to block) for the levels that have it. `gmai_search` is synchronous; the window runs it in a thread and
 * ends it with `gmai_stop` (the only call that may come from another thread).
 */
#ifndef MELLAGUI_GOMOKU_H
#define MELLAGUI_GOMOKU_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GM_N 15
#define GM_CELLS (GM_N * GM_N)
#define GM_WINDOWS 572                      /* lines of five points */

enum { GM_EMPTY = 0, GM_BLACK = 1, GM_WHITE = 2, GM_DRAW = 3 };
enum gm_rule { GM_FREESTYLE = 0, GM_EXACT = 1 };

struct gm_game {
    uint8_t b[GM_CELLS];                    /* GM_EMPTY / GM_BLACK / GM_WHITE */
    int rule;
    int side;                               /* to move: GM_BLACK or GM_WHITE */
    int n;                                  /* stones on the board */
    int16_t moves[GM_CELLS];
    int winner;                             /* 0 = going on, GM_BLACK / GM_WHITE, GM_DRAW (full) */
    int win_from, win_to;                   /* the ends of the winning row (points), -1 */
    uint64_t key;
    /* for the evaluation and the search */
    uint8_t wc[GM_WINDOWS][3];              /* stones of each colour in every line of five ([1] black, [2] white) */
    int32_t score[3];                       /* the sums of the table over the lines one colour has to itself */
    int16_t fours[3];                       /* lines with four of one colour and none of the other */
    uint8_t near[GM_CELLS];                 /* stones within two points (the moves worth looking at) */
};

static inline int gm_x(int p) { return p % GM_N; }
static inline int gm_y(int p) { return p / GM_N; }
static inline int gm_at(int x, int y) { return x >= 0 && x < GM_N && y >= 0 && y < GM_N ? x + GM_N * y : -1; }

void gm_init(struct gm_game *g, int rule);
/* 0, or -1 when the point is taken, off the board or the game is over */
int gm_play(struct gm_game *g, int p);
int gm_undo(struct gm_game *g);                             /* the last stone back; -1 when there is none */
/* Does the stone on p make a winning row (by the game's rule)? The row's ends into from / to (may be NULL). */
bool gm_five_at(const struct gm_game *g, int p, int *from, int *to);
void gm_name(int p, char out[4]);                           /* "h8" */
int gm_parse(const char *s);                                /* -1 when it is not a point */

/* ---- the computer ---- */

#define GMAI_WIN 1000000
#define GMAI_WIN_MAX (GMAI_WIN - 1000)

struct gmai;

struct gmai_limits {
    int depth;                              /* plies; 0 = as deep as the time allows */
    int time_ms;                            /* 0 = none */
    int64_t nodes;                          /* 0 = none */
    int noise;                              /* made up error in the root's scores (weaker play); 0 = none */
    uint32_t seed;                          /* the error is a function of the position and this: a search repeats */
    bool vcf;                               /* look for a win by continuous fours first */
};

struct gmai_result {
    bool has;                               /* false = no move (the board is full or the game is over) */
    int move, score, depth;
    bool vcf;                               /* the move starts a win by continuous fours */
    int64_t nodes;
    int time_ms;
};
typedef void (*gmai_info_fn)(const struct gmai_result *r, void *ud);

struct gmai *gmai_new(void);
void gmai_free(struct gmai *a);
void gmai_clear(struct gmai *a);
int gmai_search(struct gmai *a, const struct gm_game *g, const struct gmai_limits *lim, struct gmai_result *res, gmai_info_fn info, void *ud);
void gmai_stop(struct gmai *a);
int gmai_eval(const struct gm_game *g);                     /* from the side to move */
/* A win by continuous fours for the side to move: its first move, or -1. `budget` nodes at most. */
int gmai_vcf(const struct gm_game *g, int budget);

int gmai_level_count(void);
void gmai_level(int level, struct gmai_limits *lim);
const char *gmai_level_name(int level);

#endif
