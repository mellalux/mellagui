/* cellar_test.c - the sector map, the cat's movement and the picture of Tom's Cellar (client/cellar.c, client/cellarview.c).
 *   build/cellar-test                                          checks
 *   build/cellar-test --shot FILE.ppm WxH [x= y= yaw= pitch=]   a picture to look at (degrees)
 *   build/cellar-test --bench WxH [N]                          milliseconds a frame */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "cellar.h"
#include "cellarart.h"
#include "cellaredit.h"
#include "cellarkeys.h"
#include "cellarview.h"

static int g_checks, g_failed;

#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* The levels the tests play: the game's own world (data/cellar/level-0.lvl) and four smaller ones (tests/cellar/), from where the program
 * stands: build/.. */
enum { T_CELLAR_HOUSE, T_YARD_HOUSE, T_TALL_HOUSE, T_VILLAGE, T_WORLD, T_LEVELS = T_WORLD };
static void load(struct cl_map *m, int level, int skill)
{
	static const char *const file[] = { "tests/cellar/cellar.lvl", "tests/cellar/yard.lvl", "tests/cellar/tower.lvl", "tests/cellar/village.lvl",
		                            "data/cellar/level-0.lvl" };
	static struct cl_design d;
	char path[4352], err[160], exe[4096];
	ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
	exe[len > 0 ? len : 0] = '\0';
	char *slash = strrchr(exe, '/');
	if (slash)
		*slash = '\0';
	snprintf(path, sizeof path, "%s/../%s", exe, file[level]);
	if (!ce_load(&d, path, err, sizeof err)) {
		printf("cannot load %s: %s\n", path, err);
		exit(1);
	}
	cl_map_design(m, &d, skill);
}

static const struct cl_map *cellar_map(void)
{
	static struct cl_map m;
	if (!m.n)
		load(&m, T_CELLAR_HOUSE, CL_CAT);
	return &m;
}

/* a sector that stands beside `s` (not wholly over or under it) and has the point in its plan, or -1 */
static int beside_at(const struct cl_map *m, const struct cl_sector *s, float x, float y)
{
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *o = &m->s[i];
		bool inside = o != s && s->floor < (o->kind == CL_DOOR ? o->high : o->ceil) && o->floor < (s->kind == CL_DOOR ? s->high : s->ceil);
		for (int k = 0; inside && k < o->n; k++) {
			int l = (k + 1) % o->n;
			inside = o->turn * ((o->x[l] - o->x[k]) * (y - o->y[k]) - (o->y[l] - o->y[k]) * (x - o->x[k])) >= 0.0f;
		}
		if (inside)
			return i;
	}
	return -1;
}

static bool g_some_only;       /* (a level of which not every sector is walked to: has its own walk) */

static void check_map(const struct cl_map *m)
{
	CHECK(m->n >= 3, "the level has %d sectors", m->n);
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *s = &m->s[i];
		CHECK(s->n >= 3, "sector %d has %d corners", i, s->n);
		CHECK(s->skin || s->floor_tex == CL_TEX_SILL || (s->kind == CL_DOOR ? s->high : s->ceil) - s->floor >= CL_HEIGHT, "sector %d is too low for the cat", i);
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k], len = hypotf(ex, ey);
			CHECK(len > 0.02f, "sector %d edge %d is a point", i, k);   /* (corners are on a 5 cm grid) */
			/* just outside the middle of an edge: the portal's other sector, or rock */
			float x = (s->x[k] + s->x[l]) * 0.5f + s->turn * ey / len * 0.02f;
			float y = (s->y[k] + s->y[l]) * 0.5f - s->turn * ex / len * 0.02f;
			int at = beside_at(m, s, x, y);
			if (s->next[k][0] < 0)
				CHECK(at < 0, "sector %d edge %d: %d is beyond it, and no portal", i, k, at);
			else {
				bool any = false;               /* (storeys: one of the portal's sectors is found there) */
				for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++)
					any |= cl_sector_z(m, x, y, m->s[s->next[k][q]].floor) == s->next[k][q];
				CHECK(any, "sector %d edge %d: the portal does not lead there", i, k);
			}
		}
	}
	/* every sector is reached from the start by walking and jumping down */
	bool seen[CL_SECTORS] = { false };
	int list[CL_SECTORS], n = 1;
	list[0] = cl_sector_at(m, m->start_x, m->start_y);
	CHECK(list[0] >= 0, "the start is in the rock");
	if (list[0] < 0)
		return;
	seen[list[0]] = true;
	for (int i = 0; i < n; i++) {
		const struct cl_sector *s = &m->s[list[i]];
		for (int kq = 0; kq < s->n * CL_OVER; kq++) {
			int b = s->next[kq / CL_OVER][kq % CL_OVER];
			if (b < 0 || seen[b])
				continue;
			const struct cl_sector *o = &m->s[b];
			/* doors open, the lift wherever it is wanted */
			float sf = s->kind == CL_LIFT ? s->high : s->floor, of = o->kind == CL_LIFT ? o->low : o->floor;
			float sc = s->kind == CL_DOOR ? s->high : s->ceil, oc = o->kind == CL_DOOR ? o->high : o->ceil;
			if (of <= sf + CL_STEP && fminf(sc, oc) - fmaxf(sf, of) >= CL_HEIGHT) {
				seen[b] = true;
				list[n++] = b;
			}
		}
	}
	for (int i = 0; !g_some_only && i < m->n; i++) {  /* (all but the tops of the walls out of doors; The Yard has its own walk) */
		const struct cl_sector *t = &m->s[i];
		bool top = false;
		for (int k = 0; !seen[i] && k < t->n; k++)
			for (int q = 0; q < CL_OVER && t->next[k][q] >= 0; q++)
				top |= t->ceil_tex == CL_TEX_SKY && t->floor - m->s[t->next[k][q]].floor > 2.0f;
		CHECK(seen[i] || top || m->s[i].floor_tex == CL_TEX_SILL || m->s[i].skin || (m->s[i].ceil_tex == CL_TEX_SKY && m->s[i].floor > 2.9f), "sector %d cannot be reached (%d of %d can)", i, n, m->n);
	}
}

/* walk towards (tx, ty) for at most `seconds`; true when there */
static bool walk(const struct cl_map *m, struct cl_player *p, float tx, float ty, float seconds)
{
	for (float t = 0; t < seconds; t += 0.02f) {
		if (hypotf(tx - p->x, ty - p->y) < 0.15f)
			return true;
		p->yaw = atan2f(ty - p->y, tx - p->x);
		cl_player_step(m, p, &(struct cl_input){ .fwd = 1.0f }, 0.02f);
	}
	return false;
}

/* the same, pushing open the doors on the way */
static bool walk_use(struct cl_map *m, struct cl_player *p, float tx, float ty, float seconds)
{
	for (float t = 0; t < seconds; t += 0.02f) {
		if (hypotf(tx - p->x, ty - p->y) < 0.15f)
			return true;
		p->yaw = atan2f(ty - p->y, tx - p->x);
		cl_use(m, p);
		cl_player_step(m, p, &(struct cl_input){ .fwd = 1.0f }, 0.02f);
		cl_world_step(m, p, 0.02f);
	}
	return false;
}

/* a second of the game, the cat standing */
static void wait_s(struct cl_map *m, struct cl_player *p, float seconds)
{
	for (float t = 0; t < seconds; t += 0.02f) {
		cl_player_step(m, p, &(struct cl_input){ 0 }, 0.02f);
		cl_world_step(m, p, 0.02f);
	}
}

/* go to (x, y) with the doors and the lift moving */
static bool go(struct cl_map *m, struct cl_player *p, float x, float y)
{
	for (int i = 0; i < 500; i++) {
		if (hypotf(x - p->x, y - p->y) < 0.15f)
			return true;
		p->yaw = atan2f(y - p->y, x - p->x);
		cl_player_step(m, p, &(struct cl_input){ .fwd = 1.0f }, 0.02f);
		cl_world_step(m, p, 0.02f);
	}
	return false;
}

#define GO(gx, gy) CHECK(go(&w, &p, gx, gy), "the way to %.1f %.1f: at %.2f %.2f %.2f (sector %d)", (double)(gx), (double)(gy), p.x, p.y, p.z, p.sector)

/* face a door from here and put the paw on it, then wait for it to open */
static int use_at(struct cl_map *m, struct cl_player *p, float x, float y)
{
	p->yaw = atan2f(y - p->y, x - p->x);
	int did = cl_use(m, p);
	wait_s(m, p, 1.2f);
	return did;
}

/* the doors: closed, opened, locked, shut again */
static void check_game(void)
{
	static struct cl_map w;
	w = *cellar_map();
	w.foes = 0;                                     /* (the doors alone: check_fight has the enemies) */
	struct cl_player p;
	cl_player_start(&w, &p);
	GO(6, 5);
	GO(7, 2.8f);
	GO(11.6f, 2.8f);
	CHECK(!go(&w, &p, 14, 2.8f), "through a closed door");
	CHECK(use_at(&w, &p, 13, 2.8f) == CL_USE_DOOR, "the wine door");
	GO(14, 2.8f);
	GO(18.8f, 3);
	CHECK(use_at(&w, &p, 20, 3) == CL_USE_NEEDS_RED, "the red door without its key");
	GO(14, 2.8f);
	wait_s(&w, &p, 6.0f);
	CHECK(w.s[cl_sector_at(&w, 12.7f, 2.8f)].move == CL_AT_LOW, "the wine door did not shut itself");
}

/* the whole game from the start to the way out */
static void check_way_out(void)
{
	static struct cl_map w;
	w = *cellar_map();
	w.foes = 0;                                     /* (the doors alone: check_fight has the enemies) */
	struct cl_player p;
	cl_player_start(&w, &p);
	GO(6, 5);
	GO(5.7f, 8.4f);
	CHECK(use_at(&w, &p, 5.7f, 9.3f) == CL_USE_NEEDS_BRASS, "the coal door without its key");
	/* the crawl hole, the boiler room, the lift */
	GO(10.8f, 8);
	GO(10.8f, 13);
	GO(15.4f, 15);
	GO(16.7f, 15);
	wait_s(&w, &p, 3.0f);
	CHECK(fabsf(p.z - 0.8f) < 1e-3f, "the lift did not carry him up: z %.2f", p.z);
	GO(18.8f, 15);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_BRASS, "no brass key");
	wait_s(&w, &p, 8.0f);
	CHECK(fabsf(w.s[cl_sector_at(&w, 16.7f, 15)].floor + 0.6f) < 1e-3f, "the lift did not come down");
	GO(16.7f, 15);
	GO(15, 15);
	/* back through the hole to the coal door */
	GO(10.8f, 13);
	GO(10.8f, 8);
	GO(5.7f, 8.4f);
	CHECK(use_at(&w, &p, 5.7f, 9.3f) == CL_USE_DOOR, "the coal door with its key");
	GO(5.7f, 12);
	GO(6, 13.8f);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_RED, "no red key");
	GO(5.7f, 10.2f);
	CHECK(use_at(&w, &p, 5.7f, 9.3f) == CL_USE_DOOR, "the coal door from inside");
	GO(5.7f, 8);
	GO(7, 2.8f);
	GO(11.6f, 2.8f);
	use_at(&w, &p, 13, 2.8f);
	GO(14, 2.8f);
	GO(18.8f, 3);
	CHECK(use_at(&w, &p, 20, 3) == CL_USE_DOOR && !p.won, "the red door");
	GO(21, 3);
	/* out of the cellar: the passage to the wine vaults, where its keys are of no more use */
	GO(22.5f, 3.0f);
	wait_s(&w, &p, 0.1f);
	p.keys = 0;                                     /* (on with empty pockets) */
	GO(23.7f, 3.0f);
	GO(24.7f, 3.0f);
	use_at(&w, &p, 25.8f, 3.0f);
	GO(27.0f, 3.0f);
	GO(30.9f, 3.0f);
	CHECK(use_at(&w, &p, 31.8f, 3.0f) == CL_USE_NEEDS_BRASS, "level 2: the gallery door without its key");
	GO(28.2f, 5.0f);
	GO(28.2f, 10.0f);
	GO(29.0f, 11.6f);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_BRASS, "level 2: no brass key");
	GO(28.2f, 10.0f);
	GO(28.2f, 5.0f);
	GO(30.9f, 3.0f);
	CHECK(use_at(&w, &p, 31.8f, 3.0f) == CL_USE_DOOR, "level 2: the gallery door");
	GO(33.0f, 3.0f);
	GO(37.2f, 3.0f);
	GO(37.2f, -1.8f);
	GO(37.2f, -3.5f);
	GO(40.7f, -4.0f);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_RED, "level 2: no red key");
	GO(37.2f, -3.5f);
	GO(37.2f, 3.0f);
	GO(39.9f, 3.0f);
	CHECK(use_at(&w, &p, 40.8f, 3.0f) == CL_USE_DOOR, "level 2: the red door");
	GO(42.0f, 3.0f);
	GO(43.0f, 3.0f);
	GO(44.0f, 3.0f);
	wait_s(&w, &p, 0.1f);
	p.keys = 0;
	GO(45.2f, 3.0f);
	GO(49.0f, 3.25f);
	GO(54.0f, 3.25f);
	GO(59.0f, 5.5f);
	GO(61.0f, 5.5f);
	wait_s(&w, &p, 4.0f);
	CHECK(fabsf(p.z - 1.2f) < 1e-3f, "level 3: the lift did not carry him up: z %.2f", p.z);
	GO(63.0f, 5.5f);
	GO(63.0f, 2.7f);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_BRASS, "level 3: no brass key");
	GO(63.0f, 5.5f);
	GO(61.0f, 5.5f);
	wait_s(&w, &p, 4.0f);
	GO(59.0f, 5.5f);
	GO(56.0f, 8.8f);
	CHECK(use_at(&w, &p, 56.0f, 9.8f) == CL_USE_DOOR, "level 3: the coal door");
	GO(56.0f, 12.0f);
	GO(51.6f, 12.0f);
	GO(48.5f, 12.0f);
	GO(46.0f, 15.7f);
	wait_s(&w, &p, 0.1f);
	CHECK(p.keys & 1u << CL_KEY_RED, "level 3: no red key");
	GO(48.5f, 12.0f);
	GO(51.6f, 12.0f);
	GO(60.4f, 12.2f);
	CHECK(use_at(&w, &p, 61.3f, 12.2f) == CL_USE_DOOR, "level 3: the red door");
	GO(63.0f, 12.2f);
	/* and up the stairs into the house, and out of its front door */
	GO(63.0f, 12.2f);
	GO(68.8f, 12.2f);
	CHECK(fabsf(p.z - 2.6f) < 0.05f, "not up in the house: %.2f", p.z);
	GO(79.2f, 12.2f);
	CHECK(use_at(&w, &p, 79.85f, 12.2f) == CL_USE_DOOR && !p.won, "the front door");
	GO(82.0f, 12.2f);
	walk(&w, &p, 89.0f, 12.2f, 8);
	cl_world_step(&w, &p, 0.02f);
	CHECK(p.won, "not out: %.2f %.2f %.2f", p.x, p.y, p.z);
}

/* one enemy and the cat in the vault */
static void one_foe(struct cl_map *w, struct cl_player *p, int type, float cx, float cy, float mx, float my)
{
	*w = *cellar_map();
	cl_player_start(w, p);
	p->x = cx;
	p->y = cy;
	p->sector = cl_sector_at(w, cx, cy);
	p->z = w->s[p->sector].floor;
	w->foes = 1;
	w->items = 0;
	struct cl_foe *o = &w->foe[0];
	o->type = type;
	o->hp = cl_foe_kinds[type].hp;
	o->x = mx;
	o->y = my;
	o->sector = cl_sector_at(w, mx, my);
	o->z = w->s[o->sector].floor;
}

/* keep shooting at it until it breaks; the corks or bottles gone */
static int shoot_down(struct cl_map *w, struct cl_player *p)
{
	int before = p->corks + p->bottles;
	for (int i = 0; i < 1000 && w->foe[0].state != CL_M_BROKEN; i++) {
		p->yaw = atan2f(w->foe[0].y - p->y, w->foe[0].x - p->x);
		cl_fire(w, p);
		cl_world_step(w, p, 0.02f);
	}
	return before - p->corks - p->bottles;
}

