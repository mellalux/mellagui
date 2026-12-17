/* See tomrain.h. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "tomrain.h"
#include "../src/protocol.h"
#include "../src/util.h"

#define WIN_MAX 24
#define DROPS_MAX 1100
#define SPLASH_MAX 260
#define DRIPS_MAX 200
#define PUDDLE_MAX 24
#define RIPPLE_MAX 60

#define SLANT 0.12f             /* sideways per pixel down: a little wind */
#define WET_S 30.0f             /* a window is as wet as it gets after this long */
#define DRY_S 80.0f
#define RUN_PX 170.0f           /* how fast the water first finds its way down a side, px/s */
#define DRIP_G 1300.0f

#define WATER 0x5c9fdc
#define LIGHT 0xe0f3ff

/* the open windows, bottom to top as `ledges` lists them (frame rectangles), and the stretches of their tops nothing covers */
struct rwin { int id; float x0, x1, top, bot; };
struct stretch { int id; float x0, x1; };
/* the water on one window */
struct wet { int id; float level, run[2], drip_in[2], unseen; };

struct drop { float x, y, v, len, a, low; bool on; };
struct splash { float x, y, t; bool on; };
struct drip { float x, y, v, r; int from; bool on; };
struct puddle { float x, amount; };
struct ripple { float x, y, t; bool on; };

static struct {
	struct rwin win[WIN_MAX];
	struct stretch st[WIN_MAX];
	int nwin, nst;
	struct wet wet[WIN_MAX];
	struct drop drop[DROPS_MAX];
	struct splash splash[SPLASH_MAX];
	struct drip drip[DRIPS_MAX];
	struct puddle puddle[PUDDLE_MAX];
	struct ripple ripple[RIPPLE_MAX];
	int ndrops, high, span, next_splash, next_ripple;
	float t;
	bool was;
	int strength;           /* of the rain that falls or fell last, 1 .. 3 */
} r;

/* What the strength changes: how many drops, how long they are drawn, how fast water gathers, how large a puddle gets. */
static const float k_much[3] = { 0.18f, 1.0f, 1.7f }, k_long[3] = { 0.8f, 1.0f, 1.2f }, k_fast[3] = { 0.5f, 1.0f, 1.8f }, k_puddle[3] = { 0.4f, 0.75f, 1.0f };

static float much(void)
{
	return k_much[r.strength - 1];
}

static float rnd(void)
{
	static uint32_t s = 0x9e3779b9u;
	s ^= s << 13, s ^= s >> 17, s ^= s << 5;
	return (float)(s >> 8) / 16777216.0f;
}

static float scatter(int i, int salt)
{
	float v = sinf((float)i * 12.9898f + (float)salt * 78.233f) * 43758.547f;
	return v - floorf(v);
}

void rain_ledges(const char *list, int high)
{
	int id, sides, used;
	float wx, x0, x1, top, wr, bot;
	r.nwin = r.nst = 0;
	while (sscanf(list, "%d,%f,%f,%f,%f,%f,%f,%d;%n", &id, &wx, &x0, &x1, &top, &wr, &bot, &sides, &used) == 8) {
		list += used;
		if (id <= 0 || (id & (LM_PET_STATUS | LM_PET_LAP)))
			continue;
		if (x1 > x0 && r.nst < WIN_MAX)
			r.st[r.nst++] = (struct stretch){ id, x0, x1 };
		int k = 0;
		while (k < r.nwin && r.win[k].id != id)
			k++;
		if (k == r.nwin && r.nwin < WIN_MAX)
			r.win[r.nwin++] = (struct rwin){ id, wx, wr, (float)high - top, (float)high - bot };
	}
}

static const struct rwin *win_of(int id)
{
	for (int i = 0; i < r.nwin; i++)
		if (r.win[i].id == id)
			return &r.win[i];
	return NULL;
}

/* is (x, y) behind a window that is over window number k? */
static bool covered(int k, float x, float y)
{
	for (int j = k + 1; j < r.nwin; j++)
		if (x >= r.win[j].x0 && x < r.win[j].x1 && y >= r.win[j].top && y < r.win[j].bot)
			return true;
	return false;
}

