/* cellaredit.c - see cellaredit.h. */
#include "cellaredit.h"
#include "../src/lang.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_MAX 1048576

void ce_new(struct cl_design *d)
{
	memset(d, 0, sizeof *d);
	d->room[0] = (struct cl_room){ .height = 2.5f, .light = 0.7f, .style = CL_ST_BRICK };
	d->room[1] = (struct cl_room){ .height = 2.0f, .light = 0.6f, .style = CL_ST_STONE, .kind = CL_DOOR };
	d->room[2] = (struct cl_room){ .height = 2.5f, .light = 1.0f, .style = CL_ST_STONE, .kind = CL_EXIT };
	ce_rect(&d->room[0], 2, 2, 8, 7);
	ce_rect(&d->room[1], 8, 4, 8.5f, 5.5f);
	ce_rect(&d->room[2], 8.5f, 3.5f, 11, 6);
	d->rooms = 3;
	d->start_x = 3;
	d->start_y = 4.5f;
	d->foes = 1;
	d->foe[0] = (struct cl_foe_at){ .x = 6.5f, .y = 3, .type = CL_F_MOUSE };
}

void ce_rect(struct cl_room *r, float x0, float y0, float x1, float y1)
{
	r->n = 4;
	r->x[0] = r->x[3] = x0;
	r->x[1] = r->x[2] = x1;
	r->y[0] = r->y[1] = y0;
	r->y[2] = r->y[3] = y1;
}

void ce_bounds(const struct cl_room *r, float *x0, float *y0, float *x1, float *y1)
{
	*x0 = *y0 = 1e9f;
	*x1 = *y1 = -1e9f;
	for (int i = 0; i < r->n; i++) {
		*x0 = fminf(*x0, r->x[i]);
		*y0 = fminf(*y0, r->y[i]);
		*x1 = fmaxf(*x1, r->x[i]);
		*y1 = fmaxf(*y1, r->y[i]);
	}
}

static bool in_room(const struct cl_room *r, float x, float y)
{
	bool in = false;
	for (int k = 0, l = r->n - 1; k < r->n; l = k++)
		if ((r->y[k] > y) != (r->y[l] > y) && x < (r->x[l] - r->x[k]) * (y - r->y[k]) / (r->y[l] - r->y[k]) + r->x[k])
			in = !in;
	return in;
}

/* which side of the line a-b the point c is on: -1, 0 (on it), 1 */
static int side(float ax, float ay, float bx, float by, float cx, float cy)
{
	float v = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax), far = 1e-3f * hypotf(bx - ax, by - ay);     /* (how far off the line) */
	return v > far ? 1 : v < -far ? -1 : 0;
}

/* do a-b and c-d cross at a point inside both? */
static bool cross(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy)
{
	return side(ax, ay, bx, by, cx, cy) * side(ax, ay, bx, by, dx, dy) < 0 && side(cx, cy, dx, dy, ax, ay) * side(cx, cy, dx, dy, bx, by) < 0;
}

/* is c on the segment a-b? */
static bool on(float ax, float ay, float bx, float by, float cx, float cy)
{
	return !side(ax, ay, bx, by, cx, cy) && cx >= fminf(ax, bx) - 1e-3f && cx <= fmaxf(ax, bx) + 1e-3f && cy >= fminf(ay, by) - 1e-3f &&
	       cy <= fmaxf(ay, by) + 1e-3f;
}

static float area(const struct cl_room *r)         /* its sign says which way round the corners go */
{
	float a = 0.0f;
	for (int k = 0; k < r->n; k++) {
		int l = (k + 1) % r->n;
		a += r->x[k] * r->y[l] - r->x[l] * r->y[k];
	}
	return a * 0.5f;
}

bool ce_room_bad(const struct cl_room *r)
{
	if (r->n < 3 || r->n > CL_ROOM_CORNERS || fabsf(area(r)) < 0.2f)
		return true;
	for (int i = 0; i < r->n; i++) {
		int j = (i + 1) % r->n;
		if (hypotf(r->x[j] - r->x[i], r->y[j] - r->y[i]) < 0.25f)
			return true;
		for (int k = 0; k < r->n; k++) {
			int l = (k + 1) % r->n;
			if (k != i && k != j && on(r->x[i], r->y[i], r->x[j], r->y[j], r->x[k], r->y[k]))
				return true;
			if (k > j && l != i && cross(r->x[i], r->y[i], r->x[j], r->y[j], r->x[k], r->y[k], r->x[l], r->y[l]))
				return true;
		}
	}
	return false;
}

/* a point just inside the middle of each wall of `a`: is one of them inside `b`? */
static bool reaches_in(const struct cl_room *a, const struct cl_room *b)
{
	float turn = area(a) > 0 ? 1.0f : -1.0f;
	for (int i = 0; i < a->n; i++) {
		int j = (i + 1) % a->n;
		float ex = a->x[j] - a->x[i], ey = a->y[j] - a->y[i], len = hypotf(ex, ey);
		if (len > 0 && in_room(b, (a->x[i] + a->x[j]) * 0.5f - turn * ey / len * 0.02f, (a->y[i] + a->y[j]) * 0.5f + turn * ex / len * 0.02f))
			return true;
	}
	return false;
}

int ce_room_at(const struct cl_design *d, float x, float y)
{
	for (int i = 0; i < d->rooms; i++)
		if (in_room(&d->room[i], x, y))
			return i;
	return -1;
}

static float ceiling_of(const struct cl_room *r) { return (r->kind == CL_LIFT ? r->top : r->floor) + r->height; }

bool ce_on_storey(const struct cl_room *r, int storey)
{
	float lo = CL_STOREY * (float)storey;
	/* (a flight of stairs belongs to the storey it starts on, its top step to the next) */
	return r->floor < lo + CL_STOREY - 0.3f && ceiling_of(r) > lo + 0.3f && (storey == 0 || r->floor > lo - 0.05f || ceiling_of(r) > lo + CL_STOREY);
}

int ce_room_on(const struct cl_design *d, float x, float y, int storey)
{
	int got = -1;
	for (int i = 0; i < d->rooms; i++)      /* (the highest floor of those there: what is seen from above) */
		if (ce_on_storey(&d->room[i], storey) && in_room(&d->room[i], x, y) && (got < 0 || d->room[i].floor > d->room[got].floor))
			got = i;
	return got;
}

int ce_room_z(const struct cl_design *d, float x, float y, float z)
{
	int under = -1, lowest = -1;
	for (int i = 0; i < d->rooms; i++) {
		if (!in_room(&d->room[i], x, y))
			continue;
		if (d->room[i].floor <= z + CL_STEP && (under < 0 || d->room[i].floor > d->room[under].floor))
			under = i;
		if (lowest < 0 || d->room[i].floor < d->room[lowest].floor)
			lowest = i;
	}
	return under >= 0 ? under : lowest;
}

bool ce_overlaps(const struct cl_design *d, const struct cl_room *r, int but)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *o = &d->room[i];
		if (i == but || r->floor >= ceiling_of(o) - 0.01f || o->floor >= ceiling_of(r) - 0.01f)  /* (one over the other is fine) */
			continue;
		for (int a = 0; a < r->n; a++) {
			for (int b = 0; b < o->n; b++)
				if (cross(r->x[a], r->y[a], r->x[(a + 1) % r->n], r->y[(a + 1) % r->n], o->x[b], o->y[b], o->x[(b + 1) % o->n], o->y[(b + 1) % o->n]))
					return true;
		}
		if (reaches_in(r, o) || reaches_in(o, r))
			return true;
	}
	return false;
}

void ce_centre(struct cl_design *d)
{
	float x0 = CE_FAR, y0 = CE_FAR, x1 = 0, y1 = 0;
	for (int i = 0; i < d->rooms; i++) {
		float a, b, c, e;
		ce_bounds(&d->room[i], &a, &b, &c, &e);
		x0 = fminf(x0, a);
		y0 = fminf(y0, b);
		x1 = fmaxf(x1, c);
		y1 = fmaxf(y1, e);
	}
	if (x1 <= x0)
		return;
	float dx = roundf((CE_FAR - x0 - x1) * 0.5f), dy = roundf((CE_FAR - y0 - y1) * 0.5f);
	for (int i = 0; i < d->rooms; i++)
		for (int k = 0; k < d->room[i].n; k++) {
			d->room[i].x[k] += dx;
			d->room[i].y[k] += dy;
		}
	for (int i = 0; i < d->items; i++) {
		d->item[i].x += dx;
		d->item[i].y += dy;
	}
	for (int i = 0; i < d->foes; i++) {
		d->foe[i].x += dx;
		d->foe[i].y += dy;
	}
	for (int i = 0; i < d->decos; i++) {
		d->deco[i].x += dx;
		d->deco[i].y += dy;
	}
	for (int i = 0; i < d->roofs; i++) {
		d->roof[i].x0 += dx;
		d->roof[i].x1 += dx;
		d->roof[i].y0 += dy;
		d->roof[i].y1 += dy;
	}
	for (int i = 0; i < d->rounds; i++) {
		d->round[i].x += dx;
		d->round[i].y += dy;
	}
	for (int i = 0; i < d->turns; i++) {
		d->turn[i].x += dx;
		d->turn[i].y += dy;
	}
	for (int i = 0; i < d->bridges; i++) {
		d->bridge[i].x0 += dx;
		d->bridge[i].x1 += dx;
		d->bridge[i].y0 += dy;
		d->bridge[i].y1 += dy;
	}
	for (int i = 0; i < d->strokes; i++)
		for (int j = 0; j < d->stroke[i].n; j++) {
			d->stroke[i].x[j] += dx;
			d->stroke[i].y[j] += dy;
		}
	for (int i = 0; i < d->sites; i++) {
		d->site[i].x += dx;
		d->site[i].y += dy;
	}
	for (int i = 0; i < d->pieces; i++) {
		struct cl_piece_at *p = &d->piece[i];
		bool turned = p->dir >= CL_DIR_EAST;
		p->a += turned ? dy : dx;
		p->b += turned ? dy : dx;
		p->wall += turned ? dx : dy;
	}
	for (int i = 0; i < d->rooms; i++)      /* (a sloping roof's low edge is a y too) */
		if (d->room[i].raw && d->room[i].floor_tex == CL_TEX_ROOF)
			d->room[i].key += (int)lroundf(dy * 100.0f);
	d->start_x += dx;
	d->start_y += dy;
}

/* where the ray from (px, py) along (nx, ny) meets the line through (ax, ay)-(bx, by): how far along the ray, and where on the wall (0 .. 1) */
static bool ray_hit(float px, float py, float nx, float ny, float ax, float ay, float bx, float by, float *far, float *at)
{
	float ex = bx - ax, ey = by - ay, den = nx * ey - ny * ex;
	if (fabsf(den) < 1e-6f)
		return false;
	*far = ((ax - px) * ey - (ay - py) * ex) / den;
	*at = ((ax - px) * ny - (ay - py) * nx) / den;
	return true;
}

#define DOOR_GAP 8.0f           /* the other wall is looked for this far */
#define DOOR_W 1.5f             /* a door that was not dragged along the wall */

int ce_slant_door(const struct cl_design *d, float ax, float ay, float bx, float by, float reach, struct cl_room *out, const char **why)
{
	/* the slanted wall nearest to where the drag began */
	float near = reach;
	int wall = -1, k0 = 0;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		for (int k = 0; k < r->n && r->kind != CL_DOOR; k++) {
			int l = (k + 1) % r->n;
			float ex = r->x[l] - r->x[k], ey = r->y[l] - r->y[k];
			if (fabsf(ex) < 0.01f || fabsf(ey) < 0.01f)
				continue;
			float t = ((ax - r->x[k]) * ex + (ay - r->y[k]) * ey) / (ex * ex + ey * ey);
			t = t < 0 ? 0 : t > 1 ? 1 : t;
			float h = hypotf(r->x[k] + ex * t - ax, r->y[k] + ey * t - ay);
			if (h < near) {
				near = h;
				wall = i;
				k0 = k;
			}
		}
	}
	if (wall < 0)
		return 0;
	const struct cl_room *a = &d->room[wall];
	int k1 = (k0 + 1) % a->n;
	float wx = a->x[k0], wy = a->y[k0], ux = a->x[k1] - wx, uy = a->y[k1] - wy, len = hypotf(ux, uy);
	ux /= len;
	uy /= len;
	float turn = area(a) > 0 ? 1.0f : -1.0f, nx = turn * uy, ny = -turn * ux;       /* (out of the room) */
	/* how much of the wall: as dragged along it, else a door's width round where it began */
	float s0 = (ax - wx) * ux + (ay - wy) * uy, s1 = (bx - wx) * ux + (by - wy) * uy;
	if (fabsf(s1 - s0) < 1.0f) {
		s0 -= DOOR_W * 0.5f;
		s1 = s0 + DOOR_W;
	} else if (s1 < s0) {
		float t = s0;
		s0 = s1;
		s1 = t;
	}
	float wide = s1 - s0;
	if (len < 1.0f) {
		*why = tr("That wall is too short for a door.");
		return -1;
	}
	wide = wide > len ? len : wide;
	s0 = s0 < 0 ? 0 : s0 > len - wide ? len - wide : s0;
	s1 = s0 + wide;
	/* the wall across the gap: the first one met straight out from the middle of the door */
	float mx = wx + ux * (s0 + s1) * 0.5f, my = wy + uy * (s0 + s1) * 0.5f, gap = DOOR_GAP;
	int other = -1, q0 = 0;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		for (int k = 0; k < r->n; k++) {
			int l = (k + 1) % r->n;
			float far, at;
			if ((i == wall && k == k0) || !ray_hit(mx, my, nx, ny, r->x[k], r->y[k], r->x[l], r->y[l], &far, &at) || at < 0 || at > 1 || far < -0.01f ||
			    far >= gap)
				continue;
			gap = far;
			other = i;
			q0 = k;
		}
	}
	if (other >= 0 && gap < 0.05f) {
		*why = tr("The rooms touch there: a door needs a gap between them.");
		return -1;
	}
	struct cl_room r = { .floor = a->floor, .height = 2.0f, .light = a->light, .style = CL_ST_STONE, .kind = CL_DOOR, .n = 4 };
	r.x[0] = wx + ux * s0, r.y[0] = wy + uy * s0, r.x[1] = wx + ux * s1, r.y[1] = wy + uy * s1;
	if (other >= 0) {                               /* from wall to wall */
		const struct cl_room *o = &d->room[other];
		int q1 = (q0 + 1) % o->n;
		for (int end = 0; end < 2; end++) {
			float far, at;
			if (!ray_hit(r.x[end], r.y[end], nx, ny, o->x[q0], o->y[q0], o->x[q1], o->y[q1], &far, &at) || at < -0.001f || at > 1.001f || far < 0.01f) {
				*why = tr("The other wall ends there: drag nearer its middle.");
				return -1;
			}
			int c = end ? 2 : 3;
			r.x[c] = r.x[end] + nx * far;
			r.y[c] = r.y[end] + ny * far;
		}
	} else {                                        /* nothing across: as deep as it was dragged */
		float deep = (bx - ax) * nx + (by - ay) * ny;
		deep = deep < 0.5f ? 0.5f : deep;
		r.x[2] = r.x[1] + nx * deep, r.y[2] = r.y[1] + ny * deep;
		r.x[3] = r.x[0] + nx * deep, r.y[3] = r.y[0] + ny * deep;
	}
	for (int k = 0; k < 4; k++)
		if (r.x[k] < CE_GRID || r.y[k] < CE_GRID || r.x[k] > CE_FAR || r.y[k] > CE_FAR) {
			*why = tr("The door would reach over the edge of the plan.");
			return -1;
		}
	if (ce_room_bad(&r) || ce_overlaps(d, &r, -1)) {
		*why = tr("No room for a door there: rooms would lie on each other.");
		return -1;
	}
	*out = r;
	return 1;
}

int ce_stairs(struct cl_design *d, float ax, float ay, float bx, float by, const char **why)
{
	bool along_x = fabsf(bx - ax) >= fabsf(by - ay);
	float from = along_x ? ax : ay, to = along_x ? bx : by, dir = to < from ? -1.0f : 1.0f;
	float c0 = fminf(along_x ? ay : ax, along_x ? by : bx), c1 = fmaxf(along_x ? ay : ax, along_x ? by : bx), mid = (c0 + c1) * 0.5f;
	int cells = (int)lroundf(fabsf(to - from) / CE_GRID);
	if (cells < 2 || c1 - c0 < 2 * CE_GRID - 0.01f) {          /* (the cat does not fit a 0.5 m flight) */
		*why = tr("Drag from the bottom to the top: at least 1 m long and 1 m wide.");
		return 0;
	}
	struct cl_room all = { .floor = -12.0f, .height = CL_SKY_H + 15.0f };     /* (old-style stairs take the whole height) */
	if (along_x)
		ce_rect(&all, fminf(from, to), c0, fmaxf(from, to), c1);
	else
		ce_rect(&all, c0, fminf(from, to), c1, fmaxf(from, to));
	if (ce_overlaps(d, &all, -1)) {
		*why = tr("Rooms may touch, not lie on each other.");
		return 0;
	}
	float back = from - dir * 0.25f, ahead = to + dir * 0.25f;
	int low = ce_room_at(d, along_x ? back : mid, along_x ? mid : back), high = ce_room_at(d, along_x ? ahead : mid, along_x ? mid : ahead);
	float base = low >= 0 ? d->room[low].floor : 0.0f, rise = 0.3f;
	float diff = high >= 0 ? d->room[high].floor - base : 0.0f;
	int n;
	if (fabsf(diff) > CL_STEP) {                    /* between two levels: even steps */
		n = (int)ceilf(fabsf(diff) / 0.3f - 0.01f) - 1;
		n = n > cells ? cells : n;
		rise = diff / (float)(n + 1);
		if (fabsf(rise) > CL_STEP) {
			*why = tr("Too short for that height: drag it longer.");
			return 0;
		}
	} else {
		int most = (int)floorf((2.4f - base) / rise + 0.01f);      /* (the highest floor there is) */
		n = cells > 8 ? 8 : cells;
		n = n > most ? most : n;
	}
	if (n < 1 || d->rooms + n > CL_SECTORS) {
		*why = n < 1 ? tr("No higher than this: start lower.") : tr("No more rooms.");
		return 0;
	}
	for (int i = 0; i < n; i++) {
		float a = from + dir * CE_GRID * (float)(cells * i / n), b = from + dir * CE_GRID * (float)(cells * (i + 1) / n);
		struct cl_room r = { .height = 2.5f, .light = low >= 0 ? d->room[low].light : 0.7f, .style = CL_ST_STONE };
		r.floor = roundf((base + rise * (float)(i + 1)) * 10.0f) / 10.0f;
		if (along_x)
			ce_rect(&r, fminf(a, b), c0, fmaxf(a, b), c1);
		else
			ce_rect(&r, c0, fminf(a, b), c1, fmaxf(a, b));
		d->room[d->rooms++] = r;
	}
	return n;
}

static bool is_rect(const struct cl_room *r)
{
	return r->n == 4 && r->x[0] == r->x[3] && r->x[1] == r->x[2] && r->y[0] == r->y[1] && r->y[2] == r->y[3] && r->x[1] > r->x[0] && r->y[2] > r->y[0];
}

static bool outdoors(const struct cl_room *r)
{
	return r->style == CL_ST_GARDEN || r->style == CL_ST_PATH || r->style == CL_ST_WATER || r->style == CL_ST_LAND || CL_IS_ROAD(r->style) ||
	       r->style == CL_ST_FENCE || r->style == CL_ST_WALL;
}

bool ce_outdoors(const struct cl_room *r) { return outdoors(r); }

/* pieces of ground that make one rectangle are joined, up to 24 m: one very large piece would have too many neighbours */
static void merge_ground(struct cl_design *d)
{
	for (bool more = true; more;) {
		more = false;
		for (int i = 0; i < d->rooms; i++) {
			struct cl_room *a = &d->room[i];
			if (!outdoors(a) || a->kind != CL_PLAIN || !is_rect(a))
				continue;
			for (int j = i + 1; j < d->rooms; j++) {
				const struct cl_room *b = &d->room[j];
				if (b->style != a->style || b->kind != CL_PLAIN || !is_rect(b) || b->floor != a->floor || b->height != a->height || b->light != a->light || b->raw != a->raw ||
				    (a->raw && (b->wall != a->wall || b->floor_tex != a->floor_tex || b->ceil_tex != a->ceil_tex || b->key != a->key)))
					continue;
				bool across = b->y[0] == a->y[0] && b->y[2] == a->y[2] && (b->x[0] == a->x[1] || b->x[1] == a->x[0]);
				bool along = b->x[0] == a->x[0] && b->x[1] == a->x[1] && (b->y[0] == a->y[2] || b->y[2] == a->y[0]);
				float x0 = fminf(a->x[0], b->x[0]), x1 = fmaxf(a->x[1], b->x[1]), y0 = fminf(a->y[0], b->y[0]), y1 = fmaxf(a->y[2], b->y[2]);
				if ((!across && !along) || x1 - x0 > 24.0f || y1 - y0 > 24.0f)
					continue;
				ce_rect(a, x0, y0, x1, y1);
				memmove(&d->room[j], &d->room[j + 1], (size_t)(d->rooms - j - 1) * sizeof d->room[0]);
				d->rooms--;
				j--;
				more = true;
			}
		}
	}
}

