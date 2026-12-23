/* cellar_test.c - the sector map, the cat's movement and the picture of Tom's Cellar (client/cellar.c, client/cellarview.c).
 *   build/cellar-test                                          checks
 *   build/cellar-test --shot FILE.ppm WxH [x= y= yaw= pitch=]   a picture to look at (degrees)
 *   build/cellar-test --bench WxH [N]                          milliseconds a frame */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cellar.h"
#include "cellarart.h"
#include "cellarview.h"

static int g_checks, g_failed;

#define CHECK(c, ...) do { g_checks++; if (!(c)) { g_failed++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void check_map(const struct cl_map *m)
{
	CHECK(m->n > 10, "the level has %d sectors", m->n);
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *s = &m->s[i];
		CHECK(s->n >= 3, "sector %d has %d corners", i, s->n);
		CHECK((s->kind == CL_DOOR ? s->high : s->ceil) - s->floor >= CL_HEIGHT, "sector %d is too low for the cat", i);
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k], len = hypotf(ex, ey);
			CHECK(len > 0.05f, "sector %d edge %d is a point", i, k);
			/* just outside the middle of an edge: the portal's other sector, or rock */
			float x = (s->x[k] + s->x[l]) * 0.5f + s->turn * ey / len * 0.02f;
			float y = (s->y[k] + s->y[l]) * 0.5f - s->turn * ex / len * 0.02f;
			int at = cl_sector_at(m, x, y);
			CHECK(at == s->next[k], "sector %d edge %d: %d is beyond it, the portal says %d", i, k, at, s->next[k]);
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
		for (int k = 0; k < s->n; k++) {
			int b = s->next[k];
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
	CHECK(n == m->n, "%d of %d sectors can be reached", n, m->n);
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
	w = *cl_map_cellar();
	w.mice = 0;                                     /* (the doors alone: check_fight has the mice) */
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
	w = *cl_map_cellar();
	w.mice = 0;                                     /* (the doors alone: check_fight has the mice) */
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
	CHECK(p.won, "not out");
}

/* one mouse and the cat in the vault */
static void one_mouse(struct cl_map *w, struct cl_player *p, float cx, float cy, float mx, float my)
{
	*w = *cl_map_cellar();
	cl_player_start(w, p);
	p->x = cx;
	p->y = cy;
	p->sector = cl_sector_at(w, cx, cy);
	p->z = w->s[p->sector].floor;
	w->mice = 1;
	struct cl_mouse *o = &w->mouse[0];
	o->x = mx;
	o->y = my;
	o->sector = cl_sector_at(w, mx, my);
	o->z = w->s[o->sector].floor;
}