static void splash_at(float x, float y)
{
	r.splash[r.next_splash] = (struct splash){ x, y, 0.0f, true };
	r.next_splash = (r.next_splash + 1) % SPLASH_MAX;
}

static float puddle_rx(float amount)
{
	return 16.0f + 85.0f * sqrtf(amount);
}

static float puddle_ry(float amount)
{
	return 3.0f + 8.0f * amount;
}

/* water comes down to the floor at x */
static void puddle_add(float x, float amount)
{
	struct puddle *p = NULL, *least = &r.puddle[0];
	for (int i = 0; i < PUDDLE_MAX; i++) {
		struct puddle *q = &r.puddle[i];
		if (q->amount > 0.0f && fabsf(q->x - x) < 0.6f * puddle_rx(q->amount) + 12.0f) {
			p = q;
			break;
		}
		if (q->amount < least->amount)
			least = q;
	}
	if (!p) {
		p = least;
		*p = (struct puddle){ x, 0.0f };
	}
	float most = k_puddle[r.strength - 1];
	if (p->amount < most)
		p->amount = LM_MIN(p->amount + amount, most);
}

/* something lands on the floor: a ripple in a puddle, a splash beside one */
static void floor_hit(float x, float depth)
{
	for (int i = 0; i < PUDDLE_MAX; i++) {
		const struct puddle *p = &r.puddle[i];
		if (p->amount > 0.05f && fabsf(p->x - x) < 0.85f * puddle_rx(p->amount)) {
			r.ripple[r.next_ripple] = (struct ripple){ x, (float)r.high - 1.0f - puddle_ry(p->amount) * (0.4f + 1.2f * rnd()), 0.0f, true };
			r.next_ripple = (r.next_ripple + 1) % RIPPLE_MAX;
			return;
		}
	}
	splash_at(x, (float)r.high - depth);
}

/* what a thing falling from `was` to `y` at x lands on: a window's top (not that of `skip`), or nothing */
static bool hits_top(float x, float was, float y, int skip)
{
	for (int i = 0; i < r.nst; i++) {
		const struct rwin *w = r.st[i].id == skip ? NULL : win_of(r.st[i].id);
		if (w && x > r.st[i].x0 && x < r.st[i].x1 && was <= w->top && y > w->top) {
			splash_at(x, w->top - 2.0f);
			return true;
		}
	}
	return false;
}

static void drop_new(struct drop *d, float y)
{
	float near_ = rnd();
	*d = (struct drop){ rnd() * ((float)r.span + SLANT * (float)r.high) - SLANT * (float)r.high, y, 620.0f + 520.0f * near_, (9.0f + 17.0f * near_) * k_long[r.strength - 1],
			    0.30f + 0.40f * near_, rnd() * 7.0f, true };
}

static void drip_new(float x, float y, float radius, int from)
{
	for (int i = 0; i < DRIPS_MAX; i++)
		if (!r.drip[i].on) {
			r.drip[i] = (struct drip){ x, y, 30.0f, radius, from, true };
			return;
		}
}

static struct wet *wet_of(int id)
{
	struct wet *free_ = NULL;
	for (int i = 0; i < WIN_MAX; i++) {
		if (r.wet[i].id == id)
			return &r.wet[i];
		if (!r.wet[i].id && !free_)
			free_ = &r.wet[i];
	}
	if (free_)
		*free_ = (struct wet){ .id = id };
	return free_;
}