int ce_deco_at(const struct cl_design *d, float x, float y)
{
	for (int i = d->decos - 1; i >= 0; i--)
		if (hypotf(d->deco[i].x - x, d->deco[i].y - y) < 0.5f)
			return i;
	return -1;
}

/* no tree stands where something is built or dug */
static void clear_decos(struct cl_design *d, float x0, float y0, float x1, float y1)
{
	int n = 0;
	for (int i = 0; i < d->decos; i++)
		if (d->deco[i].x < x0 - 0.3f || d->deco[i].x > x1 + 0.3f || d->deco[i].y < y0 - 0.3f || d->deco[i].y > y1 + 0.3f)
			d->deco[n++] = d->deco[i];
	d->decos = n;
}

bool ce_plant(struct cl_design *d, float x, float y, int kind)
{
	int at = ce_room_on(d, x, y, 0);
	if (at < 0 || d->decos >= CE_DECOS)
		return false;
	const struct cl_room *r = &d->room[at];
	if (!outdoors(r) || r->style == CL_ST_WATER || r->style == CL_ST_FENCE || r->kind != CL_PLAIN || r->floor != 0.0f)
		return false;
	float apart = kind == CL_DECO_BUSH ? 0.8f : 1.4f;
	for (int i = 0; i < d->decos; i++)
		if (hypotf(d->deco[i].x - x, d->deco[i].y - y) < apart)
			return false;
	d->deco[d->decos++] = (struct cl_deco){ .x = x, .y = y, .kind = kind };
	return true;
}

void ce_meadow(struct cl_design *d)
{
	memset(d, 0, sizeof *d);
	for (int j = 0; j < 3; j++)
		for (int i = 0; i < 3; i++) {
			struct cl_room *r = &d->room[d->rooms++];
			*r = (struct cl_room){ .height = CL_SKY_H, .light = 1.0f, .style = CL_ST_LAND };
			ce_rect(r, 95.0f + 20.0f * (float)i, 95.0f + 20.0f * (float)j, 115.0f + 20.0f * (float)i, 115.0f + 20.0f * (float)j);
		}
	d->start_x = 125.0f;
	d->start_y = 132.0f;
	d->start_yaw = -1.5708f;
	const char *why;
	ce_exit(d, 124.5f, 112.0f, 0, &why);
	static const float green[][3] = { { 117, 118, CL_DECO_TREE }, { 133, 120, CL_DECO_PINE }, { 119, 129, CL_DECO_BUSH }, { 134, 131, CL_DECO_TREE },
		                          { 112, 110, CL_DECO_PINE }, { 139, 109, CL_DECO_PINE } };
	for (int i = 0; i < (int)(sizeof green / sizeof green[0]); i++)
		ce_plant(d, green[i][0], green[i][1], (int)green[i][2]);
	d->foe[d->foes++] = (struct cl_foe_at){ .x = 126.0f, .y = 119.0f, .type = CL_F_MOUSE };
}

void ce_roof(struct cl_design *d, float x0, float y0, float x1, float y1, int storeys)
{
	if (d->roofs < CE_ROOFS)
		d->roof[d->roofs++] = (struct cl_roof_at){ x0, y0, x1, y1, CL_STOREY * (float)storeys - 0.1f };
}

bool ce_to_land(struct cl_design *d, int i)
{
	struct cl_room *r = &d->room[i];
	if (r->style != CL_ST_WATER && r->style != CL_ST_FENCE && !CL_IS_ROAD(r->style) && r->style != CL_ST_PATH && r->style != CL_ST_WALL)
		return false;
	r->style = CL_ST_LAND;
	r->floor = 0.0f;
	r->height = CL_SKY_H;
	merge_ground(d);
	return true;
}

static bool put(struct cl_design *d, float x0, float y0, float x1, float y1, float floor, float height, float light, int style)
{
	if (d->rooms >= CL_SECTORS)
		return false;
	struct cl_room r = { .floor = floor, .height = height, .light = light, .style = style };
	ce_rect(&r, x0, y0, x1, y1);
	d->room[d->rooms++] = r;
	return true;
}

/* Take the rectangle out of every room whose height reaches into lo .. hi: what is left of each comes back as up to four rooms. `may`: which kind
 * of rooms can be cut. *found: how many were. */
static bool cut(struct cl_design *d, float x0, float y0, float x1, float y1, float lo, float hi, bool (*may)(const struct cl_room *), int *found,
                const char **why)
{
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return false;
	}
	*was = *d;
	d->rooms = 0;
	*found = 0;
	bool ok = true;
	for (int i = 0; ok && i < was->rooms; i++) {
		const struct cl_room *r = &was->room[i];
		float a, b, c, e;
		ce_bounds(r, &a, &b, &c, &e);
		if (a >= x1 - 0.01f || c <= x0 + 0.01f || b >= y1 - 0.01f || e <= y0 + 0.01f || r->floor >= hi - 0.01f || ceiling_of(r) <= lo + 0.01f) {
			ok = d->rooms < CL_SECTORS;
			if (ok)
				d->room[d->rooms++] = *r;
			else
				*why = tr("No more rooms.");
			continue;
		}
		if (!is_rect(r) || r->kind != CL_PLAIN || (may && !may(r))) {
			*why = tr("Something is there that cannot be built over.");
			ok = false;
			break;
		}
		(*found)++;
		const float piece[4][4] = { { a, b, x0, e }, { x1, b, c, e }, { fmaxf(a, x0), b, fminf(c, x1), y0 }, { fmaxf(a, x0), y1, fminf(c, x1), e } };
		for (int k = 0; ok && k < 4; k++) {
			float w = piece[k][2] - piece[k][0], h = piece[k][3] - piece[k][1];
			if (w < 0.01f || h < 0.01f)
				continue;
			if (w < 0.25f || h < 0.25f) {
				*why = tr("Too near an edge: leave half a metre, or draw up to it.");
				ok = false;
			} else if (d->rooms >= CL_SECTORS) {
				*why = tr("No more rooms.");
				ok = false;
			} else {
				struct cl_room left = *r;               /* (with its textures, if it has its own) */
				ce_rect(&left, piece[k][0], piece[k][1], piece[k][2], piece[k][3]);
				d->room[d->rooms++] = left;
			}
		}
	}
	if (!ok)
		*d = *was;
	free(was);
	return ok;
}

#define WALL 0.3f
#define HOUSE_MIN 1.5f                  /* each way; what is that small is still a house to `ce_house_at` */

bool ce_house(struct cl_design *d, float x0, float y0, float x1, float y1, int storeys, int style, const char **why)
{
	if (x1 - x0 < HOUSE_MIN - 0.01f || y1 - y0 < HOUSE_MIN - 0.01f) {
		*why = tr("A house is at least 1.5 m each way.");
		return false;
	}
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return false;
	}
	*was = *d;
	int found;
	bool ok = cut(d, x0, y0, x1, y1, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, why);
	if (ok) {
		float top = CL_STOREY * (float)storeys - 0.1f, rest = CL_SKY_H - top;
		const float wall[4][4] = { { x0, y0, x1, y0 + WALL }, { x0, y1 - WALL, x1, y1 }, { x0, y0 + WALL, x0 + WALL, y1 - WALL },
		                           { x1 - WALL, y0 + WALL, x1, y1 - WALL } };
		for (int k = 0; ok && k < 4; k++)       /* a wall is what is only there over the roof */
			ok = put(d, wall[k][0], wall[k][1], wall[k][2], wall[k][3], top, rest, 1.0f, style);
		for (int s = 0; ok && s < storeys; s++)
			ok = put(d, x0 + WALL, y0 + WALL, x1 - WALL, y1 - WALL, CL_STOREY * (float)s, s ? 2.6f : 2.7f, 0.8f, style);
		ok = ok && put(d, x0 + WALL, y0 + WALL, x1 - WALL, y1 - WALL, top, rest, 1.0f, style);
		if (ok)
			clear_decos(d, x0, y0, x1, y1);
		float mid = roundf((x0 + x1)) * 0.5f;
		float half = fminf(0.75f, (x1 - x0) * 0.5f - WALL);       /* (a narrow house: as wide as it is inside) */
		if (half < 0.75f)
			mid = roundf((x0 + x1) * 10.0f) * 0.05f;
		ok = ok && put(d, mid - half, y1 - WALL, mid + half, y1, 0.0f, 2.2f, 0.9f, style);
		if (ok)
			d->room[d->rooms - 1].kind = CL_DOOR;
		if (!ok) {
			*why = tr("No more rooms.");
			*d = *was;
		}
	}
	free(was);
	return ok;
}

bool ce_ground(struct cl_design *d, float x0, float y0, float x1, float y1, int style, const char **why)
{
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return false;
	}
	*was = *d;
	int found;
	float z = style == CL_ST_WATER ? CL_WATER_Z : style == CL_ST_FENCE ? CL_FENCE_Z : style == CL_ST_WALL ? CL_WALL_Z : 0.0f;
	bool ok = cut(d, x0, y0, x1, y1, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, why);
	if (ok && !put(d, x0, y0, x1, y1, z, CL_SKY_H - z, 1.0f, style)) {
		*why = tr("No more rooms.");
		ok = false;
	}
	if (!ok)
		*d = *was;
	else {
		if (style != CL_ST_LAND && style != CL_ST_GARDEN && !CL_IS_ROAD(style) && style != CL_ST_PATH)
			clear_decos(d, x0, y0, x1, y1);
		if (CL_IS_ROAD(style) || style == CL_ST_PATH)
			clear_decos(d, x0, y0, x1, y1);
		merge_ground(d);
	}
	free(was);
	return ok;
}

/* Out of doors the way out is a stone gate: the Exit between two posts, and a lintel over all three. What is only there from GATE_Z up is solid
 * below: the posts. */
#define GATE_Z 2.6f
#define POST 0.25f

/* is room `i` the lintel of a gate? the Exit under it, -1 */
static int gate_exit(const struct cl_design *d, int i)
{
	const struct cl_room *r = &d->room[i];
	if (r->kind != CL_PLAIN || r->style != CL_ST_STONE || fabsf(r->floor - GATE_Z) > 0.01f || !is_rect(r))
		return -1;
	for (int k = 0; k < d->rooms; k++)
		if (d->room[k].kind == CL_EXIT && is_rect(&d->room[k]) && d->room[k].floor == 0.0f && d->room[k].x[0] == r->x[0] + POST &&
		    d->room[k].y[0] == r->y[0])
			return k;
	return -1;
}

bool ce_gate_delete(struct cl_design *d, int i)
{
	int top = gate_exit(d, i) >= 0 ? i : -1;
	for (int k = 0; top < 0 && k < d->rooms; k++)
		if (gate_exit(d, k) == i)
			top = k;
	if (top < 0)
		return false;
	int way = gate_exit(d, top);
	float x0 = d->room[top].x[0], y0 = d->room[top].y[0], x1 = d->room[top].x[1], y1 = d->room[top].y[2];
	ce_room_delete(d, top > way ? top : way);
	ce_room_delete(d, top > way ? way : top);
	if (put(d, x0, y0, x1, y1, 0.0f, CL_SKY_H, 1.0f, CL_ST_LAND))
		merge_ground(d);
	return true;
}

int ce_exit(struct cl_design *d, float x, float y, int storey, const char **why)
{
	float x0 = roundf((x - 0.75f) / CE_GRID) * CE_GRID, y0 = roundf((y - 0.75f) / CE_GRID) * CE_GRID, x1 = x0 + 1.5f, y1 = y0 + 1.5f;
	int in = ce_inside(d, x0, y0, x1, y1, storey, CL_EXIT, why);
	if (in != -2) {
		if (in >= 0)
			d->room[in].style = CL_ST_COAL;         /* (a black floor shows it) */
		return in;
	}
	x1 = x0 + 2.0f, y1 = y0 + 1.0f;
	int at = ce_room_on(d, x, y, storey);
	if (storey || (at >= 0 && !outdoors(&d->room[at]))) {
		*why = tr("Put the Exit on the land or on a house's floor.");
		return -1;
	}
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return -1;
	}
	*was = *d;
	int found, made = -1;
	if (cut(d, x0, y0, x1, y1, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, why) && d->rooms + 1 < CL_SECTORS) {
		struct cl_room top = { .floor = GATE_Z, .height = CL_SKY_H - GATE_Z, .light = 1.0f, .style = CL_ST_STONE };
		struct cl_room r = { .height = GATE_Z - 0.3f, .light = 1.0f, .style = CL_ST_STONE, .kind = CL_EXIT };
		ce_rect(&top, x0, y0, x1, y1);
		ce_rect(&r, x0 + POST, y0, x1 - POST, y1);
		d->room[d->rooms++] = top;
		made = d->rooms;
		d->room[d->rooms++] = r;
		clear_decos(d, x0, y0, x1, y1);
	} else
		*d = *was;
	free(was);
	return made;
}

/* the house wall at (x, y) over storey base `base`: its index, -1 none; *along_x: it runs west to east */
static int wall_at(const struct cl_design *d, float x, float y, float base, bool *along_x)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		float a, b, c, e;
		ce_bounds(r, &a, &b, &c, &e);
		*along_x = c - a >= e - b;
		float thick = *along_x ? e - b : c - a;
		/* (a wall: thin, and only there above this storey) */
		if (is_rect(r) && thick <= 0.45f && r->floor >= base + 2.5f && x >= a - 0.2f && x <= c + 0.2f && y >= b - 0.2f && y <= e + 0.2f)
			return i;
	}
	return -1;
}

/* an opening `wide` metres in wall `w`, its middle as near to `at` (along the wall) as the wall's ends let it: false, the wall is too short */
static bool in_wall(const struct cl_design *d, int w, bool along_x, float at, float wide, struct cl_room *o)
{
	float a, b, c, e;
	ce_bounds(&d->room[w], &a, &b, &c, &e);
	float lo = (along_x ? a : b) + 0.3f, hi = (along_x ? c : e) - 0.3f - wide;
	if (hi < lo - 0.001f)
		return false;
	float from = roundf(at * 10.0f) / 10.0f - wide * 0.5f;
	from = from < lo ? lo : from > hi ? hi : from;
	if (along_x)
		ce_rect(o, from, b, from + wide, e);
	else
		ce_rect(o, a, from, c, from + wide);
	return true;
}

/* is an opening in a house's rounded corner? */
static bool in_round(const struct cl_design *d, const struct cl_room *o)
{
	float a, b, c, e;
	ce_bounds(o, &a, &b, &c, &e);
	for (int i = 0; i < d->rounds; i++) {
		const struct cl_round_at *g = &d->round[i];
		/* (near the corner's spot both ways: the square the arc takes) */
		if (g->storey == 0 && a < g->x + g->radius - 0.01f && c > g->x - g->radius + 0.01f && b < g->y + g->radius - 0.01f && e > g->y - g->radius + 0.01f)
			return true;
	}
	return false;
}

static float within_f(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }
static float tenth(float v) { return roundf(v * 10.0f) / 10.0f; }

void ce_window_fit(float *wide, float *sill, float *high)
{
	*wide = tenth(within_f(*wide, CE_WIN_NARROW, CE_WIN_WIDE));
	*sill = tenth(within_f(*sill, 0.0f, CE_WIN_TOP - CE_WIN_LOW));
	*high = tenth(within_f(*high, CE_WIN_LOW, CE_WIN_TOP - *sill));
}

int ce_opening(struct cl_design *d, float x, float y, int storey, bool door, float wide, float sill, float high, const char **why)
{
	float base = CL_STOREY * (float)storey;
	if (storey < 0) {
		*why = tr("There are no house walls under the ground.");
		return -1;
	}
	bool along_x;
	int w = wall_at(d, x, y, base, &along_x);
	if (w < 0) {
		*why = tr("Click on the wall of a house.");
		return -1;
	}
	if (door) {
		wide = 1.5f;
		sill = 0.0f;
		high = 2.2f;
	} else
		ce_window_fit(&wide, &sill, &high);
	struct cl_room o = { .floor = base + sill, .height = high, .light = 0.9f, .style = d->room[w].style, .kind = door ? CL_DOOR : CL_WINDOW };
	if (!in_wall(d, w, along_x, along_x ? x : y, wide, &o)) {
		*why = tr("That wall is too short.");
		return -1;
	}
	if (in_round(d, &o)) {
		*why = tr("The corner is round there.");
		return -1;
	}
	if (d->rooms >= CL_SECTORS || ce_overlaps(d, &o, -1)) {
		*why = d->rooms >= CL_SECTORS ? tr("No more rooms.") : tr("Something is in the wall there already.");
		return -1;
	}
	d->room[d->rooms] = o;
	return d->rooms++;
}

void ce_window_size(const struct cl_room *r, float *wide, float *sill, float *high)
{
	float a, b, c, e;
	ce_bounds(r, &a, &b, &c, &e);
	*wide = fmaxf(c - a, e - b);
	*sill = r->floor - CL_STOREY * floorf((r->floor + 0.05f) / CL_STOREY);
	*high = r->height;
}

bool ce_window_set(struct cl_design *d, int i, float x, float y, float wide, float sill, float high, const char **why)
{
	const struct cl_room *r = &d->room[i];
	float a, b, c, e, base = CL_STOREY * floorf((r->floor + 0.05f) / CL_STOREY);
	ce_bounds(r, &a, &b, &c, &e);
	bool along_x;
	int w = wall_at(d, (a + c) * 0.5f, (b + e) * 0.5f, base, &along_x);
	if (w < 0) {
		*why = tr("That window is in no house wall.");
		return false;
	}
	ce_window_fit(&wide, &sill, &high);
	struct cl_room o = *r;
	o.floor = base + sill;
	o.height = high;
	if (!in_wall(d, w, along_x, isnan(x) || isnan(y) ? (along_x ? a + c : b + e) * 0.5f : along_x ? x : y, wide, &o)) {
		*why = tr("The wall is too short for that.");
		return false;
	}
	if (in_round(d, &o)) {
		*why = tr("The corner is round there.");
		return false;
	}
	if (ce_overlaps(d, &o, i)) {
		*why = tr("Something else is in the wall there.");
		return false;
	}
	d->room[i] = o;
	return true;
}

bool ce_balcony(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why)
{
	if (storey < 1) {
		*why = tr("A balcony is upstairs: go up a storey first.");
		return false;
	}
	if (x1 - x0 < 1.0f || y1 - y0 < 1.0f) {
		*why = tr("A balcony is at least 1 m each way.");
		return false;
	}
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return false;
	}
	*was = *d;
	int found;
	bool ok = cut(d, x0, y0, x1, y1, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, why);
	if (ok && !found) {
		*why = tr("A balcony hangs over the yard.");
		ok = false;
		*d = *was;
	}
	if (ok) {
		float base = CL_STOREY * (float)storey;
		/* a side against a house needs no rail: something starts there, just outside */
		bool rail[4];
		const float out[4][2] = { { x0 - 0.1f, (y0 + y1) * 0.5f }, { x1 + 0.1f, (y0 + y1) * 0.5f }, { (x0 + x1) * 0.5f, y0 - 0.1f }, { (x0 + x1) * 0.5f, y1 + 0.1f } };
		for (int k = 0; k < 4; k++) {
			int at = ce_room_at(d, out[k][0], out[k][1]);
			rail[k] = at >= 0 && outdoors(&d->room[at]);
		}
		float ix0 = x0 + (rail[0] ? 0.25f : 0), ix1 = x1 - (rail[1] ? 0.25f : 0), iy0 = y0 + (rail[2] ? 0.25f : 0), iy1 = y1 - (rail[3] ? 0.25f : 0);
		const float strip[4][4] = { { x0, iy0, ix0, iy1 }, { ix1, iy0, x1, iy1 }, { x0, y0, x1, iy0 }, { x0, iy1, x1, y1 } };
		ok = put(d, ix0, iy0, ix1, iy1, 0.0f, base - 0.3f, 0.8f, CL_ST_GARDEN) && put(d, ix0, iy0, ix1, iy1, base, CL_SKY_H - base, 1.0f, CL_ST_DECK);
		for (int k = 0; ok && k < 4; k++)
			if (rail[k])
				ok = put(d, strip[k][0], strip[k][1], strip[k][2], strip[k][3], 0.0f, base - 0.3f, 0.8f, CL_ST_GARDEN) &&
				     put(d, strip[k][0], strip[k][1], strip[k][2], strip[k][3], base + 0.9f, CL_SKY_H - base - 0.9f, 1.0f, CL_ST_DECK);
		/* (under it is no sky) */
		if (!ok) {
			*why = tr("No more rooms.");
			*d = *was;
		}
	}
	free(was);
	return ok;
}

