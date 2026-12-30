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
#define CL_DECO_W 64
#define CL_DECO_H 96
const uint32_t *cl_deco_art(int kind);                  /* CL_DECO_*: CL_DECO_W x CL_DECO_H, standing on its bottom row */

/* The weapon at the bottom of a w x h picture. bob / bob_k: the cat's gait; kick 1 .. 0 after a shot (claws: negative = the left paw strikes); `loading`: nothing in the muzzle. */
void cl_draw_gun(uint32_t *dst, int w, int h, int stride, int weapon, float bob, float bob_k, float kick, int loading);

/* the laser's light from (x0, y0) to (x1, y1) over the picture; u: a 600th of its height */
void cl_draw_beam(uint32_t *dst, int w, int h, int stride, float x0, float y0, float x1, float y1, float u);

/* The cat from behind, for the third person view: CL_CAT_W x CL_CAT_H, standing on its bottom row, its weapon out of sight in front of him. */
#define CL_CAT_W 48
#define CL_CAT_H 64
enum cl_cat { CL_CAT_STAND, CL_CAT_WALK, CL_CAT_WALK2, CL_CAT_JUMP, CL_CAT_ACT, CL_CAT_ACT2, CL_CAT_N };  /* (ACT the right paw, ACT2 the left) */
const uint32_t *cl_cat_art(int pose, int weapon);       /* CL_CAT_*, CL_W_* */
/* A helper, finer than Tom: CL_PAL_W x CL_PAL_H. angle: 0 it faces us, pi we see its back; step: -1 .. 1, which paw is up and how far;
 * turn: the head, -1 the left of the picture, 1 the right; blink: the eyes shut. The picture is good until the next call for the same helper. */
#define CL_PAL_ZOOM 4
#define CL_PAL_W (CL_CAT_W * CL_PAL_ZOOM)
#define CL_PAL_H (CL_CAT_H * CL_PAL_ZOOM)
const uint32_t *cl_pal_art(int which, float angle, float step, float turn, bool blink);

/* The level editor's icons. CL_IC_ITEM + CL_IT_* (not the key) and CL_IC_FOE + CL_F_* are the game's own pictures. */
enum cl_icon { CL_IC_SELECT, CL_IC_ROOM, CL_IC_DOOR, CL_IC_LIFT, CL_IC_STAIRS, CL_IC_THING, CL_IC_ENEMY, CL_IC_START, CL_IC_ERASE, CL_IC_YARD, CL_IC_HOUSE, CL_IC_WINDOW,
	CL_IC_BALCONY, CL_IC_WATER, CL_IC_ROAD, CL_IC_FENCE, CL_IC_PINE, CL_IC_TREE, CL_IC_BUSH, CL_IC_EXIT, CL_IC_WALL, CL_IC_CELLAR, CL_IC_FURNISH, CL_IC_CLEAN, CL_IC_BRIDGE, CL_IC_NEW, CL_IC_PREV, CL_IC_NEXT, CL_IC_SAVE,
	CL_IC_UNDO, CL_IC_REDO, CL_IC_PLAY, CL_IC_BACK, CL_IC_NAME, CL_IC_DELETE, CL_IC_ITEM = 48, CL_IC_FOE = 64, CL_IC_PIECE = 96 };     /* CL_IC_PIECE + CL_P_* */
/* size x size pixels, opaque, on `bg` */
void cl_editor_icon(uint32_t *px, int size, int icon, uint32_t bg, uint32_t ink);

/* the cat's face, size x size at (x, y): how it is by its health */
enum cl_face { CL_FACE_FINE, CL_FACE_WORRIED, CL_FACE_HIT, CL_FACE_DOWN };
void cl_draw_face(uint32_t *dst, int w, int h, int stride, int x, int y, int size, int face);

#endif