bool rain_step(float dt, int strength, bool sleet, int span, int high)
{
	bool raining = strength > 0;
	r.t += dt;
	if (raining || !r.strength)
		r.strength = LM_CLAMP(strength ? strength : 2, 1, 3);
	r.span = span;
	r.high = high;
	int had = r.was ? r.ndrops : 0;
	if (raining)
		r.ndrops = LM_CLAMP((int)((float)(span * high / 3500) * much() * (sleet ? 0.5f : 1.0f)), 30, DROPS_MAX);
	for (int i = had; raining && i < r.ndrops; i++)
		if (!r.drop[i].on)
			drop_new(&r.drop[i], -rnd() * (float)high);     /* (new ones begin spread from above the top) */
	r.was = raining;
	bool left = raining;

	for (int i = 0; i < DROPS_MAX; i++) {
		struct drop *d = &r.drop[i];
		if (d->on) {
			float was = d->y;
			d->y += d->v * dt;
			d->x += SLANT * d->v * dt;
			if (d->a > 0.42f && hits_top(d->x, was, d->y, 0))      /* (the faintest are far behind: they pass) */
				d->on = false;
			else if (d->y >= (float)high - d->low) {
				floor_hit(d->x, d->low);
				d->on = false;
			}
		}
		if (!d->on && raining && i < r.ndrops)
			drop_new(d, -30.0f - 80.0f * rnd());
		left = left || d->on;
	}
	for (int i = 0; i < SPLASH_MAX; i++)
		if (r.splash[i].on) {
			r.splash[i].t += dt;
			r.splash[i].on = r.splash[i].t < 0.24f;
			left = left || r.splash[i].on;
		}
	for (int i = 0; i < RIPPLE_MAX; i++)
		if (r.ripple[i].on) {
			r.ripple[i].t += dt;
			r.ripple[i].on = r.ripple[i].t < 0.7f;
			left = left || r.ripple[i].on;
		}

	for (int i = 0; i < WIN_MAX; i++)
		if (r.wet[i].id)
			r.wet[i].unseen += dt;
	for (int k = 0; k < r.nwin; k++) {
		const struct rwin *w = &r.win[k];
		struct wet *m = wet_of(w->id);
		if (!m)
			continue;
		m->unseen = 0.0f;
		m->level = LM_CLAMP(m->level + (raining ? dt * k_fast[r.strength - 1] / WET_S : -dt / DRY_S), 0.0f, 1.0f);
		for (int side = 0; side < 2; side++) {
			if (m->level <= 0.12f) {
				m->run[side] = 0.0f;
				continue;
			}
			m->run[side] = LM_MIN(m->run[side] + RUN_PX * (side ? 0.85f : 1.0f) * dt, w->bot - w->top);
			if (m->run[side] < w->bot - w->top - 0.5f)
				continue;
			m->drip_in[side] -= dt;
			if (m->drip_in[side] <= 0.0f) {                   /* off the bottom corner */
				float x = side ? w->x1 + 1.0f : w->x0 - 1.0f;
				m->drip_in[side] = (0.07f + 0.11f * rnd()) / LM_MAX(m->level, 0.2f) / much();
				if (!covered(k, x, w->bot))
					drip_new(x, w->bot, 2.0f + 1.2f * rnd(), w->id);
			}
		}
	}
	for (int i = 0; i < WIN_MAX; i++) {
		if (!r.wet[i].id)
			continue;
		if (r.wet[i].unseen > 20.0f || (r.wet[i].level <= 0.0f && !raining))
			r.wet[i] = (struct wet){ 0 };
		else if (r.wet[i].unseen <= 0.0f)
			left = left || r.wet[i].level > 0.0f;
	}

	for (int i = 0; i < DRIPS_MAX; i++) {
		struct drip *d = &r.drip[i];
		if (!d->on)
			continue;
		float was = d->y;
		d->v += DRIP_G * dt;
		d->y += d->v * dt;
		if (hits_top(d->x, was, d->y, d->from))
			d->on = false;
		else if (d->y >= (float)high - 4.0f) {
			puddle_add(d->x, 0.006f * d->r);
			floor_hit(d->x, 3.0f);
			d->on = false;
		}
		left = left || d->on;
	}

	/* the rain's own puddles, where the floor is a little low */
	for (int i = 0; raining && i < span / 320; i++) {
		float x = (float)span * ((float)i + 0.15f + 0.7f * scatter(i, 41)) / (float)(span / 320);
		float most = 0.18f + 0.3f * scatter(i, 42), has = 0.0f;
		for (int p = 0; p < PUDDLE_MAX; p++)
			if (r.puddle[p].amount > 0.0f && fabsf(r.puddle[p].x - x) < 0.6f * puddle_rx(r.puddle[p].amount) + 12.0f)
				has = r.puddle[p].amount;
		if (has < most)
			puddle_add(x, dt * k_fast[r.strength - 1] / 110.0f);
	}
	for (int i = 0; i < PUDDLE_MAX; i++) {
		if (!raining)
			r.puddle[i].amount = LM_MAX(r.puddle[i].amount - dt / 140.0f, 0.0f);
		left = left || r.puddle[i].amount > 0.0f;
	}
	return left;
}

