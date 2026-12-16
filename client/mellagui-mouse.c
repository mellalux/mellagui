/*
 * mellagui-mouse: the quarry of Tom's mouse hunt. A mouse is a small see-through window (app id "mellagui.mouse", 96 x 56) that the compositor keeps
 * where this program says, like Tom's (src/wm_pet.c: `place` / `perch` of mellagui_menu_v1, the `ledges` it is sent, the floor's width `tom-span`);
 * it is started by the hunt (the cat's right-click menu), runs about the floor and the tops of the windows, and is told by `crowd` where the cats
 * are (menu.h). It cannot climb: it falls off the edge of a window when it flees, never goes up.
 *
 *   - Not noticing a cat: it wanders (sit, sniff, run a little, nibble). A cat that comes slowly (stalks) is noticed late, one that runs or lunges at
 *     once; a mouse nibbling notices half as well. `alert` runs up to 1 and the mouse flees: away from the cat, fast (faster than Tom runs), over the
 *     edge of a window, off the end of the floor - which is a getaway: the program ends, the compositor counts a mouse that got away.
 *   - The hole: while a hunt is on the compositor says where the mouse hole is (the read-only setting `tom-hole`, from the floor's left end; -1 = none)
 *     and `mellagui-mouse --hole` is the window that shows it (app id "mellagui.mousehole", only painted). With a hole the floor's ends are walls: a
 *     mouse that flees runs to the hole (the way that does not go past the cat, else it darts past him now and then) and is gone when it gets there -
 *     a getaway; at a wall it turns round. Without one (a mouse started by hand) the end of the floor is the way out. A mouse comes out of the hole.
 *   - Taken by the middle of the back (the compositor carries the window, `held`): it hangs, and put down it is dazed for a moment - the user can put it
 *     in front of the cat.
 *   - Caught: Tom's `catch` (the compositor decides) closes the window, which ends the program.
 *
 * Usage: mellagui-mouse [--seed N] | --selftest | --shot FILE.ppm POSE   ($MELLAGUI_MOUSE_DUMP: a line for the tests; $MELLAGUI_MOUSE_CALM: it never notices a cat)
 */
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "meow.h"
#include "wlwin.h"
#include "../src/protocol.h"
#include "../src/util.h"
#include "../src/wlc.h"

#define W LM_MOUSE_W
#define H LM_MOUSE_H
#define GY (H - 1 - FEET_UP)            /* the row of the feet */
#define FEET_UP 8                       /* the feet are this far above the window's bottom edge (as the cat's paws: z = top - FEET_UP on a window) */
#define PI_F 3.14159265f
#define GRAVITY 1500.0f
#define WALK_PXS 70.0f                  /* pixels a second */
#define DART_PXS 150.0f                 /* a dart: quick, in short runs */
#define FLEE_PXS 310.0f                 /* faster than Tom runs (1.15 m/s of 140 px = 161) */
#define LEDGE_MAX 24
#define CAT_MAX 12
#define NONE (-1000.0f)
#define FOOD_STAND 58.0f                /* its middle from the bowl's while it eats */
#define NOTICE_FAST 420.0f              /* how far a running cat is seen ... */
#define NOTICE_SLOW 300.0f              /* ... and a stalking one */

enum { M_SIT, M_RUN, M_NIBBLE, M_FLEE, M_FALL, M_HELD, M_DAZE, M_STATES };
static const char *const state_name[M_STATES] = { "sit", "run", "nibble", "flee", "fall", "held", "daze" };

struct ledge { int id; float wx, x0, x1, top, wr, bot; int sides; };
struct cat { float x, y, w; int on; float seen_x, speed, seen_t; };   /* as `crowd` said; speed in pixels a second along the footing */

struct mouse {
	uint32_t rng;
	int state;
	float time, wait;
	float x, z;                     /* the window's left edge along the floor, and how high above the floor its bottom is */
	float dir;                      /* 1 faces right, -1 left */
	float vz, vx;                   /* falling */
	int on;                         /* a window's id, 0 the floor */
	float on_wx, on_top;
	float target;                   /* where the run goes (the middle, along the floor) */
	int coat;                       /* 0 brown, 1 grey, 2 cream: by the seed */
	float alert, twitch;            /* 0..1: the cat is noticed at 1; how sharp this mouse is (0.6 .. 1.5) */
	float phase, run, nib, up, daze, swing;     /* the picture */
	float clock;                    /* seconds since it was born */
	float span;
	float hole;                     /* where the mouse hole is (the middle along the floor), 0 none */
	float food;                     /* the middle of the cats' food bowl while there is food in it, 0 none */
	bool food_go, eating;           /* on its way to the bowl; nibbling at it */
	float now;                      /* the clock `crowd` is stamped with */
	struct ledge ledge[LEDGE_MAX];
	int nledge;
	struct cat cat[CAT_MAX];
	int ncat;
	bool gone;                      /* it got away */
	bool fled_off;                  /* the fall that is on was a leap off a window while fleeing */
	float fall_top;                 /* how high the fall began (a long one dazes) */
	int squeaks;                    /* counts up when it has something to say (it saw the cat); the program squeaks when it changes */
};

static float rnd(struct mouse *m)
{
	m->rng ^= m->rng << 13;
	m->rng ^= m->rng >> 17;
	m->rng ^= m->rng << 5;
	return (float)(m->rng >> 8) / 16777216.0f;
}

static float mid_of(const struct mouse *m) { return m->x + W * 0.5f; }

static void enter(struct mouse *m, int s)
{
	m->state = s;
	m->time = 0.0f;
}

/* ---- where it can stand ---------------------------------------------------------------------------------------------------------- */

static const struct ledge *ledge_of(const struct mouse *m, int id, float mid)
{
	for (int i = 0; i < m->nledge; i++)
		if (m->ledge[i].id == id && mid >= m->ledge[i].x0 + 6.0f && mid <= m->ledge[i].x1 - 6.0f)
			return &m->ledge[i];
	return NULL;
}

static const struct ledge *window_of(const struct mouse *m, int id)
{
	for (int i = 0; i < m->nledge; i++)
		if (m->ledge[i].id == id)
			return &m->ledge[i];
	return NULL;
}

/* The height of the window's bottom while the mouse stands on `id` here; NONE when that window is not under it. */
static float support(const struct mouse *m)
{
	if (m->on <= 0)
		return 0.0f;
	const struct ledge *l = ledge_of(m, m->on, mid_of(m));
	return l ? l->top - FEET_UP : NONE;
}

/* Where a fall from `z` ends: the highest footing that is not above it. */
static float below(const struct mouse *m, float z, int *on)
{
	float best = 0.0f, mid = mid_of(m);
	*on = 0;
	for (int i = 0; i < m->nledge; i++) {
		const struct ledge *l = &m->ledge[i];
		float h = l->top - FEET_UP;
		if (mid >= l->x0 + 6.0f && mid <= l->x1 - 6.0f && h <= z + 0.5f && h > best) {
			best = h;
			*on = l->id;
		}
	}
	return best;
}

static void land(struct mouse *m, int on, float z)
{
	m->on = on;
	m->z = z;
	m->vz = m->vx = 0.0f;
	if (on > 0) {
		const struct ledge *l = window_of(m, on);
		if (l) {
			m->on_wx = l->wx;
			m->on_top = l->top;
		}
	} else {
		m->on_wx = m->on_top = 0.0f;
	}
}

static void ledges_set(struct mouse *m, const struct ledge *list, int n)
{
	m->nledge = LM_MIN(n, LEDGE_MAX);
	if (m->nledge > 0)
		memcpy(m->ledge, list, (size_t)m->nledge * sizeof(list[0]));
	if (m->on <= 0 || m->state == M_HELD)
		return;
	const struct ledge *l = window_of(m, m->on);
	if (!l)
		return;                 /* gone: it finds out by itself */
	float d = l->wx - m->on_wx;
	m->x += d;
	m->target += d;
	m->on_wx = l->wx;
	m->on_top = l->top;
	m->z = l->top - FEET_UP;        /* (up and down with it) */
}

/* "x,y,on,w;..." (menu.h `crowd`): the cats. x is from the footing's left edge (the window's, or the floor's), y above it. */
static void crowd_set(struct mouse *m, const char *list, float now)
{
	struct cat old[CAT_MAX];
	int nold = m->ncat;
	memcpy(old, m->cat, sizeof(old));
	m->ncat = 0;
	int x, y, on, w, used;
	while (m->ncat < CAT_MAX && sscanf(list, "%d,%d,%d,%d;%n", &x, &y, &on, &w, &used) == 4) {
		struct cat c = { (float)x, (float)y, (float)w, on, (float)x, 0.0f, now };
		int best = -1;
		float bd = 90.0f;                       /* the same cat as before: the nearest one that is on the same footing */
		for (int i = 0; i < nold; i++)
			if (old[i].on == on && fabsf(old[i].x - c.x) < bd) {
				bd = fabsf(old[i].x - c.x);
				best = i;
			}
		if (best >= 0) {
			float dt = now - old[best].seen_t;
			float v = dt > 0.02f ? fabsf(c.x - old[best].x) / dt : old[best].speed;
			c.speed = old[best].speed + (v - old[best].speed) * 0.6f;
		}
		m->cat[m->ncat++] = c;
		list += used;
	}
}

