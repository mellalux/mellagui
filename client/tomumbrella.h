/*
 * Tom's umbrella as a thing in space: a cap of a sphere of eight gores, seen a little from above, that tilts every way; held upside down it is a bowl with water
 * in it that runs over all round. Drawn into his window, round what is there of the cat (his pixels are those with alpha >= 120 already).
 */
#ifndef LM_TOMUMBRELLA_H
#define LM_TOMUMBRELLA_H

#include <stdbool.h>
#include <stdint.h>

struct umbrella {
	float cx, cy;                   /* the middle of the rim, logical pixels of a view_w wide window */
	float r, h;                     /* the rim's radius, how deep the cap is */
	float tilt_x, tilt_z;           /* the axis leans: to the viewer's right, away from the viewer */
	float alpha;
	bool bowl;                      /* upside down */
	float fill;                     /* ... 0..1 of water in it; near 1 it runs over */
	float slosh_x, slosh_z;         /* how the water's surface slopes */
	float t;                        /* seconds */
};

void umbrella_draw(uint32_t *dst, int w, int h, int view_w, const struct umbrella *u);
/* where the stick meets the cap (its top, or the bottom of the bowl), and the unit way along the axis, both on the screen */
void umbrella_apex(const struct umbrella *u, float *x, float *y, float *dx, float *dy);

#endif
