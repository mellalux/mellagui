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

/* a sector as a rectangle: the corners where others touch it are put in by map_build */
#define ROOM(x0, y0, x1, y1) { { x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }

#define COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

struct spec {
	float floor, ceil, light;
	int wall, floor_tex, ceil_tex;
	float pt[CL_EDGES][2];          /* ends at the first {0, 0} (no corner of the level is there) */
	int kind, key;                  /* CL_DOOR: `ceil` is its height open; CL_LIFT: `floor` is its height down, `top` up */
	float top;
	bool turned;                    /* (a turned house's roof: its slope along x and a point of its eave line) */
	float slope_x, eave_x, eave_y;
};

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
		if (sp[i].turned) {             /* (a turned roof, a ramp) */
			s->slope = sp[i].top;
			s->slope_x = sp[i].slope_x;
			s->eave_x = sp[i].eave_x;
			s->eave_y = sp[i].eave_y;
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
		float area = 0.0f;              /* (from its first corner: far out on the map the products would eat a small piece's area) */
		for (int k = 1; k + 1 < s->n; k++)
			area += (s->x[k] - s->x[0]) * (s->y[k + 1] - s->y[0]) - (s->x[k + 1] - s->x[0]) * (s->y[k] - s->y[0]);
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
		o->group = f->group;
		o->sector = cl_sector_z(m, o->x, o->y, f->z);
		o->sector = o->sector < 0 ? 0 : o->sector;
		o->z = m->s[o->sector].floor;
	}
}