/* ---- what it does ---------------------------------------------------------------------------------------------------------------- */

/* The cat that matters: on the same footing, near the ground (not in the air over it), the nearest. NULL none. d = along the footing from the mouse's middle. */
static const struct cat *cat_near(const struct mouse *m, float *d)
{
	const struct cat *best = NULL;
	float mid = m->x - (m->on > 0 ? m->on_wx : 0.0f) + W * 0.5f;
	for (int i = 0; i < m->ncat; i++) {
		const struct cat *c = &m->cat[i];
		if (c->on != m->on || c->y > 130.0f)
			continue;
		float dd = c->x + c->w * 0.5f - mid;
		if (!best || fabsf(dd) < fabsf(*d)) {
			best = c;
			*d = dd;
		}
	}
	return best;
}

/* Where it may walk to: the middle stays in [lo, hi]. */
static void range_of(const struct mouse *m, float *lo, float *hi)
{
	*lo = 40.0f;
	*hi = m->span - 40.0f;
	if (m->on > 0) {
		const struct ledge *l = ledge_of(m, m->on, mid_of(m));
		if (l) {
			*lo = l->x0 + 24.0f;
			*hi = l->x1 - 24.0f;
		} else {
			*lo = *hi = mid_of(m);
		}
		if (*hi < *lo)
			*lo = *hi = (*lo + *hi) * 0.5f;
	}
}

static void pick_next(struct mouse *m)
{
	float r = rnd(m);
	m->wait = 0.6f + 1.8f * rnd(m);
	m->food_go = m->eating = false;
	if (m->food > 0.0f && m->on == 0 && rnd(m) < 0.6f) {        /* there is food in the cats' bowl: to the near side of it */
		m->target = m->food + (mid_of(m) < m->food ? -FOOD_STAND : FOOD_STAND);
		if (m->target < 30.0f)
			m->target = m->food + FOOD_STAND;
		m->food_go = true;
		enter(m, M_RUN);
	} else if (r < 0.55f) {                                            /* a dart: a short quick run, then it freezes and sniffs */
		float lo, hi, mid = mid_of(m);
		range_of(m, &lo, &hi);
		float way = rnd(m) < 0.7f ? m->dir : -m->dir;           /* (it goes on the way it faces more often than not) */
		float reach = 45.0f + 130.0f * rnd(m);
		if (m->hole > 0.0f && m->on == 0 && fabsf(mid - m->hole) < 220.0f && rnd(m) < 0.75f) {
			way = mid >= m->hole ? 1.0f : -1.0f;                /* (near its hole it ventures out from it, not back and forth) */
			reach = 90.0f + 200.0f * rnd(m);
		}
		m->target = mid + way * reach;
		if (m->target < lo || m->target > hi)
			m->target = mid - way * (45.0f + 100.0f * rnd(m));
		m->target = m->target < lo ? lo : m->target > hi ? hi : m->target;
		if (fabsf(m->target - mid) < 30.0f)
			m->target = mid + (mid < (lo + hi) * 0.5f ? 60.0f : -60.0f);
		m->target = m->target < lo ? lo : m->target > hi ? hi : m->target;
		enter(m, M_RUN);
	} else if (r < 0.80f) {
		m->wait = 1.6f + 2.2f * rnd(m);
		enter(m, M_NIBBLE);
	} else {
		m->wait = 1.0f + 2.4f * rnd(m);                         /* up on its hind legs, nose going */
		enter(m, M_SIT);
	}
}

static float toward(float v, float to, float step)
{
	return v < to ? LM_MIN(v + step, to) : LM_MAX(v - step, to);
}

/* How much of the cat's coming the mouse takes in this second, 0 .. about 2. */
static float noticing(const struct mouse *m, const struct cat *c, float d)
{
	float dist = fabsf(d), speed = c->speed;
	float k = m->twitch * (m->state == M_NIBBLE ? 0.8f : 1.0f);
	if (dist < 70.0f)
		return 3.0f * k;                                                /* on top of it */
	if (speed > 110.0f)                                                 /* running, a lunge */
		return dist < NOTICE_FAST ? 1.8f * k * (1.0f - dist / NOTICE_FAST) + 0.2f * k : 0.0f;
	if (dist < NOTICE_SLOW && speed > 10.0f)                            /* a stalk: slowly; a cat that sits still is not seen as a danger */
		return (speed > 30.0f ? 1.2f : 0.2f) * k * (1.0f - dist / NOTICE_SLOW);
	return 0.0f;
}

/* Which way a mouse on the floor runs: `away` is the way from the cat (0 = no cat). With a hole: to the hole when that is not past the cat, else away from the
 * cat - and when there is no room that way (a wall) or by chance, past him. */
static float flee_way(struct mouse *m, float away)
{
	float mid = mid_of(m);
	if (m->on > 0 || m->hole <= 0.0f)
		return away >= 0.0f ? 1.0f : -1.0f;
	float to_hole = m->hole >= mid ? 1.0f : -1.0f;
	if (away == 0.0f || to_hole == (away >= 0.0f ? 1.0f : -1.0f))
		return to_hole;
	bool wall = away > 0.0f ? mid > m->span - 80.0f : mid < 80.0f;
	return wall || rnd(m) < 0.3f ? to_hole : (away >= 0.0f ? 1.0f : -1.0f);
}

static void flee_start(struct mouse *m, float away)
{
	m->dir = flee_way(m, away);
	m->alert = 1.0f;
	m->food_go = m->eating = false;
	m->squeaks++;
	enter(m, M_FLEE);
}

