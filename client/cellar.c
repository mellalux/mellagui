/* cellar.c - see cellar.h. */
#include "cellar.h"

#include <math.h>
#include <stddef.h>

#define REACH 1.2f              /* how far the paw goes */
#define DOOR_SPEED 2.2f
#define DOOR_STAYS 4.0f         /* seconds open before it swings to */
#define LIFT_SPEED 0.8f
#define LIFT_WAIT 0.7f          /* the cat stands on it this long and it goes */
#define LIFT_STAYS 5.0f         /* left alone at the top it comes down */

#define WALK 3.0f               /* metres a second */
#define RUN 4.8f
#define GRAVITY 11.0f
#define JUMP 3.6f               /* (about 0.6 m high) */

#define CORK_SPEED 16.0f
#define AIM 0.12f               /* radians to either side a mouse is still aimed at */
#define MOUSE_STEP 0.35f
#define MOUSE_SPEED 1.9f
#define MOUSE_SIGHT 8.0f        /* it notices the cat this far */
#define MOUSE_FORGETS 6.0f      /* seconds without seeing the cat */
#define MOUSE_REARS 0.4f        /* from rearing up to the teeth: the cat's time to step back */
#define MOUSE_BITE_LASTS 0.7f
#define MOUSE_RESTS 0.5f

/* ---- the level ------------------------------------------------------------------------------------------------------- */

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
#pragma GCC diagnostic pop

#undef B
#undef S
#undef D
#undef P
#undef E
#undef C
#undef M
#undef R

static void map_build(struct cl_map *m, const struct spec *sp, int n)
{
	m->n = n;
	for (int i = 0; i < n; i++) {
		struct cl_sector *s = &m->s[i];
		*s = (struct cl_sector){ .floor = sp[i].floor, .ceil = sp[i].ceil, .light = sp[i].light,
		                         .wall = sp[i].wall, .floor_tex = sp[i].floor_tex, .ceil_tex = sp[i].ceil_tex, .kind = sp[i].kind, .key = sp[i].key };
		if (s->kind == CL_DOOR) {
			s->low = s->floor;
			s->high = s->ceil;
			s->ceil = s->floor;                     /* (it starts closed) */
		} else if (s->kind == CL_LIFT) {
			s->low = s->floor;
			s->high = sp[i].top;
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
	}
	/* the portals: an edge with the same two ends in another sector */
	for (int i = 0; i < n; i++) {
		struct cl_sector *s = &m->s[i];
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			s->next[k] = -1;
			for (int j = 0; j < n && s->next[k] < 0; j++) {
				const struct cl_sector *o = &m->s[j];
				for (int q = 0; j != i && q < o->n; q++) {
					int r = (q + 1) % o->n;
					bool same = o->x[q] == s->x[k] && o->y[q] == s->y[k] && o->x[r] == s->x[l] && o->y[r] == s->y[l];
					bool back = o->x[q] == s->x[l] && o->y[q] == s->y[l] && o->x[r] == s->x[k] && o->y[r] == s->y[k];
					if (same || back) {
						s->next[k] = j;
						break;
					}
				}
			}
		}
	}
}

const struct cl_map *cl_map_cellar(void)
{
	static struct cl_map m;
	if (!m.n) {
		map_build(&m, k_cellar, (int)(sizeof k_cellar / sizeof k_cellar[0]));
		m.start_x = 1.0f;
		m.start_y = 5.0f;
		m.start_yaw = 0.0f;
		m.item[0] = (struct cl_item){ .x = 18.8f, .y = 15.0f, .key = CL_KEY_BRASS };    /* up on the ledge in the boiler room */
		m.item[1] = (struct cl_item){ .x = 6.0f, .y = 13.8f, .key = CL_KEY_RED };       /* on the coal heap */
		m.items = 2;
		static const float mice[][2] = {
			{ 10.5f, 2.2f }, { 11.0f, 7.8f },                       /* the vault, round the corner from the stairs */
			{ 16.0f, 1.6f }, { 17.6f, 4.4f },                       /* the wine cellar */
			{ 15.1f, 7.6f },                                        /* the passage down */
			{ 12.0f, 14.8f }, { 13.8f, 13.4f },                     /* the boiler room */
			{ 4.4f, 11.6f }, { 7.0f, 12.4f }, { 5.0f, 14.0f },      /* the coal room: they guard the red key */
		};
		m.mice = (int)(sizeof mice / sizeof mice[0]);
		for (int i = 0; i < m.mice; i++) {
			struct cl_mouse *o = &m.mouse[i];
			*o = (struct cl_mouse){ .x = mice[i][0], .y = mice[i][1], .yaw = (float)M_PI, .hp = CL_MOUSE_HP };
			o->sector = cl_sector_at(&m, o->x, o->y);
			o->z = m.s[o->sector].floor;
		}
	}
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
};