int ce_house_stairs(struct cl_design *d, float ax, float ay, float bx, float by, int storey, const char **why)
{
	bool along_x = fabsf(bx - ax) >= fabsf(by - ay);
	float from = along_x ? ax : ay, to = along_x ? bx : by;
	float c0 = fminf(along_x ? ay : ax, along_x ? by : bx), c1 = fmaxf(along_x ? ay : ax, along_x ? by : bx);
	if (fabsf(to - from) < 3.0f - 0.01f || c1 - c0 < 1.0f - 0.01f) {
		*why = tr("Stairs to the next floor: at least 3 m long and 1 m wide.");
		return 0;
	}
	float x0 = along_x ? fminf(from, to) : c0, x1 = along_x ? fmaxf(from, to) : c1;
	float y0 = along_x ? c0 : fminf(from, to), y1 = along_x ? c1 : fmaxf(from, to);
	float base = CL_STOREY * (float)storey;
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return 0;
	}
	*was = *d;
	int found, steps = 0;
	int above = ce_room_on(d, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, storey + 1);
	bool hatch = above >= 0 && outdoors(&d->room[above]);
	float top = hatch ? CL_SKY_H : base + CL_STOREY + 2.6f;
	if (cut(d, x0, y0, x1, y1, base, base + CL_STOREY + 2.6f, NULL, &found, why)) {
		steps = found >= 2 ? 8 : 0;
		if (!steps)
			*why = tr("Stairs go inside a house that has a floor above.");
		for (int i = 0; i < steps; i++) {
			float a = from + (to - from) * (float)i / 8.0f, b = from + (to - from) * (float)(i + 1) / 8.0f;
			float floor = base + CL_STOREY / 8.0f * (float)(i + 1);
			if (!put(d, along_x ? fminf(a, b) : c0, along_x ? c0 : fminf(a, b), along_x ? fmaxf(a, b) : c1, along_x ? c1 : fmaxf(a, b), floor,
			         top - floor, 0.75f, hatch ? CL_ST_PATH : CL_ST_HOUSE)) {
				*why = tr("No more rooms.");
				steps = 0;
			}
		}
		if (!steps)
			*d = *was;
	}
	free(was);
	return steps;
}

/* the floor of a house (or of any room) at (x, y) on a storey: a plain rectangle with a ceiling */
static int floor_at_storey(const struct cl_design *d, float x, float y, int storey)
{
	float base = CL_STOREY * (float)storey;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		if (is_rect(r) && r->kind == CL_PLAIN && !outdoors(r) && fabsf(r->floor - base) < 0.05f && r->height >= 2.0f && ceiling_of(r) < CL_SKY_MIN &&
		    x > r->x[0] && x < r->x[1] && y > r->y[0] && y < r->y[2])
			return i;
	}
	return -1;
}

static bool within_floor(const struct cl_design *d, float x0, float y0, float x1, float y1, int storey)
{
	const float at[5][2] = { { x0 + 0.02f, y0 + 0.02f }, { x1 - 0.02f, y0 + 0.02f }, { x0 + 0.02f, y1 - 0.02f }, { x1 - 0.02f, y1 - 0.02f },
	                         { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f } };
	for (int k = 0; k < 5; k++)
		if (floor_at_storey(d, at[k][0], at[k][1], storey) < 0)
			return false;
	return true;
}

/* A house's floor starts where its wall ends, off the grid: an end drawn within half a metre of it, either side, goes to it. A thin strip keeps
 * its thickness, only its ends move. */
static void to_walls(const struct cl_design *d, float *x0, float *y0, float *x1, float *y1, int storey)
{
	float w = *x1 - *x0, h = *y1 - *y0, cx = *x0 + w * 0.5f, cy = *y0 + h * 0.5f;
	float *edge[4] = { x0, y0, x1, y1 };
	for (int k = 0; k < 4; k++) {
		bool x = !(k & 1);
		if (x ? w <= 0.51f && h > w : h <= 0.51f && w > h)
			continue;
		float in = k < 2 ? 0.55f : -0.55f;
		int at = floor_at_storey(d, x ? *edge[k] + in : cx, x ? cy : *edge[k] + in, storey);
		if (at < 0)
			continue;
		float wall = x ? d->room[at].x[k < 2 ? 0 : 1] : d->room[at].y[k < 2 ? 0 : 2];
		if (fabsf(*edge[k] - wall) <= 0.51f)
			*edge[k] = wall;
	}
}

/* A room, a door or a lift drawn inside a house: it is cut out of the floor there. A thin door drawn across is a wall with a door in it.
 * The new room's index; -1: cannot (*why); -2: not inside one, the caller draws it as usual. */
int ce_inside(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, int kind, const char **why)
{
	to_walls(d, &x0, &y0, &x1, &y1, storey);
	if (x1 - x0 < 0.25f || y1 - y0 < 0.25f || !within_floor(d, x0, y0, x1, y1, storey))
		return -2;
	const struct cl_room floor = d->room[floor_at_storey(d, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, storey)];
	int lo = storey, hi = storey;
	if (kind == CL_LIFT) {
		while (within_floor(d, x0, y0, x1, y1, lo - 1))
			lo--;
		while (within_floor(d, x0, y0, x1, y1, hi + 1))
			hi++;
		if (lo == hi) {
			*why = tr("A lift goes in a house with two floors or more.");
			return -1;
		}
		if (x1 - x0 < 1.5f - 0.01f || y1 - y0 < 1.5f - 0.01f) {
			*why = tr("A lift is at least 1.5 m each way.");
			return -1;
		}
	}
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return -1;
	}
	*was = *d;
	int found, made = -1;
	float from = CL_STOREY * (float)lo;
	if (cut(d, x0, y0, x1, y1, from + 0.05f, CL_STOREY * (float)hi + 2.5f, NULL, &found, why)) {
		struct cl_room r = { .floor = from, .height = floor.height, .light = floor.light, .style = floor.style, .kind = kind };
		float a = x0, b = y0, c = x1, e = y1;
		bool across_x = x1 - x0 > y1 - y0;
		float thick = across_x ? y1 - y0 : x1 - x0, len = across_x ? x1 - x0 : y1 - y0;
		if (kind == CL_DOOR) {
			r.height = 2.2f;
			if (thick <= 0.51f && len > 2.1f) {     /* (the rest of the strip stays solid: a wall) */
				float mid = (across_x ? x0 + x1 : y0 + y1) * 0.5f;
				if (across_x)
					a = mid - 0.75f, c = mid + 0.75f;
				else
					b = mid - 0.75f, e = mid + 0.75f;
			}
		} else if (kind == CL_LIFT) {
			r.height = 2.4f;
			r.top = CL_STOREY * (float)hi;
			r.style = CL_ST_METAL;
		}
		ce_rect(&r, a, b, c, e);
		if (d->rooms >= CL_SECTORS || ce_overlaps(d, &r, -1)) {
			*why = d->rooms >= CL_SECTORS ? tr("No more rooms.") : tr("Something is in the way there.");
			*d = *was;
		} else {
			made = d->rooms;
			d->room[d->rooms++] = r;
		}
	}
	free(was);
	return made;
}

bool ce_wall(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why)
{
	bool along_x = x1 - x0 >= y1 - y0;
	if ((along_x ? x1 - x0 : y1 - y0) < 1.0f - 0.01f) {
		*why = tr("Drag along the wall: at least a metre.");
		return false;
	}
	if (along_x && (y1 - y0 < 0.25f || y1 - y0 > 0.5f))
		y1 = y0 + 0.5f;
	if (!along_x && (x1 - x0 < 0.25f || x1 - x0 > 0.5f))
		x1 = x0 + 0.5f;
	float base = CL_STOREY * (float)storey;
	float a = x0, b = y0, c = x1, e = y1;
	to_walls(d, &a, &b, &c, &e, storey);
	if (within_floor(d, a, b, c, e, storey)) {
		int found;
		return cut(d, a, b, c, e, base + 0.05f, base + 2.5f, NULL, &found, why);
	}
	int at = ce_room_on(d, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, storey);
	if (storey || (at >= 0 && !outdoors(&d->room[at]))) {
		*why = tr("A wall goes on the land, or across a house's floor from side to side.");
		return false;
	}
	return ce_ground(d, x0, y0, x1, y1, CL_ST_WALL, why);
}

void ce_room_delete(struct cl_design *d, int i)
{
	if (i < 0 || i >= d->rooms)
		return;
	int n = 0;
	for (int k = 0; k < d->items; k++)
		if (ce_room_z(d, d->item[k].x, d->item[k].y, d->item[k].z) != i)
			d->item[n++] = d->item[k];
	d->items = n;
	n = 0;
	for (int k = 0; k < d->foes; k++)
		if (ce_room_z(d, d->foe[k].x, d->foe[k].y, d->foe[k].z) != i)
			d->foe[n++] = d->foe[k];
	d->foes = n;
	memmove(&d->room[i], &d->room[i + 1], (size_t)(d->rooms - i - 1) * sizeof d->room[0]);
	d->rooms--;
}

/* ---- the file -------------------------------------------------------------------------------------------------------- */

/* ---- a cellar, and a house as a whole --------------------------------------------------------------------------------- */

#define STAIR_WIDE 1.0f

/* may stairs that fill this rectangle come up into storey `s`: a house's floor all over it, or the open land */
static bool can_come_up(const struct cl_design *d, float x0, float y0, float x1, float y1, int s)
{
	if (within_floor(d, x0, y0, x1, y1, s))
		return true;
	if (s != 0)
		return false;
	const float at[5][2] = { { x0 + 0.02f, y0 + 0.02f }, { x1 - 0.02f, y0 + 0.02f }, { x0 + 0.02f, y1 - 0.02f }, { x1 - 0.02f, y1 - 0.02f },
	                         { (x0 + x1) * 0.5f, (y0 + y1) * 0.5f } };
	for (int k = 0; k < 5; k++) {
		int i = ce_room_on(d, at[k][0], at[k][1], 0);
		if (i < 0 || !outdoors(&d->room[i]) || d->room[i].style == CL_ST_WATER || d->room[i].style == CL_ST_FENCE || d->room[i].style == CL_ST_WALL)
			return false;
	}
	return true;
}

int ce_cellar(struct cl_design *d, float x0, float y0, float x1, float y1, int storey, const char **why)
{
	int at = storey >= 0 ? -1 : storey;
	float base = CL_STOREY * (float)at, w = x1 - x0, h = y1 - y0;
	bool along_x = w >= h;
	float len = along_x ? w : h, wide = along_x ? h : w;
	if (len < 4.5f - 0.01f || wide < 2.0f - 0.01f) {
		*why = tr("A cellar is at least 4.5 m by 2 m: its stairs need the room.");
		return -1;
	}
	struct cl_room room = { .floor = base, .height = 2.6f, .light = 0.6f, .style = CL_ST_BRICK };
	ce_rect(&room, x0, y0, x1, y1);
	if (d->rooms >= CL_SECTORS || ce_overlaps(d, &room, -1)) {
		*why = d->rooms >= CL_SECTORS ? tr("No more rooms.") : tr("Something is under there already.");
		return -1;
	}
	/* the flight: along the longer side, a metre to stand at its foot and half a metre at its head, as near a wall as there is floor above */
	float run = fminf(4.0f, len - 1.5f);
	float lo = along_x ? x0 : y0, side = along_x ? y0 : x0, far = along_x ? y1 : x1;
	bool found = false;
	float from = 0, to = 0, c0 = 0;
	for (float c = side; !found && c <= far - STAIR_WIDE + 0.01f; c += CE_GRID)
		for (float s = 0; !found && s <= len - 1.5f - run + 0.01f; s += CE_GRID)
			for (int back = 0; !found && back < 2; back++) {
				float a = lo + s + (back ? 0.5f : 1.0f), b = a + run;
				float u = back ? a - 0.5f : a, v = back ? b : b + 0.5f;         /* (with the step off at the head) */
				found = can_come_up(d, along_x ? u : c, along_x ? c : u, along_x ? v : c + STAIR_WIDE, along_x ? c + STAIR_WIDE : v, at + 1);
				if (found) {
					from = back ? b : a;
					to = back ? a : b;
					c0 = c;
				}
			}
	if (!found) {
		*why = at < -1 ? tr("Dig the cellar above it first: the stairs have nowhere to come up.") : tr("The stairs have nowhere to come up: keep clear of walls and water.");
		return -1;
	}
	struct cl_design *was = malloc(sizeof *was);
	if (!was) {
		*why = tr("Out of memory.");
		return -1;
	}
	*was = *d;
	d->room[d->rooms++] = room;
	int n = ce_house_stairs(d, along_x ? from : c0, along_x ? c0 : from, along_x ? to : c0 + STAIR_WIDE, along_x ? c0 + STAIR_WIDE : to, at, why);
	int made = -1;
	if (n)
		made = d->rooms - 1;
	else
		*d = *was;
	free(was);
	return made;
}

/* a house's north or south wall: the whole width, WALL thick, there only over its top floor */
static bool wall_strip(const struct cl_room *r)
{
	float over = (r->floor + 0.1f) / CL_STOREY;
	return is_rect(r) && r->kind == CL_PLAIN && r->floor > 1.0f && fabsf(over - roundf(over)) < 0.01f && ceiling_of(r) >= CL_SKY_MIN &&
	       fabsf(r->y[2] - r->y[0] - WALL) < 0.01f && r->x[1] - r->x[0] >= HOUSE_MIN - 0.01f && !outdoors(r);
}

bool ce_house_at(const struct cl_design *d, float x, float y, float *x0, float *y0, float *x1, float *y1)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *n = &d->room[i];
		if (!wall_strip(n) || x < n->x[0] || x > n->x[1] || y < n->y[0])
			continue;
		const struct cl_room *s = NULL;         /* (the nearest one south of it of the same width: its other side) */
		for (int k = 0; k < d->rooms; k++) {
			const struct cl_room *o = &d->room[k];
			if (k != i && wall_strip(o) && fabsf(o->x[0] - n->x[0]) < 0.01f && fabsf(o->x[1] - n->x[1]) < 0.01f && fabsf(o->floor - n->floor) < 0.01f &&
			    o->y[2] >= n->y[0] + HOUSE_MIN - 0.01f && (!s || o->y[2] < s->y[2]))
				s = o;
		}
		if (s && y <= s->y[2]) {
			*x0 = n->x[0];
			*y0 = n->y[0];
			*x1 = n->x[1];
			*y1 = s->y[2];
			return true;
		}
	}
	return false;
}

int ce_house_parts(const struct cl_design *d, float x, float y, float part[][4], int most)
{
	int parts = 1;
	if (most < 1 || !ce_house_at(d, x, y, &part[0][0], &part[0][1], &part[0][2], &part[0][3]))
		return 0;
	/* its balconies: decks against it, or against such a deck */
	for (bool more = true; more;) {
		more = false;
		for (int i = 0; i < d->rooms && parts < most; i++) {
			const struct cl_room *r = &d->room[i];
			if (r->style != CL_ST_DECK || !is_rect(r))
				continue;
			bool in = false, touches = false;
			for (int k = 0; k < parts; k++) {
				in |= r->x[0] >= part[k][0] - 0.01f && r->x[1] <= part[k][2] + 0.01f && r->y[0] >= part[k][1] - 0.01f && r->y[2] <= part[k][3] + 0.01f;
				touches |= r->x[0] <= part[k][2] + 0.01f && r->x[1] >= part[k][0] - 0.01f && r->y[0] <= part[k][3] + 0.01f && r->y[2] >= part[k][1] - 0.01f;
			}
			if (!in && touches) {
				part[parts][0] = r->x[0];
				part[parts][1] = r->y[0];
				part[parts][2] = r->x[1];
				part[parts][3] = r->y[2];
				parts++;
				more = true;
			}
		}
	}
	return parts;
}

bool ce_house_delete(struct cl_design *d, float x, float y)
{
	float part[32][4];
	int parts = ce_house_parts(d, x, y, part, 32);
	if (!parts)
		return false;
	for (int k = d->turns - 1; k >= 0; k--)         /* (it no longer stands turned) */
		for (int i = 0; i < parts; i++)
			if (d->turn[k].x >= part[i][0] && d->turn[k].x <= part[i][2] && d->turn[k].y >= part[i][1] && d->turn[k].y <= part[i][3]) {
				d->turn[k] = d->turn[--d->turns];
				break;
			}
	float hx0 = part[0][0], hy0 = part[0][1], hx1 = part[0][2], hy1 = part[0][3];
	for (int i = d->pieces - 1; i >= 0; i--) {             /* its furniture */
		float a, b, c, e;
		ce_piece_box(&d->piece[i], &a, &b, &c, &e);
		if (d->piece[i].z > -0.1f && a >= hx0 - 0.01f && c <= hx1 + 0.01f && b >= hy0 - 0.01f && e <= hy1 + 0.01f)
			ce_piece_delete(d, i);
	}
	bool dug = false;                                       /* a cellar under it */
	struct { float a, b, c, e, floor; } step[64];
	int steps = 0;
	for (int i = d->rooms - 1; i >= 0; i--) {
		const struct cl_room *r = &d->room[i];
		float a, b, c, e;
		ce_bounds(r, &a, &b, &c, &e);
		bool in = false;
		for (int k = 0; k < parts; k++)
			in |= a >= part[k][0] - 0.01f && c <= part[k][2] + 0.01f && b >= part[k][1] - 0.01f && e <= part[k][3] + 0.01f;
		if (!in)
			continue;
		if (ceiling_of(r) <= 0.01f) {
			dug = true;
			continue;
		}
		if (r->floor < -0.01f && steps < 64) {          /* (a step up from the cellar: the cellar's floor again) */
			step[steps].a = a, step[steps].b = b, step[steps].c = c, step[steps].e = e, step[steps].floor = r->floor;
			steps++;
		}
		ce_room_delete(d, i);
	}
	for (int k = 0; k < steps && dug; k++) {
		struct cl_room r = { .floor = CL_STOREY * floorf(step[k].floor / CL_STOREY), .height = 2.6f, .light = 0.6f, .style = CL_ST_BRICK };
		ce_rect(&r, step[k].a, step[k].b, step[k].c, step[k].e);
		if (d->rooms < CL_SECTORS && !ce_overlaps(d, &r, -1))
			d->room[d->rooms++] = r;
	}
	for (int k = 0; k < parts; k++) {
		struct cl_room r = { .height = CL_SKY_H, .light = 1.0f, .style = CL_ST_LAND };
		ce_rect(&r, part[k][0], part[k][1], part[k][2], part[k][3]);
		if (d->rooms < CL_SECTORS && !ce_overlaps(d, &r, -1))
			d->room[d->rooms++] = r;
	}
	merge_ground(d);
	int n = 0;
	for (int k = 0; k < d->roofs; k++) {
		const struct cl_roof_at *g = &d->roof[k];
		if (fabsf(g->x0 - hx0) > 0.01f || fabsf(g->y0 - hy0) > 0.01f || fabsf(g->x1 - hx1) > 0.01f || fabsf(g->y1 - hy1) > 0.01f)
			d->roof[n++] = *g;
	}
	d->roofs = n;
	return true;
}

/* ---- a house's rounded corner: its wall follows an arc, the floors inside end at it, outside is ground ----------------------- */

/* the house that has (x, y) as an outside corner: its box, and which way from the corner is in */
static bool house_corner(const struct cl_design *d, float x, float y, float *box, float *sx, float *sy)
{
	for (int q = 0; q < 4; q++) {
		float ix = q == 1 || q == 2 ? -1.0f : 1.0f, iy = q >= 2 ? -1.0f : 1.0f;
		if (ce_house_at(d, x + 0.15f * ix, y + 0.15f * iy, &box[0], &box[1], &box[2], &box[3]) && fabsf((ix > 0 ? box[0] : box[2]) - x) < 0.05f &&
		    fabsf((iy > 0 ? box[1] : box[3]) - y) < 0.05f) {
			*sx = ix;
			*sy = iy;
			return true;
		}
	}
	return false;
}

