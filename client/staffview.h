/* staffview.h - the song on a grand staff (treble above, bass below), scrolling to the left past a line: the synth's other view beside the
 * falling notes. Positions are in time, not engraved; no rests and no key signature, a sharp stands before each sharp note. */
#ifndef MELLAGUI_STAFFVIEW_H
#define MELLAGUI_STAFFVIEW_H

#include <stdint.h>

#include "lesson.h"
#include "wlwin.h"

/* Paints between `top` and `bottom` over the window's whole width. `down` = the keys held now (shown at the line when there is no song).
 * Returns how many note heads of the song were drawn. */
int staff_paint(struct wlwin *w, int top, int bottom, const struct lesson *l, const uint8_t down[128]);

/* the place of a note on the staff: diatonic steps, C0 = 0 (middle C = 28); *sharp is set for a black key */
int staff_step(int note, int *sharp);

#endif