static void check_fight(void)
{
	const struct cl_map *m = cl_map_cellar();
	CHECK(m->mice >= 8, "%d mice", m->mice);
	for (int i = 0; i < m->mice; i++) {
		const struct cl_mouse *o = &m->mouse[i];
		float fl = m->s[o->sector].floor;
		CHECK(o->sector >= 0 && o->z == fl && o->hp == CL_MOUSE_HP && o->state == CL_M_IDLE, "mouse %d", i);
		/* none of them sees the cat as the game starts */
		CHECK(!cl_sees(m, o->sector, o->x, o->y, o->z + 0.3f, m->start_x, m->start_y, 1.2f + CL_EYE) || hypotf(o->x - m->start_x, o->y - m->start_y) > 8.0f,
		      "mouse %d sees the start", i);
	}
	static struct cl_map w;
	struct cl_player p;
	/* sight: not through walls, the pillar or a shut door */
	CHECK(!cl_sees(m, cl_sector_at(m, 6, 5), 6, 5, 0.5f, 11, 5, 0.5f), "seen through the pillar");
	CHECK(cl_sees(m, cl_sector_at(m, 6, 2), 6, 2, 0.5f, 11, 2, 0.5f), "not seen across the vault");
	CHECK(!cl_sees(m, cl_sector_at(m, 11, 2.8f), 11, 2.8f, 0.5f, 14, 2.8f, 0.5f), "seen through a shut door");
	/* a mouse comes and bites until the cat is down */
	one_mouse(&w, &p, 5.5f, 2, 11, 2);
	unsigned ev = 0;
	float near = 9;
	for (int i = 0; i < 150; i++) {
		ev |= cl_world_step(&w, &p, 0.02f);
		near = fminf(near, hypotf(w.mouse[0].x - p.x, w.mouse[0].y - p.y));
	}
	CHECK(near < 0.8f && (ev & CL_EV_BITTEN) && p.health < CL_HEALTH && !(ev & CL_EV_DOWN), "after 3 s: %.2f m, health %d", near, p.health);
	CHECK(near >= CL_RADIUS + CL_MOUSE_R - 0.02f, "the mouse is inside the cat: %.2f", near);
	for (int i = 0; i < 2000 && !(ev & CL_EV_DOWN); i++)
		ev |= cl_world_step(&w, &p, 0.02f);
	CHECK((ev & CL_EV_DOWN) && p.health == 0 && !cl_fire(&w, &p), "never down, health %d", p.health);
	/* three corks break it; the gun has to load between them; a level look still hits what is down on the floor */
	one_mouse(&w, &p, 5.5f, 2, 9, 2.2f);
	CHECK(cl_fire(&w, &p) && !cl_fire(&w, &p), "two corks at once");
	int shots = 1;
	ev = 0;
	for (int i = 0; i < 400 && !(ev & CL_EV_BROKE); i++) {
		ev |= cl_world_step(&w, &p, 0.02f);
		p.yaw = atan2f(w.mouse[0].y - p.y, w.mouse[0].x - p.x);
		shots += cl_fire(&w, &p);
	}
	CHECK((ev & CL_EV_BROKE) && w.mouse[0].state == CL_M_BROKEN && !cl_mice_left(&w), "not broken, hp %d after %d", w.mouse[0].hp, shots);
	CHECK(shots <= CL_MOUSE_HP + 2, "%d corks for one mouse", shots);
	/* a cork stops at a wall */
	one_mouse(&w, &p, 5.5f, 5, 11, 5);
	p.yaw = 0;
	cl_fire(&w, &p);
	for (int i = 0; i < 40; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(!w.cork[0].live && w.mouse[0].hp == CL_MOUSE_HP && w.cork[0].x < 7.6f, "the cork went through the pillar: x %.2f", w.cork[0].x);
	/* round a corner: it finds its way to a cat it no longer sees */
	one_mouse(&w, &p, 5.5f, 5, 10, 5);
	CHECK(w.mouse[0].sector >= 0 && !cl_sees(&w, w.mouse[0].sector, 10, 5, 0.3f, 5.5f, 5, CL_EYE), "the pillar is not between them");
	w.mouse[0].state = CL_M_CHASE;
	for (int i = 0; i < 300 && p.health == CL_HEALTH; i++)
		cl_world_step(&w, &p, 0.02f);
	CHECK(p.health < CL_HEALTH, "it did not get round the pillar: %.2f %.2f", w.mouse[0].x, w.mouse[0].y);
	/* every picture has something on it */
	for (int a = 0; a < CL_ART_N; a++) {
		int n = 0;
		for (int i = 0; i < CL_ART_W * CL_ART_H; i++)
			n += cl_art(a)[i] != 0;
		CHECK(n > 100, "picture %d has %d pixels", a, n);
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
			struct cl_camera c = { x, y, s->floor + CL_EYE, (float)turn * 0.7854f, (float)(turn % 3 - 1) * 0.5f, i, (float)turn };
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

int main(int argc, char **argv)
{
	const struct cl_map *m = cl_map_cellar();
	int w = 0, h = 0;
	if (argc > 2 && (!strcmp(argv[1], "--shot") || !strcmp(argv[1], "--bench"))) {
		bool shot = argv[1][2] == 's';
		int size_at = shot ? 3 : 2;
		if (argc <= size_at || sscanf(argv[size_at], "%dx%d", &w, &h) != 2 || w < 1 || h < 1 || w > 4096 || h > 4096) {
			fprintf(stderr, "cellar-test: --shot FILE WxH, --bench WxH [N]\n");
			return 2;
		}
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
		bool gun = false;
		for (int i = size_at + 1; shot && i < argc; i++) {
			float v, u;
			int k;
			if (!strcmp(argv[i], "gun"))
				gun = true;
			else if (sscanf(argv[i], "mouse=%d,%f,%f", &k, &v, &u) == 3 && k >= 0 && k < game.mice && cl_sector_at(m, v, u) >= 0) {
				struct cl_mouse *o = &game.mouse[k];
				o->x = v;
				o->y = u;
				o->sector = cl_sector_at(m, v, u);
				o->z = m->s[o->sector].floor;
				o->yaw = atan2f(p.y - u, p.x - v) + (float)(k % 4) * (float)M_PI / 2.0f;     /* (the four ways a mouse is seen) */
			}
		}
		for (int i = size_at + 1; shot && i < argc; i++) {
			int k;                                  /* bite=N, broken=N: that mouse so */
			if (sscanf(argv[i], "bite=%d", &k) == 1 && k >= 0 && k < game.mice)
				game.mouse[k].state = CL_M_BITE;
			else if (sscanf(argv[i], "broken=%d", &k) == 1 && k >= 0 && k < game.mice)
				game.mouse[k].state = CL_M_BROKEN;
		}
		uint32_t *px = malloc((size_t)w * (size_t)h * 4);
		if (!px)
			return 1;
		struct cl_camera c = { p.x, p.y, cl_player_eye(&p), p.yaw, p.pitch, p.sector, 0 };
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
			if (gun)
				cl_draw_gun(px, w, h, w, 0, 0, 0, 0);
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
	check_picture(m);
	printf("cellar-test: %s, %d checks, %d failed\n", g_failed ? "FAILED" : "ok", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
