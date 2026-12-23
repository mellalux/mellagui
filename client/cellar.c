/* cellar.c - see cellar.h. */
#include "cellar.h"

#include <math.h>
#include <stddef.h>

#define WALK 3.0f               /* metres a second */
#define RUN 4.8f
#define GRAVITY 11.0f
#define JUMP 3.6f               /* (about 0.6 m high) */

/* ---- the level ------------------------------------------------------------------------------------------------------- */

struct spec {
	float floor, ceil, light;
	int wall, floor_tex, ceil_tex;
	float pt[CL_EDGES][2];          /* ends at the first {0, 0} (no corner of the level is there) */
};

#define B CL_TEX_BRICK
#define S CL_TEX_STONE
#define D CL_TEX_DIRT
#define P CL_TEX_PLANK
#define E CL_TEX_BEAM
#define C CL_TEX_COAL
#define M CL_TEX_METAL
#define R CL_TEX_RACK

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
	/* the low arch and the wine cellar behind it */
	{ 0.0f, 1.9f, 0.45f, S, S, S, { { 12.4f, 2 }, { 13, 2 }, { 13, 3.6f }, { 12.4f, 3.6f } } },
	{ 0.0f, 2.4f, 0.58f, R, S, B, { { 13, 0.5f }, { 18, 0.5f }, { 19.5f, 2 }, { 19.5f, 4 }, { 18, 5.5f }, { 15.7f, 5.5f }, { 14.5f, 5.5f }, { 13, 5.5f }, { 13, 3.6f }, { 13, 2 } } },
	/* the doorway and the coal room, with the heap at its end */
	{ 0.0f, 1.8f, 0.45f, S, S, S, { { 5, 9 }, { 6.4f, 9 }, { 6.4f, 9.6f }, { 5, 9.6f } } },
	{ -0.3f, 2.2f, 0.32f, B, C, E, { { 3, 9.6f }, { 5, 9.6f }, { 6.4f, 9.6f }, { 8, 9.6f }, { 9, 13 }, { 3, 13 } } },
	{ 0.0f, 2.2f, 0.26f, B, C, E, { { 3, 13 }, { 9, 13 }, { 8, 14.5f }, { 4, 14.5f } } },
	/* the crawl hole (only just high enough for a cat) and its step down */
	{ 0.0f, 1.0f, 0.30f, S, D, S, { { 10.4f, 9 }, { 11.2f, 9 }, { 11.2f, 11.5f }, { 10.4f, 11.5f } } },
	{ -0.3f, 1.0f, 0.36f, S, D, S, { { 10.4f, 11.5f }, { 11.2f, 11.5f }, { 11.2f, 12.1f }, { 10.4f, 12.1f } } },
	/* the boiler room and the ledge at its side */
	{ -0.6f, 2.4f, 0.70f, M, S, M, { { 10, 12.1f }, { 10.4f, 12.1f }, { 11.2f, 12.1f }, { 14.5f, 12.1f }, { 15.7f, 12.1f }, { 16, 12.1f }, { 16, 14 }, { 16, 16 }, { 10, 16 } } },
	{ -0.3f, 2.0f, 0.42f, M, P, M, { { 16, 14 }, { 17.5f, 14 }, { 17.5f, 16 }, { 16, 16 } } },
	/* the passage from the wine cellar down to the boiler */
	{ 0.0f, 2.0f, 0.34f, B, D, E, { { 14.5f, 5.5f }, { 15.7f, 5.5f }, { 15.7f, 9 }, { 14.5f, 9 } } },
	{ -0.2f, 1.9f, 0.38f, B, S, E, { { 14.5f, 9 }, { 15.7f, 9 }, { 15.7f, 9.7f }, { 14.5f, 9.7f } } },
	{ -0.4f, 1.8f, 0.44f, B, S, E, { { 14.5f, 9.7f }, { 15.7f, 9.7f }, { 15.7f, 10.4f }, { 14.5f, 10.4f } } },
	{ -0.6f, 1.6f, 0.52f, B, S, E, { { 14.5f, 10.4f }, { 15.7f, 10.4f }, { 15.7f, 12.1f }, { 14.5f, 12.1f } } },
};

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
		                         .wall = sp[i].wall, .floor_tex = sp[i].floor_tex, .ceil_tex = sp[i].ceil_tex };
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

/* Can a cat whose paws are at z go from a through the edge into b? (b < 0: a wall) */
static bool passable(const struct cl_map *m, int a, int b, float z)
{
	if (b < 0)
		return false;
	const struct cl_sector *s = &m->s[a], *o = &m->s[b];
	float lo = fmaxf(s->floor, o->floor), hi = fminf(s->ceil, o->ceil);
	return o->floor <= z + CL_STEP && hi - lo >= CL_HEIGHT && hi - fmaxf(z, o->floor) >= CL_HEIGHT - 1e-3f;
}

/* Out of every wall that is nearer than the cat's radius. The sectors looked at are the one it stands in and the ones reached from there through portals it
 * fits, as far as the radius goes: a wall behind a wall is not felt. */
static void push_out(const struct cl_map *m, int at, float *x, float *y, float z)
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
				if (d >= CL_RADIUS)
					continue;
				int b = s->next[k];
				if (passable(m, list[i], b, z)) {
					if (!seen[b]) {
						seen[b] = true;
						list[n++] = b;
					}
					continue;
				}
				if (d < 1e-5f)
					continue;
				*x = nx + dx / d * CL_RADIUS;
				*y = ny + dy / d * CL_RADIUS;
				moved = true;
			}
		}
		if (!moved)
			break;
	}
}

/* The floor under the cat and the ceiling over it: of every sector its body reaches into. */
static void heights(const struct cl_map *m, int at, float x, float y, float z, float *floor, float *ceil)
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
			if (hypotf(x - nx, y - ny) >= CL_RADIUS - 1e-3f || !passable(m, list[i], b, z))
				continue;
			seen[b] = true;
			list[n++] = b;
			*floor = fmaxf(*floor, m->s[b].floor);
			*ceil = fminf(*ceil, m->s[b].ceil);
		}
	}
}

/* ---- the cat --------------------------------------------------------------------------------------------------------- */

void cl_player_start(const struct cl_map *m, struct cl_player *p)
{
	*p = (struct cl_player){ .x = m->start_x, .y = m->start_y, .yaw = m->start_yaw, .on_ground = true };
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
		push_out(m, p->sector, &x, &y, p->z);
		int at = cl_sector_at(m, x, y);
		if (at < 0)
			break;                                  /* (a corner squeezed it into the rock: it stays) */
		p->x = x;
		p->y = y;
		p->sector = at;
	}
	float floor, ceil;
	heights(m, p->sector, p->x, p->y, p->z, &floor, &ceil);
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
