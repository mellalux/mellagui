/* cellarart.h - what stands and lies in Tom's Cellar, painted by the code: the wind-up mice, the cork, and the popgun in the cat's paws. */
#ifndef MELLAGUI_CELLARART_H
#define MELLAGUI_CELLARART_H

#include <stdint.h>

/* A picture of a mouse is CL_ART_W x CL_ART_H pixels for CL_ART_WIDE x CL_ART_HIGH metres, its wheels at the bottom row.
 * A pixel is 0 (nothing), 0xFFrrggbb (lit by the room) or 0xFErrggbb (glows: the eyes). */
#define CL_ART_W 64
#define CL_ART_H 48
#define CL_ART_WIDE 0.76f
#define CL_ART_HIGH 0.57f

/* two of each way of walking, so that the wheels and the key turn; the side view looks to the right */
enum cl_art { CL_ART_FRONT, CL_ART_FRONT2, CL_ART_SIDE, CL_ART_SIDE2, CL_ART_BACK, CL_ART_BACK2, CL_ART_BITE, CL_ART_BROKEN, CL_ART_CORK, CL_ART_N };

const uint32_t *cl_art(int what);       /* CL_ART_W x CL_ART_H; the cork fills the whole of it */

/* The popgun at the bottom of a w x h picture. bob / bob_k: the cat's gait; kick 1 .. 0 after a shot; no cork in the muzzle while `loading`. */
void cl_draw_gun(uint32_t *dst, int w, int h, int stride, float bob, float bob_k, float kick, int loading);

#endif