static const struct body k_cat = { CL_RADIUS, CL_HEIGHT, CL_STEP }, k_mouse = { CL_MOUSE_R, CL_MOUSE_H, MOUSE_STEP };

/* Can one whose feet are at z go from a through the edge into b? (b < 0: a wall) */
static bool passable(const struct cl_map *m, int a, int b, float z, const struct body *w)
{
	if (b < 0)
		return false;
	const struct cl_sector *s = &m->s[a], *o = &m->s[b];
	float lo = fmaxf(s->floor, o->floor), hi = fminf(s->ceil, o->ceil);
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
				int b = s->next[k];
				if (passable(m, list[i], b, z, w)) {
					if (!seen[b]) {
						seen[b] = true;
						list[n++] = b;
					}
					continue;
				}
				if (d < 1e-5f)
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
		for (int k = 0; k < s->n; k++) {
			int b = s->next[k];
			float nx, ny;
			if (b < 0 || seen[b])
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

static void door_step(const struct cl_map *m, struct cl_sector *s, const struct cl_player *p, float dt)
{
	float px, py;
	bool in_the_way = away(s, p->x, p->y, &px, &py) < CL_RADIUS + 0.05f;
	for (int i = 0; i < m->mice; i++)
		if (m->mouse[i].state != CL_M_BROKEN)
			in_the_way |= away(s, m->mouse[i].x, m->mouse[i].y, &px, &py) < CL_MOUSE_R;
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

static void lift_step(struct cl_sector *s, bool on, float dt)
{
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
		int next = s->next[edge];
		float z = az + (bz - az) * best;
		if (next < 0 || z < fmaxf(s->floor, m->s[next].floor) || z > fminf(s->ceil, m->s[next].ceil))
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

int cl_mice_left(const struct cl_map *m)
{
	int n = 0;
	for (int i = 0; i < m->mice; i++)
		n += m->mouse[i].state != CL_M_BROKEN;
	return n;
}

bool cl_fire(struct cl_map *m, struct cl_player *p)
{
	if (p->reload > 0.0f || p->health <= 0)
		return false;
	struct cl_cork *c = NULL;
	for (int i = 0; i < CL_CORKS && !c; i++)
		if (!m->cork[i].live)
			c = &m->cork[i];
	if (!c)
		return false;
	float eye = cl_player_eye(p), z = eye - 0.12f, yaw = p->yaw, slope = tanf(p->pitch);
	float near = 1e9f;
	for (int i = 0; i < m->mice; i++) {
		const struct cl_mouse *o = &m->mouse[i];
		float dx = o->x - p->x, dy = o->y - p->y, d = hypotf(dx, dy), mz = o->z + CL_MOUSE_H * 0.5f;
		float off = remainderf(atan2f(dy, dx) - p->yaw, 2.0f * (float)M_PI);
		if (o->state == CL_M_BROKEN || d < 0.05f || d >= near || fabsf(off) > AIM + 0.15f / d || !cl_sees(m, p->sector, p->x, p->y, eye, o->x, o->y, mz))
			continue;
		near = d;
		yaw = atan2f(dy, dx);
		slope = (mz - z) / d;
	}
	*c = (struct cl_cork){ .x = p->x, .y = p->y, .z = z, .vx = cosf(yaw) * CORK_SPEED, .vy = sinf(yaw) * CORK_SPEED, .vz = slope * CORK_SPEED,
	                       .sector = p->sector, .live = true };
	p->reload = CL_RELOAD;
	return true;
}

static unsigned cork_step(struct cl_map *m, struct cl_cork *c, float dt)
{
	unsigned ev = 0;
	int steps = 1 + (int)(CORK_SPEED * dt / 0.1f);
	float h = dt / (float)steps;
	for (int i = 0; i < steps && c->live; i++) {
		float x = c->x + c->vx * h, y = c->y + c->vy * h, z = c->z + c->vz * h;
		int at;
		if (!trace(m, c->sector, c->x, c->y, c->z, x, y, z, &at)) {
			c->live = false;
			break;
		}
		c->x = x;
		c->y = y;
		c->z = z;
		c->sector = at;
		for (int k = 0; k < m->mice; k++) {
			struct cl_mouse *o = &m->mouse[k];
			if (o->state == CL_M_BROKEN || hypotf(o->x - x, o->y - y) > CL_MOUSE_R + 0.05f || z < o->z - 0.05f || z > o->z + CL_MOUSE_H + 0.05f)
				continue;
			c->live = false;
			o->hurt = 0.18f;
			if (--o->hp <= 0) {
				o->state = CL_M_BROKEN;
				ev |= CL_EV_BROKE;
			} else if (o->state == CL_M_IDLE) {
				o->state = CL_M_CHASE;
				o->timer = 0.0f;
			}
			break;
		}
	}
	c->age += dt;
	if (c->age > 2.0f)
		c->live = false;
	return ev;
}

/* Where to head when the cat is not to be seen: through the first edge of the shortest way of sectors to its own. False: no way (a shut door). */
static bool way_to(const struct cl_map *m, const struct cl_mouse *o, int goal, float *tx, float *ty)
{
	int list[CL_SECTORS], first[CL_SECTORS], n = 1;
	bool seen[CL_SECTORS] = { false };
	list[0] = o->sector;
	first[0] = -1;
	seen[o->sector] = true;
	for (int i = 0; i < n; i++) {
		const struct cl_sector *s = &m->s[list[i]];
		float z = i ? s->floor : o->z;
		for (int k = 0; k < s->n; k++) {
			int b = s->next[k];
			if (b < 0 || seen[b] || !passable(m, list[i], b, z, &k_mouse))
				continue;
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k], len = hypotf(ex, ey);
			if (len < CL_MOUSE_R * 2.0f)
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

static void mouse_move(const struct cl_map *m, struct cl_mouse *o, float dx, float dy)
{
	float x = o->x + dx, y = o->y + dy;
	push_out(m, o->sector, &x, &y, o->z, &k_mouse);
	int at = cl_sector_at(m, x, y);
	if (at < 0)
		return;
	o->x = x;
	o->y = y;
	o->sector = at;
}

static unsigned mouse_step(struct cl_map *m, struct cl_mouse *o, struct cl_player *p, float dt)
{
	unsigned ev = 0;
	o->hurt = fmaxf(0.0f, o->hurt - dt);
	o->rest = fmaxf(0.0f, o->rest - dt);
	float floor, ceil;
	heights(m, o->sector, o->x, o->y, o->z, &k_mouse, &floor, &ceil);
	o->z = o->z <= floor + 1e-3f || floor >= o->z - 0.05f ? floor : fmaxf(floor, o->z - 3.0f * dt);
	if (o->state == CL_M_BROKEN)
		return 0;
	float dx = p->x - o->x, dy = p->y - o->y, d = hypotf(dx, dy);
	bool sees = d < MOUSE_SIGHT && cl_sees(m, o->sector, o->x, o->y, o->z + CL_MOUSE_H * 0.8f, p->x, p->y, p->z + CL_EYE);
	bool reach = d < CL_RADIUS + CL_MOUSE_R + 0.25f && fabsf(p->z - o->z) < 0.6f;
	if (o->state == CL_M_IDLE) {
		if (sees) {
			o->state = CL_M_CHASE;
			o->timer = 0.0f;
		}
		return 0;
	}
	if (o->state == CL_M_BITE) {
		o->yaw = atan2f(dy, dx);
		o->timer += dt;
		if (!o->bitten && o->timer >= MOUSE_REARS) {
			o->bitten = true;
			if (reach && p->health > 0) {
				p->health = p->health > CL_BITE ? p->health - CL_BITE : 0;
				p->hurt = 0.35f;
				ev |= CL_EV_BITTEN | (p->health ? 0 : CL_EV_DOWN);
			}
		}
		if (o->timer >= MOUSE_BITE_LASTS) {
			o->state = CL_M_CHASE;
			o->timer = 0.0f;
			o->rest = MOUSE_RESTS;
		}
		return ev;
	}
	if (reach && sees) {
		o->yaw = atan2f(dy, dx);
		if (o->rest <= 0.0f) {
			o->state = CL_M_BITE;
			o->timer = 0.0f;
			o->bitten = false;
		}
		return 0;
	}
	o->timer = sees ? 0.0f : o->timer + dt;
	float tx = p->x, ty = p->y;
	if (o->timer >= MOUSE_FORGETS || (!sees && o->sector != p->sector && !way_to(m, o, p->sector, &tx, &ty))) {
		o->state = CL_M_IDLE;
		return 0;
	}
	o->yaw = atan2f(ty - o->y, tx - o->x);
	float ox = o->x, oy = o->y;
	mouse_move(m, o, cosf(o->yaw) * MOUSE_SPEED * dt, sinf(o->yaw) * MOUSE_SPEED * dt);
	o->walk += hypotf(o->x - ox, o->y - oy);
	return 0;
}

/* no two bodies in one place: the mice make room for each other and for the cat (the cat is not moved) */
static void crowd(struct cl_map *m, const struct cl_player *p)
{
	for (int i = 0; i < m->mice; i++) {
		struct cl_mouse *o = &m->mouse[i];
		if (o->state == CL_M_BROKEN)
			continue;
		for (int k = -1; k < m->mice; k++) {
			if (k == i || (k >= 0 && m->mouse[k].state == CL_M_BROKEN) || (k < 0 && fabsf(p->z - o->z) > 0.6f))
				continue;
			float dx = o->x - (k < 0 ? p->x : m->mouse[k].x), dy = o->y - (k < 0 ? p->y : m->mouse[k].y), d = hypotf(dx, dy);
			float room = CL_MOUSE_R + (k < 0 ? CL_RADIUS : CL_MOUSE_R);
			if (d < room && d > 1e-4f) {
				float by = (room - d) * (k < 0 ? 1.0f : 0.5f);
				mouse_move(m, o, dx / d * by, dy / d * by);
			}
		}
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
		int at = cl_sector_at(m, it->x, it->y);
		if (it->taken || at < 0 || hypotf(it->x - p->x, it->y - p->y) > CL_RADIUS + 0.2f || fabsf(p->z - m->s[at].floor) > 0.5f)
			continue;
		it->taken = true;
		p->keys |= 1u << it->key;
		ev |= it->key == CL_KEY_BRASS ? CL_EV_BRASS : CL_EV_RED;
	}
	p->reload = fmaxf(0.0f, p->reload - dt);
	p->hurt = fmaxf(0.0f, p->hurt - dt);
	for (int i = 0; i < CL_CORKS; i++)
		if (m->cork[i].live)
			ev |= cork_step(m, &m->cork[i], dt);
	for (int i = 0; i < m->mice; i++)
		ev |= mouse_step(m, &m->mouse[i], p, dt);
	crowd(m, p);
	if (!p->won && p->health > 0 && m->s[p->sector].kind == CL_EXIT) {
		p->won = true;
		ev |= CL_EV_WON;
	}
	return ev;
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
		/* in reach, and in front of the nose (or under the paws) */
		if (d >= near || (d > 0.0f && (px - p->x) * cosf(p->yaw) + (py - p->y) * sinf(p->yaw) < d * 0.5f))
			continue;
		near = d;
		best = s;
	}
	if (!best)
		return CL_USE_NOTHING;
	if (best->kind == CL_LIFT) {
		if (best->move == CL_AT_LOW || best->move == CL_AT_HIGH) {
			best->move = best->move == CL_AT_LOW ? CL_RISING : CL_FALLING;
			best->ridden = true;
		}
		return CL_USE_LIFT;
	}
	if (best->key != CL_KEY_NONE && !(p->keys & 1u << best->key))
		return best->key == CL_KEY_BRASS ? CL_USE_NEEDS_BRASS : CL_USE_NEEDS_RED;
	if (best->move == CL_AT_LOW || best->move == CL_FALLING)
		best->move = CL_RISING;
	else
		best->timer = 0.0f;
	return CL_USE_DOOR;
}

/* ---- the cat --------------------------------------------------------------------------------------------------------- */

void cl_player_start(const struct cl_map *m, struct cl_player *p)
{
	*p = (struct cl_player){ .x = m->start_x, .y = m->start_y, .yaw = m->start_yaw, .on_ground = true, .health = CL_HEALTH };
	p->sector = cl_sector_at(m, p->x, p->y);
	if (p->sector < 0)
		p->sector = 0;
	p->z = m->s[p->sector].floor;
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
		push_out(m, p->sector, &x, &y, p->z, &k_cat);
		int at = cl_sector_at(m, x, y);
		if (at < 0)
			break;                                  /* (a corner squeezed it into the rock: it stays) */
		p->x = x;
		p->y = y;
		p->sector = at;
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
