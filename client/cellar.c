/* cellar.c - see cellar.h. */
#include "cellar.h"
#include "cellaredit.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define REACH 1.2f              /* how far the paw goes */
#define DOOR_SPEED 2.2f
#define DOOR_STAYS 4.0f         /* seconds open before it swings to */
#define DOOR_WAITS 1.0f         /* and how long a swinging one waits for the cat to get out of its way */
#define STEP_BACK 7.0f          /* m/s */
#define LIFT_SPEED 0.8f
#define LIFT_WAIT 0.7f          /* the cat stands on it this long and it goes */
#define LIFT_DOORS 1.2f         /* a cabin with stops waits this long for its doors to shut */
#define LIFT_STAYS 5.0f         /* left alone at the top it comes down */

#define WALK 3.0f               /* metres a second */
#define RUN 4.8f
#define GRAVITY 11.0f
#define JUMP 3.6f               /* (about 0.6 m high) */

#define CORK_SPEED 16.0f
#define FIZZ_SPEED 11.0f
#define NUT_SPEED 6.0f
#define AIM 0.12f               /* radians to either side an enemy is still aimed at */
#define SIGHT 8.0f              /* they notice the cat this far */
#define FORGETS 6.0f            /* seconds without seeing the cat */
#define REARS 0.4f              /* from rearing up to the teeth: the cat's time to step back */
#define BITE_LASTS 0.7f
#define RESTS 0.5f
#define THROW_FROM 1.3f         /* a thrower throws from this far to that, nearer it bites */
#define THROW_TO 7.0f
#define THROW_REARS 0.55f
#define THROW_RESTS 1.4f
#define NUT_HURTS 10
#define BURST_R 1.7f            /* the champagne: everything this near */
#define BURST_DAMAGE 8

const struct cl_foe_kind cl_foe_kinds[CL_F_N] = {
	[CL_F_MOUSE] = { .r = 0.22f, .h = 0.45f, .step = CL_STEP, .speed = 1.9f, .hp = 3, .bite = 8 },
	[CL_F_RAT] = { .r = 0.33f, .h = 0.7f, .step = CL_STEP, .speed = 1.4f, .hp = 9, .bite = 16 },
	[CL_F_THROWER] = { .r = 0.24f, .h = 0.55f, .step = CL_STEP, .speed = 1.5f, .hp = 4, .bite = 6 },
	[CL_F_GHOST] = { .r = 0.25f, .h = 0.8f, .step = CL_STEP, .speed = 1.0f, .hp = 6, .bite = 0 },    /* (no teeth: see foe_step) */
};

/* what each weapon takes and how long it loads */
static const struct {
	float reload;
	int corks, bottles;
} k_weapon[CL_W_N] = { [CL_W_CLAWS] = { 0.4f, 0, 0 }, [CL_W_POPGUN] = { 0.4f, 1, 0 }, [CL_W_LASER] = { 0.2f, 0, 0 }, [CL_W_FIZZ] = { 1.1f, 0, 1 },
	             [CL_W_AUTO] = { 0.09f, 1, 0 }, [CL_W_MINI] = { 0.03f, 1, 0 } };

/* ---- the level ------------------------------------------------------------------------------------------------------- */

/* a sector as a rectangle, for the levels made of those: the corners where others touch it are put in by map_build */
#define ROOM(x0, y0, x1, y1) { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct spec {
	float floor, ceil, light;
	int wall, floor_tex, ceil_tex;
	float pt[CL_EDGES][2];          /* ends at the first {0, 0} (no corner of the level is there) */
	int kind, key;                  /* CL_DOOR: `ceil` is its height open; CL_LIFT: `floor` is its height down, `top` up */
	float top;
};

#define B CL_TEX_BRICK
#define S CL_TEX_STONE
#define D CL_TEX_DIRT
#define P CL_TEX_PLANK
#define E CL_TEX_BEAM
#define C CL_TEX_COAL
#define M CL_TEX_METAL
#define R CL_TEX_RACK

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"    /* (a plain room names no kind, key or top) */
static const struct spec k_cellar[] = {
	/* the landing under the hatch, and the stairs down */
	{ 1.2f, 3.6f, 0.95f, B, P, E, { { 0.2f, 4 }, { 2, 4 }, { 2, 6 }, { 0.2f, 6 } } },
	{ 0.9f, 3.4f, 0.85f, S, P, E, { { 2, 4 }, { 2.7f, 4 }, { 2.7f, 6 }, { 2, 6 } } },
	{ 0.6f, 3.2f, 0.78f, S, P, E, { { 2.7f, 4 }, { 3.4f, 4 }, { 3.4f, 6 }, { 2.7f, 6 } } },
	{ 0.3f, 3.0f, 0.72f, S, P, E, { { 3.4f, 4 }, { 4.4f, 4 }, { 4.4f, 6 }, { 3.4f, 6 } } },
	/* the vault, cut in four round its pillar (west, north, south, east) */
	{ 0.0f, 2.8f, 0.80f, B, S, E, { { 4.4f, 1 }, { 7.6f, 1 }, { 7.6f, 4.2f }, { 7.6f, 5.8f }, { 7.6f, 9 }, { 6.4f, 9 }, { 5, 9 }, { 4.4f, 9 }, { 4.4f, 6 }, { 4.4f, 4 } } },
	{ 0.0f, 2.8f, 0.62f, B, S, E, { { 7.6f, 1 }, { 9.2f, 1 }, { 9.2f, 4.2f }, { 7.6f, 4.2f } } },
	{ 0.0f, 2.8f, 0.62f, B, S, E, { { 7.6f, 5.8f }, { 9.2f, 5.8f }, { 9.2f, 9 }, { 7.6f, 9 } } },
	{ 0.0f, 2.8f, 0.52f, B, S, E, { { 9.2f, 1 }, { 12.4f, 1 }, { 12.4f, 2 }, { 12.4f, 3.6f }, { 12.4f, 9 }, { 11.2f, 9 }, { 10.4f, 9 }, { 9.2f, 9 }, { 9.2f, 5.8f }, { 9.2f, 4.2f } } },
	/* the low arch with its door, and the wine cellar behind it */
	{ 0.0f, 1.9f, 0.45f, S, S, S, { { 12.4f, 2 }, { 13, 2 }, { 13, 3.6f }, { 12.4f, 3.6f } }, CL_DOOR, CL_KEY_NONE, 0 },
	{ 0.0f, 2.4f, 0.58f, R, S, B, { { 13, 0.5f }, { 18, 0.5f }, { 19.5f, 2 }, { 19.5f, 4 }, { 18, 5.5f }, { 15.7f, 5.5f }, { 14.5f, 5.5f }, { 13, 5.5f }, { 13, 3.6f }, { 13, 2 } } },
	/* the doorway and the coal room, with the heap at its end */
	{ 0.0f, 1.8f, 0.45f, S, S, S, { { 5, 9 }, { 6.4f, 9 }, { 6.4f, 9.6f }, { 5, 9.6f } }, CL_DOOR, CL_KEY_BRASS, 0 },
	{ -0.3f, 2.2f, 0.32f, B, C, E, { { 3, 9.6f }, { 5, 9.6f }, { 6.4f, 9.6f }, { 8, 9.6f }, { 9, 13 }, { 3, 13 } } },
	{ 0.0f, 2.2f, 0.26f, B, C, E, { { 3, 13 }, { 9, 13 }, { 8, 14.5f }, { 4, 14.5f } } },
	/* the crawl hole (only just high enough for a cat) and its step down */
	{ 0.0f, 1.0f, 0.30f, S, D, S, { { 10.4f, 9 }, { 11.2f, 9 }, { 11.2f, 11.5f }, { 10.4f, 11.5f } } },
	{ -0.3f, 1.0f, 0.36f, S, D, S, { { 10.4f, 11.5f }, { 11.2f, 11.5f }, { 11.2f, 12.1f }, { 10.4f, 12.1f } } },
	/* the boiler room, the lift at its side */
	{ -0.6f, 2.4f, 0.70f, M, S, M, { { 10, 12.1f }, { 10.4f, 12.1f }, { 11.2f, 12.1f }, { 14.5f, 12.1f }, { 15.7f, 12.1f }, { 16, 12.1f }, { 16, 14 }, { 16, 16 }, { 10, 16 } } },
	{ -0.6f, 2.4f, 0.55f, M, P, M, { { 16, 14 }, { 17.5f, 14 }, { 17.5f, 16 }, { 16, 16 } }, CL_LIFT, CL_KEY_NONE, 0.8f },
	/* the passage from the wine cellar down to the boiler */
	{ 0.0f, 2.0f, 0.34f, B, D, E, { { 14.5f, 5.5f }, { 15.7f, 5.5f }, { 15.7f, 9 }, { 14.5f, 9 } } },
	{ -0.2f, 1.9f, 0.38f, B, S, E, { { 14.5f, 9 }, { 15.7f, 9 }, { 15.7f, 9.7f }, { 14.5f, 9.7f } } },
	{ -0.4f, 1.8f, 0.44f, B, S, E, { { 14.5f, 9.7f }, { 15.7f, 9.7f }, { 15.7f, 10.4f }, { 14.5f, 10.4f } } },
	{ -0.6f, 1.6f, 0.52f, B, S, E, { { 14.5f, 10.4f }, { 15.7f, 10.4f }, { 15.7f, 12.1f }, { 14.5f, 12.1f } } },
	/* the ledge only the lift reaches */
	{ 0.8f, 2.4f, 0.75f, M, P, M, { { 17.5f, 14 }, { 19.5f, 14 }, { 19.5f, 16 }, { 17.5f, 16 } } },
	/* the red door at the far end of the wine cellar, and the way out */
	{ 0.0f, 2.0f, 0.55f, S, S, S, { { 19.5f, 2 }, { 20.1f, 2 }, { 20.1f, 4 }, { 19.5f, 4 } }, CL_DOOR, CL_KEY_RED, 0 },
	{ 0.0f, 2.4f, 1.00f, S, P, E, { { 20.1f, 2 }, { 22, 2 }, { 22, 4 }, { 20.1f, 4 } }, CL_EXIT, CL_KEY_NONE, 0 },
};
/* level 2: the wine vaults */
static const struct spec k_vaults[] = {
	{ 0.0f, 2.4f, 0.80f, B, S, E, ROOM(0.5f, 7, 3, 9) },                    /* the start */
	{ 0.0f, 2.0f, 0.60f, S, S, S, ROOM(3, 7.3f, 3.6f, 8.7f), CL_DOOR, CL_KEY_NONE, 0 },
	{ 0.0f, 3.0f, 0.70f, B, S, E, ROOM(3.6f, 5, 9, 11) },                   /* the hall */
	{ 0.0f, 2.2f, 0.45f, S, S, E, ROOM(5, 2, 6.5f, 5) },
	{ 0.0f, 2.4f, 0.55f, R, S, B, ROOM(3, 0.2f, 11, 2) },                   /* the north racks */
	{ 0.0f, 2.2f, 0.40f, S, D, E, ROOM(5, 11, 6.5f, 14) },
	{ -0.4f, 2.4f, 0.48f, B, D, E, ROOM(3, 14, 10, 17.5f) },                /* the south room: the brass key */
	{ 0.0f, 2.0f, 0.55f, S, S, S, ROOM(9, 7.3f, 9.6f, 8.7f), CL_DOOR, CL_KEY_BRASS, 0 },
	{ 0.0f, 3.2f, 0.62f, R, S, E, ROOM(9.6f, 6, 18, 10) },                  /* the long gallery */
	{ 0.3f, 3.0f, 0.55f, S, P, E, ROOM(14, 4, 15.5f, 6) },                  /* two steps up */
	{ 0.6f, 3.0f, 0.60f, S, P, E, ROOM(14, 2.5f, 15.5f, 4) },
	{ 0.9f, 3.0f, 0.75f, B, P, E, ROOM(12, 0.2f, 19, 2.5f) },               /* the loft: the red key */
	{ 0.0f, 2.0f, 0.55f, S, S, S, ROOM(18, 7.3f, 18.6f, 8.7f), CL_DOOR, CL_KEY_RED, 0 },
	{ 0.0f, 2.4f, 1.00f, S, P, E, ROOM(18.6f, 7, 21, 9), CL_EXIT, CL_KEY_NONE, 0 },
};

/* level 3: the boiler works */
static const struct spec k_works[] = {
	{ 0.0f, 2.4f, 0.80f, M, P, M, ROOM(0.5f, 0.5f, 3, 3) },                 /* the start */
	{ 0.0f, 2.0f, 0.45f, S, S, S, ROOM(3, 1, 8, 2.5f) },
	{ -0.4f, 3.2f, 0.66f, M, S, M, ROOM(8, 0.5f, 16, 8) },                  /* the boiler hall */
	{ -0.4f, 3.4f, 0.55f, M, P, M, ROOM(16, 3, 18, 5), CL_LIFT, CL_KEY_NONE, 1.2f },
	{ 1.2f, 3.4f, 0.75f, M, P, M, ROOM(18, 0.5f, 20, 8) },                  /* the catwalk: the brass key */
	{ -0.4f, 1.6f, 0.45f, S, S, S, ROOM(11, 8, 13, 8.6f), CL_DOOR, CL_KEY_BRASS, 0 },
	{ -0.4f, 2.2f, 0.36f, B, C, E, ROOM(7, 8.6f, 17, 13) },                 /* the coal store */
	{ -0.4f, 0.6f, 0.30f, S, D, S, ROOM(5.5f, 10, 7, 11) },                 /* a crawl hole */
	{ -0.4f, 2.6f, 0.60f, M, C, M, ROOM(1, 8, 5.5f, 15) },                  /* the furnace: the red key */
	{ -0.4f, 1.6f, 0.55f, S, S, S, ROOM(17, 10, 17.6f, 11.4f), CL_DOOR, CL_KEY_RED, 0 },
	{ -0.4f, 2.0f, 1.00f, S, P, E, ROOM(17.6f, 9.7f, 20, 11.7f), CL_EXIT, CL_KEY_NONE, 0 },
};
#pragma GCC diagnostic pop

#undef B
#undef S
#undef D
#undef P
#undef E
#undef C
#undef M
#undef R

/* do the two ever stand side by side? (a door at its opening's height, a lift at its bottom) */
static bool beside(const struct cl_sector *a, const struct cl_sector *b)
{
	if (a->bx0 > b->bx1 + 0.01f || b->bx0 > a->bx1 + 0.01f || a->by0 > b->by1 + 0.01f || b->by0 > a->by1 + 0.01f)
		return false;
	/* (a cabin is beside everything it passes) */
	return a->floor < (b->kind == CL_DOOR ? b->high : b->stop > 0.0f ? b->high + b->cab : b->ceil) &&
	       b->floor < (a->kind == CL_DOOR ? a->high : a->stop > 0.0f ? a->high + a->cab : a->ceil);
}

/* a corner of another sector that lies inside an edge becomes a corner of this one too, so that the two share an edge. (One wholly above or below it
 * is nothing to it: five floors of rooms would else fill the corners of whatever reaches along them.) */
static void corners_add(struct cl_map *m)
{
	for (int i = 0; i < m->n; i++) {
		struct cl_sector *s = &m->s[i];
		for (int k = 0; k < s->n && s->n < CL_EDGES; k++) {
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k], len2 = ex * ex + ey * ey, best = 1.0f - 1e-4f, bx = 0, by = 0;
			for (int j = 0; j < m->n; j++)
				for (int q = 0; j != i && beside(s, &m->s[j]) && q < m->s[j].n; q++) {
					float x = m->s[j].x[q], y = m->s[j].y[q];
					float t = ((x - s->x[k]) * ex + (y - s->y[k]) * ey) / len2;
					if (t > 1e-4f && t < best && fabsf((x - s->x[k]) * ey - (y - s->y[k]) * ex) < 2e-3f * sqrtf(len2)) {
						best = t;
						bx = x;
						by = y;
					}
				}
			if (best >= 1.0f - 1e-4f)
				continue;
			for (int q = s->n; q > k + 1; q--) {
				s->x[q] = s->x[q - 1];
				s->y[q] = s->y[q - 1];
			}
			s->x[k + 1] = bx;
			s->y[k + 1] = by;
			s->n++;                                         /* (the rest of the edge is looked at as edge k + 1) */
		}
	}
}

static void map_build(struct cl_map *m, const struct spec *sp, int n)
{
	m->n = n;
	for (int i = 0; i < n; i++) {
		struct cl_sector *s = &m->s[i];
		*s = (struct cl_sector){ .floor = sp[i].floor, .ceil = sp[i].ceil, .light = sp[i].light,
		                         .wall = sp[i].wall & 255, .skin = sp[i].wall >> 8, .floor_tex = sp[i].floor_tex, .ceil_tex = sp[i].ceil_tex, .kind = sp[i].kind, .key = sp[i].key };
		if (s->floor_tex == CL_TEX_ROOF) {      /* (a roof keeps its slope where a lift keeps its top, its eave line where a door keeps its key) */
			s->slope = sp[i].top;
			s->eave_y = (float)sp[i].key / 100.0f;
			s->key = 0;
		}
		if (s->kind == CL_DOOR) {
			s->low = s->floor;
			s->high = s->ceil;
			s->ceil = s->floor;                     /* (it starts closed) */
			s->how = sp[i].top == 1.0f || sp[i].top == 2.0f || sp[i].top == 3.0f ? (int)sp[i].top : CL_DOOR_AUTO;
		} else if (s->kind == CL_LIFT) {
			s->low = s->floor;
			s->high = sp[i].top;
			s->stop = (float)s->key / 100.0f;       /* (a lift keeps the spacing of its stops where a door keeps its key) */
			s->key = 0;
			s->target = s->floor;
			s->dir = 1;
			s->cab = s->ceil - s->floor;
		}
		while (s->n < CL_EDGES && (sp[i].pt[s->n][0] != 0.0f || sp[i].pt[s->n][1] != 0.0f)) {
			s->x[s->n] = sp[i].pt[s->n][0];
			s->y[s->n] = sp[i].pt[s->n][1];
			s->n++;
		}
		float area = 0.0f;
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			area += s->x[k] * s->y[l] - s->x[l] * s->y[k];
		}
		s->turn = area > 0.0f ? 1.0f : -1.0f;
		s->bx0 = s->by0 = 1e9f;
		s->bx1 = s->by1 = -1e9f;
		for (int k = 0; k < s->n; k++) {        /* (corners added later lie on the edges: the box stays) */
			s->bx0 = fminf(s->bx0, s->x[k]), s->bx1 = fmaxf(s->bx1, s->x[k]);
			s->by0 = fminf(s->by0, s->y[k]), s->by1 = fmaxf(s->by1, s->y[k]);
		}
	}
	corners_add(m);
	corners_add(m);                         /* (a corner that a later sector only just got is passed on) */
	/* the portals: an edge with the same two ends in another sector */
	for (int i = 0; i < n; i++) {
		struct cl_sector *s = &m->s[i];
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			int found = 0;
			for (int q = 0; q < CL_OVER; q++)
				s->next[k][q] = -1;
			for (int j = 0; j < n && found < CL_OVER; j++) {
				const struct cl_sector *o = &m->s[j];
				for (int q = 0; j != i && beside(s, o) && q < o->n; q++) {
					int r = (q + 1) % o->n;
					bool same = o->x[q] == s->x[k] && o->y[q] == s->y[k] && o->x[r] == s->x[l] && o->y[r] == s->y[l];
					bool back = o->x[q] == s->x[l] && o->y[q] == s->y[l] && o->x[r] == s->x[k] && o->y[r] == s->y[k];
					/* (one over or under this very room has the same edge, but lies on this side of it) */
					float out = s->turn * o->turn * ((s->x[l] - s->x[k]) * (o->x[r] - o->x[q]) + (s->y[l] - s->y[k]) * (o->y[r] - o->y[q]));
					if ((same || back) && out < 0.0f) {
						s->next[k][found++] = (int16_t)j;
						break;
					}
				}
			}
		}
	}
}

void cl_face(const struct cl_sector *s, float ax, float ay, float bx, float by, float *x, float *y, float *ex, float *ey)
{
	float len = fmaxf(1e-6f, hypotf(bx - ax, by - ay)), ux = (bx - ax) / len, uy = (by - ay) / len, lo = 0.0f, hi = len;
	for (int i = 0; i < s->n; i++) {
		float px = s->x[i] - ax, py = s->y[i] - ay, along = px * ux + py * uy;
		if (fabsf(px * uy - py * ux) < 2e-3f)
			lo = fminf(lo, along), hi = fmaxf(hi, along);
	}
	*x = ax + ux * lo;
	*y = ay + uy * lo;
	*ex = ux * (hi - lo);
	*ey = uy * (hi - lo);
}

bool cl_hung(const struct cl_sector *s, float *x, float *y, float *ex, float *ey)
{
	if (s->kind != CL_DOOR || s->how != CL_DOOR_HINGE || s->swing < 0)
		return false;
	int k = s->swing, l = (k + 1) % s->n;
	cl_face(s, s->x[k], s->y[k], s->x[l], s->y[l], x, y, ex, ey);
	/* the hinges are on the left as seen from the side the leaf opens to */
	float nx = (s->x[k] + s->x[l]) * 0.5f, ny = (s->y[k] + s->y[l]) * 0.5f;
	for (int q = 0; q < s->n; q++)
		nx -= s->x[q] / (float)s->n, ny -= s->y[q] / (float)s->n;
	if (*ey * nx - *ex * ny > 0.0f) {
		*x += *ex, *y += *ey;
		*ex = -*ex, *ey = -*ey;
	}
	return true;
}

bool cl_leaf(const struct cl_sector *s, float *x, float *y, float *ex, float *ey)
{
	float hx, hy, vx, vy, cx = 0.0f, cy = 0.0f;
	if (!cl_hung(s, &hx, &hy, &vx, &vy) || s->high <= s->low || s->ceil <= s->low + 0.002f)
		return false;
	for (int q = 0; q < s->n; q++)
		cx += s->x[q] / (float)s->n, cy += s->y[q] / (float)s->n;
	/* it turns towards the side of its edge away from the door's middle, a right angle when wide open */
	float side = -vy * (hx - cx) + vx * (hy - cy) > 0.0f ? 1.0f : -1.0f;
	float a = side * fminf(1.0f, (s->ceil - s->low) / (s->high - s->low)) * 1.55f, ca = cosf(a), sa = sinf(a);
	*x = hx;
	*y = hy;
	*ex = vx * ca - vy * sa;
	*ey = vx * sa + vy * ca;
	return true;
}

/* a body of radius r, its feet at z, h tall, is put out of the leaves it is in */
static void leaves_push(const struct cl_map *m, float *x, float *y, float z, float r, float h)
{
	for (int i = 0; i < m->hinges; i++) {
		const struct cl_sector *s = &m->s[m->hinge[i]];
		float lx, ly, ex, ey;
		if (z >= s->high || z + h <= s->floor || !cl_leaf(s, &lx, &ly, &ex, &ey))
			continue;
		float u = fminf(1.0f, fmaxf(0.0f, ((*x - lx) * ex + (*y - ly) * ey) / fmaxf(1e-6f, ex * ex + ey * ey)));
		float dx = *x - lx - ex * u, dy = *y - ly - ey * u, d = hypotf(dx, dy);
		float reach = r + CL_LEAF_THICK * 0.5f;
		if (d < reach && d > 1e-4f) {
			*x += dx / d * (reach - d);
			*y += dy / d * (reach - d);
		}
	}
}

/* does a leaf stand in the straight line from a to b? */
static bool leaves_cross(const struct cl_map *m, float ax, float ay, float az, float bx, float by, float bz)
{
	float dx = bx - ax, dy = by - ay;
	for (int i = 0; i < m->hinges; i++) {
		const struct cl_sector *s = &m->s[m->hinge[i]];
		float lx, ly, ex, ey;
		if (!cl_leaf(s, &lx, &ly, &ex, &ey))
			continue;
		float den = dx * ey - dy * ex;
		if (fabsf(den) < 1e-9f)
			continue;
		float t = ((lx - ax) * ey - (ly - ay) * ex) / den, u = ((lx - ax) * dy - (ly - ay) * dx) / den, z = az + (bz - az) * t;
		if (t >= 0.0f && t <= 1.0f && u >= 0.0f && u <= 1.0f && z >= s->floor && z <= s->high)
			return true;
	}
	return false;
}

