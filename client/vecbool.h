/*
 * vecbool.h - shapes joined, cut and crossed (mellagui-draw). The curves stay curves: every segment is split where it meets another, and a
 * piece belongs to the result when what is inside differs on its two sides; the pieces are then strung into outlines again.
 */
#ifndef MELLAGUI_VECBOOL_H
#define MELLAGUI_VECBOOL_H

#include "vecdoc.h"

enum { VB_UNION, VB_SUBTRACT, VB_INTERSECT, VB_EXCLUDE };       /* subtract: the first less all the others */

/*
 * A new path of the areas of obj[0 .. n-1] (every outline counts as closed), with obj[0]'s style. NULL: *why says in words what stopped it
 * (nothing would be left, a shape without an area, too much to work out ...).
 */
struct vd_obj *vb_combine(const struct vd_obj *const *obj, int n, int op, const char **why);

#endif