static void step(struct mouse *m, float dt)
{
	m->clock += dt;
	m->time += dt;
	m->now += dt;
	for (int i = 0; i < m->ncat; i++)
		if (m->now - m->cat[i].seen_t > 0.35f)
			m->cat[i].speed *= 1.0f - LM_MIN(dt * 6.0f, 1.0f);              /* (no news = it stands still) */
	if (m->state == M_HELD) {
		m->run = m->nib = m->up = 0.0f;
		m->alert = 0.0f;
		return;
	}
	if (m->state == M_FALL) {
		float was = m->z;
		m->fall_top = LM_MAX(m->fall_top, m->z);
		m->vz -= GRAVITY * dt;
		m->z += m->vz * dt;
		m->x += m->vx * dt;
		m->run = toward(m->run, 0.0f, dt * 4.0f);
		if (m->vz <= 0.0f) {
			int on;
			float h = below(m, was, &on);
			if (m->z <= h) {
				float drop = m->fall_top - h;
				bool leapt = m->fled_off;
				m->fled_off = false;
				land(m, on, h);
				if (leapt) {
					float d = 0.0f;
					const struct cat *c = cat_near(m, &d);
					m->dir = flee_way(m, c ? -d : m->dir);
					enter(m, M_FLEE);       /* (it runs on: the cat is still behind it) */
				}
				else if (drop > 120.0f) {
					m->daze = 1.0f;
					m->wait = 0.8f;
					enter(m, M_DAZE);
				} else {
					pick_next(m);
				}
			}
		}
		return;
	}
	float under = support(m);                                               /* its window went from under it */
	if (m->on > 0 && under == NONE) {
		m->on = 0;
		m->vz = m->vx = 0.0f;
		m->fall_top = m->z;
		enter(m, M_FALL);
		return;
	}
	if (m->on > 0)
		m->z = under;
	m->twitch = m->twitch;
	float d = 0.0f;
	const struct cat *c = m->state == M_DAZE ? NULL : cat_near(m, &d);
	if (c) {
		float gain = noticing(m, c, d);
		m->alert = gain > 0.0f ? LM_MIN(m->alert + gain * dt, 1.2f) : LM_MAX(m->alert - 0.35f * dt, 0.0f);
		if (m->alert >= 1.0f && m->state != M_FLEE)
			flee_start(m, -d);
	} else if (m->state != M_FLEE) {
		m->alert = LM_MAX(m->alert - 0.5f * dt, 0.0f);
	}
	if (m->state == M_NIBBLE && m->eating)          /* at the bowl it stands up to the rim, the head over it */
		m->up = toward(m->up, 0.9f, dt * 5.0f);
	else
		m->up = toward(m->up, m->alert > 0.3f || m->state == M_SIT ? LM_MIN(m->alert * 1.5f, 1.0f) * 0.5f + (m->state == M_SIT ? 0.5f : 0.0f) : 0.0f, dt * 5.0f);
	switch (m->state) {
	case M_DAZE:
		m->run = m->nib = 0.0f;
		m->daze = 1.0f;
		m->alert = 0.0f;
		if (m->time >= 1.6f) {
			m->daze = 0.0f;
			pick_next(m);
		}
		break;
	case M_SIT:
		m->run = toward(m->run, 0.0f, dt * 6.0f);
		m->nib = toward(m->nib, 0.0f, dt * 5.0f);
		if (m->time >= m->wait)
			pick_next(m);
		break;
	case M_NIBBLE:
		m->run = toward(m->run, 0.0f, dt * 6.0f);
		m->nib = toward(m->nib, m->eating ? 0.0f : 1.0f, dt * 5.0f);        /* (head down only for a crumb on the floor) */
		m->phase += dt * 22.0f;
		if (m->time >= m->wait || (m->eating && m->food <= 0.0f)) {
			m->nib = 0.0f;
			pick_next(m);
		}
		break;
	case M_RUN: {
		float mid = mid_of(m), left = fabsf(m->target - mid), stepx = LM_MIN(DART_PXS * dt, left);
		m->nib = toward(m->nib, 0.0f, dt * 6.0f);
		m->dir = m->target >= mid ? 1.0f : -1.0f;
		m->x += m->dir * stepx;
		m->run = toward(m->run, 0.55f, dt * 6.0f);
		m->phase += stepx * 0.42f;                              /* (little legs: a quick patter) */
		if (left < 2.0f && m->food_go && m->food > 0.0f) {
			m->dir = m->food >= mid_of(m) ? 1.0f : -1.0f;
			m->food_go = false;
			m->eating = true;
			m->wait = 3.0f + 4.0f * rnd(m);
			enter(m, M_NIBBLE);
		} else if (left < 2.0f) {
			m->food_go = false;
			m->wait = 0.8f + 1.8f * rnd(m);
			enter(m, M_SIT);
		}
		break;
	}
	case M_FLEE: {
		float lo, hi, mid = mid_of(m);
		range_of(m, &lo, &hi);
		m->nib = 0.0f;
		m->run = toward(m->run, 1.0f, dt * 10.0f);
		m->x += m->dir * FLEE_PXS * dt;
		m->phase += FLEE_PXS * dt * 0.2f;
		mid = mid_of(m);
		if (m->on > 0) {
			const struct ledge *l = window_of(m, m->on);
			if (!l || mid < l->x0 + 6.0f || mid > l->x1 - 6.0f) {   /* off the edge: a leap down, running on */
				m->vx = m->dir * FLEE_PXS * 0.8f;
				m->vz = 120.0f;
				m->on = 0;
				m->fled_off = true;
				m->fall_top = m->z;
				enter(m, M_FALL);
			}
		} else if (m->hole > 0.0f) {
			if (fabsf(mid - m->hole) < 14.0f)
				m->gone = true;                                     /* into the hole: it got away */
			else if (mid < 40.0f || mid > m->span - 40.0f)
				m->dir = mid < 40.0f ? 1.0f : -1.0f;                /* a wall: round and back, past the cat if need be */
		} else if (mid < 8.0f || mid > m->span - 8.0f) {
			m->gone = true;                                         /* off the end of the floor: it got away */
		}
		if (c && m->time > 1.0f && fabsf(d) > NOTICE_FAST + 80.0f && m->alert < 0.3f) {
			m->wait = 1.0f;
			enter(m, M_SIT);
		}
		if (!c && m->time > 1.5f)
			enter(m, M_SIT);
		m->alert = c ? LM_MAX(m->alert - 0.4f * dt, 0.5f) : m->alert;
		break;
	}
	default:
		break;
	}
	m->swing = toward(m->swing, 0.0f, dt * 2.0f);
}

/* ---- the picture ----------------------------------------------------------------------------------------------------------------- */

struct pix { float r, g, b, a; };                       /* premultiplied */

static struct pix g_img[H][W];

static void put(int x, int y, float r, float g, float b, float cov)
{
	if (x < 0 || y < 0 || x >= W || y >= H || cov <= 0.0f)
		return;
	cov = cov > 1.0f ? 1.0f : cov;
	struct pix *p = &g_img[y][x];
	p->r = r * cov + p->r * (1.0f - cov);
	p->g = g * cov + p->g * (1.0f - cov);
	p->b = b * cov + p->b * (1.0f - cov);
	p->a = cov + p->a * (1.0f - cov);
}

static void cap(float x0, float y0, float x1, float y1, float r0, float r1, const float *col, float grow)
{
	float minx = LM_MIN(x0, x1) - LM_MAX(r0, r1) - grow - 1.0f, maxx = LM_MAX(x0, x1) + LM_MAX(r0, r1) + grow + 1.0f;
	float miny = LM_MIN(y0, y1) - LM_MAX(r0, r1) - grow - 1.0f, maxy = LM_MAX(y0, y1) + LM_MAX(r0, r1) + grow + 1.0f;
	float vx = x1 - x0, vy = y1 - y0, len2 = vx * vx + vy * vy;
	for (int y = (int)miny; y <= (int)maxy; y++)
		for (int x = (int)minx; x <= (int)maxx; x++) {
			float px = x + 0.5f - x0, py = y + 0.5f - y0;
			float t = len2 > 0.0f ? (px * vx + py * vy) / len2 : 0.0f;
			t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
			float dx = px - vx * t, dy = py - vy * t, d = sqrtf(dx * dx + dy * dy);
			float r = r0 + (r1 - r0) * t + grow;
			float cov = r - d + 0.5f;
			if (cov > 0.0f)
				put(x, y, col[0] * (grow > 0.0f ? 0.2f : 1.0f), col[1] * (grow > 0.0f ? 0.2f : 1.0f), col[2] * (grow > 0.0f ? 0.2f : 1.0f), cov);
		}
}

static const float COATS[3][2][3] = { { { 0.58f, 0.52f, 0.46f }, { 0.80f, 0.74f, 0.68f } }, { { 0.50f, 0.53f, 0.58f }, { 0.78f, 0.80f, 0.84f } }, { { 0.90f, 0.87f, 0.82f }, { 0.98f, 0.95f, 0.92f } } };
static const float PINK[3] = { 0.93f, 0.62f, 0.66f }, DARK[3] = { 0.10f, 0.08f, 0.08f }, WHITE[3] = { 0.95f, 0.95f, 0.95f };

#define SIT_TILT 0.42f                                  /* how far up it rears (radians) */

/*
 * The mouse is a few ellipsoids in space (x along it, y up from its feet, z towards the viewer; pixels), looked at from a little in front and a little above:
 * every part is met by the pixels' rays in closed form, the nearest hit wins (a depth buffer of SS x SS samples a pixel) and is lit.
 */
#define SS 3
#define YAW3 0.48f
#define PITCH3 0.17f

enum { MAT_FUR, MAT_BODY, MAT_SKIN, MAT_EAR, MAT_EYE, MAT_DAZED };

struct sample { float z, r, g, b; };
static struct sample g_smp[H * SS][W * SS];
static float g_cyaw, g_syaw, g_cpit, g_spit, g_base;

static void to_view(const float p[3], float out[3])
{
	float x = p[0] - 48.0f, z1 = p[2] * g_cyaw + x * g_syaw;
	out[0] = x * g_cyaw - p[2] * g_syaw;
	out[1] = p[1] * g_cpit - z1 * g_spit;
	out[2] = z1 * g_cpit + p[1] * g_spit;
}

static void from_view(const float v[3], float out[3])
{
	float y = v[1] * g_cpit + v[2] * g_spit, z1 = v[2] * g_cpit - v[1] * g_spit;
	out[0] = v[0] * g_cyaw + z1 * g_syaw;
	out[1] = y;
	out[2] = z1 * g_cyaw - v[0] * g_syaw;
}

