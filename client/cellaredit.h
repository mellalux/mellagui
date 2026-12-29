/* cellaredit.h - the levels of one's own for Tom's Cellar: a text file, what is wrong with a level, and taking a change back. No window
 * (that is cellaredit_ui.c). */
#ifndef MELLAGUI_CELLAREDIT_H
#define MELLAGUI_CELLAREDIT_H

#include <stddef.h>

#include "cellar.h"

#define CE_GRID 0.5f            /* rooms sit on this grid */
#define CE_FAR 250.0f           /* and within 0.5 .. this, both ways */

/* a new level of the editor: a meadow with the forest and the mountains round it, a few trees, the way out and a mouse */
void ce_meadow(struct cl_design *d);
/* a tree or a bush (CL_DECO_PINE, _TREE, _BUSH) at (x, y) on the land; false: not there (water, a fence, a house, another one too near) */
bool ce_plant(struct cl_design *d, float x, float y, int kind);
/* the tree at (x, y), -1 none */
int ce_deco_at(const struct cl_design *d, float x, float y);
/* the way out, put down with one click: on the land, or in a house's floor. The new room's index, -1 with *why */
int ce_exit(struct cl_design *d, float x, float y, int storey, const char **why);
/* a wall along the longer side of the drag, half a metre thick at most: in a house the floor gives way (what is left there is solid), out of
 * doors a stone wall stands on the land. false with *why */
bool ce_wall(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why);
/* A cellar room on the rectangle, a storey under `storey` (which is at or above the ground: under the ground; else that storey itself), with
 * stairs up: into the house over it, or out of the meadow through a hatch. The stairs' topmost step, -1 with *why and nothing changed. */
int ce_cellar(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why);
/* the house (at or over the ground) at (x, y): its outside corners. false: none there */
bool ce_house_at(const struct cl_design *d, float x, float y, float *x0, float *y0, float *x1, float *y1);
/* The whole house at (x, y) goes, with its balconies, roof and what was in it; the land comes back. A cellar under it stays. false: no house there */
bool ce_house_delete(struct cl_design *d, float x, float y);
/* room `i` is a part of an outdoor gate: the whole gate goes and the land comes back */
bool ce_gate_delete(struct cl_design *d, int i);
/* room `i` is a path, water or a fence: it becomes plain land again. false: it is none of those. */
bool ce_to_land(struct cl_design *d, int i);
/* is it ground out of doors (land, yard, path, water, fence)? */
bool ce_outdoors(const struct cl_room *r);

/* the four corners of a rectangle; the smallest rectangle round a room */
void ce_rect(struct cl_room *r, float x0, float y0, float x1, float y1);
void ce_bounds(const struct cl_room *r, float *x0, float *y0, float *x1, float *y1);
/* do the walls cross or touch anywhere but at their corners, or is there hardly any floor? */
bool ce_room_bad(const struct cl_room *r);

/* a level to start from: one room, the way out behind a door, one mouse */
void ce_new(struct cl_design *d);

/* The file: "cellar-level 1", then a line each for the name, the start, the rooms ("room": a rectangle, "poly": any other), the things and the enemies. ce_load refuses anything out of range and says
 * what (false); `d` is then not touched. ce_save writes a new file and renames it over the old one. */
bool ce_parse(struct cl_design *d, const char *text, char *err, size_t n_err);
int ce_print(const struct cl_design *d, char *out, size_t n);     /* bytes, or -1: no room */
bool ce_load(struct cl_design *d, const char *path, char *err, size_t n_err);
bool ce_save(const struct cl_design *d, const char *path, char *err, size_t n_err);

/* NULL: it can be played and finished. Else the first thing wrong, in a sentence for the screen. *room: the room it is about, or -1. */
const char *ce_check(const struct cl_design *d, int *room);

/* the room at (x, y), -1 none; of rooms over each other the first one */
int ce_room_at(const struct cl_design *d, float x, float y);
/* Storeys, CL_STOREY apart, 0 the ground. A room is on those its height reaches (the outdoors on all). The room at (x, y) on a storey, -1 none;
 * the room for something at height z. */
