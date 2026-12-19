#ifndef MELLAGUI_ROOFEDIT_H
#define MELLAGUI_ROOFEDIT_H

/*
 * A level of Rooftop Tom while it is being drawn: the characters of its text in a grid (the S among them), the two settings of the barrels, and undo. Unlike a
 * struct roof_level it may be unfinished (no S, no &). No window and no files; roofedit_text() is what is saved and what roof_level_parse() reads.
 */

#include "rooftop.h"

#define ROOFEDIT_UNDO 100
#define ROOFEDIT_TEXT_MAX (ROOF_ROWS * (ROOF_COLS + 2) + 128)

struct roofedit_page {
    char cell[ROOF_ROWS][ROOF_COLS];
    int every, max;                 /* "@every", "@barrels" */
    char name[ROOF_NAME_MAX];       /* "@name" */
};

struct roofedit {
    struct roofedit_page p;
    struct roofedit_page undo[ROOFEDIT_UNDO];     /* a ring */
    int at, n;                      /* where the next goes, how many there are */
};

/* A fresh page: a floor, the S and the &. */
void roofedit_new(struct roofedit *e);
/* Reads a level's text, finished or not. 0, or -1 with the reason in err (the page is a fresh one then). The undo is forgotten. */
int roofedit_load(struct roofedit *e, const char *text, char *err, int errn);
void roofedit_text(const struct roofedit *e, char out[ROOFEDIT_TEXT_MAX]);
/* Call before a change (once for a whole stroke): what roofedit_undo() goes back to. */
void roofedit_mark(struct roofedit *e);
bool roofedit_undo(struct roofedit *e);
/* Puts c at (x, y). There is one S and one &: they move. False when nothing changed: outside, already there, a hatch too many, or on top of the S or the &
 * (which only move). */
bool roofedit_put(struct roofedit *e, int x, int y, char c);

#endif
