/* cellaredit.c - see cellaredit.h. */
#include "cellaredit.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FILE_MAX 65536

void ce_new(struct cl_design *d)
{
	memset(d, 0, sizeof *d);
	d->room[0] = (struct cl_room){ .x0 = 2, .y0 = 2, .x1 = 8, .y1 = 7, .height = 2.5f, .light = 0.7f, .style = CL_ST_BRICK };
	d->room[1] = (struct cl_room){ .x0 = 8, .y0 = 4, .x1 = 8.5f, .y1 = 5.5f, .height = 2.0f, .light = 0.6f, .style = CL_ST_STONE, .kind = CL_DOOR };
	d->room[2] = (struct cl_room){ .x0 = 8.5f, .y0 = 3.5f, .x1 = 11, .y1 = 6, .height = 2.5f, .light = 1.0f, .style = CL_ST_STONE, .kind = CL_EXIT };
	d->rooms = 3;
	d->start_x = 3;
	d->start_y = 4.5f;
	d->foes = 1;
	d->foe[0] = (struct cl_foe_at){ .x = 6.5f, .y = 3, .type = CL_F_MOUSE };
}

int ce_room_at(const struct cl_design *d, float x, float y)
{
	for (int i = 0; i < d->rooms; i++)
		if (x > d->room[i].x0 && x < d->room[i].x1 && y > d->room[i].y0 && y < d->room[i].y1)
			return i;
	return -1;
}

bool ce_overlaps(const struct cl_design *d, const struct cl_room *r, int but)
{
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *o = &d->room[i];
		if (i != but && r->x0 < o->x1 - 1e-3f && o->x0 < r->x1 - 1e-3f && r->y0 < o->y1 - 1e-3f && o->y0 < r->y1 - 1e-3f)
			return true;
	}
	return false;
}

static bool in_room(const struct cl_room *r, float x, float y)
{
	return x > r->x0 && x < r->x1 && y > r->y0 && y < r->y1;
}

void ce_room_delete(struct cl_design *d, int i)
{
	if (i < 0 || i >= d->rooms)
		return;
	const struct cl_room r = d->room[i];
	int n = 0;
	for (int k = 0; k < d->items; k++)
		if (!in_room(&r, d->item[k].x, d->item[k].y))
			d->item[n++] = d->item[k];
	d->items = n;
	n = 0;
	for (int k = 0; k < d->foes; k++)
		if (!in_room(&r, d->foe[k].x, d->foe[k].y))
			d->foe[n++] = d->foe[k];
	d->foes = n;
	memmove(&d->room[i], &d->room[i + 1], (size_t)(d->rooms - i - 1) * sizeof d->room[0]);
	d->rooms--;
}