/* does a corner of this radius fit: only plain square floors and walls in its square (no door, window or lift), no balcony */
static bool house_fits(const struct cl_design *d, const float *box, float x, float y, float sx, float sy, float k)
{
	if (k > fminf(box[2] - box[0], box[3] - box[1]) * 0.5f + 0.001f)
		return false;
	float x0 = fminf(x, x + sx * k), x1 = fmaxf(x, x + sx * k), y0 = fminf(y, y + sy * k), y1 = fmaxf(y, y + sy * k);
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		float a, b, c, e;
		ce_bounds(r, &a, &b, &c, &e);
		if (ceiling_of(r) <= 0.01f)
			continue;                       /* (a cellar under it) */
		if (r->style == CL_ST_DECK && a <= x1 + 0.01f && c >= x0 - 0.01f && b <= y1 + 0.01f && e >= y0 - 0.01f)
			return false;
		if (a >= x1 - 0.01f || c <= x0 + 0.01f || b >= y1 - 0.01f || e <= y0 + 0.01f)
			continue;
		if (!is_rect(r) || r->kind != CL_PLAIN)
			return false;
	}
	return true;
}

static bool house_round_shape(const struct cl_design *d, float x, float y, float radius, struct ce_round_shape *s)
{
	float box[4], sx, sy;
	if (!house_corner(d, x, y, box, &sx, &sy))
		return false;
	float k = fminf(radius, CE_RADIUS_MAX);
	while (k >= 0.5f - 0.001f && !house_fits(d, box, x, y, sx, sy, k))
		k -= 0.25f;
	if (k < 0.5f - 0.001f)
		return false;
	*s = (struct ce_round_shape){ .x = x, .y = y, .radius = k, .cx = x + k * sx, .cy = y + k * sy, .inner = -1, .outer = -1, .house = true };
	for (int i = 0; i <= CE_ARC; i++) {
		float t = 1.5707963f * (float)i / (float)CE_ARC;
		s->ax[i] = i == 0 ? s->cx : i == CE_ARC ? x : s->cx - k * sx * sinf(t);
		s->ay[i] = i == 0 ? y : i == CE_ARC ? s->cy : s->cy - k * sy * cosf(t);
	}
	return true;
}

/* what of polygon (px, py) is left of the line a -> b on the side of (cx, cy) */
static int clip(float *px, float *py, int n, float ax, float ay, float bx, float by, float cx, float cy)
{
	float nx = ay - by, ny = bx - ax;
	if (nx * (cx - ax) + ny * (cy - ay) < 0)
		nx = -nx, ny = -ny;
	float ox[CL_ROOM_CORNERS + 2], oy[CL_ROOM_CORNERS + 2];
	int m = 0;
	for (int i = 0; i < n && m < CL_ROOM_CORNERS; i++) {
		int j = (i + 1) % n;
		float u = nx * (px[i] - ax) + ny * (py[i] - ay), v = nx * (px[j] - ax) + ny * (py[j] - ay);
		if (u >= -0.0001f)
			ox[m] = px[i], oy[m++] = py[i];
		if ((u > 0.0001f && v < -0.0001f) || (u < -0.0001f && v > 0.0001f)) {
			ox[m] = px[i] + (px[j] - px[i]) * u / (u - v);
			oy[m++] = py[i] + (py[j] - py[i]) * u / (u - v);
		}
	}
	int k = 0;
	for (int i = 0; i < m; i++)             /* (no two corners in one spot) */
		if (!k || hypotf(ox[i] - px[k - 1], oy[i] - py[k - 1]) > 0.002f)
			px[k] = ox[i], py[k++] = oy[i];
	if (k > 1 && hypotf(px[0] - px[k - 1], py[0] - py[k - 1]) <= 0.002f)
		k--;
	return k;
}

static bool add(struct cl_design *d, struct cl_room r, int n, const float *x, const float *y)
{
	if (d->rooms >= CL_SECTORS)
		return false;
	r.n = n;
	for (int i = 0; i < n; i++)
		r.x[i] = x[i], r.y[i] = y[i];
	d->room[d->rooms++] = r;
	return true;
}

/* clipping gives two rooms the "same" corner a hair apart, and the map would see a wall between them: it is one spot */
static void weld(float *x, float *y, int n, float (*spot)[2], int *spots, int most)
{
	for (int i = 0; i < n; i++) {
		int k = 0;
		while (k < *spots && hypotf(spot[k][0] - x[i], spot[k][1] - y[i]) > 0.002f)
			k++;
		if (k < *spots)
			x[i] = spot[k][0], y[i] = spot[k][1];
		else if (*spots < most)
			spot[*spots][0] = x[i], spot[(*spots)++][1] = y[i];
	}
}

static bool house_round_apply(struct cl_design *d, const struct ce_round_shape *s)
{
	float sx = s->cx > s->x ? 1.0f : -1.0f, sy = s->cy > s->y ? 1.0f : -1.0f;
	float x0 = fminf(s->x, s->cx), x1 = fmaxf(s->x, s->cx), y0 = fminf(s->y, s->cy), y1 = fmaxf(s->y, s->cy);
	struct cl_design *was = malloc(sizeof *was);
	if (!was)
		return false;
	*was = *d;
	/* what is outside, before anything is cut */
	int out = ce_room_on(d, s->x - 0.1f * sx, s->y - 0.1f * sy, 0);
	struct cl_room ground = { .height = CL_SKY_H, .light = 1.0f, .style = CL_ST_LAND };
	if (out >= 0 && outdoors(&d->room[out]) && d->room[out].style != CL_ST_DECK)
		ground = d->room[out];
	struct cl_room wall = { 0 };
	int found;
	const char *why = "";
	bool ok = cut(d, x0, y0, x1, y1, 0.0f, CL_SKY_H + 3.0f, NULL, &found, &why);
	float r = s->radius - WALL, ix[CE_ARC + 1], iy[CE_ARC + 1];     /* the wall's inner face */
	for (int i = 0; i <= CE_ARC; i++) {
		float t = 1.5707963f * (float)i / (float)CE_ARC;
		ix[i] = i == 0 ? s->cx : i == CE_ARC ? s->x + WALL * sx : s->cx - r * sx * sinf(t);
		iy[i] = i == 0 ? s->y + WALL * sy : i == CE_ARC ? s->cy : s->cy - r * sy * cosf(t);
	}
	float spot[256][2];
	int spots = 0;
	weld(ix, iy, CE_ARC + 1, spot, &spots, 256);
	for (int i = 0; ok && i < was->rooms; i++) {
		const struct cl_room *o = &was->room[i];
		float a, b, c, e;
		ce_bounds(o, &a, &b, &c, &e);
		float u0 = fmaxf(a, x0), v0 = fmaxf(b, y0), u1 = fminf(c, x1), v1 = fminf(e, y1);
		if (ceiling_of(o) <= 0.01f || u1 - u0 < 0.01f || v1 - v0 < 0.01f)
			continue;
		/* (a wall: along an outside face of the house, no deeper than a wall) */
		if (fabsf((sy > 0 ? v1 : v0) - s->y) <= WALL + 0.01f || fabsf((sx > 0 ? u1 : u0) - s->x) <= WALL + 0.01f) {
			wall = *o;
			continue;
		}
		float px[CL_ROOM_CORNERS + 2] = { u0, u1, u1, u0 }, py[CL_ROOM_CORNERS + 2] = { v0, v0, v1, v1 };
		int n = 4;
		for (int k = 0; k < CE_ARC && n >= 3; k++)
			n = clip(px, py, n, ix[k], iy[k], ix[k + 1], iy[k + 1], s->cx, s->cy);
		weld(px, py, n, spot, &spots, 256);
		if (n >= 3)
			ok = add(d, *o, n, px, py);
	}
	ok = ok && wall.n;
	for (int i = 0; ok && i < CE_ARC; i++) {
		const float qx[4] = { s->ax[i], s->ax[i + 1], ix[i + 1], ix[i] }, qy[4] = { s->ay[i], s->ay[i + 1], iy[i + 1], iy[i] };
		const float tx[3] = { s->x, s->ax[i], s->ax[i + 1] }, ty[3] = { s->y, s->ay[i], s->ay[i + 1] };
		ok = add(d, wall, 4, qx, qy) && add(d, ground, 3, tx, ty);
	}
	if (!ok)
		*d = *was;
	free(was);
	return ok;
}

static float stroke_far(const struct cl_stroke *s, float x, float y);

/* ---- bridges ----------------------------------------------------------------------------------------------------------- */

#define DECK_Z 0.8f             /* the deck over the land */
#define RAMP_LONG 3.6f          /* up to it at each end, in steps a cat does not notice */
#define RAMP_STEPS 7
#define RAIL_WIDE 0.15f
#define RAIL_HIGH 0.55f         /* over the deck: more than a step */
#define SLAB 0.15f              /* the deck's thickness, over water */

/* the rectangle of the bridge from a to b metres along it and s to t across it (0 the middle) */
static void part_of(const struct cl_bridge_at *g, float a, float b, float s, float t, float *x, float *y)
{
	float len = hypotf(g->x1 - g->x0, g->y1 - g->y0), ux = (g->x1 - g->x0) / len, uy = (g->y1 - g->y0) / len;
	const float along[4] = { a, b, b, a }, across[4] = { s, s, t, t };
	for (int i = 0; i < 4; i++) {
		x[i] = g->x0 + ux * along[i] - uy * across[i];
		y[i] = g->y0 + uy * along[i] + ux * across[i];
	}
}

void ce_bridge_corners(const struct cl_bridge_at *g, float *x, float *y)
{
	part_of(g, 0, hypotf(g->x1 - g->x0, g->y1 - g->y0), -0.5f * g->width, 0.5f * g->width, x, y);
}

int ce_bridge_at(const struct cl_design *d, float x, float y)
{
	for (int i = d->bridges - 1; i >= 0; i--) {
		const struct cl_bridge_at *g = &d->bridge[i];
		float len = hypotf(g->x1 - g->x0, g->y1 - g->y0), ux = (g->x1 - g->x0) / len, uy = (g->y1 - g->y0) / len;
		float along = (x - g->x0) * ux + (y - g->y0) * uy, across = (y - g->y0) * ux - (x - g->x0) * uy;
		if (along >= 0 && along <= len && fabsf(across) <= 0.5f * g->width)
			return i;
	}
	return -1;
}

void ce_bridge_delete(struct cl_design *d, int i)
{
	if (i >= 0 && i < d->bridges)
		memmove(&d->bridge[i], &d->bridge[i + 1], (size_t)(--d->bridges - i) * sizeof d->bridge[0]);
}

static float poly_area(const float *x, const float *y, int n)
{
	float a = 0;
	for (int i = 1; i + 1 < n; i++)         /* (from its first corner: far out on the map the products would eat a small area) */
		a += (x[i] - x[0]) * (y[i + 1] - y[0]) - (x[i + 1] - x[0]) * (y[i] - y[0]);
	return 0.5f * fabsf(a);
}

/* (px, py) cut to the side of the quad's edge `e` that the quad is on (`out`: the other side) */
static int beyond(float *px, float *py, int n, const float *qx, const float *qy, int e, bool out)
{
	int f = (e + 1) % 4;
	float cx = 0.25f * (qx[0] + qx[1] + qx[2] + qx[3]), cy = 0.25f * (qy[0] + qy[1] + qy[2] + qy[3]);
	if (out)
		cx = qx[e] + qx[f] - cx, cy = qy[e] + qy[f] - cy;
	return clip(px, py, n, qx[e], qy[e], qx[f], qy[f], cx, cy);
}

#define SPOTS 1024

/* one piece of ground under the bridge, (px, py): its deck, ramps and rails */
static bool span(struct cl_design *d, const struct cl_bridge_at *g, const struct cl_room *ground, const float *px, const float *py, int n,
                 float (*spot)[2], int *spots)
{
	static const int tex[CL_ST_PLANK_ROAD + 1] = { [CL_ST_ROAD] = CL_TEX_DIRT, [CL_ST_COBBLE_ROAD] = CL_TEX_COBBLE, [CL_ST_GRAVEL_ROAD] = CL_TEX_GRAVEL,
		[CL_ST_SAND_ROAD] = CL_TEX_SAND, [CL_ST_STONE_ROAD] = CL_TEX_STONE, [CL_ST_BRICK_ROAD] = CL_TEX_BRICK, [CL_ST_PLANK_ROAD] = CL_TEX_PLANK };
	float len = hypotf(g->x1 - g->x0, g->y1 - g->y0), ramp = fminf(RAMP_LONG, 0.5f * (len - 0.5f)), half = 0.5f * g->width;
	int middle = (int)fmaxf(1.0f, ceilf((len - 2 * ramp) / 3.0f)), parts = 2 * RAMP_STEPS + middle;
	int face = CL_TEX_OPEN | (tex[g->style] + 1) << 8;
	bool wet = ground->floor < -0.1f;
	for (int j = 0; j < parts; j++) {
		float a, b, z, rise = 0;        /* (rise: metres a metre along the bridge; z the height at the piece's middle) */
		if (j < RAMP_STEPS) {
			a = ramp * (float)j / RAMP_STEPS, b = ramp * (float)(j + 1) / RAMP_STEPS, z = DECK_Z * ((float)j + 0.5f) / RAMP_STEPS;
			rise = DECK_Z / ramp;
		} else if (j < RAMP_STEPS + middle) {
			float each = (len - 2 * ramp) / (float)middle;
			a = ramp + each * (float)(j - RAMP_STEPS), b = a + each, z = DECK_Z;
		} else {
			int k = parts - 1 - j;          /* (counted from the far end) */
			a = len - ramp * (float)(k + 1) / RAMP_STEPS, b = len - ramp * (float)k / RAMP_STEPS, z = DECK_Z * ((float)k + 0.5f) / RAMP_STEPS;
			rise = -DECK_Z / ramp;
		}
		for (int k = 0; k < 3; k++) {
			float qx[4], qy[4], x[CL_ROOM_CORNERS + 2], y[CL_ROOM_CORNERS + 2];
			part_of(g, a, b, k == 0 ? -half : k == 1 ? -half + RAIL_WIDE : half - RAIL_WIDE, k == 0 ? -half + RAIL_WIDE : k == 1 ? half - RAIL_WIDE : half, qx, qy);
			memcpy(x, px, (size_t)n * sizeof *x);
			memcpy(y, py, (size_t)n * sizeof *y);
			int m = n;
			for (int e = 0; e < 4 && m >= 3; e++)
				m = beyond(x, y, m, qx, qy, e, false);
			if (m < 3 || poly_area(x, y, m) < 2e-6f)
				continue;
			weld(x, y, m, spot, spots, SPOTS);
			float top = k == 1 ? z : z + RAIL_HIGH;
			struct cl_room r = { .floor = top, .height = CL_SKY_H - top, .light = 1.0f, .style = g->style, .raw = true, .wall = face,
				             .floor_tex = tex[g->style], .ceil_tex = CL_TEX_SKY };
			float ux = (g->x1 - g->x0) / len, uy = (g->y1 - g->y0) / len;
			r.slope_x = rise * ux, r.slope_y = rise * uy;
			r.mid_x = g->x0 + ux * 0.5f * (a + b), r.mid_y = g->y0 + uy * 0.5f * (a + b);
			if (!add(d, r, m, x, y))
				return false;
			if (wet) {
				r.floor = ground->floor;
				r.height = z - SLAB - ground->floor;
				r.light = 0.55f;
				r.style = CL_ST_WATER;
				r.floor_tex = CL_TEX_WATER;
				r.ceil_tex = CL_TEX_PLANK;
				r.wall = CL_TEX_DIRT | (tex[g->style] + 1) << 8;     /* (earth under the ramps) */
				r.slope_x = r.slope_y = 0;
				if (!add(d, r, m, x, y))
					return false;
			}
		}
	}
	return true;
}

/* The room `o` without what of it is under the four corners q: what stays is added to d. The part under them into x, y, its corners (0: they do
 * not meet, and nothing is added). */
static int without(struct cl_design *d, const struct cl_room *o, const float *qx, const float *qy, float *x, float *y, float (*spot)[2],
                   int *spots, bool *ok)
{
	memcpy(x, o->x, (size_t)o->n * sizeof *x);
	memcpy(y, o->y, (size_t)o->n * sizeof *y);
	int n = o->n;
	for (int e = 0; e < 4 && n >= 3; e++)
		n = beyond(x, y, n, qx, qy, e, false);
	if (n < 3 || poly_area(x, y, n) < 2e-6f)
		return 0;
	float ix[CL_ROOM_CORNERS + 2], iy[CL_ROOM_CORNERS + 2];
	memcpy(ix, o->x, (size_t)o->n * sizeof *ix);
	memcpy(iy, o->y, (size_t)o->n * sizeof *iy);
	int in = o->n;
	for (int e = 0; *ok && e < 4 && in >= 3; e++) {
		float ox[CL_ROOM_CORNERS + 2], oy[CL_ROOM_CORNERS + 2];
		memcpy(ox, ix, (size_t)in * sizeof *ox);
		memcpy(oy, iy, (size_t)in * sizeof *oy);
		int out = beyond(ox, oy, in, qx, qy, e, true);
		if (out >= 3 && poly_area(ox, oy, out) >= 2e-6f) {
			weld(ox, oy, out, spot, spots, SPOTS);
			*ok = add(d, *o, out, ox, oy);
		}
		in = beyond(ix, iy, in, qx, qy, e, false);
	}
	weld(x, y, n, spot, spots, SPOTS);
	return n;
}

bool ce_bridge_apply(struct cl_design *d)
{
	if (!d->bridges)
		return true;
	float (*spot)[2] = malloc(SPOTS * sizeof *spot);
	if (!spot)
		return false;
	bool ok = true;
	for (int k = 0; ok && k < d->bridges; k++) {
		const struct cl_bridge_at g = d->bridge[k];
		float qx[4], qy[4];
		ce_bridge_corners(&g, qx, qy);
		int spots = 0, had = d->rooms;
		for (int i = 0; ok && i < had; i++) {
			const struct cl_room o = d->room[i];
			if (o.kind != CL_PLAIN || o.floor > 0.01f || o.n < 3 || !(o.raw ? o.ceil_tex == CL_TEX_SKY : outdoors(&o)) || o.style == CL_ST_DECK)
				continue;
			float x[CL_ROOM_CORNERS + 2], y[CL_ROOM_CORNERS + 2];
			int n = without(d, &o, qx, qy, x, y, spot, &spots, &ok);
			if (!n)
				continue;
			ok = ok && span(d, &g, &o, x, y, n, spot, &spots);
			d->room[i].n = 0;
		}
		int m = 0;
		for (int i = 0; i < d->rooms; i++)
			if (d->room[i].n)
				d->room[m++] = d->room[i];
		d->rooms = m;
	}
	int n = 0;
	for (int i = 0; i < d->decos; i++)
		if (ce_bridge_at(d, d->deco[i].x, d->deco[i].y) < 0)
			d->deco[n++] = d->deco[i];
	d->decos = n;
	free(spot);
	return ok;
}

/* is there only ground and water under it, and no other bridge? */
static bool bridge_clear(const struct cl_design *d, const struct cl_bridge_at *g)
{
	float len = hypotf(g->x1 - g->x0, g->y1 - g->y0), ux = (g->x1 - g->x0) / len, uy = (g->y1 - g->y0) / len;
	for (float a = 0.05f; a < len; a += 0.4f)
		for (int k = -1; k <= 1; k++) {
			float c = (float)k * (0.5f * g->width - 0.05f), x = g->x0 + ux * a - uy * c, y = g->y0 + uy * a + ux * c;
			int at = ce_room_on(d, x, y, 0);
			const struct cl_room *r = at >= 0 ? &d->room[at] : NULL;
			if (!r || !outdoors(r) || r->floor > 0.01f || r->style == CL_ST_DECK || ce_bridge_at(d, x, y) >= 0)
				return false;
		}
	return true;
}