/* ---- the picture ------------------------------------------------------------------------------------------------------------- */

static uint32_t *g_dst;
static int g_w, g_h;
static float g_scale;

/* rgb at strength k over a premultiplied pixel. In integers, two channels at once: a rainy screen is a hundred thousand of these a frame. */
static inline void blend(int px, int py, uint32_t rgb, float k)
{
	if (px < 0 || py < 0 || px >= g_w || py >= g_h || k <= 0.004f)
		return;
	uint32_t *p = &g_dst[(size_t)py * g_w + px], was = *p, src = 0xff000000u | rgb;
	uint32_t a = k >= 1.0f ? 256u : (uint32_t)(256.0f * k), b = 256u - a;
	uint32_t rb = ((src & 0x00ff00ffu) * a + (was & 0x00ff00ffu) * b + 0x00800080u) >> 8 & 0x00ff00ffu;
	uint32_t ag = ((src >> 8 & 0x00ff00ffu) * a + (was >> 8 & 0x00ff00ffu) * b + 0x00800080u) & 0xff00ff00u;
	*p = rb | ag;
}

/* a horizontal run of water from x0 to x1 (logical) in device row py */
static void span_row(float x0, float x1, int py, uint32_t rgb, float a)
{
	float a0 = x0 * g_scale, a1 = x1 * g_scale;
	for (int px = (int)floorf(a0); (float)px < a1; px++)
		blend(px, py, rgb, a * (LM_MIN((float)px + 1.0f, a1) - LM_MAX((float)px, a0)));
}

/* a round drop, a bit longer than wide */
static void bead(float x, float y, float rx, float ry, float a)
{
	float cx = x * g_scale, cy = y * g_scale, ax = rx * g_scale, ay = ry * g_scale;
	for (int py = (int)(cy - ay - 1.0f); py <= (int)(cy + ay + 1.0f); py++)
		for (int px = (int)(cx - ax - 1.0f); px <= (int)(cx + ax + 1.0f); px++) {
			float u = ((float)px + 0.5f - cx) / ax, v = ((float)py + 0.5f - cy) / ay, q = sqrtf(u * u + v * v);
			float cov = LM_CLAMP((1.0f - q) * ax + 0.5f, 0.0f, 1.0f);
			if (cov <= 0.0f)
				continue;
			bool glint = u + v < -0.35f && q < 0.75f;
			blend(px, py, glint ? LIGHT : WATER, a * cov * (glint ? 1.0f : 0.85f));
		}
}

/* a thin slanted streak that ends (below) at (x, y) */
static void streak(float x, float y, float len, float wide, float a)
{
	float hy = y * g_scale, tail = (y - len) * g_scale, hw = wide * g_scale * 0.5f;
	for (int py = LM_MAX((int)tail, 0); py <= (int)hy && py < g_h; py++) {
		float k = LM_CLAMP(((float)py + 0.5f - tail) / (hy - tail), 0.0f, 1.0f);
		float cx = x * g_scale - SLANT * (hy - (float)py - 0.5f);
		for (int px = (int)floorf(cx - hw - 0.5f); px <= (int)(cx + hw + 0.5f); px++)
			blend(px, py, k > 0.8f ? LIGHT : 0x8fbde8, a * k * LM_CLAMP(hw + 0.5f - fabsf((float)px + 0.5f - cx), 0.0f, 1.0f));
	}
}

static float smooth(float v)
{
	v = LM_CLAMP(v, 0.0f, 1.0f);
	return v * v * (3.0f - 2.0f * v);
}

