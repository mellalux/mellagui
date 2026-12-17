/* See tomumbrella.h. Space: x right, y up, z away from the viewer, logical pixels, the origin in the middle of the rim. */
#include <math.h>
#include <string.h>

#include "tomumbrella.h"
#include "../src/util.h"

#define TAU 6.2831853f
#define GORES 8

struct frame {
	const struct umbrella *u;
	float a[3], e1[3], e2[3];       /* the axis (towards the top of the cap) and two ways across it */
	float cs, sn;                   /* of the angle it is looked down at */
	float rs, c[3];                 /* the sphere the cap is a part of */
	float scale;
};

static float dot(const float p[3], const float q[3]) { return p[0] * q[0] + p[1] * q[1] + p[2] * q[2]; }

static void norm(float v[3])
{
	float l = sqrtf(dot(v, v));
	for (int k = 0; k < 3; k++)
		v[k] /= l;
}

static struct frame frame_of(const struct umbrella *u)
{
	struct frame f = { .u = u };
	f.a[0] = u->tilt_x;
	f.a[1] = u->bowl ? -1.0f : 1.0f;
	f.a[2] = u->tilt_z;
	norm(f.a);
	float x[3] = { 1, 0, 0 }, along = dot(x, f.a);
	for (int k = 0; k < 3; k++)
		f.e1[k] = x[k] - along * f.a[k];
	norm(f.e1);
	f.e2[0] = f.e1[1] * f.a[2] - f.e1[2] * f.a[1];
	f.e2[1] = f.e1[2] * f.a[0] - f.e1[0] * f.a[2];
	f.e2[2] = f.e1[0] * f.a[1] - f.e1[1] * f.a[0];
	float look = u->bowl ? 0.42f : 0.26f;          /* more of the inside of the bowl is wanted */
	f.cs = cosf(look);
	f.sn = sinf(look);
	f.rs = (u->r * u->r + u->h * u->h) / (2.0f * u->h);
	for (int k = 0; k < 3; k++)
		f.c[k] = -f.a[k] * (f.rs - u->h);
	return f;
}

static void project(const struct frame *f, const float p[3], float *x, float *y)
{
	*x = f->u->cx + p[0];
	*y = f->u->cy - (p[1] * f->cs + p[2] * f->sn);
}

void umbrella_apex(const struct umbrella *u, float *x, float *y, float *dx, float *dy)
{
	struct frame f = frame_of(u);
	float p[3] = { f.a[0] * u->h, f.a[1] * u->h, f.a[2] * u->h };
	project(&f, p, x, y);
	float vx = f.a[0], vy = -(f.a[1] * f.cs + f.a[2] * f.sn), l = hypotf(vx, vy);
	*dx = vx / l;
	*dy = vy / l;
}

static uint32_t shade(uint32_t col, float lit, float spec)
{
	uint32_t o = 0;
	for (int j = 0; j < 24; j += 8)
		o |= (uint32_t)LM_MIN((float)(col >> j & 255) * lit + 255.0f * spec, 255.0f) << j;
	return o;
}

/* premultiplied colour and cover of one sample laid under what it has so far */
static void under(float acc[4], uint32_t rgb, float a)
{
	float k = a * (1.0f - acc[3]);
	acc[0] += k * (float)(rgb >> 16 & 255);
	acc[1] += k * (float)(rgb >> 8 & 255);
	acc[2] += k * (float)(rgb & 255);
	acc[3] += k;
}