static void map_begin(struct cl_map *m, const struct spec *sp, int n, int skill, float x, float y, float yaw)
{
	memset(m, 0, sizeof *m);
	map_build(m, sp, n);
	lifts_ready(m);
	doors_ready(m);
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
struct piece {
	float x0, y0, x1, y1, h;
	int side, top;
	float under;                    /* > 0: open below this height (a table top, a seat) */
	int prop;                       /* CL_DECO_* + 1 standing on it */
};

#define PIECES 64               /* the blocks of one room's furniture */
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
	case CL_P_BED: {                           /* a headboard, a white pillow, a red blanket, a footboard */
		float len = fminf(w, 2.1f);
		PUT(x0, x0 + 0.1f, 0, 1.3f, 1.05f, CL_TEX_CABINET, CL_TEX_PLANK);
		PUT(x0 + 0.1f, x0 + 0.5f, 0, 1.3f, 0.58f, CL_TEX_LINEN, CL_TEX_LINEN);
		PUT(x0 + 0.5f, x0 + len - 0.1f, 0, 1.3f, 0.48f, CL_TEX_BLANKET, CL_TEX_BLANKET);
		PUT(x0 + len - 0.1f, x0 + len, 0, 1.3f, 0.7f, CL_TEX_CABINET, CL_TEX_PLANK);
		break;
	}
	case CL_P_TABLE:
	case CL_P_TABLE_JUG: {                         /* two legs and a top with a candle on it; a chair where there is room */
		float len = fminf(w, 2.0f), top = len > 1.4f ? len - 0.6f : len;
		PUT(x0, x0 + 0.1f, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK);
		PIECE(x0 + 0.1f, x0 + top - 0.1f, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK, 0.55f, (kind == CL_P_TABLE_JUG ? CL_DECO_JUG : CL_DECO_CANDLE) + 1);
		PUT(x0 + top - 0.1f, x0 + top, 0.05f, 0.9f, 0.65f, CL_TEX_PLANK, CL_TEX_PLANK);
		if (len > 1.4f) {
			float c = x0 + top + 0.15f;
			PUT(c, c + 0.05f, 0.25f, 0.65f, 0.42f, CL_TEX_CABINET, CL_TEX_PLANK);
			PIECE(c + 0.05f, c + 0.35f, 0.25f, 0.65f, 0.42f, CL_TEX_CABINET, CL_TEX_PLANK, 0.34f, 0);
			PUT(c + 0.35f, c + 0.45f, 0.25f, 0.65f, 0.95f, CL_TEX_CABINET, CL_TEX_PLANK);
		}
		break;
	}
	case CL_P_SOFA: {                          /* the back against the wall, two arms, the seat between them, a rug before it */
		float len = fminf(w, 2.0f);
		PUT(x0, x0 + len, 0, 0.25f, 0.95f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0, x0 + 0.2f, 0.25f, 0.9f, 0.65f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + 0.2f, x0 + len - 0.2f, 0.25f, 0.9f, 0.45f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + len - 0.2f, x0 + len, 0.25f, 0.9f, 0.65f, CL_TEX_COVER, CL_TEX_COVER);
		PUT(x0 + 0.1f, x0 + len - 0.1f, 1.15f, 2.0f, 0.0f, CL_TEX_PLANK, CL_TEX_RUG);
		break;
	}
	case CL_P_CABINET:
		PIECE(x0, x0 + fminf(w, 1.2f), 0, 0.5f, 1.6f, CL_TEX_CABINET, CL_TEX_PLANK, 0.0f, CL_DECO_POT + 1);
		break;
	case CL_P_BOOKS:
		PUT(x0, x0 + fminf(w, 1.8f), 0, 0.4f, 2.2f, CL_TEX_BOOKS, CL_TEX_PLANK);
		break;
	case CL_P_STOVE:                           /* the oven with a jug on it, its brick chimney behind */
		PUT(x0 + 0.3f, x0 + 0.6f, 0, 0.2f, 2.5f, CL_TEX_BRICK, CL_TEX_BRICK);
		PIECE(x0, x0 + fminf(w, 0.9f), 0.2f, 0.75f, 0.85f, CL_TEX_OVEN, CL_TEX_METAL, 0.0f, CL_DECO_JUG + 1);
		break;
	case CL_P_CRATES:
		PUT(x0, x0 + 0.6f, 0, 0.8f, 1.2f, CL_TEX_LOGS, CL_TEX_PLANK);
		PUT(x0 + 0.6f, x0 + fminf(w, 1.4f), 0, 0.8f, 0.6f, CL_TEX_LOGS, CL_TEX_PLANK);
		break;
	case CL_P_CHAIR:                           /* the back to the wall, the seat on its legs */
		PUT(x0, x0 + 0.45f, 0, 0.08f, 0.95f, CL_TEX_CABINET, CL_TEX_PLANK);
		PUT(x0, x0 + 0.06f, 0.08f, 0.45f, 0.45f, CL_TEX_CABINET, CL_TEX_PLANK);
		PIECE(x0 + 0.06f, x0 + 0.39f, 0.08f, 0.45f, 0.45f, CL_TEX_CABINET, CL_TEX_PLANK, 0.34f, 0);
		PUT(x0 + 0.39f, x0 + 0.45f, 0.08f, 0.45f, 0.45f, CL_TEX_CABINET, CL_TEX_PLANK);
		break;
	case CL_P_LAMP:                            /* a standing lamp on a low foot */
		PIECE(x0, x0 + 0.4f, 0, 0.4f, 0.05f, CL_TEX_METAL, CL_TEX_METAL, 0.0f, CL_DECO_LAMP + 1);
		break;
	case CL_P_BARREL:                          /* three slabs, the corners left out: round enough */
		PUT(x0, x0 + 0.15f, 0.15f, 0.55f, 1.0f, CL_TEX_BARREL, CL_TEX_PLANK);
		PUT(x0 + 0.15f, x0 + 0.55f, 0, 0.7f, 1.0f, CL_TEX_BARREL, CL_TEX_PLANK);
		PUT(x0 + 0.55f, x0 + 0.7f, 0.15f, 0.55f, 1.0f, CL_TEX_BARREL, CL_TEX_PLANK);
		break;
	case CL_P_FIRE:                            /* two brick jambs, a mantel across, the fire under it */
		PUT(x0, x0 + 0.25f, 0, 0.5f, 1.2f, CL_TEX_BRICK, CL_TEX_STONE);
		PIECE(x0 + 0.25f, x0 + 1.15f, 0, 0.5f, 1.2f, CL_TEX_BRICK, CL_TEX_STONE, 0.8f, CL_DECO_FIRE + 1);
		PUT(x0 + 1.15f, x0 + 1.4f, 0, 0.5f, 1.2f, CL_TEX_BRICK, CL_TEX_STONE);
		break;
	case CL_P_BATH: {                          /* a white rim round the water */
		float len = fminf(w, 1.8f);
		PUT(x0, x0 + 0.1f, 0, 0.8f, 0.6f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + 0.1f, x0 + len - 0.1f, 0, 0.1f, 0.6f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + 0.1f, x0 + len - 0.1f, 0.1f, 0.7f, 0.45f, CL_TEX_WHITE, CL_TEX_WATER);
		PUT(x0 + 0.1f, x0 + len - 0.1f, 0.7f, 0.8f, 0.6f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + len - 0.1f, x0 + len, 0, 0.8f, 0.6f, CL_TEX_WHITE, CL_TEX_WHITE);
		break;
	}
	case CL_P_TOILET:                          /* the tank on the wall, the bowl before it */
		PUT(x0, x0 + 0.45f, 0, 0.2f, 0.85f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + 0.05f, x0 + 0.15f, 0.2f, 0.65f, 0.42f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + 0.15f, x0 + 0.3f, 0.2f, 0.55f, 0.32f, CL_TEX_WHITE, CL_TEX_WATER);
		PUT(x0 + 0.15f, x0 + 0.3f, 0.55f, 0.65f, 0.42f, CL_TEX_WHITE, CL_TEX_WHITE);
		PUT(x0 + 0.3f, x0 + 0.4f, 0.2f, 0.65f, 0.42f, CL_TEX_WHITE, CL_TEX_WHITE);
		break;
	case CL_P_KITCHEN:                         /* a cooker with its rings, a cupboard beside it */
		PUT(x0, x0 + 0.6f, 0, 0.6f, 0.9f, CL_TEX_COOKER, CL_TEX_HOB);
		PIECE(x0 + 0.6f, x0 + fminf(w, 1.2f), 0, 0.6f, 0.9f, CL_TEX_CABINET, CL_TEX_PLANK, 0.0f, CL_DECO_JUG + 1);
		break;
	}
