#ifndef MELLAGUI_ROOFART_H
#define MELLAGUI_ROOFART_H

/*
 * The 2.5D picture of Rooftop Tom (client/mellagui-rooftop.c): a night over an old town in layers, roofs and ladders with depth, shadows, and the two of the
 * house themselves - Tom (matrixcat.c) and Filip (matrixturtle.c) - rendered from their 3D models into small pictures that are kept for reuse.
 */

#include "rooftop.h"
#include "wlwin.h"

struct roofart_view {
    int ox, oy, cell;           /* the grid in the window, logical pixels */
    double st, rt;              /* how far Tom's step and the barrels' roll have got, 0..1 */
    double time;                /* seconds, for what moves by itself */
    bool still;                 /* nothing is being played: Tom sits */
};

void roofart_paint(struct wlwin *w, const struct roof_game *g, const struct roofart_view *v);
void roofart_free(void);
/* what a level's character looks like, one cell of `cell` pixels at (x, y): the editor's tools */
void roofart_icon(struct wlwin *w, char c, int x, int y, int cell);
/* every pose of the two as one picture (PPM), to look at: --sheet. 0, or -1 when it cannot be written */
int roofart_sheet(const char *path);

#endif