/* What is seen at (x, y) of the window, `cat` = he is there: what is behind the middle of the umbrella is behind him. */
static void sample(const struct frame *f, float x, float y, bool cat, float acc[4])
{
	const struct umbrella *u = f->u;
	float su = x - u->cx, sv = u->cy - y;
	float d[3] = { 0.0f, -f->sn, f->cs };
	float o[3] = { su, sv * f->cs + 300.0f * f->sn, sv * f->sn - 300.0f * f->cs };
	float oc[3] = { o[0] - f->c[0], o[1] - f->c[1], o[2] - f->c[2] };
	float b = dot(oc, d), disc = b * b - dot(oc, oc) + f->rs * f->rs;
	if (disc <= 0.0f)
		return;
	float root = sqrtf(disc);
	struct { float t, p[3]; } hit[2];
	int n = 0;
	for (int i = 0; i < 2; i++) {
		float t = -b + (i ? root : -root), p[3] = { o[0] + t * d[0], o[1] + t * d[1], o[2] + t * d[2] };
		float high = dot(p, f->a);
		if (high < 0.0f)
			continue;
		if (high < 3.6f) {                              /* the rim is scalloped between the ribs */
			float az = atan2f(dot(p, f->e2), dot(p, f->e1)), part = az / TAU * GORES;
			if (high < 3.2f * sinf(3.14159265f * (part - floorf(part))))
				continue;
		}
		hit[n].t = t;
		memcpy(hit[n].p, p, sizeof(p));
		n++;
	}
	/* the water: a level surface inside the bowl */
	float tw = 1e9f, pw[3] = { 0 };
	bool water = false;
	/* it cannot stand higher than the lowest point of the rim: tilted, the bowl holds less (brim full it is just under it, or its waves would be cut) */
	float lowest = -u->r * hypotf(f->e1[1], f->e2[1]);
	float level = LM_MIN(-u->h * (1.0f - u->fill), lowest - 2.0f);
	if (u->bowl && u->fill > 0.01f) {
		float t = 300.0f;
		for (int i = 0; i < 3; i++) {                  /* (the waves move it: a few steps find it) */
			for (int k = 0; k < 3; k++)
				pw[k] = o[k] + t * d[k];
			float wave = 0.9f * sinf(pw[0] * 0.17f + u->t * 3.3f) + 0.7f * sinf(pw[2] * 0.23f - u->t * 4.1f);
			float want = level + u->slosh_x * pw[0] + u->slosh_z * pw[2] + wave * LM_MIN(u->fill * 4.0f, 1.0f);
			t += (want - pw[1]) / d[1];
		}
		for (int k = 0; k < 3; k++)
			pw[k] = o[k] + t * d[k];
		float q[3] = { pw[0] - f->c[0], pw[1] - f->c[1], pw[2] - f->c[2] };
		water = dot(q, q) < f->rs * f->rs && dot(pw, f->a) > -5.0f;
		tw = t;
	}
	static const float light[3] = { -0.45f, 0.72f, -0.53f };
	bool water_done = false;
	for (int i = 0; i <= n; i++) {
		if (water && !water_done && (i == n || tw < hit[i].t)) {
			water_done = true;
			if (!(cat && pw[2] > 2.0f)) {
				float q[3] = { pw[0] - f->c[0], pw[1] - f->c[1], pw[2] - f->c[2] };
				float edge = f->rs - sqrtf(dot(q, q));
				float gl = sinf(pw[0] * 0.21f + pw[2] * 0.13f + u->t * 2.0f) * sinf(pw[2] * 0.29f - u->t * 2.7f);
				uint32_t col = edge < 1.8f ? 0xd6efff : gl > 0.55f ? 0x9fd0f8 : shade(0x3f8fe0, 0.9f + 0.2f * pw[2] / u->r, 0.0f);
				under(acc, col, u->alpha * (edge < 1.8f ? 0.9f : 0.74f));
			}
		}
		if (i == n)
			break;
		const float *p = hit[i].p;
		float nr[3] = { (p[0] - f->c[0]) / f->rs, (p[1] - f->c[1]) / f->rs, (p[2] - f->c[2]) / f->rs };
		bool outer = dot(nr, d) < 0.0f;
		if (cat && !outer)              /* (the inside is the far wall: he is in front of it; the outside is the near one) */
			continue;
		float az = atan2f(dot(p, f->e2), dot(p, f->e1)), part = (az / TAU + 1.0f) * GORES;
		int gore = (int)part % GORES;
		float in = part - floorf(part), from_rib = LM_MIN(in, 1.0f - in) * TAU / GORES * sqrtf(LM_MAX(dot(p, p) - dot(p, f->a) * dot(p, f->a), 0.0f));
		uint32_t col = gore & 1 ? 0xf2e9dc : 0xd63a2f;
		float facing = dot(nr, light) * (outer ? 1.0f : -1.0f);
		float lit = outer ? 0.48f + 0.56f * LM_MAX(facing, 0.0f) : 0.36f + 0.30f * LM_MAX(facing, 0.0f) + 0.10f * LM_CLAMP(dot(p, d) / u->r + 0.5f, 0.0f, 1.0f);
		lit *= 0.93f + 0.07f * sinf(3.14159265f * in);                 /* (each gore bulges between its ribs) */
		float spec = outer ? 0.35f * powf(LM_MAX(facing, 0.0f), 18.0f) : 0.0f;
		uint32_t c = shade(col, lit, spec);
		if (from_rib < 0.7f)
			c = outer ? shade(col, lit * 0.72f, spec) : 0x8a8f96;
		if (!outer && water && dot(p, f->a) > -1.0f && p[1] < level + u->slosh_x * p[0] + u->slosh_z * p[2])
			c = shade(0x4a90dc, 0.7f + 0.4f * lit, 0.0f);
		/* from outside below the waterline the water shows through a little */
		bool wet = u->bowl && outer && u->fill > 0.01f && p[1] < level + u->slosh_x * p[0] + u->slosh_z * p[2];
		if (wet)
			under(acc, 0x4a9be8, u->alpha * 0.28f);
		under(acc, c, u->alpha);
		if (acc[3] > 0.99f)
			break;
	}
}

static void lay(uint32_t *p, const float acc[4])
{
	float a = acc[3];
	if (a <= 0.004f)
		return;
	uint32_t was = *p, o = (uint32_t)LM_MIN(255.0f * a + (float)(was >> 24) * (1.0f - a) + 0.5f, 255.0f) << 24;
	for (int j = 0; j < 3; j++) {
		int shift = 16 - 8 * j;
		o |= (uint32_t)LM_MIN(acc[j] + (float)(was >> shift & 255) * (1.0f - a) + 0.5f, 255.0f) << shift;
	}
	*p = o;
}

