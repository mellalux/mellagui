/* cellarview.c - see cellarview.h. */
#include "cellarview.h"

#include <math.h>
#include <pthread.h>
#include <stdbool.h>

#define TEX 64                  /* texels along a metre */
#define MIPS 4
#define BAND 16                 /* columns a thread takes at a time */
#define DEPTH 48                /* portals one column may go through */

/* ---- textures -------------------------------------------------------------------------------------------------------- */

static uint32_t g_tex[CL_TEX_N][MIPS][TEX * TEX];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static uint32_t hash(int x, int y, int salt)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + (uint32_t)salt * 2246822519u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return h ^ (h >> 16);
}

/* smooth noise 0 .. 1 that repeats over the texture; `cell` divides TEX */
static float noise(int x, int y, int cell, int salt)
{
	int n = TEX / cell, gx = x / cell, gy = y / cell;
	float fx = (float)(x % cell) / (float)cell, fy = (float)(y % cell) / (float)cell;
	float a = (float)(hash(gx % n, gy % n, salt) & 255), b = (float)(hash((gx + 1) % n, gy % n, salt) & 255);
	float c = (float)(hash(gx % n, (gy + 1) % n, salt) & 255), d = (float)(hash((gx + 1) % n, (gy + 1) % n, salt) & 255);
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	return ((a + (b - a) * fx) * (1.0f - fy) + (c + (d - c) * fx) * fy) / 255.0f;
}

static uint32_t rgb(float r, float g, float b, float k)
{
	int R = (int)(r * k), G = (int)(g * k), B = (int)(b * k);
	R = R < 0 ? 0 : R > 255 ? 255 : R;
	G = G < 0 ? 0 : G > 255 ? 255 : G;
	B = B < 0 ? 0 : B > 255 ? 255 : B;
	return 0xFF000000u | (uint32_t)R << 16 | (uint32_t)G << 8 | (uint32_t)B;
}

static uint32_t texel(int t, int x, int y)                  /* y grows downwards on a wall */
{
	float grain = (float)(hash(x, y, t + 40) & 31) / 31.0f - 0.5f;
	float blot = noise(x, y, 16, t) - 0.5f, fine = noise(x, y, 4, t + 9) - 0.5f;
	float k = 1.0f + grain * 0.16f + blot * 0.30f + fine * 0.18f;
	switch (t) {
	case CL_TEX_BRICK: {
		int row = y / 16, bx = (x + (row & 1) * 16) % TEX;
		if (y % 16 < 2 || bx % 32 < 2)
			return rgb(126, 116, 102, k);
		float v = (float)(hash(bx / 32, row, 3) & 31) / 31.0f;
		return rgb(138 + v * 30, 66 + v * 14, 48 + v * 8, k);
	}
	case CL_TEX_STONE: {
		int row = y / 32, sx = (x + row * 21) % TEX;
		if (y % 32 < 2 || sx < 2)
			return rgb(60, 58, 55, k);
		float v = (float)(hash(sx / 64, row, 5) & 31) / 31.0f;
		return rgb(112 + v * 18, 108 + v * 18, 100 + v * 16, k + blot * 0.25f);
	}
	case CL_TEX_DIRT:
		return rgb(104, 78, 52, k + blot * 0.35f + ((hash(x / 2, y / 2, 11) & 63) == 0 ? 0.45f : 0.0f));
	case CL_TEX_PLANK: {
		int p = x / 16;
		if (x % 16 == 0 || (y + p * 23) % TEX == 0)
			return rgb(52, 34, 20, k);
		float wave = sinf((float)y * 0.19f + noise(x, y, 8, 13) * 7.0f + (float)x * 1.3f);
		return rgb(146, 100, 58, k + wave * 0.08f + (float)(hash(p, 0, 7) & 15) / 60.0f);
	}
	case CL_TEX_BEAM:
		if (x % 32 < 9)
			return rgb(92, 62, 38, k + (x % 32 == 0 || x % 32 == 8 ? -0.4f : 0.0f));
		return rgb(74, 54, 36, k * (y % 16 == 0 ? 0.6f : 0.85f));
	case CL_TEX_COAL: {
		uint32_t h = hash((x + (int)(noise(x, y, 8, 17) * 6)) / 7, (y + (int)(noise(x, y, 8, 19) * 6)) / 7, 15) & 31;
		float v = 18.0f + (float)h;
		return rgb(v, v, v + 4, k + ((hash(x, y, 23) & 127) == 0 ? 2.5f : 0.0f));
	}
	case CL_TEX_METAL: {
		int px = x % 32, py = y % 32;
		if (px == 0 || py == 0)
			return rgb(44, 42, 42, k);
		int ex = px < 16 ? px - 4 : px - 28, ey = py < 16 ? py - 4 : py - 28;
		if (ex * ex + ey * ey <= 4)
			return rgb(176, 150, 118, 1.0f);
		float rust = noise(x, y, 8, 29) * noise(x, y, 32, 31);
		return rgb(106 + rust * 120, 100 + rust * 20, 98 - rust * 40, 1.0f + grain * 0.1f + fine * 0.15f);
	}
	default: {                                              /* a rack of bottles: a wooden lattice, the round ends of the bottles in it */
		int cx = x % 16 - 8, cy = y % 16 - 8, r2 = cx * cx + cy * cy;
		if (x % 16 == 0 || y % 16 == 0 || x % 16 == 15 || y % 16 == 15)
			return rgb(112, 76, 44, k);
		if (r2 <= 4)
			return rgb(150, 40, 46, k);
		if (r2 <= 26)
			return (cx + cy == -4 || cx + cy == -5) && r2 > 9 ? rgb(130, 176, 140, 1.0f) : rgb(28, 70, 46, k);
		return rgb(26, 20, 16, k);
	}
	}
}