/* A swinging door opens one way only: out of the house (to the side that has the sky over it), so its leaf is on the widest such face. */
static void hang(const struct cl_map *m, struct cl_sector *s)
{
	float best = -1.0f;
	for (int k = 0; k < s->n; k++) {
		int l = (k + 1) % s->n;
		bool room = false, outdoors = false;
		for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
			const struct cl_sector *o = &m->s[s->next[k][q]];
			if (o->kind == CL_DOOR || o->floor > s->floor + CL_STEP || o->ceil < s->floor + 1.0f)
				continue;                       /* (not the room at the door's own height) */
			room = true;
			outdoors = o->ceil_tex == CL_TEX_SKY;
		}
		if (!room)
			continue;
		float x, y, ex, ey;
		cl_face(s, s->x[k], s->y[k], s->x[l], s->y[l], &x, &y, &ex, &ey);
		float worth = hypotf(ex, ey) + (outdoors ? 1000.0f : 0.0f);
		if (worth > best)
			best = worth, s->swing = k;
	}
}

/* A door with no way of its own gets one: a lift's slides, a house door on the outside swings, a locked one rises, the rest slide. */
static void doors_ready(struct cl_map *m)
{
	for (int i = 0; i < m->n; i++) {
		struct cl_sector *s = &m->s[i];
		if (s->kind != CL_DOOR)
			continue;
		bool outside = false;
		s->swing = -1;
		for (int k = 0; k < s->n; k++)
			for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
				outside |= m->s[s->next[k][q]].ceil_tex == CL_TEX_SKY;
				if (s->swing < 0 && m->s[s->next[k][q]].kind != CL_DOOR)
					s->swing = k;
			}
		if (s->key == CL_KEY_LIFT)
			s->how = CL_DOOR_SLIDE;
		else if (s->how == CL_DOOR_AUTO)
			s->how = outside ? CL_DOOR_HINGE : s->key != CL_KEY_NONE ? CL_DOOR_RISE : CL_DOOR_SLIDE;
		if (s->how == CL_DOOR_HINGE)
			hang(m, s);
		if (s->how == CL_DOOR_HINGE && m->hinges < CL_HINGES)
			m->hinge[m->hinges++] = i;
	}
}

static void lifts_ready(struct cl_map *m)
{
	for (int i = 0; i < m->n; i++) {
		struct cl_sector *s = &m->s[i];
		if (s->kind != CL_DOOR || s->key != CL_KEY_LIFT)
			continue;
		s->lift = -1;
		for (int k = 0; k < s->n; k++)
			for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++)
				if (m->s[s->next[k][q]].stop > 0.0f)
					s->lift = s->next[k][q];
	}
	for (int i = 0; i < m->n; i++) {
		struct cl_sector *s = &m->s[i];
		if (s->stop > 0.0f) {
			s->floor = s->target = fminf(s->high, fmaxf(s->low, 0.0f));
			s->ceil = s->floor + s->cab;
		}
	}
}

/* what lies and stands in a level */
static const struct cl_item k_cellar_items[] = {
	{ .x = 18.8f, .y = 15.0f, .kind = CL_IT_KEY, .key = CL_KEY_BRASS },     /* up on the ledge in the boiler room */
	{ .x = 6.0f, .y = 13.8f, .kind = CL_IT_KEY, .key = CL_KEY_RED },        /* on the coal heap */
	{ .x = 18.2f, .y = 4.6f, .kind = CL_IT_LASER },                        /* the wine cellar */
	{ .x = 18.8f, .y = 14.4f, .kind = CL_IT_FIZZ },                         /* the ledge */
	{ .x = 5.0f, .y = 1.6f, .kind = CL_IT_CORKS }, { .x = 11.8f, .y = 8.4f, .kind = CL_IT_CORKS },
	{ .x = 13.6f, .y = 1.2f, .kind = CL_IT_CORKS }, { .x = 15.1f, .y = 6.4f, .kind = CL_IT_CORKS },
	{ .x = 10.6f, .y = 15.4f, .kind = CL_IT_CORKS }, { .x = 3.6f, .y = 12.6f, .kind = CL_IT_CORKS },
	{ .x = 14.0f, .y = 5.0f, .kind = CL_IT_BOTTLES }, { .x = 7.6f, .y = 10.2f, .kind = CL_IT_BOTTLES },
	{ .x = 18.0f, .y = 15.5f, .kind = CL_IT_BOTTLES },
	{ .x = 8.4f, .y = 1.5f, .kind = CL_IT_FISH }, { .x = 11.8f, .y = 1.6f, .kind = CL_IT_FISH },
	{ .x = 4.5f, .y = 10.2f, .kind = CL_IT_FISH }, { .x = 10.6f, .y = 12.6f, .kind = CL_IT_FISH },
	{ .x = 18.0f, .y = 1.2f, .kind = CL_IT_MILK }, { .x = 15.4f, .y = 15.4f, .kind = CL_IT_MILK },
};

static const struct cl_foe_at k_cellar_foes[] = {
	{ 10.5f, 2.2f, CL_F_MOUSE, 0, 0 }, { 11.0f, 7.8f, CL_F_MOUSE, 0, 0 },         /* the vault, round the corner from the stairs */
	{ 11.8f, 5.0f, CL_F_THROWER, 1, 0 },
	{ 16.0f, 1.6f, CL_F_MOUSE, 0, 0 }, { 17.6f, 4.4f, CL_F_MOUSE, 0, 0 }, { 18.6f, 2.6f, CL_F_THROWER, 0, 0 },   /* the wine cellar */
	{ 16.0f, 3.4f, CL_F_GHOST, 0, 0 },
	{ 15.1f, 7.6f, CL_F_MOUSE, 0, 0 },                                         /* the passage down */
	{ 12.0f, 14.8f, CL_F_MOUSE, 0, 0 }, { 13.8f, 13.4f, CL_F_MOUSE, 1, 0 }, { 12.6f, 15.0f, CL_F_RAT, 1, 0 },    /* the boiler room */
	{ 19.0f, 15.4f, CL_F_THROWER, 1, 0 },                                      /* up on the ledge */
	{ 4.4f, 11.6f, CL_F_MOUSE, 0, 0 }, { 7.0f, 12.4f, CL_F_RAT, 0, 0 }, { 5.0f, 14.0f, CL_F_MOUSE, 0, 0 },       /* the coal room: the red key */
	{ 12.0f, 3.0f, CL_F_MOUSE, 2, 0 }, { 16.5f, 2.8f, CL_F_RAT, 2, 0 }, { 10.6f, 14.0f, CL_F_THROWER, 2, 0 }, { 8.0f, 11.0f, CL_F_MOUSE, 2, 0 },
};

static const struct cl_item k_vaults_items[] = {
	{ .x = 6.5f, .y = 16.6f, .kind = CL_IT_KEY, .key = CL_KEY_BRASS },
	{ .x = 18.2f, .y = 1.0f, .kind = CL_IT_KEY, .key = CL_KEY_RED },
	{ .x = 10.2f, .y = 1.0f, .kind = CL_IT_LASER }, { .x = 12.8f, .y = 1.0f, .kind = CL_IT_FIZZ },
	{ .x = 4.2f, .y = 10.4f, .kind = CL_IT_CORKS }, { .x = 3.6f, .y = 0.8f, .kind = CL_IT_CORKS }, { .x = 3.6f, .y = 16.8f, .kind = CL_IT_CORKS },
	{ .x = 10.4f, .y = 6.6f, .kind = CL_IT_CORKS }, { .x = 10.4f, .y = 9.4f, .kind = CL_IT_CORKS },
	{ .x = 4.4f, .y = 0.8f, .kind = CL_IT_BOTTLES }, { .x = 17.4f, .y = 9.4f, .kind = CL_IT_BOTTLES },
	{ .x = 8.4f, .y = 5.6f, .kind = CL_IT_FISH }, { .x = 9.4f, .y = 16.8f, .kind = CL_IT_FISH }, { .x = 17.4f, .y = 6.6f, .kind = CL_IT_FISH },
	{ .x = 7.8f, .y = 0.8f, .kind = CL_IT_MILK }, { .x = 13.0f, .y = 2.0f, .kind = CL_IT_MILK },
};

static const struct cl_foe_at k_vaults_foes[] = {
	{ 7.5f, 7.0f, CL_F_GHOST, 0, 0 }, { 8.0f, 6.0f, CL_F_MOUSE, 0, 0 }, { 8.0f, 10.0f, CL_F_MOUSE, 0, 0 }, { 7.0f, 8.0f, CL_F_MOUSE, 2, 0 },       /* the hall */
	{ 9.0f, 1.0f, CL_F_THROWER, 0, 0 }, { 4.0f, 1.2f, CL_F_MOUSE, 0, 0 }, { 10.4f, 1.4f, CL_F_RAT, 2, 0 },       /* the north racks */
	{ 4.0f, 15.0f, CL_F_RAT, 0, 0 }, { 8.6f, 15.4f, CL_F_MOUSE, 0, 0 }, { 8.0f, 17.0f, CL_F_THROWER, 2, 0 },     /* the south room */
	{ 12.0f, 7.0f, CL_F_MOUSE, 0, 0 }, { 13.0f, 9.2f, CL_F_MOUSE, 0, 0 }, { 15.5f, 7.0f, CL_F_RAT, 1, 0 }, { 17.0f, 8.0f, CL_F_THROWER, 0, 0 },
	{ 14.0f, 9.0f, CL_F_MOUSE, 1, 0 }, { 16.5f, 9.0f, CL_F_MOUSE, 2, 0 },                                      /* the gallery */
	{ 16.5f, 1.4f, CL_F_THROWER, 0, 0 }, { 13.6f, 1.2f, CL_F_MOUSE, 1, 0 }, { 17.6f, 1.8f, CL_F_RAT, 2, 0 },     /* the loft */
};

static const struct cl_item k_works_items[] = {
	{ .x = 19.0f, .y = 1.2f, .kind = CL_IT_KEY, .key = CL_KEY_BRASS },
	{ .x = 2.0f, .y = 14.2f, .kind = CL_IT_KEY, .key = CL_KEY_RED },
	{ .x = 15.2f, .y = 1.2f, .kind = CL_IT_LASER }, { .x = 19.0f, .y = 7.2f, .kind = CL_IT_FIZZ },
	{ .x = 2.4f, .y = 0.9f, .kind = CL_IT_CORKS }, { .x = 8.8f, .y = 7.2f, .kind = CL_IT_CORKS }, { .x = 15.2f, .y = 7.2f, .kind = CL_IT_CORKS },
	{ .x = 8.0f, .y = 12.2f, .kind = CL_IT_CORKS }, { .x = 16.2f, .y = 9.4f, .kind = CL_IT_CORKS }, { .x = 4.8f, .y = 8.8f, .kind = CL_IT_CORKS },
	{ .x = 8.8f, .y = 1.0f, .kind = CL_IT_BOTTLES }, { .x = 16.2f, .y = 12.2f, .kind = CL_IT_BOTTLES }, { .x = 4.8f, .y = 14.2f, .kind = CL_IT_BOTTLES },
	{ .x = 12.0f, .y = 1.0f, .kind = CL_IT_FISH }, { .x = 19.0f, .y = 4.0f, .kind = CL_IT_FISH }, { .x = 8.0f, .y = 9.4f, .kind = CL_IT_FISH },
	{ .x = 1.6f, .y = 8.6f, .kind = CL_IT_MILK }, { .x = 12.0f, .y = 12.4f, .kind = CL_IT_MILK },
};

static const struct cl_foe_at k_works_foes[] = {
	{ 12.5f, 5.0f, CL_F_GHOST, 0, 0 }, { 11.0f, 3.0f, CL_F_MOUSE, 0, 0 }, { 11.0f, 6.0f, CL_F_MOUSE, 0, 0 }, { 14.0f, 2.0f, CL_F_THROWER, 0, 0 },
	{ 14.0f, 6.0f, CL_F_RAT, 0, 0 }, { 13.0f, 4.0f, CL_F_MOUSE, 1, 0 }, { 15.0f, 4.0f, CL_F_MOUSE, 2, 0 }, { 10.0f, 7.0f, CL_F_RAT, 2, 0 },    /* the hall */
	{ 19.0f, 2.6f, CL_F_THROWER, 0, 0 }, { 19.0f, 6.0f, CL_F_THROWER, 1, 0 },                                  /* the catwalk */
	{ 9.0f, 11.0f, CL_F_MOUSE, 0, 0 }, { 14.0f, 11.6f, CL_F_RAT, 0, 0 }, { 15.6f, 10.0f, CL_F_THROWER, 0, 0 },
	{ 11.0f, 12.0f, CL_F_MOUSE, 1, 0 }, { 13.0f, 9.6f, CL_F_MOUSE, 2, 0 },                                     /* the coal store */
	{ 3.0f, 10.0f, CL_F_RAT, 0, 0 }, { 3.0f, 13.0f, CL_F_RAT, 1, 0 }, { 1.8f, 11.6f, CL_F_THROWER, 0, 0 }, { 4.4f, 12.0f, CL_F_MOUSE, 0, 0 },
	{ 2.0f, 9.6f, CL_F_RAT, 2, 0 },                                                                         /* the furnace */
};

