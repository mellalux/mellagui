/* staffview.h - the song on a grand staff (treble above, bass below), scrolling to the left past a line: the synth's other view beside the
 * falling notes. Positions are in time, not engraved; no rests and no key signature, a sharp stands before each sharp note. */
#ifndef MELLAGUI_STAFFVIEW_H
#define MELLAGUI_STAFFVIEW_H

#include <stdint.h>

#include "lesson.h"
#include "score.h"
#include "wlwin.h"

/* Paints between `top` and `bottom` over the window's whole width. `down` = the keys held now (shown at the line when there is no song).
 * Returns how many note heads of the song were drawn. */
int staff_paint(struct wlwin *w, int top, int bottom, const struct lesson *l, const uint8_t down[128]);

/* the place of a note on the staff: diatonic steps, C0 = 0 (middle C = 28); *sharp is set for a black key */
int staff_step(int note, int *sharp);
void staff_write_pedal(bool on);                     /* the written staff has a third staff, for the pedal (set before painting and before a click is placed) */
void staff_write_sounds(const char (*names)[24]);        /* the names of the sounds the score's changes (pch) bring, in their order, to write on the staff (NULL: none) */
void staff_write_zoom(double zoom);                    /* how wide the written staff is drawn (1 = as at first) */
int staff_key_alt(int key, int letter);                 /* what the key signature does to a letter (0 = C .. 6 = B): -1, 0, +1 */

/* The piece being written, scrolled by `scroll` pixels, the cursor (or, `playing` >= 0, the place being heard) as a line. */
void staff_write_paint(struct wlwin *w, int top, int bottom, const struct score *s, int scroll, int32_t playing,
                       int32_t sel_from, int32_t sel_to,
                       const struct score_note *ghost);            /* a note being placed (drawn lighter), NULL none */          /* the selected stretch, from >= to: none */
/* what a point of that picture means: the tick under it, the natural note of its line or space and the staff's hand */
bool staff_write_hit(struct wlwin *w, int top, int bottom, int scroll, int x, int y, double *tick, int *note, int *hand);
int staff_write_x(struct wlwin *w, int top, int bottom, int scroll, int32_t tick);            /* where a tick is drawn */
int staff_write_line(struct wlwin *w, int top, int bottom, int scroll, int32_t tick);         /* where the cursor's line stands */
double staff_write_at_line(struct wlwin *w, int top, int bottom, int scroll, int x);          /* the tick of a line at x (to drag it) */
void staff_write_extent(struct wlwin *w, int top, int bottom, const struct score *s, int *total, int *view);   /* for a scroll bar */

#endif
