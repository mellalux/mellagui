/* cellarart.h - what stands and lies in Tom's Cellar, painted by the code: the wind-up enemies, the things to pick up, what flies, the weapons
 * in the cat's paws and the cat's face for the panel. */
#ifndef MELLAGUI_CELLARART_H
#define MELLAGUI_CELLARART_H

#include <stdint.h>

#include "cellar.h"

/* A picture is CL_ART_W x CL_ART_H pixels, standing on its bottom row.
 * A pixel is 0 (nothing), 0xFFrrggbb (lit by the room) or 0xFErrggbb (glows: the eyes). */
#define CL_ART_W 64
#define CL_ART_H 48

/* The poses of an enemy: two of each way of walking, so that the wheels and the key turn; the side view looks to the right. BITE is also the
 * pose of a throw. */
enum cl_art { CL_ART_FRONT, CL_ART_FRONT2, CL_ART_SIDE, CL_ART_SIDE2, CL_ART_BACK, CL_ART_BACK2, CL_ART_BITE, CL_ART_BROKEN, CL_ART_N };

const uint32_t *cl_foe_art(int type, int pose);         /* CL_F_*, CL_ART_* */
const uint32_t *cl_item_art(int kind);                  /* CL_IT_* (not the key: cellarview.h) */
const uint32_t *cl_shot_art(int kind);                  /* CL_SHOT_*: it fills the whole picture */
const uint32_t *cl_burst_art(void);

/* The weapon at the bottom of a w x h picture. bob / bob_k: the cat's gait; kick 1 .. 0 after a shot; `loading`: nothing in the muzzle. */
void cl_draw_gun(uint32_t *dst, int w, int h, int stride, int weapon, float bob, float bob_k, float kick, int loading);

/* The cat from behind, for the third person view: CL_CAT_W x CL_CAT_H, standing on its bottom row, its weapon in the right paw. */
#define CL_CAT_W 48
#define CL_CAT_H 64
enum cl_cat { CL_CAT_STAND, CL_CAT_WALK, CL_CAT_WALK2, CL_CAT_JUMP, CL_CAT_ACT, CL_CAT_N };
const uint32_t *cl_cat_art(int pose, int weapon);       /* CL_CAT_*, CL_W_* */

/* the cat's face, size x size at (x, y): how it is by its health */
enum cl_face { CL_FACE_FINE, CL_FACE_WORRIED, CL_FACE_HIT, CL_FACE_DOWN };
void cl_draw_face(uint32_t *dst, int w, int h, int stride, int x, int y, int size, int face);

#endif