#undef PUT
#undef PIECE
	return n;
}

static int by_value(const void *a, const void *b) { return (*(const float *)a > *(const float *)b) - (*(const float *)a < *(const float *)b); }

/* The room sp[at] with the pieces that stand in it: cut along every piece's sides into rectangles, those of the floor in a row joined.
 * `props`: what stands on the pieces. */
static void furnished(struct spec *sp, int *n, int at, const struct piece *p, int pieces, struct cl_deco *props, int *n_props)
{
	const struct spec r = sp[at];
	float x0 = r.pt[0][0], y0 = r.pt[0][1], x1 = r.pt[2][0], y1 = r.pt[2][1], z = r.floor;
	float xs[2 * PIECES + 2] = { x0, x1 }, ys[2 * PIECES + 2] = { y0, y1 };
	int nx = 2, ny = 2, had = *n;
	for (int i = 0; i < pieces; i++) {
		xs[nx++] = SNAP(fminf(fmaxf(p[i].x0, x0), x1));
		xs[nx++] = SNAP(fminf(fmaxf(p[i].x1, x0), x1));
		ys[ny++] = SNAP(fminf(fmaxf(p[i].y0, y0), y1));
		ys[ny++] = SNAP(fminf(fmaxf(p[i].y1, y0), y1));
		float px = (p[i].x0 + p[i].x1) * 0.5f, py = (p[i].y0 + p[i].y1) * 0.5f;
		if (p[i].prop && px >= x0 - 0.001f && px < x1 - 0.001f && py >= y0 - 0.001f && py < y1 - 0.001f && *n_props < CL_DECOS)
			props[(*n_props)++] = (struct cl_deco){ .x = px, .y = py, .z = p[i].prop - 1 == CL_DECO_FIRE ? z : z + p[i].h, .kind = p[i].prop - 1 };      /* (a fire is on the floor) */
	}
	qsort(xs, (size_t)nx, sizeof xs[0], by_value);
	qsort(ys, (size_t)ny, sizeof ys[0], by_value);
#define PART(a, b, c, e, lo, hi, l, w, f, t)                                                                                              \
	box(sp, n, a, b, c, e, lo, hi, l, w, f, t)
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
				PART(from, ys[j], xs[i], ys[j + 1], z, r.ceil, r.light, r.wall, r.floor_tex, r.ceil_tex);
			PART(xs[i], ys[j], xs[i + 1], ys[j + 1], z + on->h, r.ceil, r.light, r.wall | (on->side + 1) << 8, on->top, r.ceil_tex);
			if (on->under > 0.0f)
				PART(xs[i], ys[j], xs[i + 1], ys[j + 1], z, z + on->under, 0.55f, r.wall | (on->side + 1) << 8, r.floor_tex, r.floor_tex);
			from = xs[i + 1];
		}
		if (x1 - from > 0.01f)
			PART(from, ys[j], x1, ys[j + 1], z, r.ceil, r.light, r.wall, r.floor_tex, r.ceil_tex);
	}