bool ce_bridge_add(struct cl_design *d, const struct cl_bridge_at *g, const char **why)
{
	if (hypotf(g->x1 - g->x0, g->y1 - g->y0) < 3.0f) {
		*why = tr("A bridge is 3 m or longer.");
		return false;
	}
	if (d->bridges >= CE_BRIDGES) {
		*why = tr("No more bridges.");
		return false;
	}
	if (!bridge_clear(d, g)) {
		*why = tr("A bridge goes over land and water: something is in the way.");
		return false;
	}
	d->bridge[d->bridges++] = *g;
	struct cl_design *c = malloc(sizeof *c);
	bool ok = c != NULL;
	if (ok) {
		*c = *d;
		ce_round_apply(c);
		ce_path_bridges(c);
		ok = ce_stroke_apply(c) && ce_bridge_apply(c);
		free(c);
	}
	if (!ok) {
		d->bridges--;
		*why = tr("Too much drawn for one level.");
	}
	return ok;
}

/* drawn water at (x, y), or (`rooms`) a room of water */
static bool wet_at(const struct cl_design *d, float x, float y, bool rooms)
{
	for (int i = 0; i < d->strokes; i++)
		if (d->stroke[i].style == CL_ST_WATER && stroke_far(&d->stroke[i], x, y) < 0)
			return true;
	int at = rooms ? ce_room_on(d, x, y, 0) : -1;
	return at >= 0 && d->room[at].style == CL_ST_WATER;
}

/* the point `s` metres along the line */
static void along_line(const float *x, const float *y, int n, float s, float *px, float *py)
{
	for (int i = 0; i + 1 < n; i++) {
		float len = hypotf(x[i + 1] - x[i], y[i + 1] - y[i]);
		if (s <= len || i + 2 == n) {
			float t = len > 0 ? fminf(1.0f, fmaxf(0.0f, s / len)) : 0;
			*px = x[i] + (x[i + 1] - x[i]) * t;
			*py = y[i] + (y[i + 1] - y[i]) * t;
			return;
		}
		s -= len;
	}
	*px = x[0], *py = y[0];
}

/* a bridge over every stretch of water that the line goes into from the land and comes out of */
static void line_bridges(struct cl_design *d, const float *x, const float *y, int n, float width, int style, bool rooms)
{
	float total = 0;
	for (int i = 0; i + 1 < n; i++)
		total += hypotf(x[i + 1] - x[i], y[i + 1] - y[i]);
	const float step = 0.2f;
	float from = -1, to = -1;
	bool dry_before = false;
	for (float s = 0; s <= total + 2.5f; s += step) {
		float px, py;
		along_line(x, y, n, fminf(s, total), &px, &py);
		bool wet = s <= total && wet_at(d, px, py, rooms);
		if (wet) {
			if (from < 0 && dry_before)
				from = s;
			if (from >= 0)
				to = s;
			continue;
		}
		if (from >= 0 && s - to > 2.0f) {       /* (dry for long enough: an islet does not end it) */
			if (to < total - step) {
				float ax, ay, bx, by;
				along_line(x, y, n, from, &ax, &ay);
				along_line(x, y, n, to + step, &bx, &by);
				float len = hypotf(bx - ax, by - ay);
				static const float bank[4] = { 3.9f, 2.6f, 1.6f, 0.8f };      /* the ramps, shorter where there is little room */
				for (int k = 0; len > 0.05f && k < 4 && d->bridges < CE_BRIDGES; k++) {
					float ux = (bx - ax) / len, uy = (by - ay) / len;
					const struct cl_bridge_at g = { ax - ux * bank[k], ay - uy * bank[k], bx + ux * bank[k], by + uy * bank[k],
					                                fminf(fmaxf(width, 1.5f), CE_WIDTH_MAX), style };
					if (len + 2 * bank[k] >= 3.0f && bridge_clear(d, &g)) {
						d->bridge[d->bridges++] = g;
						break;
					}
				}
			}
			from = -1;
		}
		if (from < 0)
			dry_before = s <= total;
	}
}

/* the room of water on the ground at (x, y), NULL */
static const struct cl_room *water_at(const struct cl_design *d, float x, float y)
{
	int at = ce_room_on(d, x, y, 0);
	return at >= 0 && d->room[at].style == CL_ST_WATER ? &d->room[at] : NULL;
}

/* A path's rectangle that was laid across a river (the water cut away for it, water on both its sides): water under it again, and a bridge. */
static void causeways(struct cl_design *d)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room r = d->room[i];
		if (!CL_IS_ROAD(r.style) || r.kind != CL_PLAIN || r.floor != 0.0f || !is_rect(&r))
			continue;
		float a, b, c, e;
		ce_bounds(&r, &a, &b, &c, &e);
		bool wide = c - a >= e - b;
		float from = wide ? a : b, to = wide ? c : e, side0 = wide ? b : a, side1 = wide ? e : c, mid = 0.5f * (side0 + side1);
		float lo = 1e9f, hi = -1e9f;
		const struct cl_room *water = NULL;
		for (float s = from + 0.125f; s < to; s += 0.25f) {
			const struct cl_room *p = wide ? water_at(d, s, side0 - 0.25f) : water_at(d, side0 - 0.25f, s);
			const struct cl_room *q = wide ? water_at(d, s, side1 + 0.25f) : water_at(d, side1 + 0.25f, s);
			if (p && q) {
				water = p;
				lo = fminf(lo, s - 0.125f);
				hi = fmaxf(hi, s + 0.125f);
			} else if (water) {
				break;                  /* (the first stretch; what is beyond is a room of its own after the cut) */
			}
		}
		if (!water || d->rooms + 2 > CL_SECTORS || d->bridges >= CE_BRIDGES)
			continue;
		static const float bank[4] = { 3.9f, 2.6f, 1.6f, 0.8f };
		struct cl_bridge_at g = { .width = fminf(fmaxf(side1 - side0, 1.5f), CE_WIDTH_MAX), .style = r.style };
		bool fits = false;
		for (int k = 0; !fits && k < 4; k++) {
			g.x0 = wide ? lo - bank[k] : mid, g.y0 = wide ? mid : lo - bank[k];
			g.x1 = wide ? hi + bank[k] : mid, g.y1 = wide ? mid : hi + bank[k];
			fits = hi - lo + 2 * bank[k] >= 3.0f && bridge_clear(d, &g);
		}
		if (!fits)
			continue;
		struct cl_room under = *water;
		ce_rect(&under, wide ? lo : a, wide ? b : lo, wide ? hi : c, wide ? e : hi);
		int n = 0;
		struct cl_room part[2] = { r, r };
		if (lo - from > 0.01f)
			ce_rect(&part[n++], a, b, wide ? lo : c, wide ? e : lo);
		if (to - hi > 0.01f)
			ce_rect(&part[n++], wide ? hi : a, wide ? b : hi, c, e);
		d->room[i] = under;
		for (int k = 0; k < n; k++)
			d->room[d->rooms++] = part[k];
		d->bridge[d->bridges++] = g;
	}
}

void ce_path_bridges(struct cl_design *d)
{
	causeways(d);
	for (int i = 0; i < d->strokes; i++) {
		const struct cl_stroke *s = &d->stroke[i];
		if (CL_IS_ROAD(s->style) && !s->lake && s->n >= 2)
			line_bridges(d, s->x, s->y, s->n, s->width, s->style, true);
	}
	for (int i = 0; d->strokes && i < d->rooms; i++) {      /* a path's rectangle: along its longer side */
		const struct cl_room *r = &d->room[i];
		if (!CL_IS_ROAD(r->style) || r->kind != CL_PLAIN || r->floor != 0.0f || !is_rect(r) || !outdoors(r))
			continue;
		float a, b, c, e;
		ce_bounds(r, &a, &b, &c, &e);
		bool wide = c - a >= e - b;
		const float x[2] = { wide ? a + 0.1f : 0.5f * (a + c), wide ? c - 0.1f : 0.5f * (a + c) };
		const float y[2] = { wide ? 0.5f * (b + e) : b + 0.1f, wide ? 0.5f * (b + e) : e - 0.1f };
		line_bridges(d, x, y, 2, wide ? e - b : c - a, r->style, false);
	}
}

/* ---- furniture and the buildings to clean ------------------------------------------------------------------------------ */

static const float k_piece_wide[CL_P_N] = { 2.1f, 2.0f, 2.0f, 2.0f, 1.2f, 1.8f, 0.9f, 1.4f, 0.45f, 0.4f, 0.7f, 1.4f, 1.8f, 0.45f, 1.2f };
static const float k_piece_deep[CL_P_N] = { 1.3f, 0.9f, 0.9f, 0.9f, 0.5f, 0.4f, 0.75f, 0.8f, 0.45f, 0.4f, 0.7f, 0.5f, 0.8f, 0.65f, 0.6f };

void ce_piece_box(const struct cl_piece_at *p, float *x0, float *y0, float *x1, float *y1)
{
	float in = p->dir == CL_DIR_SOUTH || p->dir == CL_DIR_EAST ? 1.0f : -1.0f, far = p->wall + in * k_piece_deep[p->kind];
	float a = p->a, b = fminf(p->b, p->a + k_piece_wide[p->kind]);
	bool turned = p->dir >= CL_DIR_EAST;
	*x0 = turned ? fminf(p->wall, far) : a;
	*x1 = turned ? fmaxf(p->wall, far) : b;
	*y0 = turned ? a : fminf(p->wall, far);
	*y1 = turned ? b : fmaxf(p->wall, far);
}

/* a floor indoors at height z under (x, y): somewhere furniture can stand */
static bool floor_at(const struct cl_design *d, float x, float y, float z)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		if (r->kind == CL_PLAIN && fabsf(r->floor - z) < 0.01f && is_rect(r) && x > r->x[0] - 0.001f && x < r->x[1] + 0.001f && y > r->y[0] - 0.001f &&
		    y < r->y[2] + 0.001f && ceiling_of(r) < CL_SKY_MIN && (r->raw ? r->ceil_tex != CL_TEX_SKY && r->floor_tex != CL_TEX_SILL : !outdoors(r)))
			return true;
	}
	return false;
}

bool ce_piece_on(const struct cl_design *d, const struct cl_piece_at *p, int storey)
{
	float x0, y0, x1, y1;
	ce_piece_box(p, &x0, &y0, &x1, &y1);
	int at = ce_room_on(d, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, storey);
	return at >= 0 && fabsf(d->room[at].floor - p->z) < 0.01f;
}

int ce_piece_at(const struct cl_design *d, float x, float y, int storey)
{
	for (int i = d->pieces - 1; i >= 0; i--) {
		float x0, y0, x1, y1;
		ce_piece_box(&d->piece[i], &x0, &y0, &x1, &y1);
		if (x >= x0 && x <= x1 && y >= y0 && y <= y1 && ce_piece_on(d, &d->piece[i], storey))
			return i;
	}
	return -1;
}

/* may `p` stand as it is: all of it on the floor indoors, nothing else there. NULL: yes */
static const char *piece_bad(const struct cl_design *d, const struct cl_piece_at *p)
{
	float x0, y0, x1, y1;
	ce_piece_box(p, &x0, &y0, &x1, &y1);
	int nx = (int)ceilf((x1 - x0) / 0.1f), ny = (int)ceilf((y1 - y0) / 0.1f);
	for (int j = 0; j <= ny; j++)
		for (int i = 0; i <= nx; i++)
			if (!floor_at(d, x0 + 0.05f + (x1 - x0 - 0.1f) * (float)i / (float)nx, y0 + 0.05f + (y1 - y0 - 0.1f) * (float)j / (float)ny, p->z))
				return tr("There is no room for it there.");
	for (int i = 0; i < d->pieces; i++) {
		float u0, v0, u1, v1;
		ce_piece_box(&d->piece[i], &u0, &v0, &u1, &v1);
		if (&d->piece[i] != p && fabsf(d->piece[i].z - p->z) < 0.01f && u0 < x1 - 0.02f && u1 > x0 + 0.02f && v0 < y1 - 0.02f && v1 > y0 + 0.02f)
			return tr("Something stands there already.");
	}
	return NULL;
}

/* a piece of `kind` facing `dir` with its middle at (x, y), whether there is a wall behind it or not */
static struct cl_piece_at piece_round(int kind, int dir, float x, float y, float z)
{
	bool turned = dir >= CL_DIR_EAST;
	float in = dir == CL_DIR_SOUTH || dir == CL_DIR_EAST ? 1.0f : -1.0f, wide = k_piece_wide[kind];
	float a = roundf(((turned ? y : x) - wide * 0.5f) * 20.0f) / 20.0f;
	float wall = roundf(((turned ? x : y) - in * k_piece_deep[kind] * 0.5f) * 20.0f) / 20.0f;
	return (struct cl_piece_at){ kind, dir, a, roundf((a + wide) * 20.0f) / 20.0f, wall, z };
}

/* against the wall nearest to (x, y), its back to it: false when there is none close by, or it does not fit there */
static bool piece_by_wall(const struct cl_design *d, int kind, float x, float y, float z, struct cl_piece_at *p)
{
	/* the nearest wall: where the floor ends, each of the four ways */
	static const float way[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };    /* (in the order of CL_DIR_*) */
	int dir = -1;
	float near = k_piece_deep[kind] * 0.5f + 0.35f;
	for (int k = 0; k < 4; k++) {
		float t = 0;
		while (t < near && floor_at(d, x + way[k][0] * (t + 0.05f), y + way[k][1] * (t + 0.05f), z))
			t += 0.05f;
		if (t < near) {
			near = t;
			dir = k;
		}
	}
	if (dir < 0)
		return false;
	bool turned = dir >= CL_DIR_EAST;
	float wall = roundf(((turned ? x : y) + (turned ? way[dir][0] : way[dir][1]) * near) * 20.0f) / 20.0f;
	float in = dir == CL_DIR_SOUTH || dir == CL_DIR_EAST ? 1.0f : -1.0f, c = turned ? y : x, off = wall + in * 0.1f;
	/* how far the wall goes on, both ways */
	float lo = 0, hi = 0, wide = k_piece_wide[kind];
	while (lo < wide && floor_at(d, turned ? off : c - lo - 0.05f, turned ? c - lo - 0.05f : off, z))
		lo += 0.05f;
	while (hi < wide && floor_at(d, turned ? off : c + hi + 0.05f, turned ? c + hi + 0.05f : off, z))
		hi += 0.05f;
	float len = fminf(wide, lo + hi), a = fminf(fmaxf(c - len * 0.5f, c - lo), c + hi - len);
	a = roundf(a * 20.0f) / 20.0f;
	*p = (struct cl_piece_at){ kind, dir, a, roundf((a + len) * 20.0f) / 20.0f, wall, z };
	float deep = k_piece_deep[kind] - 0.05f;
	return len >= fminf(0.6f, wide) - 0.01f && floor_at(d, turned ? wall + in * deep : a + len * 0.5f, turned ? a + len * 0.5f : wall + in * deep, z);
}

bool ce_piece_place(struct cl_design *d, int kind, float x, float y, int storey, int face, const char **why)
{
	int at = ce_room_on(d, x, y, storey);
	float z = at >= 0 ? d->room[at].floor : 0.0f;
	if (at < 0 || !floor_at(d, x, y, z)) {
		*why = tr("Furniture stands on a floor indoors.");
		return false;
	}
	if (d->pieces >= CE_PIECES) {
		*why = tr("No more furniture.");
		return false;
	}
	struct cl_piece_at p;
	const char *bad = tr("There is no room for it there.");
	if (piece_by_wall(d, kind, x, y, z, &p))
		bad = piece_bad(d, &p);
	if (bad) {              /* (out in the room, facing as asked) */
		p = piece_round(kind, face, x, y, z);
		bad = piece_bad(d, &p);
	}
	if (bad) {
		*why = bad;
		return false;
	}
	d->piece[d->pieces++] = p;
	return true;
}

/* a quarter round where it stands; moved off a wall by as little as that takes */
bool ce_piece_turn(struct cl_design *d, int i, const char **why)
{
	static const int next[4] = { CL_DIR_WEST, CL_DIR_EAST, CL_DIR_SOUTH, CL_DIR_NORTH };   /* (south, west, north, east) */
	static const float way[4][2] = { { 0, -1 }, { 0, 1 }, { -1, 0 }, { 1, 0 } };
	if (i < 0 || i >= d->pieces)
		return false;
	struct cl_piece_at *p = &d->piece[i], was = *p;
	float x0, y0, x1, y1;
	ce_piece_box(p, &x0, &y0, &x1, &y1);
	for (int step = 0; step <= 24; step++)
		for (int k = 0; k < (step ? 4 : 1); k++) {
			*p = piece_round(was.kind, next[was.dir], (x0 + x1) * 0.5f + way[k][0] * 0.05f * (float)step,
			                 (y0 + y1) * 0.5f + way[k][1] * 0.05f * (float)step, was.z);
			if (!piece_bad(d, p))
				return true;
		}
	*p = was;
	*why = tr("There is no room to turn it.");
	return false;
}

void ce_piece_delete(struct cl_design *d, int i)
{
	if (i >= 0 && i < d->pieces)
		memmove(&d->piece[i], &d->piece[i + 1], (size_t)(--d->pieces - i) * sizeof d->piece[0]);
}

bool ce_site_add(struct cl_design *d, float x0, float y0, float x1, float y1, const char **why)
{
	if (d->sites >= CL_SITES) {
		*why = tr("No more buildings to clean.");
		return false;
	}
	int in = 0;
	for (int i = 0; i < d->foes; i++) {
		struct cl_foe_at *f = &d->foe[i];
		if (!f->group && f->x >= x0 && f->x <= x1 && f->y >= y0 && f->y <= y1) {
			f->group = d->sites + 1;
			in++;
		}
	}
	if (!in) {
		*why = tr("There are no enemies there (or they are another building's).");
		return false;
	}
	struct cl_site *s = &d->site[d->sites];
	*s = (struct cl_site){ .x = (x0 + x1) * 0.5f, .y = (y0 + y1) * 0.5f };
	snprintf(s->name, sizeof s->name, tr("Building %d"), ++d->sites);
	return true;
}

void ce_site_delete(struct cl_design *d, int i)
{
	if (i < 0 || i >= d->sites)
		return;
	for (int k = 0; k < d->foes; k++)
		if (d->foe[k].group == i + 1)
			d->foe[k].group = 0;
		else if (d->foe[k].group > i + 1)
			d->foe[k].group--;
	memmove(&d->site[i], &d->site[i + 1], (size_t)(--d->sites - i) * sizeof d->site[0]);
}

/* ---- rounded corners --------------------------------------------------------------------------------------------------- */

static bool same_ground(const struct cl_design *d, int a, int b)
{
	if (a < 0 || b < 0)
		return a < 0 && b < 0;
	const struct cl_room *p = &d->room[a], *q = &d->room[b];
	return p->style == q->style && p->kind == q->kind && fabsf(p->floor - q->floor) < 0.01f && fabsf(p->height - q->height) < 0.01f;
}

static bool may_round(const struct cl_design *d, int i, int storey)
{
	if (i < 0 || d->room[i].kind != CL_PLAIN)
		return false;
	const struct cl_room *r = &d->room[i];
	if (r->style == CL_ST_WATER || CL_IS_ROAD(r->style) || r->style == CL_ST_PATH)
		return true;
	if (outdoors(r) || ceiling_of(r) >= CL_SKY_MIN)
		return false;
	float a, b, c, e, x0, y0, x1, y1;
	ce_bounds(r, &a, &b, &c, &e);
	return storey < 0 || !ce_house_at(d, (a + c) * 0.5f, (b + e) * 0.5f, &x0, &y0, &x1, &y1);
}

bool ce_round_shape(const struct cl_design *d, float x, float y, int storey, float radius, struct ce_round_shape *s)
{
	if (storey >= 0 && house_round_shape(d, x, y, radius, s))
		return true;
	s->house = false;
	static const int sx[4] = { 1, -1, -1, 1 }, sy[4] = { 1, 1, -1, -1 };
	int at[4];
	for (int q = 0; q < 4; q++)
		at[q] = ce_room_on(d, x + 0.05f * (float)sx[q], y + 0.05f * (float)sy[q], storey);
	/* the corner's inside: the quarter that is unlike both beside it; better one whose two sides are alike */
	int best = -1;
	for (int q = 0; q < 4; q++) {
		int l = at[(q + 1) % 4], r = at[(q + 3) % 4];
		if (same_ground(d, at[q], l) || same_ground(d, at[q], r))
			continue;
		if (best < 0 || same_ground(d, l, r))
			best = q;
	}
	if (best < 0)
		return false;
	int l = at[(best + 1) % 4], r = at[(best + 3) % 4], across = at[(best + 2) % 4];
	s->inner = at[best];
	s->outer = same_ground(d, l, r) ? l : across >= 0 ? across : l >= 0 ? l : r;
	if (!may_round(d, s->inner, storey) && !may_round(d, s->outer, storey))
		return false;
	/* as round as the inside goes on both ways */
	float k = fminf(radius, CE_RADIUS_MAX);
	for (; k >= 0.25f - 0.001f; k -= 0.25f) {
		bool all = true;
		int n = (int)ceilf(k / 0.25f);
		for (int i = 0; all && i < n; i++)
			for (int j = 0; all && j < n; j++) {
				float u = fminf(0.25f * (float)i + 0.05f, k - 0.02f), v = fminf(0.25f * (float)j + 0.05f, k - 0.02f);
				all = same_ground(d, ce_room_on(d, x + u * (float)sx[best], y + v * (float)sy[best], storey), s->inner);
			}
		if (all)
			break;
	}
	if (k < 0.25f - 0.001f)
		return false;
	s->x = x;
	s->y = y;
	s->radius = k;
	s->cx = x + k * (float)sx[best];
	s->cy = y + k * (float)sy[best];
	for (int i = 0; i <= CE_ARC; i++) {
		float t = 1.5707963f * (float)i / (float)CE_ARC;
		s->ax[i] = i == 0 ? s->cx : i == CE_ARC ? x : s->cx - k * (float)sx[best] * sinf(t);
		s->ay[i] = i == 0 ? y : i == CE_ARC ? s->cy : s->cy - k * (float)sy[best] * cosf(t);
	}
	return true;
}

