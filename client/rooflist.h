#ifndef MELLAGUI_ROOFLIST_H
#define MELLAGUI_ROOFLIST_H

/*
 * The levels of one's own of Rooftop Tom as a list: DIR/level-N.txt and their order in DIR/order (a slot number a line; a level that is not named there
 * follows the named ones by its number). The order is the order they are played in. Files only: no window.
 */

#include <stdbool.h>

#include "rooftop.h"

#define ROOFLIST_MAX 999

struct rooflist_item {
    int slot;                               /* level-<slot + 1>.txt */
    bool ready;                             /* can be played: it parses and everything can be got to */
    char name[ROOF_NAME_MAX];               /* may be empty */
    char why[120];                          /* not ready: the reason */
    long long mtime;                        /* changed, ns */
    char cell[ROOF_ROWS][ROOF_COLS];        /* for the small picture, the S in it */
};

/* The slots in their order; returns how many. */
int rooflist_slots(const char *dir, int *slots, int max);
/* The same with what is in them; returns how many. */
int rooflist_load(const char *dir, struct rooflist_item *it, int max);
void rooflist_save_order(const char *dir, const struct rooflist_item *it, int n);
/* The item at `from` goes to `to`, those between make room. */
void rooflist_move(struct rooflist_item *it, int n, int from, int to);
/* By name (no name last) or the newest first; unfinished ones after the finished either way. */
void rooflist_sort(struct rooflist_item *it, int n, bool by_date);
/* A slot nothing is in: after the last one, or the first gap when the numbers have run out; -1 when all are taken. */
int rooflist_free_slot(const char *dir);
/* These return 0, or -1 with nothing changed. */
int rooflist_rename(const char *dir, int slot, const char *name);
int rooflist_copy(const char *dir, int slot, int to);
int rooflist_delete(const char *dir, int slot);    /* the file is kept as level-N.txt.deleted */

#endif