#undef PART
	/* its parts take its place in the list: whoever asks what is at a spot gets a room before the roof over it */
	int parts = *n - had;
	struct spec *tmp = parts > 0 ? malloc((size_t)parts * sizeof *tmp) : NULL;
	if (tmp) {
		memcpy(tmp, sp + had, (size_t)parts * sizeof *tmp);
		memmove(sp + at + parts, sp + at + 1, (size_t)(had - at - 1) * sizeof *sp);
		memcpy(sp + at, tmp, (size_t)parts * sizeof *tmp);
		free(tmp);
		*n = had + parts - 1;
	} else
		*n = had;               /* (no memory: the room stays whole) */
}

/* the furniture of the design, into the rooms it stands in */
static void furniture(struct spec *sp, int *n, const struct cl_design *d, struct cl_deco *props, int *n_props)
{
	if (!d->pieces)
		return;
	for (int i = 0, rooms = *n; i < rooms; i++) {
		const struct spec r = sp[i];
		float x0 = r.pt[0][0], y0 = r.pt[0][1], x1 = r.pt[2][0], y1 = r.pt[2][1];
		bool rect = r.pt[3][0] == x0 && r.pt[1][0] == x1 && r.pt[1][1] == y0 && r.pt[3][1] == y1 && r.pt[4][0] == 0.0f && r.pt[4][1] == 0.0f;
		if (!rect || r.kind != CL_PLAIN || r.ceil_tex == CL_TEX_SKY || r.floor_tex == CL_TEX_SILL || r.wall >> 8)
			continue;
		struct piece p[PIECES];
		int count = 0;
		for (int k = 0; k < d->pieces; k++) {
			const struct cl_piece_at *o = &d->piece[k];
			if (fabsf(o->z - r.floor) > 0.01f)
				continue;
			bool turned = o->dir >= CL_DIR_EAST;            /* (against a west or an east wall: x and y change places) */
			struct piece one[PIECES];
			int made = furnish(one, 0, o->kind, o->a, o->b, o->wall, o->dir == CL_DIR_SOUTH || o->dir == CL_DIR_EAST ? 1.0f : -1.0f);
			for (int q = 0; q < made && count < PIECES; q++) {
				struct piece c = one[q];
				if (turned)
					c.x0 = one[q].y0, c.x1 = one[q].y1, c.y0 = one[q].x0, c.y1 = one[q].x1;
				if (c.x1 > x0 + 0.02f && c.x0 < x1 - 0.02f && c.y1 > y0 + 0.02f && c.y0 < y1 - 0.02f)
					p[count++] = c;
			}
		}
		if (count && *n + (2 * count + 1) * (2 * count + 1) < CL_SECTORS) {
			int before = *n;
			furnished(sp, n, i, p, count, props, n_props);
			i += *n - before;               /* (past its parts) */
			rooms += *n - before;
		}
	}
}