bool ce_round_find(const struct cl_design *d, float x, float y, int storey, float reach, float *cx, float *cy)
{
	float near = reach;
	bool found = false;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		if (!ce_on_storey(r, storey))
			continue;
		for (int k = 0; k < r->n; k++) {
			float far = hypotf(r->x[k] - x, r->y[k] - y);
			struct ce_round_shape s;
			if (far < near && ce_round_shape(d, r->x[k], r->y[k], storey, 0.5f, &s)) {
				near = far;
				*cx = r->x[k];
				*cy = r->y[k];
				found = true;
			}
		}
	}
	for (int i = 0; storey >= 0 && i < d->rooms; i++) {    /* a house's outside corners: of its north and south walls */
		const struct cl_room *r = &d->room[i];
		for (int k = 0; wall_strip(r) && k < r->n; k++) {
			float far = hypotf(r->x[k] - x, r->y[k] - y);
			struct ce_round_shape s;
			if (far < near && house_round_shape(d, r->x[k], r->y[k], 0.5f, &s)) {
				near = far;
				*cx = r->x[k];
				*cy = r->y[k];
				found = true;
			}
		}
	}
	return found;
}

/* a house's corner is one for all its floors */
static int round_storey(const struct cl_design *d, float x, float y, int storey)
{
	float box[4], sx, sy;
	return storey > 0 && house_corner(d, x, y, box, &sx, &sy) ? 0 : storey;
}

static int round_of(const struct cl_design *d, float x, float y, int storey)
{
	for (int i = 0; i < d->rounds; i++)
		if (d->round[i].storey == storey && fabsf(d->round[i].x - x) < 0.05f && fabsf(d->round[i].y - y) < 0.05f)
			return i;
	return -1;
}

float ce_round_radius(const struct cl_design *d, float x, float y, int storey)
{
	int i = round_of(d, x, y, round_storey(d, x, y, storey));
	return i < 0 ? 0.0f : d->round[i].radius;
}

float ce_round_set(struct cl_design *d, float x, float y, int storey, float radius)
{
	storey = round_storey(d, x, y, storey);
	int i = round_of(d, x, y, storey);
	if (radius < 0.25f) {
		if (i >= 0)
			d->round[i] = d->round[--d->rounds];
		return 0.0f;
	}
	struct ce_round_shape s;
	if (!ce_round_shape(d, x, y, storey, radius, &s) || (i < 0 && d->rounds >= CE_ROUNDS))
		return -1.0f;
	if (i < 0)
		i = d->rounds++;
	d->round[i] = (struct cl_round_at){ x, y, storey, s.radius };
	return s.radius;
}

void ce_round_apply(struct cl_design *d)
{
	struct cl_design *was = malloc(sizeof *was);
	if (!was)
		return;
	/* the houses' corners first, all of them looked up before any is cut: a house with one corner gone is no longer found by its walls */
	struct ce_round_shape house[CE_ROUNDS];
	bool of_house[CE_ROUNDS] = { false };
	for (int k = 0; k < d->rounds; k++) {
		const struct cl_round_at o = d->round[k];
		of_house[k] = ce_round_shape(d, o.x, o.y, o.storey, o.radius, &house[k]) && house[k].house;
	}
	for (int k = 0; k < d->rounds; k++)
		if (of_house[k])
			house_round_apply(d, &house[k]);
	for (int k = 0; k < d->rounds; k++) {
		const struct cl_round_at o = d->round[k];
		struct ce_round_shape s;
		if (of_house[k] || !ce_round_shape(d, o.x, o.y, o.storey, o.radius, &s) || s.house)
			continue;
		struct cl_room inner = s.inner >= 0 ? d->room[s.inner] : (struct cl_room){ 0 };
		struct cl_room outer = s.outer >= 0 ? d->room[s.outer] : (struct cl_room){ 0 };
		*was = *d;
		bool ok = true;
		if (s.inner >= 0) {
			/* the square of the corner out of what is inside the bend, and a quarter of a disc back */
			const char *why = "";
			int found;
			ok = cut(d, fminf(s.x, s.cx), fminf(s.y, s.cy), fmaxf(s.x, s.cx), fmaxf(s.y, s.cy), inner.floor + 0.05f, ceiling_of(&inner) - 0.05f, NULL,
			         &found, &why) && d->rooms < CL_SECTORS;
			if (ok) {
				struct cl_room r = inner;
				r.n = CE_ARC + 2;
				r.x[0] = s.cx;
				r.y[0] = s.cy;
				for (int i = 0; i <= CE_ARC; i++) {
					r.x[i + 1] = s.ax[i];
					r.y[i + 1] = s.ay[i];
				}
				d->room[d->rooms++] = r;
			}
		}
		for (int i = 0; ok && s.outer >= 0 && i < CE_ARC; i++) {        /* what is cut off, in triangles */
			ok = d->rooms < CL_SECTORS;
			if (ok) {
				struct cl_room r = outer;
				r.n = 3;
				r.x[0] = s.x;
				r.y[0] = s.y;
				r.x[1] = s.ax[i];
				r.y[1] = s.ay[i];
				r.x[2] = s.ax[i + 1];
				r.y[2] = s.ay[i + 1];
				d->room[d->rooms++] = r;
			}
		}
		if (!ok)
			*d = *was;
	}
	d->rounds = 0;
	free(was);
}

/* ---- drawn by hand ------------------------------------------------------------------------------------------------------ */

void ce_stroke_point(struct cl_stroke *s, float x, float y)
{
	if (s->n && hypotf(x - s->x[s->n - 1], y - s->y[s->n - 1]) < 1.0f)
		return;
	if (s->n == CE_POINTS) {
		int n = 0;
		for (int i = 0; i < CE_POINTS; i += 2, n++) {
			s->x[n] = s->x[i];
			s->y[n] = s->y[i];
		}
		s->n = n;
	}
	s->x[s->n] = x;
	s->y[s->n++] = y;
}

bool ce_stroke_add(struct cl_design *d, const struct cl_stroke *s, const char **why)
{
	if (s->n < (s->lake ? 3 : 2)) {
		*why = s->lake ? tr("Draw all the way round the lake.") : tr("Drag along where it goes.");
		return false;
	}
	if (d->strokes >= CE_STROKES) {
		*why = tr("No more drawn lines.");
		return false;
	}
	d->stroke[d->strokes++] = *s;
	struct cl_design *c = malloc(sizeof *c);
	bool ok = c != NULL;
	if (ok) {
		*c = *d;
		ce_round_apply(c);
		ok = ce_stroke_apply(c);
		free(c);
	}
	if (!ok) {
		d->strokes--;
		*why = tr("Too much drawn for one level.");
	}
	return ok;
}

/* how far outside the stroke (x, y) is; under 0 inside */
static float stroke_far(const struct cl_stroke *s, float x, float y)
{
	float near = 1e9f;
	bool in = false;
	int edges = s->lake ? s->n : s->n - 1;
	for (int i = 0; i < edges; i++) {
		int j = (i + 1) % s->n;
		float ex = s->x[j] - s->x[i], ey = s->y[j] - s->y[i], len2 = ex * ex + ey * ey;
		float t = len2 > 0 ? ((x - s->x[i]) * ex + (y - s->y[i]) * ey) / len2 : 0;
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		near = fminf(near, hypotf(x - s->x[i] - ex * t, y - s->y[i] - ey * t));
		if (s->lake && (s->y[i] > y) != (s->y[j] > y) && x < s->x[i] + ex * (y - s->y[i]) / ey)
			in = !in;
	}
	return s->lake ? (in ? -near : near) : near - s->width * 0.5f;
}

int ce_stroke_at(const struct cl_design *d, float x, float y)
{
	for (int i = d->strokes - 1; i >= 0; i--)
		if (stroke_far(&d->stroke[i], x, y) < 0)
			return i;
	return -1;
}

void ce_stroke_delete(struct cl_design *d, int i)
{
	if (i < 0 || i >= d->strokes)
		return;
	memmove(&d->stroke[i], &d->stroke[i + 1], (size_t)(d->strokes - i - 1) * sizeof d->stroke[0]);
	d->strokes--;
}

/* the field of all the strokes of a style at a point, never close to 0 (so that no piece is a splinter) */
static float field(const struct cl_stroke *s, int n, int style, float (*path)[4], int paths, float x, float y)
{
	float f = 100.0f;
	for (int i = 0; i < n; i++)
		if (style == CL_ST_ROAD ? CL_IS_ROAD(s[i].style) : s[i].style == style)
			f = fminf(f, stroke_far(&s[i], x, y));
	/* no water where a path lies as a rectangle: there it is a bridge */
	for (int i = 0; style == CL_ST_WATER && i < paths; i++) {
		float dx = fmaxf(path[i][0] - x, x - path[i][2]), dy = fmaxf(path[i][1] - y, y - path[i][3]);
		float out = dx > 0 && dy > 0 ? hypotf(dx, dy) : fmaxf(dx, dy);
		f = fmaxf(f, -out);
	}
	return fabsf(f) < 0.08f ? (f < 0 ? -0.08f : 0.08f) : f;
}

struct poly { int n; float x[10], y[10], f[10]; };

/* where the field crosses 0 between two points: the same whichever way round, so that two cells agree on it */
static void crossing(float ax, float ay, float af, float bx, float by, float bf, float *x, float *y)
{
	if (bx < ax || (bx == ax && by < ay)) {
		crossing(bx, by, bf, ax, ay, af, x, y);
		return;
	}
	float t = af / (af - bf);
	*x = ax + (bx - ax) * t;
	*y = ay + (by - ay) * t;
}

struct build {
	struct cl_design *d;
	const struct cl_stroke *s;
	int strokes;
	float (*path)[4];               /* the paths drawn as rectangles: x0 y0 x1 y1 */
	int paths;
	bool full;
};

/* what a path at (x, y) is laid with: the last one drawn over it */
static int road_at(const struct build *b, float x, float y)
{
	float near = 1e9f;
	int style = CL_ST_ROAD;
	for (int i = 0; i < b->strokes; i++)
		if (CL_IS_ROAD(b->s[i].style)) {
			float far = fmaxf(0.0f, stroke_far(&b->s[i], x, y));
			if (far <= near)
				near = far, style = b->s[i].style;
		}
	return style;
}

static void add_poly(struct build *b, const struct poly *p, int style)
{
	if (p->n < 3)
		return;
	if (style == CL_ST_ROAD) {
		float x = 0, y = 0;
		for (int i = 0; i < p->n; i++)
			x += p->x[i] / (float)p->n, y += p->y[i] / (float)p->n;
		style = road_at(b, x, y);
	}
	if (b->d->rooms >= CL_SECTORS) {
		b->full = true;
		return;
	}
	float z = style == CL_ST_WATER ? CL_WATER_Z : 0.0f;
	struct cl_room r = { .n = p->n, .floor = z, .height = CL_SKY_H - z, .light = 1.0f, .style = style };
	for (int i = 0; i < p->n; i++) {
		r.x[i] = p->x[i];
		r.y[i] = p->y[i];
	}
	b->d->room[b->d->rooms++] = r;
}

/* The part of a cell's piece inside `style` (in) and the rest (out). One whose corners go in and out twice is taken apart into triangles
 * round its middle first. */
static void divide(struct build *b, const struct poly *p, int style, int in_style, int out_style, int second)
{
	struct poly in = { 0 }, out = { 0 };
	float f[10];
	int changes = 0;
	for (int i = 0; i < p->n; i++)
		f[i] = field(b->s, b->strokes, style, b->path, b->paths, p->x[i], p->y[i]);
	for (int i = 0; i < p->n; i++)
		changes += (f[i] < 0) != (f[(i + 1) % p->n] < 0);
	if (changes > 2) {
		float mx = 0, my = 0;
		for (int i = 0; i < p->n; i++) {
			mx += p->x[i] / (float)p->n;
			my += p->y[i] / (float)p->n;
		}
		for (int i = 0; i < p->n; i++) {
			int j = (i + 1) % p->n;
			struct poly t = { .n = 3, .x = { mx, p->x[i], p->x[j] }, .y = { my, p->y[i], p->y[j] } };
			divide(b, &t, style, in_style, out_style, second);
		}
		return;
	}
	for (int i = 0; i < p->n; i++) {
		int j = (i + 1) % p->n;
		struct poly *to = f[i] < 0 ? &in : &out;
		to->x[to->n] = p->x[i];
		to->y[to->n++] = p->y[i];
		if ((f[i] < 0) != (f[j] < 0)) {
			float x, y;
			crossing(p->x[i], p->y[i], f[i], p->x[j], p->y[j], f[j], &x, &y);
			in.x[in.n] = out.x[out.n] = x;
			in.y[in.n++] = out.y[out.n++] = y;
		}
	}
	if (second >= 0) {              /* (the water first: each part of it then for the path over it) */
		if (in.n >= 3)
			divide(b, &in, second, CL_ST_ROAD, in_style, -1);
		if (out.n >= 3)
			divide(b, &out, second, CL_ST_ROAD, out_style, -1);
	} else {
		add_poly(b, &in, in_style);
		add_poly(b, &out, out_style);
	}
}

/* the style of the open ground under the whole cell, -1: a house, a fence, a wall or nothing is there */
static int ground_under(const struct cl_design *d, float x, float y)
{
	static const float at[5][2] = { { 0.02f, 0.02f }, { 0.98f, 0.02f }, { 0.02f, 0.98f }, { 0.98f, 0.98f }, { 0.5f, 0.5f } };
	int style = -1;
	for (int k = 0; k < 5; k++) {
		int i = ce_room_on(d, x + at[k][0], y + at[k][1], 0);
		if (i < 0 || !outdoors(&d->room[i]) || d->room[i].style == CL_ST_FENCE || d->room[i].style == CL_ST_WALL || !is_rect(&d->room[i]))
			return -1;
		if (!CL_IS_ROAD(style))         /* (a cell half path, half land: what is not water there is the path) */
			style = d->room[i].style;
	}
	return style;
}

/* open ground is cut at every 8 m there: a long edge beside many cells would have more corners than a sector holds */
static void tile_ground(struct cl_design *d, float x0, float y0, float x1, float y1)
{
	for (int axis = 0; axis < 2; axis++)
		for (float at = floorf((axis ? y0 : x0) / 8.0f) * 8.0f; at <= (axis ? y1 : x1) + 8.0f; at += 8.0f)
			for (int i = d->rooms - 1; i >= 0; i--) {
				struct cl_room *r = &d->room[i];
				if (!outdoors(r) || !is_rect(r) || r->kind != CL_PLAIN || d->rooms >= CL_SECTORS)
					continue;
				float a, b, c, e;
				ce_bounds(r, &a, &b, &c, &e);
				if ((axis ? b : a) >= at - 0.01f || (axis ? e : c) <= at + 0.01f || a > x1 + 8 || c < x0 - 8 || b > y1 + 8 || e < y0 - 8)
					continue;
				struct cl_room other = *r;
				ce_rect(r, a, b, axis ? c : at, axis ? at : e);
				ce_rect(&other, axis ? a : at, axis ? at : b, c, e);
				d->room[d->rooms++] = other;
			}
}

/* under a bridge or right beside it: no dam of a path there */
static bool by_bridge(struct cl_design *d, float x, float y)
{
	bool near = false;
	for (int k = 0; k < d->bridges && !near; k++) {
		d->bridge[k].width += 1.6f;
		near = ce_bridge_at(d, x, y) == k;
		d->bridge[k].width -= 1.6f;
	}
	return near;
}

bool ce_stroke_apply(struct cl_design *d)
{
	if (!d->strokes)
		return true;
	struct cl_stroke *s = malloc((size_t)d->strokes * sizeof *s);
	if (!s)
		return false;
	memcpy(s, d->stroke, (size_t)d->strokes * sizeof *s);
	struct build b = { d, s, d->strokes, malloc((size_t)(d->rooms + 1) * sizeof *b.path), 0, false };
	for (int i = 0; b.path && i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		if (CL_IS_ROAD(r->style) && r->kind == CL_PLAIN && r->floor == 0.0f && is_rect(r) && outdoors(r))
		{
			float *p = b.path[b.paths];
			ce_bounds(r, &p[0], &p[1], &p[2], &p[3]);
			bool bridged = false;
			for (int k = 0; k < d->bridges; k++) {
				float mx = 0.5f * (d->bridge[k].x0 + d->bridge[k].x1), my = 0.5f * (d->bridge[k].y0 + d->bridge[k].y1);
				bridged |= mx > p[0] && mx < p[2] && my > p[1] && my < p[3];
			}
			b.paths += !bridged;
		}
	}
	d->strokes = 0;
	float x0 = CE_FAR, y0 = CE_FAR, x1 = 0, y1 = 0;
	for (int i = 0; i < b.strokes; i++)
		for (int k = 0; k < s[i].n; k++) {
			float r = s[i].lake ? 1.0f : s[i].width * 0.5f + 1.0f;
			x0 = fminf(x0, s[i].x[k] - r);
			y0 = fminf(y0, s[i].y[k] - r);
			x1 = fmaxf(x1, s[i].x[k] + r);
			y1 = fmaxf(y1, s[i].y[k] + r);
		}
	int left = (int)fmaxf(1.0f, floorf(x0)), top = (int)fmaxf(1.0f, floorf(y0));
	int wide = (int)fminf(CE_FAR - 1.0f, ceilf(x1)) - left, high = (int)fminf(CE_FAR - 1.0f, ceilf(y1)) - top;
	/* per cell: 0 untouched, else 1 + the ground there, + 100 all water, + 200 all path, + 300 cut through */
	int *cell = wide > 0 && high > 0 ? calloc((size_t)wide * (size_t)high, sizeof *cell) : NULL;
	if (!cell || !b.path) {
		free(cell);
		free(b.path);
		free(s);
		return false;
	}
	tile_ground(d, x0, y0, x1, y1);
	for (int j = 0; j < high; j++)
		for (int i = 0; i < wide; i++) {
			float x = (float)(left + i), y = (float)(top + j);
			int water = 0, road = 0;
			for (int k = 0; k < 4; k++) {
				water += field(s, b.strokes, CL_ST_WATER, b.path, b.paths, x + (float)(k & 1), y + (float)(k >> 1)) < 0;
				road += field(s, b.strokes, CL_ST_ROAD, b.path, b.paths, x + (float)(k & 1), y + (float)(k >> 1)) < 0;
			}
			if (road && by_bridge(d, x + 0.5f, y + 0.5f) && (water || ground_under(d, x, y) == CL_ST_WATER))
				road = 0;               /* (under a bridge the water runs on) */
			int ground = water || road ? ground_under(d, x, y) : -1;
			if (ground >= 0)
				cell[j * wide + i] = 1 + ground + (road == 4 ? 200 + 1000 * road_at(&b, x + 0.5f, y + 0.5f) : water == 4 && !road ? 100 : 300);
		}
	const char *why = "";
	int found;
	for (int j = 0; j < high && !b.full; j++)
		for (int i = 0; i < wide && !b.full;) {
			if (!cell[j * wide + i]) {
				i++;
				continue;
			}
			int end = i;
			while (end < wide && cell[j * wide + end])
				end++;
			float y = (float)(top + j);
			if (!cut(d, (float)(left + i), y, (float)(left + end), y + 1.0f, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, &why)) {
				b.full = true;
				break;
			}
			while (i < end) {
				int what = cell[j * wide + i], kind = what % 1000 / 100, ground = what % 100 - 1;
				float x = (float)(left + i);
				if (kind < 3) {         /* (whole cells alike in a row are one piece) */
					int to = i + 1;
					while (to < end && to - i < 8 && cell[j * wide + to] == what)
						to++;
					struct poly p = { .n = 4, .x = { x, (float)(left + to), (float)(left + to), x }, .y = { y, y, y + 1, y + 1 } };
					add_poly(&b, &p, kind == 2 ? CL_ST_ROAD : kind == 1 ? CL_ST_WATER : ground);
					i = to;
				} else {
					struct poly p = { .n = 4, .x = { x, x + 1, x + 1, x }, .y = { y, y, y + 1, y + 1 } };
					divide(&b, &p, CL_ST_WATER, CL_ST_WATER, ground, CL_ST_ROAD);
					i++;
				}
			}
		}
	int n = 0;
	for (int i = 0; i < d->decos; i++)
		if (field(s, b.strokes, CL_ST_WATER, b.path, b.paths, d->deco[i].x, d->deco[i].y) > 0 && field(s, b.strokes, CL_ST_ROAD, b.path, b.paths, d->deco[i].x, d->deco[i].y) > 0)
			d->deco[n++] = d->deco[i];
	d->decos = n;
	free(cell);
	free(b.path);
	free(s);
	return !b.full;
}