/* One ellipsoid: middle (cx, cy, cz), half axes, turned by `rot` in the x-y plane. */
static void solid(float cx, float cy, float cz, float rx, float ry, float rz, float rot, int mat, const float *col, const float *col2)
{
	float mid[3] = { cx, cy, cz }, vm[3];
	to_view(mid, vm);
	float ext = LM_MAX(rx, LM_MAX(ry, rz)) + 1.0f, c = cosf(rot), s = sinf(rot);
	float scx = 48.0f + vm[0], scy = g_base - vm[1];
	int x0 = LM_MAX((int)((scx - ext) * SS), 0), x1 = LM_MIN((int)((scx + ext) * SS), W * SS - 1);
	int y0 = LM_MAX((int)((scy - ext) * SS), 0), y1 = LM_MIN((int)((scy + ext) * SS), H * SS - 1);
	float dv[3] = { 0.0f, 0.0f, -1.0f }, dm[3];
	from_view(dv, dm);
	float d[3] = { (dm[0] * c + dm[1] * s) / rx, (-dm[0] * s + dm[1] * c) / ry, dm[2] / rz };
	float A = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
	for (int py = y0; py <= y1; py++)
		for (int px = x0; px <= x1; px++) {
			float ov[3] = { ((float)px + 0.5f) / SS - 48.0f, g_base - ((float)py + 0.5f) / SS, 200.0f }, om[3];
			from_view(ov, om);
			float qx = om[0] + 48.0f - cx, qy = om[1] - cy, qz = om[2] - cz;
			float o[3] = { (qx * c + qy * s) / rx, (-qx * s + qy * c) / ry, qz / rz };
			float B = o[0] * d[0] + o[1] * d[1] + o[2] * d[2], C = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] - 1.0f, D = B * B - A * C;
			if (D < 0.0f)
				continue;
			float t = (-B - sqrtf(D)) / A, depth = 200.0f - t;
			struct sample *out = &g_smp[py][px];
			if (depth <= out->z)
				continue;
			float l[3] = { o[0] + d[0] * t, o[1] + d[1] * t, o[2] + d[2] * t };
			float ln[3] = { l[0] / rx, l[1] / ry, l[2] / rz };
			float nm[3] = { ln[0] * c - ln[1] * s, ln[0] * s + ln[1] * c, ln[2] }, n[3];
			float z1 = nm[2] * g_cyaw + nm[0] * g_syaw;
			n[0] = nm[0] * g_cyaw - nm[2] * g_syaw;
			n[1] = nm[1] * g_cpit - z1 * g_spit;
			n[2] = z1 * g_cpit + nm[1] * g_spit;
			float len = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
			n[0] /= len, n[1] /= len, n[2] /= len;
			const float *base = col;
			float mix = 0.0f, shine = 0.10f, gloss = 8.0f, grain = 1.0f;
			switch (mat) {
			case MAT_BODY:                                  /* the belly is lighter, with no line between */
				mix = LM_CLAMP((-l[1] - 0.20f) * 2.2f, 0.0f, 1.0f);
				grain = 0.94f + 0.06f * sinf(l[0] * 23.0f + sinf(l[1] * 17.0f) * 2.0f + l[2] * 9.0f);
				break;
			case MAT_FUR:
				grain = 0.95f + 0.05f * sinf(l[0] * 19.0f + l[1] * 13.0f);
				break;
			case MAT_EAR:                                   /* pink inside, on the side that is seen */
				mix = LM_CLAMP((0.62f - l[0] * l[0] - l[1] * l[1]) * 5.0f, 0.0f, 1.0f);
				break;
			case MAT_SKIN:
				shine = 0.22f;
				break;
			case MAT_EYE:
				shine = 0.95f, gloss = 40.0f;
				break;
			case MAT_DAZED:
				mix = fabsf(fabsf(l[0]) - fabsf(l[1])) < 0.28f ? 0.0f : 1.0f;
				break;
			}
			float diff = LM_MAX(-0.42f * n[0] + 0.72f * n[1] + 0.55f * n[2], 0.0f);
			float hz = LM_MAX(-0.24f * n[0] + 0.41f * n[1] + 0.88f * n[2], 0.0f), spec = shine * powf(hz, gloss);
			float lit = (0.40f + 0.72f * diff) * grain * (0.55f + 0.45f * LM_MIN(n[2] * 2.2f + 0.25f, 1.0f));       /* (darker where it turns away: the outline) */
			out->z = depth;
			out->r = (base[0] + (col2[0] - base[0]) * mix) * lit + spec;
			out->g = (base[1] + (col2[1] - base[1]) * mix) * lit + spec;
			out->b = (base[2] + (col2[2] - base[2]) * mix) * lit + spec;
		}
}

/* The same by the picture's own measures (x right, y DOWN), the front half turned up about the hind feet by `a` when it rears. */
static float g_gy, g_px, g_py, g_a;

static void part(bool rears, float x, float y, float z, float rx, float ry, float rz, float rot, int mat, const float *col, const float *col2)
{
	if (rears) {
		float dx = x - g_px, dy = y - g_py, c = cosf(g_a), s = sinf(g_a);
		x = g_px + dx * c - dy * s;
		y = g_py + dx * s + dy * c;
		rot += g_a;
	}
	solid(x, g_gy - y, z, rx, ry, rz, -rot, mat, col, col2);
}

static void whisker(float x0, float y0, float z0, float x1, float y1, float z1)
{
	float c = cosf(g_a), s = sinf(g_a), e[2][3] = { { x0, y0, z0 }, { x1, y1, z1 } }, p[2][2];
	for (int i = 0; i < 2; i++) {
		float dx = e[i][0] - g_px, dy = e[i][1] - g_py, v[3];
		float q[3] = { g_px + dx * c - dy * s, g_gy - (g_py + dx * s + dy * c), e[i][2] };
		to_view(q, v);
		p[i][0] = 48.0f + v[0];
		p[i][1] = g_base - v[1];
	}
	cap(p[0][0], p[0][1], p[1][0], p[1][1], 0.35f, 0.3f, WHITE, 0.0f);
}

