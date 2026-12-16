/*
 * The Christmas tree of Tom the desktop cat: `mellagui-tom --tree`, a small pet-kind window (app id "mellagui.tree") on the floor right of the dock from the
 * 1st of December to the 6th of January. The cats start it and keep it alive; between it and them there are only files beside each other in
 * $XDG_RUNTIME_DIR, all named mellagui-tree.$WAYLAND_DISPLAY.KIND:
 *   alive   touched by the cats every few seconds; the tree goes when nobody has for TREE_ALIVE_S
 *   lock    held by the tree while it runs (one at a time)
 *   bat     written by a cat that has swiped at it: a bauble comes off
 *   gift    written by the tree: none | closed | open
 *   box     touched by the cat that sits in the opened box: the tree does not draw the box meanwhile
 * The present is there from the 24th to the 26th; a click opens it (the compositor tells the program with `grip` 2), once a year.
 */
#ifndef LM_TOMTREE_H
#define LM_TOMTREE_H

#include <stdbool.h>
#include <stddef.h>

#define TREE_W 180
#define TREE_H 224
#define TREE_MID 112            /* the trunk, from the window's left edge */
#define TREE_BOX 34             /* the middle of the present, from the window's left edge */
#define TREE_ALIVE_S 10

bool tree_season(void);                                         /* is it the time of the year ($MELLAGUI_TOM_DATE = "MM-DD" instead of today) */
bool tree_path(char *out, size_t n, const char *kind);
/* Where the window's left edge is along the floor, and how high it stands. `room` = the setting tom-tree: a free place on the floor, < 0 there is none. */
int tree_left(float span, float dock_x1, int room, float *z);
int tree_main(void);

#endif
