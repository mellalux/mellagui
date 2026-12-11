/* draughtsai.h - the search and the evaluation of the draughts game (the rules are draughts.h).
 *
 * `drai_search` is synchronous: the window runs it in a thread and ends it with `drai_stop` (the only call that may come from
 * another thread).  One `struct drai` holds the transposition table and the ordering tables; it is for one search at a time.
 * Scores are hundredths of a man for the side to move; a won game is +-(DRAI_WIN - plies to the end).
 *
 * What it does: negamax with alpha-beta in the principal variation form, iterative deepening, a transposition table, move
 * ordering (the table's move, captures that take more first, two killers, history), a capture search at the horizon (captures are
 * compulsory, so a position with one is never judged as it stands; and one ply more when the other side threatens to take),
 * a position that came before on the path or in the game is a draw.  The evaluation: men and kings, how far the men have come,
 * the middle, the back rank kept, the main diagonal (a1-h8) and the double diagonals for kings, men on the edge, trading down
 * when ahead.  Not done: endgame tables, an opening book, the technique of three kings against one (Petrov's triangle).
 */
#ifndef MELLAGUI_DRAUGHTSAI_H
#define MELLAGUI_DRAUGHTSAI_H

#include "draughts.h"

#define DRAI_WIN 30000
#define DRAI_WIN_MAX (DRAI_WIN - 512)       /* a score beyond this is a won (or lost) game */
#define DRAI_INF 32000
#define DRAI_MAXPLY 128

struct drai;

struct drai_limits {
    int depth;                              /* plies; 0 = as deep as the time allows */
    int time_ms;                            /* 0 = no time limit */
    int64_t nodes;                          /* 0 = no limit */
    int noise;                              /* hundredths of a man of made up error (weaker play); 0 = none */
    uint32_t seed;                          /* the error is a function of the position and this, so a search repeats */
    int flags;
};
/* For the tests: alpha-beta, the table and the ordering only - no capture search, no repetition - so that the value is exactly that of a
 * plain minimax of the same depth. */
#define DRAI_PLAIN 1

struct drai_result {
    bool has;                               /* false = the side to move has no move */
    struct dr_move best;
    int score, depth;
    int64_t nodes;
    int time_ms;
};
typedef void (*drai_info_fn)(const struct drai_result *r, void *ud);

struct drai *drai_new(int tt_mb);
void drai_free(struct drai *a);
void drai_clear(struct drai *a);
/* `hist` = the keys of the game's positions, hist[nhist - 1] being `pos` itself (dr_game.hist); NULL / 0 = none */
int drai_search(struct drai *a, const struct dr_pos *pos, const uint64_t *hist, int nhist, const struct drai_limits *lim, struct drai_result *res,
                drai_info_fn info, void *ud);
void drai_stop(struct drai *a);
int drai_eval(const struct dr_pos *p);      /* from the side to move */

int drai_level_count(void);
void drai_level(int level, struct drai_limits *lim);
const char *drai_level_name(int level);

#endif