/* the water that stands on a window's top */
static void paint_top(const struct rwin *w, const struct stretch *s, float level)
{
	float deep = 6.5f * k_long[r.strength - 1] * smooth(level / 0.6f);
	if (deep < 0.4f)
		return;
	for (int px = LM_MAX((int)(s->x0 * g_scale), 0); px < (int)(s->x1 * g_scale) && px < g_w; px++) {
		float x = ((float)px + 0.5f) / g_scale, in = LM_MIN(x - s->x0, s->x1 - x);
		float round_ = LM_CLAMP(in / 9.0f, 0.0f, 1.0f);
		round_ = sqrtf(round_ * (2.0f - round_));
		float wave = 0.75f + 0.17f * sinf(x * 0.055f + r.t * 2.3f + (float)w->id) + 0.12f * sinf(x * 0.17f - r.t * 4.1f);
		float up = deep * wave * round_, lo = w->top + 1.5f * round_, hi = w->top - up;
		for (int py = (int)(hi * g_scale) - 1; py <= (int)(lo * g_scale); py++) {
			float y = ((float)py + 0.5f) / g_scale;
			float cov = LM_CLAMP((y - hi) * g_scale + 0.5f, 0.0f, 1.0f) * LM_CLAMP((lo - y) * g_scale + 0.5f, 0.0f, 1.0f);
			bool shine = y - hi < 1.3f;
			blend(px, py, shine ? LIGHT : WATER, cov * (shine ? 0.9f : 0.62f));
		}
	}
}

/* the water running down side `side` of window number k */
static void paint_side(int k, int side, const struct wet *m)
{
	const struct rwin *w = &r.win[k];
	float run = m->run[side], wide = (2.0f + 3.6f * smooth(m->level)) * k_long[r.strength - 1];
	if (run < 1.0f)
		return;
	float fade = LM_MIN((m->level - 0.12f) * 5.0f, 1.0f), edge = side ? w->x1 : w->x0, out_ = side ? 1.0f : -1.0f;
	float seed = (float)(w->id * 7 + side * 3);
	for (int py = LM_MAX((int)(w->top * g_scale), 0); py < (int)((w->top + run) * g_scale) && py < g_h; py++) {
		float y = ((float)py + 0.5f) / g_scale, down = y - w->top;
		float round_ = 1.0f - LM_MIN(down / 11.0f, 1.0f);       /* over the rounded corner */
		float cx = edge + out_ * (1.0f - 8.0f * round_ * round_) + 0.9f * sinf(down * 0.085f + seed) + 0.5f * sinf(down * 0.23f - r.t * 6.0f);
		if (covered(k, cx, y))
			continue;
		float ripple = sinf((down - r.t * 150.0f) * 0.11f + seed), thick = ripple * ripple * ripple * ripple;
		float hw = 0.5f * wide * (0.72f + 0.6f * thick);
		span_row(cx - hw, cx + hw, py, WATER, 0.62f * fade);
		span_row(cx - hw * 0.45f, cx, py, LIGHT, (0.3f + 0.55f * thick) * fade);
	}
	float tip = w->top + run;
	if (run < w->bot - w->top - 0.5f && !covered(k, edge, tip))       /* its head, on the way down */
		bead(edge + out_, tip, wide * 0.75f, wide * 1.1f, fade);
}