static bool within(float v, float lo, float hi)
{
	return isfinite(v) && v >= lo && v <= hi;
}

bool ce_parse(struct cl_design *out, const char *text, char *err, size_t n_err)
{
	struct cl_design *d = calloc(1, sizeof *d);
	if (!d)
		return false;
	const char *bad = NULL;
	int line = 0;
	struct cl_room look = { 0 };
	for (const char *p = text; *p && !bad;) {
		const char *end = strchr(p, '\n');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		char l[400], junk;
		if (len >= sizeof l) {
			bad = tr("a line too long");
			break;
		}
		memcpy(l, p, len);
		l[len] = '\0';
		p += len + (end != NULL);
		line++;
		if (line == 1) {
			if (strcmp(l, "cellar-level 1"))
				bad = tr("not a level of Tom's Cellar");
			continue;
		}
		struct cl_room r = { 0 };
		float x0, y0, x1, y1;
		int used = 0;
		bool room = false;
		struct cl_item it = { 0 };
		struct cl_foe_at f;
		float x, y, yaw;
		if (!len || l[0] == '#')
			continue;
		float sz = 0.0f;
		if ((used = sscanf(l, "start %f %f %f %f %c", &x, &y, &yaw, &sz, &junk)) == 3 || used == 4) {
			if (!within(x, 0.5f, CE_FAR) || !within(y, 0.5f, CE_FAR) || !within(yaw, -7, 7) || !within(sz, -12, CL_SKY_H))
				bad = tr("the start is out of range");
			d->start_x = x;
			d->start_y = y;
			d->start_yaw = yaw;
			d->start_z = sz;
		} else if (!strncmp(l, "look ", 5)) {          /* textures of its own for the room after */
			int wall, ft, ct, key;
			if (sscanf(l, "look %d %d %d %d %c", &wall, &ft, &ct, &key, &junk) != 4 || wall < 0 || (wall & 255) >= CL_TEX_N || (wall >> 8) > CL_TEX_N || ft < 0 ||
			    ft >= CL_TEX_N || ct < 0 || ct >= CL_TEX_N || key < 0 || key > 100000)
				bad = tr("a look that cannot be");
			else
				look = (struct cl_room){ .raw = true, .wall = wall, .floor_tex = ft, .ceil_tex = ct, .key = key };
		} else if (!strncmp(l, "piece ", 6)) {
			struct cl_piece_at g;
			if (sscanf(l, "piece %d %d %f %f %f %f %c", &g.kind, &g.dir, &g.a, &g.b, &g.wall, &g.z, &junk) != 6 || d->pieces >= CE_PIECES || g.kind < 0 ||
			    g.kind >= CL_P_N || g.dir < CL_DIR_SOUTH || g.dir > CL_DIR_WEST || !within(g.a, 0.5f, CE_FAR) || !within(g.b, g.a + 0.1f, CE_FAR) ||
			    !within(g.wall, 0.5f, CE_FAR) || !within(g.z, -12, CL_SKY_H))
				bad = tr("a piece of furniture that cannot be");
			else
				d->piece[d->pieces++] = g;
		} else if (!strncmp(l, "site ", 5)) {
			struct cl_site g = { 0 };
			int at = 0;
			if (sscanf(l, "site %f %f %n", &g.x, &g.y, &at) != 2 || !at || d->sites >= CL_SITES || !within(g.x, 0.5f, CE_FAR) || !within(g.y, 0.5f, CE_FAR) ||
			    strlen(l + at) >= CL_NAME)
				bad = tr("a building that cannot be");
			else {
				for (const char *c = l + at; *c && !bad; c++)
					if ((unsigned char)*c < 32 || *c == 127)
						bad = tr("a name with a control character");
				snprintf(g.name, sizeof g.name, "%s", l + at);
				d->site[d->sites++] = g;
			}
		} else if (!strncmp(l, "name ", 5)) {
			if (strlen(l + 5) >= CL_NAME)
				bad = tr("a name too long");
			for (const char *c = l + 5; *c && !bad; c++)
				if ((unsigned char)*c < 32 || *c == 127)
					bad = tr("a name with a control character");
			if (!bad)
				snprintf(d->name, sizeof d->name, "%s", l + 5);
		} else if (sscanf(l, "room %f %f %f %f %f %f %f %f %d %d %d %c", &x0, &y0, &x1, &y1, &r.floor, &r.height, &r.top, &r.light, &r.style, &r.kind,
		                  &r.key, &junk) == 11) {
			if (!(x1 > x0 && y1 > y0))
				bad = tr("a room that cannot be");
			else {
				ce_rect(&r, x0, y0, x1, y1);
				room = true;
			}
		} else if (sscanf(l, "poly %f %f %f %f %d %d %d %d%n", &r.floor, &r.height, &r.top, &r.light, &r.style, &r.kind, &r.key, &r.n, &used) == 8) {
			const char *at = l + used;
			for (int i = 0; i < r.n && i < CL_ROOM_CORNERS && !bad; i++) {
				int step = 0;
				if (sscanf(at, "%f %f%n", &r.x[i], &r.y[i], &step) != 2)
					bad = tr("a room with a corner missing");
				at += step;
			}
			if (!bad && (r.n < 3 || r.n > CL_ROOM_CORNERS || at[strspn(at, " ")]))
				bad = tr("a room that cannot be");
			room = !bad;
		} else if ((used = sscanf(l, "item %f %f %d %d %f %c", &it.x, &it.y, &it.kind, &it.key, &it.z, &junk)) == 4 || used == 5) {
			if (d->items >= CL_ITEMS || !within(it.x, -12, CE_FAR) || !within(it.y, -12, CE_FAR) || it.kind < 0 || it.kind >= CL_IT_N || !within(it.z, -12, CL_SKY_H) ||
			    it.key < CL_KEY_NONE || it.key > CL_KEY_RED || (it.kind == CL_IT_KEY && !it.key))
				bad = tr("a thing that cannot be");
			else
				d->item[d->items++] = it;
		} else if ((f.z = 0.0f, f.group = 0, used = sscanf(l, "foe %f %f %d %d %f %d %c", &f.x, &f.y, &f.type, &f.from, &f.z, &f.group, &junk)) >= 4 &&
		           used <= 6) {
			if (d->foes >= CL_FOES || !within(f.x, -12, CE_FAR) || !within(f.y, -12, CE_FAR) || f.type < 0 || f.type >= CL_F_N || !within(f.z, -12, CL_SKY_H) || f.from < 0 ||
			    f.from >= CL_SKILLS || f.group < 0 || f.group > CL_SITES)
				bad = tr("an enemy that cannot be");
			else
				d->foe[d->foes++] = f;
		} else if (!strncmp(l, "deco ", 5)) {
			struct cl_deco g = { 0 };
			if (((used = sscanf(l, "deco %f %f %d %f %c", &g.x, &g.y, &g.kind, &g.z, &junk)) != 3 && used != 4) || !within(g.z, -12, CL_SKY_H) || d->decos >= CE_DECOS || !within(g.x, 0.5f, CE_FAR) ||
			    !within(g.y, 0.5f, CE_FAR) || g.kind < CL_DECO_PINE || g.kind >= CL_DECO_N)
				bad = tr("a tree that cannot be");
			else
				d->deco[d->decos++] = g;
		} else if (!strncmp(l, "stroke ", 7)) {
			struct cl_stroke g = { 0 };
			if (sscanf(l, "stroke %d %d %f %c", &g.style, &g.lake, &g.width, &junk) != 3 || d->strokes >= CE_STROKES || (g.style != CL_ST_WATER && !CL_IS_ROAD(g.style)) ||
			    (g.lake != 0 && g.lake != 1) || !within(g.width, g.lake ? 0 : CE_WIDTH_MIN, CE_WIDTH_MAX))
				bad = tr("a drawn line that cannot be");
			else
				d->stroke[d->strokes++] = g;
		} else if (!strncmp(l, "point ", 6)) {
			struct cl_stroke *g = d->strokes ? &d->stroke[d->strokes - 1] : NULL;
			if (!g || g->n >= CE_POINTS || sscanf(l, "point %f %f %c", &x, &y, &junk) != 2 || !within(x, 0.5f, CE_FAR) || !within(y, 0.5f, CE_FAR))
				bad = tr("a drawn line that cannot be");
			else {
				g->x[g->n] = x;
				g->y[g->n++] = y;
			}
		} else if (!strncmp(l, "round ", 6)) {
			struct cl_round_at g;
			if (sscanf(l, "round %f %f %d %f %c", &g.x, &g.y, &g.storey, &g.radius, &junk) != 4 || d->rounds >= CE_ROUNDS || !within(g.x, 0.5f, CE_FAR) ||
			    !within(g.y, 0.5f, CE_FAR) || g.storey < CE_LOW || g.storey > CE_HIGH || !within(g.radius, 0.25f, CE_RADIUS_MAX))
				bad = tr("a corner that cannot be");
			else
				d->round[d->rounds++] = g;
		} else if (!strncmp(l, "bridge ", 7)) {
			struct cl_bridge_at g;
			if (sscanf(l, "bridge %f %f %f %f %f %d %c", &g.x0, &g.y0, &g.x1, &g.y1, &g.width, &g.style, &junk) != 6 || d->bridges >= CE_BRIDGES ||
			    !within(g.x0, 0.5f, CE_FAR) || !within(g.y0, 0.5f, CE_FAR) || !within(g.x1, 0.5f, CE_FAR) || !within(g.y1, 0.5f, CE_FAR) ||
			    !within(g.width, 1.0f, CE_WIDTH_MAX) || !CL_IS_ROAD(g.style))
				bad = tr("a bridge that cannot be");
			else
				d->bridge[d->bridges++] = g;
		} else if (!strncmp(l, "turn ", 5)) {
			struct cl_turn_at g;
			if (sscanf(l, "turn %f %f %f %c", &g.x, &g.y, &g.angle, &junk) != 3 || d->turns >= CE_TURNS || !within(g.x, 0.5f, CE_FAR) ||
			    !within(g.y, 0.5f, CE_FAR) || !within(g.angle, -3.15f, 3.15f))
				bad = tr("a turned house that cannot be");
			else
				d->turn[d->turns++] = g;
		} else if (!strncmp(l, "roof ", 5)) {
			struct cl_roof_at g;
			if (sscanf(l, "roof %f %f %f %f %f %c", &g.x0, &g.y0, &g.x1, &g.y1, &g.eave, &junk) != 5 || d->roofs >= CE_ROOFS || !within(g.x0, 0.5f, CE_FAR) ||
			    !within(g.y0, 0.5f, CE_FAR) || !within(g.x1, g.x0 + 1.0f, CE_FAR) || !within(g.y1, g.y0 + 1.0f, CE_FAR) || !within(g.eave, 0, CL_SKY_H))
				bad = tr("a roof that cannot be");
			else
				d->roof[d->roofs++] = g;
		} else {
			bad = tr("a line that is not understood");
		}
		if (room && !bad) {
			if (look.raw) {
				r.raw = true;
				r.wall = look.wall;
				r.floor_tex = look.floor_tex;
				r.ceil_tex = look.ceil_tex;
			}
			for (int i = 0; i < r.n; i++)
				if (!within(r.x[i], r.raw ? -12.0f : 0.5f, CE_FAR) || !within(r.y[i], r.raw ? -12.0f : 0.5f, CE_FAR))
					bad = tr("a room that cannot be");
			/* (yards, walls and decks of older files end at their sky, 14 or 24 m up) */
			if (!bad && !r.raw && (r.kind == CL_PLAIN || r.kind == CL_EXIT) && r.height >= 5.0f &&
			    (fabsf(r.floor + r.height - 14.0f) < 0.05f || fabsf(r.floor + r.height - 24.0f) < 0.05f))
				r.height = CL_SKY_H - r.floor;
			if (bad || d->rooms >= CL_SECTORS || !within(r.floor, -12, CL_SKY_H) || !within(r.height, 0.5f, CL_SKY_H + 3) || !within(r.top, -12, CL_SKY_H) || !within(r.light, 0.1f, r.raw ? 1.2f : 1.0f) ||
			    r.style < 0 || r.style >= CL_ST_N || r.kind < CL_PLAIN || r.kind > CL_WINDOW || r.key < CL_KEY_NONE || r.key > CL_KEY_RED || (r.raw ? r.n < 3 : ce_room_bad(&r)) ||
			    ce_overlaps(d, &r, -1))
				bad = tr("a room that cannot be");
			else {
				if (!r.raw && r.kind == CL_PLAIN && cl_is_window(r.height))     /* (files from before windows had a kind of their own) */
					r.kind = CL_WINDOW;
				if (r.raw)
					r.key = look.key;
				look.raw = false;
				d->room[d->rooms++] = r;
			}
		}
	}
	if (!bad && line == 0)
		bad = tr("an empty file");
	if (bad)
		snprintf(err, n_err, tr("Line %d: %s."), line, bad);
	else
		*out = *d;
	free(d);
	return !bad;
}

int ce_print(const struct cl_design *d, char *out, size_t n)
{
	size_t at = 0;
#define PUT(...) do { int w_ = snprintf(out + at, n - at, __VA_ARGS__); if (w_ < 0 || (size_t)w_ >= n - at) return -1; at += (size_t)w_; } while (0)
	PUT("cellar-level 1\n");
	if (d->name[0])
		PUT("name %s\n", d->name);
	PUT("start %.9g %.9g %.9g", (double)d->start_x, (double)d->start_y, (double)d->start_yaw);
	if (d->start_z != 0.0f)
		PUT(" %.9g", (double)d->start_z);
	PUT("\n");
	for (int i = 0; i < d->sites; i++)
		PUT("site %.9g %.9g %s\n", (double)d->site[i].x, (double)d->site[i].y, d->site[i].name);
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		int key = r->raw ? 0 : r->key;
		if (r->raw)
			PUT("look %d %d %d %d\n", r->wall, r->floor_tex, r->ceil_tex, r->key);
		if (r->n == 4 && r->x[0] == r->x[3] && r->x[1] == r->x[2] && r->y[0] == r->y[1] && r->y[2] == r->y[3] && r->x[1] > r->x[0] && r->y[2] > r->y[0]) {
			PUT("room %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d %d\n", (double)r->x[0], (double)r->y[0], (double)r->x[2], (double)r->y[2], (double)r->floor,
			    (double)r->height, (double)r->top, (double)r->light, r->style, r->kind, key);
		} else {
			PUT("poly %.9g %.9g %.9g %.9g %d %d %d %d", (double)r->floor, (double)r->height, (double)r->top, (double)r->light, r->style, r->kind, key, r->n);
			for (int k = 0; k < r->n; k++)
				PUT(" %.9g %.9g", (double)r->x[k], (double)r->y[k]);
			PUT("\n");
		}
	}
	for (int i = 0; i < d->pieces; i++)
		PUT("piece %d %d %.9g %.9g %.9g %.9g\n", d->piece[i].kind, d->piece[i].dir, (double)d->piece[i].a, (double)d->piece[i].b, (double)d->piece[i].wall,
		    (double)d->piece[i].z);
	for (int i = 0; i < d->items; i++)
	{
		PUT("item %.9g %.9g %d %d", (double)d->item[i].x, (double)d->item[i].y, d->item[i].kind, d->item[i].key);
		if (d->item[i].z != 0.0f)
			PUT(" %.9g", (double)d->item[i].z);
		PUT("\n");
	}
	for (int i = 0; i < d->decos; i++)
	{
		PUT("deco %.9g %.9g %d", (double)d->deco[i].x, (double)d->deco[i].y, d->deco[i].kind);
		if (d->deco[i].z != 0.0f)
			PUT(" %.9g", (double)d->deco[i].z);
		PUT("\n");
	}
	for (int i = 0; i < d->bridges; i++)
		PUT("bridge %.9g %.9g %.9g %.9g %.9g %d\n", (double)d->bridge[i].x0, (double)d->bridge[i].y0, (double)d->bridge[i].x1, (double)d->bridge[i].y1,
		    (double)d->bridge[i].width, d->bridge[i].style);
	for (int i = 0; i < d->strokes; i++) {
		PUT("stroke %d %d %.9g\n", d->stroke[i].style, d->stroke[i].lake, (double)d->stroke[i].width);
		for (int j = 0; j < d->stroke[i].n; j++)
			PUT("point %.9g %.9g\n", (double)d->stroke[i].x[j], (double)d->stroke[i].y[j]);
	}
	for (int i = 0; i < d->rounds; i++)
		PUT("round %.9g %.9g %d %.9g\n", (double)d->round[i].x, (double)d->round[i].y, d->round[i].storey, (double)d->round[i].radius);
	for (int i = 0; i < d->turns; i++)
		PUT("turn %.9g %.9g %.9g\n", (double)d->turn[i].x, (double)d->turn[i].y, (double)d->turn[i].angle);
	for (int i = 0; i < d->roofs; i++)
		PUT("roof %.9g %.9g %.9g %.9g %.9g\n", (double)d->roof[i].x0, (double)d->roof[i].y0, (double)d->roof[i].x1, (double)d->roof[i].y1,
		    (double)d->roof[i].eave);
	for (int i = 0; i < d->foes; i++)
	{
		PUT("foe %.9g %.9g %d %d", (double)d->foe[i].x, (double)d->foe[i].y, d->foe[i].type, d->foe[i].from);
		if (d->foe[i].z != 0.0f || d->foe[i].group)
			PUT(" %.9g", (double)d->foe[i].z);
		if (d->foe[i].group)
			PUT(" %d", d->foe[i].group);
		PUT("\n");
	}
#undef PUT
	return (int)at;
}

bool ce_load(struct cl_design *d, const char *path, char *err, size_t n_err)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, n_err, tr("Cannot open it: %s."), strerror(errno));
		return false;
	}
	char *text = malloc(FILE_MAX + 1);
	size_t got = text ? fread(text, 1, FILE_MAX + 1, f) : 0;
	bool ok = text && !ferror(f) && got <= FILE_MAX;
	fclose(f);
	if (!ok)
		snprintf(err, n_err, tr("Cannot read it."));
	else {
		text[got] = '\0';
		ok = ce_parse(d, text, err, n_err);
	}
	free(text);
	return ok;
}

bool ce_save(const struct cl_design *d, const char *path, char *err, size_t n_err)
{
	char *text = malloc(FILE_MAX), tmp[4200];
	int len = text ? ce_print(d, text, FILE_MAX) : -1;
	FILE *f = NULL;
	bool ok = len >= 0 && (size_t)snprintf(tmp, sizeof tmp, "%s.tmp", path) < sizeof tmp && (f = fopen(tmp, "w"));
	if (ok)
		ok = fwrite(text, 1, (size_t)len, f) == (size_t)len;
	if (f)
		ok = fclose(f) == 0 && ok;
	if (ok)
		ok = rename(tmp, path) == 0;
	if (!ok)
		snprintf(err, n_err, tr("Cannot save: %s."), strerror(errno));
	free(text);
	return ok;
}

/* ---- what is wrong with it ------------------------------------------------------------------------------------------- */