/* ---- the file -------------------------------------------------------------------------------------------------------- */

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
	for (const char *p = text; *p && !bad;) {
		const char *end = strchr(p, '\n');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		char l[200], junk;
		if (len >= sizeof l) {
			bad = "a line too long";
			break;
		}
		memcpy(l, p, len);
		l[len] = '\0';
		p += len + (end != NULL);
		line++;
		if (line == 1) {
			if (strcmp(l, "cellar-level 1"))
				bad = "not a level of Tom's Cellar";
			continue;
		}
		struct cl_room r;
		struct cl_item it = { 0 };
		struct cl_foe_at f;
		float x, y, yaw;
		if (!len || l[0] == '#')
			continue;
		if (sscanf(l, "start %f %f %f %c", &x, &y, &yaw, &junk) == 3) {
			if (!within(x, 0.5f, CE_FAR) || !within(y, 0.5f, CE_FAR) || !within(yaw, -7, 7))
				bad = "the start is out of range";
			d->start_x = x;
			d->start_y = y;
			d->start_yaw = yaw;
		} else if (sscanf(l, "room %f %f %f %f %f %f %f %f %d %d %d %c", &r.x0, &r.y0, &r.x1, &r.y1, &r.floor, &r.height, &r.top, &r.light, &r.style,
		                  &r.kind, &r.key, &junk) == 11) {
			if (d->rooms >= CL_SECTORS || !within(r.x0, 0.5f, CE_FAR) || !within(r.y0, 0.5f, CE_FAR) || !within(r.x1, r.x0 + 0.49f, CE_FAR) ||
			    !within(r.y1, r.y0 + 0.49f, CE_FAR) || !within(r.floor, -3, 3) || !within(r.height, 0.5f, 6) || !within(r.top, -3, 4) ||
			    !within(r.light, 0.1f, 1) || r.style < 0 || r.style >= CL_ST_N || r.kind < CL_PLAIN || r.kind > CL_EXIT || r.key < CL_KEY_NONE ||
			    r.key > CL_KEY_RED || ce_overlaps(d, &r, -1))
				bad = "a room that cannot be";
			else
				d->room[d->rooms++] = r;
		} else if (sscanf(l, "item %f %f %d %d %c", &it.x, &it.y, &it.kind, &it.key, &junk) == 4) {
			if (d->items >= CL_ITEMS || !within(it.x, 0.5f, CE_FAR) || !within(it.y, 0.5f, CE_FAR) || it.kind < 0 || it.kind >= CL_IT_N ||
			    it.key < CL_KEY_NONE || it.key > CL_KEY_RED || (it.kind == CL_IT_KEY && !it.key))
				bad = "a thing that cannot be";
			else
				d->item[d->items++] = it;
		} else if (sscanf(l, "foe %f %f %d %d %c", &f.x, &f.y, &f.type, &f.from, &junk) == 4) {
			if (d->foes >= CL_FOES || !within(f.x, 0.5f, CE_FAR) || !within(f.y, 0.5f, CE_FAR) || f.type < 0 || f.type >= CL_F_N || f.from < 0 ||
			    f.from >= CL_SKILLS)
				bad = "an enemy that cannot be";
			else
				d->foe[d->foes++] = f;
		} else {
			bad = "a line that is not understood";
		}
	}
	if (!bad && line == 0)
		bad = "an empty file";
	if (bad)
		snprintf(err, n_err, "Line %d: %s.", line, bad);
	else
		*out = *d;
	free(d);
	return !bad;
}

int ce_print(const struct cl_design *d, char *out, size_t n)
{
	size_t at = 0;
#define PUT(...) do { int w_ = snprintf(out + at, n - at, __VA_ARGS__); if (w_ < 0 || (size_t)w_ >= n - at) return -1; at += (size_t)w_; } while (0)
	PUT("cellar-level 1\nstart %g %g %g\n", (double)d->start_x, (double)d->start_y, (double)d->start_yaw);
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		PUT("room %g %g %g %g %g %g %g %g %d %d %d\n", (double)r->x0, (double)r->y0, (double)r->x1, (double)r->y1, (double)r->floor, (double)r->height,
		    (double)r->top, (double)r->light, r->style, r->kind, r->key);
	}
	for (int i = 0; i < d->items; i++)
		PUT("item %g %g %d %d\n", (double)d->item[i].x, (double)d->item[i].y, d->item[i].kind, d->item[i].key);
	for (int i = 0; i < d->foes; i++)
		PUT("foe %g %g %d %d\n", (double)d->foe[i].x, (double)d->foe[i].y, d->foe[i].type, d->foe[i].from);
#undef PUT
	return (int)at;
}

bool ce_load(struct cl_design *d, const char *path, char *err, size_t n_err)
{
	FILE *f = fopen(path, "r");
	if (!f) {
		snprintf(err, n_err, "Cannot open it: %s.", strerror(errno));
		return false;
	}
	char *text = malloc(FILE_MAX + 1);
	size_t got = text ? fread(text, 1, FILE_MAX + 1, f) : 0;
	bool ok = text && !ferror(f) && got <= FILE_MAX;
	fclose(f);
	if (!ok)
		snprintf(err, n_err, "Cannot read it.");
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
		snprintf(err, n_err, "Cannot save: %s.", strerror(errno));
	free(text);
	return ok;
}