static void paint_puddle(const struct puddle *p)
{
	float rx = puddle_rx(p->amount), ry = puddle_ry(p->amount), fade = LM_MIN(p->amount * 12.0f, 1.0f);
	float cx = p->x * g_scale, cy = ((float)r.high - ry - 0.5f) * g_scale, ax = rx * g_scale, ay = ry * g_scale;
	for (int py = LM_MAX((int)(cy - ay * 1.3f), 0); py < g_h; py++)
		for (int px = LM_MAX((int)(cx - ax * 1.15f), 0); px <= (int)(cx + ax * 1.15f) && px < g_w; px++) {
			float u = ((float)px + 0.5f - cx) / ax, v = ((float)py + 0.5f - cy) / ay;
			float q = sqrtf(u * u + v * v), lumpy = 1.0f;
			if (q > 1.15f)
				continue;
			if (q > 0.5f) {                        /* (the uneven edge: well inside it makes no difference) */
				float a = atan2f(v, u);
				lumpy = 1.0f + 0.07f * sinf(a * 3.0f + p->x) + 0.05f * sinf(a * 5.0f + 2.0f * p->x);
			}
			q /= lumpy;
			float cov = LM_CLAMP((1.0f - q) * ay + 0.5f, 0.0f, 1.0f);
			if (cov <= 0.0f)
				continue;
			float rim = LM_CLAMP(1.0f - (1.0f - q) * ay / (1.6f * g_scale), 0.0f, 1.0f);
			blend(px, py, 0x4b88c6, cov * 0.48f * fade);
			blend(px, py, LIGHT, cov * rim * (v < 0.0f ? 0.75f : 0.35f) * fade);
			float gx = u + 0.3f, gy = v + 0.1f;             /* a reflection */
			blend(px, py, LIGHT, cov * LM_CLAMP(1.0f - (gx * gx * 9.0f + gy * gy * 30.0f), 0.0f, 1.0f) * 0.55f * fade);
		}
}

static void paint_ripple(const struct ripple *p)
{
	float grow = p->t / 0.7f, rx = (2.0f + 16.0f * grow) * g_scale, ry = rx * 0.26f, a = 0.75f * (1.0f - grow);
	float cx = p->x * g_scale, cy = p->y * g_scale;
	for (int i = 0, n = (int)(rx * 4.0f) + 8; i < n; i++) {
		float at = 6.2831853f * (float)i / (float)n;
		blend((int)(cx + rx * cosf(at)), (int)(cy + ry * sinf(at)), LIGHT, a);
	}
}

void rain_paint(uint32_t *dst, int w, int h, float scale)
{
	g_dst = dst;
	g_w = w;
	g_h = h;
	g_scale = scale;
	for (int i = 0; i < PUDDLE_MAX; i++)
		if (r.puddle[i].amount > 0.0f)
			paint_puddle(&r.puddle[i]);
	for (int i = 0; i < RIPPLE_MAX; i++)
		if (r.ripple[i].on)
			paint_ripple(&r.ripple[i]);
	for (int k = 0; k < r.nwin; k++) {
		const struct wet *m = NULL;
		for (int i = 0; i < WIN_MAX; i++)
			if (r.wet[i].id == r.win[k].id)
				m = &r.wet[i];
		if (!m || m->level <= 0.0f)
			continue;
		for (int i = 0; i < r.nst; i++)
			if (r.st[i].id == r.win[k].id)
				paint_top(&r.win[k], &r.st[i], m->level);
		if (m->level > 0.12f) {
			paint_side(k, 0, m);
			paint_side(k, 1, m);
		}
	}
	for (int i = 0; i < DRIPS_MAX; i++)
		if (r.drip[i].on) {
			float long_ = r.drip[i].r * (1.1f + LM_MIN(r.drip[i].v / 500.0f, 1.3f));
			bead(r.drip[i].x, r.drip[i].y, r.drip[i].r * 0.85f, long_, 0.95f);
		}
	for (int i = 0; i < DROPS_MAX; i++)
		if (r.drop[i].on)
			streak(r.drop[i].x, r.drop[i].y, r.drop[i].len, r.drop[i].a > 0.55f ? 1.5f : 1.0f, r.drop[i].a + 0.2f);
	for (int i = 0; i < SPLASH_MAX; i++) {
		const struct splash *s = &r.splash[i];
		if (!s->on)
			continue;
		for (int j = 0; j < 3; j++) {
			float vx = (float)(j - 1) * (35.0f + 40.0f * scatter(i, j)), vy = 70.0f + 60.0f * scatter(i, j + 9);
			bead(s->x + vx * s->t, s->y - vy * s->t + 0.5f * 650.0f * s->t * s->t, 1.2f, 1.2f, 0.85f * (1.0f - s->t / 0.24f));
		}
	}
}
