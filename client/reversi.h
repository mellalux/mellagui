/*
 * reversi.h - the rules of Reversi and a player of it: values in, values out, no clock and no I/O.
 *
 * The board is two bit sets. A square is 0..63, a1 = 0, h1 = 7, a8 = 56; row 1 is the TOP of the board (as Reversi games are written).
 * Black (0) moves first. A player who cannot flip anything passes; the game is over when neither can move.
 */
#ifndef MELLAGUI_REVERSI_H
#define MELLAGUI_REVERSI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RV_BLACK 0
#define RV_WHITE 1
#define RV_LEVELS 5

struct rv_pos {
    uint64_t disc[2];                       /* the discs of black and of white */
    int side;                               /* whose move it is */
};

void rv_start(struct rv_pos *p);
uint64_t rv_moves(const struct rv_pos *p);                  /* where the side to move may play */
uint64_t rv_flips(const struct rv_pos *p, int sq);          /* what a disc of the side to move on `sq` turns over; 0 = not a move */
/* plays a legal move: the turn goes to the other side, or stays when that one has no move. False (nothing changes) when illegal. */
bool rv_play(struct rv_pos *p, int sq);
bool rv_over(const struct rv_pos *p);
int rv_count(const struct rv_pos *p, int colour);
void rv_name(int sq, char out[3]);                          /* "d3" */
int rv_from_name(const char *s);                            /* -1 = not a square */
/* the move of a computer player of strength 1 .. RV_LEVELS (-1 without a move); `seed` varies the weak levels' choices */
int rv_best(const struct rv_pos *p, int level, uint32_t seed);
const char *rv_level_name(int level);
uint64_t rv_perft(const struct rv_pos *p, int depth);       /* the number of games `depth` moves long (a pass is not a move) */

#endif