/* ---- pitched roofs: the rooms over a house have a sloping floor, two planes that meet at a ridge running east and west. The house's own wall goes from
 * the ground up to them, so the gable ends come out as triangles. */
#define ROOF_RISE 1.8f
static float g_rise = ROOF_RISE;       /* (set for a deeper or a shallower house) */

/* the part of the room `r` (a rectangle, or any convex shape: a round corner's) on each side of the ridge, sloping */
static void roof(struct spec *sp, int *n, const float *house, const struct spec *r, float eave)
{
	float mid = (house[1] + house[3]) * 0.5f, slope = g_rise / (mid - house[1]);
	for (int south = 0; south < 2; south++) {
		struct spec half = { .floor = eave, .ceil = CL_SKY_H, .light = south ? 1.05f : 0.85f, .wall = r->wall, .floor_tex = CL_TEX_ROOF, .ceil_tex = CL_TEX_SKY,
		                     .top = south ? -slope : slope, .key = (int)lroundf((south ? house[3] : house[1]) * 100.0f) };
		int m = 0, corners = 0;
		float in = south ? 1.0f : -1.0f, deep = 0.0f;
		while (corners < CL_EDGES && (r->pt[corners][0] != 0.0f || r->pt[corners][1] != 0.0f))
			corners++;
		for (int i = 0; i < corners; i++) {
			const float *p = r->pt[i], *q = r->pt[(i + 1) % corners];
			float u = in * (p[1] - mid), v = in * (q[1] - mid);
			deep = fmaxf(deep, u);
			if (u >= 0.0f && m < CL_EDGES)
				half.pt[m][0] = p[0], half.pt[m++][1] = p[1];
			if (u * v < 0.0f && m < CL_EDGES) {
				/* (worked out from the same end by both rooms that share the edge: to the last bit) */
				const float *a = p[1] < q[1] ? p : q, *b = p[1] < q[1] ? q : p;
				half.pt[m][0] = a[0] + (b[0] - a[0]) * (mid - a[1]) / (b[1] - a[1]), half.pt[m++][1] = mid;
			}
		}
		if (deep >= 0.06f && m >= 3 && *n < CL_SECTORS)
			sp[(*n)++] = half;
	}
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

/* the sectors that the design's rooms, furniture and roofs make: into sp (room for CL_SECTORS), how many */
static int specs(const struct cl_design *d, struct spec *sp, struct cl_deco *props, int *n_props)
{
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
#define ROAD(tex) { CL_TEX_OPEN | (CL_TEX_DIRT + 1) << 8, tex, CL_TEX_SKY }
		[CL_ST_COBBLE_ROAD] = ROAD(CL_TEX_COBBLE), [CL_ST_GRAVEL_ROAD] = ROAD(CL_TEX_GRAVEL), [CL_ST_SAND_ROAD] = ROAD(CL_TEX_SAND),
		[CL_ST_STONE_ROAD] = ROAD(CL_TEX_STONE), [CL_ST_BRICK_ROAD] = ROAD(CL_TEX_BRICK), [CL_ST_PLANK_ROAD] = ROAD(CL_TEX_PLANK),
#undef ROAD
	};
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
		if (r->raw)
			sp[i] = (struct spec){ .floor = r->floor, .ceil = r->floor + r->height, .light = r->light, .wall = r->wall, .floor_tex = r->floor_tex,
			                       .ceil_tex = r->ceil_tex, .kind = r->kind == CL_WINDOW ? CL_PLAIN : r->kind, .key = r->key, .top = r->top };
		if (r->raw && (r->slope_x != 0.0f || r->slope_y != 0.0f)) {      /* (a bridge's ramp) */
			sp[i].turned = true;
			sp[i].top = r->slope_y;
			sp[i].slope_x = r->slope_x;
			sp[i].eave_x = r->mid_x;
			sp[i].eave_y = r->mid_y;
		}
		for (int k = 0; k < corners; k++) {
			sp[i].pt[k][0] = r->x[k];
			sp[i].pt[k][1] = r->y[k];
		}
	}
	for (int i = 0, rooms = n; i < rooms; i++)
		if (!d->room[i].raw && cabin_lift(&d->room[i]))
			cabin_make(sp, &n, i, d, &d->room[i], style[d->room[i].style >= 0 && d->room[i].style < CL_ST_N ? d->room[i].style : 0]);
	furniture(sp, &n, d, props, n_props);
	/* the houses' roofs: what of the walls' tops and the top rooms lies at the eaves becomes two slopes */
	for (int k = 0; k < d->roofs; k++) {
		const struct cl_roof_at *r = &d->roof[k];
		const float house[4] = { r->x0, r->y0, r->x1, r->y1 };
		/* (the deeper the house, the higher its ridge: a low one does not show from the ground) */
		float deep = r->y1 - r->y0;
		g_rise = deep < 3.0f ? deep * 0.6f : fminf(4.5f, fmaxf(ROOF_RISE, deep * 0.4f));         /* (a shed's is not a spire) */
		for (int i = 0, rooms = n; i < rooms && i < d->rooms; i++) {
			struct spec s = sp[i];
			float x0, y0, x1, y1;
			if (s.floor_tex == CL_TEX_ROOF || s.ceil_tex != CL_TEX_SKY || fabsf(s.floor - r->eave) > 0.01f || n + 2 > CL_SECTORS)
				continue;
			x0 = y0 = 1e9f, x1 = y1 = -1e9f;
			for (int c = 0; c < CL_EDGES && (s.pt[c][0] != 0.0f || s.pt[c][1] != 0.0f); c++) {
				x0 = fminf(x0, s.pt[c][0]), x1 = fmaxf(x1, s.pt[c][0]);
				y0 = fminf(y0, s.pt[c][1]), y1 = fmaxf(y1, s.pt[c][1]);
			}
			if (x0 < r->x0 - 0.01f || x1 > r->x1 + 0.01f || y0 < r->y0 - 0.01f || y1 > r->y1 + 0.01f)
				continue;
			int was = n;
			roof(sp, &n, house, &s, r->eave);
			if (n > was)                    /* (the first half takes the room's own place) */
				sp[i] = sp[--n];
		}
	}
	g_rise = ROOF_RISE;
	return n;
}