/* the yard: everything is a rectangle. A wall of a house is a sector that only exists over the roof; a window, a door or a balcony adds a storey to it. */
static const struct spec k_yard[] = {
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(1.0f, 1.0f, 12.45f, 8.5f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_COBBLE, CL_TEX_SKY, ROOM(1.0f, 8.5f, 12.45f, 10.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(1.0f, 10.0f, 4.0f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(8.0f, 10.0f, 12.45f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(4.0f, 10.0f, 8.0f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(4.0f, 18.0f, 8.0f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(12.45f, 1.0f, 14.0f, 7.65f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(12.45f, 10.85f, 14.0f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(14.0f, 1.0f, 24.0f, 4.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(14.0f, 14.0f, 24.0f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(24.0f, 1.0f, 30.0f, 9.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_COBBLE, CL_TEX_SKY, ROOM(24.0f, 9.0f, 30.0f, 11.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_GRASS, CL_TEX_SKY, ROOM(24.0f, 11.0f, 30.0f, 20.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.3f, 5.8f, 23.7f, 13.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 5.6f, 0.8f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.3f, 5.8f, 23.7f, 13.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.3f, 5.8f, 23.7f, 13.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.3f, 4.3f, 18.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 5.6f, 0.8f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.3f, 4.3f, 18.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.3f, 4.3f, 18.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(22.0f, 4.3f, 23.7f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 5.6f, 0.8f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(22.0f, 4.3f, 23.7f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(22.0f, 4.3f, 23.7f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.1875f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(18.0f, 4.3f, 18.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(18.0f, 4.3f, 18.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.375f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(18.25f, 4.3f, 18.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(18.25f, 4.3f, 18.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5625f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(18.5f, 4.3f, 18.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(18.5f, 4.3f, 18.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.75f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(18.75f, 4.3f, 19.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(18.75f, 4.3f, 19.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.9375f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(19.0f, 4.3f, 19.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(19.0f, 4.3f, 19.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 1.125f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(19.25f, 4.3f, 19.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(19.25f, 4.3f, 19.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 1.3125f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(19.5f, 4.3f, 19.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(19.5f, 4.3f, 19.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 1.5f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(19.75f, 4.3f, 20.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(19.75f, 4.3f, 20.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 1.6875f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(20.0f, 4.3f, 20.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(20.0f, 4.3f, 20.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 1.875f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(20.25f, 4.3f, 20.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(20.25f, 4.3f, 20.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.0625f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(20.5f, 4.3f, 20.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(20.5f, 4.3f, 20.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.25f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(20.75f, 4.3f, 21.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(20.75f, 4.3f, 21.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.4375f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(21.0f, 4.3f, 21.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(21.0f, 4.3f, 21.25f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.625f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(21.25f, 4.3f, 21.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(21.25f, 4.3f, 21.5f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.8125f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(21.5f, 4.3f, 21.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(21.5f, 4.3f, 21.75f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 5.6f, 0.75f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(21.75f, 4.3f, 22.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(21.75f, 4.3f, 22.0f, 5.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 4.0f, 14.3f, 6.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 7.2f, 14.3f, 8.5f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 10.0f, 14.3f, 11.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 12.2f, 14.3f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(14.0f, 6.0f, 14.3f, 7.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(14.0f, 6.0f, 14.3f, 7.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 6.0f, 14.3f, 7.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(14.0f, 11.0f, 14.3f, 12.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(14.0f, 11.0f, 14.3f, 12.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 11.0f, 14.3f, 12.2f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.2f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.0f, 8.5f, 14.3f, 10.0f), CL_DOOR, CL_KEY_NONE, 0 },
	{ 3.0f, 5.2f, 0.8f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM, ROOM(14.0f, 8.5f, 14.3f, 10.0f), CL_DOOR, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.0f, 8.5f, 14.3f, 10.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.3f, 4.0f, 23.7f, 4.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(16.0f, 13.7f, 17.4f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(16.0f, 13.7f, 17.4f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(16.0f, 13.7f, 17.4f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(20.4f, 13.7f, 21.8f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(20.4f, 13.7f, 21.8f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(20.4f, 13.7f, 21.8f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(14.3f, 13.7f, 16.0f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(17.4f, 13.7f, 20.4f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(21.8f, 13.7f, 23.7f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 13.7f, 24.0f, 14.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 4.0f, 24.0f, 4.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 4.3f, 24.0f, 7.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 8.4f, 24.0f, 10.6f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 12.0f, 24.0f, 13.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(23.7f, 7.0f, 24.0f, 8.4f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(23.7f, 7.0f, 24.0f, 8.4f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 7.0f, 24.0f, 8.4f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.5f, 2.0f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(23.7f, 10.6f, 24.0f, 12.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.8f, 4.8f, 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK, ROOM(23.7f, 10.6f, 24.0f, 12.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 5.9f, 14.0f, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY, ROOM(23.7f, 10.6f, 24.0f, 12.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_GRASS, CL_TEX_PLANK, ROOM(12.6f, 7.8f, 14.0f, 8.5f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.6f, 7.8f, 14.0f, 8.5f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_COBBLE, CL_TEX_PLANK, ROOM(12.6f, 8.5f, 14.0f, 10.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.6f, 8.5f, 14.0f, 10.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_GRASS, CL_TEX_PLANK, ROOM(12.6f, 10.0f, 14.0f, 10.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.0f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.6f, 10.0f, 14.0f, 10.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_GRASS, CL_TEX_PLANK, ROOM(12.45f, 7.8f, 12.6f, 10.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.9f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.45f, 7.8f, 12.6f, 10.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_GRASS, CL_TEX_PLANK, ROOM(12.45f, 7.65f, 14.0f, 7.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.9f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.45f, 7.65f, 14.0f, 7.8f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.7f, 0.8f, CL_TEX_PLANK, CL_TEX_GRASS, CL_TEX_PLANK, ROOM(12.45f, 10.7f, 14.0f, 10.85f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 3.9f, 14.0f, 1.0f, CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY, ROOM(12.45f, 10.7f, 14.0f, 10.85f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.4f, 0.7f, CL_TEX_LOGS, CL_TEX_DIRT, CL_TEX_BEAM, ROOM(4.3f, 14.3f, 7.7f, 17.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(4.3f, 14.3f, 7.7f, 17.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(4.0f, 14.0f, 5.3f, 14.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(6.7f, 14.0f, 8.0f, 14.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(4.0f, 17.7f, 8.0f, 18.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(4.0f, 14.3f, 4.3f, 17.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(7.7f, 14.3f, 8.0f, 17.7f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.4f, 0.7f, CL_TEX_LOGS, CL_TEX_DIRT, CL_TEX_BEAM, ROOM(5.3f, 14.0f, 6.7f, 14.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 2.7f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(5.3f, 14.0f, 6.7f, 14.3f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 2.4f, 1.0f, CL_TEX_LOGS, CL_TEX_COBBLE, CL_TEX_PLANK, ROOM(30.0f, 9.0f, 30.4f, 11.0f), CL_DOOR, CL_KEY_BRASS, 0 },
	{ 2.6f, 14.0f, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY, ROOM(30.0f, 9.0f, 30.4f, 11.0f), CL_PLAIN, CL_KEY_NONE, 0 },
	{ 0.0f, 14.0f, 1.0f, CL_TEX_OPEN, CL_TEX_COBBLE, CL_TEX_SKY, ROOM(30.4f, 9.0f, 32.0f, 11.0f), CL_EXIT, CL_KEY_NONE, 0 },
};
static const struct cl_item k_yard_items[] = {
	{ .x = 27.0f, .y = 14.0f, .kind = CL_IT_MINI },
	{ .x = 21.0f, .y = 3.0f, .kind = CL_IT_AUTO },
	{ .x = 13.2f, .y = 9.2f, .z = 3, .kind = CL_IT_KEY, .key = CL_KEY_BRASS },   /* on the balcony */
	{ .x = 6.0f, .y = 16.4f, .kind = CL_IT_LASER }, { .x = 21.0f, .y = 11.0f, .z = 3, .kind = CL_IT_FIZZ },
	{ .x = 16.0f, .y = 12.0f, .kind = CL_IT_FISH }, { .x = 27.0f, .y = 3.0f, .kind = CL_IT_FISH },
	{ .x = 16.0f, .y = 7.0f, .z = 3, .kind = CL_IT_MILK }, { .x = 5.0f, .y = 3.0f, .kind = CL_IT_CORKS },
	{ .x = 22.0f, .y = 7.0f, .kind = CL_IT_CORKS }, { .x = 27.0f, .y = 17.0f, .kind = CL_IT_BOTTLES },
};
static const struct cl_foe_at k_yard_foes[] = {
	{ 9.0f, 3.0f, CL_F_MOUSE, 0, 0 }, { 10.0f, 17.0f, CL_F_MOUSE, 0, 0 }, { 6.0f, 15.6f, CL_F_RAT, 0, 0 },
	{ 20.0f, 9.0f, CL_F_MOUSE, 0, 0 }, { 19.0f, 10.0f, CL_F_GHOST, 0, 3 },
	{ 17.0f, 11.5f, CL_F_MOUSE, 0, 3 }, { 21.5f, 12.0f, CL_F_MOUSE, 0, 3 }, { 22.0f, 7.0f, CL_F_THROWER, 0, 3 }, { 16.0f, 6.8f, CL_F_RAT, 1, 3 }, { 26.0f, 6.0f, CL_F_THROWER, 0, 0 },
	{ 26.0f, 15.0f, CL_F_RAT, 1, 0 }, { 18.0f, 17.0f, CL_F_MOUSE, 1, 0 }, { 17.0f, 7.0f, CL_F_THROWER, 2, 3 },
};

/* level 5: the tall house (the rooms are made by `tower`); the cat starts on the fifth floor */
static const struct cl_item k_tower_items[] = {
	{ .x = 11.0f, .y = 9.0f, .z = 3, .kind = CL_IT_MINI },
	{ .x = 11.0f, .y = 9.0f, .z = 9, .kind = CL_IT_AUTO },
	{ .x = 11.0f, .y = 17.0f, .z = 12, .kind = CL_IT_CORKS }, { .x = 24.5f, .y = 9.2f, .z = 12, .kind = CL_IT_FISH },
	{ .x = 24.5f, .y = 10.5f, .z = 9, .kind = CL_IT_LASER }, { .x = 11.0f, .y = 18.8f, .z = 9, .kind = CL_IT_FISH },
	{ .x = 24.5f, .y = 9.2f, .z = 6, .kind = CL_IT_KEY, .key = CL_KEY_BRASS },  /* (out of the way of the stairs) */
	{ .x = 11.0f, .y = 9.0f, .z = 6, .kind = CL_IT_MILK }, { .x = 24.5f, .y = 9.2f, .z = 3, .kind = CL_IT_FIZZ },
	{ .x = 11.0f, .y = 18.8f, .z = 3, .kind = CL_IT_BOTTLES }, { .x = 24.5f, .y = 18.8f, .z = 0, .kind = CL_IT_FISH },
	{ .x = 4.0f, .y = 4.0f, .kind = CL_IT_CORKS }, { .x = 34.0f, .y = 24.0f, .kind = CL_IT_MILK },
};
static const struct cl_foe_at k_tower_foes[] = {
	{ 22.0f, 14.0f, CL_F_MOUSE, 0, 12 }, { 23.0f, 17.0f, CL_F_MOUSE, 2, 12 },
	{ 22.0f, 12.0f, CL_F_MOUSE, 0, 9 }, { 14.0f, 14.0f, CL_F_THROWER, 0, 9 }, { 23.0f, 16.0f, CL_F_GHOST, 2, 9 },
	{ 14.0f, 14.0f, CL_F_RAT, 0, 6 }, { 22.0f, 11.0f, CL_F_MOUSE, 0, 6 }, { 23.0f, 16.0f, CL_F_THROWER, 1, 6 },
	{ 22.0f, 14.0f, CL_F_THROWER, 0, 3 }, { 13.0f, 13.0f, CL_F_MOUSE, 0, 3 }, { 14.0f, 16.0f, CL_F_GHOST, 1, 3 },
	{ 14.0f, 14.0f, CL_F_RAT, 0, 0 }, { 22.0f, 16.0f, CL_F_MOUSE, 0, 0 }, { 22.0f, 11.0f, CL_F_RAT, 2, 0 },
	{ 32.0f, 10.0f, CL_F_MOUSE, 0, 0 }, { 33.0f, 20.0f, CL_F_THROWER, 0, 0 }, { 6.0f, 22.0f, CL_F_RAT, 2, 0 },
};

/* level 6: the village (the land and the buildings are made by `village`); north is towards smaller y */
static const struct cl_item k_village_items[] = {
	{ .x = 24.0f, .y = 16.0f, .z = -3, .kind = CL_IT_MINI },      /* (under the house) */
	{ .x = 10.5f, .y = 25.5f, .z = -3, .kind = CL_IT_AUTO },
	{ .x = 14.5f, .y = 27.0f, .z = -3, .kind = CL_IT_CORKS }, { .x = 27.0f, .y = 19.0f, .z = -3, .kind = CL_IT_FISH },
	{ .x = 45.0f, .y = 19.0f, .z = -3, .kind = CL_IT_MILK },
	{ .x = 8.0f, .y = 24.0f, .kind = CL_IT_CORKS }, { .x = 14.8f, .y = 24.0f, .kind = CL_IT_FISH },
	{ .x = 24.0f, .y = 18.0f, .kind = CL_IT_LASER }, { .x = 26.8f, .y = 13.0f, .z = 3, .kind = CL_IT_MILK },
	{ .x = 29.5f, .y = 25.0f, .kind = CL_IT_FISH }, { .x = 45.5f, .y = 13.5f, .kind = CL_IT_FIZZ },
	{ .x = 49.5f, .y = 18.2f, .kind = CL_IT_BOTTLES }, { .x = 45.5f, .y = 15.0f, .z = 3, .kind = CL_IT_FISH }, { .x = 39.0f, .y = 24.5f, .kind = CL_IT_CORKS },
};
static const struct cl_foe_at k_village_foes[] = {
	/* the barn */
	/* the cellars */
	{ 8.0f, 25.0f, CL_F_RAT, 0, -3 }, { 13.0f, 26.0f, CL_F_MOUSE, 0, -3 }, { 24.0f, 17.0f, CL_F_RAT, 0, -3 }, { 26.0f, 15.0f, CL_F_MOUSE, 1, -3 },
	{ 46.0f, 17.0f, CL_F_RAT, 0, -3 }, { 50.0f, 18.0f, CL_F_MOUSE, 0, -3 },
	{ 8.0f, 25.0f, CL_F_MOUSE, 0, 0 }, { 13.5f, 24.0f, CL_F_RAT, 0, 0 }, { 10.0f, 23.5f, CL_F_MOUSE, 1, 0 }, { 12.0f, 26.0f, CL_F_RAT, 2, 0 },
	/* the house, both floors */
	{ 22.0f, 16.0f, CL_F_RAT, 0, 0 }, { 26.0f, 17.0f, CL_F_MOUSE, 0, 0 }, { 24.0f, 18.0f, CL_F_THROWER, 1, 3 }, { 22.0f, 17.0f, CL_F_RAT, 0, 3 },
	{ 26.0f, 16.0f, CL_F_MOUSE, 2, 3 },
	/* the mill */
	{ 46.5f, 15.0f, CL_F_RAT, 0, 0 }, { 50.0f, 16.0f, CL_F_RAT, 0, 0 }, { 48.0f, 15.0f, CL_F_THROWER, 0, 0 }, { 47.0f, 17.0f, CL_F_MOUSE, 1, 0 },
	{ 49.5f, 14.0f, CL_F_RAT, 2, 0 },
};

/* where each building stands: what lives there belongs to it */
static const float k_houses[3][4] = { { 6, 21, 16, 28 }, { 20, 12, 28, 20 }, { 44, 12, 52, 20 } };
static const float k_sheds[2][4] = { { 24, 9.6f, 28, 12 }, { 44, 10, 49, 12 } };       /* (against the north walls of the house and the mill) */


static const struct {
	const char *name;
	const struct spec *spec;
	const struct cl_item *items;
	const struct cl_foe_at *foes;
	int n, n_items, n_foes;
	float x, y, yaw, z;
} k_levels[CL_LEVELS] = {
	{ "The Cellar", NULL, NULL, NULL, 0, 0, 0, 1, 5, 0, 0 },
	{ "The Yard", k_yard, k_yard_items, k_yard_foes, COUNT(k_yard), COUNT(k_yard_items), COUNT(k_yard_foes), 2.5f, 9.25f, 0, 0 },
	{ "The Tall House", NULL, k_tower_items, k_tower_foes, 0, COUNT(k_tower_items), COUNT(k_tower_foes), 11.5f, 14.0f, 0, 12 },
	{ "The Village", NULL, k_village_items, k_village_foes, 0, COUNT(k_village_items), COUNT(k_village_foes), 10.8f, 40.0f, -1.5708f, 0 },
};

const char *cl_level_name(int level)
{
	if (level == CL_WORLD)
		return "The world";
	return k_levels[level >= 0 && level < CL_LEVELS ? level : 0].name;
}

static void map_fill(struct cl_map *m, const struct cl_item *items, int n_items, const struct cl_foe_at *foes, int n_foes)
{
	for (int i = 0; i < n_items && m->items < CL_ITEMS; i++)
		m->item[m->items++] = items[i];
	for (int i = 0; i < n_foes && m->foes < CL_FOES; i++) {
		const struct cl_foe_at *f = &foes[i];
		if (f->from > m->skill || f->type < 0 || f->type >= CL_F_N)
			continue;
		struct cl_foe *o = &m->foe[m->foes++];
		*o = (struct cl_foe){ .x = f->x, .y = f->y, .yaw = (float)M_PI, .type = f->type, .hp = cl_foe_kinds[f->type].hp };
		o->sector = cl_sector_z(m, o->x, o->y, f->z);
		o->sector = o->sector < 0 ? 0 : o->sector;
		o->z = m->s[o->sector].floor;
	}
}

static void map_begin(struct cl_map *m, const struct spec *sp, int n, int level, int skill, float x, float y, float yaw)
{
	memset(m, 0, sizeof *m);
	map_build(m, sp, n);
	lifts_ready(m);
	doors_ready(m);
	m->level = level;
	m->skill = skill >= 0 && skill < CL_SKILLS ? skill : CL_CAT;
	m->start_x = x;
	m->start_y = y;
	m->start_yaw = yaw;
}

/* (corners that are meant to be one are to the bit the same, or the edge between them is a point) */
#define SNAP(v) (roundf((v) * 20.0f) / 20.0f)

static void box(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float floor, float ceil, float light, int wall, int floor_tex,
                int ceil_tex)
{
	if (*n < CL_SECTORS)
		sp[(*n)++] = (struct spec){ .floor = floor, .ceil = ceil, .light = light, .wall = wall, .floor_tex = floor_tex, .ceil_tex = ceil_tex,
		                            .pt = ROOM(SNAP(x0), SNAP(y0), SNAP(x1), SNAP(y1)) };
}


/* ---- furniture: a piece is a block that stands in a room; the cat can jump on the low ones */
enum { F_BED, F_TABLE, F_SOFA, F_CABINET, F_BOOKS, F_STOVE, F_CRATES, F_N };

struct piece {
	float x0, y0, x1, y1, h;
	int side, top;
	float under;                    /* > 0: open below this height (a table top, a seat) */
	int prop;                       /* CL_DECO_* + 1 standing on it */
};

static struct cl_map g_props;           /* where the builders put what is not a room: trees, candles, jugs */

#define PIECES 20
#define CABIN 2.4f              /* the height of a lift's cabin */
#define FLIGHT_STEPS 16         /* a storey of 3 m: steps low enough for a cat */
#define STEP_DEEP 0.25f
#define STEP_RISE 0.1875f

/* what stands in a slot x0 .. x1 along a wall that is at y = wall, the room lying towards `in` (+1 or -1) */
static int furnish(struct piece *p, int n, int kind, float x0, float x1, float wall, float in)
{
#define PIECE(a, b, d0, d1, h_, side_, top_, under_, prop_)                                                                              \
	do {                                                                                                                              \
		if (n < PIECES)                                                                                                           \
			p[n++] = (struct piece){ a, fminf(wall + in * (d0), wall + in * (d1)), b, fmaxf(wall + in * (d0), wall + in * (d1)), h_, side_, top_, under_, prop_ }; \
	} while (0)
#define PUT(a, b, d0, d1, h_, side_, top_) PIECE(a, b, d0, d1, h_, side_, top_, 0.0f, 0)
	float w = x1 - x0;
	switch (kind) {
	case F_BED: {                           /* a headboard, a white pillow, a red blanket, a footboard */
		float len = fminf(w, 2.1f);
		PUT(x0, x0 + 0.1f, 0, 1.3f, 1.05f, CL_TEX_CABINET, CL_TEX_PLANK);
		PUT(x0 + 0.1f, x0 + 0.5f, 0, 1.3f, 0.58f, CL_TEX_LINEN, CL_TEX_LINEN);
		PUT(x0 + 0.5f, x0 + len - 0.1f, 0, 1.3f, 0.48f, CL_TEX_BLANKET, CL_TEX_BLANKET);
		PUT(x0 + len - 0.1f, x0 + len, 0, 1.3f, 0.7f, CL_TEX_CABINET, CL_TEX_PLANK);
		break;
	}
	case F_TABLE: {                         /* two legs and a top with a candle on it; a chair where there is room */
		float len = fminf(w, 2.0f), top = len > 1.4f ? len - 0.6f : len;
		PUT(x0, x0 + 0.1f, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK);
		PIECE(x0 + 0.1f, x0 + top - 0.1f, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK, 0.55f, (x0 > 30.0f ? CL_DECO_JUG : CL_DECO_CANDLE) + 1);
		PUT(x0 + top - 0.1f, x0 + top, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK);
		if (len > 1.4f) {
			float c = x0 + top + 0.15f;
			PUT(c, c + 0.05f, 0.25f, 0.65f, 0.42f, CL_TEX_CABINET, CL_TEX_PLANK);
			PIECE(c + 0.05f, c + 0.35f, 0.25f, 0.65f, 0.42f, CL_TEX_CABINET, CL_TEX_PLANK, 0.34f, 0);
			PUT(c + 0.35f, c + 0.45f, 0.25f, 0.65f, 0.95f, CL_TEX_CABINET, CL_TEX_PLANK);
		}
		break;
	}
	case F_SOFA: {                          /* the back against the wall, two arms, the seat between them, a rug before it */
		float len = fminf(w, 2.0f);
		PUT(x0, x0 + len, 0, 0.25f, 0.95f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0, x0 + 0.2f, 0.25f, 0.9f, 0.65f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + 0.2f, x0 + len - 0.2f, 0.25f, 0.9f, 0.45f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + len - 0.2f, x0 + len, 0.25f, 0.9f, 0.65f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + 0.1f, x0 + len - 0.1f, 1.15f, 2.0f, 0.0f, CL_TEX_PLANK, CL_TEX_RUG);
		break;
	}
	case F_CABINET:
		PIECE(x0, x0 + fminf(w, 1.2f), 0, 0.5f, 1.6f, CL_TEX_CABINET, CL_TEX_PLANK, 0.0f, CL_DECO_POT + 1);
		break;
	case F_BOOKS:
		PUT(x0, x0 + fminf(w, 1.8f), 0, 0.4f, 2.2f, CL_TEX_BOOKS, CL_TEX_PLANK);
		break;
	case F_STOVE:                           /* the oven with a jug on it, its brick chimney behind */
		PUT(x0 + 0.3f, x0 + 0.6f, 0, 0.2f, 2.5f, CL_TEX_BRICK, CL_TEX_BRICK);
		PIECE(x0, x0 + fminf(w, 0.9f), 0.2f, 0.75f, 0.85f, CL_TEX_OVEN, CL_TEX_METAL, 0.0f, CL_DECO_JUG + 1);
		break;
	case F_CRATES:
		PUT(x0, x0 + 0.6f, 0, 0.8f, 1.2f, CL_TEX_LOGS, CL_TEX_PLANK);
		PUT(x0 + 0.6f, x0 + fminf(w, 1.4f), 0, 0.8f, 0.6f, CL_TEX_LOGS, CL_TEX_PLANK);
		break;
	}
#undef PUT
#undef PIECE
	return n;
}

static int by_value(const void *a, const void *b) { return (*(const float *)a > *(const float *)b) - (*(const float *)a < *(const float *)b); }

static void prop(int kind, float x, float y, float z)
{
	if (g_props.decos < CL_DECOS)
		g_props.deco[g_props.decos++] = (struct cl_deco){ .x = x, .y = y, .z = z, .kind = kind };
}

/* a room with its pieces: cut along every piece's sides into rectangles, those of the floor in a row joined */
static void room_of(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float z, const struct piece *p, int pieces, int wall)
{
	float xs[2 * PIECES + 2] = { x0, x1 }, ys[2 * PIECES + 2] = { y0, y1 };
	int nx = 2, ny = 2;
	for (int i = 0; i < pieces; i++) {
		xs[nx++] = p[i].x0;
		xs[nx++] = p[i].x1;
		ys[ny++] = p[i].y0;
		ys[ny++] = p[i].y1;
	}
	for (int i = 0; i < pieces; i++)
		if (p[i].prop)
			prop(p[i].prop - 1, (p[i].x0 + p[i].x1) * 0.5f, (p[i].y0 + p[i].y1) * 0.5f, z + p[i].h);
	qsort(xs, (size_t)nx, sizeof xs[0], by_value);
	qsort(ys, (size_t)ny, sizeof ys[0], by_value);
	for (int j = 0; j + 1 < ny; j++) {
		if (ys[j + 1] - ys[j] < 0.01f)
			continue;
		float from = xs[0];
		for (int i = 0; i + 1 < nx; i++) {
			if (xs[i + 1] - xs[i] < 0.01f)
				continue;
			float mx = (xs[i] + xs[i + 1]) * 0.5f, my = (ys[j] + ys[j + 1]) * 0.5f;
			const struct piece *on = NULL;
			for (int k = 0; k < pieces; k++)
				if (mx > p[k].x0 && mx < p[k].x1 && my > p[k].y0 && my < p[k].y1)
					on = &p[k];
			if (!on)
				continue;
			if (xs[i] - from > 0.01f)
				box(sp, n, from, ys[j], xs[i], ys[j + 1], z, z + 2.7f, 0.75f, wall, CL_TEX_PLANK, CL_TEX_BEAM);
			box(sp, n, xs[i], ys[j], xs[i + 1], ys[j + 1], z + on->h, z + 2.7f, 0.75f, wall | (on->side + 1) << 8, on->top, CL_TEX_BEAM);
			if (on->under > 0.0f)
				box(sp, n, xs[i], ys[j], xs[i + 1], ys[j + 1], z, z + on->under, 0.55f, wall | (on->side + 1) << 8, CL_TEX_PLANK, CL_TEX_PLANK);
			from = xs[i + 1];
		}
		if (x1 - from > 0.01f)
			box(sp, n, from, ys[j], x1, ys[j + 1], z, z + 2.7f, 0.75f, wall, CL_TEX_PLANK, CL_TEX_BEAM);
	}
}

/* ---- pitched roofs: the rooms over a house have a sloping floor, two planes that meet at a ridge running east and west. The house's own wall goes from
 * the ground up to them, so the gable ends come out as triangles. */
#define ROOF_RISE 1.8f
static float g_rise = ROOF_RISE;       /* (the builders set it for a steeper or a flatter house) */

static void roof(struct spec *sp, int *n, const float *house, float x0, float y0, float x1, float y1, float eave, int wall)
{
	float mid = (house[1] + house[3]) * 0.5f, slope = g_rise / (mid - house[1]);
	for (int south = 0; south < 2; south++) {
		float a = south ? fmaxf(y0, mid) : y0, b = south ? y1 : fminf(y1, mid);
		if (b - a < 0.06f)
			continue;
		box(sp, n, x0, a, x1, b, eave, CL_SKY_H, south ? 1.05f : 0.85f, wall, CL_TEX_ROOF, CL_TEX_SKY);
		if (*n <= CL_SECTORS) {
			sp[*n - 1].top = south ? -slope : slope;
			sp[*n - 1].key = (int)lroundf((south ? house[3] : house[1]) * 100.0f);
		}
	}
}

static void doorway(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float z, int wall, int key)
{
	box(sp, n, x0, y0, x1, y1, z, z + 2.2f, 0.8f, wall, CL_TEX_PLANK, CL_TEX_BEAM);
	if (*n <= CL_SECTORS) {
		sp[*n - 1].kind = CL_DOOR;
		sp[*n - 1].key = key;
	}
}

static void land(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float z, int floor_tex)
{
	box(sp, n, x0, y0, x1, y1, z, z + CL_SKY_H, 1.0f, CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8, floor_tex, CL_TEX_SKY);
}

static void room(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float z, float high, int wall, int floor_tex)
{
	box(sp, n, x0, y0, x1, y1, z, z + high, 0.75f, wall, floor_tex, CL_TEX_BEAM);
}

/* a tree or a bush */
static void plant(struct cl_map *m, const float (*at)[3], int count, float z)
{
	for (int i = 0; i < count && m->decos < CL_DECOS; i++)
		m->deco[m->decos++] = (struct cl_deco){ .x = at[i][0], .y = at[i][1], .z = z, .kind = (int)at[i][2] };
}

/* Under a step that stands high enough there is room: the flight is not a solid block. `base` is the floor the flight starts from. */
#define STEP_THICK (2.0f * STEP_RISE)       /* (the step, and one more block under it) */
static void under(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float base, float top, float light, int wall, int floor_tex)
{
	if (top - STEP_THICK - base >= CL_HEIGHT + 0.05f)         /* (lower than the cat: stays solid) */
		box(sp, n, x0, y0, x1, y1, base, top - STEP_THICK, light * 0.7f, wall, floor_tex, CL_TEX_BEAM);
}

/* ---- level 1: the three cellars one after the other, and up into a house -------------------------------------------- */
#define HOME 2.6f               /* the house's ground floor, over the boiler works' -0.4 */

static void shifted(struct spec *sp, int *n, struct cl_item *items, int *n_items, struct cl_foe_at *foes, int *n_foes, int part, float dx, float dy)
{
	static const struct {
		const struct spec *spec;
		const struct cl_item *items;
		const struct cl_foe_at *foes;
		int n, n_items, n_foes;
	} parts[3] = {
		{ k_cellar, k_cellar_items, k_cellar_foes, COUNT(k_cellar), COUNT(k_cellar_items), COUNT(k_cellar_foes) },
		{ k_vaults, k_vaults_items, k_vaults_foes, COUNT(k_vaults), COUNT(k_vaults_items), COUNT(k_vaults_foes) },
		{ k_works, k_works_items, k_works_foes, COUNT(k_works), COUNT(k_works_items), COUNT(k_works_foes) },
	};
	for (int i = 0; i < parts[part].n && *n < CL_SECTORS; i++) {
		struct spec *s = &sp[(*n)++];
		*s = parts[part].spec[i];
		if (s->kind == CL_EXIT)
			s->kind = CL_PLAIN;             /* (the way out is the way on) */
		for (int k = 0; k < CL_EDGES && (s->pt[k][0] != 0.0f || s->pt[k][1] != 0.0f); k++) {
			s->pt[k][0] = SNAP(s->pt[k][0] + dx);
			s->pt[k][1] = SNAP(s->pt[k][1] + dy);
		}
	}
	for (int i = 0; i < parts[part].n_items && *n_items < CL_ITEMS; i++) {
		struct cl_item *it = &items[(*n_items)++];
		*it = parts[part].items[i];
		it->x += dx;
		it->y += dy;
	}
	for (int i = 0; i < parts[part].n_foes && *n_foes < CL_FOES * 2; i++) {
		struct cl_foe_at *f = &foes[(*n_foes)++];
		*f = parts[part].foes[i];
		f->x += dx;
		f->y += dy;
	}
}

static const struct cl_item k_home_items[] = {
	{ .x = 44.0f, .y = 3.0f, .kind = CL_IT_MINI },        /* (in the passage to the boiler works) */
	{ .x = 22.5f, .y = 3.0f, .kind = CL_IT_AUTO },        /* (in the passage to the wine vaults) */
	{ .x = 70.0f, .y = 8.5f, .z = HOME, .kind = CL_IT_FISH }, { .x = 78.0f, .y = 16.0f, .z = HOME, .kind = CL_IT_MILK },
};
static const struct cl_foe_at k_home_foes[] = {
	{ 76.0f, 12.2f, CL_F_MOUSE, 0, HOME }, { 71.0f, 9.0f, CL_F_RAT, 0, HOME }, { 77.0f, 16.0f, CL_F_THROWER, 1, HOME }, { 75.0f, 9.0f, CL_F_MOUSE, 2, HOME },
};

static void cellars(struct cl_map *m, struct spec *sp, int *n, struct cl_item *items, int *n_items, struct cl_foe_at *foes, int *n_foes, int *first)
{
	shifted(sp, n, items, n_items, foes, n_foes, 0, 0, 0);
	first[0] = 0;
	first[1] = *n;                                  /* a passage, and the wine vaults east of the cellar */
	room(sp, n, 22.0f, 2.0f, 23.0f, 4.0f, 0.0f, 2.4f, CL_TEX_BRICK, CL_TEX_STONE);
	shifted(sp, n, items, n_items, foes, n_foes, 1, 22.5f, -5.0f);
	first[2] = *n;                                  /* and the boiler works east of them */
	room(sp, n, 43.5f, 2.0f, 44.5f, 4.0f, 0.0f, 2.4f, CL_TEX_BRICK, CL_TEX_STONE);
	shifted(sp, n, items, n_items, foes, n_foes, 2, 44.0f, 1.5f);
	/* the stairs up, and the house: a hall with a room on either side, the front door and the garden path */
	for (int i = 0; i < FLIGHT_STEPS; i++)
		room(sp, n, 64.0f + STEP_DEEP * (float)i, 11.2f, 64.0f + STEP_DEEP * (float)(i + 1), 13.2f, -0.4f + STEP_RISE * (float)(i + 1), 2.4f, CL_TEX_STONE, CL_TEX_STONE);
	static const float house[4] = { 68, 7, 80, 18 };
	int wall = CL_TEX_PLASTER;
	room(sp, n, 68.0f, 11.2f, 68.3f, 13.2f, HOME, 2.4f, wall, CL_TEX_PLANK);
	room(sp, n, 68.3f, 10.9f, 79.7f, 13.5f, HOME, 2.7f, wall, CL_TEX_PLANK);
	doorway(sp, n, 73.0f, 10.6f, 74.2f, 10.9f, HOME, wall, CL_KEY_NONE);
	doorway(sp, n, 75.0f, 13.5f, 76.2f, 13.8f, HOME, wall, CL_KEY_NONE);
	struct piece p[PIECES];
	int c = furnish(p, 0, F_STOVE, 69.0f, 69.9f, 7.3f, 1.0f);
	c = furnish(p, c, F_TABLE, 71.0f, 72.6f, 7.3f, 1.0f);
	c = furnish(p, c, F_CABINET, 77.5f, 78.7f, 7.3f, 1.0f);
	room_of(sp, n, 68.3f, 7.3f, 79.7f, 10.6f, HOME, p, c, wall);
	c = furnish(p, 0, F_SOFA, 69.0f, 71.0f, 17.7f, -1.0f);
	c = furnish(p, c, F_BOOKS, 72.0f, 73.8f, 17.7f, -1.0f);
	room_of(sp, n, 68.3f, 13.8f, 79.7f, 17.7f, HOME, p, c, wall);
	doorway(sp, n, 79.7f, 11.4f, 80.0f, 13.0f, HOME, wall, CL_KEY_NONE);
	for (int side = 0; side < 2; side++)            /* windows north and south */
		for (int w = 0; w < 2; w++) {
			float x = w ? 76.0f : 71.0f, y = side ? 17.7f : 7.0f;
			room(sp, n, x, y, x + 1.4f, y + 0.3f, HOME + CL_SILL, CL_PANE, wall, CL_TEX_SILL);
		}
	/* the roof, cut so that its edges are those of what is under it */
	static const float xs[] = { 68, 68.3f, 71, 72.4f, 76, 77.4f, 79.7f, 80 }, ys[] = { 7, 7.3f, 11.2f, 11.4f, 13, 13.2f, 17.7f, 18 };
	for (int i = 0; i + 1 < (int)COUNT(xs); i++)
		for (int j = 0; j + 1 < (int)COUNT(ys); j++)
			if (xs[i] < 68.2f || xs[i] > 79.6f || ys[j] < 7.2f || ys[j] > 17.6f)
				roof(sp, n, house, xs[i], ys[j], xs[i + 1], ys[j + 1], HOME + 3.4f, wall);
	roof(sp, n, house, 68.3f, 7.3f, 79.7f, 17.7f, HOME + 3.4f, wall);
	land(sp, n, 68.0f, 0.5f, 80.0f, 7.0f, HOME, CL_TEX_GRASS);
	land(sp, n, 68.0f, 18.0f, 80.0f, 25.0f, HOME, CL_TEX_GRASS);
	land(sp, n, 80.0f, 0.5f, 90.0f, 11.4f, HOME, CL_TEX_GRASS);
	land(sp, n, 80.0f, 13.0f, 90.0f, 25.0f, HOME, CL_TEX_GRASS);
	land(sp, n, 80.0f, 11.4f, 88.0f, 13.0f, HOME, CL_TEX_DIRT);
	land(sp, n, 88.0f, 11.4f, 90.0f, 13.0f, HOME, CL_TEX_DIRT);
	if (*n <= CL_SECTORS)
		sp[*n - 1].kind = CL_EXIT;
	for (int i = 0; i < (int)COUNT(k_home_items) && *n_items < CL_ITEMS; i++)
		items[(*n_items)++] = k_home_items[i];
	for (int i = 0; i < (int)COUNT(k_home_foes) && *n_foes < CL_FOES * 2; i++)
		foes[(*n_foes)++] = k_home_foes[i];
	static const float green[][3] = { { 72, 3, CL_DECO_TREE }, { 77, 22, CL_DECO_PINE }, { 85, 6, CL_DECO_PINE }, { 86, 19, CL_DECO_TREE },
		                          { 82, 10.5f, CL_DECO_BUSH }, { 82, 13.8f, CL_DECO_BUSH }, { 84, 16, CL_DECO_BUSH } };
	plant(m, green, (int)COUNT(green), HOME);
}

/* ---- the village: open land with a river, a lake, paths and three buildings, one to be cleared after the other ---- */
struct area {
	float x0, y0, x1, y1;
};

static bool in_any(const struct area *a, int n, float x, float y)
{
	for (int i = 0; i < n; i++)
		if (x > a[i].x0 && x < a[i].x1 && y > a[i].y0 && y < a[i].y1)
			return true;
	return false;
}

/* a window of a building: in its side (0 west, 1 east, 2 south, 3 north), from a to b along it, the sill's height and its own */
struct win {
	int side;
	float a, b, sill, high;
};

/* a building with its door in the south wall and windows of the sizes given. The walls are where no room is: a wall is cut into pieces of roof
 * at its windows' sides. */
static void building(struct spec *sp, int *n, const float *at, float eave, float rise, int wall, float door, int key, const struct win *w, int nw)
{
	float x0 = at[0], y0 = at[1], x1 = at[2], y1 = at[3];
	g_rise = rise;
	for (int side = 0; side < 4; side++) {
		bool along = side >= 2;                 /* (along x) */
		float t = side == 0 ? x0 : side == 1 ? x1 - 0.3f : side == 2 ? y1 - 0.3f : y0;
		float cut[32] = { along ? x0 : y0 + 0.3f, along ? x1 : y1 - 0.3f };
		int nc = 2;
		for (int i = 0; i < nw && nc < 28; i++)
			if (w[i].side == side)
				cut[nc++] = w[i].a, cut[nc++] = w[i].b;
		if (side == 2)
			cut[nc++] = door, cut[nc++] = door + 1.6f;
		qsort(cut, (size_t)nc, sizeof cut[0], by_value);
		for (int i = 0; i + 1 < nc; i++)
			if (cut[i + 1] - cut[i] > 0.01f) {
				if (along)
					roof(sp, n, at, cut[i], t, cut[i + 1], t + 0.3f, eave, wall);
				else
					roof(sp, n, at, t, cut[i], t + 0.3f, cut[i + 1], eave, wall);
			}
		for (int i = 0; i < nw; i++)
			if (w[i].side == side)
				room(sp, n, along ? w[i].a : t, along ? t : w[i].a, along ? w[i].b : t + 0.3f, along ? t + 0.3f : w[i].b, w[i].sill, w[i].high, wall, CL_TEX_SILL);
	}
	/* the middle of the roof, round a chimney of brick near its ridge */
	float cx = x0 + (x1 - x0) * 0.68f, cy = (y0 + y1) * 0.5f - 1.3f;
	roof(sp, n, at, x0 + 0.3f, y0 + 0.3f, x1 - 0.3f, cy, eave, wall);
	roof(sp, n, at, x0 + 0.3f, cy + 0.7f, x1 - 0.3f, y1 - 0.3f, eave, wall);
	roof(sp, n, at, x0 + 0.3f, cy, cx, cy + 0.7f, eave, wall);
	roof(sp, n, at, cx + 0.7f, cy, x1 - 0.3f, cy + 0.7f, eave, wall);
	box(sp, n, cx, cy, cx + 0.7f, cy + 0.7f, eave + rise + 0.5f, CL_SKY_H, 0.9f, CL_TEX_BRICK, CL_TEX_STONE, CL_TEX_SKY);
	doorway(sp, n, door, y1 - 0.3f, door + 1.6f, y1, 0.0f, wall, key);
	g_rise = ROOF_RISE;
}

/* a shed built against a north wall: solid, its roof falling away from the house */
static void lean_to(struct spec *sp, int *n, const float *at, int wall)
{
	box(sp, n, at[0], at[1], at[2], at[3], 2.95f, CL_SKY_H, 0.9f, wall, CL_TEX_ROOF, CL_TEX_SKY);
	if (*n <= CL_SECTORS) {
		sp[*n - 1].top = 0.45f;
		sp[*n - 1].key = (int)lroundf(at[3] * 100.0f);
	}
}

/* a flight out of a cellar 3 m under a building, climbing east: eight steps from x0, 1.5 m wide from y0 */
static void cellar_stairs(struct spec *sp, int *n, float x0, float y0, int wall)
{
	for (int i = 0; i < FLIGHT_STEPS; i++)
		box(sp, n, x0 + STEP_DEEP * (float)i, y0, x0 + STEP_DEEP * (float)(i + 1), y0 + 1.5f, -3.0f + STEP_RISE * (float)(i + 1), 2.7f, 0.7f,
		    wall | (CL_TEX_PLANK + 1) << 8, CL_TEX_PLANK, CL_TEX_BEAM);
	for (int i = 0; i < FLIGHT_STEPS; i++)
		under(sp, n, x0 + STEP_DEEP * (float)i, y0, x0 + STEP_DEEP * (float)(i + 1), y0 + 1.5f, -3.0f, -3.0f + STEP_RISE * (float)(i + 1), 0.7f, wall, CL_TEX_DIRT);
}

static void village(struct spec *sp, int *n)
{
	/* water, the bridge over the river, the paths */
	static const struct area water[] = { { 33, 0, 36, 22 }, { 33, 24, 36, 48 }, { 40, 30, 54, 42 }, { 40, 28, 48, 30 }, { 3, 6, 13, 13 } };
	static const struct area path[] = {
		{ 10, 28, 11.6f, 42 },                                  /* from the start to the barn's door */
		{ 11.6f, 32, 24.8f, 34 }, { 23.2f, 20, 24.8f, 32 },     /* on to the house */
		{ 24.8f, 22, 47, 24 }, { 47, 20, 48.6f, 24 },           /* over the bridge to the mill */
		{ 48.6f, 22, 58, 24 },                                  /* and away, east */
	};
	static const struct area end = { 58, 22, 60, 24 };
	float xs[64] = { 0.5f, 60, end.x0, end.x1 }, ys[64] = { 0.5f, 48, end.y0, end.y1 };    /* (a corner at 0, 0 would end a spec's list) */
	int nx = 4, ny = 4;
	for (int v = 9; v < 60; v += 9)         /* (no rectangle so long that its edges run out of corners) */
		xs[nx++] = (float)v;
	for (int i = 0; i < 5; i++) {
		xs[nx++] = water[i].x0, xs[nx++] = water[i].x1;
		ys[ny++] = water[i].y0, ys[ny++] = water[i].y1;
	}
	for (int i = 0; i < 6; i++) {
		xs[nx++] = path[i].x0, xs[nx++] = path[i].x1;
		ys[ny++] = path[i].y0, ys[ny++] = path[i].y1;
	}
	for (int i = 0; i < 2; i++) {
		xs[nx++] = k_sheds[i][0], xs[nx++] = k_sheds[i][2];
		ys[ny++] = k_sheds[i][1], ys[ny++] = k_sheds[i][3];
	}
	for (int i = 0; i < 3; i++) {
		xs[nx++] = k_houses[i][0], xs[nx++] = k_houses[i][2];
		ys[ny++] = k_houses[i][1], ys[ny++] = k_houses[i][3];
	}
	qsort(xs, (size_t)nx, sizeof xs[0], by_value);
	qsort(ys, (size_t)ny, sizeof ys[0], by_value);
	/* the land: rectangles of one kind, joined along x */
	for (int j = 0; j + 1 < ny; j++) {
		if (ys[j + 1] - ys[j] < 0.01f)
			continue;
		float from = 0.5f;
		int was = -1;
		for (int i = 0; i < nx; i++) {
			int kind = -1;                  /* -1: no land (a building, or the end); 0 grass, 1 path, 2 water, 3 the way out */
			if (i + 1 < nx) {
				if (xs[i + 1] - xs[i] < 0.01f)
					continue;
				float x = (xs[i] + xs[i + 1]) * 0.5f, y = (ys[j] + ys[j + 1]) * 0.5f;
				bool built = false;
				for (int h = 0; h < 3; h++)
					built |= x > k_houses[h][0] && x < k_houses[h][2] && y > k_houses[h][1] && y < k_houses[h][3];
				built |= in_any((const struct area[]){ { 24, 9.6f, 28, 12 }, { 44, 10, 49, 12 } }, 2, x, y);
				kind = built ? -1 : in_any(&end, 1, x, y) ? 3 : in_any(water, 5, x, y) ? 2 : in_any(path, 6, x, y) ? 1 : 0;
			}
			if (kind == was)
				continue;
			if (was >= 0) {
				box(sp, n, from, ys[j], xs[i], ys[j + 1], was == 2 ? -0.35f : 0.0f, CL_SKY_H, 1.0f, CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8,
				    was == 2 ? CL_TEX_WATER : was == 0 ? CL_TEX_GRASS : CL_TEX_DIRT, CL_TEX_SKY);
				if (was == 3 && *n <= CL_SECTORS)
					sp[*n - 1].kind = CL_EXIT;
			}
			from = i + 1 < nx ? xs[i] : from;
			was = kind;
		}
	}
	struct piece p[PIECES];
	int c;
	/* the barn: its stairs down along the north wall, the cellar under all of it */
	/* the barn: low and broad, small square windows set high, a hayloft's hatch over its door */
	static const struct win barn[] = { { 0, 23.0f, 23.8f, 1.2f, 0.8f }, { 0, 25.6f, 26.4f, 1.2f, 0.8f }, { 1, 24.0f, 25.0f, 1.0f, 1.0f },
	                                   { 2, 7.8f, 8.6f, 1.2f, 0.8f }, { 2, 12.8f, 13.6f, 1.2f, 0.8f }, { 2, 10.4f, 11.2f, 2.35f, 0.55f },
	                                   { 3, 14.0f, 14.8f, 1.2f, 0.8f } };
	building(sp, n, k_houses[0], 3.0f, 2.6f, CL_TEX_LOGS, 10.0f, CL_KEY_NONE, barn, COUNT(barn));
	c = furnish(p, 0, F_CRATES, 6.3f, 7.9f, 27.7f, -1.0f);
	c = furnish(p, c, F_CRATES, 14.0f, 15.6f, 27.7f, -1.0f);
	room_of(sp, n, 6.3f, 22.8f, 15.7f, 27.7f, 0.0f, p, c, CL_TEX_LOGS);
	room(sp, n, 6.3f, 21.3f, 9.0f, 22.8f, 0.0f, 2.7f, CL_TEX_LOGS, CL_TEX_PLANK);
	room(sp, n, 13.0f, 21.3f, 15.7f, 22.8f, 0.0f, 2.7f, CL_TEX_LOGS, CL_TEX_PLANK);
	cellar_stairs(sp, n, 9.0f, 21.3f, CL_TEX_STONE);
	room(sp, n, 6.3f, 21.3f, 9.0f, 22.8f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 13.0f, 21.3f, 15.7f, 22.8f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 6.3f, 22.8f, 15.7f, 27.7f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	/* the house: two floors, the stairs up along its north wall, those down along the west one */
	/* the house: tall windows below, a wide one upstairs in front, small ones at the back */
	static const struct win home[] = { { 2, 21.0f, 22.2f, 0.5f, 1.7f }, { 2, 25.4f, 26.6f, 0.5f, 1.7f }, { 2, 23.0f, 25.2f, 3.6f, 1.4f },
	                                   { 2, 20.6f, 21.4f, 3.7f, 1.1f }, { 2, 26.6f, 27.4f, 3.7f, 1.1f }, { 0, 15.0f, 16.8f, 0.5f, 1.5f },
	                                   { 1, 15.4f, 16.4f, 0.5f, 1.5f }, { 0, 16.0f, 16.8f, 3.8f, 0.9f }, { 1, 14.4f, 16.6f, 3.5f, 1.3f },
	                                   { 3, 21.0f, 21.8f, 1.1f, 0.8f }, { 3, 23.6f, 24.4f, 3.8f, 0.8f } };
	building(sp, n, k_houses[1], 5.9f, 1.8f, CL_TEX_PLASTER, 23.2f, CL_KEY_CLEAR + 1, home, COUNT(home));
	lean_to(sp, n, k_sheds[0], CL_TEX_LOGS);
	c = furnish(p, 0, F_TABLE, 21.8f, 23.0f, 19.7f, -1.0f);
	c = furnish(p, c, F_STOVE, 26.6f, 27.6f, 19.7f, -1.0f);
	room_of(sp, n, 21.8f, 13.8f, 27.7f, 19.7f, 0.0f, p, c, CL_TEX_PLASTER);
	room(sp, n, 20.3f, 13.8f, 21.8f, 14.8f, 0.0f, 2.7f, CL_TEX_PLASTER, CL_TEX_PLANK);
	room(sp, n, 20.3f, 18.8f, 21.8f, 19.7f, 0.0f, 2.7f, CL_TEX_PLASTER, CL_TEX_PLANK);
	c = furnish(p, 0, F_BED, 20.3f, 22.4f, 19.7f, -1.0f);
	c = furnish(p, c, F_CABINET, 25.8f, 27.2f, 19.7f, -1.0f);
	room_of(sp, n, 20.3f, 13.8f, 27.7f, 19.7f, 3.0f, p, c, CL_TEX_PLASTER);
	for (int k = 0; k < 2; k++) {
		room(sp, n, 20.3f, 12.3f, 22.0f, 13.8f, 3.0f * (float)k, 2.7f, CL_TEX_PLASTER, CL_TEX_PLANK);
		room(sp, n, 26.0f, 12.3f, 27.7f, 13.8f, 3.0f * (float)k, 2.7f, CL_TEX_PLASTER, CL_TEX_PLANK);
	}
	for (int i = 0; i < FLIGHT_STEPS; i++) {
		box(sp, n, 22.0f + STEP_DEEP * (float)i, 12.3f, 22.0f + STEP_DEEP * (float)(i + 1), 13.8f, 3.0f * (float)(i + 1) / FLIGHT_STEPS, 5.7f, 0.8f,
		    CL_TEX_PLASTER | (CL_TEX_PLANK + 1) << 8, CL_TEX_PLANK, CL_TEX_BEAM);
		box(sp, n, 20.3f, 14.8f + STEP_DEEP * (float)i, 21.8f, 14.8f + STEP_DEEP * (float)(i + 1), -3.0f + STEP_RISE * (float)(i + 1), 2.7f, 0.7f,
		    CL_TEX_STONE | (CL_TEX_PLANK + 1) << 8, CL_TEX_PLANK, CL_TEX_BEAM);
		under(sp, n, 22.0f + STEP_DEEP * (float)i, 12.3f, 22.0f + STEP_DEEP * (float)(i + 1), 13.8f, 0.0f, 3.0f * (float)(i + 1) / FLIGHT_STEPS, 0.8f,
		      CL_TEX_PLASTER, CL_TEX_PLANK);
		under(sp, n, 20.3f, 14.8f + STEP_DEEP * (float)i, 21.8f, 14.8f + STEP_DEEP * (float)(i + 1), -3.0f, -3.0f + STEP_RISE * (float)(i + 1), 0.7f,
		      CL_TEX_STONE, CL_TEX_DIRT);
	}
	room(sp, n, 20.3f, 13.8f, 21.8f, 14.8f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 20.3f, 18.8f, 21.8f, 19.7f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 21.8f, 13.8f, 27.7f, 19.7f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	/* the mill */
	/* the mill: taller, under a steep roof, narrow windows one over another */
	static const struct win mill[] = { { 2, 44.9f, 45.6f, 0.5f, 1.9f }, { 2, 50.4f, 51.1f, 0.5f, 1.9f }, { 2, 44.9f, 45.6f, 3.6f, 1.5f },
	                                   { 2, 50.4f, 51.1f, 3.6f, 1.5f }, { 2, 47.45f, 48.15f, 3.6f, 1.2f }, { 0, 14.0f, 14.7f, 0.5f, 1.9f },
	                                   { 0, 17.3f, 18.0f, 0.5f, 1.9f }, { 1, 15.6f, 16.4f, 1.0f, 1.2f }, { 1, 15.6f, 16.4f, 3.8f, 1.2f } };
	building(sp, n, k_houses[2], 5.9f, 3.0f, CL_TEX_BRICK, 47.0f, CL_KEY_CLEAR + 2, mill, COUNT(mill));
	lean_to(sp, n, k_sheds[1], CL_TEX_BRICK);
	c = furnish(p, 0, F_CRATES, 44.3f, 45.9f, 19.7f, -1.0f);
	c = furnish(p, c, F_CABINET, 48.8f, 50.2f, 19.7f, -1.0f);
	room_of(sp, n, 44.3f, 13.8f, 50.2f, 19.7f, 0.0f, p, c, CL_TEX_BRICK);
	/* the floor upstairs, and the flight up to it along the east wall */
	c = furnish(p, 0, F_CRATES, 44.3f, 45.9f, 19.7f, -1.0f);
	c = furnish(p, c, F_TABLE, 47.0f, 48.6f, 19.7f, -1.0f);
	room_of(sp, n, 44.3f, 13.8f, 50.2f, 19.7f, 3.0f, p, c, CL_TEX_BRICK);
	room(sp, n, 44.3f, 12.3f, 46.0f, 13.8f, 3.0f, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	room(sp, n, 46.0f, 12.3f, 50.0f, 13.8f, 3.0f, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	room(sp, n, 50.0f, 12.3f, 51.7f, 13.8f, 3.0f, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	for (int k = 0; k < 2; k++) {           /* (the landings: before the first step and after the last) */
		room(sp, n, 50.2f, 13.8f, 51.7f, 14.8f, 3.0f * (float)k, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
		room(sp, n, 50.2f, 18.8f, 51.7f, 19.7f, 3.0f * (float)k, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	}
	for (int i = 0; i < FLIGHT_STEPS; i++)
		box(sp, n, 50.2f, 14.8f + STEP_DEEP * (float)i, 51.7f, 14.8f + STEP_DEEP * (float)(i + 1), 3.0f * (float)(i + 1) / FLIGHT_STEPS, 5.7f, 0.8f,
		    CL_TEX_BRICK | (CL_TEX_PLANK + 1) << 8, CL_TEX_PLANK, CL_TEX_BEAM);
	for (int i = 0; i < FLIGHT_STEPS; i++)
		under(sp, n, 50.2f, 14.8f + STEP_DEEP * (float)i, 51.7f, 14.8f + STEP_DEEP * (float)(i + 1), 0.0f, 3.0f * (float)(i + 1) / FLIGHT_STEPS, 0.8f,
		      CL_TEX_BRICK, CL_TEX_PLANK);
	room(sp, n, 44.3f, 12.3f, 46.0f, 13.8f, 0.0f, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	room(sp, n, 50.0f, 12.3f, 51.7f, 13.8f, 0.0f, 2.7f, CL_TEX_BRICK, CL_TEX_PLANK);
	cellar_stairs(sp, n, 46.0f, 12.3f, CL_TEX_STONE);
	room(sp, n, 44.3f, 12.3f, 46.0f, 13.8f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 50.0f, 12.3f, 51.7f, 13.8f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
	room(sp, n, 44.3f, 13.8f, 51.7f, 19.7f, -3.0f, 2.7f, CL_TEX_STONE, CL_TEX_DIRT);
}

/* The tall house: five floors in a yard. A wall down the middle with one door on every floor, and the flights of stairs by turns on its two sides,
 * so the way down crosses every floor. Walls are where no room is; over the roof (and in the windows) they are rooms, as out of doors needs. */

static void tower(struct spec *sp, int *n)
{
	const float roof = 14.9f;
#define ROOM_AT(x0, y0, x1, y1, z) box(sp, n, x0, y0, x1, y1, z, (z) + 2.7f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM)
#define ABOVE(x0, y0, x1, y1) box(sp, n, x0, y0, x1, y1, roof, CL_SKY_H, 1.0f, CL_TEX_PLASTER, CL_TEX_BEAM, CL_TEX_SKY)
#define DOORWAY(x0, y0, x1, y1, z, wall)                                                                  \
	do {                                                                                              \
		box(sp, n, x0, y0, x1, y1, z, (z) + 2.2f, 0.75f, wall, CL_TEX_PLANK, CL_TEX_BEAM);        \
		if (*n <= CL_SECTORS)                                                                     \
			sp[*n - 1].kind = CL_DOOR;                                                        \
	} while (0)
	/* the floors: west and east of the middle wall, and along the north and south walls the strips with the stairs */
	for (int k = 0; k < 5; k++) {
		float z = 3.0f * (float)k;
		/* a hall from the stairs' door to the front door, a room on either side of it west and east */
		ROOM_AT(10.3f, 12.7f, 17.85f, 14.8f, z);
		ROOM_AT(18.15f, 12.7f, 25.7f, 14.8f, z);
		static const struct { float x0, x1, door; int north; struct { float x0, x1; } slot[2]; } rooms[4] = {
			{ 10.3f, 17.85f, 13.4f, 1, { { 10.3f, 12.6f }, { 15.0f, 17.4f } } },
			{ 18.15f, 25.7f, 21.4f, 1, { { 18.6f, 20.9f }, { 23.3f, 25.3f } } },
			{ 10.3f, 17.85f, 12.0f, 0, { { 10.3f, 11.7f }, { 14.2f, 17.85f } } },
			{ 18.15f, 25.7f, 23.0f, 0, { { 18.15f, 20.8f }, { 21.2f, 22.6f } } },
		};
		static const int what[5][4][2] = {      /* floor, room, slot; -1: nothing */
			{ { F_CRATES, F_CABINET }, { F_CRATES, F_CRATES }, { F_CABINET, F_CRATES }, { F_CRATES, -1 } },
			{ { F_TABLE, F_STOVE }, { F_CABINET, F_TABLE }, { F_CRATES, F_TABLE }, { F_CABINET, F_STOVE } },
			{ { F_BOOKS, F_BOOKS }, { F_SOFA, F_BOOKS }, { F_CABINET, F_TABLE }, { F_BOOKS, F_BOOKS } },
			{ { F_SOFA, F_TABLE }, { F_SOFA, F_CABINET }, { -1, F_SOFA }, { F_TABLE, F_BOOKS } },
			{ { F_CABINET, F_BOOKS }, { F_TABLE, F_CABINET }, { -1, F_BED }, { F_BED, F_CABINET } },
		};
		for (int r = 0; r < 4; r++) {
			float y0 = rooms[r].north ? 9.8f : 15.0f, y1 = rooms[r].north ? 12.5f : 18.2f;
			struct piece pieces[PIECES];
			int count = 0;
			for (int j = 0; j < 2; j++)
				if (what[k][r][j] >= 0)
					count = furnish(pieces, count, what[k][r][j], rooms[r].slot[j].x0, rooms[r].slot[j].x1, rooms[r].north ? y1 : y0,
					                rooms[r].north ? -1.0f : 1.0f);
			room_of(sp, n, rooms[r].x0, y0, rooms[r].x1, y1, z, pieces, count, CL_TEX_PLASTER);
			float wy0 = rooms[r].north ? 12.5f : 14.8f, wy1 = rooms[r].north ? 12.7f : 15.0f;
			if ((k + r) % 2)
				DOORWAY(rooms[r].door, wy0, rooms[r].door + 1.2f, wy1, z, CL_TEX_PLASTER);
			else
				box(sp, n, rooms[r].door, wy0, rooms[r].door + 1.2f, wy1, z, z + 2.2f, 0.75f, CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM);
		}
		DOORWAY(17.85f, 13.0f, 18.15f, 14.5f, z, CL_TEX_PLASTER);
		ROOM_AT(18.15f, 8.3f, 25.7f, 9.8f, z);
		ROOM_AT(10.3f, 18.2f, 17.85f, 19.7f, z);
		if (k == 4) {
			ROOM_AT(10.3f, 8.3f, 17.85f, 9.8f, z);
		} else {
			ROOM_AT(10.3f, 8.3f, 12.0f, 9.8f, z);
			ROOM_AT(16.0f, 8.3f, 17.85f, 9.8f, z);
		}
		if (k == 0) {
			ROOM_AT(18.15f, 18.2f, 25.7f, 19.7f, z);
		} else {
			ROOM_AT(18.15f, 18.2f, 20.0f, 19.7f, z);
			ROOM_AT(24.0f, 18.2f, 25.7f, 19.7f, z);
		}
	}
	/* the flights: from floor k to k + 1, climbing east; on the north side from 0 and 2, on the south from 1 and 3 */
	for (int k = 0; k < 4; k++)
		for (int i = 0; i < FLIGHT_STEPS; i++) {
			float x = (k % 2 ? 20.0f : 12.0f) + STEP_DEEP * (float)i, y = k % 2 ? 18.2f : 8.3f;
			box(sp, n, x, y, x + STEP_DEEP, y + 1.5f, 3.0f * (float)k + 3.0f * (float)(i + 1) / FLIGHT_STEPS, 3.0f * (float)k + 5.7f, 0.8f,
			    CL_TEX_PLASTER | (CL_TEX_PLANK + 1) << 8, CL_TEX_PLANK, CL_TEX_BEAM);
			under(sp, n, x, y, x + STEP_DEEP, y + 1.5f, 3.0f * (float)k, 3.0f * (float)k + 3.0f * (float)(i + 1) / FLIGHT_STEPS, 0.8f, CL_TEX_PLASTER, CL_TEX_PLANK);
		}
	/* the roof */
	ABOVE(10.3f, 8.3f, 17.85f, 19.7f);
	ABOVE(17.85f, 8.3f, 18.15f, 13.0f);
	ABOVE(17.85f, 13.0f, 18.15f, 14.5f);
	ABOVE(17.85f, 14.5f, 18.15f, 19.7f);
	ABOVE(18.15f, 8.3f, 25.7f, 19.7f);
	/* the outer walls and their windows: {from, to, a window} along each side; the front door is in the east one */
	static const struct { float a, b; int window; } along[] = { { 10, 12, 0 }, { 12, 13.4f, 1 }, { 13.4f, 21, 0 }, { 21, 22.4f, 1 }, { 22.4f, 26, 0 } },
	        across[] = { { 8.3f, 11, 0 }, { 11, 12.4f, 1 }, { 12.4f, 13, 0 }, { 13, 14.5f, 2 }, { 14.5f, 15.6f, 0 }, { 15.6f, 17, 1 }, { 17, 19.7f, 0 } };
	for (int side = 0; side < 4; side++)
		for (int i = 0; i < (side < 2 ? 5 : 7); i++) {
			float a = side < 2 ? along[i].a : across[i].a, b = side < 2 ? along[i].b : across[i].b;
			float t = side == 0 ? 8.0f : side == 1 ? 19.7f : side == 2 ? 10.0f : 25.7f;
			float x0 = side < 2 ? a : t, x1 = side < 2 ? b : t + 0.3f, y0 = side < 2 ? t : a, y1 = side < 2 ? t + 0.3f : b;
			int what = side < 2 ? along[i].window : across[i].window;
			for (int k = 0; what == 1 && k < 5; k++)
			{       /* (tall ones at the bottom, small ones under the roof) */
				static const float sill[5] = { 0.5f, 0.5f, 0.6f, 0.6f, 1.0f }, high[5] = { 1.9f, 1.6f, 1.4f, 1.3f, 0.8f };
				box(sp, n, x0, y0, x1, y1, 3.0f * (float)k + sill[k], 3.0f * (float)k + sill[k] + high[k], 0.9f, CL_TEX_PLASTER, CL_TEX_SILL, CL_TEX_PLANK);
			}
			if (what == 2 && side == 3)
				DOORWAY(x0, y0, x1, y1, 0.0f, CL_TEX_PLASTER);
			ABOVE(x0, y0, x1, y1);
		}
	/* the yard round it, a path from the front door to the gate */
#define GROUND(x0, y0, x1, y1, floor_tex) box(sp, n, x0, y0, x1, y1, 0.0f, CL_SKY_H, 1.0f, CL_TEX_OPEN, floor_tex, CL_TEX_SKY)
	GROUND(1, 1, 10, 8, CL_TEX_GRASS);
	GROUND(10, 1, 26, 8, CL_TEX_GRASS);
	GROUND(26, 1, 40, 8, CL_TEX_GRASS);
	GROUND(1, 8, 10, 20, CL_TEX_GRASS);
	GROUND(1, 20, 10, 28, CL_TEX_GRASS);
	GROUND(10, 20, 26, 28, CL_TEX_GRASS);
	GROUND(26, 20, 40, 28, CL_TEX_GRASS);
	GROUND(26, 8, 40, 13, CL_TEX_GRASS);
	GROUND(26, 13, 40, 14.5f, CL_TEX_COBBLE);
	GROUND(26, 14.5f, 40, 20, CL_TEX_GRASS);
	DOORWAY(40.0f, 13.0f, 40.4f, 14.5f, 0.0f, CL_TEX_LOGS);
	if (*n <= CL_SECTORS)
		sp[*n - 1].key = CL_KEY_BRASS;
	box(sp, n, 40.0f, 13.0f, 40.4f, 14.5f, 2.6f, CL_SKY_H, 1.0f, CL_TEX_LOGS, CL_TEX_BEAM, CL_TEX_SKY);
	GROUND(40.4f, 13, 42, 14.5f, CL_TEX_COBBLE);
	if (*n <= CL_SECTORS)
		sp[*n - 1].kind = CL_EXIT;
#undef ROOM_AT
#undef ABOVE
#undef DOORWAY
#undef GROUND
}

/* a level's own trees and bushes */
static void plants(int level)
{
	if (level == 1) {
		static const float green[][3] = { { 3, 3, CL_DECO_TREE }, { 3, 17, CL_DECO_PINE }, { 10, 19, CL_DECO_TREE }, { 28, 3, CL_DECO_PINE },
			                          { 28, 17.5f, CL_DECO_TREE }, { 19, 2, CL_DECO_PINE }, { 8, 7.5f, CL_DECO_BUSH }, { 25.5f, 12, CL_DECO_BUSH } };
		plant(&g_props, green, (int)COUNT(green), 0);
	} else if (level == 2) {
		static const float green[][3] = { { 4, 4, CL_DECO_PINE }, { 6, 24, CL_DECO_TREE }, { 15, 4, CL_DECO_TREE }, { 30, 5, CL_DECO_PINE },
			                          { 36, 10, CL_DECO_TREE }, { 34, 25, CL_DECO_PINE }, { 30, 12, CL_DECO_BUSH }, { 34, 15.5f, CL_DECO_BUSH },
			                          { 15, 24, CL_DECO_BUSH } };
		plant(&g_props, green, (int)COUNT(green), 0);
	} else if (level == 3) {
		static const float green[][3] = {
			{ 8, 37, CL_DECO_TREE }, { 14, 39, CL_DECO_PINE }, { 8, 33, CL_DECO_BUSH }, { 13.5f, 36, CL_DECO_BUSH }, { 17, 30.5f, CL_DECO_TREE },
			{ 20, 36, CL_DECO_PINE }, { 27, 34.5f, CL_DECO_TREE }, { 21.5f, 26, CL_DECO_BUSH }, { 26.5f, 28, CL_DECO_PINE }, { 30, 20, CL_DECO_TREE },
			{ 30, 27, CL_DECO_BUSH }, { 38, 20, CL_DECO_PINE }, { 39, 27, CL_DECO_BUSH }, { 43, 17, CL_DECO_TREE }, { 54, 17, CL_DECO_PINE },
			{ 54, 27, CL_DECO_TREE }, { 57, 19, CL_DECO_BUSH }, { 3, 18, CL_DECO_PINE }, { 4, 24, CL_DECO_PINE }, { 2.5f, 33, CL_DECO_TREE },
			{ 16, 8, CL_DECO_PINE }, { 19, 5, CL_DECO_PINE }, { 23, 7, CL_DECO_TREE }, { 30, 8, CL_DECO_PINE }, { 40, 6, CL_DECO_PINE },
			{ 43, 9, CL_DECO_TREE }, { 55, 6, CL_DECO_PINE }, { 20, 44, CL_DECO_PINE }, { 29, 43, CL_DECO_TREE }, { 57, 45, CL_DECO_PINE },
		};
		plant(&g_props, green, (int)COUNT(green), 0);
	}
}

/* a level as it is laid out: its rooms, items and foes; its trees and small things go into g_props */
static void lay(int level, struct spec *sp, int *out_n, struct cl_item *items, int *out_items, struct cl_foe_at *foes, int *out_foes, int *first)
{
	int n = k_levels[level].n, n_items = 0, n_foes = 0;
	if (level == 0) {
		n = 0;
		cellars(&g_props, sp, &n, items, &n_items, foes, &n_foes, first);
	} else {
		if (k_levels[level].spec)
			memcpy(sp, k_levels[level].spec, (size_t)n * sizeof sp[0]);
		else if (level == 2)
			tower(sp, &n);
		else
			village(sp, &n);
		n_items = k_levels[level].n_items;
		n_foes = k_levels[level].n_foes;
		memcpy(items, k_levels[level].items, (size_t)n_items * sizeof items[0]);
		memcpy(foes, k_levels[level].foes, (size_t)n_foes * sizeof foes[0]);
	}
	*out_n = n;
	*out_items = n_items;
	*out_foes = n_foes;
}

/* ---- rooms and lifts cut into the buildings of the world -------------------------------------------------------------- */

/* Takes a rectangle out of every room indoors whose floor is between z0 and z1; what is left of each stays a room. */
static void carve(struct spec *sp, int *n, float x0, float y0, float x1, float y1, float z0, float z1)
{
	for (int i = 0, had = *n; i < had; i++) {
		struct spec s = sp[i];
		float ax = s.pt[0][0], ay = s.pt[0][1], bx = s.pt[2][0], by = s.pt[2][1];
		if (s.ceil_tex == CL_TEX_SKY || s.floor_tex == CL_TEX_SILL || s.floor < z0 - 0.01f || s.floor > z1 || bx <= x0 + 0.01f || ax >= x1 - 0.01f ||
		    by <= y0 + 0.01f || ay >= y1 - 0.01f)
			continue;
		const float part[4][4] = { { ax, ay, bx, y0 }, { ax, y1, bx, by }, { ax, fmaxf(ay, y0), x0, fminf(by, y1) }, { x1, fmaxf(ay, y0), bx, fminf(by, y1) } };
		int put = 0;
		for (int k = 0; k < 4; k++) {
			if (part[k][2] - part[k][0] < 0.04f || part[k][3] - part[k][1] < 0.04f)
				continue;
			struct spec q = s;
			const float pt[4][2] = ROOM(SNAP(part[k][0]), SNAP(part[k][1]), SNAP(part[k][2]), SNAP(part[k][3]));
			memset(q.pt, 0, sizeof q.pt);
			memcpy(q.pt, pt, sizeof pt);
			if (!put++)
				sp[i] = q;
			else if (*n < CL_SECTORS)
				sp[(*n)++] = q;
		}
		if (!put)
			sp[i].pt[0][0] = -1.0f;         /* (all of it went: taken out below) */
	}
	int keep = 0;
	for (int i = 0; i < *n; i++)
		if (sp[i].pt[0][0] >= 0.0f)
			sp[keep++] = sp[i];
	*n = keep;
}

/* a wall across a room, with a doorway in it from a to b along the wall */
static const struct {
	int level;
	float x0, y0, x1, y1, z, a, b;
} k_walls[] = {
	{ 3, 44.3f, 16.6f, 50.2f, 16.9f, 0.0f, 45.2f, 46.4f },          /* the mill, below and upstairs */
	{ 3, 47.2f, 13.8f, 47.5f, 19.7f, 3.0f, 15.0f, 16.2f },
	{ 3, 21.8f, 16.6f, 27.7f, 16.9f, 0.0f, 22.4f, 23.6f },          /* the village house: ground, upstairs, cellar */
	{ 3, 24.0f, 13.8f, 24.3f, 19.7f, 3.0f, 15.0f, 16.2f },
	{ 3, 24.0f, 13.8f, 24.3f, 19.7f, -3.0f, 15.0f, 16.2f },
	{ 3, 9.4f, 22.8f, 9.7f, 27.7f, 0.0f, 24.0f, 25.4f },            /* the barn: a stall at either end */
	{ 3, 12.2f, 22.8f, 12.5f, 27.7f, 0.0f, 24.0f, 25.4f },
	{ 0, 74.5f, 7.3f, 74.8f, 10.6f, HOME, 8.4f, 9.6f },             /* the cellar house */
	{ 0, 72.2f, 13.8f, 72.5f, 17.7f, HOME, 15.0f, 16.2f },
	{ 1, 18.6f, 5.8f, 18.9f, 13.7f, 0.0f, 9.0f, 10.4f },            /* the yard house, both floors */
	{ 1, 18.6f, 5.8f, 18.9f, 13.7f, 3.0f, 9.0f, 10.4f },
	{ 1, 18.9f, 9.6f, 23.7f, 9.9f, 0.0f, 20.5f, 21.7f },
	{ 1, 18.9f, 9.6f, 23.7f, 9.9f, 3.0f, 20.5f, 21.7f },
};
/* a lift in a corner: a cabin from the floor `low` to `high`, a stop every three metres, its doors to the south. `cx0 .. cx1` is what is
 * taken from the rooms for it and its walls. */
static const struct {
	int level;
	float x0, y0, x1, y1, cx0, cx1, low, high;
} k_lifts[] = {
	{ 2, 23.9f, 8.3f, 25.7f, 9.6f, 23.7f, 25.7f, 0.0f, 12.0f },        /* the tall house */
	{ 3, 50.2f, 12.3f, 51.7f, 13.6f, 50.0f, 51.7f, -3.0f, 3.0f },      /* the mill */
	{ 3, 26.2f, 12.3f, 27.7f, 13.6f, 26.0f, 27.7f, 0.0f, 3.0f },       /* the village house */
};
#define LIFT_DOOR 0.2f          /* the thickness of the wall its doors are in */

/* what lay where a wall now stands is moved off it */
static void off_wall(float *x, float *y, float z, int level)
{
	static const struct { int level; float x0, x1, y1; } shafts[] = { { 2, 23.7f, 25.7f, 9.8f }, { 3, 50.0f, 51.7f, 13.8f }, { 3, 26.0f, 27.7f, 13.8f } };
	for (int i = 0; i < (int)COUNT(shafts); i++)
		if (shafts[i].level == level && *x > shafts[i].x0 - 0.2f && *x < shafts[i].x1 + 0.2f && *y < shafts[i].y1 + 0.3f && *y > shafts[i].y1 - 1.8f)
			*y = shafts[i].y1 + 0.5f;
	for (int i = 0; i < (int)COUNT(k_walls); i++) {
		if (k_walls[i].level != level || fabsf(k_walls[i].z - z) > 1.0f || *x < k_walls[i].x0 - 0.3f || *x > k_walls[i].x1 + 0.3f ||
		    *y < k_walls[i].y0 - 0.3f || *y > k_walls[i].y1 + 0.3f)
			continue;
		if (k_walls[i].x1 - k_walls[i].x0 < k_walls[i].y1 - k_walls[i].y0)
			*x = k_walls[i].x0 - 0.4f;
		else
			*y = k_walls[i].y0 - 0.4f;
	}
}

static void fit_out(struct spec *sp, int *n, int level)
{
	for (int i = 0; i < (int)COUNT(k_walls); i++) {
		if (k_walls[i].level != level)
			continue;
		float x0 = k_walls[i].x0, y0 = k_walls[i].y0, x1 = k_walls[i].x1, y1 = k_walls[i].y1, z = k_walls[i].z, a = k_walls[i].a, b = k_walls[i].b;
		bool along = x1 - x0 > y1 - y0;
		carve(sp, n, x0, y0, x1, y1, z, z + 2.5f);
		int wall = CL_TEX_PLASTER;
		for (int k = 0; k < *n; k++)            /* (the wall of the house it is in) */
			if (sp[k].ceil_tex == CL_TEX_BEAM && fabsf(sp[k].floor - z) < 0.01f && sp[k].pt[0][0] < x1 + 0.1f && sp[k].pt[2][0] > x0 - 0.1f &&
			    sp[k].pt[0][1] < y1 + 0.1f && sp[k].pt[2][1] > y0 - 0.1f)
				wall = sp[k].wall & 255;
		box(sp, n, along ? a : x0, along ? y0 : a, along ? b : x1, along ? y1 : b, z, z + 2.2f, 0.75f, wall, CL_TEX_PLANK, CL_TEX_BEAM);
	}
	for (int i = 0; i < (int)COUNT(k_lifts); i++) {
		if (k_lifts[i].level != level)
			continue;
		float x0 = k_lifts[i].x0, y0 = k_lifts[i].y0, x1 = k_lifts[i].x1, y1 = k_lifts[i].y1, low = k_lifts[i].low, high = k_lifts[i].high;
		carve(sp, n, k_lifts[i].cx0, y0, k_lifts[i].cx1, y1 + LIFT_DOOR, low, high);
		box(sp, n, x0, y0, x1, y1, low, low + CABIN, 1.0f, CL_TEX_METAL, CL_TEX_METAL, CL_TEX_METAL);
		if (*n <= CL_SECTORS) {
			sp[*n - 1].kind = CL_LIFT;
			sp[*n - 1].top = high;
			sp[*n - 1].key = 300;
		}
		for (float z = low; z <= high + 0.1f; z += 3.0f) {
			box(sp, n, x0 + 0.15f, y1, x1 - 0.15f, y1 + LIFT_DOOR, z, z + 2.2f, 0.9f, CL_TEX_METAL, CL_TEX_METAL, CL_TEX_METAL);
			if (*n <= CL_SECTORS) {
				sp[*n - 1].kind = CL_DOOR;
				sp[*n - 1].key = CL_KEY_LIFT;
			}
		}
	}
}

/* ---- the world: the four levels on one ground, roads and grass between them ------------------------------------------ */

static const struct {
	int level;
	float dx, dy, dz;               /* where it is put */
} k_place[CL_LEVELS] = {
	{ 3, 0.0f, 0.0f, 0.0f },        /* the village, where one starts */
	{ 2, 67.0f, 0.0f, 0.0f },       /* the tall house */
	{ 0, 0.0f, 63.0f, -HOME },      /* the house with the cellars under the ground, south */
	{ 1, 91.0f, 62.5f, 0.0f },      /* the yard */
};

/* open ground; `road`: a dirt road */
static void ground(struct spec *sp, int *n, float x0, float y0, float x1, float y1)
{
	static const struct area road[] = {
		{ 60, 22, 66, 24 }, { 64, 24, 66, 55 }, { 66, 55, 112, 57 }, { 78, 57, 80, 63.5f }, { 100, 57, 102, 63.5f }, { 110, 13, 112, 55 },
		{ 107, 13, 110, 15 },
	};
	float xs[32] = { x0, x1 }, ys[32] = { y0, y1 };
	int nx = 2, ny = 2;
	for (float v = x0 + 8.0f; v < x1 - 0.5f && nx < 20; v += 8.0f)
		xs[nx++] = v;
	for (float v = y0 + 8.0f; v < y1 - 0.5f && ny < 20; v += 8.0f)
		ys[ny++] = v;
	for (int i = 0; i < (int)COUNT(road); i++) {
		if (road[i].x0 > x0 && road[i].x0 < x1) xs[nx++] = road[i].x0;
		if (road[i].x1 > x0 && road[i].x1 < x1) xs[nx++] = road[i].x1;
		if (road[i].y0 > y0 && road[i].y0 < y1) ys[ny++] = road[i].y0;
		if (road[i].y1 > y0 && road[i].y1 < y1) ys[ny++] = road[i].y1;
	}
	qsort(xs, (size_t)nx, sizeof xs[0], by_value);
	qsort(ys, (size_t)ny, sizeof ys[0], by_value);
	for (int j = 0; j + 1 < ny; j++)
		for (int i = 0; i + 1 < nx; i++) {
			if (xs[i + 1] - xs[i] < 0.04f || ys[j + 1] - ys[j] < 0.04f)
				continue;
			float x = (xs[i] + xs[i + 1]) * 0.5f, y = (ys[j] + ys[j + 1]) * 0.5f;
			land(sp, n, xs[i], ys[j], xs[i + 1], ys[j + 1], 0.0f, in_any(road, (int)COUNT(road), x, y) ? CL_TEX_DIRT : CL_TEX_GRASS);
		}
}

static void world(struct cl_map *m, int skill)
{
	static struct spec sp[CL_SECTORS], one[CL_SECTORS];
	static struct cl_item items[CL_ITEMS], some[CL_ITEMS];
	static struct cl_foe_at foes[CL_FOES * 2], them[CL_FOES * 2];
	static struct cl_deco decos[CL_DECOS];
	static int group[CL_FOES * 2];
	int n = 0, n_items = 0, n_foes = 0, n_decos = 0;
	for (int w = 0; w < CL_LEVELS; w++) {
		int level = k_place[w].level, count, ni, nf, first[4] = { 0 };
		float dx = k_place[w].dx, dy = k_place[w].dy, dz = k_place[w].dz;
		g_props.decos = 0;
		lay(level, one, &count, some, &ni, them, &nf, first);
		plants(level);
		fit_out(one, &count, level);
		for (int i = 0; i < count && n < CL_SECTORS; i++) {
			struct spec s = one[i];
			if (level == 2 && s.pt[0][0] >= 40.0f && s.pt[1][0] >= 40.0f)
				continue;               /* (the tall house's gate: nothing is shut in any more) */
			if (s.kind == CL_EXIT)
				s.kind = CL_PLAIN;
			if (s.kind == CL_DOOR && s.key >= CL_KEY_CLEAR)
				s.key = CL_KEY_NONE;
			/* (the cellars are come into from the house, their old way out: the red door there, whose keys are all behind it, is not locked) */
			if (level == 0 && s.kind == CL_DOOR && s.key == CL_KEY_RED && s.pt[0][0] > 60.0f)
				s.key = CL_KEY_NONE;
			for (int k = 0; k < CL_EDGES && (s.pt[k][0] != 0.0f || s.pt[k][1] != 0.0f); k++) {
				s.pt[k][0] = SNAP(s.pt[k][0] + dx);
				s.pt[k][1] = SNAP(s.pt[k][1] + dy);
			}
			s.floor += dz;
			/* (one sky height everywhere: where two differ, the step between would be drawn as a wall up in the air) */
			s.ceil = s.ceil_tex == CL_TEX_SKY ? CL_SKY_H : s.ceil + dz;
			if (s.kind == CL_LIFT)
				s.top += dz;
			if (s.floor_tex == CL_TEX_ROOF)
				s.key += (int)lroundf(dy * 100.0f);
			sp[n++] = s;
		}
		for (int i = 0; i < ni && n_items < CL_ITEMS; i++) {
			struct cl_item it = some[i];
			if (level == 2 && it.kind == CL_IT_KEY)
				continue;               /* (it was the gate's) */
			off_wall(&it.x, &it.y, it.z, level);
			it.x += dx, it.y += dy, it.z += dz;
			items[n_items++] = it;
		}
		for (int i = 0; i < nf && n_foes < CL_FOES * 2; i++) {
			struct cl_foe_at f = them[i];
			int site = level == 0 ? 1 : level == 1 ? 2 : level == 2 ? 3 : 0;
			for (int h = 0; level == 3 && h < 3; h++)
				if (f.x > k_houses[h][0] && f.x < k_houses[h][2] && f.y > k_houses[h][1] && f.y < k_houses[h][3])
					site = 4 + h;
			off_wall(&f.x, &f.y, f.z, level);
			f.x += dx, f.y += dy, f.z += dz;
			group[n_foes] = site;
			foes[n_foes++] = f;
		}
		for (int i = 0; i < g_props.decos && n_decos < CL_DECOS; i++) {
			struct cl_deco d = g_props.deco[i];
			d.x += dx, d.y += dy, d.z += dz;
			decos[n_decos++] = d;
		}
	}
	/* what is between them */
	ground(sp, &n, 60.0f, 0.5f, 68.0f, 48.0f);
	ground(sp, &n, 68.0f, 0.5f, 124.0f, 1.0f);
	ground(sp, &n, 107.0f, 1.0f, 124.0f, 28.0f);
	ground(sp, &n, 68.0f, 28.0f, 124.0f, 48.0f);
	ground(sp, &n, 0.5f, 48.0f, 124.0f, 57.0f);
	ground(sp, &n, 66.0f, 57.0f, 124.0f, 63.5f);
	ground(sp, &n, 90.0f, 63.5f, 92.0f, 88.0f);
	ground(sp, &n, 92.0f, 82.5f, 123.0f, 88.0f);
	ground(sp, &n, 123.0f, 63.5f, 124.0f, 88.0f);
	static const float green[][3] = { { 62, 10, CL_DECO_PINE }, { 63, 34, CL_DECO_TREE }, { 75, 36, CL_DECO_PINE }, { 90, 42, CL_DECO_TREE },
		                          { 100, 34, CL_DECO_PINE }, { 118, 8, CL_DECO_PINE }, { 117, 40, CL_DECO_TREE }, { 30, 52, CL_DECO_PINE },
		                          { 48, 51, CL_DECO_TREE }, { 14, 53, CL_DECO_PINE }, { 95, 60, CL_DECO_BUSH }, { 120, 60, CL_DECO_PINE } };
	for (int i = 0; i < (int)COUNT(green) && n_decos < CL_DECOS; i++)
		decos[n_decos++] = (struct cl_deco){ .x = green[i][0], .y = green[i][1], .z = 0, .kind = (int)green[i][2] };
	const int v = 3;                /* (the village's start) */
	map_begin(m, sp, n, CL_WORLD, skill, k_levels[v].x, k_levels[v].y, k_levels[v].yaw);
	m->start_z = k_levels[v].z;
	m->decos = n_decos;
	memcpy(m->deco, decos, (size_t)n_decos * sizeof decos[0]);
	m->items = 0;
	for (int i = 0; i < n_items && m->items < CL_ITEMS; i++)
		m->item[m->items++] = items[i];
	for (int i = 0; i < n_foes; i++) {
		int had = m->foes;
		map_fill(m, NULL, 0, &foes[i], 1);
		if (m->foes > had)
			m->foe[had].group = group[i];
	}
}

void cl_map_load(struct cl_map *m, int level, int skill)
{
	skill = skill >= 0 && skill < CL_SKILLS ? skill : CL_CAT;
	if (level == CL_WORLD) {
		world(m, skill);
		return;
	}
	level = level >= 0 && level < CL_LEVELS ? level : 0;
	struct spec sp[CL_SECTORS];
	struct cl_item items[CL_ITEMS];
	struct cl_foe_at foes[CL_FOES * 2];
	int first[4] = { 0 };
	int n, n_items, n_foes;
	g_props.decos = 0;
	lay(level, sp, &n, items, &n_items, foes, &n_foes, first);
	plants(level);
	map_begin(m, sp, n, level, skill, k_levels[level].x, k_levels[level].y, k_levels[level].yaw);
	m->start_z = k_levels[level].z;
	m->decos = g_props.decos;
	memcpy(m->deco, g_props.deco, sizeof m->deco);
	if (level == 0) {
		m->parts = 3;
		memcpy(m->part_first, first, sizeof first);
	}
	map_fill(m, items, n_items, foes, n_foes);
	for (int i = 0; level == 3 && i < m->foes; i++)
		for (int h = 0; h < 3; h++)
			if (m->foe[i].x > k_houses[h][0] && m->foe[i].x < k_houses[h][2] && m->foe[i].y > k_houses[h][1] && m->foe[i].y < k_houses[h][3])
				m->foe[i].group = h + 1;
}

/* a tree's trunk keeps a walker off */
static void trunks(const struct cl_map *m, float *x, float *y, float z, float r)
{
	for (int i = 0; i < m->decos; i++) {
		const struct cl_deco *d = &m->deco[i];
		float dx = *x - d->x, dy = *y - d->y, far = hypotf(dx, dy), least = r + 0.25f;
		if (d->kind <= CL_DECO_TREE && far < least && far > 1e-4f && fabsf(z - d->z) < 2.0f) {
			*x = d->x + dx / far * least;
			*y = d->y + dy / far * least;
		}
	}
}

/* A lift that goes a whole number of storeys is a cabin: walls round it, and a door at every floor on its most open side. */
static bool cabin_lift(const struct cl_room *r)
{
	float span = r->top - r->floor;
	return r->kind == CL_LIFT && r->n == 4 && span > CL_STOREY - 0.05f && fabsf(remainderf(span, CL_STOREY)) < 0.05f;
}

static void cabin_make(struct spec *sp, int *n, int at, const struct cl_design *d, const struct cl_room *r, const int *t)
{
	float x0 = fminf(r->x[0], r->x[2]), x1 = fmaxf(r->x[0], r->x[2]), y0 = fminf(r->y[0], r->y[2]), y1 = fmaxf(r->y[0], r->y[2]);
	int side = 3, most = -1;
	for (int k = 3; k >= 0; k--) {          /* west, east, north, south */
		float x = k == 0 ? x0 - 0.15f : k == 1 ? x1 + 0.15f : (x0 + x1) * 0.5f, y = k == 2 ? y0 - 0.15f : k == 3 ? y1 + 0.15f : (y0 + y1) * 0.5f;
		int open = 0;
		for (int i = 0; i < d->rooms; i++) {
			const struct cl_room *o = &d->room[i];
			if (o->kind == CL_PLAIN && o->floor >= r->floor - 0.05f && o->floor <= r->top + 0.05f && o->floor + o->height < CL_SKY_MIN && o->n == 4 &&
			    x > fminf(o->x[0], o->x[2]) && x < fmaxf(o->x[0], o->x[2]) && y > fminf(o->y[0], o->y[2]) && y < fmaxf(o->y[0], o->y[2]))
				open++;
		}
		if (open > most)
			most = open, side = k;
	}
	const float in = 0.2f;
	float cx0 = x0 + in, cy0 = y0 + in, cx1 = x1 - in, cy1 = y1 - in;
	int m = 0;
	box(&sp[at], &m, cx0, cy0, cx1, cy1, r->floor, r->floor + CABIN, 1.0f, CL_TEX_METAL, CL_TEX_METAL, CL_TEX_METAL);
	sp[at].kind = CL_LIFT;
	sp[at].top = r->top;
	sp[at].key = (int)lroundf(CL_STOREY * 100.0f);
	for (float z = r->floor; z <= r->top + 0.1f; z += CL_STOREY) {
		box(sp, n, side == 0 ? x0 : side == 1 ? cx1 : cx0, side == 2 ? y0 : side == 3 ? cy1 : cy0, side == 0 ? cx0 : side == 1 ? x1 : cx1,
		    side == 2 ? cy0 : side == 3 ? y1 : cy1, z, z + 2.2f, 0.9f, t[0], CL_TEX_METAL, CL_TEX_METAL);
		if (*n <= CL_SECTORS) {
			sp[*n - 1].kind = CL_DOOR;
			sp[*n - 1].key = CL_KEY_LIFT;
		}
	}
}

void cl_map_design(struct cl_map *m, const struct cl_design *d, int skill)
{
	struct cl_design *round = d->rounds || d->strokes ? malloc(sizeof *round) : NULL;
	if (round) {
		*round = *d;
		ce_round_apply(round);
		ce_stroke_apply(round);
		d = round;
	}
	static const int style[CL_ST_N][3] = {          /* wall, floor, ceiling */
		[CL_ST_BRICK] = { CL_TEX_BRICK, CL_TEX_STONE, CL_TEX_BEAM }, [CL_ST_STONE] = { CL_TEX_STONE, CL_TEX_PLANK, CL_TEX_BEAM },
		[CL_ST_RACKS] = { CL_TEX_RACK, CL_TEX_STONE, CL_TEX_BRICK }, [CL_ST_COAL] = { CL_TEX_BRICK, CL_TEX_COAL, CL_TEX_BEAM },
		[CL_ST_METAL] = { CL_TEX_METAL, CL_TEX_PLANK, CL_TEX_METAL }, [CL_ST_EARTH] = { CL_TEX_STONE, CL_TEX_DIRT, CL_TEX_STONE },
		[CL_ST_GARDEN] = { CL_TEX_FENCE, CL_TEX_GRASS, CL_TEX_SKY }, [CL_ST_PATH] = { CL_TEX_FENCE, CL_TEX_COBBLE, CL_TEX_SKY },
		[CL_ST_HOUSE] = { CL_TEX_PLASTER, CL_TEX_PLANK, CL_TEX_BEAM }, [CL_ST_LOGS] = { CL_TEX_LOGS, CL_TEX_DIRT, CL_TEX_BEAM },
		[CL_ST_DECK] = { CL_TEX_PLANK, CL_TEX_PLANK, CL_TEX_SKY },
		[CL_ST_WATER] = { CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8, CL_TEX_WATER, CL_TEX_SKY },
		/* (CL_TEX_OPEN: no wall, the land goes on to the forest and the mountains) */
		[CL_ST_LAND] = { CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8, CL_TEX_GRASS, CL_TEX_SKY },
		[CL_ST_ROAD] = { CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8, CL_TEX_DIRT, CL_TEX_SKY },
		[CL_ST_FENCE] = { CL_TEX_FENCE, CL_TEX_PLANK, CL_TEX_SKY },
		[CL_ST_WALL] = { CL_TEX_STONE, CL_TEX_STONE, CL_TEX_SKY },
	};
	struct spec sp[CL_SECTORS];
	int n = d->rooms < 0 ? 0 : d->rooms > CL_SECTORS ? CL_SECTORS : d->rooms;
	for (int i = 0; i < n; i++) {
		const struct cl_room *r = &d->room[i];
		const int *t = style[r->style >= 0 && r->style < CL_ST_N ? r->style : 0];
		int corners = r->n < 0 ? 0 : r->n > CL_ROOM_CORNERS ? CL_ROOM_CORNERS : r->n;
		sp[i] = (struct spec){ .floor = r->floor, .ceil = (r->kind == CL_LIFT ? r->top : r->floor) + r->height, .light = r->light, .wall = t[0],
		                       .floor_tex = t[1], .ceil_tex = r->floor + r->height >= CL_SKY_MIN ? CL_TEX_SKY : t[2],
		                       .kind = r->kind == CL_WINDOW ? CL_PLAIN : r->kind, .key = r->kind == CL_DOOR ? r->key : CL_KEY_NONE, .top = r->top };
		if (r->kind == CL_WINDOW)
			sp[i].floor_tex = CL_TEX_SILL;
		for (int k = 0; k < corners; k++) {
			sp[i].pt[k][0] = r->x[k];
			sp[i].pt[k][1] = r->y[k];
		}
	}
	for (int i = 0, rooms = n; i < rooms; i++)
		if (cabin_lift(&d->room[i]))
			cabin_make(sp, &n, i, d, &d->room[i], style[d->room[i].style >= 0 && d->room[i].style < CL_ST_N ? d->room[i].style : 0]);
	/* the houses' roofs: what of the walls' tops and the top rooms lies at the eaves becomes two slopes */
	for (int k = 0; k < d->roofs; k++) {
		const struct cl_roof_at *r = &d->roof[k];
		const float house[4] = { r->x0, r->y0, r->x1, r->y1 };
		/* (the deeper the house, the higher its ridge: a low one does not show from the ground) */
		g_rise = fminf(4.5f, fmaxf(ROOF_RISE, (r->y1 - r->y0) * 0.4f));
		for (int i = 0, rooms = n; i < rooms && i < d->rooms; i++) {
			struct spec s = sp[i];
			float x0, y0, x1, y1;
			if (s.floor_tex == CL_TEX_ROOF || s.ceil_tex != CL_TEX_SKY || fabsf(s.floor - r->eave) > 0.01f || n + 2 > CL_SECTORS)
				continue;
			x0 = fminf(s.pt[0][0], s.pt[2][0]), x1 = fmaxf(s.pt[0][0], s.pt[2][0]);
			y0 = fminf(s.pt[0][1], s.pt[2][1]), y1 = fmaxf(s.pt[0][1], s.pt[2][1]);
			if (x0 < r->x0 - 0.01f || x1 > r->x1 + 0.01f || y0 < r->y0 - 0.01f || y1 > r->y1 + 0.01f)
				continue;
			int was = n;
			roof(sp, &n, house, x0, y0, x1, y1, r->eave, s.wall);
			if (n > was)                    /* (the first half takes the room's own place) */
				sp[i] = sp[--n];
		}
	}
	g_rise = ROOF_RISE;
	map_begin(m, sp, n, 0, skill, d->start_x, d->start_y, d->start_yaw);
	m->decos = 0;
	for (int i = 0; i < d->decos && i < CE_DECOS; i++)
		m->deco[m->decos++] = d->deco[i];
	map_fill(m, d->item, d->items, d->foe, d->foes);
	free(round);
}

const struct cl_map *cl_map_cellar(void)
{
	static struct cl_map m;
	if (!m.n)
		cl_map_load(&m, 0, CL_CAT);
	return &m;
}

/* ---- where ----------------------------------------------------------------------------------------------------------- */

static bool inside(const struct cl_sector *s, float x, float y)
{
	bool in = false;
	for (int k = 0, l = s->n - 1; k < s->n; l = k++)
		if ((s->y[k] > y) != (s->y[l] > y) && x < (s->x[l] - s->x[k]) * (y - s->y[k]) / (s->y[l] - s->y[k]) + s->x[k])
			in = !in;
	return in;
}

int cl_sector_at(const struct cl_map *m, float x, float y)
{
	for (int i = 0; i < m->n; i++)
		if (inside(&m->s[i], x, y))
			return i;
	return -1;
}

int cl_sector_z(const struct cl_map *m, float x, float y, float z)
{
	int under = -1, lowest = -1;
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *s = &m->s[i];
		if (x < s->bx0 - 0.01f || x > s->bx1 + 0.01f || y < s->by0 - 0.01f || y > s->by1 + 0.01f || !inside(s, x, y))
			continue;
		if (s->floor <= z + CL_STEP && (under < 0 || s->floor > m->s[under].floor))
			under = i;
		if (lowest < 0 || s->floor < m->s[lowest].floor)
			lowest = i;
	}
	return under >= 0 ? under : lowest;
}

/* The nearest point of the edge k of s to (x, y). */
static void nearest(const struct cl_sector *s, int k, float x, float y, float *nx, float *ny)
{
	int l = (k + 1) % s->n;
	float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k];
	float t = ((x - s->x[k]) * ex + (y - s->y[k]) * ey) / (ex * ex + ey * ey);
	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	*nx = s->x[k] + ex * t;
	*ny = s->y[k] + ey * t;
}

/* who walks: the cat, or a mouse */
struct body {
	float r, h, step;
	bool swims;                     /* goes into water: the cat only, and pays for it */
};

static const struct body k_cat = { CL_RADIUS, CL_HEIGHT, CL_STEP, true };

static struct body foe_body(const struct cl_foe *o)
{
	const struct cl_foe_kind *k = &cl_foe_kinds[o->type];
	return (struct body){ k->r, k->h, k->step, false };
}

/* Can one whose feet are at z go from a through the edge into b? (b < 0: a wall) */
static bool passable(const struct cl_map *m, int a, int b, float z, const struct body *w)
{
	if (b < 0)
		return false;
	const struct cl_sector *s = &m->s[a], *o = &m->s[b];
	float lo = fmaxf(s->floor, o->floor), hi = fminf(s->ceil, o->ceil);
	if (o->floor_tex == CL_TEX_WATER && s->floor_tex != CL_TEX_WATER && !w->swims)
		return false;
	if (o->floor_tex == CL_TEX_SILL)
		return false;                   /* (nor climbs through a window) */
	return o->floor <= z + w->step && hi - lo >= w->h && hi - fmaxf(z, o->floor) >= w->h - 1e-3f;
}

/* Out of every wall that is nearer than the body's radius. The sectors looked at are the one it stands in and the ones reached from there through portals it
 * fits, as far as the radius goes: a wall behind a wall is not felt. */
static void push_out(const struct cl_map *m, int at, float *x, float *y, float z, const struct body *w)
{
	for (int round = 0; round < 4; round++) {
		int list[CL_SECTORS], n = 1;
		bool seen[CL_SECTORS] = { false };
		bool moved = false;
		list[0] = at;
		seen[at] = true;
		for (int i = 0; i < n; i++) {
			const struct cl_sector *s = &m->s[list[i]];
			for (int k = 0; k < s->n; k++) {
				float nx, ny;
				nearest(s, k, *x, *y, &nx, &ny);
				float dx = *x - nx, dy = *y - ny, d = hypotf(dx, dy);
				if (d >= w->r)
					continue;
				bool open = false;
				for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
					int b = s->next[k][q];
					if (!passable(m, list[i], b, z, w))
						continue;
					open = true;
					if (!seen[b]) {
						seen[b] = true;
						list[n++] = b;
					}
				}
				if (open || d < 1e-5f)
					continue;
				*x = nx + dx / d * w->r;
				*y = ny + dy / d * w->r;
				moved = true;
			}
		}
		if (!moved)
			break;
	}
}

/* The floor under the cat and the ceiling over it: of every sector its body reaches into. */
static void heights(const struct cl_map *m, int at, float x, float y, float z, const struct body *w, float *floor, float *ceil)
{
	int list[CL_SECTORS], n = 1;
	bool seen[CL_SECTORS] = { false };
	list[0] = at;
	seen[at] = true;
	*floor = m->s[at].floor;
	*ceil = m->s[at].ceil;
	for (int i = 0; i < n; i++) {
		const struct cl_sector *s = &m->s[list[i]];
		for (int k = 0; k < s->n; k++)
			for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
				int b = s->next[k][q];
				float nx, ny;
				if (seen[b])
					continue;
				nearest(s, k, x, y, &nx, &ny);
				if (hypotf(x - nx, y - ny) >= w->r - 1e-3f || !passable(m, list[i], b, z, w))
					continue;
				seen[b] = true;
				list[n++] = b;
				*floor = fmaxf(*floor, m->s[b].floor);
				*ceil = fminf(*ceil, m->s[b].ceil);
			}
	}
}

/* ---- the doors, the lift, the keys ----------------------------------------------------------------------------------- */

/* how far (x, y) is from the sector: 0 inside */
static float away(const struct cl_sector *s, float x, float y, float *px, float *py)
{
	float best = 1e9f;
	*px = x;
	*py = y;
	if (inside(s, x, y))
		return 0.0f;
	for (int k = 0; k < s->n; k++) {
		float nx, ny;
		nearest(s, k, x, y, &nx, &ny);
		float d = hypotf(x - nx, y - ny);
		if (d < best) {
			best = d;
			*px = nx;
			*py = ny;
		}
	}
	return best;
}

/* move *v towards `to`; true when there */
static bool slide(float *v, float to, float step)
{
	*v = *v < to ? fminf(to, *v + step) : fmaxf(to, *v - step);
	return *v == to;
}

/* The quarter circle a swinging door's leaf goes through: is a body of radius r there? Then *out is how far it is from being clear of it, and
 * (*nx, *ny) the way out, straight from the hinge. */
static bool in_sweep(const struct cl_sector *s, float x, float y, float z, float r, float *nx, float *ny, float *out)
{
	float hx, hy, vx, vy, cx = 0.0f, cy = 0.0f;
	if (z >= s->high || z < s->floor - 0.5f || !cl_hung(s, &hx, &hy, &vx, &vy))
		return false;
	for (int q = 0; q < s->n; q++)
		cx += s->x[q] / (float)s->n, cy += s->y[q] / (float)s->n;
	float side = -vy * (hx - cx) + vx * (hy - cy) > 0.0f ? 1.0f : -1.0f;
	float dx = x - hx, dy = y - hy, d = hypotf(dx, dy), len = hypotf(vx, vy), far = len + r + CL_LEAF_THICK * 0.5f;
	float a = side * atan2f(vx * dy - vy * dx, vx * dx + vy * dy);
	if (d >= far - 0.02f || d < 1e-4f || a < 0.05f || a > 1.62f)
		return false;
	*nx = dx / d;
	*ny = dy / d;
	*out = far - d;
	return true;
}

static void door_step(const struct cl_map *m, struct cl_sector *s, const struct cl_player *p, float dt)
{
	float px, py;
	bool in_the_way = away(s, p->x, p->y, &px, &py) < CL_RADIUS + 0.05f && p->z > s->floor - 0.5f && p->z < s->high;
	for (int i = 0; i < m->foes; i++)
		if (m->foe[i].state != CL_M_BROKEN && m->foe[i].z > s->floor - 0.5f && m->foe[i].z < s->high)
			in_the_way |= away(s, m->foe[i].x, m->foe[i].y, &px, &py) < cl_foe_kinds[m->foe[i].type].r;
	if (s->key == CL_KEY_LIFT && s->lift >= 0) {     /* open while the cabin stands here and the cat is by it */
		const struct cl_sector *cab = &m->s[s->lift];
		bool want = cab->move != CL_RISING && cab->move != CL_FALLING && fabsf(cab->floor - s->floor) < 0.05f &&
		            (p->sector == s->lift || (fabsf(p->z - s->floor) < 1.0f && away(s, p->x, p->y, &px, &py) < 1.6f));
		if (want || in_the_way)
			slide(&s->ceil, s->high, DOOR_SPEED * dt);
		else
			slide(&s->ceil, s->low, DOOR_SPEED * dt);
		s->move = s->ceil >= s->high - 0.01f ? CL_AT_HIGH : CL_AT_LOW;
		return;
	}
	float nx, ny, out;
	bool swept = s->how == CL_DOOR_HINGE && in_sweep(s, p->x, p->y, p->z, CL_RADIUS, &nx, &ny, &out);
	in_the_way |= swept;
	if (s->move == CL_RISING && swept && s->timer < DOOR_WAITS) {
		s->timer += dt;                         /* (the leaf waits for the cat to step back, but not for ever) */
		return;
	}
	if (s->move == CL_RISING && slide(&s->ceil, s->high, DOOR_SPEED * dt)) {
		s->move = CL_AT_HIGH;
		s->timer = 0.0f;
	} else if (s->move == CL_AT_HIGH) {
		s->timer = in_the_way ? 0.0f : s->timer + dt;
		if (s->timer >= DOOR_STAYS)
			s->move = CL_FALLING;
	} else if (s->move == CL_FALLING) {
		if (in_the_way)
			s->move = CL_RISING;                    /* (it does not shut on a tail) */
		else if (slide(&s->ceil, s->low, DOOR_SPEED * dt))
			s->move = CL_AT_LOW;
	}
}

/* a lift with stops: on to the next floor the way it is going, turning round at the ends */
static void lift_next(struct cl_sector *s)
{
	if (s->floor + s->dir * s->stop > s->high + 0.05f || s->floor + s->dir * s->stop < s->low - 0.05f)
		s->dir = -s->dir;
	s->target = fminf(s->high, fmaxf(s->low, s->floor + s->dir * s->stop));
	s->move = s->target > s->floor ? CL_RISING : CL_FALLING;
	s->timer = -LIFT_DOORS;
}

static void stops_step(struct cl_sector *s, float dt)
{
	if (s->move == CL_RISING || s->move == CL_FALLING) {
		if (s->timer < 0.0f) {                  /* (the doors shut first) */
			s->timer += dt;
			return;
		}
		bool there = slide(&s->floor, s->target, 2.0f * LIFT_SPEED * dt);
		s->ceil = s->floor + s->cab;
		if (there) {
			s->move = CL_AT_LOW;            /* (standing, at whichever floor) */
			s->timer = 0.0f;
		}
	}
}

static void lift_step(struct cl_sector *s, bool on, float dt)
{
	if (s->stop > 0.0f) {
		stops_step(s, dt);
		return;
	}
	if (!on)
		s->ridden = false;
	if (s->move == CL_RISING || s->move == CL_FALLING) {
		if (slide(&s->floor, s->move == CL_RISING ? s->high : s->low, LIFT_SPEED * dt)) {
			s->move = s->move == CL_RISING ? CL_AT_HIGH : CL_AT_LOW;
			s->timer = 0.0f;
		}
		return;
	}
	if (on && !s->ridden) {
		s->timer += dt;
		if (s->timer >= LIFT_WAIT) {
			s->move = s->move == CL_AT_LOW ? CL_RISING : CL_FALLING;
			s->ridden = true;
		}
	} else if (!on && s->move == CL_AT_HIGH) {
		s->timer += dt;
		if (s->timer >= LIFT_STAYS)
			s->move = CL_FALLING;
	} else {
		s->timer = 0.0f;
	}
}

/* ---- sight, the corks, the mice -------------------------------------------------------------------------------------- */

/* The straight line from a (in sector `at`) to b: true when nothing is in the way; *end is then the sector b is in. */
static bool trace(const struct cl_map *m, int at, float ax, float ay, float az, float bx, float by, float bz, int *end)
{
	float dx = bx - ax, dy = by - ay, near = 0.0f;
	if (leaves_cross(m, ax, ay, az, bx, by, bz))
		return false;
	for (int depth = 0; depth < CL_SECTORS; depth++) {
		const struct cl_sector *s = &m->s[at];
		int edge = -1;
		float best = 1e9f;
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k];
			float den = dx * ey - dy * ex;
			if (den * s->turn <= 1e-9f)
				continue;                               /* (the line does not go OUT through this edge) */
			float ox = s->x[k] - ax, oy = s->y[k] - ay;
			float t = (ox * ey - oy * ex) / den, u = (ox * dy - oy * dx) / den;
			if (u < -1e-4f || u > 1.0001f || t < near - 1e-3f || t >= best)
				continue;
			best = t;
			edge = k;
		}
		if (edge < 0 || best > 1.0f)
			break;
		float z = az + (bz - az) * best;
		int next = -1;
		for (int q = 0; q < CL_OVER && s->next[edge][q] >= 0 && next < 0; q++) {
			const struct cl_sector *o = &m->s[s->next[edge][q]];
			if (z >= fmaxf(s->floor, o->floor) && z <= fminf(s->ceil, o->ceil))
				next = s->next[edge][q];
		}
		if (next < 0)
			return false;
		at = next;
		near = best;
	}
	if (bz < m->s[at].floor || bz > m->s[at].ceil)
		return false;
	if (end)
		*end = at;
	return true;
}

bool cl_sees(const struct cl_map *m, int at, float ax, float ay, float az, float bx, float by, float bz)
{
	return trace(m, at, ax, ay, az, bx, by, bz, NULL);
}

float cl_chase(const struct cl_map *m, const struct cl_player *p, float *x, float *y, float *z, int *sector)
{
	float eye = cl_player_eye(p), bx = -cosf(p->yaw), by = -sinf(p->yaw), got = 0.0f;
	*x = p->x;
	*y = p->y;
	*z = eye;
	*sector = p->sector;
	for (int i = 1; i <= 42; i++) {
		float d = CL_CHASE * (float)i / 42.0f;
		/* (a hand's breadth further must be free too, so that the eye never touches a wall) */
		float cx = p->x + bx * d, cy = p->y + by * d, ex = p->x + bx * (d + 0.15f), ey = p->y + by * (d + 0.15f);
		int at = cl_sector_z(m, cx, cy, p->z);
		if (at < 0 || cl_sector_z(m, ex, ey, p->z) < 0)
			break;
		float cz = fminf(eye + 0.32f * d / CL_CHASE, m->s[at].ceil - 0.1f);
		if (cz < m->s[at].floor + 0.1f || !cl_sees(m, p->sector, p->x, p->y, eye, ex, ey, cz))
			break;
		*x = cx;
		*y = cy;
		*z = cz;
		*sector = at;
		got = d;
	}
	return got;
}

int cl_foes_left(const struct cl_map *m)
{
	int n = 0;
	for (int i = 0; i < m->foes; i++)
		n += m->foe[i].state != CL_M_BROKEN;
	return n;
}

/* ---- the weapons ----------------------------------------------------------------------------------------------------- */

bool cl_loaded(const struct cl_player *p, int w)
{
	return w >= 0 && w < CL_W_N && p->corks >= k_weapon[w].corks && p->bottles >= k_weapon[w].bottles && (w != CL_W_LASER || p->charge >= CL_CHARGE_SHOT);
}

bool cl_select(struct cl_player *p, int w)
{
	if (w < 0 || w >= CL_W_N || !(p->owned & 1u << w))
		return false;
	if (w != p->weapon)
		p->reload = fmaxf(p->reload, 0.2f);             /* (it takes a moment to get it out) */
	p->weapon = w;
	return true;
}

void cl_cycle(struct cl_player *p, int step)
{
	for (int i = 1; i < CL_W_N; i++) {
		int w = (p->weapon + step * i + CL_W_N * CL_W_N) % CL_W_N;
		if (p->owned & 1u << w && cl_loaded(p, w)) {
			cl_select(p, w);
			return;
		}
	}
}

static unsigned hurt_foe(struct cl_foe *o, int damage)
{
	if (o->state == CL_M_BROKEN)
		return 0;
	o->hurt = 0.18f;
	o->hp -= damage;
	if (o->hp <= 0) {
		o->hp = 0;
		o->state = CL_M_BROKEN;
		return CL_EV_BROKE;
	}
	if (o->state == CL_M_IDLE) {
		o->state = CL_M_CHASE;
		o->timer = 0.0f;
	}
	return 0;
}

static unsigned hurt_cat(const struct cl_map *m, struct cl_player *p, int damage)
{
	damage = damage > 0 ? (damage * (1 + m->skill) + 1) / 2 : 0;       /* half, all of it, half as much again */
	if (p->health <= 0 || damage <= 0)
		return 0;
	p->health = p->health > damage ? p->health - damage : 0;
	p->hurt = 0.35f;
	return CL_EV_BITTEN | (p->health ? 0 : CL_EV_DOWN);
}

static struct cl_shot *shot_add(struct cl_map *m, int kind, int sector, float x, float y, float z, float yaw, float slope, float speed)
{
	for (int i = 0; i < CL_SHOTS; i++)
		if (!m->shot[i].live) {
			m->shot[i] = (struct cl_shot){ .x = x, .y = y, .z = z, .vx = cosf(yaw) * speed, .vy = sinf(yaw) * speed, .vz = slope * speed,
			                               .sector = sector, .kind = kind, .live = true };
			return &m->shot[i];
		}
	return NULL;
}

/* ---- Tom hits a helper ----------------------------------------------------------------------------------------------- */

#define PAL_R 0.22f             /* what a shot can hit of it */
#define PAL_H 0.8f
#define PAL_FLEES 2.2f          /* seconds it is seen running before it is gone */

static bool pal_there(const struct cl_pal *a) { return !a->gone && a->flee <= 0.0f; }

static void pal_scare(struct cl_pal *a)
{
	if (pal_there(a))
		a->flee = PAL_FLEES;
}

/* the claws: the nearest enemy in front, within reach */
static void swipe(struct cl_map *m, const struct cl_player *p)
{
	struct cl_foe *best = NULL;
	float near = 1e9f, eye = cl_player_eye(p);
	for (int i = 0; i < m->foes; i++) {
		struct cl_foe *o = &m->foe[i];
		float dx = o->x - p->x, dy = o->y - p->y, d = hypotf(dx, dy);
		if (o->state == CL_M_BROKEN || d >= near || d > CL_RADIUS + cl_foe_kinds[o->type].r + 0.45f || fabsf(o->z - p->z) > 0.6f ||
		    fabsf(remainderf(atan2f(dy, dx) - p->yaw, 2.0f * (float)M_PI)) > 0.8f ||
		    !cl_sees(m, p->sector, p->x, p->y, eye, o->x, o->y, o->z + cl_foe_kinds[o->type].h * 0.5f))
			continue;
		near = d;
		best = o;
	}
	if (best) {
		hurt_foe(best, 2);                              /* (what it breaks shows in cl_foes_left) */
		return;
	}
	for (int i = 0; i < m->pals; i++) {             /* nothing else there: it was a friend */
		const struct cl_foe *o = &m->pal[i].o;
		float dx = o->x - p->x, dy = o->y - p->y, d = hypotf(dx, dy);
		if (d <= CL_RADIUS + PAL_R + 0.45f && fabsf(o->z - p->z) <= 0.6f && fabsf(remainderf(atan2f(dy, dx) - p->yaw, 2.0f * (float)M_PI)) <= 0.8f &&
		    cl_sees(m, p->sector, p->x, p->y, eye, o->x, o->y, o->z + PAL_H * 0.5f))
			pal_scare(&m->pal[i]);
	}
}

bool cl_fire(struct cl_map *m, struct cl_player *p)
{
	int w = p->weapon;
	if (p->reload > 0.0f || p->health <= 0 || !cl_loaded(p, w))
		return false;
	if (w == CL_W_CLAWS) {
		swipe(m, p);
		p->reload = k_weapon[w].reload;
		return true;
	}
	float eye = cl_player_eye(p), z = eye - 0.12f, yaw = p->yaw, slope = tanf(p->pitch);
	float near = 1e9f;
	struct cl_foe *aimed = NULL;
	for (int i = 0; i < m->foes; i++) {
		struct cl_foe *o = &m->foe[i];
		float dx = o->x - p->x, dy = o->y - p->y, d = hypotf(dx, dy), mz = o->z + cl_foe_kinds[o->type].h * 0.5f;
		float off = remainderf(atan2f(dy, dx) - p->yaw, 2.0f * (float)M_PI);
		if (o->state == CL_M_BROKEN || d < 0.05f || d >= near || fabsf(off) > AIM + 0.15f / d || !cl_sees(m, p->sector, p->x, p->y, eye, o->x, o->y, mz))
			continue;
		near = d;
		aimed = o;
		yaw = atan2f(dy, dx);
		slope = (mz - z) / d;
	}
	if (w == CL_W_LASER) {                  /* light: there at once */
		int friend = -1;                /* one that stands in the beam takes it */
		for (int i = 0; i < m->pals; i++) {
			const struct cl_foe *o = &m->pal[i].o;
			float dx = o->x - p->x, dy = o->y - p->y, on = dx * cosf(yaw) + dy * sinf(yaw), by = fabsf(dy * cosf(yaw) - dx * sinf(yaw));
			float at = z + slope * on;
			if (pal_there(&m->pal[i]) && on > 0.0f && on < near && by < PAL_R && at > o->z && at < o->z + PAL_H &&
			    cl_sees(m, p->sector, p->x, p->y, eye, o->x, o->y, at)) {
				near = on;
				friend = i;
			}
		}
		if (friend >= 0)
			pal_scare(&m->pal[friend]);
		else if (aimed)
			hurt_foe(aimed, 1);
		p->charge -= CL_CHARGE_SHOT;
		p->reload = k_weapon[w].reload;
		return true;
	}
	if (w == CL_W_AUTO || w == CL_W_MINI) { /* it shakes: the corks stray a little, by turns */
		static const float stray[5] = { 0.0f, 0.025f, -0.018f, 0.012f, -0.028f };
		yaw += stray[p->corks % 5];
	}
	bool gone = shot_add(m, w == CL_W_FIZZ ? CL_SHOT_FIZZ : CL_SHOT_CORK, p->sector, p->x, p->y, z, yaw, slope, w == CL_W_FIZZ ? FIZZ_SPEED : CORK_SPEED);
	if (!gone)
		return false;
	p->corks -= k_weapon[w].corks;
	p->bottles -= k_weapon[w].bottles;
	p->reload = k_weapon[w].reload;
	return true;
}

/* The champagne goes off where it stopped: everything near that the spot can see takes it, the more the nearer - the cat too. */
static unsigned burst(struct cl_map *m, struct cl_player *p, const struct cl_shot *c)
{
	unsigned ev = CL_EV_BURST;
	int b = 0;
	for (int i = 1; i < CL_BURSTS; i++)
		if (m->burst[i].age > m->burst[b].age || !m->burst[i].live)
			b = i;
	m->burst[b] = (struct cl_burst){ .x = c->x, .y = c->y, .z = c->z, .live = true };
	for (int i = 0; i < m->foes; i++) {
		struct cl_foe *o = &m->foe[i];
		float d = hypotf(o->x - c->x, o->y - c->y) - cl_foe_kinds[o->type].r;
		if (o->state == CL_M_BROKEN || d > BURST_R || !cl_sees(m, c->sector, c->x, c->y, c->z, o->x, o->y, o->z + cl_foe_kinds[o->type].h * 0.5f))
			continue;
		ev |= hurt_foe(o, d < 0.3f ? BURST_DAMAGE : 1 + (int)((float)(BURST_DAMAGE - 1) * (1.0f - d / BURST_R)));
	}
	for (int i = 0; i < m->pals; i++) {
		const struct cl_foe *o = &m->pal[i].o;
		if (!c->pal && hypotf(o->x - c->x, o->y - c->y) - PAL_R < BURST_R && cl_sees(m, c->sector, c->x, c->y, c->z, o->x, o->y, o->z + PAL_H * 0.5f))
			pal_scare(&m->pal[i]);
	}
	float d = hypotf(p->x - c->x, p->y - c->y);
	if (d < BURST_R && cl_sees(m, c->sector, c->x, c->y, c->z, p->x, p->y, p->z + CL_HEIGHT * 0.5f))
		ev |= hurt_cat(m, p, (int)(24.0f * (1.0f - d / BURST_R)));
	return ev;
}

static unsigned shot_step(struct cl_map *m, struct cl_player *p, struct cl_shot *c, float dt)
{
	unsigned ev = 0;
	float speed = hypotf(c->vx, c->vy);
	int steps = 1 + (int)(speed * dt / 0.1f);
	float h = dt / (float)steps;
	bool stopped = false;
	for (int i = 0; i < steps && !stopped; i++) {
		float x = c->x + c->vx * h, y = c->y + c->vy * h, z = c->z + c->vz * h;
		int at;
		if (!trace(m, c->sector, c->x, c->y, c->z, x, y, z, &at)) {
			stopped = true;
			break;
		}
		c->x = x;
		c->y = y;
		c->z = z;
		c->sector = at;
		if (c->kind == CL_SHOT_NUT) {
			if (hypotf(p->x - x, p->y - y) < CL_RADIUS && z > p->z && z < p->z + CL_HEIGHT) {
				stopped = true;
				ev |= hurt_cat(m, p, NUT_HURTS);
			}
			continue;
		}
		for (int k = 0; k < m->pals && !stopped && !c->pal; k++) {
			const struct cl_foe *o = &m->pal[k].o;
			if (!pal_there(&m->pal[k]) || hypotf(o->x - x, o->y - y) > PAL_R + 0.05f || z < o->z - 0.05f || z > o->z + PAL_H)
				continue;
			stopped = true;
			pal_scare(&m->pal[k]);
		}
		for (int k = 0; k < m->foes && !stopped; k++) {
			struct cl_foe *o = &m->foe[k];
			const struct cl_foe_kind *kind = &cl_foe_kinds[o->type];
			if (o->state == CL_M_BROKEN || hypotf(o->x - x, o->y - y) > kind->r + 0.05f || z < o->z - 0.05f || z > o->z + kind->h + 0.05f)
				continue;
			stopped = true;
			if (c->kind == CL_SHOT_CORK)
				ev |= hurt_foe(o, 1);
		}
	}
	c->age += dt;
	if (stopped || c->age > 3.0f) {
		c->live = false;
		if (stopped && c->kind == CL_SHOT_FIZZ)
			ev |= burst(m, p, c);
	}
	return ev;
}

/* ---- the enemies ----------------------------------------------------------------------------------------------------- */

/* Where to head when the cat is not to be seen: through the first edge of the shortest way of sectors to its own. False: no way (a shut door). */
static bool way_to(const struct cl_map *m, const struct cl_foe *o, int goal, float *tx, float *ty)
{
	const struct body body = foe_body(o);
	int list[CL_SECTORS], first[CL_SECTORS], n = 1;
	bool seen[CL_SECTORS] = { false };
	list[0] = o->sector;
	first[0] = -1;
	seen[o->sector] = true;
	for (int i = 0; i < n; i++) {
		const struct cl_sector *s = &m->s[list[i]];
		float z = i ? s->floor : o->z;
		for (int kq = 0; kq < s->n * CL_OVER; kq++) {
			int k = kq / CL_OVER, b = s->next[k][kq % CL_OVER];
			if (b < 0 || seen[b] || !passable(m, list[i], b, z, &body))
				continue;
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k], len = hypotf(ex, ey);
			if (len < body.r * 2.0f)
				continue;
			seen[b] = true;
			first[n] = i ? first[i] : k;
			list[n] = b;
			if (b == goal) {
				const struct cl_sector *from = &m->s[o->sector];
				int e = first[n], f = (e + 1) % from->n;
				float fx = from->x[f] - from->x[e], fy = from->y[f] - from->y[e], fl = hypotf(fx, fy);
				/* a little past the middle of the edge, so that it really gets through */
				*tx = (from->x[e] + from->x[f]) * 0.5f + from->turn * fy / fl * 0.3f;
				*ty = (from->y[e] + from->y[f]) * 0.5f - from->turn * fx / fl * 0.3f;
				return true;
			}
			n++;
		}
	}
	return false;
}

static void foe_move(const struct cl_map *m, struct cl_foe *o, float dx, float dy)
{
	const struct body body = foe_body(o);
	float x = o->x + dx, y = o->y + dy;
	trunks(m, &x, &y, o->z, body.r);
	leaves_push(m, &x, &y, o->z, body.r, body.h);
	push_out(m, o->sector, &x, &y, o->z, &body);
	int at = cl_sector_z(m, x, y, o->z);
	if (at < 0)
		return;
	o->x = x;
	o->y = y;
	o->sector = at;
}

static unsigned foe_step(struct cl_map *m, struct cl_foe *o, struct cl_player *p, float dt)
{
	const struct cl_foe_kind *kind = &cl_foe_kinds[o->type];
	const struct body body = foe_body(o);
	unsigned ev = 0;
	o->hurt = fmaxf(0.0f, o->hurt - dt);
	o->rest = fmaxf(0.0f, o->rest - dt);
	float floor, ceil;
	heights(m, o->sector, o->x, o->y, o->z, &body, &floor, &ceil);
	o->z = o->z <= floor + 1e-3f || floor >= o->z - 0.05f ? floor : fmaxf(floor, o->z - 3.0f * dt);
	if (o->state == CL_M_BROKEN)
		return 0;
	float dx = p->x - o->x, dy = p->y - o->y, d = hypotf(dx, dy), head = o->z + kind->h * 0.8f;
	bool sees = d < SIGHT && cl_sees(m, o->sector, o->x, o->y, head, p->x, p->y, p->z + CL_EYE);
	bool reach = d < CL_RADIUS + kind->r + 0.25f && fabsf(p->z - o->z) < 0.6f;
	if (o->state == CL_M_IDLE) {
		if (sees) {
			o->state = CL_M_CHASE;
			o->timer = 0.0f;
			o->rest = o->type == CL_F_THROWER ? 0.6f : 0.0f;
			return CL_EV_WOKE;
		}
		return 0;
	}
	if (o->state == CL_M_BITE || o->state == CL_M_THROW) {
		bool throws = o->state == CL_M_THROW;
		o->yaw = atan2f(dy, dx);
		o->timer += dt;
		if (!o->struck && o->timer >= (throws ? THROW_REARS : REARS)) {
			o->struck = true;
			if (throws && d > 0.1f && shot_add(m, CL_SHOT_NUT, o->sector, o->x, o->y, head, o->yaw, (p->z + CL_EYE - 0.25f - head) / d, NUT_SPEED))
				ev |= CL_EV_THREW;
			else if (!throws && reach)
				ev |= hurt_cat(m, p, kind->bite);
		}
		if (o->timer >= BITE_LASTS + (throws ? 0.1f : 0.0f)) {
			o->state = CL_M_CHASE;
			o->timer = 0.0f;
			o->rest = throws ? THROW_RESTS : RESTS;
		}
		return ev;
	}
	if (o->type == CL_F_GHOST) {            /* no teeth: while it touches the cat, a hundredth of the cat's life goes every second */
		if (sees && d < CL_RADIUS + kind->r + 0.15f && fabsf(p->z - o->z) < 0.8f && p->health > 0) {
			o->drain += dt;
			while (o->drain >= 1.0f && p->health > 0) {
				o->drain -= 1.0f;
				p->health = p->health > CL_HEALTH / 100 ? p->health - CL_HEALTH / 100 : 0;
				p->hurt = 0.35f;
				ev |= CL_EV_BITTEN | (p->health ? 0 : CL_EV_DOWN);
			}
		}
		reach = false;                  /* (it drifts on, up to the cat) */
	}
	bool range = o->type == CL_F_THROWER && sees && d > THROW_FROM && d < THROW_TO;
	if ((reach && sees) || range) {
		o->yaw = atan2f(dy, dx);
		o->timer = 0.0f;
		if (o->rest <= 0.0f) {
			o->state = reach ? CL_M_BITE : CL_M_THROW;
			o->struck = false;
		}
		return 0;                                       /* (it stands its ground) */
	}
	o->timer = sees ? 0.0f : o->timer + dt;
	float tx = p->x, ty = p->y;
	/* to a cat on another floor it goes by the stairs, seen or not: not straight at the wall under it */
	bool other_floor = fabsf(p->z - o->z) > CL_STEP && o->sector != p->sector;
	bool round = (!sees || other_floor) && o->sector != p->sector;
	if (o->timer >= FORGETS || (round && !way_to(m, o, p->sector, &tx, &ty) && !sees)) {
		o->state = CL_M_IDLE;
		return 0;
	}
	o->yaw = atan2f(ty - o->y, tx - o->x);
	float ox = o->x, oy = o->y;
	float speed = kind->speed * (m->skill == CL_TIGER ? 1.2f : m->skill == CL_KITTEN ? 0.85f : 1.0f);
	foe_move(m, o, cosf(o->yaw) * speed * dt, sinf(o->yaw) * speed * dt);
	o->walk += hypotf(o->x - ox, o->y - oy);
	return 0;
}

/* ---- the helpers ----------------------------------------------------------------------------------------------------- */

#define PAL_SPEED 3.4f
#define PAL_HUNTS 9.0f          /* how far from Tom an enemy is still theirs */
#define PAL_KEEPS 1.6f          /* how near Tom they stay when there is nothing to do */

static void pal_beside(const struct cl_map *m, struct cl_pal *a, const struct cl_player *p, int which)
{
	float side = which ? 1.0f : -1.0f;
	a->o = (struct cl_foe){ .x = p->x, .y = p->y, .z = p->z, .yaw = p->yaw, .type = CL_F_RAT, .sector = p->sector };
	foe_move(m, &a->o, -sinf(p->yaw) * side * 0.6f - cosf(p->yaw) * 0.4f, cosf(p->yaw) * side * 0.6f - sinf(p->yaw) * 0.4f);
	a->lost = 0.0f;
}

void cl_pals(struct cl_map *m, const struct cl_player *p, int n)
{
	m->pals = n < 0 ? 0 : n > CL_PALS ? CL_PALS : n;
	for (int i = 0; i < m->pals; i++) {
		pal_beside(m, &m->pal[i], p, i);
		m->pal[i].rest = 0.5f + 0.4f * (float)i;
	}
}

/* what it does; true while it is at an enemy */
static bool pal_act(struct cl_map *m, int which, const struct cl_player *p, float dt)
{
	struct cl_pal *a = &m->pal[which];
	struct cl_foe *o = &a->o;
	const struct body body = foe_body(o);
	a->rest = fmaxf(0.0f, a->rest - dt);
	float floor, ceil;
	heights(m, o->sector, o->x, o->y, o->z, &body, &floor, &ceil);
	o->z = o->z <= floor + 1e-3f || floor >= o->z - 0.05f ? floor : fmaxf(floor, o->z - 3.0f * dt);
	/* left behind (a lift, a drop, a shut door): it turns up at his side again */
	float dp = hypotf(p->x - o->x, p->y - o->y);
	bool sees_tom = cl_sees(m, o->sector, o->x, o->y, o->z + 0.5f, p->x, p->y, p->z + CL_EYE);
	a->lost = sees_tom && fabsf(p->z - o->z) < 1.5f ? 0.0f : a->lost + dt;
	if (dp > 14.0f || a->lost > 3.0f) {
		pal_beside(m, a, p, which);
		return false;
	}
	/* the nearest awake enemy it can see; the second of the two would rather take another than the first's */
	struct cl_foe *prey = NULL;
	float best = 1e9f;
	for (int i = 0; i < m->foes; i++) {
		struct cl_foe *f = &m->foe[i];
		float d = hypotf(f->x - o->x, f->y - o->y);
		if (f->state == CL_M_BROKEN || f->state == CL_M_IDLE || hypotf(f->x - p->x, f->y - p->y) > PAL_HUNTS)
			continue;
		if (which && m->pals > 1 && pal_there(&m->pal[0]) && hypotf(f->x - m->pal[0].o.x, f->y - m->pal[0].o.y) < 1.0f)
			d += 4.0f;
		if (d < best && cl_sees(m, o->sector, o->x, o->y, o->z + 0.5f, f->x, f->y, f->z + cl_foe_kinds[f->type].h * 0.5f)) {
			best = d;
			prey = f;
		}
	}
	float tx = p->x, ty = p->y;
	if (prey) {
		tx = prey->x;
		ty = prey->y;
		float d = hypotf(tx - o->x, ty - o->y), mz = prey->z + cl_foe_kinds[prey->type].h * 0.5f, z = o->z + 0.45f;
		o->yaw = atan2f(ty - o->y, tx - o->x);
		if (a->rest <= 0.0f && d < body.r + cl_foe_kinds[prey->type].r + 0.3f) {
			hurt_foe(prey, 1);
			a->rest = 0.8f;
		} else if (a->rest <= 0.0f && d > 0.8f) {
			struct cl_shot *c = shot_add(m, CL_SHOT_CORK, o->sector, o->x, o->y, z, o->yaw, (mz - z) / d, CORK_SPEED);
			if (c)
				c->pal = true;
			a->rest = 1.3f;
		}
		if (d < 2.5f && d < body.r + cl_foe_kinds[prey->type].r + 0.1f)
			return true;
	} else {
		if (dp < PAL_KEEPS && sees_tom)
			return false;
		if ((!sees_tom || fabsf(p->z - o->z) > CL_STEP) && o->sector != p->sector && !way_to(m, o, p->sector, &tx, &ty) && !sees_tom)
			return false;
		o->yaw = atan2f(ty - o->y, tx - o->x);
	}
	float ox = o->x, oy = o->y;
	foe_move(m, o, cosf(o->yaw) * PAL_SPEED * dt, sinf(o->yaw) * PAL_SPEED * dt);
	/* not through one another, nor into Tom */
	for (int k = -1; k < m->pals; k++) {
		if (k == which || (k >= 0 && !pal_there(&m->pal[k])))
			continue;
		float dx = o->x - (k < 0 ? p->x : m->pal[k].o.x), dy = o->y - (k < 0 ? p->y : m->pal[k].o.y), d = hypotf(dx, dy), room = 0.7f;
		if (d < room && d > 1e-4f)
			foe_move(m, o, dx / d * (room - d), dy / d * (room - d));
	}
	o->walk += hypotf(o->x - ox, o->y - oy);
	return prey != NULL;
}

static float toward(float v, float to, float by) { return to > v ? fminf(to, v + by) : fmaxf(to, v - by); }

/* what the picture of it does between one look and the next */
static void pal_ease(struct cl_pal *a, float pace, float dt)
{
	a->gait = fmodf(a->gait + pace * dt, 1.0f);
	a->stride = toward(a->stride, pace > 0.0f ? 1.0f : 0.0f, 6.0f * dt);
	float off = remainderf(a->o.yaw - a->face, 2.0f * (float)M_PI);    /* it turns round, not at once */
	a->face = remainderf(a->face + toward(0.0f, off, 5.0f * dt), 2.0f * (float)M_PI);
	a->turn = toward(a->turn, a->head == 1 ? -1.0f : a->head == 2 ? 1.0f : 0.0f, 4.0f * dt);
}

/* away from Tom as fast as its legs go, along the walls where they are in the way; then it is gone */
static void pal_run_off(struct cl_map *m, struct cl_pal *a, const struct cl_player *p, float dt)
{
	struct cl_foe *o = &a->o;
	if (a->flee == PAL_FLEES)
		o->yaw = atan2f(o->y - p->y, o->x - p->x);
	float ox = o->x, oy = o->y, far = PAL_SPEED * 1.5f * dt;
	foe_move(m, o, cosf(o->yaw) * far, sinf(o->yaw) * far);
	float got = hypotf(o->x - ox, o->y - oy);
	if (got < far * 0.4f)
		o->yaw += 1.3f;
	o->walk += got * 1.5f;
	a->step = (int)(a->clock * 14.0f) % 2 + 1;
	a->head = 0;
	a->blink = false;
	pal_ease(a, 3.5f, dt);
	a->flee -= dt;
	a->gone = a->flee <= 0.0f;
}

static unsigned pal_step(struct cl_map *m, int which, const struct cl_player *p, float dt)
{
	struct cl_pal *a = &m->pal[which];
	struct cl_foe *o = &a->o;
	if (a->gone)
		return 0;
	a->clock += dt;
	if (a->flee > 0.0f) {
		unsigned ev = a->told ? 0 : which ? CL_EV_PAL_1 : CL_EV_PAL_0;
		a->told = true;
		pal_run_off(m, a, p, dt);
		return ev;
	}
	float walked = o->walk;
	bool fights = pal_act(m, which, p, dt), walks = o->walk - walked > 0.2f * dt;
	/* what it does by itself, each at its own time */
	float t = a->clock + 2.7f * (float)which;
	a->blink = fmodf(t, 2.9f) < 0.16f || (fmodf(t, 11.3f) > 0.25f && fmodf(t, 11.3f) < 0.4f);
	float look = fmodf(t, 6.4f);
	a->head = fights ? 0 : look > 1.2f && look < 2.3f ? 1 : look > 3.9f && look < 5.0f ? 2 : 0;
	float pace = 0.0f;                      /* strides a second */
	if (walks) {
		pace = (o->walk - walked) * 1.25f / fmaxf(dt, 1e-4f);
		int s = (int)(o->walk * 5.0f) % 4;
		a->step = s == 1 ? 1 : s == 3 ? 2 : 0;
	} else {
		float tread = fmodf(t, 5.3f);           /* now and then it treads on the spot */
		a->step = tread > 3.6f ? (int)(t * 5.0f) % 2 + 1 : 0;
		pace = tread > 3.6f ? 2.0f : 0.0f;
		if (!fights)                            /* (and waits with its face to him, or looking where he looks) */
			o->yaw = fmodf(t, 9.0f) < 6.0f ? atan2f(p->y - o->y, p->x - o->x) : p->yaw;
	}
	pal_ease(a, pace, dt);
	return 0;
}

/* no two bodies in one place: the enemies make room for each other and for the cat (the cat is not moved) */
static void crowd(struct cl_map *m, const struct cl_player *p)
{
	for (int i = 0; i < m->foes; i++) {
		struct cl_foe *o = &m->foe[i];
		if (o->state == CL_M_BROKEN)
			continue;
		for (int k = -1; k < m->foes; k++) {
			if (k == i || (k >= 0 && m->foe[k].state == CL_M_BROKEN) || fabsf((k < 0 ? p->z : m->foe[k].z) - o->z) > 0.6f)
				continue;
			float dx = o->x - (k < 0 ? p->x : m->foe[k].x), dy = o->y - (k < 0 ? p->y : m->foe[k].y), d = hypotf(dx, dy);
			float room = cl_foe_kinds[o->type].r + (k < 0 ? CL_RADIUS : cl_foe_kinds[m->foe[k].type].r);
			if (d < room && d > 1e-4f) {
				float by = (room - d) * (k < 0 ? 1.0f : 0.5f);
				foe_move(m, o, dx / d * by, dy / d * by);
			}
		}
	}
}

/* ---- what lies about ------------------------------------------------------------------------------------------------- */

static bool add(int *have, int more, int most)
{
	if (*have >= most)
		return false;
	*have = *have + more > most ? most : *have + more;
	return true;
}

/* the cat walks over it: false when it has no use for it now, and it stays */
static unsigned take(struct cl_player *p, const struct cl_item *it)
{
	switch (it->kind) {
	case CL_IT_KEY:
		p->keys |= 1u << it->key;
		return it->key == CL_KEY_BRASS ? CL_EV_BRASS : CL_EV_RED;
	case CL_IT_FISH:
		return add(&p->health, 10, CL_HEALTH) ? CL_EV_FISH : 0;
	case CL_IT_MILK:
		return add(&p->health, 25, CL_HEALTH) ? CL_EV_MILK : 0;
	case CL_IT_CORKS:
		return add(&p->corks, 12, CL_CORKS_MAX) ? CL_EV_CORKS : 0;
	case CL_IT_BOTTLES:
		return add(&p->bottles, 3, CL_BOTTLES_MAX) ? CL_EV_BOTTLES : 0;
	case CL_IT_MINI: {
		bool had = p->owned & 1u << CL_W_MINI;
		if (had && p->corks >= CL_CORKS_MAX)
			return 0;
		add(&p->corks, 120, CL_CORKS_MAX);
		p->owned |= 1u << CL_W_MINI;
		if (!had)
			cl_select(p, CL_W_MINI);
		return had ? CL_EV_CORKS : CL_EV_MINI;
	}
	case CL_IT_AUTO: {
		bool had = p->owned & 1u << CL_W_AUTO;
		if (had && p->corks >= CL_CORKS_MAX)
			return 0;
		add(&p->corks, 40, CL_CORKS_MAX);
		p->owned |= 1u << CL_W_AUTO;
		if (!had)
			cl_select(p, CL_W_AUTO);
		return had ? CL_EV_CORKS : CL_EV_AUTO;
	}
	case CL_IT_LASER:
	case CL_IT_FIZZ: {
		int w = it->kind == CL_IT_LASER ? CL_W_LASER : CL_W_FIZZ;
		bool had = p->owned & 1u << w;
		if (w == CL_W_LASER) {
			if (had && p->charge >= CL_CHARGE_MAX)
				return 0;
			p->charge = CL_CHARGE_MAX;
		} else
			add(&p->bottles, 3, CL_BOTTLES_MAX);
		p->owned |= 1u << w;
		if (!had)
			cl_select(p, w);
		return w == CL_W_LASER ? CL_EV_LASER : CL_EV_FIZZ;
	}
	default:
		return 0;
	}
}

unsigned cl_world_step(struct cl_map *m, struct cl_player *p, float dt)
{
	unsigned ev = 0;
	if (dt > 0.1f)
		dt = 0.1f;
	for (int i = 0; i < m->n; i++) {
		if (m->s[i].kind == CL_DOOR)
			door_step(m, &m->s[i], p, dt);
		else if (m->s[i].kind == CL_LIFT)
			lift_step(&m->s[i], p->sector == i, dt);
	}
	for (int i = 0; i < m->items; i++) {
		struct cl_item *it = &m->item[i];
		if (it->taken || p->health <= 0 || hypotf(it->x - p->x, it->y - p->y) > CL_RADIUS + 0.2f)
			continue;
		int at = cl_sector_z(m, it->x, it->y, it->z);
		if (at < 0 || fabsf(p->z - m->s[at].floor) > 0.5f)
			continue;
		unsigned got = take(p, it);
		it->taken = got != 0;
		ev |= got;
	}
	p->reload = fmaxf(0.0f, p->reload - dt);
	p->charge = fminf(CL_CHARGE_MAX, p->charge + CL_CHARGE_RATE * dt);
	p->hurt = fmaxf(0.0f, p->hurt - dt);
	/* paws in the water: a tenth of its life each second, however the second is made up */
	if (p->health > 0 && m->s[p->sector].floor_tex == CL_TEX_WATER && p->z < m->s[p->sector].floor + 0.1f) {
		p->wet += dt;
		while (p->wet >= 1.0f && p->health > 0) {
			p->wet -= 1.0f;
			p->health = p->health > CL_WATER_HARM ? p->health - CL_WATER_HARM : 0;
			p->hurt = 0.35f;
			ev |= CL_EV_BITTEN | (p->health ? 0 : CL_EV_DOWN);
		}
	}
	for (int i = 0; i < CL_BURSTS; i++)
		if (m->burst[i].live && (m->burst[i].age += dt) > 0.35f)
			m->burst[i].live = false;
	for (int i = 0; i < CL_SHOTS; i++)
		if (m->shot[i].live)
			ev |= shot_step(m, p, &m->shot[i], dt);
	for (int i = 0; i < m->foes; i++)
		ev |= foe_step(m, &m->foe[i], p, dt);
	crowd(m, p);
	for (int i = 0; i < m->pals; i++)
		ev |= pal_step(m, i, p, dt);
	int part = m->part;
	while (part + 1 < m->parts && p->sector >= m->part_first[part + 1])
		part++;
	if (part > m->part) {                           /* (what is behind stays open: nobody is shut out of going back and forth) */
		m->part = part;
		p->keys = 0;
		for (int i = 0; i < m->part_first[part]; i++)
			if (m->s[i].kind == CL_DOOR)
				m->s[i].key = CL_KEY_NONE;
	}
	/* (the world has no way out: it is won when the last building is clean) */
	if (!p->won && p->health > 0 && (m->level == CL_WORLD ? cl_sites_clean(m) == (1u << CL_SITES) - 1 : m->s[p->sector].kind == CL_EXIT && !cl_left(m, 0))) {
		p->won = true;
		ev |= CL_EV_WON;
	}
	return ev;
}

static const struct {
	const char *name;
	float x, y;
} k_sites[CL_SITES] = {
	{ "The cellar house", 74.0f, 75.5f }, { "The yard house", 110.0f, 71.5f }, { "The tall house", 85.0f, 14.0f },
	{ "The barn", 11.0f, 24.5f }, { "The village house", 24.0f, 16.0f }, { "The mill", 48.0f, 16.0f },
};

const char *cl_site_name(int site) { return k_sites[site >= 0 && site < CL_SITES ? site : 0].name; }

void cl_site_at(int site, float *x, float *y)
{
	*x = k_sites[site >= 0 && site < CL_SITES ? site : 0].x;
	*y = k_sites[site >= 0 && site < CL_SITES ? site : 0].y;
}

unsigned cl_sites_clean(const struct cl_map *m)
{
	unsigned mask = 0;
	for (int i = 0; i < CL_SITES; i++)
		if (!cl_left(m, i + 1))
			mask |= 1u << i;
	return mask;
}

void cl_clear_sites(struct cl_map *m, unsigned mask)
{
	int n = 0;
	for (int i = 0; i < m->foes; i++)
		if (m->foe[i].group < 1 || m->foe[i].group > CL_SITES || !(mask & 1u << (m->foe[i].group - 1)))
			m->foe[n++] = m->foe[i];
	m->foes = n;
}

int cl_left(const struct cl_map *m, int group)
{
	int left = 0;
	for (int i = 0; i < m->foes; i++)
		left += m->foe[i].group && (!group || m->foe[i].group == group) && m->foe[i].state != CL_M_BROKEN;
	return left;
}

static struct cl_sector *lift_under(const struct cl_map *m, const struct cl_player *p)
{
	const struct cl_sector *s = &m->s[p->sector];
	return s->kind == CL_LIFT && s->stop > 0.0f && fabsf(p->z - s->floor) < CL_STEP ? (struct cl_sector *)s : NULL;
}

bool cl_lift_floors(const struct cl_map *m, const struct cl_player *p, int *lowest, int *highest, int *now)
{
	const struct cl_sector *s = lift_under(m, p);
	if (!s)
		return false;
	*lowest = (int)lroundf(s->low / s->stop) + 1;
	*highest = (int)lroundf(s->high / s->stop) + 1;
	*now = (int)lroundf(s->floor / s->stop) + 1;
	return true;
}

bool cl_lift_to(struct cl_map *m, const struct cl_player *p, int floor)
{
	struct cl_sector *s = lift_under(m, p);
	float z = s ? (float)(floor - 1) * s->stop : 0.0f;
	bool moving = s && (s->move == CL_RISING || s->move == CL_FALLING), shutting = moving && s->timer < 0.0f;      /* (still: another floor may be pressed) */
	if (!s || (moving && !shutting) || z < s->low - 0.05f || z > s->high + 0.05f || (!shutting && fabsf(z - s->floor) < 0.05f))
		return false;
	s->target = z;
	s->dir = z > s->floor ? 1 : -1;
	s->move = z > s->floor ? CL_RISING : CL_FALLING;
	s->timer = -LIFT_DOORS;
	return true;
}

int cl_use(struct cl_map *m, const struct cl_player *p)
{
	struct cl_sector *best = NULL;
	float near = REACH;
	for (int i = 0; i < m->n; i++) {
		struct cl_sector *s = &m->s[i];
		if (s->kind != CL_DOOR && s->kind != CL_LIFT)
			continue;
		float px, py, d = away(s, p->x, p->y, &px, &py);
		/* (on this storey) */
		if (p->z >= (s->kind == CL_DOOR ? s->high : s->stop > 0.0f ? s->high + s->cab : s->ceil) || p->z + CL_HEIGHT <= (s->kind == CL_LIFT ? s->low : s->floor))
			continue;
		/* in reach, and in front of the nose (or under the paws) */
		if (d >= near || (d > 0.0f && (px - p->x) * cosf(p->yaw) + (py - p->y) * sinf(p->yaw) < d * 0.5f))
			continue;
		near = d;
		best = s;
	}
	if (!best)
		return CL_USE_NOTHING;
	if (best->kind == CL_LIFT && best->stop > 0.0f) {
		if (best->move == CL_RISING || best->move == CL_FALLING)
			return CL_USE_LIFT;
		if (&m->s[p->sector] == best) {         /* on it: the next floor; looking up or down says which way */
			if (fabsf(p->pitch) > 0.2f)
				best->dir = p->pitch > 0.0f ? 1 : -1;
			lift_next(best);
		} else {                                /* called: to the caller's floor */
			float at = fminf(best->high, fmaxf(best->low, best->low + roundf((p->z - best->low) / best->stop) * best->stop));
			if (fabsf(at - best->floor) > 0.01f) {
				best->target = at;
				best->move = at > best->floor ? CL_RISING : CL_FALLING;
			}
		}
		return CL_USE_LIFT;
	}
	if (best->kind == CL_LIFT) {
		if (best->move == CL_AT_LOW || best->move == CL_AT_HIGH) {
			best->move = best->move == CL_AT_LOW ? CL_RISING : CL_FALLING;
			best->ridden = true;
		}
		return CL_USE_LIFT;
	}
	if (best->key == CL_KEY_LIFT) {                 /* the button by the door */
		struct cl_sector *cab = best->lift >= 0 ? &m->s[best->lift] : NULL;
		if (cab && cab->move != CL_RISING && cab->move != CL_FALLING && fabsf(cab->floor - best->floor) > 0.05f) {
			cab->target = best->floor;
			cab->move = cab->target > cab->floor ? CL_RISING : CL_FALLING;
			cab->timer = -LIFT_DOORS;
		}
		return CL_USE_LIFT;
	}
	if (best->key >= CL_KEY_CLEAR) {
		if (cl_left(m, best->key - CL_KEY_CLEAR))
			return CL_USE_NEEDS_CLEAR;
	} else if (best->key != CL_KEY_NONE && !(p->keys & 1u << best->key))
		return best->key == CL_KEY_BRASS ? CL_USE_NEEDS_BRASS : CL_USE_NEEDS_RED;
	if (best->move == CL_AT_LOW || best->move == CL_FALLING) {
		best->move = CL_RISING;
		best->timer = 0.0f;
	} else
		best->timer = 0.0f;
	return CL_USE_DOOR;
}

/* ---- the cat --------------------------------------------------------------------------------------------------------- */

void cl_player_start(const struct cl_map *m, struct cl_player *p)
{
	*p = (struct cl_player){ .x = m->start_x, .y = m->start_y, .yaw = m->start_yaw, .on_ground = true, .health = CL_HEALTH,
	                         .weapon = CL_W_POPGUN, .owned = 1u << CL_W_CLAWS | 1u << CL_W_POPGUN, .corks = CL_CORKS_START, .charge = CL_CHARGE_MAX };
	p->sector = cl_sector_z(m, p->x, p->y, m->start_z);
	if (p->sector < 0)
		p->sector = 0;
	p->z = m->s[p->sector].floor;
}

void cl_player_enter(const struct cl_map *m, struct cl_player *p, const struct cl_player *from)
{
	struct cl_player had = from ? *from : (struct cl_player){ 0 };
	cl_player_start(m, p);
	if (!from)
		return;
	p->health = had.health < CL_HEALTH / 2 ? CL_HEALTH / 2 : had.health > CL_HEALTH ? CL_HEALTH : had.health;
	p->owned |= had.owned & ((1u << CL_W_N) - 1);
	p->corks = had.corks < CL_CORKS_START ? CL_CORKS_START : had.corks > CL_CORKS_MAX ? CL_CORKS_MAX : had.corks;
	p->bottles = had.bottles < 0 ? 0 : had.bottles > CL_BOTTLES_MAX ? CL_BOTTLES_MAX : had.bottles;
	cl_select(p, had.weapon);
	p->reload = 0.0f;
}

void cl_player_look(struct cl_player *p, float dyaw, float dpitch)
{
	p->yaw = remainderf(p->yaw + dyaw, 2.0f * (float)M_PI);
	p->pitch = fminf(CL_PITCH_MAX, fmaxf(-CL_PITCH_MAX, p->pitch + dpitch));
}

void cl_player_step(const struct cl_map *m, struct cl_player *p, const struct cl_input *in, float dt)
{
	if (dt <= 0.0f)
		return;
	if (dt > 0.1f)
		dt = 0.1f;
	float fwd = in->fwd, side = in->strafe, len = hypotf(fwd, side);
	if (len > 1.0f) {
		fwd /= len;
		side /= len;
	}
	float speed = in->run ? RUN : WALK, c = cosf(p->yaw), s = sinf(p->yaw);
	float dx = (c * fwd - s * side) * speed * dt, dy = (s * fwd + c * side) * speed * dt;
	int steps = 1 + (int)(hypotf(dx, dy) / (CL_RADIUS * 0.4f));
	float ox = p->x, oy = p->y;
	for (int i = 0; i < steps; i++) {
		float x = p->x + dx / (float)steps, y = p->y + dy / (float)steps;
		trunks(m, &x, &y, p->z, CL_RADIUS);
		leaves_push(m, &x, &y, p->z, CL_RADIUS, CL_HEIGHT);
		push_out(m, p->sector, &x, &y, p->z, &k_cat);
		int at = cl_sector_z(m, x, y, p->z);
		if (at < 0)
			break;                                  /* (a corner squeezed it into the rock: it stays) */
		p->x = x;
		p->y = y;
		p->sector = at;
	}
	/* out of the way of a door that is opening toward the cat */
	for (int i = 0; i < m->hinges; i++) {
		const struct cl_sector *s = &m->s[m->hinge[i]];
		float nx, ny, out;
		if (s->move != CL_RISING || s->timer >= DOOR_WAITS || !in_sweep(s, p->x, p->y, p->z, CL_RADIUS, &nx, &ny, &out))
			continue;
		float far = fminf(out + 0.03f, STEP_BACK * dt), x = p->x + nx * far, y = p->y + ny * far;
		push_out(m, p->sector, &x, &y, p->z, &k_cat);
		int at = cl_sector_z(m, x, y, p->z);
		if (at >= 0)
			p->x = x, p->y = y, p->sector = at;
	}
	float floor, ceil;
	heights(m, p->sector, p->x, p->y, p->z, &k_cat, &floor, &ceil);
	if (in->jump && p->on_ground) {
		p->vz = JUMP;
		p->on_ground = false;
	}
	if (p->on_ground && floor >= p->z - CL_STEP) {
		p->z = floor;                                   /* (up a step, or down one: the paws stay on the ground) */
		p->vz = 0.0f;
	} else {
		p->vz -= GRAVITY * dt;
		p->z += p->vz * dt;
		p->on_ground = false;
		if (p->z <= floor) {
			p->z = floor;
			p->vz = 0.0f;
			p->on_ground = true;
		}
	}
	if (p->z + CL_HEIGHT > ceil && ceil - CL_HEIGHT >= floor) {
		p->z = ceil - CL_HEIGHT;                        /* (the head against the ceiling) */
		p->vz = fminf(p->vz, 0.0f);
	}
	float gone = hypotf(p->x - ox, p->y - oy);
	float want = p->on_ground && gone / dt > 0.3f ? 1.0f : 0.0f;
	p->bob_k += (want - p->bob_k) * fminf(1.0f, 8.0f * dt);
	if (p->on_ground)
		p->bob = fmodf(p->bob + gone * 5.0f, 2.0f * (float)M_PI);
}

float cl_player_eye(const struct cl_player *p)
{
	return p->z + CL_EYE + sinf(p->bob * 2.0f) * 0.02f * p->bob_k;
}