/* The mouse facing right, the feet on row GY, into g_img. */
static void draw_mouse(const struct mouse *m, float t)
{
	const float *FUR = COATS[m->coat % 3][0], *BELLY = COATS[m->coat % 3][1];
	float run = m->run, nib = m->nib, up = m->up, ph = m->phase;
	bool held = m->state == M_HELD;
	float gy = (float)GY - (held ? 9.0f : 0.0f);
	float bounce = run > 0.2f ? fabsf(sinf(ph)) * 2.0f * run : 0.0f;
	float bx = 44.0f, by = gy - 12.0f - bounce + nib * 2.0f;
	float hx = 69.0f + run * 4.0f - nib * 3.0f, hy = by - 3.0f + nib * 9.0f - run * 2.0f;
	if (m->state == M_NIBBLE && m->eating)          /* munching */
		hy += 1.6f + 1.4f * sinf(t * 16.0f);
	float sw = held ? m->swing : 0.0f;
	bool sniff = m->state == M_SIT || m->alert > 0.3f;
	float twitch = sniff ? sinf(t * 31.0f) : (nib > 0.2f ? sinf(t * 22.0f) : 0.0f);   /* the nose and the whiskers never keep still */
	g_cyaw = cosf(YAW3), g_syaw = sinf(YAW3), g_cpit = cosf(PITCH3), g_spit = sinf(PITCH3);
	g_gy = gy;
	g_base = gy - 2.5f;
	g_px = 32.0f;
	g_py = gy;
	g_a = -up * SIT_TILT;
	for (int y = 0; y < H * SS; y++)
		for (int x = 0; x < W * SS; x++)
			g_smp[y][x].z = -1e9f;
	/* tail: long, thin and bare, trailing in a curve */
	float lx0 = bx - 23.0f, ly0 = by + 4.0f;
	for (int i = 1; i <= 34; i++) {
		float k = (float)i / 34.0f, n = k * 14.0f;
		float wave = sinf(ph * 0.5f + k * 5.0f + t * 2.0f * (1.0f + run)) * (1.5f + 3.0f * k) * (held ? 1.4f : 1.0f);
		float x = lx0 - n * 1.3f * (1.0f - 0.2f * run) + sw * k * 10.0f;
		float y = held ? ly0 + n * 1.5f + wave * 0.35f : LM_MIN(ly0 + n * 0.4f + wave * (run > 0.3f ? 0.5f : 1.0f) - run * 4.0f * k, gy - 1.0f);
		float r = 1.9f - 1.0f * k;
		part(false, x, y, 7.0f * sinf(k * 2.6f), r, r, r, 0.0f, MAT_SKIN, PINK, PINK);
	}
	/* feet: the hind ones long and flat; the front paws are tiny (at the chest when it rears, at the mouth when it nibbles, else on the ground) */
	for (int i = 0; i < 4; i++) {
		bool front = i < 2, far_ = !(i & 1);
		float z = far_ ? -8.0f : 8.5f;
		float off = sinf(ph + (front ? 0.0f : PI_F) + (far_ ? 1.2f : 0.0f)) * run * 8.0f;
		float lx = (front ? 60.0f : 30.0f) + off;
		float ly = gy - 2.0f - (held ? -3.0f : (off > 0.0f ? off * 0.25f : 0.0f));
		if (!front)
			part(false, lx + 1.5f, ly, z, 6.5f, 2.3f, 2.8f, 0.0f, MAT_SKIN, PINK, PINK);
		else if (nib > 0.2f)
			part(false, hx + 1.0f, by + 5.0f, z * 0.6f, 3.0f, 2.5f, 2.5f, 0.0f, MAT_SKIN, PINK, PINK);
		else if (up > 0.25f)
			part(true, bx + 22.0f, by + 5.0f, z * 0.9f, 3.0f, 2.6f, 2.5f, 0.0f, MAT_SKIN, PINK, PINK);
		else
			part(false, lx, ly, z, 3.6f, 2.2f, 2.5f, 0.0f, MAT_SKIN, PINK, PINK);
	}
	/* the haunches, a round rump and a narrower chest */
	part(false, 33.0f, by + 5.0f, 7.0f, 10.0f, 9.0f, 6.0f, 0.0f, MAT_FUR, FUR, FUR);
	part(false, 33.0f, by + 5.0f, -7.0f, 10.0f, 9.0f, 6.0f, 0.0f, MAT_FUR, FUR, FUR);
	part(true, bx - 6.0f, by + 0.5f, 0.0f, 19.5f + run * 2.0f, 13.0f - run * 1.5f, 12.5f, sw * 0.4f, MAT_BODY, FUR, BELLY);
	part(true, bx + 12.0f, by + 1.5f, 0.0f, 14.5f + run * 2.0f, 10.5f - run * 1.2f, 9.5f, 0.0f, MAT_BODY, FUR, BELLY);
	/* head, a pointed snout, the nose */
	part(true, hx - 1.0f, hy, 0.0f, 10.5f, 9.0f, 8.5f, 0.0f, MAT_BODY, FUR, BELLY);
	for (int i = 0; i <= 8; i++) {
		float k = (float)i / 8.0f, r = 6.2f - 4.0f * k;
		part(true, hx + 4.0f + 13.0f * k, hy + 1.5f + (2.0f + nib * 0.5f) * k, 0.0f, r, r, r, 0.0f, MAT_FUR, FUR, FUR);
	}
	part(true, hx + 19.0f, hy + 3.5f + nib + twitch * 0.5f, 0.0f, 2.4f, 2.2f, 2.4f, 0.0f, MAT_SKIN, PINK, PINK);
	/* big round ears, thin, out to the sides (now and then one flicks) */
	float ear = sinf(t * 1.3f) > 0.97f ? 0.35f : 0.0f;
	part(true, hx - 1.0f, hy - 11.0f, -7.5f, 7.5f, 8.5f, 2.0f, 0.2f, MAT_EAR, FUR, PINK);
	part(true, hx - 6.0f, hy - 10.0f + ear * 3.0f, 8.5f, 8.0f, 9.0f, 2.0f, -0.15f - ear, MAT_EAR, FUR, PINK);
	bool blink = fmodf(t, 4.3f) < 0.12f;
	for (int e = 0; e < 2; e++) {
		float z = e ? 7.0f : -7.0f;
		if (m->daze > 0.5f)
			part(true, hx + 6.0f, hy - 2.0f, z, 3.2f, 3.2f, 2.6f, 0.0f, MAT_DAZED, DARK, FUR);
		else
			part(true, hx + 6.0f, hy - 2.0f, z, 2.5f + up * 0.3f, blink ? 0.6f : 2.8f + up * 0.4f, 2.4f, 0.0f, MAT_EYE, DARK, DARK);
	}
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			float r = 0.0f, g = 0.0f, b = 0.0f;
			int n = 0;
			for (int j = 0; j < SS * SS; j++) {
				const struct sample *s = &g_smp[y * SS + j / SS][x * SS + j % SS];
				if (s->z < -1e8f)
					continue;
				r += LM_MIN(s->r, 1.0f), g += LM_MIN(s->g, 1.0f), b += LM_MIN(s->b, 1.0f);
				n++;
			}
			float k = 1.0f / (SS * SS);
			g_img[y][x] = (struct pix){ r * k, g * k, b * k, (float)n * k };
		}
	for (int e = -1; e <= 1; e += 2)
		for (int i = -1; i <= 1; i++)
			whisker(hx + 14.0f, hy + 3.5f, (float)e * 2.5f, hx + 23.0f, hy + 3.5f + (float)i * 4.5f + twitch * 1.4f * (float)(i + 2), (float)e * 12.0f);
}

/* Paints the mouse into `dst` (W x H, premultiplied ARGB); dir < 0 faces left. */
static void draw(const struct mouse *m, uint32_t *dst, int stride)
{
	memset(g_img, 0, sizeof(g_img));
	float t = m->clock;
	draw_mouse(m, t);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++) {
			const struct pix *p = &g_img[y][m->dir < 0.0f ? W - 1 - x : x];
			uint32_t a = (uint32_t)(p->a * 255.0f + 0.5f);
			uint32_t r = (uint32_t)(p->r * 255.0f + 0.5f), g = (uint32_t)(p->g * 255.0f + 0.5f), b = (uint32_t)(p->b * 255.0f + 0.5f);
			r = LM_MIN(r, a);
			g = LM_MIN(g, a);
			b = LM_MIN(b, a);
			dst[(size_t)y * stride + x] = a << 24 | r << 16 | g << 8 | b;
		}
}

/* ---- the hole ---------------------------------------------------------------------------------------------------------------------- */

#define HOLE_W 80
#define HOLE_H 48

/* A soft ellipse with its own opacity; rows below `clip` (when >= 0) are left out: the arch stands on the floor line. */
static void blob(float cx, float cy, float rx, float ry, const float *col, float alpha, float clip)
{
	for (int y = (int)(cy - ry - 1.0f); y <= (int)(cy + ry + 1.0f); y++)
		for (int x = (int)(cx - rx - 1.0f); x <= (int)(cx + rx + 1.0f); x++) {
			if (clip >= 0.0f && (float)y + 0.5f > clip)
				continue;
			float u = ((float)x + 0.5f - cx) / rx, v = ((float)y + 0.5f - cy) / ry, d = sqrtf(u * u + v * v);
			float cov = ((1.0f - d) * LM_MIN(rx, ry) + 0.5f) * alpha;
			if (cov > 0.0f)
				put(x, y, col[0], col[1], col[2], cov > 1.0f ? 1.0f : cov);
		}
}

/*
 * The hole: an opening gnawed INTO the desktop. There is nothing standing in front: outside the ragged arch the window is see-through (but for a few cracks and
 * crumbs), inside it a tunnel goes back into the screen. A sample's ray goes down and to the left as it goes in (the mice are seen from above and the right), so
 * the floor and the left wall of the tunnel show, darker the deeper.
 */
#define IN_RX 27.0f
#define IN_RY 33.0f
#define HOLE_BACK 46.0f
#define RAY_X (-0.42f)
#define RAY_Y (-0.34f)

/* 1 = the edge of the opening; the edge is uneven, with the small round bites of teeth */
static float gnawed(float x, float y)
{
	float a = atan2f(y / IN_RY, x / IN_RX);
	float edge = 1.0f + 0.035f * sinf(a * 5.0f + 0.8f) + 0.025f * sinf(a * 11.0f + 2.0f) + 0.045f * fabsf(sinf(a * 8.5f + 0.4f));
	return sqrtf(x * x / (IN_RX * IN_RX) + y * y / (IN_RY * IN_RY)) / edge;
}

static bool hole_sample(float x, float y, float out[3])
{
	static const float WALL[3] = { 0.62f, 0.52f, 0.41f }, FLOOR[3] = { 0.55f, 0.43f, 0.30f };
	if (y < 0.0f || gnawed(x, y) >= 1.0f)
		return false;
	for (float d = 0.0f; d < HOLE_BACK; d += 0.25f) {
		float px = x + RAY_X * d, py = y + RAY_Y * d;
		bool floor_ = py < 0.0f;
		if (!floor_ && gnawed(px, py) < 1.0f)
			continue;
		float grain = 0.88f + 0.12f * sinf(px * 0.9f + sinf(d * 0.7f) * 2.0f) * sinf(py * 0.8f + d * 0.45f);
		float side = floor_ ? 1.0f : 0.55f + 0.45f * LM_CLAMP(-px / IN_RX, 0.0f, 1.0f);      /* (the roof gets less light than the wall) */
		float lit = expf(-d / 13.0f) * grain * side;
		const float *col = floor_ ? FLOOR : WALL;
		for (int i = 0; i < 3; i++)
			out[i] = 0.015f + col[i] * lit;
		return true;
	}
	out[0] = out[1] = out[2] = 0.012f;
	return true;
}