/* a round drop of water, `k` of it there */
static void drop(uint32_t *dst, int w, int h, float scale, float x, float y, float r, float k, uint32_t rgb, bool behind)
{
	float cx = x * scale, cy = y * scale, rr = r * scale;
	for (int py = LM_MAX((int)(cy - rr - 1.0f), 0); py <= (int)(cy + rr + 1.0f) && py < h; py++)
		for (int px = LM_MAX((int)(cx - rr - 1.0f), 0); px <= (int)(cx + rr + 1.0f) && px < w; px++) {
			float cov = LM_CLAMP(rr + 0.5f - hypotf((float)px + 0.5f - cx, (float)py + 0.5f - cy), 0.0f, 1.0f) * k;
			uint32_t *p = &dst[(size_t)py * w + px];
			if (cov <= 0.0f || (behind && (*p >> 24) >= 250))
				continue;
			float acc[4] = { 0 };
			under(acc, rgb, cov);
			lay(p, acc);
		}
}

/* Brim full, it runs over all round, more on the side that is low. `behind`: the streams on the far side (before the bowl is drawn over them). */
static void overflow(uint32_t *dst, int w, int h, const struct frame *f, bool behind)
{
	const struct umbrella *u = f->u;
	float over = LM_CLAMP((u->fill - 0.93f) / 0.07f, 0.0f, 1.0f);
	if (!u->bowl || over <= 0.0f)
		return;
	enum { N = 16 };
	for (int i = 0; i < N; i++) {
		float a = TAU * ((float)i + 0.3f) / N, p[3], out[2];
		for (int k = 0; k < 3; k++)
			p[k] = u->r * (cosf(a) * f->e1[k] + sinf(a) * f->e2[k]);
		if ((p[2] > 4.0f) != behind)
			continue;
		out[0] = p[0] / u->r;
		out[1] = p[2] / u->r;
		float low = u->slosh_x * p[0] + u->slosh_z * p[2] - p[1];          /* how far this bit of the rim is under the water */
		float much = over * LM_CLAMP(0.8f + low / (u->r * 0.22f), 0.25f, 1.7f) * (0.8f + 0.2f * sinf(u->t * 5.0f + (float)i * 1.7f));
		for (int step = 0; step < 90; step++) {
			float s = (float)step / 90.0f, q[3] = { p[0] + out[0] * 15.0f * s, p[1] - 125.0f * s * s - 8.0f * s, p[2] + out[1] * 15.0f * s };
			float x, y;
			project(f, q, &x, &y);
			if (y * f->scale >= (float)h)
				break;
			float flow = sinf(s * 46.0f - u->t * 15.0f + (float)i * 2.3f);
			float thick = 1.35f * much * (1.0f - 0.55f * s) * (0.75f + 0.35f * flow);
			if (s > 0.55f && flow < 0.0f)
				continue;               /* (further down it breaks into drops) */
			drop(dst, w, h, f->scale, x + 0.7f * sinf(s * 21.0f - u->t * 9.0f + (float)i), y, thick, 0.42f * u->alpha * (behind ? 0.75f : 1.0f),
			     flow > 0.7f ? 0xd6efff : 0x5aa2e8, behind);
		}
	}
}

void umbrella_draw(uint32_t *dst, int w, int h, int view_w, const struct umbrella *u)
{
	struct frame f = frame_of(u);
	f.scale = (float)w / (float)view_w;
	overflow(dst, w, h, &f, true);
	float reach = u->r + u->h + 4.0f;
	for (int py = LM_MAX((int)((u->cy - reach) * f.scale), 0); py < (int)((u->cy + reach) * f.scale) && py < h; py++)
		for (int px = LM_MAX((int)((u->cx - u->r - 6.0f) * f.scale), 0); px < (int)((u->cx + u->r + 6.0f) * f.scale) && px < w; px++) {
			uint32_t *p = &dst[(size_t)py * w + px];
			bool cat = u->bowl && (*p >> 24) >= 120;
			/* two corners first: where they agree (all of the inside and all of the outside) that is enough, else the other two too */
			float acc[4] = { 0 }, got[4][4] = { { 0 } };
			int n = 0;
			for (; n < 4; n++) {
				static const float at[4][2] = { { 0.25f, 0.25f }, { 0.75f, 0.75f }, { 0.75f, 0.25f }, { 0.25f, 0.75f } };
				sample(&f, ((float)px + at[n][0]) / f.scale, ((float)py + at[n][1]) / f.scale, cat, got[n]);
				if (n == 1 && fabsf(got[0][3] - got[1][3]) < 0.02f && fabsf(got[0][0] - got[1][0]) + fabsf(got[0][1] - got[1][1]) + fabsf(got[0][2] - got[1][2]) < 24.0f) {
					n = 2;
					break;
				}
			}
			for (int k = 0; k < n; k++)
				for (int j = 0; j < 4; j++)
					acc[j] += got[k][j] / (float)n;
			lay(p, acc);
		}
	overflow(dst, w, h, &f, false);
}
