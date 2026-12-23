/* cellaredit.h - the levels of one's own for Tom's Cellar: a text file, what is wrong with a level, and taking a change back. No window
 * (that is cellaredit_ui.c). */
#ifndef MELLAGUI_CELLAREDIT_H
#define MELLAGUI_CELLAREDIT_H

#include <stddef.h>

#include "cellar.h"

#define CE_GRID 0.5f            /* rooms sit on this grid */
#define CE_FAR 60.0f            /* and within 0.5 .. this, both ways */

/* a level to start from: one room, the way out behind a door, one mouse */
void ce_new(struct cl_design *d);

/* The file: "cellar-level 1", then a line each for the start, the rooms, the things and the enemies. ce_load refuses anything out of range and says
 * what (false); `d` is then not touched. ce_save writes a new file and renames it over the old one. */
bool ce_parse(struct cl_design *d, const char *text, char *err, size_t n_err);
int ce_print(const struct cl_design *d, char *out, size_t n);     /* bytes, or -1: no room */
bool ce_load(struct cl_design *d, const char *path, char *err, size_t n_err);
bool ce_save(const struct cl_design *d, const char *path, char *err, size_t n_err);

/* NULL: it can be played and finished. Else the first thing wrong, in a sentence for the screen. *room: the room it is about, or -1. */
const char *ce_check(const struct cl_design *d, int *room);

/* the room at (x, y), -1 none */
int ce_room_at(const struct cl_design *d, float x, float y);
/* would room `r` lie on another one (not `but`)? */
bool ce_overlaps(const struct cl_design *d, const struct cl_room *r, int but);
/* take room `i` out, with what lay and stood in it */
void ce_room_delete(struct cl_design *d, int i);

#endif