/* On the floor line of the mice (the same row as their feet). */
static void draw_hole(uint32_t *dst, int stride)
{
	static const float CRACK[3] = { 0.05f, 0.04f, 0.04f }, CRUMB[3] = { 0.66f, 0.56f, 0.44f }, CRUMB_DARK[3] = { 0.38f, 0.30f, 0.22f };
	float by = (float)(HOLE_H - 1 - FEET_UP), cx = HOLE_W * 0.5f;
	memset(g_img, 0, sizeof(g_img));
	for (int y = 0; y < HOLE_H; y++)
		for (int x = 0; x < HOLE_W; x++) {
			float r = 0.0f, g = 0.0f, b = 0.0f;
			int n = 0;
			for (int j = 0; j < SS * SS; j++) {
				float c[3];
				if (!hole_sample((float)x + ((float)(j % SS) + 0.5f) / SS - cx, by - (float)y - ((float)(j / SS) + 0.5f) / SS, c))
					continue;
				r += c[0], g += c[1], b += c[2];
				n++;
			}
			float k = 1.0f / (SS * SS);
			g_img[y][x] = (struct pix){ r * k, g * k, b * k, (float)n * k };
		}
	/* cracks running out from the edge */
	static const float crack[][4] = { { -25, 17, -34, 22 }, { -34, 22, -38, 30 }, { -34, 22, -39, 19 }, { -13, 31, -18, 38 }, { 19, 27, 27, 35 }, { 27, 35, 34, 37 }, { 27, 8, 35, 11 }, { 35, 11, 39, 7 } };
	for (size_t i = 0; i < sizeof(crack) / sizeof(crack[0]); i++)
		cap(cx + crack[i][0], by - crack[i][1], cx + crack[i][2], by - crack[i][3], 0.75f, 0.35f, CRACK, 0.0f);
	/* what was gnawed out lies in front */
	static const float crumb[][3] = { { -33, -1.5f, 2.4f }, { -28, -3, 1.6f }, { -37, -3.5f, 1.3f }, { 29, -2, 2.1f }, { 34, -3.5f, 1.5f }, { 23, -4, 1.2f }, { -12, -4, 1.1f } };
	for (size_t i = 0; i < sizeof(crumb) / sizeof(crumb[0]); i++) {
		blob(cx + crumb[i][0], by - crumb[i][1], crumb[i][2] * 1.25f, crumb[i][2], CRUMB_DARK, 1.0f, -1.0f);
		blob(cx + crumb[i][0] - 0.4f, by - crumb[i][1] - 0.5f, crumb[i][2] * 0.95f, crumb[i][2] * 0.7f, CRUMB, 1.0f, -1.0f);
	}
	for (int y = 0; y < HOLE_H; y++)
		for (int x = 0; x < HOLE_W; x++) {
			const struct pix *p = &g_img[y][x];
			uint32_t a = (uint32_t)(p->a * 255.0f + 0.5f);
			uint32_t r = LM_MIN((uint32_t)(p->r * 255.0f + 0.5f), a), g = LM_MIN((uint32_t)(p->g * 255.0f + 0.5f), a), b = LM_MIN((uint32_t)(p->b * 255.0f + 0.5f), a);
			dst[(size_t)y * stride + x] = a << 24 | r << 16 | g << 8 | b;
		}
}

/* ---- the window ------------------------------------------------------------------------------------------------------------------ */

struct app {
	struct wlwin win;
	uint32_t settings;
	struct mouse m;
	uint32_t seed;
	bool born, screen_off, hidden;
	bool sound;                     /* the setting "sound" (Sound feedback) */
	int squeaked;                   /* m.squeaks answered */
	float span;
	float hole;                     /* the setting tom-hole (0 none) */
	bool hole_mode;                 /* this program is the hole's picture */
	int placed, placed_z, placed_on;
	int input_dir;
	double t0, last;
};

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
	(void)c;
	(void)id;
	struct app *a = data;
	if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
		return;
	if (!strcmp(args[0].s, "sound"))
		a->sound = !strcmp(args[1].s, "1");
	if (!strcmp(args[0].s, "screen-off"))
		a->screen_off = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "tom-hidden"))
		a->hidden = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "tom-span"))
		a->span = (float)atoi(args[1].s);
	else if (!strcmp(args[0].s, "tom-hole")) {
		a->hole = (float)LM_MAX(atoi(args[1].s), 0);
		if (a->born)
			a->m.hole = a->hole;
	}
}

static void on_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
	(void)ver;
	struct app *a = w->data;
	if (!strcmp(iface, "mellagui_settings_v1"))
		a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, a);
}

static void on_ledges(struct wlwin *w, const char *list)
{
	struct app *a = w->data;
	struct ledge l[LEDGE_MAX];
	int n = 0, id, sides, used;
	float wx, x0, x1, top, wr, bot;
	while (n < LEDGE_MAX && sscanf(list, "%d,%f,%f,%f,%f,%f,%f,%d;%n", &id, &wx, &x0, &x1, &top, &wr, &bot, &sides, &used) == 8) {
		if (id > 0 && x1 >= x0)
			l[n++] = (struct ledge){ id, wx, x0, x1, top, wr, bot, sides };
		list += used;
	}
	ledges_set(&a->m, l, n);
}

static void on_crowd(struct wlwin *w, const char *list)
{
	struct app *a = w->data;
	crowd_set(&a->m, list, (float)(now_s() - a->t0));
	a->m.now = (float)(now_s() - a->t0);
}

/* The cats' food bowl (client/tombowl.h): where there is food in it, and while the mouse eats the file that makes it less. */
static void bowl_look(struct mouse *m)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	char path[PATH_MAX];
	m->food = 0.0f;
	if (!dir || !disp || strchr(disp, '/'))
		return;
	snprintf(path, sizeof(path), "%s/mellagui-bowl.%s.food", dir, disp);
	FILE *f = fopen(path, "re");
	if (!f)
		return;
	int at = 0;
	if (fscanf(f, "%d", &at) == 1 && at > 0)
		m->food = (float)at;
	fclose(f);
	if (m->food <= 0.0f || m->state != M_NIBBLE || !m->eating)
		return;
	snprintf(path, sizeof(path), "%s/mellagui-bowl.%s.eat", dir, disp);
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	futimens(fd, NULL);
	close(fd);
}

static void on_held(struct wlwin *w, bool on, int x, int y)
{
	struct app *a = w->data;
	struct mouse *m = &a->m;
	if (!a->born)
		return;
	if (on) {
		if (m->state != M_HELD) {
			if (a->sound)
				lm_squeak_play(m->rng);                     /* "eek!" */
			m->state = M_HELD;
			m->food_go = m->eating = false;
			m->on = 0;
			m->swing = 0.0f;
			m->alert = 0.0f;
		}
		float v = ((float)x - m->x) * 0.02f;
		m->swing = LM_CLAMP(m->swing - v, -0.8f, 0.8f);
		m->x = (float)x;
		m->z = (float)y;
	} else if (m->state == M_HELD) {
		m->x = (float)x;
		m->z = (float)y;
		m->vz = 0.0f;
		m->vx = 0.0f;
		m->fled_off = false;
		m->fall_top = m->z;
		enter(m, M_FALL);
		a->placed = a->placed_z = a->placed_on = -2;
	}
}

static void paint(struct wlwin *w)
{
	struct app *a = w->data;
	if (a->hole_mode) {
		draw_hole(w->pixels, w->pw);
		return;
	}
	if (!a->born)
		return;
	draw(&a->m, w->pixels, w->pw);
	int dir = a->m.dir < 0.0f ? -1 : 1;
	if (dir != a->input_dir) {
		a->input_dir = dir;
		int r[1][4] = { { dir > 0 ? 14 : 8, 18, 74, 31 } };
		wlwin_input_rects(w, (const int (*)[4])r, 1);
	}
}

static void dump(const struct app *a)
{
	const char *path = getenv("MELLAGUI_MOUSE_DUMP");
	if (!path || !*path)
		return;
	FILE *f = fopen(path, "w");
	if (!f)
		return;
	fprintf(f, "state=%s x=%d z=%d on=%d span=%d ledges=%d cats=%d alert=%d held=%d\n", state_name[a->m.state], a->placed, a->placed_z, a->placed_on, (int)a->span, a->m.nledge, a->m.ncat,
		(int)lrintf(a->m.alert * 100.0f), a->m.state == M_HELD ? 1 : 0);
	fclose(f);
}

static volatile sig_atomic_t g_end;

static void on_end(int sig)
{
	(void)sig;
	g_end = 1;
}

static void born(struct app *a)
{
	struct mouse *m = &a->m;
	memset(m, 0, sizeof(*m));
	m->rng = a->seed ? a->seed : 1u;
	m->span = a->span;
	m->dir = rnd(m) < 0.5f ? -1.0f : 1.0f;
	m->twitch = getenv("MELLAGUI_MOUSE_CALM") ? 0.0f : 0.7f + 0.8f * rnd(m);       /* (the tests: it never notices a cat) */
	m->x = 120.0f + (m->span - 340.0f) * rnd(m);
	m->coat = (int)(rnd(m) * 3.0f) % 3;
	m->hole = a->hole;
	if (m->hole > 0.0f)
		m->x = m->hole - W * 0.5f;                              /* it comes out of the hole */
	m->wait = 0.5f + 1.5f * rnd(m);
}