/* ---- what is wrong with it ------------------------------------------------------------------------------------------- */

const char *ce_check(const struct cl_design *d, int *room)
{
	int dummy;
	room = room ? room : &dummy;
	*room = -1;
	if (!d->rooms)
		return "There are no rooms.";
	int start = ce_room_at(d, d->start_x, d->start_y);
	if (start < 0)
		return "The start is not inside a room.";
	int exits = 0;
	for (int i = 0; i < d->rooms; i++) {
		const struct cl_room *r = &d->room[i];
		exits += r->kind == CL_EXIT;
		*room = i;
		if (r->height < CL_HEIGHT)
			return "That room is too low for Tom (at least 0.9).";
		if (r->kind == CL_LIFT && r->top <= r->floor)
			return "A lift's top must be above its floor.";
		if (ce_overlaps(d, r, i))
			return "Two rooms lie on each other.";
	}
	*room = -1;
	if (!exits)
		return "There is no way out: make a room an Exit.";
	for (int i = 0; i < d->items; i++)
		if (ce_room_at(d, d->item[i].x, d->item[i].y) < 0)
			return "A thing lies outside the rooms.";
	for (int i = 0; i < d->foes; i++)
		if (ce_room_at(d, d->foe[i].x, d->foe[i].y) < 0)
			return "An enemy stands outside the rooms.";
	struct cl_map *m = malloc(sizeof *m);
	if (!m)
		return "Out of memory.";
	cl_map_design(m, d, CL_TIGER);
	for (int i = 0; i < m->n; i++)
		if (m->s[i].n >= CL_EDGES) {
			*room = i;
			free(m);
			return "Too many rooms touch that one.";
		}
	/* can the way out be walked to, picking the keys up on the way? */
	bool seen[CL_SECTORS] = { false }, out = false, more = true;
	unsigned keys = 0;
	seen[start] = true;
	while (more) {
		more = false;
		for (int i = 0; i < d->items; i++) {
			int at = ce_room_at(d, d->item[i].x, d->item[i].y);
			if (d->item[i].kind == CL_IT_KEY && at >= 0 && seen[at] && !(keys & 1u << d->item[i].key)) {
				keys |= 1u << d->item[i].key;
				more = true;
			}
		}
		for (int a = 0; a < m->n; a++)
			for (int k = 0; seen[a] && k < m->s[a].n; k++) {
				int b = m->s[a].next[k];
				if (b < 0 || seen[b])
					continue;
				const struct cl_sector *s = &m->s[a], *o = &m->s[b];
				if (o->kind == CL_DOOR && o->key && !(keys & 1u << o->key))
					continue;
				int l = (k + 1) % s->n;
				float sf = s->kind == CL_LIFT ? s->high : s->floor, of = o->kind == CL_LIFT ? o->low : o->floor;
				float sc = s->kind == CL_DOOR ? s->high : s->ceil, oc = o->kind == CL_DOOR ? o->high : o->ceil;
				if (hypotf(s->x[l] - s->x[k], s->y[l] - s->y[k]) < CL_RADIUS * 2.0f)
					continue;
				/* a lift: from either of its heights */
				bool step = of <= sf + CL_STEP || (s->kind == CL_LIFT && o->floor <= s->low + CL_STEP);
				if (step && fminf(sc, oc) - fmaxf(s->kind == CL_LIFT ? s->low : sf, of) >= CL_HEIGHT) {
					seen[b] = true;
					more = true;
					out |= o->kind == CL_EXIT;
				}
			}
	}
	free(m);
	out |= d->room[start].kind == CL_EXIT;
	return out ? NULL : "Tom cannot get to the way out (a step too high, a gap, or a missing key).";
}