/* `built`: the corners are cut in already; the slivers of an arc are thinner than any room one may draw */
static const char *check_rooms(const struct cl_design *d, int *room, int pass)
{
	int dummy;
	room = room ? room : &dummy;
	*room = -1;
	if (!d->rooms)
		return tr("There are no rooms.");
	int start = ce_room_z(d, d->start_x, d->start_y, 0.0f);
	if (start < 0)
		return tr("The start is not inside a room.");
	int exits = 0;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		exits += r->kind == CL_EXIT;
		*room = i;
		if (r->height < CL_HEIGHT && r->kind != CL_WINDOW && !(r->raw && r->floor_tex == CL_TEX_WATER))       /* (a window, the water under a bridge) */
			return tr("That room is too low for Tom (at least 0.9).");
		if (r->kind == CL_LIFT && r->top <= r->floor)
			return tr("A lift's top must be above its floor.");
		if (pass != 2 && !r->raw && ce_room_bad(r))
			return tr("That room's walls cross, or it has hardly any floor.");
		if (pass != 2 && ce_overlaps(d, r, i))
			return tr("Two rooms lie on each other.");
	}
	*room = -1;
	if (!exits && !d->sites)
		return tr("There is no way out: select a room and set its Kind to Exit.");
	if (d->room[start].style == CL_ST_WATER)
		return tr("The start is in the water.");
	if (d->room[start].style == CL_ST_FENCE)
		return tr("The start is on a fence.");
	if (d->room[start].style == CL_ST_WALL)
		return tr("The start is inside a wall.");
	for (int i = 0; i < d->items; i++) {
		int at = ce_room_z(d, d->item[i].x, d->item[i].y, d->item[i].z);
		if (at >= 0 && d->room[at].style == CL_ST_WATER)
			return tr("A thing lies in the water.");
	}
	for (int i = 0; i < d->foes; i++) {
		int at = ce_room_z(d, d->foe[i].x, d->foe[i].y, d->foe[i].z);
		if (at >= 0 && d->room[at].style == CL_ST_WATER)
			return tr("An enemy stands in the water.");
	}
	for (int i = 0; i < d->items; i++)
		if (ce_room_at(d, d->item[i].x, d->item[i].y) < 0)
			return tr("A thing lies outside the rooms.");
	for (int i = 0; i < d->foes; i++)
		if (ce_room_at(d, d->foe[i].x, d->foe[i].y) < 0)
			return tr("An enemy stands outside the rooms.");
	for (int k = 0; k < d->sites; k++) {
		int in = 0;
		for (int i = 0; i < d->foes; i++)
			in += d->foe[i].group == k + 1;
		if (!in)
			return tr("A building to clean has no enemies in it.");
	}
	if (pass == 1 || d->sites)      /* (the way to the Exit is looked for in the level as built) */
		return NULL;
	struct cl_map *m = malloc(sizeof *m);
	if (!m)
		return tr("Out of memory.");
	cl_map_design(m, d, CL_TIGER);
	for (int i = 0; i < m->n; i++)
		if (m->s[i].n >= CL_EDGES) {
			*room = i;
			free(m);
			return tr("Too many rooms touch that one.");
		}
	/* can the way out be walked to, picking the keys up on the way? */
	bool seen[CL_SECTORS] = { false }, out = false, more = true;
	unsigned keys = 0;
	seen[start] = true;
	while (more) {
		more = false;
		for (int i = 0; i < d->items; i++) {
			int at = ce_room_z(d, d->item[i].x, d->item[i].y, d->item[i].z);
			if (d->item[i].kind == CL_IT_KEY && at >= 0 && seen[at] && !(keys & 1u << d->item[i].key)) {
				keys |= 1u << d->item[i].key;
				more = true;
			}
		}
		for (int a = 0; a < m->n; a++)
			for (int kq = 0; seen[a] && kq < m->s[a].n * CL_OVER; kq++) {
				int k = kq / CL_OVER, b = m->s[a].next[k][kq % CL_OVER];
				if (b < 0 || seen[b])
					continue;
				const struct cl_sector *s = &m->s[a], *o = &m->s[b];
				if (o->kind == CL_DOOR && o->key && o->key != CL_KEY_LIFT && !(keys & 1u << o->key))
					continue;
				int l = (k + 1) % s->n;
				float sf = s->kind == CL_LIFT ? s->high : s->floor, of = o->kind == CL_LIFT ? o->low : o->floor;
				float sc = s->kind == CL_DOOR ? s->high : s->ceil, oc = o->kind == CL_DOOR ? o->high : o->ceil;
				if (hypotf(s->x[l] - s->x[k], s->y[l] - s->y[k]) < CL_RADIUS * 2.0f)
					continue;
				/* a lift: from either of its heights */
				bool step = of <= sf + CL_STEP || (s->kind == CL_LIFT && o->floor <= s->low + CL_STEP);
				bool fits = step && fminf(sc, oc) - fmaxf(s->kind == CL_LIFT ? s->low : sf, of) >= CL_HEIGHT;
				/* a cabin with stops comes to every floor from its lowest to its highest */
				const struct cl_sector *cab = s->stop > 0.0f ? s : o->stop > 0.0f ? o : NULL, *by = cab == s ? o : s;
				if (cab)
					fits = by->floor > cab->low - CL_STEP && by->floor < cab->high + CL_STEP;
				if (fits) {
					seen[b] = true;
					more = true;
					out |= o->kind == CL_EXIT;
				}
			}
	}
	/* an Exit that stands by itself, rock all round it */
	int alone = -1;
	bool joined = false;
	for (int a = 0; a < d->rooms && a < m->n; a++) {
		if (d->room[a].kind != CL_EXIT)
			continue;
		bool any = false;
		for (int kq = 0; kq < m->s[a].n * CL_OVER; kq++) {
			int k = kq / CL_OVER, l = (k + 1) % m->s[a].n;
			any |= m->s[a].next[k][kq % CL_OVER] >= 0 && hypotf(m->s[a].x[l] - m->s[a].x[k], m->s[a].y[l] - m->s[a].y[k]) >= CL_RADIUS * 2.0f;
		}
		joined |= any;
		if (!any)
			alone = a;
	}
	free(m);
	out |= d->room[start].kind == CL_EXIT;
	if (out)
		return NULL;
	if (!joined) {
		*room = alone;
		return tr("The Exit touches no floor: draw a Yard or a Room up to it.");
	}
	for (int i = 0; i < d->rooms; i++) {            /* a lock with no key to be had is the usual reason */
		const struct cl_room *r = &d->room[i];
		if (r->kind != CL_DOOR || !r->key || (keys & 1u << r->key))
			continue;
		*room = i;
		return r->key == CL_KEY_BRASS ? tr("No way to the Exit: no brass key for this door. Add one (Thing), or set Key to none.")
		                              : tr("No way to the Exit: no red key for this door. Add one (Thing), or set Key to none.");
	}
	for (int i = 0; i < d->rooms; i++)
		if (d->room[i].kind == CL_EXIT)
			*room = i;
	return tr("Tom cannot get to the Exit (a step too high, a gap, water or a wall in between).");
}

const char *ce_check(const struct cl_design *d, int *room)
{
	if (!d->rounds && !d->strokes && !d->bridges)
		return check_rooms(d, room, 0);
	struct cl_design *c = malloc(sizeof *c);
	if (!c)
		return tr("Out of memory.");
	*c = *d;
	c->rounds = c->strokes = c->bridges = 0;
	const char *wrong = check_rooms(c, room, 1);
	if (!wrong) {
		*c = *d;
		ce_round_apply(c);
		ce_path_bridges(c);
		if (!ce_stroke_apply(c) || !ce_bridge_apply(c))
			wrong = tr("Too much drawn for one level: erase a river, a path or a bridge.");
		else
			wrong = check_rooms(c, room, 2);
		if (room)
			*room = -1;
	}
	free(c);
	return wrong;
}

/* ---- turned houses ----------------------------------------------------------------------------------------------- */

void ce_turn_point(const struct cl_turn_at *t, bool back, float *x, float *y)
{
	float c = cosf(t->angle), s = back ? -sinf(t->angle) : sinf(t->angle), dx = *x - t->x, dy = *y - t->y;
	*x = t->x + dx * c - dy * s;
	*y = t->y + dx * s + dy * c;
}

static bool in_parts(float part[][4], int parts, float x, float y)
{
	for (int k = 0; k < parts; k++)
		if (x >= part[k][0] - 0.01f && x <= part[k][2] + 0.01f && y >= part[k][1] - 0.01f && y <= part[k][3] + 0.01f)
			return true;
	return false;
}

int ce_turn_hit(const struct cl_design *d, float x, float y)
{
	for (int i = 0; i < d->turns; i++) {
		float part[32][4], px = x, py = y;
		int parts = ce_house_parts(d, d->turn[i].x, d->turn[i].y, part, 32);
		ce_turn_point(&d->turn[i], true, &px, &py);
		if (in_parts(part, parts, px, py))
			return i;
	}
	return -1;
}

static bool room_in(float part[][4], int parts, const struct cl_room *r)
{
	float a, b, c, e;
	ce_bounds(r, &a, &b, &c, &e);
	for (int k = 0; k < parts; k++)
		if (a >= part[k][0] - 0.01f && c <= part[k][2] + 0.01f && b >= part[k][1] - 0.01f && e <= part[k][3] + 0.01f)
			return true;
	return false;
}

/* does anything of the house (a cellar) go on beyond its walls? Then it cannot be carried or turned by itself. */
static bool reaches_out(const struct cl_design *d, float part[][4], int parts)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		float a, b, c, e;
		if (outdoors(r) || room_in(part, parts, r))
			continue;
		ce_bounds(r, &a, &b, &c, &e);
		for (int k = 0; k < parts; k++)
			if (a < part[k][2] - 0.05f && c > part[k][0] + 0.05f && b < part[k][3] - 0.05f && e > part[k][1] + 0.05f)
				return true;
	}
	return false;
}

/* The house in `part` out of d into h (empty), and land where it was. */
static void take(struct cl_design *d, struct cl_design *h, float part[][4], int parts)
{
	int n = 0;
	for (int i = 0; i < d->rooms; i++)
		if (room_in(part, parts, &d->room[i]))
			h->room[h->rooms++] = d->room[i];
		else
			d->room[n++] = d->room[i];
	d->rooms = n;
#define TAKE(list, count, max, at_x, at_y)                              \
	do {                                                            \
		int left = 0;                                           \
		for (int i = 0; i < d->count; i++) {                    \
			if (in_parts(part, parts, at_x, at_y))          \
				h->list[h->count++] = d->list[i];       \
			else                                            \
				d->list[left++] = d->list[i];           \
		}                                                       \
		d->count = left;                                        \
	} while (0)
	TAKE(item, items, CL_ITEMS, d->item[i].x, d->item[i].y);
	TAKE(foe, foes, CL_FOES, d->foe[i].x, d->foe[i].y);
	TAKE(deco, decos, CE_DECOS, d->deco[i].x, d->deco[i].y);
	TAKE(roof, roofs, CE_ROOFS, 0.5f * (d->roof[i].x0 + d->roof[i].x1), 0.5f * (d->roof[i].y0 + d->roof[i].y1));
#undef TAKE
	int left = 0;
	for (int i = 0; i < d->pieces; i++) {
		float a, b, c, e;
		ce_piece_box(&d->piece[i], &a, &b, &c, &e);
		if (in_parts(part, parts, 0.5f * (a + c), 0.5f * (b + e)))
			h->piece[h->pieces++] = d->piece[i];
		else
			d->piece[left++] = d->piece[i];
	}
	d->pieces = left;
	for (int k = 0; k < parts && d->rooms < CL_SECTORS; k++) {
		struct cl_room r = { .height = CL_SKY_H, .light = 1.0f, .style = CL_ST_LAND };
		ce_rect(&r, part[k][0], part[k][1], part[k][2], part[k][3]);
		d->room[d->rooms++] = r;
	}
}

int ce_turns_take(const struct cl_design *d, struct cl_design *c, struct cl_design **house, struct cl_turn_at *turn)
{
	int houses = 0;
	for (int i = 0; i < d->turns && i < CE_TURNS; i++) {
		float part[32][4];
		int parts = ce_house_parts(d, d->turn[i].x, d->turn[i].y, part, 32);
		if (!parts)
			continue;
		struct cl_design *h = calloc(1, sizeof *h);
		if (!h)
			break;
		take(c, h, part, parts);
		turn[houses] = d->turn[i];
		house[houses++] = h;
	}
	return houses;
}

void ce_turns_cut(const struct cl_design *d, struct cl_design *c)
{
	if (!d->turns)
		return;
	float (*spot)[2] = malloc(SPOTS * sizeof *spot);
	if (!spot)
		return;
	bool ok = true;
	for (int i = 0; i < d->turns && i < CE_TURNS; i++) {
		float part[32][4];
		int parts = ce_house_parts(d, d->turn[i].x, d->turn[i].y, part, 32);
		for (int k = 0; ok && k < parts; k++) {
			float qx[4] = { part[k][0], part[k][2], part[k][2], part[k][0] }, qy[4] = { part[k][1], part[k][1], part[k][3], part[k][3] };
			int spots = 0, had = c->rooms;
			for (int j = 0; j < 4; j++) {
				ce_turn_point(&d->turn[i], false, &qx[j], &qy[j]);
				spot[spots][0] = qx[j], spot[spots++][1] = qy[j];
			}
			for (int j = 0; ok && j < had; j++) {
				const struct cl_room o = c->room[j];
				if (o.kind != CL_PLAIN || o.floor > 0.01f || o.n < 3 || !(o.raw ? o.ceil_tex == CL_TEX_SKY : outdoors(&o)))
					continue;
				float x[CL_ROOM_CORNERS + 2], y[CL_ROOM_CORNERS + 2];
				if (without(c, &o, qx, qy, x, y, spot, &spots, &ok))
					c->room[j].n = 0;
			}
			int m = 0;
			for (int j = 0; j < c->rooms; j++)
				if (c->room[j].n)
					c->room[m++] = c->room[j];
			c->rooms = m;
		}
		int n = 0;
		for (int j = 0; j < c->decos; j++) {
			float x = c->deco[j].x, y = c->deco[j].y;
			ce_turn_point(&d->turn[i], true, &x, &y);
			if (!in_parts(part, parts, x, y))
				c->deco[n++] = c->deco[j];
		}
		c->decos = n;
	}
	free(spot);
}

/* is there only land under the house where it stands turned by `t`, or its own floor? */
static bool turn_fits(const struct cl_design *d, float part[][4], int parts, const struct cl_turn_at *t, int self, const char **why)
{
	for (int k = 0; k < parts; k++) {
		float w = part[k][2] - part[k][0] - 0.1f, h = part[k][3] - part[k][1] - 0.1f;
		int nx = (int)ceilf(w / 0.4f), ny = (int)ceilf(h / 0.4f);
		for (int i = 0; i <= nx; i++)
			for (int j = 0; j <= ny; j++) {
				float x = part[k][0] + 0.05f + w * (float)i / (float)nx, y = part[k][1] + 0.05f + h * (float)j / (float)ny;
				ce_turn_point(t, false, &x, &y);
				if (x < CE_GRID || y < CE_GRID || x > CE_FAR || y > CE_FAR) {
					*why = tr("It would reach over the edge of the plan.");
					return false;
				}
				int other = ce_turn_hit(d, x, y);
				int at = ce_room_on(d, x, y, 0);
				const struct cl_room *r = at >= 0 ? &d->room[at] : NULL;
				if ((other >= 0 && other != self) || (!in_parts(part, parts, x, y) &&
				    (!r || !outdoors(r) || r->floor > 0.01f || ce_bridge_at(d, x, y) >= 0))) {
					*why = tr("Something is in the way: there is only room for it on the land.");
					return false;
				}
			}
	}
	return true;
}

bool ce_house_turn(struct cl_design *d, float x, float y, float angle, const char **why)
{
	float part[32][4];
	int parts = ce_house_parts(d, x, y, part, 32);
	if (!parts) {
		*why = tr("No house there.");
		return false;
	}
	struct cl_turn_at t = { 0.5f * (part[0][0] + part[0][2]), 0.5f * (part[0][1] + part[0][3]), remainderf(angle, 6.2831853f) };
	int self = -1;
	for (int i = 0; i < d->turns; i++)
		if (in_parts(part, parts, d->turn[i].x, d->turn[i].y))
			self = i;
	if (fabsf(t.angle) < 0.008f) {                          /* (straight again) */
		if (self >= 0)
			d->turn[self] = d->turn[--d->turns];
		return true;
	}
	if (self < 0 && d->turns >= CE_TURNS) {
		*why = tr("No more houses can be turned.");
		return false;
	}
	if (reaches_out(d, part, parts)) {
		*why = tr("Its cellar reaches out from under it: it cannot be turned.");
		return false;
	}
	if (!turn_fits(d, part, parts, &t, self, why))
		return false;
	if (self < 0)
		self = d->turns++;
	d->turn[self] = t;
	return true;
}

bool ce_house_move(struct cl_design *d, float x, float y, float dx, float dy, const char **why)
{
	float part[32][4];
	int parts = ce_house_parts(d, x, y, part, 32);
	if (!parts) {
		*why = tr("No house there.");
		return false;
	}
	if (reaches_out(d, part, parts)) {
		*why = tr("Its cellar reaches out from under it: it cannot be carried.");
		return false;
	}
	struct cl_design *was = malloc(sizeof *was), *h = calloc(1, sizeof *h);
	if (!was || !h) {
		free(was);
		free(h);
		*why = tr("Out of memory.");
		return false;
	}
	*was = *d;
	int self = -1;
	for (int i = 0; i < d->turns; i++)
		if (in_parts(part, parts, d->turn[i].x, d->turn[i].y))
			self = i;
	take(d, h, part, parts);
	merge_ground(d);
	bool ok = true;
	for (int k = 0; ok && k < parts; k++) {
		float a = part[k][0] + dx, b = part[k][1] + dy, c = part[k][2] + dx, e = part[k][3] + dy;
		int found;
		if (a < CE_GRID || b < CE_GRID || c > CE_FAR || e > CE_FAR) {
			*why = tr("It would reach over the edge of the plan.");
			ok = false;
		} else {
			ok = cut(d, a, b, c, e, 0.0f, CL_SKY_H + 3.0f, outdoors, &found, why);
			if (ok)
				clear_decos(d, a, b, c, e);
		}
	}
	for (int i = 0; ok && i < h->rooms; i++) {
		struct cl_room r = h->room[i];
		for (int k = 0; k < r.n; k++)
			r.x[k] += dx, r.y[k] += dy;
		if (ce_overlaps(d, &r, -1) || d->rooms >= CL_SECTORS) {
			*why = tr("Something is in the way.");
			ok = false;
		} else {
			d->room[d->rooms++] = r;
		}
	}
	if (ok) {
		for (int i = 0; i < h->items; i++) {
			h->item[i].x += dx, h->item[i].y += dy;
			d->item[d->items++] = h->item[i];
		}
		for (int i = 0; i < h->foes; i++) {
			h->foe[i].x += dx, h->foe[i].y += dy;
			d->foe[d->foes++] = h->foe[i];
		}
		for (int i = 0; i < h->decos; i++) {
			h->deco[i].x += dx, h->deco[i].y += dy;
			d->deco[d->decos++] = h->deco[i];
		}
		for (int i = 0; i < h->roofs; i++) {
			h->roof[i].x0 += dx, h->roof[i].x1 += dx, h->roof[i].y0 += dy, h->roof[i].y1 += dy;
			d->roof[d->roofs++] = h->roof[i];
		}
		for (int i = 0; i < h->pieces; i++) {
			struct cl_piece_at p = h->piece[i];
			bool along_x = p.dir < CL_DIR_EAST;
			p.a += along_x ? dx : dy;
			p.b += along_x ? dx : dy;
			p.wall += along_x ? dy : dx;
			d->piece[d->pieces++] = p;
		}
		for (int i = 0; i < d->rounds; i++)
			if (in_parts(part, parts, d->round[i].x, d->round[i].y))
				d->round[i].x += dx, d->round[i].y += dy;
		for (int i = 0; i < d->sites; i++)
			if (in_parts(part, parts, d->site[i].x, d->site[i].y))
				d->site[i].x += dx, d->site[i].y += dy;
		if (in_parts(part, parts, d->start_x, d->start_y))
			d->start_x += dx, d->start_y += dy;
		if (self >= 0) {
			d->turn[self].x += dx, d->turn[self].y += dy;
			float to[32][4];
			for (int k = 0; k < parts; k++)
				to[k][0] = part[k][0] + dx, to[k][1] = part[k][1] + dy, to[k][2] = part[k][2] + dx, to[k][3] = part[k][3] + dy;
			ok = turn_fits(d, to, parts, &d->turn[self], self, why);
		}
	}
	if (!ok)
		*d = *was;
	free(was);
	free(h);
	return ok;
}