/* The hole's own program: one picture, put where the compositor says (`tom-hole`), gone when that says there is no hunt. */
static int run_hole(void)
{
	static struct app a;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint };
	a.hole_mode = true;
	wlwin_argb();
	if (wlwin_connect(&a.win, "mellagui-mousehole", &ops, &a) < 0)
		return 1;
	if (!a.settings) {
		fprintf(stderr, "mellagui-mouse: the compositor offers no mellagui_settings_v1 (or not to this program)\n");
		return 1;
	}
	wlc_roundtrip(a.win.c);
	if (wlwin_open(&a.win, "Mouse hole", "mellagui.mousehole", HOLE_W, HOLE_H, HOLE_W, HOLE_H) < 0)
		return 1;
	wlwin_input_through(&a.win);
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	int placed = -1;
	a.win.redraw = true;
	while (!g_end && wlwin_step(&a.win, 500)) {
		int at = (int)a.hole;
		if (at <= 0 && placed > 0)
			break;                                                  /* the hunt is over */
		if (at > 0 && at != placed) {
			placed = at;
			wlwin_place_self(&a.win, at - HOLE_W / 2, 0);
			a.win.redraw = true;
		}
	}
	wlwin_destroy(&a.win);
	return 0;
}

static int run(uint32_t seed)
{
	static struct app a;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint, .ledges = on_ledges, .held = on_held, .crowd = on_crowd };
	a.seed = seed;
	a.placed = a.placed_z = a.placed_on = -2;
	wlwin_argb();
	if (wlwin_connect(&a.win, "mellagui-mouse", &ops, &a) < 0)
		return 1;
	if (!a.settings) {
		fprintf(stderr, "mellagui-mouse: the compositor offers no mellagui_settings_v1 (or not to this program)\n");
		return 1;
	}
	wlc_roundtrip(a.win.c);
	if (wlwin_open(&a.win, "Mouse", "mellagui.mouse", W, H, W, H) < 0)
		return 1;
	a.t0 = a.last = now_s();
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	int state = -1;
	double bowl_at = 0.0;
	while (!g_end && wlwin_step(&a.win, a.screen_off || a.hidden ? 1000 : a.born && a.m.state != M_SIT ? 25 : 60)) {
		double now = now_s();
		float dt = (float)(now - a.last);
		if (!a.born) {
			if (a.span < 1.0f)
				continue;
			born(&a);
			a.born = true;
			a.win.redraw = true;
		}
		if (dt < 0.015f)
			continue;
		a.last = now;
		if (a.screen_off || a.hidden)
			continue;
		dt = LM_MIN(dt, 0.1f);
		if (now - bowl_at >= 0.7) {
			bowl_at = now;
			bowl_look(&a.m);
		}
		for (float left = dt; left > 0.0f; left -= 1.0f / 60.0f)
			step(&a.m, LM_MIN(left, 1.0f / 60.0f));
		if (a.m.squeaks != a.squeaked) {
			a.squeaked = a.m.squeaks;
			if (a.sound)
				lm_squeak_play(a.m.rng + (uint32_t)a.squeaked);
		}
		if (a.m.gone) {
			wlwin_place_self(&a.win, LM_MOUSE_GONE_X - 10, 0);      /* (say so: only a mouse that says it got away is counted as one) */
			wlc_roundtrip(a.win.c);
			break;
		}
		int on = a.m.on, x, z;
		if (on > 0) {
			x = (int)lrintf(a.m.x - a.m.on_wx);
			z = (int)lrintf(a.m.z - a.m.on_top);
		} else {
			x = (int)lrintf(a.m.x);
			z = (int)lrintf(a.m.z);
		}
		bool moved = x != a.placed || z != a.placed_z || on != a.placed_on;
		if (moved && a.m.state != M_HELD) {
			a.placed = x;
			a.placed_z = z;
			if (on != a.placed_on)
				wlwin_perch_self(&a.win, on);
			a.placed_on = on;
			wlwin_place_self(&a.win, x, z);
		}
		int now_state = a.m.state * 4 + (a.m.alert > 0.5f ? 1 : 0);
		if (moved || state != now_state)
			dump(&a);
		state = now_state;
		a.win.redraw = true;
	}
	wlwin_destroy(&a.win);
	return 0;
}

/* ---- looking at it without a window; checks ---------------------------------------------------------------------------------------- */

static void pose_set(struct mouse *m, const char *name)
{
	memset(m, 0, sizeof(*m));
	m->dir = 1.0f;
	m->span = 1920.0f;
	m->clock = 1.0f;
	if (!strcmp(name, "run"))
		m->run = 1.0f, m->phase = 1.3f;
	else if (!strcmp(name, "walk"))
		m->run = 0.55f, m->phase = 0.7f;
	else if (!strcmp(name, "nibble"))
		m->nib = 1.0f;
	else if (!strcmp(name, "eat"))
		m->state = M_NIBBLE, m->eating = true, m->up = 0.9f;
	else if (!strcmp(name, "alert"))
		m->up = 1.0f, m->alert = 0.9f;
	else if (!strcmp(name, "held"))
		m->state = M_HELD, m->swing = 0.3f;
	else if (!strcmp(name, "daze"))
		m->daze = 1.0f, m->state = M_DAZE;
	else if (!strcmp(name, "left"))
		m->dir = -1.0f, m->run = 0.55f;
}

static int shot(const char *file, const char *pose)
{
	struct mouse m;
	pose_set(&m, pose);
	if (getenv("MELLAGUI_MOUSE_COAT"))
		m.coat = atoi(getenv("MELLAGUI_MOUSE_COAT")) % 3;
	enum { S = 4 };                                         /* (a sheet at four times: the mouse is small) */
	static uint32_t px[W * H], big[(W * S) * (H * S)];
	if (!strcmp(pose, "hole"))
		draw_hole(px, W);                                   /* (beside a walking mouse: the sizes) */
	else
		draw(&m, px, W);
	for (int y = 0; y < H * S; y++)
		for (int x = 0; x < W * S; x++) {
			uint32_t p = px[(y / S) * W + x / S], a = p >> 24;
			uint32_t bg = ((x / 16 + y / 16) & 1) ? 0xd8 : 0xf4;                  /* (a chequer: the transparent parts show) */
			uint32_t r = ((p >> 16) & 255) + bg * (255 - a) / 255, g = ((p >> 8) & 255) + bg * (255 - a) / 255, b = (p & 255) + bg * (255 - a) / 255;
			big[(size_t)y * W * S + x] = LM_MIN(r, 255u) << 16 | LM_MIN(g, 255u) << 8 | LM_MIN(b, 255u);
		}
	FILE *f = fopen(file, "wb");
	if (!f)
		return 1;
	fprintf(f, "P6\n%d %d\n255\n", W * S, H * S);
	for (size_t i = 0; i < (size_t)W * S * H * S; i++)
		fputc((int)(big[i] >> 16 & 255), f), fputc((int)(big[i] >> 8 & 255), f), fputc((int)(big[i] & 255), f);
	fclose(f);
	return 0;
}

static int g_fail;
#define CHECK(c) do { if (!(c)) { g_fail++; fprintf(stderr, "selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* A cat that stalks: along the floor towards the mouse at `speed` pixels a second from `from` away, crouches 0.35 s at `lunge` away, then
 * leaps over 0.55 s towards where the mouse is. true = the mouse is within the compositor's reach (110 px) of the cat's middle at the landing. */
static bool stalk_once(uint32_t seed, float from, float speed, float lunge, bool nibbling)
{
	struct mouse m;
	memset(&m, 0, sizeof(m));
	m.rng = seed * 2654435761u + 1u;
	m.span = 1920.0f;
	m.twitch = 0.7f + 0.8f * rnd(&m);
	m.x = 900.0f;
	m.dir = 1.0f;
	enter(&m, nibbling ? M_NIBBLE : M_SIT);
	m.wait = 40.0f;
	float cx = m.x + W * 0.5f - from, t = 0.0f;   /* (the compositor's reach is 130 px) */
	char list[64];
	float lunge_at = -1.0f;
	for (int tick = 0; tick < 60 * 40; tick++) {
		float dt = 1.0f / 60.0f, mid = m.x + W * 0.5f, d = mid - cx;
		if (lunge_at < 0.0f && fabsf(d) <= lunge)
			lunge_at = t;
		if (lunge_at < 0.0f) {
			cx += (d > 0 ? 1.0f : -1.0f) * speed * dt;
		} else if (t - lunge_at >= 0.35f) {
			float k = LM_MIN((t - lunge_at - 0.35f) / 0.55f, 1.0f);
			cx += (d > 0 ? 1.0f : -1.0f) * LM_MIN(lunge * 1.2f * dt / 0.55f, fabsf(d));
			if (k >= 1.0f)
				return fabsf(m.x + W * 0.5f - cx) <= 130.0f;
		}
		if (tick % 7 == 0) {                                /* (what the compositor tells every ~120 ms) */
			snprintf(list, sizeof(list), "%d,0,0,240;", (int)(cx - 120.0f));
			crowd_set(&m, list, t);
			m.now = t;
		}
		step(&m, dt);
		t += dt;
		if (m.gone)
			return false;
	}
	return false;
}