/* a house's sectors and what stands on them, turned into their place */
static void turn_specs(struct spec *sp, int n, const struct cl_turn_at *t)
{
	for (int i = 0; i < n; i++) {
		struct spec *s = &sp[i];
		if (s->floor_tex == CL_TEX_ROOF) {
			float x = t->x, y = (float)s->key / 100.0f;
			ce_turn_point(t, false, &x, &y);
			s->turned = true;
			s->slope_x = -s->top * sinf(t->angle);
			s->top = s->top * cosf(t->angle);
			s->eave_x = x;
			s->eave_y = y;
		}
		for (int k = 0; k < CL_EDGES && (s->pt[k][0] != 0.0f || s->pt[k][1] != 0.0f); k++)
			ce_turn_point(t, false, &s->pt[k][0], &s->pt[k][1]);
	}
}

/* the ground's corners that are all but a house's are made the house's, or the edge between them is no way through */
static void turn_weld(struct spec *sp, int ground, int n)
{
	for (int i = ground; i < n; i++)
		for (int k = 0; k < CL_EDGES && (sp[i].pt[k][0] != 0.0f || sp[i].pt[k][1] != 0.0f); k++) {
			float x = sp[i].pt[k][0], y = sp[i].pt[k][1];
			for (int j = 0; j < ground; j++)
				for (int q = 0; q < CL_EDGES && (sp[j].pt[q][0] != 0.0f || sp[j].pt[q][1] != 0.0f); q++)
					if (fabsf(sp[j].pt[q][0] - x) < 0.002f && fabsf(sp[j].pt[q][1] - y) < 0.002f) {
						sp[j].pt[q][0] = x;
						sp[j].pt[q][1] = y;
					}
		}
}