#define CE_LOW (-3)             /* three storeys of cellar under the ground */
#define CE_HIGH 25              /* 25 floors above the ground's, the last one the roof */
#define CE_HOUSE 25             /* floors a house can have */
bool ce_on_storey(const struct cl_room *r, int storey);
int ce_room_on(const struct cl_design *d, float x, float y, int storey);
int ce_room_z(const struct cl_design *d, float x, float y, float z);
/* A house on the rectangle: walls, `storeys` (1 .. CE_HOUSE) rooms one over another and a door in the south wall. It takes the place of the yard there.
 * false: not there, *why says it. */
bool ce_house(struct cl_design *d, float x0, float y0, float x1, float y1, int storeys, int style, const char **why);
/* give the house on that rectangle a pitched roof */
void ce_roof(struct cl_design *d, float x0, float y0, float x1, float y1, int storeys);
/* Yard or water (CL_ST_GARDEN, CL_ST_WATER ...) on the rectangle: what of the outdoors was there gives way, so water goes through a yard and a
 * yard over water is a bridge. false: a house or a room is in the way (*why). */
bool ce_ground(struct cl_design *d, float x0, float y0, float x1, float y1, int style, const char **why);
/* A window (or a door) in the house wall at (x, y) on a storey: the new room, -1 with *why. A window is `wide` metres, its sill `sill` above the
 * storey's floor and `high` metres from there (brought within the limits by ce_window_fit); a door has its own size. */
#define CE_WIN_NARROW 0.5f
#define CE_WIN_WIDE 6.0f
#define CE_WIN_LOW 0.5f         /* the lowest pane */
#define CE_WIN_TOP 2.7f         /* a window ends under the ceiling */
void ce_window_fit(float *wide, float *sill, float *high);
int ce_opening(struct cl_design *d, float x, float y, int storey, bool door, float wide, float sill, float high, const char **why);
/* what window `r` measures */
void ce_window_size(const struct cl_room *r, float *wide, float *sill, float *high);
/* give window `i` another size, and slide it along its wall to (x, y) (NAN: it stays). false with *why, nothing changed */
bool ce_window_set(struct cl_design *d, int i, float x, float y, float wide, float sill, float high, const char **why);
/* a balcony with its rail on a storey over the yard: under it one still walks */
bool ce_balcony(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why);
/* stairs inside a house from a storey to the next, rising from (ax, ay) towards (bx, by): the number of steps, 0 with *why */
/* a room, a door or a lift inside a house (cut into its floor): its index, -1 cannot (*why), -2 not inside one */
int ce_inside(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, int kind, const char **why);
int ce_house_stairs(struct cl_design *d, float ax, float ay, float bx, float by, int storey, const char **why);
/* would room `r` lie on another one (not `but`)? */
bool ce_overlaps(const struct cl_design *d, const struct cl_room *r, int but);
/* A flight of stairs on the rectangle from (ax, ay) to (bx, by), on the grid: rooms one after another along its longer side, rising towards
 * (bx, by) from the floor of the room behind (ax, ay). A room beyond (bx, by) on another level: the steps lead to it, up or down. Returns how
 * many rooms were added; 0: nothing was, and *why says it. */
int ce_stairs(struct cl_design *d, float ax, float ay, float bx, float by, const char **why);
/* move the whole plan, by whole metres, to the middle of the space: room to draw on every side */
void ce_centre(struct cl_design *d);
/* A door against a slanted wall, dragged from (ax, ay) on it to (bx, by): it goes straight out to the wall across the gap, whatever its slant
 * (with none there, as deep as dragged); as wide as dragged along the wall, else 1.5 m.
 * `reach`: how near the wall (ax, ay) has to be. 0: no slanted wall there; 1: *out is the door (not yet added); -1: it cannot be, *why says it. */
int ce_slant_door(const struct cl_design *d, float ax, float ay, float bx, float by, float reach, struct cl_room *out, const char **why);
/* take room `i` out, with what lay and stood in it */
void ce_room_delete(struct cl_design *d, int i);

#endif
