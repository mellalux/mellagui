#ifndef MELLAGUI_HOPEDIT_H
#define MELLAGUI_HOPEDIT_H

/*
 * A level of Nine Lives while it is being drawn: the characters of its text in a grid, with undo. Unlike a struct hop_level it may be unfinished (no start,
 * no flag). No window and no files; hopedit_text() is what is saved and what hop_level_parse() reads.
 */

#include <stddef.h>

#include "hop.h"

#define HOPEDIT_MIN_COLS 24
#define HOPEDIT_UNDO 200
#define HOPEDIT_TEXT_MAX (HOP_ROWS * (HOP_MAX_COLS + 2) + 128)

struct hopedit_page {
    int cols, world;
    bool water;
    char cell[HOP_ROWS][HOP_MAX_COLS];
};

struct hopedit {
    struct hopedit_page p;
    struct hopedit_page *undo;          /* a ring of HOPEDIT_UNDO */
    int first, n;
};

/* A new level: ground, a start and a flag. Forgets the undo. */
void hopedit_new(struct hopedit *e);
/* Reads a level's text (finished or not). 0, or -1 with the reason in err and e untouched. Forgets the undo. */
int hopedit_load(struct hopedit *e, const char *text, char *err, int errn);
void hopedit_text(const struct hopedit *e, char out[HOPEDIT_TEXT_MAX]);
/* Call before a change (once for a whole stroke): what hopedit_undo() goes back to. */
void hopedit_mark(struct hopedit *e);
bool hopedit_undo(struct hopedit *e);
/* Puts `c` ('.' erases). The start, the flag and the boss are one of each: placing one takes the old one away. True when something changed. */
bool hopedit_put(struct hopedit *e, int tx, int ty, char c);
void hopedit_width(struct hopedit *e, int cols);
/* The grid as a level for drawing: nothing is required of it. *start = there is an S. */
void hopedit_view(const struct hopedit *e, struct hop_level *lv, bool *start);

#endif