static int selftest(void)
{
	/* the rules of the fall and the footing */
	{
		struct mouse m;
		memset(&m, 0, sizeof(m));
		m.span = 1920.0f;
		m.rng = 7;
		m.x = 500.0f;
		struct ledge l = { 5, 400.0f, 420.0f, 900.0f, 300.0f, 900.0f, 100.0f, 3 };
		ledges_set(&m, &l, 1);
		int on;
		float h = below(&m, 1000.0f, &on);
		CHECK(on == 5 && fabsf(h - (300.0f - FEET_UP)) < 0.01f);
		m.x = 1200.0f;
		h = below(&m, 1000.0f, &on);
		CHECK(on == 0 && h == 0.0f);
		m.x = 500.0f;
		m.z = 700.0f;
		m.fall_top = m.z;
		enter(&m, M_FALL);
		for (int i = 0; i < 300 && m.state == M_FALL; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.state != M_FALL && m.on == 5 && fabsf(m.z - (300.0f - FEET_UP)) < 0.01f);
		/* the window goes: it falls to the floor */
		ledges_set(&m, NULL, 0);
		for (int i = 0; i < 300 && m.on != 0; i++)
			step(&m, 1.0f / 60.0f);
		for (int i = 0; i < 300; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.on == 0 && m.z == 0.0f);
	}
	/* wandering for a long time: never off the floor, never a number that is not one */
	{
		struct mouse m;
		memset(&m, 0, sizeof(m));
		m.span = 1920.0f;
		m.rng = 99;
		m.twitch = 1.0f;
		m.x = 800.0f;
		for (int i = 0; i < 60 * 600; i++) {
			step(&m, 1.0f / 60.0f);
			if (!(isfinite(m.x) && isfinite(m.z)) || m.x + W * 0.5f < 0.0f || m.x + W * 0.5f > 1920.0f) {
				CHECK(false);
				break;
			}
		}
		CHECK(!m.gone);
	}
	/* a cat that comes at a walking pace is mostly not noticed, one that runs at it is; a mouse that nibbles is caught the easier */
	{
		int slow = 0, fast = 0, nib = 0, n = 200;
		for (int i = 0; i < n; i++) {
			slow += stalk_once((uint32_t)i + 1u, 450.0f, 42.0f, 190.0f, false);
			fast += stalk_once((uint32_t)i + 1u, 450.0f, 170.0f, 190.0f, false);
			nib += stalk_once((uint32_t)i + 1u, 450.0f, 42.0f, 190.0f, true);
		}
		fprintf(stderr, "stalks: %d of %d caught at a stalk, %d running, %d at a nibbler\n", slow, n, fast, nib);
		CHECK(slow >= n * 35 / 100);
		CHECK(fast <= n * 45 / 100 && fast < slow);
		CHECK(nib >= slow);
	}
	/* fleeing off the end of the floor is a getaway */
	{
		struct mouse m;
		memset(&m, 0, sizeof(m));
		m.span = 1000.0f;
		m.rng = 5;
		m.x = 800.0f;
		m.twitch = 1.0f;
		char list[64];
		for (int i = 0; i < 60 * 10 && !m.gone; i++) {
			snprintf(list, sizeof(list), "%d,0,0,240;", (int)(m.x - 100.0f));      /* (a cat on its heels, running) */
			if (i % 7 == 0) {
				crowd_set(&m, list, (float)i / 60.0f);
				m.now = (float)i / 60.0f;
			}
			step(&m, 1.0f / 60.0f);
		}
		CHECK(m.gone);
	}
	/* food in the cats' bowl: it comes and eats, facing the bowl, and leaves off when the bowl is empty */
	{
		struct mouse m;
		memset(&m, 0, sizeof(m));
		m.span = 1920.0f;
		m.rng = 11;
		m.x = 1200.0f;
		m.food = 500.0f;
		for (int i = 0; i < 60 * 120 && !(m.state == M_NIBBLE && m.eating); i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.state == M_NIBBLE && m.eating && fabsf(fabsf(mid_of(&m) - 500.0f) - FOOD_STAND) < 4.0f);
		CHECK(m.dir == (mid_of(&m) < 500.0f ? 1.0f : -1.0f));
		for (int i = 0; i < 90; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.eating && m.up > 0.8f && m.nib < 0.1f);         /* its head is up at the rim, not down on the floor */
		m.food = 0.0f;
		step(&m, 1.0f / 60.0f);
		CHECK(!m.eating);
	}
	/* a mouse taken by its back does not move by itself; put down it is dazed, and then goes on */
	{
		struct mouse m;
		memset(&m, 0, sizeof(m));
		m.span = 1920.0f;
		m.rng = 3;
		m.state = M_HELD;
		m.x = 700.0f;
		m.z = 200.0f;
		for (int i = 0; i < 120; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.x == 700.0f && m.z == 200.0f && m.state == M_HELD);
		m.state = M_FALL;
		m.fled_off = false;
		m.fall_top = m.z;
		for (int i = 0; i < 400 && m.z > 0.0f; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.z == 0.0f && m.state == M_DAZE);
		for (int i = 0; i < 60 * 3; i++)
			step(&m, 1.0f / 60.0f);
		CHECK(m.state != M_DAZE);
	}
	/* the picture: solid enough to be hit, see-through at the corners, facing left is the mirror of facing right */
	{
		static uint32_t a[W * H], b[W * H];
		struct mouse m;
		pose_set(&m, "walk");
		draw(&m, a, W);
		int solid = 0;
		for (int i = 0; i < W * H; i++)
			solid += (a[i] >> 24) > 200;
		CHECK(solid > 900 && solid < 2600);
		CHECK((a[0] >> 24) == 0 && (a[W - 1] >> 24) == 0 && (a[(H - 1) * W] >> 24) == 0);
		m.dir = -1.0f;
		draw(&m, b, W);
		bool mirror = true;
		for (int y = 0; y < H; y++)
			for (int x = 0; x < W; x++)
				mirror = mirror && a[y * W + x] == b[y * W + (W - 1 - x)];
		CHECK(mirror);
		for (int y = GY + 5; y < H; y++)                            /* the feet are on the row GY: only the rim below */
			for (int x = 0; x < W; x++)
				CHECK((a[y * W + x] >> 24) == 0);
	}
	/* the squeak: short, high, loud enough and not clipping, another one for another seed */
	{
		static int16_t a[LM_MEOW_MAX], b[LM_MEOW_MAX];
		size_t na = lm_squeak_render(a, LM_MEOW_MAX, 1), nb = lm_squeak_render(b, LM_MEOW_MAX, 2);
		CHECK(na > LM_MEOW_RATE / 6 && na < LM_MEOW_RATE / 2 && nb > LM_MEOW_RATE / 6 && nb < LM_MEOW_RATE / 2);
		int peak = 0, cross = 0;
		for (size_t i = 0; i < na; i++) {
			peak = LM_MAX(peak, abs(a[i]));
			cross += i && (a[i] < 0) != (a[i - 1] < 0);
		}
		CHECK(peak > 4000 && peak < 12000);
		float hz = (float)cross * 0.5f * LM_MEOW_RATE / (float)na;       /* (about the pitch, counted from the zero crossings) */
		CHECK(hz > 1500.0f && hz < 7000.0f);
		CHECK(na != nb || memcmp(a, b, na * 2));
		CHECK(a[na - 1] == 0 || abs(a[na - 1]) < 200);
	}
	if (g_fail) {
		fprintf(stderr, "selftest: %d checks failed\n", g_fail);
		return 1;
	}
	printf("mellagui-mouse selftest ok\n");
	return 0;
}

int main(int argc, char **argv)
{
	uint32_t seed = (uint32_t)time(NULL) ^ (uint32_t)getpid() << 12;
	seed = (seed ^ seed >> 16) * 0x85ebca6bu;
	seed = (seed ^ seed >> 13) * 0xc2b2ae35u;
	seed ^= seed >> 16;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--selftest"))
			return selftest();
		if (!strcmp(argv[i], "--hole"))
			return run_hole();
		if (!strcmp(argv[i], "--shot") && i + 2 < argc)
			return shot(argv[i + 1], argv[i + 2]);
		if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
			seed = (uint32_t)strtoul(argv[++i], NULL, 10);
			continue;
		}
		fprintf(stderr, "usage: mellagui-mouse [--seed N] | --hole | --selftest | --shot FILE.ppm POSE|hole\n");
		return 1;
	}
	signal(SIGPIPE, SIG_IGN);
	return run(seed);
}