static void check_fight(void)
{
	const struct cl_map *m = cellar_map();
	int kinds[CL_F_N] = { 0 };
	CHECK(m->foes >= 12, "%d enemies", m->foes);
	for (int i = 0; i < m->foes; i++) {
		const struct cl_foe *o = &m->foe[i];
		kinds[o->type]++;
		CHECK(o->sector >= 0 && o->z == m->s[o->sector].floor && o->hp == cl_foe_kinds[o->type].hp && o->state == CL_M_IDLE, "enemy %d", i);
		CHECK(!cl_sees(m, o->sector, o->x, o->y, o->z + 0.3f, m->start_x, m->start_y, 1.2f + CL_EYE) || hypotf(o->x - m->start_x, o->y - m->start_y) > 8.0f,
		      "enemy %d sees the start", i);
	}
	CHECK(kinds[CL_F_MOUSE] && kinds[CL_F_RAT] && kinds[CL_F_THROWER], "not all three kinds");
	for (int i = 0; i < m->items; i++)
		CHECK(cl_sector_at(m, m->item[i].x, m->item[i].y) >= 0, "item %d is in the rock", i);
	static struct cl_map w;
	struct cl_player p;
	/* sight: not through walls, the pillar or a shut door */
	CHECK(!cl_sees(m, cl_sector_at(m, 6, 5), 6, 5, 0.5f, 11, 5, 0.5f), "seen through the pillar");
	CHECK(cl_sees(m, cl_sector_at(m, 6, 2), 6, 2, 0.5f, 11, 2, 0.5f), "not seen across the vault");
	CHECK(!cl_sees(m, cl_sector_at(m, 11, 2.8f), 11, 2.8f, 0.5f, 14, 2.8f, 0.5f), "seen through a shut door");
	/* a mouse comes and bites until the cat is down */
	one_foe(&w, &p, CL_F_MOUSE, 5.5f, 2, 11, 2);
	unsigned ev = 0;
	float near = 9;
	for (int i = 0; i < 150; i++) {
		ev |= cl_world_step(&w, &p, 0.02f);
		near = fminf(near, hypotf(w.foe[0].x - p.x, w.foe[0].y - p.y));
	}
	CHECK(near < 0.8f && (ev & CL_EV_BITTEN) && p.health < CL_HEALTH && !(ev & CL_EV_DOWN), "after 3 s: %.2f m, health %d", near, p.health);
	CHECK(near >= CL_RADIUS + cl_foe_kinds[CL_F_MOUSE].r - 0.02f, "the mouse is inside the cat: %.2f", near);
	for (int i = 0; i < 2000 && !(ev & CL_EV_DOWN); i++)
		ev |= cl_world_step(&w, &p, 0.02f);
	CHECK((ev & CL_EV_DOWN) && p.health == 0 && !cl_fire(&w, &p), "never down, health %d", p.health);
	/* the popgun: three corks break a mouse, more a rat; it has to load between them */
	one_foe(&w, &p, CL_F_MOUSE, 5.5f, 2, 9, 2.2f);
	CHECK(cl_fire(&w, &p) && !cl_fire(&w, &p) && p.corks == CL_CORKS_START - 1, "two corks at once");
	int mouse = 1 + shoot_down(&w, &p);
	CHECK(w.foe[0].state == CL_M_BROKEN && !cl_foes_left(&w) && mouse <= cl_foe_kinds[CL_F_MOUSE].hp + 2, "%d corks for a mouse", mouse);
	one_foe(&w, &p, CL_F_RAT, 5.5f, 2, 11, 2);
	int rat = shoot_down(&w, &p);
	CHECK(w.foe[0].state == CL_M_BROKEN && rat >= cl_foe_kinds[CL_F_RAT].hp, "%d corks for a rat", rat);
	/* a weapon not owned, nothing to shoot with, the claws */
	one_foe(&w, &p, CL_F_MOUSE, 5.5f, 2, 6.1f, 2);
	CHECK(!cl_select(&p, CL_W_FIZZ), "the champagne before it is found");
	p.corks = 0;
	CHECK(!cl_fire(&w, &p) && !cl_loaded(&p, CL_W_POPGUN), "shot without a cork");
	cl_cycle(&p, 1);
	CHECK(p.weapon == CL_W_CLAWS, "weapon %d", p.weapon);
	for (int i = 0; i < 200 && w.foe[0].state != CL_M_BROKEN; i++) {
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(w.foe[0].state == CL_M_BROKEN, "the claws did nothing, hp %d", w.foe[0].hp);
	/* the laser hits at once, takes no corks, and its battery fills again */
	one_foe(&w, &p, CL_F_MOUSE, 5.5f, 2, 7, 2);
	p.owned |= 1u << CL_W_LASER;
	cl_select(&p, CL_W_LASER);
	p.reload = 0;
	CHECK(cl_fire(&w, &p) && w.foe[0].hp == cl_foe_kinds[CL_F_MOUSE].hp - 1 && p.charge == CL_CHARGE_MAX - CL_CHARGE_SHOT, "hp %d, charge %.0f", w.foe[0].hp, (double)p.charge);
	for (int i = 0; i < 30 && w.foe[0].state != CL_M_BROKEN; i++) {
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(w.foe[0].state == CL_M_BROKEN && p.corks == CL_CORKS_START, "hp %d, corks %d", w.foe[0].hp, p.corks);
	p.charge = 0;
	p.reload = 0;
	CHECK(!cl_fire(&w, &p), "a shot with an empty battery");
	for (int i = 0; i < 100; i++)
		cl_world_step(&w, &p, 0.02f), cl_player_step(&w, &p, &(struct cl_input){ 0 }, 0.02f);
	CHECK(p.charge > 2 * CL_CHARGE_SHOT, "the battery stays empty: %.0f", (double)p.charge);
	/* the champagne takes a rat and the mouse beside it; going off in the cat's face hurts the cat */
	one_foe(&w, &p, CL_F_RAT, 5.5f, 2, 10, 2);
	w.foes = 2;
	w.foe[1] = w.foe[0];
	w.foe[1].type = CL_F_MOUSE;
	w.foe[1].hp = 3;
	w.foe[1].y = 2.6f;
	p.owned |= 1u << CL_W_FIZZ;
	p.bottles = 2;
	cl_select(&p, CL_W_FIZZ);
	ev = 0;
	for (int i = 0; i < 80; i++) {
		if (i < 20)
			cl_fire(&w, &p);
		ev |= cl_world_step(&w, &p, 0.02f);
	}
	CHECK((ev & CL_EV_BURST) && w.foe[0].hp < cl_foe_kinds[CL_F_RAT].hp && w.foe[1].state == CL_M_BROKEN && p.bottles == 1, "rat hp %d, mouse hp %d", w.foe[0].hp, w.foe[1].hp);
	one_foe(&w, &p, CL_F_RAT, 5.5f, 2, 6.4f, 2);
	p.owned |= 1u << CL_W_FIZZ;
	p.bottles = 1;
	cl_select(&p, CL_W_FIZZ);
	for (int i = 0; i < 30; i++) {
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(p.health < CL_HEALTH, "the champagne did not hurt the cat");
	/* a thrower keeps its distance and its nuts hit a cat that stands */
	one_foe(&w, &p, CL_F_THROWER, 5.5f, 2, 10, 2);
	for (int i = 0; i < 200; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(p.health < CL_HEALTH && hypotf(w.foe[0].x - p.x, w.foe[0].y - p.y) > 3.0f, "health %d, at %.2f", p.health, w.foe[0].x);
	/* a ghost: no bite, a hundredth of the cat's life every second that it touches; it can be destroyed like the others */
	one_foe(&w, &p, CL_F_GHOST, 5.5f, 2, 6.1f, 2);
	for (int i = 0; i < 500; i++)                   /* ten seconds, give or take the moment it takes to drift up */
		cl_world_step(&w, &p, 0.02f);
	CHECK(p.health <= CL_HEALTH - 9 && p.health >= CL_HEALTH - 10, "the ghost took %d", CL_HEALTH - p.health);
	for (int i = 0; i < 200 && w.foe[0].state != CL_M_BROKEN; i++) {
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(w.foe[0].state == CL_M_BROKEN, "the ghost stands, hp %d", w.foe[0].hp);
	/* things are picked up when there is a use for them */
	cl_player_start(m, &p);
	w = *m;
	w.foes = 0;
	w.items = 1;
	w.item[0] = (struct cl_item){ .x = p.x, .y = p.y, .kind = CL_IT_FISH };
	ev = cl_world_step(&w, &p, 0.02f);
	CHECK(!ev && !w.item[0].taken, "a fish taken in full health");
	p.health = 95;
	ev = cl_world_step(&w, &p, 0.02f);
	CHECK(ev == CL_EV_FISH && w.item[0].taken && p.health == CL_HEALTH, "health %d", p.health);
	w.item[0] = (struct cl_item){ .x = p.x, .y = p.y, .kind = CL_IT_LASER };
	ev = cl_world_step(&w, &p, 0.02f);
	CHECK(ev == CL_EV_LASER && p.weapon == CL_W_LASER && p.charge == CL_CHARGE_MAX, "weapon %d", p.weapon);
	/* round a corner: it finds its way to a cat it no longer sees */
	one_foe(&w, &p, CL_F_MOUSE, 5.5f, 5, 10, 5);
	CHECK(w.foe[0].sector >= 0 && !cl_sees(&w, w.foe[0].sector, 10, 5, 0.3f, 5.5f, 5, CL_EYE), "the pillar is not between them");
	w.foe[0].state = CL_M_CHASE;
	for (int i = 0; i < 300 && p.health == CL_HEALTH; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(p.health < CL_HEALTH, "it did not get round the pillar: %.2f %.2f", w.foe[0].x, w.foe[0].y);
	/* every picture has something on it */
	for (int t = 0; t < CL_F_N; t++)
		for (int a = 0; a < CL_ART_N; a++) {
			int n = 0;
			for (int i = 0; i < CL_ART_W * CL_ART_H; i++)
				n += cl_foe_art(t, a)[i] != 0;
			CHECK(n > 100, "picture %d of %d has %d pixels", a, t, n);
		}
	for (int k = CL_IT_FISH; k < CL_IT_N; k++) {
		int n = 0;
		for (int i = 0; i < CL_ART_W * CL_ART_H; i++)
			n += cl_item_art(k)[i] != 0;
		CHECK(n > 100, "item %d has %d pixels", k, n);
	}
}

/* every level and skill is sound: the map, what lies in it, who stands in it; and each level can be played through */
static int foes_of(int level, int skill)
{
	static struct cl_map w;
	load(&w, level, skill);
	return w.foes;
}

static void check_levels(void)
{
	static struct cl_map w;
	for (int level = 0; level < T_LEVELS; level++) {
		load(&w, level, CL_TIGER);
		g_some_only = level != T_CELLAR_HOUSE;
		check_map(&w);
		g_some_only = false;
		int exits = 0, keys = 0;
		for (int i = 0; i < w.n; i++) {
			exits += w.s[i].kind == CL_EXIT;
			CHECK(w.s[i].n < CL_EDGES, "level %d sector %d is full of corners", level, i);
		}
		for (int i = 0; i < w.items; i++) {
			keys += w.item[i].kind == CL_IT_KEY;
			CHECK(cl_sector_at(&w, w.item[i].x, w.item[i].y) >= 0, "level %d item %d is in the rock", level, i);
		}
		CHECK(exits == 1 && keys == (level == 0 ? 6 : level < 3 ? 1 : 0), "level %d: %d exits, %d keys", level, exits, keys);
		for (int i = 0; i < w.foes; i++) {
			const struct cl_foe *o = &w.foe[i];
			CHECK(cl_sector_at(&w, o->x, o->y) >= 0, "level %d enemy %d is in the rock", level, i);
			CHECK(!cl_sees(&w, o->sector, o->x, o->y, o->z + 0.3f, w.start_x, w.start_y,
			               w.s[cl_sector_z(&w, w.start_x, w.start_y, w.start_z)].floor + CL_EYE) ||
			      hypotf(o->x - w.start_x, o->y - w.start_y) > 8.0f, "level %d enemy %d sees the start", level, i);
		}
		CHECK(foes_of(level, CL_KITTEN) < foes_of(level, CL_CAT) && foes_of(level, CL_CAT) < foes_of(level, CL_TIGER), "level %d: the skills", level);
	}
	/* a bite by skill */
	for (int skill = 0; skill < CL_SKILLS; skill++) {
		struct cl_player p;
		load(&w, 0, skill);
		cl_player_start(&w, &p);
		w.foes = 1;
		w.foe[0].x = p.x + 0.6f;
		w.foe[0].y = p.y;
		w.foe[0].sector = cl_sector_at(&w, w.foe[0].x, p.y);
		w.foe[0].z = w.s[w.foe[0].sector].floor;
		w.foe[0].state = CL_M_CHASE;
		for (int i = 0; i < 100 && p.health == CL_HEALTH; i++)
			cl_world_step(&w, &p, 0.02f);
		int want[CL_SKILLS] = { 4, 8, 12 };
		CHECK(CL_HEALTH - p.health == want[skill], "skill %d: a bite took %d", skill, CL_HEALTH - p.health);
	}
	/* what is carried on */
	struct cl_player p, was = { .health = 3, .owned = 1u << CL_W_FIZZ, .weapon = CL_W_FIZZ, .corks = 33, .bottles = 4, .keys = 6 };
	load(&w, 1, CL_CAT);
	cl_player_enter(&w, &p, &was);
	CHECK(p.health == CL_HEALTH / 2 && p.weapon == CL_W_FIZZ && p.corks == 33 && p.bottles == 4 && !p.keys && (p.owned & 1u << CL_W_POPGUN), "carried: %d %d %d",
	      p.health, p.weapon, p.corks);
}

/* the editor's model: the new level, the file there and back, what is refused, what is wrong with a level */
static void check_editor(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	static char text[65536];
	char err[160];
	int room;
	ce_new(&d);
	CHECK(!ce_check(&d, &room), "the new level: %s", ce_check(&d, &room));
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	CHECK(e.rooms == d.rooms && e.foes == d.foes && e.room[1].kind == CL_DOOR && e.start_x == d.start_x, "it came back changed");
	/* it plays: through the door and out */
	cl_map_design(&w, &d, CL_CAT);
	check_map(&w);
	w.foes = 0;
	struct cl_player p;
	cl_player_enter(&w, &p, NULL);
	GO(7.2f, 4.75f);
	CHECK(use_at(&w, &p, 8.2f, 4.75f) == CL_USE_DOOR, "its door");
	GO(10, 4.75f);
	CHECK(p.won, "not out of the new level");
	/* refused, and the design not touched */
	static const char *const bad[] = { "", "nonsense\n", "cellar-level 1\nroom 1 1 4\n", "cellar-level 1\nroom 0 0 4 4 0 2 0 1 0 0 0\n",
		                           "cellar-level 1\nroom 1 1 4 4 nan 2 0 1 0 0 0\n", "cellar-level 1\nroom 1 1 4 4 0 2 0 1 99 0 0\n",
		                           "cellar-level 1\nroom 1 1 4 4 0 2 0 1 0 0 0\nroom 2 2 5 5 0 2 0 1 0 0 0\n", "cellar-level 1\nfoe 2 2 7 0\n",
		                           "cellar-level 1\nitem 2 2 0 0\n", "cellar-level 1\nstart 1e30 1 0\n" };
	for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
		e.rooms = 77;
		CHECK(!ce_parse(&e, bad[i], err, sizeof err) && e.rooms == 77, "file %zu was taken", i);
	}
	/* a locked door without its key, then with it; a step too high; a lift that gets there; a room taken out with what was in it */
	d.room[1].key = CL_KEY_RED;
	CHECK(ce_check(&d, &room), "no key and no complaint");
	d.item[d.items++] = (struct cl_item){ .x = 4, .y = 6, .kind = CL_IT_KEY, .key = CL_KEY_RED };
	CHECK(!ce_check(&d, &room), "with the key: %s", ce_check(&d, &room));
	d.room[2].floor = 1.2f;
	CHECK(ce_check(&d, &room), "a wall of 1.2 m walked up");
	d.room[1].kind = CL_LIFT;
	d.room[1].key = 0;
	d.room[1].top = 1.2f;
	CHECK(!ce_check(&d, &room), "by the lift: %s", ce_check(&d, &room));
	d.room[2].kind = CL_PLAIN;
	CHECK(ce_check(&d, &room), "no way out and no complaint");
	ce_room_delete(&d, 0);
	CHECK(d.rooms == 2 && !d.items && !d.foes, "%d rooms, %d things, %d enemies", d.rooms, d.items, d.foes);
	/* stairs: walked up from the room behind them; to a higher room they lead evenly; refused on a room */
	ce_new(&d);
	const char *why = NULL;
	int steps = ce_stairs(&d, 2, 3, 0.5f, 4, &why);
	CHECK(steps == 3 && d.room[d.rooms - 1].floor > 0.85f && d.room[d.rooms - 1].floor < 0.95f, "%d steps: %s", steps, why ? why : "");
	CHECK(!ce_check(&d, &room) && ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "with stairs: %s", ce_check(&d, &room));
	cl_map_design(&w, &d, CL_CAT);
	check_map(&w);
	w.foes = 0;
	cl_player_enter(&w, &p, NULL);
	GO(2.2f, 3.5f);
	GO(0.8f, 3.5f);
	CHECK(p.z > 0.8f, "not up the stairs: %.2f", (double)p.z);
	CHECK(!ce_stairs(&d, 3, 3, 6, 4, &why) && why, "stairs on a room");
	ce_new(&d);
	d.room[d.rooms] = (struct cl_room){ .floor = 1.2f, .height = 2.5f, .light = 0.7f, .n = 4, .x = { 2, 8, 8, 2 }, .y = { 9, 9, 12, 12 } };
	d.rooms++;
	steps = ce_stairs(&d, 3, 7, 4, 9, &why);
	CHECK(steps == 3 && d.room[d.rooms - 3].floor < d.room[d.rooms - 1].floor && d.room[d.rooms - 1].floor < 1.0f, "%d steps to 1.2: %s", steps, why ? why : "");

	/* a slanted door: dragged along a 45 degree wall and across it; it fits, keeps in the file, opens and is walked through */
	d = (struct cl_design){ .rooms = 2, .start_x = 11, .start_y = 11 };
	d.room[0] = (struct cl_room){ .height = 2.5f, .light = 0.8f, .n = 4, .x = { 10, 15, 11, 10 }, .y = { 10, 10, 14, 14 } };
	d.room[1] = (struct cl_room){ .height = 2.5f, .light = 0.8f, .kind = CL_EXIT, .n = 4, .x = { 15.5f, 17, 13, 11.5f }, .y = { 10.5f, 12, 16, 14.5f } };
	struct cl_room door;
	CHECK(ce_slant_door(&d, 10, 12, 10.5f, 13, 0.2f, &door, &why) == 0, "a straight wall taken for a slanted one");
	CHECK(ce_slant_door(&d, 13, 12, 13, 12, 0.2f, &door, &why) == 1 && fabsf(hypotf(door.x[1] - door.x[0], door.y[1] - door.y[0]) - 1.5f) < 0.01f,
	      "a click makes no door: %s", why);
	/* walls at odd angles that are not quite parallel, long ones: from wall to wall all the same, and the file keeps it fitting */
	static struct cl_design o;
	o = (struct cl_design){ .rooms = 2, .start_x = 55, .start_y = 80 };
	o.room[0] = (struct cl_room){ .height = 2.5f, .light = 0.7f, .n = 4, .x = { 44.5f, 61, 75.5f, 61 }, .y = { 70, 70, 86.5f, 86.5f } };
	o.room[1] = (struct cl_room){ .height = 2.5f, .light = 0.7f, .kind = CL_EXIT, .n = 4, .x = { 62.5f, 62.5f, 90, 76 }, .y = { 71, 56.5f, 56.5f, 86.5f } };
	CHECK(ce_slant_door(&o, 68.3f, 78.3f, 69.5f, 77.6f, 0.3f, &door, &why) == 1, "between odd walls: %s", why);
	o.room[o.rooms++] = door;
	CHECK(ce_print(&o, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "odd door, there and back: %s", err);
	cl_map_design(&w, &e, CL_CAT);
	int portals = 0;
	for (int k = 0; k < w.s[2].n; k++)
		portals += w.s[2].next[k][0] >= 0;
	CHECK(portals == 2, "the odd door joins %d rooms", portals);
	CHECK(ce_slant_door(&d, 14.5f, 10.5f, 12.5f, 13.5f, 0.2f, &door, &why) == 1, "no slanted door: %s", why);
	d.room[d.rooms++] = door;
	CHECK(!ce_check(&d, &room) && ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "slanted door: %s", ce_check(&d, &room));
	cl_map_design(&w, &d, CL_CAT);
	w.foes = 0;
	cl_player_enter(&w, &p, NULL);
	CHECK(!go(&w, &p, 14, 14) , "through the closed slanted door");
	CHECK(use_at(&w, &p, 14, 14) == CL_USE_DOOR, "the slanted door does not open");
	GO(14, 14);
	CHECK(p.won, "not through the slanted door");

	/* moved to the middle: the same plan, room on every side */
	ce_new(&d);
	ce_centre(&d);
	float x0, y0, x1, y1;
	ce_bounds(&d.room[0], &x0, &y0, &x1, &y1);
	CHECK(x0 > 40 && y0 > 40 && x1 - x0 == 6 && y1 - y0 == 5 && d.start_x - x0 == 1 && !ce_check(&d, &room), "centred: %.1f %.1f", (double)x0, (double)y0);
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "centred, there and back: %s", err);

	/* a name, a slanted wall: kept in the file and walked through */
	ce_new(&d);
	snprintf(d.name, sizeof d.name, "Cheese Alley");
	d.room[0].n = 5;                                        /* the north east corner cut off: (2,2) (6,2) (8,3.5) (8,7) (2,7) */
	d.room[0].x[1] = 6;
	d.room[0].x[4] = d.room[0].x[3];
	d.room[0].y[4] = d.room[0].y[3];
	d.room[0].x[3] = d.room[0].x[2];
	d.room[0].y[3] = d.room[0].y[2];
	d.room[0].x[2] = 8;
	d.room[0].y[2] = 3.5f;
	d.foes = 0;
	CHECK(!ce_room_bad(&d.room[0]) && !ce_check(&d, &room), "slanted: %s", ce_check(&d, &room));
	CHECK(ce_print(&d, text, sizeof text) > 0 && strstr(text, "\npoly ") && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	CHECK(!strcmp(e.name, "Cheese Alley") && e.room[0].n == 5 && e.room[0].y[2] == 3.5f, "name %s, %d corners", e.name, e.room[0].n);
	cl_map_design(&w, &e, CL_CAT);
	check_map(&w);
	cl_player_enter(&w, &p, NULL);
	walk(&w, &p, 7.9f, 2.1f, 3);                            /* into the slanted wall: it stops him */
	CHECK(cl_sector_at(&w, p.x, p.y) == 0 && p.y > 2.0f + (p.x - 6.0f) * 0.75f, "through the slanted wall: %.2f %.2f", p.x, p.y);
	/* walls that cross, one room over another in the same place */
	struct cl_room r = d.room[0];
	r.x[1] = 3;
	r.y[1] = 8;
	CHECK(ce_room_bad(&r), "crossing walls");
	CHECK(ce_overlaps(&d, &d.room[0], -1), "a room on itself");
	ce_rect(&r, 7, 1, 8.5f, 2.5f);
	CHECK(ce_overlaps(&d, &r, -1) == false, "a room in the corner that was cut off");
	static const char *const poly[] = { "cellar-level 1\npoly 0 2 0 1 0 0 0 2 1 1 3 3\n", "cellar-level 1\npoly 0 2 0 1 0 0 0 3 1 1 3 3 5\n",
		                            "cellar-level 1\npoly 0 2 0 1 0 0 0 99 1 1\n", "cellar-level 1\npoly 0 2 0 1 0 0 0 4 1 1 4 4 4 1 1 4\n" };
	for (size_t i = 0; i < sizeof poly / sizeof poly[0]; i++)
		CHECK(!ce_parse(&e, poly[i], err, sizeof err), "polygon file %zu was taken", i);
}

/* the keys: the usual ones, moved, taken from another, kept in the file */
static void check_keys(void)
{
	struct ck_keys k, l;
	char text[4096], name[24];
	ck_defaults(&k);
	CHECK(ck_is(&k, CK_FORWARD, 17) && ck_is(&k, CK_FORWARD, 103) && !ck_is(&k, CK_LEFT, 0), "the usual keys");
	for (int a = 0; a < CK_N; a++)
		for (int b = 0; b < CK_N; b++)
			for (int s = 0; a != b && s < CK_SLOTS; s++)
				CHECK(!ck_is(&k, b, k.key[a][s]), "%s and %s share a key", ck_act_name(a), ck_act_name(b));
	CHECK(ck_bind(&k, CK_USE, 0, 17) == CK_FORWARD && ck_is(&k, CK_USE, 17) && !ck_is(&k, CK_FORWARD, 17) && ck_is(&k, CK_FORWARD, 103), "taken over");
	CHECK(ck_bind(&k, CK_USE, 0, 1) == -1 && ck_is(&k, CK_USE, 17), "Esc was given away");
	ck_bind(&k, CK_JUMP, 1, 45);
	k.sens = 17;
	k.invert = true;
	CHECK(ck_print(&k, text, sizeof text) > 0, "no text");
	ck_defaults(&l);
	ck_parse(&l, text);
	CHECK(!memcmp(&k, &l, sizeof k), "the file changed them");
	ck_parse(&l, "key jump = 999 0\nkey nothing = 1 2\nsensitivity = 500\nrubbish\n");
	CHECK(!memcmp(&k, &l, sizeof k), "rubbish was taken");
	ck_key_name(57, name, sizeof name);
	CHECK(!strcmp(name, "Space"), "57 is %s", name);
	ck_key_name(45, name, sizeof name);
	CHECK(!strcmp(name, "X"), "45 is %s", name);
}

/* the third person camera: its full length in the open, short against a wall, never through one */
static void check_chase(void)
{
	static struct cl_map w;
	struct cl_design d;
	struct cl_player p;
	float x, y, z;
	int sector;
	ce_new(&d);
	d.foes = 0;
	cl_map_design(&w, &d, CL_CAT);
	cl_player_enter(&w, &p, NULL);
	p.x = 6;
	p.y = 4.5f;
	p.yaw = 0;
	p.sector = cl_sector_at(&w, p.x, p.y);
	float got = cl_chase(&w, &p, &x, &y, &z, &sector);
	CHECK(got > 2.05f && x < 4.0f && x > 3.8f && z > cl_player_eye(&p) + 0.25f && sector == p.sector, "in the open: %.2f at %.2f", got, x);
	p.x = 2.4f;                                             /* the west wall is at 2 */
	got = cl_chase(&w, &p, &x, &y, &z, &sector);
	CHECK(got < CL_CHASE_NEAR && x >= 2.1f && cl_sector_at(&w, x, y) >= 0, "against the wall: %.2f at %.2f", got, x);
	for (int i = 0; i < 64; i++) {
		p.x = 5;
		p.yaw = (float)i * 0.1f;
		cl_chase(&w, &p, &x, &y, &z, &sector);
		CHECK(cl_sector_at(&w, x, y) >= 0 && x > 2.05f && y > 2.05f && y < 6.95f, "outside at yaw %.1f: %.2f %.2f", p.yaw, x, y);
	}
}

static void check_walking(const struct cl_map *m)
{
	struct cl_player p;
	cl_player_start(m, &p);
	CHECK(fabsf(p.z - 1.2f) < 1e-3f, "starts on the landing, z %.2f", p.z);
	CHECK(walk(m, &p, 6, 5, 5) && fabsf(p.z) < 1e-3f, "down the stairs: %.2f %.2f %.2f", p.x, p.y, p.z);
	CHECK(walk(m, &p, 2.3f, 5, 5) && fabsf(p.z - 0.9f) < 1e-3f, "up the stairs again: z %.2f", p.z);
	/* a wall stops the cat its own radius away */
	walk(m, &p, 6, 5, 5);
	walk(m, &p, 5, -3, 4);
	CHECK(fabsf(p.y - (1 + CL_RADIUS)) < 0.01f, "stopped at the north wall: y %.3f", p.y);
	/* the pillar is in the way */
	walk(m, &p, 6, 5, 5);
	walk(m, &p, 11, 5, 3);
	CHECK(p.x < 7.6f - CL_RADIUS + 0.01f, "stopped at the pillar: x %.3f", p.x);
	/* the whole round: round the pillar, the arch, the wine cellar, the passage down, the boiler, the crawl hole back up */
	static struct cl_map open;                      /* the same level with its doors held open */
	open = *m;
	for (int i = 0; i < open.n; i++)
		if (open.s[i].kind == CL_DOOR)
			open.s[i].ceil = open.s[i].high;
	m = &open;
	static const float round[][2] = { { 7, 2.8f }, { 11, 2.8f }, { 14, 2.8f }, { 15.1f, 4.5f }, { 15.1f, 11 }, { 15.1f, 13 }, { 10.8f, 13 }, { 10.8f, 10 }, { 10.8f, 8 }, { 7, 7 }, { 5.7f, 8.5f }, { 5.7f, 12 } };
	for (size_t i = 0; i < sizeof round / sizeof round[0]; i++)
		CHECK(walk(m, &p, round[i][0], round[i][1], 8), "leg %zu to %.1f %.1f: at %.2f %.2f %.2f (sector %d)", i, round[i][0], round[i][1], p.x, p.y, p.z, p.sector);
	CHECK(fabsf(p.z + 0.3f) < 1e-3f, "in the coal room, z %.2f", p.z);
	/* a jump leaves the ground and comes back */
	float high = p.z;
	for (int i = 0; i < 60; i++) {
		cl_player_step(m, &p, &(struct cl_input){ .jump = i == 0 }, 0.02f);
		high = fmaxf(high, p.z);
	}
	CHECK(high > 0.1f && p.on_ground && fabsf(p.z + 0.3f) < 1e-3f, "jumped to %.2f, landed at %.2f", high, p.z);
	/* a jump under the ceiling of the crawl hole goes nowhere */
	p = (struct cl_player){ .x = 10.8f, .y = 10, .z = 0, .on_ground = true, .sector = cl_sector_at(m, 10.8f, 10) };
	for (int i = 0; i < 30; i++) {
		cl_player_step(m, &p, &(struct cl_input){ .jump = i == 0 }, 0.02f);
		CHECK(p.z + CL_HEIGHT <= 1.0f + 1e-3f, "the head is in the ceiling: z %.2f", p.z);
	}
	/* pushed at random for a long time the cat never gets into the rock */
	cl_player_start(m, &p);
	unsigned r = 12345;
	struct cl_input in = { 0 };
	int bad = 0;
	for (int i = 0; i < 200000; i++) {
		if (i % 40 == 0) {
			r = r * 1103515245u + 12345u;
			p.yaw = (float)(r >> 8 & 1023) / 1023.0f * 6.2832f;
			in = (struct cl_input){ .fwd = 1, .run = r >> 20 & 1, .jump = (r >> 22 & 3) == 0 };
		}
		cl_player_step(m, &p, &in, 0.02f);
		bad += cl_sector_at(m, p.x, p.y) != p.sector || p.z < m->s[p.sector].floor - 1e-3f;
	}
	CHECK(!bad, "%d steps ended outside the map or under the floor", bad);
}

static void check_picture(const struct cl_map *m)
{
	enum { W = 160, H = 100 };
	static uint32_t a[W * H], b[W * H];
	int holes = 0, differ = 0, black = 0;
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *s = &m->s[i];
		float x = 0, y = 0;
		for (int k = 0; k < s->n; k++) {
			x += s->x[k] / (float)s->n;
			y += s->y[k] / (float)s->n;
		}
		if (cl_sector_at(m, x, y) != i || s->ceil - s->floor < CL_HEIGHT)
			continue;
		for (int turn = 0; turn < 8; turn++) {
			struct cl_camera c = { x, y, s->floor + CL_EYE, (float)turn * 0.7854f, (float)(turn % 3 - 1) * 0.5f, i, (float)turn, NULL, 0, 0, 0 };
			memset(a, 0, sizeof a);
			memset(b, 0, sizeof b);
			cl_render(m, &c, a, W, H, W, 1);
			cl_render(m, &c, b, W, H, W, 4);
			for (int p = 0; p < W * H; p++)
				holes += !a[p];
			for (int p = 0; p < W * H; p++)
				black += a[p] == 0xFF000000u;
			differ += memcmp(a, b, sizeof a) != 0;
		}
	}
	CHECK(!holes, "%d pixels were not painted", holes);
	/* a column nothing was found for is painted pure black: hardly any pixel of a real surface is */
	CHECK(black < W * H / 20, "%d pixels are pure black", black);
	CHECK(!differ, "%d pictures differ between 1 and 4 threads", differ);
}

static double now_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

/* storeys: a room over a room beside a yard - the upper one opens to the yard like a balcony */
static void check_storeys(void)
{
	static struct cl_design d;
	static struct cl_map m;
	memset(&d, 0, sizeof d);
	d.rooms = 3;
	d.room[0] = (struct cl_room){ .n = 4, .x = { 1, 9, 9, 1 }, .y = { 1, 1, 7, 7 }, .floor = 0, .height = 8, .light = 1 };      /* the yard */
	d.room[1] = (struct cl_room){ .n = 4, .x = { 9, 13, 13, 9 }, .y = { 1, 1, 7, 7 }, .floor = 0, .height = 2.6f, .light = 0.8f };
	d.room[2] = (struct cl_room){ .n = 4, .x = { 9, 13, 13, 9 }, .y = { 1, 1, 7, 7 }, .floor = 3, .height = 2.6f, .light = 0.8f };
	d.start_x = 5;
	d.start_y = 4;
	cl_map_design(&m, &d, CL_CAT);
	CHECK(m.s[0].next[1][0] >= 0 && m.s[0].next[1][1] >= 0, "the yard's wall leads to one storey only");
	CHECK(m.s[2].next[1][0] < 0 && m.s[1].next[0][0] < 0, "a storey took the one over it for a neighbour");
	CHECK(cl_sector_z(&m, 11, 4, 0) == 1 && cl_sector_z(&m, 11, 4, 3) == 2, "the storey is chosen by the height");
	CHECK(cl_sees(&m, 0, 5, 4, 3.5f, 12, 4, 3.5f) && cl_sees(&m, 0, 5, 4, 1, 12, 4, 0.5f), "the yard does not see into the house");
	CHECK(!cl_sees(&m, 1, 10, 4, 0.5f, 12, 4, 3.5f), "seen through the floor");
	struct cl_player p;
	cl_player_start(&m, &p);
	for (int i = 0; i < 150; i++)
		cl_player_step(&m, &p, &(struct cl_input){ .fwd = 1 }, 0.02f);
	CHECK(p.sector == 1 && p.z == 0.0f, "walking in: sector %d, z %.2f", p.sector, (double)p.z);
	p.x = 12;                                       /* upstairs, walking west: off the balcony into the yard */
	p.z = 3;
	p.sector = 2;
	p.yaw = (float)M_PI;
	for (int i = 0; i < 150; i++)
		cl_player_step(&m, &p, &(struct cl_input){ .fwd = 1 }, 0.02f);
	CHECK(p.sector == 0 && p.z == 0.0f, "off the balcony: sector %d, z %.2f", p.sector, (double)p.z);
	static uint32_t px[320 * 200];
	struct cl_camera c = { .x = 3, .y = 4, .z = 1.5f, .sector = 0 };
	cl_render(&m, &c, px, 320, 200, 320, 2);
}

/* the smallest house is still one: found and taken down */
static void check_shed(void)
{
	static struct cl_design d;
	const char *why = NULL;
	float x0, y0, x1, y1;
	ce_meadow(&d);
	CHECK(ce_house(&d, 100, 100, 101.5f, 101.5f, 2, CL_ST_HOUSE, &why), "no shed: %s", why);
	ce_roof(&d, 100, 100, 101.5f, 101.5f, 2);
	CHECK(ce_house_at(&d, 100.75f, 100.75f, &x0, &y0, &x1, &y1) && x1 - x0 < 1.6f, "the shed is not found");
	CHECK(ce_house_delete(&d, 100.75f, 100.75f) && !d.roofs && !ce_house_at(&d, 100.75f, 100.75f, &x0, &y0, &x1, &y1), "the shed stays");
}

/* the editor's house: a yard, a house of two storeys on it, stairs, a window, a balcony - kept in a file and walked */
static void check_furnish(void)
{
	static struct cl_design d, back;
	static struct cl_map m;
	const char *why = NULL;
	char err[160];
	static char text[200000];
	ce_meadow(&d);
	CHECK(ce_house(&d, 98, 98, 108, 106, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	CHECK(ce_piece_place(&d, CL_P_BED, 101, 98.6f, 0, CL_DIR_SOUTH, &why), "no bed: %s", why);
	CHECK(d.piece[0].dir == CL_DIR_SOUTH && d.piece[0].z == 0.0f, "not by the north wall: %d", d.piece[0].dir);
	CHECK(!ce_piece_place(&d, CL_P_SOFA, 101, 98.6f, 0, CL_DIR_SOUTH, &why), "a sofa in the bed");
	CHECK(!ce_piece_place(&d, CL_P_BED, 120, 120, 0, CL_DIR_SOUTH, &why), "a bed on the meadow");
	CHECK(ce_piece_place(&d, CL_P_CABINET, 107.6f, 102, 0, CL_DIR_SOUTH, &why), "no cabinet: %s", why);
	CHECK(d.piece[1].dir == CL_DIR_WEST, "not by the east wall: %d", d.piece[1].dir);
	CHECK(ce_piece_place(&d, CL_P_TABLE, 103, 102, 0, CL_DIR_EAST, &why), "no table out in the room: %s", why);
	CHECK(d.piece[2].dir == CL_DIR_EAST, "the table faces %d", d.piece[2].dir);
	CHECK(ce_piece_turn(&d, 2, &why) && d.piece[2].dir == CL_DIR_SOUTH, "the table is not turned: %s", why);
	ce_piece_delete(&d, 2);
	CHECK(ce_piece_turn(&d, 0, &why), "the bed is not turned by the wall: %s", why);
	CHECK(ce_piece_turn(&d, 0, &why) && ce_piece_turn(&d, 0, &why) && ce_piece_turn(&d, 0, &why), "nor on round: %s", why);
	d.pieces = 0;
	CHECK(ce_piece_place(&d, CL_P_BED, 101, 98.6f, 0, CL_DIR_SOUTH, &why) && ce_piece_place(&d, CL_P_CABINET, 107.6f, 102, 0, CL_DIR_SOUTH, &why), "again: %s", why);
	CHECK(ce_piece_at(&d, 101, 98.6f, 0) == 0 && ce_piece_at(&d, 101, 98.6f, 1) < 0, "the bed is not found");
	cl_map_design(&m, &d, 1);
	float x0, y0, x1, y1;
	ce_piece_box(&d.piece[0], &x0, &y0, &x1, &y1);
	int at = cl_sector_z(&m, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, 0.6f);
	CHECK(at >= 0 && m.s[at].floor > 0.3f && m.s[at].floor < 1.2f, "the bed is not built");
	CHECK(!ce_site_add(&d, 98, 98, 108, 106, &why), "a building with nobody to clean out");
	d.foe[d.foes++] = (struct cl_foe_at){ .x = 104, .y = 103, .type = CL_F_MOUSE };
	CHECK(ce_site_add(&d, 98, 98, 108, 106, &why) && d.sites == 1 && d.foe[d.foes - 1].group == 1, "no building to clean: %s", why);
	why = ce_check(&d, NULL);
	CHECK(!why, "cannot be played: %s", why);
	size_t n = ce_print(&d, text, sizeof text);
	CHECK(n > 0 && ce_parse(&back, text, err, sizeof err), "the file: %s", err);
	CHECK(back.pieces == 2 && back.sites == 1 && back.foe[back.foes - 1].group == 1, "lost in the file");
	ce_site_delete(&d, 0);
	CHECK(!d.sites && !d.foe[d.foes - 1].group, "the building stays");
	CHECK(ce_house_delete(&d, 98.0f, 100.0f) && !d.pieces, "the furniture outlives the house: %d", d.pieces);
	for (int k = 0; k < CL_P_N; k++) {      /* every piece there is: placed, and built higher than the floor somewhere */
		ce_meadow(&d);
		CHECK(ce_house(&d, 98, 98, 108, 106, 1, CL_ST_HOUSE, &why), "no house: %s", why);
		CHECK(ce_piece_place(&d, k, 101, 98.6f, 0, CL_DIR_SOUTH, &why), "piece %d: %s", k, why);
		cl_map_design(&m, &d, 1);
		ce_piece_box(&d.piece[0], &x0, &y0, &x1, &y1);
		bool built = false;
		for (float x = x0 + 0.02f; x < x1; x += 0.05f)
			for (float y = y0 + 0.02f; y < y1; y += 0.05f) {
				int on = cl_sector_z(&m, x, y, 1.6f);
				built |= on >= 0 && m.s[on].floor > 0.03f;
			}
		CHECK(built, "piece %d is not built", k);
	}
}

static void check_house(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	static char text[65536];
	char err[160];
	const char *why = "";
	int room = 0;
	memset(&d, 0, sizeof d);
	d.rooms = 1;
	d.room[0] = (struct cl_room){ .height = CL_SKY_H, .light = 1, .style = CL_ST_GARDEN };
	ce_rect(&d.room[0], 2, 2, 24, 22);
	d.start_x = 10;
	d.start_y = 18;
	d.start_yaw = -(float)M_PI / 2;
	CHECK(ce_house(&d, 6, 6, 16, 14, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	CHECK(!ce_house(&d, 7, 7, 12, 12, 1, CL_ST_LOGS, &why), "a house in a house");
	CHECK(ce_house_stairs(&d, 8, 6.3f, 12, 7.8f, 0, &why) == 8, "no stairs: %s", why);
	CHECK(ce_opening(&d, 6.1f, 10, 0, false, 1.2f, CL_SILL, CL_PANE, &why) >= 0 && ce_opening(&d, 6.1f, 10, 1, false, 1.2f, CL_SILL, CL_PANE, &why) >= 0, "no window: %s", why);
	CHECK(ce_opening(&d, 6.1f, 10, 0, false, 1.2f, CL_SILL, CL_PANE, &why) < 0, "two windows in one place");
	CHECK(ce_opening(&d, 11, 13.9f, 1, true, 1.2f, CL_SILL, CL_PANE, &why) >= 0, "no balcony door: %s", why);
	CHECK(ce_balcony(&d, 9.5f, 14, 12.5f, 16, 1, &why), "no balcony: %s", why);
	d.items = 1;
	d.item[0] = (struct cl_item){ .x = 11, .y = 15, .z = 3, .kind = CL_IT_KEY, .key = CL_KEY_BRASS };
	CHECK(ce_check(&d, &room), "no way out and no complaint");
	d.room[d.rooms] = (struct cl_room){ .height = CL_SKY_H, .light = 1, .style = CL_ST_PATH, .kind = CL_EXIT };
	ce_rect(&d.room[d.rooms++], 24, 10, 26, 12);
	CHECK(!ce_check(&d, &room), "the house level: %s (room %d)", ce_check(&d, &room), room);
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	CHECK(e.rooms == d.rooms && e.item[0].z == 3.0f, "it came back changed");
	cl_map_design(&w, &e, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	static const float way[][2] = { { 11, 15.5f }, { 11, 12 }, { 7.5f, 7 }, { 13, 7 }, { 11, 11 }, { 11, 15 } };
	for (int i = 0; i < 6; i++) {
		CHECK(walk_use(&w, &p, way[i][0], way[i][1], 8), "stuck on the way to %.1f %.1f: at %.2f %.2f %.2f", way[i][0], way[i][1], p.x, p.y, p.z);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(p.z > 2.9f && p.keys & 1u << CL_KEY_BRASS, "the balcony was not reached: z %.2f", p.z);
}

/* windows of any size: put in, changed, slid along the wall, through the file and into the map */
static void check_windows(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	static char text[1 << 16];
	char err[160];
	const char *why = "";
	ce_meadow(&d);
	CHECK(ce_house(&d, 110, 110, 120, 120, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	int i = ce_opening(&d, 110.1f, 115, 1, false, 2.4f, 0.9f, 1.0f, &why);
	CHECK(i >= 0 && d.room[i].kind == CL_WINDOW, "no window: %s", why);
	float wide, sill, high;
	ce_window_size(&d.room[i], &wide, &sill, &high);
	CHECK(fabsf(wide - 2.4f) < 0.01f && fabsf(sill - 0.9f) < 0.01f && fabsf(high - 1.0f) < 0.01f, "measures %.2f %.2f %.2f", wide, sill, high);
	CHECK(ce_window_set(&d, i, NAN, NAN, 3.0f, 0.0f, 9.0f, &why), "not changed: %s", why);
	ce_window_size(&d.room[i], &wide, &sill, &high);
	CHECK(fabsf(wide - 3.0f) < 0.01f && sill < 0.01f && fabsf(high - CE_WIN_TOP) < 0.01f, "measures %.2f %.2f %.2f", wide, sill, high);
	CHECK(ce_window_set(&d, i, 110.1f, 200.0f, 1.0f, 0.5f, 0.6f, &why), "not slid: %s", why);
	float x0, y0, x1, y1;
	ce_bounds(&d.room[i], &x0, &y0, &x1, &y1);
	CHECK(y1 <= 119.71f && y1 > 119.0f, "it left its wall: %.2f", y1);
	int k = ce_opening(&d, 110.1f, 112, 1, false, 1.2f, CL_SILL, CL_PANE, &why);
	CHECK(k >= 0 && !ce_window_set(&d, k, 110.1f, 119, 1.2f, CL_SILL, CL_PANE, &why),
	      "two windows in one place");
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	CHECK(e.room[i].kind == CL_WINDOW && e.room[i].height == d.room[i].height, "it came back changed");
	cl_map_design(&w, &e, CL_CAT);
	CHECK(w.s[i].floor_tex == CL_TEX_SILL && w.s[i].kind == CL_PLAIN, "not a window in the map");
	e.room[i].kind = CL_PLAIN;              /* (as files from before have it) */
	e.room[i].height = CL_PANE;
	CHECK(ce_print(&e, text, sizeof text) > 0 && ce_parse(&d, text, err, sizeof err) && d.room[i].kind == CL_WINDOW, "an old window: %s", err);
}

/* a cellar with one drag, and a whole house taken away again */
static void check_cellar_tool(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	const char *why = "";
	int room;
	ce_meadow(&d);
	int rooms = d.rooms;
	CHECK(ce_house(&d, 110, 110, 120, 120, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	ce_roof(&d, 110, 110, 120, 120, 2);
	CHECK(ce_balcony(&d, 112, 120, 116, 122, 1, &why), "no balcony: %s", why);
	CHECK(ce_cellar(&d, 112, 112, 114, 114, 0, &why) < 0, "a cellar too small for stairs");
	int top = ce_cellar(&d, 110.5f, 111, 119.5f, 116, 0, &why);
	CHECK(top >= 0, "no cellar: %s", why);
	CHECK(!ce_check(&d, &room), "the cellar level: %s", ce_check(&d, &room));
	cl_map_design(&w, &d, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 111.0f;                           /* at the foot of the flight */
	p.y = 111.5f;
	p.z = -3;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(walk(&w, &p, 116.2f, 111.5f, 8) && p.z > -0.1f, "not up out of the cellar: %.2f %.2f %.2f", p.x, p.y, p.z);
	float x0, y0, x1, y1;
	CHECK(ce_house_at(&d, 115, 115, &x0, &y0, &x1, &y1) && x0 == 110 && y0 == 110 && x1 == 120 && y1 == 120, "no house found");
	CHECK(!ce_house_at(&d, 130, 130, &x0, &y0, &x1, &y1), "a house on the meadow");
	e = d;
	CHECK(ce_house_delete(&e, 110.1f, 115), "not deleted");
	CHECK(!ce_house_at(&e, 115, 115, &x0, &y0, &x1, &y1) && !e.roofs, "something of the house is left");
	for (int i = 0; i < e.rooms; i++) {
		ce_bounds(&e.room[i], &x0, &y0, &x1, &y1);
		bool there = x0 < 120 && x1 > 110 && y0 < 122 && y1 > 110;
		CHECK(!there || e.room[i].floor < -0.5f || e.room[i].style == CL_ST_LAND, "left over: room %d style %d floor %.2f", i, e.room[i].style, e.room[i].floor);
	}
	CHECK(ce_room_on(&e, 112, 120.9f, 0) >= 0 && e.room[ce_room_on(&e, 112, 120.9f, 0)].style == CL_ST_LAND, "no land where the balcony was");
	CHECK(ce_room_on(&e, 115, 115, -1) >= 0, "the cellar went with it");
	/* out on the meadow: through a hatch */
	ce_meadow(&d);
	CHECK(d.rooms == rooms && ce_cellar(&d, 100, 100, 106, 103, 0, &why) >= 0, "no cellar under the meadow: %s", why);
	CHECK(ce_cellar(&d, 100, 100, 106, 103, 0, &why) < 0, "two cellars in one place");
	CHECK(ce_cellar(&d, 100, 100, 106, 103, -2, &why) >= 0, "no deeper cellar: %s", why);
}

/* a house of 25 floors: a window on each, the lift to the top, and the skies of older files */
static void check_tall(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	static char text[1 << 18];
	char err[160];
	const char *why = "";
	int room;
	ce_meadow(&d);
	CHECK(ce_house(&d, 110, 110, 120, 120, CE_HOUSE, CL_ST_HOUSE, &why), "no house: %s", why);
	ce_roof(&d, 110, 110, 120, 120, CE_HOUSE);
	for (int k = 0; k < CE_HOUSE; k++)
		CHECK(ce_opening(&d, 110.1f, 115, k, false, 1.2f, CL_SILL, CL_PANE, &why) >= 0, "no window on floor %d: %s", k + 1, why);
	int lift = ce_inside(&d, 116, 111, 118, 113, 0, CL_LIFT, &why);
	CHECK(lift >= 0 && fabsf(d.room[lift].top - 72.0f) < 0.01f, "no lift to the top: %s", why);
	CHECK(!ce_check(&d, &room), "the tall level: %s", ce_check(&d, &room));
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	cl_map_design(&w, &e, CL_CAT);
	/* from the yard, west of the house: all the windows are behind the one edge of the wall */
	int most = 0;
	for (int i = 0; i < w.n; i++)
		for (int k = 0; k < w.s[i].n; k++) {
			int n = 0;
			while (n < CL_OVER && w.s[i].next[k][n] >= 0)
				n++;
			most = n > most ? n : most;
		}
	CHECK(most > CE_HOUSE && most < CL_OVER, "%d over one another", most);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 117;
	p.y = 112;
	p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(cl_lift_to(&w, &p, 2) && cl_lift_to(&w, &p, 25), "no floor 25 while the doors shut");
	for (int i = 0; i < 3000; i++) {
		cl_world_step(&w, &p, 0.02f);
		struct cl_input in = { 0 };
		cl_player_step(&w, &p, &in, 0.02f);
	}
	CHECK(fabsf(p.z - 72.0f) < 0.1f, "not at the top: %.2f", p.z);
	/* a yard of an older file, 24 m high */
	ce_new(&d);
	d.room[d.rooms] = (struct cl_room){ .height = 24, .light = 1, .style = CL_ST_GARDEN };
	ce_rect(&d.room[d.rooms++], 60, 60, 70, 70);
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err) && e.room[e.rooms - 1].height == CL_SKY_H, "an old sky stayed low: %s", err);
}

/* a path drawn as a rectangle is a bridge over a river drawn by hand */
static void check_bridge(void)
{
	static struct cl_design d, b;
	static struct cl_map w;
	static struct cl_stroke s;
	const char *why = "";
	ce_meadow(&d);
	CHECK(ce_ground(&d, 108.5f, 98, 111, 112, CL_ST_ROAD, &why), "no path: %s", why);
	s = (struct cl_stroke){ .style = CL_ST_WATER, .width = 4 };
	ce_stroke_point(&s, 100, 105);
	ce_stroke_point(&s, 120, 105);
	CHECK(ce_stroke_add(&d, &s, &why), "no river: %s", why);
	b = d;
	CHECK(ce_stroke_apply(&b), "not applied");
	for (float x = 108.7f; x < 111; x += 1.0f) {
		int at = ce_room_on(&b, x, 105.2f, 0);
		CHECK(at >= 0 && b.room[at].style == CL_ST_ROAD, "no bridge at %.1f", x);
	}
	int l = ce_room_on(&b, 108.2f, 105.2f, 0), r = ce_room_on(&b, 111.4f, 105.2f, 0);
	CHECK(l >= 0 && r >= 0 && b.room[l].style == CL_ST_WATER && b.room[r].style == CL_ST_WATER, "no water beside the bridge");
	cl_map_design(&w, &d, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 109.7f, p.y = 100, p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	int deck = cl_sector_z(&w, 109.7f, 105.2f, 1.0f), under = cl_sector_z(&w, 109.7f, 105.2f, -0.2f);
	CHECK(deck >= 0 && under >= 0 && w.s[deck].floor > 0.7f && w.s[under].floor_tex == CL_TEX_WATER, "the path over the river is no raised bridge");
	CHECK(walk(&w, &p, 109.7f, 111.8f, 8) && p.z == 0.0f && p.health == 100, "not over the bridge: %.2f %.2f %.2f", p.x, p.y, p.z);
	/* a path drawn by hand over a river gets one too */
	ce_meadow(&d);
	d.foes = 0;
	s = (struct cl_stroke){ .style = CL_ST_WATER, .width = 4 };
	ce_stroke_point(&s, 100, 120);
	ce_stroke_point(&s, 150, 121);
	CHECK(ce_stroke_add(&d, &s, &why), "no river: %s", why);
	s = (struct cl_stroke){ .style = CL_ST_BRICK_ROAD, .width = 4.5f };
	ce_stroke_point(&s, 130, 108);
	ce_stroke_point(&s, 130, 134);
	CHECK(ce_stroke_add(&d, &s, &why), "no path: %s", why);
	CHECK(!ce_check(&d, NULL), "cannot be played: %s", ce_check(&d, NULL));
	cl_map_design(&w, &d, CL_CAT);
	deck = cl_sector_z(&w, 130, 120.5f, 1.0f), under = cl_sector_z(&w, 130, 120.5f, -0.2f);
	CHECK(deck >= 0 && under >= 0 && w.s[deck].floor > 0.7f && w.s[under].floor_tex == CL_TEX_WATER && !d.bridges, "no bridge on the drawn path");
}

/* a house's rounded corner: all floors follow the arc, outside it is land; no door, window or pitched roof in it */
static void check_round_house(void)
{
	static struct cl_design d, b;
	static struct cl_map w;
	const char *why = "";
	int room;
	float x, y;
	ce_meadow(&d);
	CHECK(ce_house(&d, 100, 100, 110, 108, 3, CL_ST_HOUSE, &why), "no house: %s", why);
	CHECK(ce_round_find(&d, 100.2f, 100.1f, 0, 1.0f, &x, &y) && x == 100 && y == 100, "no house corner: %.2f %.2f", x, y);
	CHECK(ce_round_set(&d, 100, 100, 2, 3.0f) == 3.0f && d.round[0].storey == 0 && ce_round_radius(&d, 100, 100, 0) == 3.0f, "not rounded for all floors");
	CHECK(ce_opening(&d, 101, 100.1f, 0, false, 1.0f, 0.9f, 1.0f, &why) < 0, "a window in the round corner");
	CHECK(ce_opening(&d, 105, 100.1f, 0, false, 1.0f, 0.9f, 1.0f, &why) >= 0, "no window past it: %s", why);
	CHECK(ce_round_set(&d, 110, 108, 0, 2.0f) == 2.0f && ce_round_set(&d, 100, 108, 0, 8.0f) == 4.0f, "the other corners");
	b = d;
	ce_round_apply(&b);
	for (int s = 0; s < 3; s++) {
		int at = ce_room_on(&b, 102.0f, 102.0f, s);
		CHECK(at >= 0 && b.room[at].floor == 3.0f * (float)s, "floor %d lost", s);
	}
	int at = ce_room_on(&b, 100.3f, 100.3f, 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_LAND, "outside the arc is not land");
	CHECK(ce_room_on(&b, 100.95f, 100.95f, 0) < 0, "no wall on the arc");
	for (int s = 0; s < 3; s++) {   /* every corner that was rounded, not the first alone */
		int ne = ce_room_on(&b, 109.7f, 107.7f, s), sw = ce_room_on(&b, 100.3f, 107.7f, s);
		CHECK((ne < 0 || b.room[ne].style == CL_ST_LAND) && (sw < 0 || b.room[sw].style == CL_ST_LAND), "a corner stayed sharp on floor %d", s);
	}
	CHECK(!ce_check(&d, &room), "the house level: %s", ce_check(&d, &room));
	cl_map_design(&w, &d, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 98, p.y = 98, p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	walk(&w, &p, 103, 103, 4);
	CHECK(p.x < 101 && p.y < 101 && p.x > 100, "through the round wall or short of it: %.2f %.2f", p.x, p.y);
	ce_meadow(&d);
	CHECK(ce_house(&d, 100, 100, 110, 108, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	ce_roof(&d, 100, 100, 110, 108, 2);
	CHECK(ce_round_set(&d, 100, 100, 0, 2.0f) == 2.0f, "a pitched roof's corner stays sharp");
	b = d;
	ce_round_apply(&b);
	cl_map_design(&w, &d, CL_CAT);
	float eave = b.roof[0].eave;
	int wall = cl_sector_z(&w, 100.7f, 100.7f, eave + 4.0f), in = cl_sector_z(&w, 103.0f, 102.0f, eave + 4.0f);
	CHECK(wall >= 0 && in >= 0 && w.s[wall].floor_tex == CL_TEX_ROOF && w.s[in].floor_tex == CL_TEX_ROOF, "no roof at the round corner");
	CHECK(cl_sector_z(&w, 100.2f, 100.2f, 1.0f) >= 0 && w.s[cl_sector_z(&w, 100.2f, 100.2f, 1.0f)].floor < 0.1f, "outside the arc is not open");
}

/* a bridge over a drawn river: a deck over the water that runs on, walked across dry; kept in the file */
static void check_turned_house(void)
{
	static struct cl_design d, back;
	static struct cl_map w;
	static char text[65536];
	char err[160];
	const char *why = "";
	ce_meadow(&d);
	d.foes = 0;
	CHECK(ce_house(&d, 110, 110, 118, 116, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	ce_roof(&d, 110, 110, 118, 116, 2);
	for (int turns = 0; turns <= 3; turns++) {
		float a = (float)turns * 0.6f;           /* (straight, then 34, 69 and 103 degrees) */
		CHECK(ce_house_turn(&d, 114, 113, a, &why) && d.turns == (turns > 0), "not turned: %s", why);
		CHECK(!ce_check(&d, NULL), "cannot be played: %s", ce_check(&d, NULL));
		cl_map_design(&w, &d, CL_CAT);
		int open = 0, roofs = 0;
		for (int i = 0; i < w.n; i++) {
			roofs += w.s[i].floor_tex == CL_TEX_ROOF;
			for (int k = 0; w.s[i].ceil >= 80 && k < w.s[i].n; k++) {
				int l = (k + 1) % w.s[i].n;
				float mx = 0.5f * (w.s[i].x[k] + w.s[i].x[l]), my = 0.5f * (w.s[i].y[k] + w.s[i].y[l]);
				open += w.s[i].next[k][0] < 0 && hypotf(mx - 114, my - 113) < 8;
			}
		}
		CHECK(!open && roofs >= 2, "turned by %.1f: %d open edges, %d roofs", a, open, roofs);
		/* in through its door, which was in the middle of the south side */
		float x = 114, y = 117.5f, inx = 114, iny = 114;
		const struct cl_turn_at t = { 114, 113, a };
		ce_turn_point(&t, false, &x, &y);
		ce_turn_point(&t, false, &inx, &iny);
		struct cl_player p;
		cl_player_start(&w, &p);
		p.x = x, p.y = y, p.z = 0;
		p.sector = cl_sector_z(&w, x, y, 0);
		p.yaw = atan2f(iny - y, inx - x);
		float kx = 114, ky = 116.7f;
		const struct cl_turn_at at_door = { 114, 113, a };
		ce_turn_point(&at_door, false, &kx, &ky);
		p.x = kx, p.y = ky, p.sector = cl_sector_z(&w, kx, ky, 0);
		CHECK(cl_use(&w, &p) == CL_USE_DOOR, "turned by %.1f: the door does not open", a);
		wait_s(&w, &p, 2.5f);
		p.x = x, p.y = y, p.z = 0, p.vz = 0;    /* (the leaf may have pushed him aside) */
		p.sector = cl_sector_z(&w, x, y, 0);
		for (int i = 0; i < 300 && hypotf(p.x - inx, p.y - iny) > 0.3f; i++) {
			struct cl_input in = { .fwd = 1 };
			cl_player_step(&w, &p, &in, 1.0f / 60);
		}
		CHECK(hypotf(p.x - inx, p.y - iny) <= 0.3f, "turned by %.1f: not in at the door: %.2f %.2f, wanted %.2f %.2f", a, p.x, p.y, inx, iny);
	}
	size_t n = ce_print(&d, text, sizeof text);
	CHECK(n > 0 && ce_parse(&back, text, err, sizeof err) && back.turns == 1 && fabsf(back.turn[0].angle - d.turn[0].angle) < 1e-5f, "the file: %s", err);
	int rooms = d.rooms;
	CHECK(ce_house_move(&d, 114, 113, 6, -6, &why), "not carried: %s", why);
	float x0, y0, x1, y1;
	CHECK(ce_house_at(&d, 120, 107, &x0, &y0, &x1, &y1) && x0 == 116 && y0 == 104 && d.turns == 1 && d.turn[0].x == 120 && d.roofs == 1 &&
	      d.roof[0].x0 == 116, "not where it was carried to");
	CHECK(d.rooms <= rooms + 8 && !ce_check(&d, NULL), "after carrying: %d rooms, %s", d.rooms, ce_check(&d, NULL));
	CHECK(ce_house(&d, 130, 106, 136, 112, 1, CL_ST_HOUSE, &why), "no second house: %s", why);
	CHECK(!ce_house_move(&d, 120, 107, 9, 0, &why), "carried onto another house");
	CHECK(!ce_house_turn(&d, 133, 109, 0.8f, &why) || d.turns == 2, "turned into its neighbour");
	CHECK(ce_house_turn(&d, 120, 107, 0, &why) && d.turns <= 1, "not straight again: %s", why);
	CHECK(ce_house_delete(&d, 120, 107), "not deleted");
}

static void check_high_bridge(void)
{
	static struct cl_design d, back;
	static struct cl_map w;
	static struct cl_stroke s;
	static char text[65536];
	char err[160];
	const char *why = "";
	ce_meadow(&d);
	d.foes = 0;                     /* (the meadow's mouse would stand in the river) */
	s = (struct cl_stroke){ .style = CL_ST_WATER, .width = 5 };
	ce_stroke_point(&s, 100, 120);
	ce_stroke_point(&s, 140, 121);
	CHECK(ce_stroke_add(&d, &s, &why), "no river: %s", why);
	struct cl_bridge_at g = { 116, 113, 118, 129, 3.0f, CL_ST_PLANK_ROAD };
	CHECK(ce_bridge_add(&d, &g, &why), "no bridge: %s", why);
	CHECK(!ce_bridge_add(&d, &g, &why), "a bridge in a bridge");
	CHECK(ce_bridge_at(&d, 117, 121) == 0 && ce_bridge_at(&d, 125, 121) < 0, "the bridge is not found");
	CHECK(!ce_check(&d, NULL), "cannot be played: %s", ce_check(&d, NULL));
	cl_map_design(&w, &d, CL_CAT);
	float x = 117.0f, y = 120.5f;
	int under = cl_sector_z(&w, x, y, -0.2f), deck = cl_sector_z(&w, x, y, 1.0f);
	CHECK(under >= 0 && deck >= 0 && under != deck && w.s[under].floor_tex == CL_TEX_WATER && w.s[deck].floor > 0.7f, "no water under the deck");
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 115.8f, p.y = 111.5f, p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	p.yaw = atan2f(16, 2);
	float high = 0;
	for (int i = 0; i < 600 && p.y < 130.0f; i++) {
		struct cl_input in = { .fwd = 1 };
		cl_player_step(&w, &p, &in, 1.0f / 60);
		high = fmaxf(high, p.z);
	}
	CHECK(p.y >= 130.0f && high > 0.75f && p.z < 0.05f && p.health == 100, "not over the bridge: %.2f %.2f z %.2f high %.2f", p.x, p.y, p.z, high);
	size_t n = ce_print(&d, text, sizeof text);
	CHECK(n > 0 && ce_parse(&back, text, err, sizeof err) && back.bridges == 1 && back.bridge[0].style == CL_ST_PLANK_ROAD, "the file: %s", err);
	ce_bridge_delete(&d, 0);
	CHECK(!d.bridges, "the bridge stays");
}

/* rounded corners: a lake's (cut off to land, filled in to water) and a cellar room's, kept in the file, built into the map */
static void check_round(void)
{
	static struct cl_design d, e, b;
	static struct cl_map w;
	static char text[1 << 16];
	char err[160];
	const char *why = "";
	int room;
	ce_meadow(&d);
	CHECK(ce_ground(&d, 100, 100, 110, 108, CL_ST_WATER, &why) && ce_ground(&d, 110, 100, 114, 104, CL_ST_WATER, &why), "no lake: %s", why);
	float x, y;
	CHECK(ce_round_find(&d, 100.2f, 100.1f, 0, 1.0f, &x, &y) && x == 100 && y == 100, "no corner found");
	CHECK(!ce_round_find(&d, 105, 100, 0, 0.4f, &x, &y), "a corner in the middle of a shore");
	CHECK(ce_round_set(&d, 100, 100, 0, 3.0f) == 3.0f, "not rounded");
	CHECK(ce_round_set(&d, 110, 104, 0, 2.0f) == 2.0f, "the inner corner not rounded");
	CHECK(ce_round_set(&d, 105, 104, 0, 1.0f) < 0, "open water rounded");
	CHECK(ce_round_set(&d, 100, 108, 0, 8.0f) == 8.0f, "a wide one");
	b = d;
	ce_round_apply(&b);
	int at = ce_room_on(&b, 100.3f, 100.3f, 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_LAND, "the cut corner is not land");
	at = ce_room_on(&b, 102.0f, 102.0f, 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_WATER, "the lake lost its water");
	at = ce_room_on(&b, 110.3f, 104.3f, 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_WATER, "the inner corner was not filled");
	for (int i = 0; i < b.rooms; i++)
		CHECK(b.room[i].n == 3 || !ce_overlaps(&b, &b.room[i], i), "room %d of the rounded plan", i);
	CHECK(!ce_check(&d, &room), "the lake level: %s", ce_check(&d, &room));
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err) && e.rounds == 3 && e.round[0].radius == 3.0f, "there and back: %s", err);
	cl_map_design(&w, &e, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 99;
	p.y = 99;
	p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	walk(&w, &p, 100.6f, 100.6f, 3);
	CHECK(w.s[p.sector].floor_tex != CL_TEX_WATER && p.x > 100.2f, "not onto the cut corner: %.2f %.2f", p.x, p.y);
	CHECK(walk(&w, &p, 104, 104, 4) && w.s[p.sector].floor_tex == CL_TEX_WATER, "not into the lake: %.2f %.2f", p.x, p.y);
	CHECK(ce_round_set(&d, 100, 100, 0, 0) == 0 && d.rounds == 2, "not sharp again");
	/* a room under the ground: what is cut off is rock */
	ce_meadow(&d);
	d.room[d.rooms] = (struct cl_room){ .floor = -3, .height = 2.5f, .light = 0.7f, .style = CL_ST_BRICK };
	ce_rect(&d.room[d.rooms++], 100, 100, 108, 106);
	CHECK(ce_round_set(&d, 100, 100, -1, 2.0f) == 2.0f, "a cellar corner");
	ce_round_apply(&d);
	CHECK(ce_room_on(&d, 100.2f, 100.2f, -1) < 0 && ce_room_on(&d, 102, 102, -1) >= 0, "the cellar's corner");
}

/* a river, a path over it and a lake drawn by hand: in the file, on the map, a bridge to walk */
static void check_strokes(void)
{
	static struct cl_design d, e, b;
	static struct cl_map w;
	static char text[1 << 17];
	char err[160];
	const char *why = "";
	int room;
	ce_meadow(&d);
	struct cl_stroke river = { .style = CL_ST_WATER, .width = 3 }, path = { .style = CL_ST_ROAD, .width = 2 }, lake = { .style = CL_ST_WATER, .lake = 1 };
	for (int i = 0; i <= 60; i++)                  /* a winding river right across */
		ce_stroke_point(&river, 96 + (float)i, 115 + 4.0f * sinf((float)i * 0.15f));
	CHECK(river.n > 20 && river.n <= CE_POINTS, "%d points", river.n);
	ce_stroke_point(&path, 125.3f, 131);
	ce_stroke_point(&path, 127, 115);
	ce_stroke_point(&path, 124.6f, 100);
	for (int i = 0; i < 16; i++)
		ce_stroke_point(&lake, 142 + 8.0f * cosf((float)i * 0.3927f), 138 + 6.0f * sinf((float)i * 0.3927f));
	CHECK(ce_stroke_add(&d, &river, &why) && ce_stroke_add(&d, &path, &why) && ce_stroke_add(&d, &lake, &why), "not drawn: %s", why);
	CHECK(ce_stroke_at(&d, 142, 138) == 2 && ce_stroke_at(&d, 100, 150) < 0, "which line");
	b = d;
	CHECK(ce_stroke_apply(&b), "no room for them");
	int at = ce_room_on(&b, 142.3f, 138.2f, 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_WATER, "no lake");
	at = ce_room_on(&b, 110.2f, 115 + 4.0f * sinf(14.0f * 0.15f), 0);
	CHECK(at >= 0 && b.room[at].style == CL_ST_WATER, "no river");
	for (float y = 130; y > 101; y -= 0.37f) {
		at = ce_room_on(&b, 125.4f, y, 0);
		CHECK(at >= 0 && b.room[at].style != CL_ST_WATER, "water across the path at %.1f", y);
	}
	CHECK(!ce_check(&d, &room), "the drawn level: %s (room %d)", ce_check(&d, &room), room);
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err) && e.strokes == 3 && e.stroke[0].n == river.n, "there and back: %s", err);
	cl_map_design(&w, &e, CL_CAT);
	for (int i = 0; i < w.n; i++)
		CHECK(w.s[i].n < CL_EDGES, "sector %d is full of corners", i);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 125.3f;
	p.y = 130;
	p.z = 0;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(walk(&w, &p, 127, 115, 10) && walk(&w, &p, 124.8f, 101, 10), "not over the bridge: %.2f %.2f", p.x, p.y);
	p.x = 110;
	p.y = 130;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(walk(&w, &p, 110, 100, 12) && p.health == CL_HEALTH, "not waded through the river: %.2f %.2f", p.x, p.y);
	ce_stroke_delete(&e, 0);
	CHECK(e.strokes == 2 && e.stroke[1].lake, "not erased");
}

/* a fight upstairs: a mouse comes up the stairs to the cat and bites; the popgun takes it there */
static void check_upstairs(void)
{
	static struct cl_map w;
	load(&w, 1, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 21;
	p.y = 8;
	p.z = 3;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	w.foes = 1;
	w.foe[0] = (struct cl_foe){ .x = 16, .y = 9, .type = CL_F_MOUSE, .hp = 3, .state = CL_M_CHASE };
	w.foe[0].sector = cl_sector_z(&w, 16, 9, 0);
	float top = 0;
	for (int i = 0; i < 1000 && p.health == CL_HEALTH; i++) {
		cl_world_step(&w, &p, 0.02f);
		top = fmaxf(top, w.foe[0].z);
	}
	CHECK(p.health < CL_HEALTH && top > 2.9f, "the mouse did not come up: at %.2f %.2f %.2f", w.foe[0].x, w.foe[0].y, w.foe[0].z);
	for (int i = 0; i < 300 && w.foe[0].state != CL_M_BROKEN; i++) {
		p.yaw = atan2f(w.foe[0].y - p.y, w.foe[0].x - p.x);
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(w.foe[0].state == CL_M_BROKEN, "not shot upstairs: hp %d", w.foe[0].hp);
}

/* a cellar three storeys down, a yard and a five floor house over it, stairs from the cellar up into the house */
static void check_deep(void)
{
	static struct cl_design d, e;
	static struct cl_map w;
	static char text[262144];
	char err[160];
	const char *why = "";
	int room = 0;
	memset(&d, 0, sizeof d);
	d.rooms = 2;
	d.room[0] = (struct cl_room){ .height = CL_SKY_H, .light = 1, .style = CL_ST_GARDEN };
	ce_rect(&d.room[0], 100, 100, 130, 130);
	d.room[1] = (struct cl_room){ .floor = -3, .height = 2.7f, .light = 0.6f, .style = CL_ST_BRICK };
	ce_rect(&d.room[1], 108, 108, 122, 122);
	d.start_x = 103;
	d.start_y = 103;
	CHECK(ce_house(&d, 110, 110, 120, 120, 5, CL_ST_HOUSE, &why), "no house over a cellar: %s", why);
	CHECK(ce_house_stairs(&d, 111, 111, 116, 112.5f, -1, &why) == 8, "no stairs out of the cellar: %s", why);
	CHECK(ce_opening(&d, 110.1f, 115, 4, false, 1.2f, CL_SILL, CL_PANE, &why) >= 0, "no window on the fifth floor: %s", why);
	CHECK(ce_opening(&d, 110.1f, 115, -1, false, 1.2f, CL_SILL, CL_PANE, &why) < 0, "a window under the ground");
	d.room[d.rooms] = (struct cl_room){ .height = CL_SKY_H, .light = 1, .style = CL_ST_PATH, .kind = CL_EXIT };
	ce_rect(&d.room[d.rooms++], 130, 110, 132, 112);
	CHECK(!ce_check(&d, &room), "the deep level: %s (room %d)", ce_check(&d, &room), room);
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&e, text, err, sizeof err), "there and back: %s", err);
	cl_map_design(&w, &e, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 117.5f;                           /* down in the cellar, at the top end of the flight's far side */
	p.y = 116;
	p.z = -3;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(walk(&w, &p, 110.7f, 116, 8) && walk(&w, &p, 110.7f, 111.7f, 8) && walk(&w, &p, 117.5f, 111.7f, 8) && p.z > -0.1f && p.z < 0.1f,
	      "not up from the cellar: %.2f %.2f %.2f", p.x, p.y, p.z);
	/* and a hatch: out of a cellar room straight into the yard */
	d.room[d.rooms] = (struct cl_room){ .floor = -3, .height = 2.7f, .light = 0.6f, .style = CL_ST_BRICK };
	ce_rect(&d.room[d.rooms++], 101, 112, 108, 120);
	CHECK(ce_house_stairs(&d, 102, 113, 107, 114.5f, -1, &why) == 8, "no stairs up into the yard: %s", why);
	cl_map_design(&w, &d, CL_CAT);
	cl_player_start(&w, &p);
	p.x = 101.5f;
	p.y = 119;
	p.z = -3;
	p.sector = cl_sector_z(&w, p.x, p.y, p.z);
	CHECK(walk(&w, &p, 101.5f, 113.7f, 8) && walk(&w, &p, 108.5f, 113.7f, 10) && p.z > -0.1f, "not out into the yard: %.2f %.2f %.2f", p.x, p.y, p.z);
}

/* the tall house: down the four flights from the fifth floor, through every floor's door, and out by the gate with the key from the third */
static void check_tower(void)
{
	static struct cl_map w;
	load(&w, 2, CL_CAT);
	w.foes = 0;
	struct cl_player p;
	cl_player_start(&w, &p);
	int furniture = 0;
	for (int i = 0; i < w.n; i++)
		furniture += w.s[i].skin != 0;
	CHECK(w.n < CL_SECTORS - 16 && furniture > 60, "%d sectors, %d of furniture", w.n, furniture);
	static struct cl_map all;
	load(&all, 2, CL_TIGER);
	for (int i = 0; i < all.items; i++)
		CHECK(!all.s[cl_sector_z(&all, all.item[i].x, all.item[i].y, all.item[i].z)].skin, "item %d is on the furniture", i);
	for (int i = 0; i < all.foes; i++)
		CHECK(!all.s[all.foe[i].sector].skin, "enemy %d is on the furniture", i);
	CHECK(p.z == 12.0f, "not on the fifth floor: %.2f", p.z);
#define TO(tx, ty, what) CHECK(walk_use(&w, &p, tx, ty, 10), what ": at %.2f %.2f %.2f", p.x, p.y, p.z)
	TO(17.0f, 13.75f, "floor 5");
	TO(19.0f, 13.75f, "floor 5");
	TO(23.6f, 13.75f, "floor 5");
	TO(23.6f, 17.0f, "floor 5");
	TO(24.7f, 17.0f, "floor 5");
	TO(24.7f, 18.95f, "floor 5");
	TO(19.3f, 18.95f, "floor 5");
	CHECK(fabsf(p.z - 9) < 0.05f, "floor 4: %.2f", p.z);
	TO(19.3f, 17.0f, "floor 4");
	TO(23.6f, 17.0f, "floor 4");
	TO(23.6f, 13.75f, "floor 4");
	TO(19.0f, 13.75f, "floor 4");
	TO(17.0f, 13.75f, "floor 4");
	TO(14.0f, 13.75f, "floor 4");
	TO(14.0f, 11.0f, "floor 4");
	TO(16.8f, 10.5f, "floor 4");
	TO(16.8f, 8.95f, "floor 4");
	TO(11.2f, 8.95f, "floor 4");
	CHECK(fabsf(p.z - 6) < 0.05f, "floor 3: %.2f", p.z);
	TO(11.2f, 10.5f, "floor 3");
	TO(14.0f, 10.5f, "floor 3");
	TO(14.0f, 13.75f, "floor 3");
	TO(17.0f, 13.75f, "floor 3");
	TO(19.0f, 13.75f, "floor 3");
	TO(22.0f, 13.75f, "floor 3");
	TO(22.0f, 11.0f, "floor 3");
	TO(24.5f, 9.2f, "floor 3");
	CHECK(p.keys & 1u << CL_KEY_BRASS, "no key");
	TO(22.0f, 11.0f, "floor 3 to the ground");
	TO(22.0f, 13.75f, "floor 3 to the ground");
	TO(23.6f, 13.75f, "floor 3 to the ground");
	TO(23.6f, 17.0f, "floor 3 to the ground");
	TO(24.7f, 17.0f, "floor 3 to the ground");
	TO(24.7f, 18.95f, "floor 3 to the ground");
	TO(19.3f, 18.95f, "floor 3 to the ground");
	TO(19.3f, 17.0f, "floor 3 to the ground");
	TO(23.6f, 17.0f, "floor 3 to the ground");
	TO(23.6f, 13.75f, "floor 3 to the ground");
	TO(19.0f, 13.75f, "floor 3 to the ground");
	TO(17.0f, 13.75f, "floor 3 to the ground");
	TO(14.0f, 13.75f, "floor 3 to the ground");
	TO(14.0f, 11.0f, "floor 3 to the ground");
	TO(16.8f, 10.5f, "floor 3 to the ground");
	TO(16.8f, 8.95f, "floor 3 to the ground");
	TO(11.2f, 8.95f, "floor 3 to the ground");
	CHECK(fabsf(p.z) < 0.05f, "ground: %.2f", p.z);
	TO(11.2f, 10.5f, "the ground floor");
	TO(14.0f, 10.5f, "the ground floor");
	TO(14.0f, 13.75f, "the ground floor");
	TO(17.0f, 13.75f, "the ground floor");
	TO(19.0f, 13.75f, "the ground floor");
	TO(25.0f, 13.75f, "the ground floor");
	TO(27.0f, 13.75f, "the ground floor");
	TO(39.0f, 13.75f, "the ground floor");
	walk_use(&w, &p, 41.5f, 13.75f, 10);
	cl_world_step(&w, &p, 0.02f);
	CHECK(p.won, "not out: %.2f %.2f", p.x, p.y);
#undef TO
}

/* the village: the barn, the house and the mill in turn, over the bridge and away; the water and a locked door keep the cat out */
static void check_village(void)
{
	static struct cl_map w;
	load(&w, 3, CL_CAT);
	int in[4] = { 0 };
	for (int i = 0; i < w.foes; i++) {
		in[w.foe[i].group]++;
		CHECK(w.s[w.foe[i].sector].ceil_tex == CL_TEX_SKY || !w.s[w.foe[i].sector].skin, "enemy %d is on the furniture", i);
	}
	CHECK(!in[0] && in[1] >= 3 && in[2] >= 4 && in[3] >= 4, "in the buildings: %d %d %d, %d outside", in[1], in[2], in[3], in[0]);
	for (int i = 0; i < w.items; i++)
	{
		const struct cl_sector *s = &w.s[cl_sector_z(&w, w.item[i].x, w.item[i].y, w.item[i].z)];
		CHECK(s->ceil_tex == CL_TEX_SKY || !s->skin, "item %d is on the furniture", i);
	}
	struct cl_player p;
	cl_player_start(&w, &p);
	struct cl_foe keep[CL_FOES];
	int foes = w.foes;
	memcpy(keep, w.foe, sizeof keep);
#define TO(tx, ty) CHECK(walk_use(&w, &p, tx, ty, 20), "village, to %.1f %.1f: at %.2f %.2f %.2f", (double)(tx), (double)(ty), p.x, p.y, p.z)
	/* (nothing bites while the cat walks: the enemies are counted, not met) */
	for (int i = 0; i < foes; i++) {
		w.foe[i].x = -1000;
		w.foe[i].sector = 0;
	}
	CHECK(cl_left(&w, 1) == in[1], "the barn's rats");
	TO(10.8f, 33);
	TO(24, 33);
	TO(24, 21);
	p.yaw = -(float)M_PI / 2;
	CHECK(cl_use(&w, &p) == CL_USE_NEEDS_CLEAR, "the house is open too soon");
	TO(29, 23);
	TO(42, 23);
	TO(34.5f, 23);
	CHECK(p.z > 0.6f, "the path does not go over the river on a bridge: z %.2f", p.z);
	TO(27, 23);                             /* (off the bridge: its rails begin at 29) */
	TO(27, 26);
	CHECK(walk(&w, &p, 34.5f, 26, 5), "not into the river: %.2f %.2f", p.x, p.y);
	int health = p.health;
	for (int i = 0; i < 125; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(p.health == health - 2 * CL_WATER_HARM, "two seconds and a half in the water took %d", health - p.health);
	CHECK(walk(&w, &p, 27, 26, 5), "not out of the river again: %.2f %.2f %.2f", p.x, p.y, p.z);
	TO(27, 23);
	TO(56, 23);
	walk(&w, &p, 59, 23, 5);
	cl_world_step(&w, &p, 0.02f);
	CHECK(!p.won, "away with the rats still there");
	for (int i = 0; i < foes; i++)
		w.foe[i].state = CL_M_BROKEN;
	TO(42, 23);
	TO(24, 23);
	TO(24, 16);                             /* into the house */
	TO(22.5f, 14.2f);
	TO(21.5f, 13);
	TO(27, 13);                             /* up the stairs */
	CHECK(fabsf(p.z - 3) < 0.05f, "upstairs: %.2f", p.z);
	cl_player_start(&w, &p);
	TO(10.8f, 26);                          /* the barn's door */
	TO(14.5f, 24);                          /* down into its cellar and up again */
	TO(14.5f, 22);
	TO(7.5f, 22);
	CHECK(fabsf(p.z + 3) < 0.05f, "not down in the cellar: %.2f", p.z);
	TO(14.5f, 22);
	CHECK(fabsf(p.z) < 0.05f, "not up again: %.2f", p.z);
	TO(14.5f, 25);
	TO(10.8f, 26);
	TO(10.8f, 29);
	TO(10.8f, 33);
	TO(24, 33);
	TO(24, 23);
	TO(47.8f, 23);
	TO(47.8f, 17);                          /* the mill */
	TO(47.8f, 23);
	TO(56, 23);
	walk(&w, &p, 59, 23, 5);
	cl_world_step(&w, &p, 0.02f);
	CHECK(p.won, "not away: %.2f %.2f", p.x, p.y);
#undef TO
}

/* the automatic: found with its corks, chosen at once, many shots while the trigger is held */
static void check_auto(void)
{
	static struct cl_map w;
	load(&w, 1, CL_CAT);
	w.foes = 0;
	struct cl_player p;
	cl_player_start(&w, &p);
	p.x = 21;
	p.y = 3;
	p.sector = cl_sector_z(&w, p.x, p.y, 0);
	p.z = w.s[p.sector].floor;
	unsigned ev = cl_world_step(&w, &p, 0.02f);
	CHECK((ev & CL_EV_AUTO) && p.weapon == CL_W_AUTO && p.corks == CL_CORKS_START + 40, "found: ev %u weapon %d corks %d", ev, p.weapon, p.corks);
	int before = p.corks;
	for (int i = 0; i < 50; i++) {          /* a second */
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(before - p.corks >= 8 && before - p.corks <= 12, "%d corks in a second", before - p.corks);
	/* the minigun: far more of them */
	p.x = 27;
	p.y = 14;
	p.sector = cl_sector_z(&w, p.x, p.y, 0);
	p.z = w.s[p.sector].floor;
	ev = cl_world_step(&w, &p, 0.02f);
	CHECK((ev & CL_EV_MINI) && p.weapon == CL_W_MINI, "no minigun: ev %u weapon %d", ev, p.weapon);
	p.reload = 0;
	before = p.corks;
	for (int i = 0; i < 50; i++) {
		cl_fire(&w, &p);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(before - p.corks >= 20, "only %d corks in a second", before - p.corks);
}

/* the helpers: beside the cat, after an enemy that has seen him, not after one that sleeps, and back to his side when left far behind */
static void check_pals(void)
{
	static struct cl_map w;
	load(&w, 0, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	CHECK(w.pals == 0, "a level comes with %d helpers", w.pals);
	w.foes = 1;
	w.foe[0] = (struct cl_foe){ .x = p.x + 3.0f, .y = p.y, .z = p.z, .type = CL_F_MOUSE, .hp = 2 };
	w.foe[0].sector = cl_sector_z(&w, w.foe[0].x, w.foe[0].y, p.z);
	cl_pals(&w, &p, CL_PALS);
	for (int i = 0; i < 50; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(w.pals == CL_PALS && hypotf(w.pal[0].o.x - p.x, w.pal[0].o.y - p.y) < 2.5f, "not beside him");
	p.health = CL_HEALTH;
	w.foe[0].state = CL_M_CHASE;
	for (int i = 0; i < 500 && w.foe[0].state != CL_M_BROKEN; i++) {
		p.health = CL_HEALTH;
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(w.foe[0].state == CL_M_BROKEN, "the mouse lives: hp %d", w.foe[0].hp);
	w.pal[0].o.x += 30.0f;
	cl_world_step(&w, &p, 0.02f);
	CHECK(hypotf(w.pal[0].o.x - p.x, w.pal[0].o.y - p.y) < 2.0f, "not back at his side");
	/* a cork of his own into the grey one: it runs and is gone; the black one stays */
	w.foes = 0;
	cl_pals(&w, &p, CL_PALS);
	w.pal[0].o.x = p.x + cosf(p.yaw) * 1.5f;
	w.pal[0].o.y = p.y + sinf(p.yaw) * 1.5f;
	w.pal[0].o.sector = cl_sector_z(&w, w.pal[0].o.x, w.pal[0].o.y, p.z);
	w.pal[1].o.x = p.x - cosf(p.yaw) * 0.75f;
	w.pal[1].o.y = p.y - sinf(p.yaw) * 0.75f;
	w.pal[1].o.sector = cl_sector_z(&w, w.pal[1].o.x, w.pal[1].o.y, p.z);
	w.pal[0].clock = w.pal[1].clock = 0.0f;
	p.reload = 0.0f;
	p.pitch = -0.1f;
	CHECK(cl_fire(&w, &p), "no shot");
	unsigned ev = 0;
	bool shut = false, turned = false, trod = false;
	for (int i = 0; i < 700; i++) {
		ev |= cl_world_step(&w, &p, 0.02f);
		shut |= w.pal[1].blink;
		turned |= w.pal[1].head != 0;
		trod |= w.pal[1].step != 0;
	}
	CHECK(ev & CL_EV_PAL_0 && w.pal[0].gone, "the grey one is still here: %x", ev);
	CHECK(!(ev & CL_EV_PAL_1) && !w.pal[1].gone, "the black one ran too");
	CHECK(shut && turned && trod, "no life in it: blink %d head %d paws %d", shut, turned, trod);
}

/* the world: everything of it can be got to from where one starts, the buildings stay clean, and it is won by clearing them all */
static void check_world(void)
{
	static struct cl_map w;
	load(&w, T_WORLD, CL_TIGER);
	g_some_only = true;
	check_map(&w);
	g_some_only = false;
	for (int i = 0; i < w.n; i++)
		CHECK(w.s[i].n < CL_EDGES && w.s[i].kind != CL_EXIT, "world sector %d: %d corners, kind %d", i, w.s[i].n, w.s[i].kind);
	/* from room to room as on foot: a step up at most, any drop; doors and lifts as if open and there */
	static bool seen[CL_SECTORS];
	static int list[CL_SECTORS];
	int n = 1;
	memset(seen, 0, sizeof seen);
	list[0] = cl_sector_z(&w, w.start_x, w.start_y, w.start_z);
	seen[list[0]] = true;
	for (int i = 0; i < n; i++) {
		const struct cl_sector *s = &w.s[list[i]];
		float from = s->kind == CL_LIFT ? s->high : s->floor;
		for (int k = 0; k < s->n; k++)
			for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
				const struct cl_sector *o = &w.s[s->next[k][q]];
				float top = o->kind == CL_DOOR ? o->high : o->ceil;
				if (!seen[s->next[k][q]] && o->floor <= from + CL_STEP + 0.01f && top - fmaxf(o->floor, s->floor) > 0.5f) {
					seen[s->next[k][q]] = true;
					list[n++] = s->next[k][q];
				}
			}
	}
	for (int i = 0; i < w.foes; i++)
		CHECK(seen[w.foe[i].sector], "world enemy %d at %.1f %.1f %.1f cannot be got to", i, w.foe[i].x, w.foe[i].y, w.foe[i].z);
	for (int i = 0; i < w.items; i++) {
		int at = cl_sector_z(&w, w.item[i].x, w.item[i].y, w.item[i].z);
		CHECK(at >= 0 && seen[at], "world item %d at %.1f %.1f cannot be got to", i, w.item[i].x, w.item[i].y);
	}
	for (int i = 0; i < w.sites; i++)
		CHECK(cl_left(&w, i + 1) > 0, "%s is empty", cl_site_name(&w, i));
	int all = w.foes, first = cl_left(&w, 1);
	cl_clear_sites(&w, 1u);
	CHECK(w.foes == all - first && cl_sites_clean(&w) == 1u, "the first building is not clean: %d of %d", w.foes, all);
	struct cl_player p;
	cl_player_start(&w, &p);
	cl_world_step(&w, &p, 0.02f);
	CHECK(!p.won, "won too soon");
	/* the mill's floor upstairs is reached (the fish there) */
	bool up = false;
	for (int i = 0; i < w.n; i++)
		up |= seen[i] && fabsf(w.s[i].floor - 3.0f) < 0.01f && cl_sector_z(&w, 45.5f, 15.0f, 3.0f) == i;
	CHECK(up, "no way up in the mill");
	/* and with the doors locked: a key is had only once it has been walked to */
	unsigned have = 0;
	load(&w, T_WORLD, CL_TIGER);    /* (afresh: the first building was emptied above) */
	for (bool more = true; more;) {
		more = false;
		static bool got[CL_SECTORS];
		int c = 1;
		memset(got, 0, sizeof got);
		list[0] = cl_sector_z(&w, w.start_x, w.start_y, w.start_z);
		got[list[0]] = true;
		for (int i = 0; i < c; i++) {
			const struct cl_sector *s = &w.s[list[i]];
			float from = s->kind == CL_LIFT ? s->high : s->floor;
			for (int k = 0; k < s->n; k++)
				for (int q = 0; q < CL_OVER && s->next[k][q] >= 0; q++) {
					const struct cl_sector *o = &w.s[s->next[k][q]];
					float top = o->kind == CL_DOOR ? o->high : o->ceil;
					bool locked = o->kind == CL_DOOR && o->key != CL_KEY_NONE && o->key != CL_KEY_LIFT && !(have & 1u << o->key);
					if (!locked && !got[s->next[k][q]] && o->floor <= from + CL_STEP + 0.01f && top - fmaxf(o->floor, s->floor) > 0.5f) {
						got[s->next[k][q]] = true;
						list[c++] = s->next[k][q];
					}
				}
		}
		for (int i = 0; i < w.items; i++) {
			int at = cl_sector_z(&w, w.item[i].x, w.item[i].y, w.item[i].z);
			if (w.item[i].kind == CL_IT_KEY && at >= 0 && got[at] && !(have & 1u << w.item[i].key)) {
				have |= 1u << w.item[i].key;
				more = true;
			}
		}
		if (!more)
			for (int i = 0; i < w.foes; i++)
				CHECK(got[w.foe[i].sector], "with the locks: world enemy %d at %.1f %.1f %.1f cannot be got to (keys %x)", i, w.foe[i].x, w.foe[i].y, w.foe[i].z, have);
	}
	load(&w, T_WORLD, CL_TIGER);
	cl_clear_sites(&w, 1u);
	int how[CL_DOOR_N] = { 0 };
	for (int i = 0; i < w.n; i++)
		if (w.s[i].kind == CL_DOOR) {
			how[w.s[i].how]++;
			CHECK(w.s[i].how != CL_DOOR_AUTO && (w.s[i].how != CL_DOOR_HINGE || w.s[i].swing >= 0), "door %d opens no way", i);
		}
	CHECK(how[CL_DOOR_HINGE] && how[CL_DOOR_SLIDE] && how[CL_DOOR_RISE], "swing %d, slide %d, rise %d", how[1], how[2], how[3]);
	/* an open swinging door is solid: walked at, it holds Tom, and nothing is seen through it */
	{
		struct cl_sector *d = NULL;
		for (int i = 0; i < w.hinges && !d; i++)
			if (w.s[w.hinge[i]].key == CL_KEY_NONE && w.s[w.hinge[i]].swing >= 0)
				d = &w.s[w.hinge[i]];
		float lx, ly, ex, ey;
		CHECK(d && !cl_leaf(d, &lx, &ly, &ex, &ey), "a shut door has no free leaf");
		d->ceil = d->high;
		CHECK(cl_leaf(d, &lx, &ly, &ex, &ey), "an open one has");
		CHECK(fabsf(hypotf(ex, ey) - fmaxf(d->bx1 - d->bx0, d->by1 - d->by0)) < 0.01f, "the leaf is as wide as its door: %.2f", hypotf(ex, ey));
		float len = hypotf(ex, ey), nx = -ey / len, ny = ex / len, mx = lx + ex * 0.6f, my = ly + ey * 0.6f;
		for (int side = -1; side <= 1; side += 2) {
			float ax = mx + nx * 0.7f * (float)side, ay = my + ny * 0.7f * (float)side;
			int at = cl_sector_z(&w, ax, ay, d->floor);
			if (at < 0)
				continue;
			struct cl_player q;
			cl_player_start(&w, &q);
			q.x = ax, q.y = ay, q.z = w.s[at].floor, q.vz = 0.0f, q.sector = at;
			walk(&w, &q, mx - nx * 0.7f * (float)side, my - ny * 0.7f * (float)side, 3);
			CHECK(((q.x - lx) * nx + (q.y - ly) * ny) * (float)side >= CL_RADIUS - 0.02f, "through the leaf from side %d: %.2f %.2f", side, q.x, q.y);
			float z = w.s[at].floor + 0.5f;
			CHECK(!cl_sees(&w, at, ax, ay, z, mx - nx * 0.3f * (float)side, my - ny * 0.3f * (float)side, z), "seen through the leaf, side %d", side);
		}
		d->ceil = d->low;
		/* opened from outdoors, right in front of it: Tom steps back, the leaf comes all the way, and he is not in it */
		{
			float fx, fy, vx, vy;
			CHECK(cl_hung(d, &fx, &fy, &vx, &vy), "it hangs");
			float cx = (d->bx0 + d->bx1) * 0.5f, cy = (d->by0 + d->by1) * 0.5f, wide = hypotf(vx, vy);
			float ox = -vy / wide, oy = vx / wide;
			if (ox * (fx - cx) + oy * (fy - cy) < 0.0f)     /* (out of the door, to where it opens) */
				ox = -ox, oy = -oy;
			struct cl_player q;
			cl_player_start(&w, &q);
			q.x = fx + vx * 0.5f + ox * 0.6f, q.y = fy + vy * 0.5f + oy * 0.6f, q.z = d->floor, q.vz = 0.0f;
			q.sector = cl_sector_z(&w, q.x, q.y, q.z);
			q.yaw = atan2f(-oy, -ox);
			CHECK(cl_use(&w, &q) == CL_USE_DOOR, "the door, from outdoors");
			wait_s(&w, &q, 2.5f);
			CHECK(d->ceil >= d->high - 0.01f, "it opened: %.2f of %.2f", d->ceil, d->high);
			CHECK(cl_leaf(d, &lx, &ly, &ex, &ey), "its leaf");
			float u = fminf(1.0f, fmaxf(0.0f, ((q.x - lx) * ex + (q.y - ly) * ey) / (ex * ex + ey * ey)));
			CHECK(hypotf(q.x - lx - ex * u, q.y - ly - ey * u) >= CL_RADIUS - 0.02f, "Tom is in the leaf: %.2f %.2f", q.x, q.y);
			d->ceil = d->low, d->move = CL_AT_LOW, d->timer = 0.0f;
		}
		/* it opens one way only, out of the house, its hinges on the left as seen from there */
		for (int i = 0; i < w.hinges; i++) {
			const struct cl_sector *o = &w.s[w.hinge[i]];
			CHECK(o->swing >= 0 && o->next[o->swing][0] >= 0, "door %d hangs nowhere", w.hinge[i]);
			bool sky = false, outdoors = false;
			for (int k = 0; k < o->n; k++)
				for (int q = 0; q < CL_OVER && o->next[k][q] >= 0; q++) {
					const struct cl_sector *r = &w.s[o->next[k][q]];
					if (r->kind == CL_DOOR || r->floor > o->floor + CL_STEP || r->ceil < o->floor + 1.0f)
						continue;
					outdoors |= r->ceil_tex == CL_TEX_SKY;
					if (k == o->swing)
						sky = r->ceil_tex == CL_TEX_SKY;
				}
			CHECK(sky || !outdoors, "door %d opens indoors", w.hinge[i]);
			float hx, hy, vx, vy;
			if (o->swing >= 0 && cl_hung(o, &hx, &hy, &vx, &vy)) {
				float nx = hx + vx * 0.5f - (o->bx0 + o->bx1) * 0.5f, ny = hy + vy * 0.5f - (o->by0 + o->by1) * 0.5f;
				CHECK(vy * nx - vx * ny <= 1e-3f, "door %d: the hinges are on the right", w.hinge[i]);
			}
		}
	}
	/* the flights of the world, walked: where one starts, the two places gone to, and the floor one ends on */
	static const struct {
		const char *name;
		float x, y, z, ax, ay, bx, by, end;
	} flights[] = {
		{ "the village house, up", 21.0f, 13.0f, 0.0f, 25.7f, 13.0f, 25.7f, 15.0f, 3.0f },
		{ "the village house, down", 25.7f, 15.0f, 3.0f, 25.7f, 13.0f, 21.0f, 13.0f, 0.0f },
		{ "the mill, up", 50.9f, 14.2f, 0.0f, 50.9f, 19.2f, 49.0f, 19.2f, 3.0f },
		{ "the mill, to its cellar", 50.2f, 15.0f, 0.0f, 49.7f, 13.0f, 45.0f, 13.0f, -3.0f },
		{ "the tall house, a floor up", 78.0f, 9.05f, 0.0f, 79.0f, 9.05f, 84.0f, 9.05f, 3.0f },
		{ "the yard house, up", 108.0f, 67.5f, 0.0f, 110.0f, 67.55f, 113.5f, 67.55f, 3.0f },
	};
	static struct cl_map u;
	load(&u, T_WORLD, CL_CAT);
	u.foes = 0;
	for (int i = 0; i < (int)(sizeof flights / sizeof flights[0]); i++) {
		struct cl_player q;
		cl_player_start(&u, &q);
		q.x = flights[i].x, q.y = flights[i].y, q.z = flights[i].z, q.vz = 0.0f;
		q.sector = cl_sector_z(&u, q.x, q.y, q.z);
		bool a = walk(&u, &q, flights[i].ax, flights[i].ay, 8), b = walk(&u, &q, flights[i].bx, flights[i].by, 8);
		CHECK(a && b && fabsf(q.z - flights[i].end) < 0.05f, "%s: at %.2f %.2f %.2f", flights[i].name, q.x, q.y, q.z);
	}
	/* the tall house's lift: called from the ground, ridden a floor at a time to the top */
	static struct cl_map t;
	load(&t, T_WORLD, CL_CAT);
	t.foes = 0;
	struct cl_player r;
	cl_player_start(&t, &r);
	r.x = 91.8f, r.y = 9.05f, r.z = 0.0f, r.vz = 0.0f;
	r.sector = cl_sector_z(&t, r.x, r.y, 0.0f);
	CHECK(r.sector >= 0 && t.s[r.sector].kind == CL_LIFT && t.s[r.sector].stop == 3.0f, "no lift in the tall house");
	const struct cl_input still = { 0 };
	for (int i = 0; i < 1500 && r.z < 11.99f; i++) {
		r.pitch = 0.5f;
		if (i % 150 == 100)
			CHECK(cl_use(&t, &r) == CL_USE_LIFT, "E does not move the lift");
		cl_world_step(&t, &r, 0.02f);
		cl_player_step(&t, &r, &still, 0.02f);
	}
	CHECK(r.z > 11.99f, "the lift did not bring him up: %.2f", r.z);
	int cab = r.sector, doors = 0, open = 0;
	CHECK(fabsf(t.s[cab].ceil - t.s[cab].floor - 2.4f) < 0.01f, "the cabin: %.2f .. %.2f", t.s[cab].floor, t.s[cab].ceil);
	for (int i = 0; i < 100; i++)
		cl_world_step(&t, &r, 0.02f);
	for (int i = 0; i < t.n; i++)
		if (t.s[i].kind == CL_DOOR && t.s[i].key == CL_KEY_LIFT && t.s[i].lift == cab) {
			doors++;
			open += t.s[i].ceil > t.s[i].floor + 1.0f;
			CHECK((t.s[i].ceil > t.s[i].floor + 1.0f) == (fabsf(t.s[i].floor - 12.0f) < 0.01f), "the door at %.0f", t.s[i].floor);
		}
	CHECK(doors == 5 && open == 1, "%d doors, %d open", doors, open);
	int low, high, now;
	CHECK(cl_lift_floors(&t, &r, &low, &high, &now) && low == 1 && high == 5 && now == 5, "the lift's buttons: %d .. %d at %d", low, high, now);
	CHECK(!cl_lift_to(&t, &r, 6) && !cl_lift_to(&t, &r, 0) && cl_lift_to(&t, &r, 2), "which floors it goes to");
	for (int i = 0; i < 1000; i++) {
		cl_world_step(&t, &r, 0.02f);
		cl_player_step(&t, &r, &still, 0.02f);
	}
	CHECK(fabsf(r.z - 3.0f) < 0.01f, "not on the second floor, or it went on by itself: %.2f", r.z);
	cl_clear_sites(&w, (1u << CL_SITES) - 1);
	cl_world_step(&w, &p, 0.02f);
	CHECK(p.won, "all clean and not won");
}

static void check_yard(void)
{
	static struct cl_map w;
	load(&w, 1, CL_CAT);
	w.foes = 0;
	struct cl_player p;
	cl_player_start(&w, &p);
	CHECK(!walk(&w, &p, 31, 10, 14) && !p.won, "out without the key");
	cl_player_start(&w, &p);
	static const float way[][2] = { { 11, 9.25f }, { 15.5f, 9.25f }, { 16, 5 }, { 23, 5 }, { 23, 7 }, { 15, 9.25f }, { 13.2f, 9.2f } };
	for (int i = 0; i < 7; i++) {
		if (i == 5 || i == 6)
			cl_use(&w, &p);
		CHECK(walk_use(&w, &p, way[i][0], way[i][1], 8), "stuck on the way to %.1f %.1f: at %.2f %.2f %.2f", way[i][0], way[i][1], p.x, p.y, p.z);
		cl_world_step(&w, &p, 0.02f);
	}
	CHECK(p.z > 2.9f && p.keys & 1u << CL_KEY_BRASS, "no key from the balcony, z %.2f", p.z);
	/* back in, down the stairs, out of the door and to the gate */
	static const float back[][2] = { { 15.5f, 9.25f }, { 23, 7 }, { 23, 5 }, { 16, 5 }, { 15.5f, 9.25f }, { 11.5f, 9.25f }, { 11.5f, 2 }, { 27, 2 }, { 28.5f, 10 } };
	for (int i = 0; i < 9; i++)
		CHECK(walk_use(&w, &p, back[i][0], back[i][1], 8), "stuck on the way back to %.1f %.1f: at %.2f %.2f %.2f", back[i][0], back[i][1], p.x, p.y, p.z);
	CHECK(walk(&w, &p, 29.3f, 10, 4), "not at the gate: %.2f %.2f", p.x, p.y);
	p.yaw = 0;
	CHECK(cl_use(&w, &p) == CL_USE_DOOR, "the gate does not open");
	for (int i = 0; i < 60; i++)
		cl_world_step(&w, &p, 0.02f);
	walk(&w, &p, 31, 10, 4);
	cl_world_step(&w, &p, 0.02f);
	CHECK(p.won, "not out: %.2f %.2f", p.x, p.y);
}

/* a lift inside a house: cut into its floors, a cabin with a door on each */
static void test_house_lift(void)
{
	static struct cl_design d;
	static struct cl_map w;
	const char *why = "";
	int room = 0;
	memset(&d, 0, sizeof d);
	d.rooms = 1;
	d.room[0] = (struct cl_room){ .height = CL_SKY_H, .light = 1, .style = CL_ST_GARDEN };
	ce_rect(&d.room[0], 2, 2, 24, 22);
	d.start_x = 11, d.start_y = 18, d.start_yaw = -(float)M_PI / 2;
	CHECK(ce_house(&d, 6, 6, 16, 14, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	CHECK(ce_inside(&d, 18, 8, 20, 10, 0, CL_LIFT, &why) == -2, "out of doors is not inside");
	int lift = ce_inside(&d, 13.7f, 6.3f, 15.7f, 8.3f, 0, CL_LIFT, &why);
	CHECK(lift >= 0 && d.room[lift].top == 3.0f, "no lift: %d %s", lift, why);
	int up = ce_inside(&d, 6.3f, 6.3f, 9, 9, 1, CL_PLAIN, &why);
	CHECK(up >= 0, "no room in the house: %s", why);
	if (lift < 0 || up < 0)
		return;
	d.room[up].kind = CL_EXIT;
	CHECK(!ce_check(&d, &room), "the lift level: %s (room %d)", ce_check(&d, &room), room);
	int wall = ce_inside(&d, 6.3f, 10, 15.7f, 10.5f, 0, CL_DOOR, &why);
	CHECK(wall >= 0 && fabsf(d.room[wall].x[1] - d.room[wall].x[0] - 1.5f) < 0.01f, "no wall with a door: %s", why);
	if (wall < 0)
		return;
	d.room[wall].key = CL_KEY_RED;
	const char *said = ce_check(&d, &room);
	CHECK(said && strstr(said, "red key") && room == wall, "the lock is not named: %s", said ? said : "ready");
	d.room[wall].key = CL_KEY_NONE;
	cl_map_design(&w, &d, CL_CAT);
	struct cl_player p;
	cl_player_start(&w, &p);
	CHECK(walk_use(&w, &p, 11, 12, 8) && walk_use(&w, &p, 11, 7.3f, 8), "stuck on the way: %.2f %.2f %.2f", p.x, p.y, p.z);
	walk_use(&w, &p, 14.7f, 9.4f, 8);                                /* (its doors are on the south side) */
	walk_use(&w, &p, 14.7f, 7.3f, 8);
	CHECK(fabsf(p.x - 14.7f) < 0.3f && fabsf(p.y - 7.3f) < 0.3f, "not into the cabin: %.2f %.2f %.2f", p.x, p.y, p.z);
	int bottom = 0, top = 0, now = 0;
	CHECK(cl_lift_floors(&w, &p, &bottom, &top, &now) && bottom == 1 && top == 2, "the cabin's buttons: %d .. %d", bottom, top);
	cl_lift_to(&w, &p, 2);                                          /* (under way already, if E has started it) */
	wait_s(&w, &p, 8.0f);
	CHECK(fabsf(p.z - 3.0f) < 0.1f, "the lift did not take Tom up: %.2f", p.z);
	walk_use(&w, &p, 14.7f, 9.4f, 8);
	walk_use(&w, &p, 11, 9.4f, 8);
	walk_use(&w, &p, 7.5f, 7.5f, 8);
	CHECK(p.won, "not out: %.2f %.2f %.2f", p.x, p.y, p.z);
}

static void test_partition(void)
{
	static struct cl_design d;
	const char *why = "";
	memset(&d, 0, sizeof d);
	CHECK(ce_house(&d, 120, 120, 130, 130, 1, CL_ST_HOUSE, &why), "no house: %s", why);
	/* drawn on the grid, from the outer corner of one wall to the other's: the floor inside ends 0.3 m short of it */
	int across = ce_inside(&d, 120, 124, 130, 124.5f, 0, CL_DOOR, &why);
	CHECK(across >= 0 && d.room[across].kind == CL_DOOR, "no partition: %d %s", across, why);
	CHECK(ce_room_on(&d, 120.4f, 124.2f, 0) < 0 && ce_room_on(&d, 129.6f, 124.2f, 0) < 0, "the partition does not reach the walls");
	/* and one that stops short of the walls by a little */
	int second = ce_inside(&d, 125, 124.5f, 125.5f, 129.5f, 0, CL_DOOR, &why);
	CHECK(second >= 0, "no second partition: %d %s", second, why);
	CHECK(ce_room_on(&d, 125.2f, 124.6f, 0) < 0 && ce_room_on(&d, 125.2f, 129.6f, 0) < 0, "the second one does not reach");
}

static void test_meadow(void)
{
	static struct cl_design d, back;
	static struct cl_map m;
	static char text[65536];
	const char *why = "";
	char err[160];
	int room;
	ce_meadow(&d);
	const char *w = ce_check(&d, &room);
	CHECK(!w, "the meadow: %s", w);
	CHECK(d.decos >= 4, "no trees: %d", d.decos);
	CHECK(ce_ground(&d, 100, 122, 150, 124, CL_ST_WATER, &why), "no river: %s", why);
	CHECK(ce_check(&d, &room) == NULL || d.room[0].style == CL_ST_LAND, "river");
	CHECK(ce_ground(&d, 124, 116, 126, 130, CL_ST_ROAD, &why), "no path over it: %s", why);
	w = ce_check(&d, &room);
	CHECK(!w, "over the bridge: %s", w);
	CHECK(ce_ground(&d, 140, 130, 148, 130.5f, CL_ST_FENCE, &why), "no fence: %s", why);
	CHECK(ce_house(&d, 134, 134, 144, 142, 2, CL_ST_HOUSE, &why), "no house: %s", why);
	ce_roof(&d, 134, 134, 144, 142, 2);
	int trees = d.decos;
	CHECK(ce_plant(&d, 100, 140, CL_DECO_PINE) && d.decos == trees + 1, "no pine");
	CHECK(!ce_plant(&d, 139, 138, CL_DECO_PINE), "a pine in the house");
	CHECK(ce_exit(&d, 139, 137, 0, &why) >= 0, "no exit in the house: %s", why);
	w = ce_check(&d, &room);
	CHECK(!w, "with a house: %s (%d)", w, room);
	cl_map_design(&m, &d, CL_CAT);
	int slopes = 0;
	for (int i = 0; i < m.n; i++)
		slopes += m.s[i].floor_tex == CL_TEX_ROOF;
	CHECK(slopes >= 4 && m.decos == d.decos, "roof %d, trees %d of %d", slopes, m.decos, d.decos);
	CHECK(ce_print(&d, text, sizeof text) > 0, "not written");
	CHECK(ce_parse(&back, text, err, sizeof err), "not read: %s", err);
	CHECK(back.rooms == d.rooms && back.decos == d.decos && back.roofs == d.roofs, "read back differs");
	/* the gate on the meadow goes as one, from either part */
	int rooms = d.rooms, exits = 0, again = 0;
	CHECK(ce_gate_delete(&d, ce_room_on(&d, 125.0f, 112.0f, 0)) && d.rooms < rooms, "the gate stays");
	for (int i = 0; i < d.rooms; i++) {
		exits += d.room[i].kind == CL_EXIT;
		again += d.room[i].floor > 2.5f && d.room[i].floor < 2.7f;
	}
	CHECK(exits == 1 && !again, "exits %d, lintels %d", exits, again);
}

static void test_wall(void)
{
	static struct cl_design d;
	const char *why = "";
	int room;
	ce_meadow(&d);
	CHECK(ce_wall(&d, 100, 140, 110, 140, 0, &why), "no wall outside: %s", why);
	int at = ce_room_on(&d, 105, 140.2f, 0);
	CHECK(at >= 0 && d.room[at].style == CL_ST_WALL, "no stone there");
	CHECK(ce_to_land(&d, at) && d.room[ce_room_on(&d, 105, 140.2f, 0)].style == CL_ST_LAND, "erase left it");
	CHECK(ce_house(&d, 134, 134, 144, 142, 1, CL_ST_HOUSE, &why), "no house: %s", why);
	CHECK(ce_wall(&d, 139, 134, 139, 142, 0, &why), "no wall inside: %s", why);
	CHECK(ce_room_on(&d, 139.2f, 134.4f, 0) < 0 && ce_room_on(&d, 139.2f, 141.6f, 0) < 0, "it does not reach the walls");
	CHECK(!ce_check(&d, &room), "with walls: %s", ce_check(&d, &room));
}

static void test_water(void)
{
	static struct cl_design d;
	const char *why = NULL;
	int room;
	memset(&d, 0, sizeof d);
	CHECK(ce_ground(&d, 100, 100, 112, 106, CL_ST_GARDEN, &why), "water check 6");
	d.start_x = 102, d.start_y = 103;
	struct cl_room exit_room = { .floor = 0, .height = 2.5f, .light = 1.0f, .style = CL_ST_STONE, .kind = CL_EXIT };
	ce_rect(&exit_room, 114, 102, 115, 103);
	d.room[d.rooms++] = exit_room;
	const char *w = ce_check(&d, &room);
	CHECK(w && strstr(w, "touches no floor") && room >= 0 && d.room[room].kind == CL_EXIT, "water check 12");
	CHECK(ce_ground(&d, 112, 100, 114, 106, CL_ST_GARDEN, &why), "water check 13");
	CHECK(!ce_check(&d, &room), "water check 14");
	CHECK(ce_ground(&d, 106, 100, 108, 106, CL_ST_WATER, &why), "water check 15");       /* a river across: waded */
	CHECK(!ce_check(&d, &room), "water check 17");
	CHECK(ce_ground(&d, 106, 102, 108, 104, CL_ST_GARDEN, &why), "water check 18");      /* the bridge */
	CHECK(!ce_check(&d, &room), "water check 19");
	static char text[65536];
	static struct cl_design back;
	char err[160];
	CHECK(ce_print(&d, text, sizeof text) > 0 && ce_parse(&back, text, err, sizeof err) && back.rooms == d.rooms, "water check 23");
}

int main(int argc, char **argv)
{
	const struct cl_map *m = cellar_map();
	int w = 0, h = 0;
	if (argc > 2 && (!strcmp(argv[1], "--shot") || !strcmp(argv[1], "--bench"))) {
		bool shot = argv[1][2] == 's';
		int size_at = shot ? 3 : 2;
		if (argc <= size_at || sscanf(argv[size_at], "%dx%d", &w, &h) != 2 || w < 1 || h < 1 || w > 4096 || h > 4096) {
			fprintf(stderr, "cellar-test: --shot FILE WxH, --bench WxH [N]\n");
			return 2;
		}
		static struct cl_map lv;
		int level = 0;
		for (int i = size_at + 1; shot && i < argc; i++)
			sscanf(argv[i], "level=%d", &level);
		load(&lv, level, CL_CAT);
		m = &lv;
		struct cl_player p;
		cl_player_start(m, &p);
		for (int i = size_at + 1; shot && i < argc; i++) {
			float v;
			if (sscanf(argv[i], "x=%f", &v) == 1)
				p.x = v;
			else if (sscanf(argv[i], "y=%f", &v) == 1)
				p.y = v;
			else if (sscanf(argv[i], "yaw=%f", &v) == 1)
				p.yaw = v * (float)M_PI / 180.0f;
			else if (sscanf(argv[i], "pitch=%f", &v) == 1)
				p.pitch = v * (float)M_PI / 180.0f;
		}
		p.sector = cl_sector_at(m, p.x, p.y);
		if (p.sector < 0) {
			fprintf(stderr, "cellar-test: that place is in the rock\n");
			return 2;
		}
		p.z = m->s[p.sector].floor;
		static struct cl_map game;
		game = *m;
		int gun = -1;
		for (int i = size_at + 1; shot && i < argc; i++) {
			float v, u;
			int k;
			if (!strcmp(argv[i], "gun"))
				gun = CL_W_POPGUN;
			else if (sscanf(argv[i], "gun=%d", &k) == 1 && k >= 0 && k < CL_W_N)
				gun = k;
			else if (sscanf(argv[i], "mouse=%d,%f,%f", &k, &v, &u) == 3 && k >= 0 && k < game.foes && cl_sector_at(m, v, u) >= 0) {
				struct cl_foe *o = &game.foe[k];
				o->x = v;
				o->y = u;
				o->sector = cl_sector_at(m, v, u);
				o->z = m->s[o->sector].floor;
				o->yaw = atan2f(p.y - u, p.x - v) + (float)(k % 4) * (float)M_PI / 2.0f;     /* (the four ways a mouse is seen) */
			}
		}
		for (int i = size_at + 1; shot && i < argc; i++) {
			int k;                                  /* bite=N, broken=N: that mouse so */
			if (sscanf(argv[i], "bite=%d", &k) == 1 && k >= 0 && k < game.foes)
				game.foe[k].state = CL_M_BITE;
			else if (sscanf(argv[i], "broken=%d", &k) == 1 && k >= 0 && k < game.foes)
				game.foe[k].state = CL_M_BROKEN;
		}
		uint32_t *px = malloc((size_t)w * (size_t)h * 4);
		if (!px)
			return 1;
		struct cl_camera c = { p.x, p.y, cl_player_eye(&p), p.yaw, p.pitch, p.sector, 0, NULL, 0, 0, 0 };
		if (!shot) {
			int n = argc > 3 ? atoi(argv[3]) : 200;
			double t0 = now_ms();
			for (int i = 0; i < n; i++) {
				c.yaw = (float)i * 0.05f;
				cl_render(m, &c, px, w, h, w, 4);
			}
			printf("%.2f ms a frame (%dx%d, 4 threads)\n", (now_ms() - t0) / (n > 0 ? n : 1), w, h);
		} else {
			cl_render(&game, &c, px, w, h, w, 4);
			if (gun >= 0)
				cl_draw_gun(px, w, h, w, gun, 0, 0, 0, 0);
			FILE *out = fopen(argv[2], "wb");
			if (!out) {
				perror(argv[2]);
				free(px);
				return 1;
			}
			fprintf(out, "P6\n%d %d\n255\n", w, h);
			for (int i = 0; i < w * h; i++) {
				unsigned char c3[3] = { (unsigned char)(px[i] >> 16), (unsigned char)(px[i] >> 8), (unsigned char)px[i] };
				fwrite(c3, 1, 3, out);
			}
			fclose(out);
		}
		free(px);
		return 0;
	}
	check_map(m);
	check_walking(m);
	check_game();
	check_fight();
	check_way_out();
	check_levels();
	check_editor();
	check_keys();
	check_chase();
	for (int level = 0; level < T_LEVELS; level++) {
		static struct cl_map w;
		load(&w, level, CL_TIGER);
		check_picture(&w);
	}
	check_storeys();
	check_furnish();
	check_shed();
	check_house();
	check_yard();
	check_auto();
	check_pals();
	check_world();
	check_tower();
	check_village();
	check_deep();
	check_windows();
	check_cellar_tool();
	check_tall();
	check_round();
	check_round_house();
	check_bridge();
	check_high_bridge();
	check_turned_house();
	check_strokes();
	check_upstairs();
	test_house_lift();
	test_water();
	test_partition();
	test_meadow();
	test_wall();
	printf("cellar-test: %s, %d checks, %d failed\n", g_failed ? "FAILED" : "ok", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
