/* The other patiences of mellagui-solitaire: FreeCell, Spider, Pyramid and TriPeaks. Rules only, no display.
 * A board is piles of cards; every pile has a place on the table, in card widths and card heights. A card is a byte: 0..51 (suit * 13 + rank - 1)
 * and PC_UP when it lies face up. Levels are the ones of mellagui-solitaire: 0 Random, 1 Easy, 2 Medium, 3 Hard. */
#ifndef MELLAGUI_PATIENCE_H
#define MELLAGUI_PATIENCE_H

#include <stdbool.h>
#include <stdint.h>

enum { PG_KLONDIKE, PG_FREECELL, PG_SPIDER, PG_PYRAMID, PG_TRIPEAKS, PG_COUNT };
enum { PP_COL, PP_CELL, PP_FOUND, PP_STOCK, PP_WASTE, PP_SLOT, PP_DONE };       /* PP_SLOT: one card of a pyramid or a peak */

#define PC_UP 0x80u
#define PC_MAX 104
#define PC_PILES 32
#define PC_MOVES 256

struct ppile {
    uint8_t kind, n;
    uint8_t cover[2];                       /* PP_SLOT: the slots lying on this one (pile number + 1, 0 = none) */
    float x, y;                             /* x in columns (a card and the gap), y in card heights */
    uint8_t c[PC_MAX];
};

struct pboard {
    int game, level, npiles, moves, passes; /* passes: how many times the waste has gone back to the stock */
    uint32_t seed;
    struct ppile p[PC_PILES];
};

/* from = the stock's pile: a turn (or Spider's row of ten). to = -1: the card goes away alone (a King of the pyramid, a card of the peaks). */
struct pmove {
    int from, idx, to;                      /* idx: the first card of the run in `from` */
};

static inline int pc_rank(uint8_t c) { return (c & 0x7f) % 13 + 1; }
static inline int pc_suit(uint8_t c) { return (c & 0x7f) / 13; }

void patience_deal(struct pboard *b, int game, int level, uint32_t seed);
bool patience_uncovered(const struct pboard *b, int pile);
bool patience_movable(const struct pboard *b, int pile, int idx);              /* may these cards be picked up */
bool patience_can(const struct pboard *b, struct pmove m);
bool patience_move(struct pboard *b, struct pmove m);
bool patience_auto(const struct pboard *b, int pile, int idx, struct pmove *m); /* where a click sends a card */
int patience_moves(const struct pboard *b, struct pmove *m, int max);          /* the moves worth making, the best first */
bool patience_won(const struct pboard *b);
int patience_rate(const struct pboard *b);                                      /* Pyramid and TriPeaks: 1..3, 0 = no win found */
bool patience_find_seed(uint32_t *seed, int game, int level, int tries);
int patience_selftest(void);

#endif