static void textures_make(void)
{
	for (int t = 0; t < CL_TEX_N; t++) {
		for (int y = 0; y < TEX; y++)
			for (int x = 0; x < TEX; x++)
				g_tex[t][0][y * TEX + x] = texel(t, x, y);
		for (int m = 1; m < MIPS; m++) {                /* each level: the average of four of the one before */
			int n = TEX >> m;
			for (int y = 0; y < n; y++)
				for (int x = 0; x < n; x++) {
					const uint32_t *a = g_tex[t][m - 1];
					int w = n * 2;
					uint32_t p[4] = { a[2 * y * w + 2 * x], a[2 * y * w + 2 * x + 1], a[(2 * y + 1) * w + 2 * x], a[(2 * y + 1) * w + 2 * x + 1] };
					uint32_t out = 0xFF000000u;
					for (int sh = 0; sh < 24; sh += 8) {
						uint32_t sum = 0;
						for (int i = 0; i < 4; i++)
							sum += p[i] >> sh & 255;
						out |= sum / 4 << sh;
					}
					g_tex[t][m][y * n + x] = out;
				}
		}
	}
}

/* ---- the picture ----------------------------------------------------------------------------------------------------- */

struct frame {
	const struct cl_map *m;
	float x, y, z, fx, fy, focal, horizon;
	int sector;
	uint32_t *dst;
	int w, h, stride, threads;
};

