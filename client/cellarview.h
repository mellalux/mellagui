/* cellarview.h - the picture of a sector map (cellar.h): one ray a column, walked from sector to sector through the portals.
 *
 * No window and no GPU: it fills a buffer of 0xFFRRGGBB pixels, on up to 8 threads. In each sector the ray passes, the
 * column gets that sector's ceiling and floor up to the edge where the ray leaves it, then the lintel and the step of a
 * portal (and the walk goes on through what is left between them) or the whole wall (and it ends). Looking up and down
 * slides the horizon (the walls stay upright, as in the games of the time). The textures are made in code.
 */
#ifndef MELLAGUI_CELLARVIEW_H
#define MELLAGUI_CELLARVIEW_H

#include <stdint.h>

#include "cellar.h"

#define CL_FOV_Y 1.2f           /* the whole vertical angle, radians */

struct cl_camera {
	float x, y, z;          /* the eye */
	float yaw, pitch;
	int sector;             /* the sector the eye is in */
	float t;                /* seconds: the keys bob */
	const uint32_t *me;     /* the cat seen from behind (cellarart.h) standing at me_x, me_y, me_z; NULL: the eye is the cat's */
	float me_x, me_y, me_z;
};

/* Fill `dst` (width x height, `stride` pixels a row). threads 1 .. 8. */
void cl_render(const struct cl_map *m, const struct cl_camera *c, uint32_t *dst, int width, int height, int stride, int threads);

/* The picture of a key, CL_KEY_ART_W x CL_KEY_ART_H: '#' metal, '+' its light edge, anything else nothing. */
#define CL_KEY_ART_W 16
#define CL_KEY_ART_H 8
extern const char *const cl_key_art[CL_KEY_ART_H];
uint32_t cl_key_rgb(int key);

#endif
