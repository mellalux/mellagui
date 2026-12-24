/*
 * vectext.h - the fonts and the letters of mellagui-draw's text objects: the TrueType families on this computer, and the outlines of a
 * text laid out in one of them (put into the object's sub-paths). Fonts are looked for in /usr/share/fonts, /usr/local/share/fonts,
 * ~/.local/share/fonts and ~/.fonts, or in $MELLAGUI_FONT_DIRS (folders with ':' between).
 */
#ifndef MELLAGUI_VECTEXT_H
#define MELLAGUI_VECTEXT_H

#include <stdbool.h>
#include <stddef.h>

#include "vecdoc.h"

int vt_families(void);                                  /* scans once; how many */
const char *vt_family(int i);
int vt_find(const char *name);                          /* -1: no such family */
int vt_default(void);                                   /* DejaVu Sans when it is there, else the first; -1: no fonts at all */

/*
 * The object's sub-paths made again from o->text. A family that is not here is drawn in the default one (the name is kept).
 * False when there is no font at all or the memory ran out. A text of blanks gives no sub-paths and is true.
 */
bool vt_build(struct vd_obj *o);

/* The caret before byte `at` of the text: its two ends on the page. */
bool vt_caret(const struct vd_text *t, size_t at, struct vd_pt *top, struct vd_pt *bottom);
/* The byte where the caret comes closest to a page point. */
size_t vt_index_at(const struct vd_text *t, double x, double y);

#endif