/* the texture at (u, v) metres, `step` = metres between two pixels there, lit for a distance */
static uint32_t shade(int tex, float u, float v, float step, float light, float dist)
{
	int level = 0;
	for (float s = step * TEX; s > 1.5f && level < MIPS - 1; s *= 0.5f)
		level++;
	int n = TEX >> level;
	int tx = (int)((u - floorf(u)) * (float)n) & (n - 1), ty = (int)((v - floorf(v)) * (float)n) & (n - 1);
	uint32_t p = g_tex[tex][level][ty * n + tx];
	float k = light * 1.45f / (1.0f + dist * 0.11f);
	if (k > 1.15f)
		k = 1.15f;
	uint32_t q = (uint32_t)(k * 256.0f);
	uint32_t r = (p >> 16 & 255) * q >> 8, g = (p >> 8 & 255) * q >> 8, b = (p & 255) * q >> 8;
	b = b * 232 >> 8;                                       /* (lamp light: a little warm) */
	return 0xFF000000u | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

/* the first row whose middle is at or below y, kept in [lo, hi] */
static int row(float y, int lo, int hi)
{
	float r = ceilf(y - 0.5f);
	return r <= (float)lo ? lo : r >= (float)hi ? hi : (int)r;
}

/* rows [a, b) of a level floor or ceiling `drop` metres under the eye (negative: over it) */
static void flat(const struct frame *f, int col, int a, int b, float drop, int tex, float light, float dx, float dy)
{
	for (int y = a; y < b; y++) {
		float off = (float)y + 0.5f - f->horizon;
		float t = fabsf(off) < 1e-3f ? 1000.0f : drop * f->focal / off;
		if (t < 0.0f)
			t = 1000.0f;
		f->dst[y * f->stride + col] = shade(tex, f->x + dx * t, f->y + dy * t, t / f->focal, light, t);
	}
}

/* rows [a, b) of an upright face at depth t, u metres along it */
static void upright(const struct frame *f, int col, int a, int b, float t, float u, int tex, float light)
{
	float per = t / f->focal;
	for (int y = a; y < b; y++) {
		float z = f->z - ((float)y + 0.5f - f->horizon) * per;
		f->dst[y * f->stride + col] = shade(tex, u, -z, per, light, t);
	}
}

static void column(const struct frame *f, int col)
{
	float side = ((float)col + 0.5f - (float)f->w * 0.5f) / f->focal;
	float dx = f->fx - f->fy * side, dy = f->fy + f->fx * side;     /* (t along it is the depth, not the length) */
	int top = 0, bot = f->h, at = f->sector;
	float near = 0.0f;
	for (int depth = 0; depth < DEPTH && top < bot; depth++) {
		const struct cl_sector *s = &f->m->s[at];
		int edge = -1;
		float best = 1e9f, along = 0.0f;
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n;
			float ex = s->x[l] - s->x[k], ey = s->y[l] - s->y[k];
			float den = dx * ey - dy * ex;
			if (den * s->turn <= 1e-9f)
				continue;                               /* (the ray does not go OUT through this edge) */
			float ox = s->x[k] - f->x, oy = s->y[k] - f->y;
			float t = (ox * ey - oy * ex) / den, u = (ox * dy - oy * dx) / den;
			if (u < -1e-4f || u > 1.0001f || t < near - 1e-3f || t >= best)
				continue;
			best = t;
			edge = k;
			along = u * hypotf(ex, ey);
		}
		if (edge < 0)
			break;
		float t = best < 0.01f ? 0.01f : best;
		float p = f->focal / t;
		float yc = f->horizon - (s->ceil - f->z) * p, yf = f->horizon - (s->floor - f->z) * p;
		int c = row(yc, top, bot), g = row(yf, c, bot);
		flat(f, col, top, c, f->z - s->ceil, s->ceil_tex, s->light, dx, dy);
		flat(f, col, g, bot, f->z - s->floor, s->floor_tex, s->light * 1.05f, dx, dy);
		top = c;
		bot = g;
		/* walls that face east or west are a little darker than the others, so the corners show */
		int l = (edge + 1) % s->n;
		float ex = s->x[l] - s->x[edge], ey = s->y[l] - s->y[edge];
		float contrast = 1.0f - 0.22f * fabsf(ey) / hypotf(ex, ey);
		int next = s->next[edge];
		if (next < 0) {
			upright(f, col, top, bot, t, along, s->wall, s->light * contrast);
			return;
		}
		const struct cl_sector *o = &f->m->s[next];
		if (o->ceil < s->ceil) {
			int y = row(f->horizon - (o->ceil - f->z) * p, top, bot);
			upright(f, col, top, y, t, along, o->wall, o->light * contrast);
			top = y;
		}
		if (o->floor > s->floor) {
			int y = row(f->horizon - (o->floor - f->z) * p, top, bot);
			upright(f, col, y, bot, t, along, o->wall, o->light * contrast);
			bot = y;
		}
		at = next;
		near = best;
	}
	for (int y = top; y < bot; y++)                         /* (only when something went wrong: never left unpainted) */
		f->dst[y * f->stride + col] = 0xFF000000u;
}

struct job {
	const struct frame *f;
	int index;
};

static void *render_thread(void *arg)
{
	const struct job *j = arg;
	const struct frame *f = j->f;
	for (int x0 = j->index * BAND; x0 < f->w; x0 += f->threads * BAND)
		for (int x = x0; x < x0 + BAND && x < f->w; x++)
			column(f, x);
	return NULL;
}

void cl_render(const struct cl_map *m, const struct cl_camera *c, uint32_t *dst, int width, int height, int stride, int threads)
{
	pthread_once(&g_once, textures_make);
	if (width < 1 || height < 1 || c->sector < 0 || c->sector >= m->n)
		return;
	float focal = (float)height * 0.5f / tanf(CL_FOV_Y * 0.5f);
	threads = threads < 1 ? 1 : threads > 8 ? 8 : threads;
	const struct frame f = { .m = m, .x = c->x, .y = c->y, .z = c->z, .fx = cosf(c->yaw), .fy = sinf(c->yaw), .focal = focal,
	                         .horizon = (float)height * 0.5f + tanf(c->pitch) * focal, .sector = c->sector,
	                         .dst = dst, .w = width, .h = height, .stride = stride, .threads = threads };
	struct job jobs[8];
	pthread_t th[8];
	bool started[8] = { false };
	for (int i = 0; i < threads; i++)
		jobs[i] = (struct job){ &f, i };
	for (int i = 1; i < threads; i++)
		started[i] = pthread_create(&th[i], NULL, render_thread, &jobs[i]) == 0;
	render_thread(&jobs[0]);
	for (int i = 1; i < threads; i++) {
		if (started[i])
			pthread_join(th[i], NULL);
		else
			render_thread(&jobs[i]);
	}
}