void cl_map_design(struct cl_map *m, const struct cl_design *d, int skill)
{
	struct cl_design *round = malloc(sizeof *round);
	struct cl_design *house[CE_TURNS];
	struct cl_turn_at turn[CE_TURNS];
	int houses = 0;
	if (round) {
		*round = *d;
		ce_round_apply(round);
		houses = ce_turns_take(d, round, house, turn);  /* (the turned houses, out of it) */
		ce_path_bridges(round);
		ce_stroke_apply(round);
		ce_turns_cut(d, round);                         /* (the ground they stand on) */
		ce_bridge_apply(round);
		d = round;
	}
	static struct spec sp[CL_SECTORS], part[CL_SECTORS];
	static struct cl_deco props[CL_DECOS];
	int n_props = 0;
	int n = specs(d, sp, props, &n_props);
	int ground = n;                                         /* (where the houses' own begin) */
	for (int k = 0; k < houses; k++) {
		int had = n_props;
		int made = specs(house[k], part, props, &n_props);
		turn_specs(part, made, &turn[k]);
		for (int i = had; i < n_props; i++)
			ce_turn_point(&turn[k], false, &props[i].x, &props[i].y);
		for (int i = 0; i < made && n < CL_SECTORS; i++)
			sp[n++] = part[i];
	}
	turn_weld(sp, ground, n);
	map_begin(m, sp, n, skill, d->start_x, d->start_y, d->start_yaw);
	m->start_z = d->start_z;
	m->decos = 0;
	for (int i = 0; i < d->decos && i < CE_DECOS; i++)
		m->deco[m->decos++] = d->deco[i];
	for (int k = 0; k < houses; k++)
		for (int i = 0; i < house[k]->decos && m->decos < CL_DECOS; i++) {
			m->deco[m->decos] = house[k]->deco[i];
			ce_turn_point(&turn[k], false, &m->deco[m->decos].x, &m->deco[m->decos].y);
			m->decos++;
		}
	for (int i = 0; i < n_props && m->decos < CL_DECOS; i++)
		m->deco[m->decos++] = props[i];
	m->sites = d->sites < 0 ? 0 : d->sites > CL_SITES ? CL_SITES : d->sites;
	memcpy(m->site, d->site, (size_t)m->sites * sizeof m->site[0]);
	map_fill(m, d->item, d->items, d->foe, d->foes);
	for (int k = 0; k < houses; k++) {
		struct cl_design *h = house[k];
		for (int i = 0; i < h->items; i++)
			ce_turn_point(&turn[k], false, &h->item[i].x, &h->item[i].y);
		for (int i = 0; i < h->foes; i++)
			ce_turn_point(&turn[k], false, &h->foe[i].x, &h->foe[i].y);
		map_fill(m, h->item, h->items, h->foe, h->foes);
		free(h);
	}
	free(round);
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
	/* (with buildings to clean there is no way out: it is won when the last one is clean) */
	if (!p->won && p->health > 0 && (m->sites ? cl_sites_clean(m) == (1u << m->sites) - 1 : m->s[p->sector].kind == CL_EXIT && !cl_left(m, 0))) {
		p->won = true;
		ev |= CL_EV_WON;
	}
	return ev;
}

const char *cl_site_name(const struct cl_map *m, int site) { return site >= 0 && site < m->sites ? m->site[site].name : ""; }

void cl_site_at(const struct cl_map *m, int site, float *x, float *y)
{
	*x = site >= 0 && site < m->sites ? m->site[site].x : 0.0f;
	*y = site >= 0 && site < m->sites ? m->site[site].y : 0.0f;
}

unsigned cl_sites_clean(const struct cl_map *m)
{
	unsigned mask = 0;
	for (int i = 0; i < m->sites; i++)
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
