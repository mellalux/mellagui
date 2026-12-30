/* cellarview.c - see cellarview.h. */
#include "cellarview.h"

#include "cellarart.h"

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>

#define TEX 64                  /* texels along a metre */
#define MIPS 4
#define BAND 16                 /* columns a thread takes at a time */
#define DEPTH 192               /* portals one column may go through */

const char *const cl_key_art[CL_KEY_ART_H] = {
	"..+++...........",
	".+###+..........",
	"+#...#+.........",
	"+#...##+++++++++",
	"+#...###########",
	"+#...#+...##.##.",
	".+###+....##.#..",
	"..+++...........",
};

uint32_t cl_key_rgb(int key)
{
	return key == CL_KEY_RED ? 0xe0342cu : 0xe8b436u;
}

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
	case CL_TEX_DOOR:
	case CL_TEX_DOOR_BRASS:
	case CL_TEX_DOOR_RED: {                                 /* boards with two iron bands; a locked one wears its colour round the keyhole */
		int ex = x - 32, ey = y - 36;
		if (t != CL_TEX_DOOR && ex * ex + ey * ey <= 110) {
			if ((ex * ex + (ey + 2) * (ey + 2) <= 9) || (abs(ex) <= 1 && ey >= 0 && ey <= 6))
				return rgb(14, 10, 8, 1.0f);
			return t == CL_TEX_DOOR_BRASS ? rgb(214, 166, 52, k) : rgb(196, 46, 38, k);
		}
		if (y % 32 >= 8 && y % 32 < 14)
			return x % 16 == 7 && y % 32 >= 10 && y % 32 < 12 ? rgb(190, 180, 160, 1.0f) : rgb(62, 58, 56, k);
		if (x % 13 == 0)
			return rgb(46, 30, 18, k);
		return rgb(128, 84, 46, k + sinf((float)y * 0.16f + noise(x, y, 8, 37) * 6.0f) * 0.07f);
	}
	case CL_TEX_BLANKET:                                    /* red wool with a pale stripe */
		return rgb(y % 32 < 4 ? 214 : 158, y % 32 < 4 ? 180 : 44, y % 32 < 4 ? 140 : 42, k);
	case CL_TEX_COVER:                                      /* green cloth, stitched */
		return rgb(58, 104, 82, k + (x % 24 == 0 ? -0.3f : 0.0f) + grain * 0.2f);
	case CL_TEX_LINEN:
		return rgb(216, 212, 200, 1.0f + grain * 0.08f + blot * 0.12f);
	case CL_TEX_BOOKS: {                                    /* three shelves a metre, spines of many colours */
		if (y % 24 < 3 || x % 64 < 2)
			return rgb(70, 46, 28, k);
		int b = x / 5;
		uint32_t h = hash(b, y / 24, 61);
		if (x % 5 == 0 || y % 24 < 4 + (int)(h & 3))
			return rgb(34, 22, 14, 1.0f);
		return rgb(70 + (float)(h >> 3 & 127), 50 + (float)(h >> 10 & 63), 40 + (float)(h >> 16 & 95), 1.0f + grain * 0.1f);
	}
	case CL_TEX_CABINET: {                                  /* panelled doors with brass knobs */
		int px = x % 32, py = y % 64;
		if (px >= 25 && px < 29 && py >= 30 && py < 34)
			return rgb(206, 170, 80, 1.0f);
		return rgb(112, 70, 40, k + (px < 2 || py < 2 ? -0.45f : px == 5 || px == 22 || py == 5 || py == 58 ? -0.2f : 0.0f));
	}
	case CL_TEX_WATER:                                      /* ripples across */
		return rgb(48, 100, 146, 1.0f + sinf((float)y * 0.39f + noise(x, y, 16, 71) * 9.0f) * 0.16f + blot * 0.15f);
	case CL_TEX_ROOF: {                                     /* rows of tiles, every other one set over */
		int row = y / 10, tx = (x + (row & 1) * 6) % TEX;
		if (y % 10 < 2 || tx % 12 < 1)
			return rgb(70, 30, 26, k);
		return rgb(150 + (float)(hash(tx / 12, row, 81) & 31), 64, 48, k);
	}
	case CL_TEX_SILL:                                       /* a pale painted board */
		return rgb(206, 196, 172, k);
	case CL_TEX_RUG: {                                      /* a border round a pattern of lozenges, a metre each */
		int ax = abs(x % 32 - 16), ay = abs(y % 32 - 16);
		if (x < 5 || x > TEX - 6)
			return rgb(214, 180, 110, k);
		return ax + ay < 9 ? rgb(214, 180, 110, k) : ax + ay < 14 ? rgb(46, 62, 110, k) : rgb(146, 42, 40, k);
	}
	case CL_TEX_OVEN: {                                     /* black iron, its door with the fire behind */
		int px = x % 58, py = y % 56;
		if (px > 12 && px < 46 && py > 24 && py < 46) {
			if (px % 8 < 2)
				return rgb(30, 26, 24, k);
			return rgb(255, 130 + (float)(hash(px, py, 91) & 63), 30, 1.2f);
		}
		return rgb(52, 50, 52, k + (py < 4 ? 0.5f : 0.0f));
	}
	case CL_TEX_WHITE:                                      /* porcelain */
		return rgb(226, 230, 232, 1.0f + grain * 0.03f + blot * 0.06f);
	case CL_TEX_BARREL:                                     /* upright staves, two iron hoops */
		if ((y >= 8 && y < 13) || (y >= 48 && y < 53))
			return rgb(66, 62, 60, k);
		if (x % 8 == 0)
			return rgb(56, 34, 18, k);
		return rgb(140, 88, 46, k + (float)(hash(x / 8, 0, 83) & 15) / 50.0f);
	case CL_TEX_HOB: {                                      /* black, a ring every quarter metre */
		int cx = x % 16 - 8, cy = y % 16 - 8, r2 = cx * cx + cy * cy;
		return r2 >= 20 && r2 <= 38 ? rgb(176, 72, 52, 1.0f) : rgb(34, 34, 38, k);
	}
	case CL_TEX_COOKER:                                     /* white enamel: knobs, a rail, the oven's glass */
		if (y >= 10 && y < 15 && x % 12 >= 3 && x % 12 < 8)
			return rgb(40, 40, 44, 1.0f);
		if (y >= 22 && y < 25)
			return rgb(120, 124, 130, k);
		if (y >= 29 && y < 50)
			return rgb(44, 40, 44, 1.0f + (y < 33 ? 0.6f : 0.0f));
		return rgb(218, 220, 222, 1.0f + grain * 0.04f);
	case CL_TEX_GRAVEL: {                                   /* small stones */
		uint32_t h = hash((x + (int)(noise(x, y, 4, 91) * 3)) / 3, (y + (int)(noise(x, y, 4, 93) * 3)) / 3, 95);
		float v = (float)(h & 63);
		return rgb(100 + v, 96 + v, 90 + v, k);
	}
	case CL_TEX_SAND:
		return rgb(196, 170, 118, 1.0f + grain * 0.14f + blot * 0.10f);
	case CL_TEX_GRASS:
		return rgb(72 + fine * 40, 122 + blot * 30, 48, k + ((hash(x, y, 51) & 31) == 0 ? 0.3f : 0.0f));
	case CL_TEX_COBBLE: {
		int row = y / 12, sx = (x + (row & 1) * 8) % TEX;
		if (y % 12 < 2 || sx % 16 < 2)
			return rgb(70, 68, 62, k);
		float v = (float)(hash(sx / 16, row, 53) & 31);
		return rgb(128 + v, 124 + v, 116 + v, k);
	}
	case CL_TEX_PLASTER:
		return rgb(214, 196, 160, 1.0f + grain * 0.06f + blot * 0.08f);
	case CL_TEX_LOGS: {
		float round = sinf(((float)(y % 16) + 0.5f) / 16.0f * 3.14159f);
		return rgb(150, 104, 62, k * (0.45f + 0.65f * round));
	}
	case CL_TEX_FENCE:
		if (x % 16 < 2)
			return rgb(50, 36, 22, k);
		return rgb(156, 116, 72, k + (float)(hash(x / 16, 0, 57) & 15) / 60.0f);
	case CL_TEX_SKY: {                                      /* clouds: how white */
		float c = noise(x, y, 16, 61) * 0.7f + noise(x, y, 8, 63) * 0.3f - 0.45f;
		c = c < 0.0f ? 0.0f : c * 2.2f > 1.0f ? 1.0f : c * 2.2f;
		return rgb(118 + 130 * c, 170 + 80 * c, 232 + 20 * c, 1.0f);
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

/* an open hinged door: from its hinge (x, y) to its free edge (x + ex, y + ey) */
struct leaf {
	const struct cl_sector *door;
	float x, y, ex, ey, light, fog;
	bool edge;                      /* the free edge, its thickness */
};
#define LEAVES 192                      /* (three sides a leaf) */

struct frame {
	const struct cl_map *m;
	float x, y, z, fx, fy, focal, horizon;
	int sector;
	uint32_t *dst;
	int w, h, stride, threads;
	float *depth;                   /* how far each pixel is, or NULL: nothing stands anywhere */
	const struct leaf *leaf;        /* the hinged doors that stand open */
	int leaves;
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

/* far off, all round: mountains with snow on the high ones, and a forest before them. Heights are the tangent of how high one looks. */
static float ridge(float a) { return 0.10f + 0.055f * sinf(3.0f * a + 1.0f) + 0.035f * sinf(7.0f * a) + 0.012f * sinf(23.0f * a + 2.0f); }

static float treetops(float a)
{
	float spike = fabsf(a * 70.0f - floorf(a * 70.0f) - 0.5f);
	return 0.035f + 0.008f * sinf(11.0f * a) + 0.022f * (0.5f - spike) * (1.0f + 0.5f * sinf(37.0f * a));
}

/* rows [a, b) of the sky: it goes by where one looks, not by where one stands */
static void sky(const struct frame *f, int col, int a, int b, float dx, float dy)
{
	float az = atan2f(dy, dx), u = az * (4.0f / (2.0f * (float)M_PI));
	u -= floorf(u);
	float peak = ridge(az), wood = treetops(az);
	for (int y = a; y < b; y++) {
		float up = (f->horizon - (float)y - 0.5f) / f->focal / hypotf(dx, dy), v = 2.0f / (fmaxf(up, 0.0f) + 0.35f);
		int tx = (int)(u * TEX) & (TEX - 1), ty = (int)((v - floorf(v)) * TEX) & (TEX - 1);
		uint32_t c = g_tex[CL_TEX_SKY][0][ty * TEX + tx];
		if (up < wood)
			c = up < wood * 0.45f ? 0xFF1E3A2Au : 0xFF2A4C36u;
		else if (up < peak)
			c = up > 0.135f && up > peak - 0.035f ? 0xFFE4E9F2u : up > peak - 0.012f ? 0xFF8496B4u : 0xFF71849Eu;
		f->dst[y * f->stride + col] = c;
		if (f->depth)
			f->depth[y * f->w + col] = 1e9f;
	}
}

/* rows [a, b) of a level floor or ceiling `drop` metres under the eye (negative: over it) */
static void flat(const struct frame *f, int col, int a, int b, float drop, int tex, float light, float dx, float dy, float fog)
{
	for (int y = a; y < b; y++) {
		float off = (float)y + 0.5f - f->horizon;
		float t = fabsf(off) < 1e-3f ? 1000.0f : drop * f->focal / off;
		if (t < 0.0f)
			t = 1000.0f;
		f->dst[y * f->stride + col] = shade(tex, f->x + dx * t, f->y + dy * t, t / f->focal, light, t * fog);
		if (f->depth)
			f->depth[y * f->w + col] = t;
	}
}

/* a river's or a lake's water, which has banks: not a bathtub's, that stands on a floor */
static bool river(const struct cl_sector *s) { return s->floor_tex == CL_TEX_WATER && s->floor < 0.0f && s->floor > -1.0f; }

static float floor_at(const struct cl_sector *s, float x, float y)
{
	return s->floor + s->slope * (y - s->eave_y) + s->slope_x * (x - s->eave_x);
}

/* rows [a, b) of a roof: a floor that slopes */
static void sloped(const struct frame *f, int col, int a, int b, const struct cl_sector *s, float dx, float dy, float fog)
{
	float high = f->z - floor_at(s, f->x, f->y);
	for (int y = a; y < b; y++) {
		float den = ((float)y + 0.5f - f->horizon) / f->focal + s->slope * dy + s->slope_x * dx;
		float t = fabsf(den) < 1e-5f ? 1000.0f : high / den;
		if (t < 0.0f || t > 1000.0f)
			t = 1000.0f;
		f->dst[y * f->stride + col] = shade(s->floor_tex, f->x + dx * t, f->y + dy * t, t / f->focal, s->light, t * fog);
		if (f->depth)
			f->depth[y * f->w + col] = t;
	}
}

/* rows [a, b) of an upright face at depth t, u metres along it; the texture hangs from the height `base` (a door and a lift carry theirs) */
static void upright(const struct frame *f, int col, int a, int b, float t, float u, int tex, float light, float base, float fog)
{
	float per = t / f->focal;
	for (int y = a; y < b; y++) {
		float z = f->z - ((float)y + 0.5f - f->horizon) * per;
		f->dst[y * f->stride + col] = shade(tex, u, base - z, per, light, t * fog);
		if (f->depth)
			f->depth[y * f->w + col] = t;
	}
}

static void dark(const struct frame *f, int col, int a, int b)
{
	for (int y = a; y < b; y++) {                           /* (only when something went wrong: never left unpainted) */
		f->dst[y * f->stride + col] = 0xFF000000u;
		if (f->depth)
			f->depth[y * f->w + col] = 1e9f;
	}
}

/* a plain colour lit like a face at depth t */
static uint32_t lit(uint32_t rgb, float light, float dist)
{
	float k = light * 1.45f / (1.0f + dist * 0.11f);
	uint32_t q = (uint32_t)((k > 1.15f ? 1.15f : k) * 256.0f);
	uint32_t r = (rgb >> 16 & 255) * q >> 8, g = (rgb >> 8 & 255) * q >> 8, b = (rgb & 255) * q >> 8;
	b = b * 232 >> 8;
	return 0xFF000000u | (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
}

/* the rows [a, b) of a face at depth t that lie between the heights lo and hi, in one colour */
static void strip(const struct frame *f, int col, int a, int b, float t, float lo, float hi, uint32_t rgb)
{
	int from = row(f->horizon - (hi - f->z) * f->focal / t, a, b), to = row(f->horizon - (lo - f->z) * f->focal / t, from, b);
	for (int y = from; y < to; y++) {
		f->dst[y * f->stride + col] = rgb;
		if (f->depth)
			f->depth[y * f->w + col] = t;
	}
}

/* A window in the opening lo .. hi, `len` metres wide, seen at u along it: a frame, bars that part it into panes by its size, and glass. `blind`:
 * nothing is behind it (an attic), the glass is dark. */
static void window_pane(const struct frame *f, int col, int a, int b, float t, float u, float len, float lo, float hi, int wall, bool blind, float light)
{
	uint32_t paint = wall == CL_TEX_LOGS ? 0x6a4224u : wall == CL_TEX_BRICK ? 0xe8e4d8u : 0x3f6e5cu;
	uint32_t frame = lit(paint, light, t), bar = lit(paint, light * 0.8f, t);
	int panes = len < 1.0f ? 1 : len < 1.6f ? 2 : 3;
	float part = len / (float)panes, in = fmodf(u, part), high = hi - lo;
	if (u < 0.08f || u > len - 0.08f) {
		strip(f, col, a, b, t, lo, hi, frame);
		return;
	}
	if (u > part - 0.025f && u < len - part + 0.025f && (in < 0.025f || in > part - 0.025f))
		strip(f, col, a, b, t, lo, hi, bar);
	else {
		int from = row(f->horizon - (hi - f->z) * f->focal / t, a, b), to = row(f->horizon - (lo - f->z) * f->focal / t, from, b);
		for (int y = from; y < to; y++) {
			float z = f->z - ((float)y + 0.5f - f->horizon) * t / f->focal;
			float g = fmodf(u * 0.7f + z + 16.0f, 1.35f);           /* (the light lies across it) */
			uint32_t mix = g < 0.07f ? 110 : g < 0.2f && g > 0.14f ? 80 : blind ? 225 : 46;
			uint32_t to_rgb = blind && g >= 0.2f ? 0x1c2834u : 0xc4e0f4u, c = f->dst[y * f->stride + col];
			uint32_t rb = ((c & 0xff00ffu) * (256 - mix) + (to_rgb & 0xff00ffu) * mix) >> 8;
			uint32_t gg = ((c & 0x00ff00u) * (256 - mix) + (to_rgb & 0x00ff00u) * mix) >> 8;
			f->dst[y * f->stride + col] = 0xFF000000u | (rb & 0xff00ffu) | (gg & 0x00ff00u);
		}
		if (high > 1.1f)
			strip(f, col, a, b, t, lo + high * 0.68f - 0.025f, lo + high * 0.68f + 0.025f, bar);
	}
	strip(f, col, a, b, t, lo, lo + 0.08f, frame);
	strip(f, col, a, b, t, hi - 0.08f, hi, frame);
}

/* is there a room behind a window? */
static bool looks_in(const struct frame *f, const struct cl_sector *w)
{
	for (int k = 0; k < w->n; k++)
		for (int q = 0; q < CL_OVER && w->next[k][q] >= 0; q++) {
			const struct cl_sector *o = &f->m->s[w->next[k][q]];
			if (o->ceil_tex != CL_TEX_SKY && o->floor < w->ceil && o->ceil > w->floor)
				return true;
		}
	return false;
}

/* a door's panels go aside, so its room is as high as when open */
static float top_of(const struct cl_sector *s) { return s->kind == CL_DOOR ? s->high : s->ceil; }

/* What column `col` sees of the sector `at` and beyond, in its rows [top, bot). `near`: how far the ray came in. */
static float door_gap(const struct cl_sector *o)
{
	return o->high > o->low ? fmaxf(0.0f, fminf(1.0f, (o->ceil - o->low) / (o->high - o->low))) : 1.0f;
}

/* A strip of the face of a whole door leaf `len` wide, at `along` it; `base`: the height of its foot. A locked one bears the lock in its
 * middle, a metre up, and a swinging one a knob by its free edge. */
static void leaf_face(const struct frame *f, int col, int a, int b, float t, float along, float len, float base, const struct cl_sector *o, float light,
                      float fog)
{
	int panel = o->key == CL_KEY_BRASS ? CL_TEX_DOOR_BRASS : o->key == CL_KEY_RED ? CL_TEX_DOOR_RED : CL_TEX_DOOR;
	float mid = along - len * 0.5f;
	if (o->key != CL_KEY_NONE && fabsf(mid) < 0.5f) {
		int c = row(f->horizon - (base + 1.0f - f->z) * f->focal / t, a, b);
		upright(f, col, c, b, t, mid + 0.5f, panel, light, base, fog);
		upright(f, col, a, c, t, along, CL_TEX_DOOR, light, base, fog);
	} else {
		upright(f, col, a, b, t, along, CL_TEX_DOOR, light, base, fog);
	}
	if (o->how == CL_DOOR_HINGE) {
		if (along > len - 0.22f && along < len - 0.12f)
			strip(f, col, a, b, t, base + 0.95f, base + 1.08f, lit(0xe0b848u, 1.0f, t * fog));
		if (along < 0.22f)                              /* the hinges */
			for (int i = 0; i < 2; i++)
				strip(f, col, a, b, t, base + 0.3f + 1.2f * (float)i, base + 0.42f + 1.2f * (float)i, lit(0x30343cu, 1.0f, t * fog));
	}
}

/* The shores a column's ray crosses. A river's or a lake's bank is painted as a slope from the land's edge out into the water: painting only, the
 * cat and the map know a flat bed with a step up. */
#define SHORES 12
#define BANK_W 0.8f             /* metres the slope reaches out from the land */
struct shores {
	int n;
	float wet;                      /* the depth at which the ray came into the water it is in, and the lowest row then */
	int wet_bot;
	struct {
		float t0, z0, t1, z1;   /* from depth and height to depth and height */
		int top, bot, land;     /* the rows it may take; the land's texture */
		float light, fog, worn;
	} s[SHORES];
};

static void shore(struct shores *sh, float t0, float z0, float t1, float z1, int top, int bot, const struct cl_sector *land, float fog)
{
	if (sh->n < SHORES && t1 - t0 > 0.02f) {
		int k = sh->n++;
		sh->s[k].t0 = t0, sh->s[k].z0 = z0, sh->s[k].t1 = t1, sh->s[k].z1 = z1;
		sh->s[k].top = top, sh->s[k].bot = bot, sh->s[k].land = land->floor_tex;
		sh->s[k].light = land->light * 1.05f, sh->s[k].fog = fog, sh->s[k].worn = 0;
	}
}

/* how much farther along the ray one is BANK_W away from an edge (den: the ray against the edge, len: the edge's) */
static float bank_run(float den, float len) { return fminf(BANK_W * len / fmaxf(fabsf(den), 1e-6f), 2.5f * BANK_W); }

static uint32_t between(uint32_t a, uint32_t b, float k)
{
	int w = (int)(fmaxf(0.0f, fminf(1.0f, k)) * 256.0f);
	uint32_t rb = ((a & 0xff00ffu) * (256u - (uint32_t)w) + (b & 0xff00ffu) * (uint32_t)w) >> 8;
	uint32_t g = ((a & 0x00ff00u) * (256u - (uint32_t)w) + (b & 0x00ff00u) * (uint32_t)w) >> 8;
	return 0xFF000000u | (rb & 0xff00ffu) | (g & 0x00ff00u);
}

static void banks(const struct frame *f, int col, float dx, float dy, const struct shores *sh)
{
	int by[SHORES];
	for (int i = 0; i < sh->n; i++) {               /* (the farthest first) */
		int k = i;
		while (k > 0 && sh->s[by[k - 1]].t1 < sh->s[i].t1) {
			by[k] = by[k - 1];
			k--;
		}
		by[k] = i;
	}
	for (int q = 0; q < sh->n; q++) {
		int i = by[q];
		float t0 = sh->s[i].t0, z0 = sh->s[i].z0, t1 = sh->s[i].t1, z1 = sh->s[i].z1;
		float rise = (z1 - z0) / (t1 - t0), high = fmaxf(z0, z1), low = fminf(z0, z1);
		bool lip = high - low < 1e-4f;                  /* (the worn edge of the land itself, over a near bank) */
		if (!lip && f->z <= z0 - rise * t0)
			continue;                               /* (a slope that falls away from the eye: it is not seen) */
		float y0 = f->horizon - (z0 - f->z) * f->focal / t0, y1 = f->horizon - (z1 - f->z) * f->focal / t1;
		int a = row(fminf(y0, y1), sh->s[i].top, sh->s[i].bot), b = row(fmaxf(y0, y1), a, sh->s[i].bot);
		for (int y = a; y < b; y++) {
			float den = rise + ((float)y + 0.5f - f->horizon) / f->focal;
			if (fabsf(den) < 1e-5f)
				continue;
			float t = (f->z - z0 + rise * t0) / den;
			if (t < t0 - 0.02f || t > t1 + 0.02f)
				continue;
			float x = f->x + dx * t, wy = f->y + dy * t, z = z0 + rise * (t - t0);
			/* 0 at the water, 1 on the land */
			float up = lip ? 1.0f - 0.6f * sh->s[i].worn * (t - t0) / (t1 - t0) : (z - low) / (high - low);
			/* a ragged line, not a ruled one */
			up += 0.08f * sinf(x * 9.0f + wy * 4.0f) + 0.06f * sinf(wy * 13.0f - x * 5.0f);
			float per = t / f->focal, light = sh->s[i].light, fog = t * sh->s[i].fog;
			uint32_t earth = shade(CL_TEX_DIRT, x, wy, per, light, fog), c;
			if (up > 0.45f)
				c = between(earth, shade(sh->s[i].land, x, wy, per, light, fog), (up - 0.45f) / 0.4f);
			else
				c = between(shade(CL_TEX_WATER, x, wy, per, light, fog), earth, up / 0.4f);
			f->dst[y * f->stride + col] = c;
			if (f->depth)
				f->depth[y * f->w + col] = t;
		}
	}
}

static void look(const struct frame *f, int col, float dx, float dy, int at, float near, int top, int bot, int depth, struct shores *sh)
{
	if (top >= bot)
		return;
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
	if (edge < 0 || depth >= DEPTH) {
		dark(f, col, top, bot);
		return;
	}
	float t = best < 0.01f ? 0.01f : best;
	float p = f->focal / t;
	float hit_x = f->x + dx * best, hit = f->y + dy * best, here = floor_at(s, hit_x, hit);     /* (where the ray leaves, and the floor there) */
	float yc = f->horizon - (top_of(s) - f->z) * p, yf = f->horizon - (here - f->z) * p;
	int c = row(yc, top, bot), g = row(yf, c, bot);
	bool open = s->ceil_tex == CL_TEX_SKY;
	float fog = open ? 0.12f : 1.0f;
	if (open)
		sky(f, col, top, c, dx, dy);
	else
		flat(f, col, top, c, f->z - top_of(s), s->ceil_tex, s->light, dx, dy, fog);
	if (s->slope != 0.0f || s->slope_x != 0.0f)
		sloped(f, col, g, bot, s, dx, dy, fog);
	else
		flat(f, col, g, bot, f->z - s->floor, s->floor_tex, s->light * 1.05f, dx, dy, fog);
	/* walls that face east or west are a little darker than the others, so the corners show */
	int l = (edge + 1) % s->n;
	float ex = s->x[l] - s->x[edge], ey = s->y[l] - s->y[edge];
	float contrast = 1.0f - 0.22f * fabsf(ey) / hypotf(ex, ey);
	/* what is behind the edge, the highest first */
	int list[CL_OVER], n = 0;
	for (int q = 0; q < CL_OVER && s->next[edge][q] >= 0; q++) {
		int i = n++, b = s->next[edge][q];
		while (i > 0 && floor_at(&f->m->s[list[i - 1]], hit_x, hit) < floor_at(&f->m->s[b], hit_x, hit)) {
			list[i] = list[i - 1];
			i--;
		}
		list[i] = b;
	}
	if (!n && open && s->wall == CL_TEX_OPEN) {     /* no wall: the land goes on to the forest */
		int far = row(f->horizon, c, g);
		sky(f, col, c, far, dx, dy);
		flat(f, col, far, g, f->z - s->floor, s->floor_tex, s->light * 1.05f, dx, dy, fog);
		return;
	}
	if (!n) {
		int cap = c;
		if (open) {                                     /* out of doors a wall is a fence: the sky is over it */
			cap = row(f->horizon - (fminf(top_of(s), s->floor + 2.4f) - f->z) * p, c, g);
			sky(f, col, c, cap, dx, dy);
		}
		upright(f, col, cap, g, t, along, s->wall, s->light * contrast, 0, fog);
		return;
	}
	int done = c;                                           /* painted down to this row */
	/* a house seen from outside is lit by its roof all over, not by what stands behind each piece of the wall */
	const struct cl_sector *house = NULL;
	for (int i = 0; open && s->floor_tex != CL_TEX_ROOF && s->floor_tex != CL_TEX_SILL && i < n; i++)
		if (f->m->s[list[i]].ceil_tex == CL_TEX_SKY && f->m->s[list[i]].floor > s->floor + 2.5f)     /* (a roof, sloped or flat) */
			house = &f->m->s[list[i]];
	for (int i = 0; i < n; i++) {
		const struct cl_sector *o = &f->m->s[list[i]];
		int y = row(f->horizon - (fminf(top_of(o), top_of(s)) - f->z) * p, done, g);
		int under = row(f->horizon - (fmaxf(floor_at(o, hit_x, hit), here) - f->z) * p, y, g);
		upright(f, col, done, y, t, along, o->skin ? o->skin - 1 : o->wall, (house ? house->light : o->light) * contrast, 0, fog);
		/* how far along the whole of a door (or window) this column is, and how wide that is: not the edge, which may be a part */
		float wide = hypotf(ex, ey), on = along, knob = along;
		if (o->kind == CL_DOOR || o->floor_tex == CL_TEX_SILL) {
			float ox, oy, ux, uy, hx = f->x + dx * best, hy = f->y + dy * best;
			cl_face(o, s->x[edge], s->y[edge], s->x[l], s->y[l], &ox, &oy, &ux, &uy);
			wide = fmaxf(1e-6f, hypotf(ux, uy));
			on = knob = ((hx - ox) * ux + (hy - oy) * uy) / wide;
			if (cl_hung(o, &ox, &oy, &ux, &uy))     /* (measured from its hinges) */
				knob = ((hx - ox) * ux + (hy - oy) * uy) / fmaxf(1e-6f, hypotf(ux, uy));
		}
		bool shut = false;
		int from = y;                                   /* what is under a risen leaf starts here */
		if (o->kind == CL_DOOR && s->kind != CL_DOOR && o->how == CL_DOOR_HINGE) {
			shut = door_gap(o) <= 0.001f;           /* (an open one swings free: leaves()) */
			if (shut)
				leaf_face(f, col, y, under, t, knob, wide, o->floor, o, o->light * contrast * 1.2f, fog);
		} else if (o->kind == CL_DOOR && s->kind != CL_DOOR && o->how == CL_DOOR_RISE) {
			/* one leaf that goes up into the lintel, iron along its foot and across it */
			if (door_gap(o) < 0.999f) {
				from = row(f->horizon - (o->ceil - f->z) * p, y, under);
				shut = from >= under;
				float base = o->floor + (o->ceil - o->low), lit_ = o->light * contrast * 1.2f;
				leaf_face(f, col, y, from, t, on, wide, base, o, lit_, fog);
				for (int i = 0; i < 3; i++)
					strip(f, col, y, from, t, base + 0.75f * (float)i, base + 0.75f * (float)i + 0.1f, lit(0x3a3e48u, o->light * contrast, t));
			}
		} else if (o->kind == CL_DOOR && s->kind != CL_DOOR) {
			/* two leaves that slide apart, from the middle to the sides */
			float len = wide, mid = on - len * 0.5f;
			float open = o->high > o->low ? (o->ceil - o->low) / (o->high - o->low) : 1.0f;
			float half = fmaxf(0.0f, fminf(1.0f, open)) * len * 0.5f;
			shut = fabsf(mid) >= half;
			if (shut) {
				float at = mid < 0.0f ? mid + half : mid - half;    /* (where on the closed door this strip of a leaf is) */
				int panel = o->key == CL_KEY_BRASS ? CL_TEX_DOOR_BRASS : o->key == CL_KEY_RED ? CL_TEX_DOOR_RED : o->key == CL_KEY_LIFT ? CL_TEX_METAL : CL_TEX_DOOR;
				float glow = o->light * contrast * 1.2f * (fabsf(at) < 0.02f ? 0.3f : 1.0f);    /* (where the leaves meet) */
				int a = y;
				if (o->key != CL_KEY_NONE && o->key != CL_KEY_LIFT && fabsf(at) < 0.5f) {    /* the metre that bears the one lock */
					a = row(f->horizon - (o->floor + 1.0f - f->z) * p, y, under);
					upright(f, col, a, under, t, at + 0.5f, panel, glow, o->floor, fog);
					upright(f, col, y, a, t, at + len * 0.5f, CL_TEX_DOOR, glow, o->floor, fog);
				} else {
					upright(f, col, y, under, t, at + len * 0.5f, o->key == CL_KEY_LIFT ? panel : CL_TEX_DOOR, glow, o->floor, fog);
				}
				if (half < len * 0.5f - 0.001f && fabsf(mid) - half < 0.07f)     /* (the thickness of the edge, as they part) */
					strip(f, col, y, under, t, o->floor, o->high, lit(o->key == CL_KEY_LIFT ? 0x50545cu : 0x4a2e1au, o->light * contrast, t));
			}
		}
		/* into the water from the land: the near bank */
		float wet0 = sh->wet;                   /* (put back after: what is beyond has waters of its own) */
		int wet_bot0 = sh->wet_bot;
		if (!(river(o) && river(s))) {  /* (beyond anything else a water's bank stays above it: not over a bridge in front of the river) */
			sh->wet = best;
			sh->wet_bot = under;
		}
		if (river(o) && s->floor_tex != CL_TEX_WATER && s->floor > o->floor && s->floor - o->floor < 0.6f && i == n - 1) {
			sh->wet = best;
			sh->wet_bot = under;
			shore(sh, t, s->floor, t + bank_run(dx * ey - dy * ex, wide), o->floor, from, under, s, fog);
			/* where that slope is turned from the eye (seen from afar), the land's own edge is worn to earth instead */
			float hidden = (s->floor + (s->floor - o->floor) * t / bank_run(dx * ey - dy * ex, wide) - f->z) * 5.0f;
			int had = sh->n;
			if (hidden > 0.0f)
				shore(sh, fmaxf(near + 0.02f, t - 0.6f * bank_run(dx * ey - dy * ex, wide)), s->floor, t, s->floor, under, bot, s, fog);
			if (sh->n > had)
				sh->s[had].worn = fminf(hidden, 1.0f);
		}
		if (!shut)
			look(f, col, dx, dy, list[i], best, from, under, depth + 1, sh);
		sh->wet = wet0;
		sh->wet_bot = wet_bot0;
		float len = wide, lo = fmaxf(floor_at(o, hit_x, hit), here), hi = fminf(top_of(o), top_of(s));
		if (o->floor_tex == CL_TEX_SILL && s->floor_tex != CL_TEX_SILL)
			window_pane(f, col, y, under, t, on, len, lo, hi, o->wall, !looks_in(f, o), o->light * contrast);
		if (o->kind == CL_DOOR && open && s->kind != CL_DOOR) {     /* the frame of a front door, and a lintel over it */
			if (on < 0.1f || on > len - 0.1f)
				strip(f, col, y, under, t, lo, hi, lit(0x4a2e1au, o->light * contrast, t));
			strip(f, col, done, under, t, hi - 0.06f, hi + 0.14f, lit(0x4a2e1au, o->light * contrast, t));
		}
		if (o->kind == CL_DOOR && o->key == CL_KEY_LIFT && s->kind != CL_DOOR) {     /* a lift: brass round its doors, a lamp over them */
			float at = fabsf(on - len * 0.5f);
			if (at > len * 0.5f - 0.1f)
				strip(f, col, y, under, t, lo, hi, lit(0xd8a840u, 1.0f, t));
			strip(f, col, done, under, t, hi - 0.08f, hi + 0.12f, lit(0xd8a840u, 1.0f, t));
			if (at < 0.14f)                         /* (green: the cabin is here) */
				strip(f, col, done, under, t, hi + 0.14f, hi + 0.32f, o->lift >= 0 && fabsf(f->m->s[o->lift].floor - o->floor) < 0.05f ? 0x40f060u : 0xf04030u);
		}
		done = under;
	}
	const struct cl_sector *o = &f->m->s[list[n - 1]];
	/* (the bank of a river or a lake is earth, not the fence round the yard) */
	bool bank = river(s) && o->floor_tex != CL_TEX_WATER;
	upright(f, col, done, g, t, along, bank ? CL_TEX_DIRT : o->skin ? o->skin - 1 : o->wall, (house ? house->light : o->light) * contrast, o->kind == CL_LIFT ? o->floor : 0, fog);
	/* out of the water onto the land: the far bank */
	if (bank && o->floor > s->floor && o->floor - s->floor < 0.6f)
		shore(sh, fmaxf(fmaxf(sh->wet, 0.05f), t - bank_run(dx * ey - dy * ex, hypotf(ex, ey))), s->floor, t, o->floor, top, sh->wet_bot, o, fog);
	/* a house from outside: a stone footing, a dark board under the roof, a beam between its floors */
	if (house) {
		float eave = floor_at(house, hit_x, hit), light = house->light * contrast;
		strip(f, col, c, g, t, eave - 0.16f, eave, lit(0x4a2e1au, light, t));
		strip(f, col, done, g, t, s->floor, s->floor + 0.3f, lit(0x77736au, light, t));
		strip(f, col, done, g, t, s->floor + 0.3f, s->floor + 0.34f, lit(0x4c4a44u, light, t));
		for (float z = s->floor + 3.0f; z < house->floor - 1.0f; z += 3.0f)     /* (by the height of the eaves) */
			strip(f, col, c, g, t, z - 0.2f, z - 0.04f, lit(0x5a3a22u, light, t));
	}
}

static void column(const struct frame *f, int col)
{
	float side = ((float)col + 0.5f - (float)f->w * 0.5f) / f->focal;
	float dx = f->fx - f->fy * side, dy = f->fy + f->fx * side;     /* (t along it is the depth, not the length) */
	struct shores sh = { .wet_bot = f->h };
	look(f, col, dx, dy, f->sector, 0.0f, 0, f->h, 0, &sh);
	banks(f, col, dx, dy, &sh);
	for (int i = 0; i < f->leaves && f->depth; i++) {
		const struct leaf *l = &f->leaf[i];
		float den = dx * l->ey - dy * l->ex;
		if (fabsf(den) < 1e-9f)
			continue;
		float ox = l->x - f->x, oy = l->y - f->y;
		float d = (ox * l->ey - oy * l->ex) / den, at = (ox * dy - oy * dx) / den;
		if (d < 0.08f || at < 0.0f || at > 1.0f)
			continue;
		const struct cl_sector *o = l->door;
		float p = f->focal / d, len = hypotf(l->ex, l->ey);
		int a = row(f->horizon - (o->high - f->z) * p, 0, f->h), b = row(f->horizon - (o->floor - f->z) * p, a, f->h);
		/* (row by row: only where the leaf is the nearest) */
		for (int y = a, from = -1; y <= b; y++) {
			bool seen = y < b && f->depth[y * f->w + col] >= d;
			if (seen && from < 0)
				from = y;
			if (!seen && from >= 0) {
				if (l->edge) {
					strip(f, col, from, y, d, o->floor, o->high, lit(0x5a3a22u, l->light, d * l->fog));
					for (int r = from; r < y && f->depth; r++)
						f->depth[r * f->w + col] = d;
				} else {
					leaf_face(f, col, from, y, d, at * len, len, o->floor, o, l->light, l->fog);
				}
				from = -1;
			}
		}
	}
}

/* the open hinged doors near the eye, each leaf where cl_leaf has it */
static int leaves_find(const struct cl_map *m, const struct cl_camera *c, struct leaf *out)
{
	int n = 0;
	for (int i = 0; i < m->hinges && n + 3 <= LEAVES; i++) {
		const struct cl_sector *s = &m->s[m->hinge[i]];
		struct leaf l = { .door = s, .light = s->light };
		if (!cl_leaf(s, &l.x, &l.y, &l.ex, &l.ey) || hypotf(l.x - c->x, l.y - c->y) > 40.0f)
			continue;
		const struct cl_sector *room = s->next[s->swing][0] >= 0 ? &m->s[s->next[s->swing][0]] : s;
		l.fog = room->ceil_tex == CL_TEX_SKY ? 0.12f : 1.0f;
		/* the two faces, a thickness apart, and the end that joins them */
		float len = fmaxf(1e-4f, hypotf(l.ex, l.ey)), tx = -l.ey / len * CL_LEAF_THICK, ty = l.ex / len * CL_LEAF_THICK;
		for (int side = -1; side <= 1; side += 2) {
			out[n] = l;
			out[n].x += tx * 0.5f * (float)side, out[n].y += ty * 0.5f * (float)side;
			n++;
		}
		out[n] = l;
		out[n].x += l.ex - tx * 0.5f, out[n].y += l.ey - ty * 0.5f;
		out[n].ex = tx, out[n].ey = ty;
		out[n++].edge = true;
	}
	return n;
}

/* something that stands (or lies, or flies) in a room, always facing the eye */
struct thing {
	float x, y, z;                  /* the middle of its foot */
	float wide, high, depth, light;
	const uint32_t *art;
	int aw, ah;
	bool mirror, flash;
	bool see_through;               /* a ghost */
	float fog;                      /* how fast it gets dim with distance: 1 indoors */
};

#define THINGS (CL_ITEMS + CL_FOES + CL_SHOTS + CL_BURSTS + CL_DECOS + 1)     /* (and the cat) */

/* hidden where the picture has something nearer */
static void thing_draw(const struct frame *f, const struct thing *t)
{
	float side = -(t->x - f->x) * f->fy + (t->y - f->y) * f->fx;
	float per = f->focal / t->depth, wide = t->wide * per, high = t->high * per;
	float x0 = (float)f->w * 0.5f + side * per - wide * 0.5f;
	float y0 = f->horizon - (t->z - f->z) * per - high;
	float k = t->light * 1.45f / (1.0f + t->depth * t->fog * 0.11f);
	k = k > 1.15f ? 1.15f : k < 0.34f ? 0.34f : k;          /* (a mouse in the coal is still seen) */
	uint32_t q = (uint32_t)(k * 256.0f);
	int xa = row(x0, 0, f->w), xb = row(x0 + wide, 0, f->w);
	for (int x = xa; x < xb; x++) {
		int ya = row(y0, 0, f->h), yb = row(y0 + high, ya, f->h);
		int ax = (int)(((float)x + 0.5f - x0) / wide * (float)t->aw);
		ax = ax < 0 ? 0 : ax >= t->aw ? t->aw - 1 : ax;
		if (t->mirror)
			ax = t->aw - 1 - ax;
		for (int y = ya; y < yb; y++) {
			int ay = (int)(((float)y + 0.5f - y0) / high * (float)t->ah);
			uint32_t p = t->art[(ay < 0 ? 0 : ay >= t->ah ? t->ah - 1 : ay) * t->aw + ax];
			if (!p || f->depth[y * f->w + x] < t->depth)
				continue;
			if (p >> 24 == 0xFF) {
				uint32_t out = 0xFF000000u;
				for (int sh = 0; sh < 24; sh += 8) {
					uint32_t v = (p >> sh & 255) * q >> 8;
					if (t->flash)
						v = (v + 3 * 255) / 4;
					out |= (v > 255 ? 255 : v) << sh;
				}
				p = out;
			}
			if (t->see_through) {           /* half of what is behind shows */
				uint32_t under = f->dst[y * f->stride + x];
				p = ((p >> 1) & 0x7f7f7fu) + ((under >> 1) & 0x7f7f7fu);
			}
			f->dst[y * f->stride + x] = p | 0xFF000000u;
		}
	}
}

static void thing_add(const struct frame *f, struct thing *list, int *n, struct thing t)
{
	int at = cl_sector_z(f->m, t.x, t.y, t.z);
	t.depth = (t.x - f->x) * f->fx + (t.y - f->y) * f->fy;
	if (at < 0 || t.depth < 0.15f)
		return;
	t.light = f->m->s[at].light;
	t.fog = f->m->s[at].ceil_tex == CL_TEX_SKY ? 0.12f : 1.0f;
	int i = (*n)++;
	while (i > 0 && list[i - 1].depth < t.depth) {          /* (the far ones first) */
		list[i] = list[i - 1];
		i--;
	}
	list[i] = t;
}

/* which picture of an enemy the eye sees, from where it looks and which way the enemy does */
static struct thing foe_thing(const struct frame *f, const struct cl_foe *o)
{
	static const float wide[CL_F_N] = { 0.76f, 1.15f, 0.82f, 1.0f };
	struct thing t = { .x = o->x, .y = o->y, .z = o->z, .wide = wide[o->type], .high = wide[o->type] * 0.75f, .aw = CL_ART_W, .ah = CL_ART_H,
	                   .flash = o->hurt > 0.0f };
	int step = (int)(o->walk * 9.0f) & 1, what;
	float off = remainderf(o->yaw - atan2f(f->y - o->y, f->x - o->x), 2.0f * (float)M_PI);
	if (o->state == CL_M_BROKEN)
		what = CL_ART_BROKEN;
	else if (o->state == CL_M_BITE || o->state == CL_M_THROW)
		what = CL_ART_BITE;
	else if (fabsf(off) < 0.8f)
		what = CL_ART_FRONT + step;
	else if (fabsf(off) > 2.35f)
		what = CL_ART_BACK + step;
	else {
		what = CL_ART_SIDE + step;
		t.mirror = -cosf(o->yaw) * f->fy + sinf(o->yaw) * f->fx < 0.0f;     /* (it goes to the left of the screen) */
	}
	t.art = cl_foe_art(o->type, what);
	if (o->type == CL_F_GHOST) {            /* it is seen through, and does not quite stand on the floor */
		t.see_through = o->state != CL_M_BROKEN;
		t.z += 0.08f + 0.04f * sinf(o->walk * 4.0f);
	}
	return t;
}

static void things_draw(const struct frame *f, const struct cl_camera *cam)
{
	float t_now = cam->t;
	static uint32_t keys[CL_KEY_RED + 1][CL_KEY_ART_W * CL_KEY_ART_H];
	for (int key = CL_KEY_BRASS; key <= CL_KEY_RED; key++) {
		uint32_t base = cl_key_rgb(key), light = ((base >> 1) & 0x7f7f7fu) + 0x808080u;
		for (int i = 0; i < CL_KEY_ART_W * CL_KEY_ART_H; i++) {
			char c = cl_key_art[i / CL_KEY_ART_W][i % CL_KEY_ART_W];
			keys[key][i] = c == '#' ? 0xFE000000u | base : c == '+' ? 0xFE000000u | light : 0;
		}
	}
	struct thing list[THINGS];
	int n = 0;
	const struct cl_map *m = f->m;
	if (cam->me)
		thing_add(f, list, &n, (struct thing){ .x = cam->me_x, .y = cam->me_y, .z = cam->me_z, .wide = 0.69f, .high = 0.92f, .art = cam->me,
		                                       .aw = CL_CAT_W, .ah = CL_CAT_H });
	for (int i = 0; i < m->items; i++) {
		const struct cl_item *it = &m->item[i];
		int at = cl_sector_z(m, it->x, it->y, it->z);
		if (!it->taken && at >= 0 && it->kind != CL_IT_KEY)
			thing_add(f, list, &n, (struct thing){ .x = it->x, .y = it->y, .z = m->s[at].floor, .wide = 0.5f, .high = 0.375f,
			                                       .art = cl_item_art(it->kind), .aw = CL_ART_W, .ah = CL_ART_H });
		else if (!it->taken && at >= 0)
			thing_add(f, list, &n, (struct thing){ .x = it->x, .y = it->y, .z = m->s[at].floor + 0.19f + sinf(t_now * 2.5f) * 0.05f, .wide = 0.42f,
			                                       .high = 0.42f * CL_KEY_ART_H / CL_KEY_ART_W, .art = keys[it->key], .aw = CL_KEY_ART_W, .ah = CL_KEY_ART_H });
	}
	for (int i = 0; i < m->foes; i++)
		thing_add(f, list, &n, foe_thing(f, &m->foe[i]));
	for (int i = 0; i < m->pals; i++) {
		const struct cl_pal *a = &m->pal[i];
		const struct cl_foe *o = &a->o;
		float seen = a->face - atan2f(f->y - o->y, f->x - o->x);
		if (!a->gone)
			thing_add(f, list, &n, (struct thing){ .x = o->x, .y = o->y, .z = o->z, .wide = 0.63f, .high = 0.84f,
			                                       .art = cl_pal_art(i, seen, sinf(a->gait * 2.0f * (float)M_PI) * a->stride, a->turn, a->blink),
			                                       .aw = CL_PAL_W, .ah = CL_PAL_H });
	}
	for (int i = 0; i < m->decos; i++) {
		const struct cl_deco *d = &m->deco[i];
		static const float wides[CL_DECO_N] = { 2.4f, 2.6f, 1.1f, 0.2f, 0.26f, 0.42f, 1.0f, 0.55f };
		float wide = wides[d->kind], high = wide * CL_DECO_H / CL_DECO_W;
		thing_add(f, list, &n, (struct thing){ .x = d->x, .y = d->y, .z = d->z - (d->kind == CL_DECO_BUSH ? high * 0.08f : 0.0f), .wide = wide,
		                                       .high = high, .art = cl_deco_art(d->kind), .aw = CL_DECO_W, .ah = CL_DECO_H });
	}
	for (int i = 0; i < CL_SHOTS; i++) {
		const struct cl_shot *c = &m->shot[i];
		float size = c->kind == CL_SHOT_CORK ? 0.12f : 0.18f;
		if (c->live && (c->age > 0.02f || c->kind == CL_SHOT_NUT))   /* (not the one still in the muzzle) */
			thing_add(f, list, &n, (struct thing){ .x = c->x, .y = c->y, .z = c->z - size * 0.375f, .wide = size, .high = size * 0.75f,
			                                       .art = cl_shot_art(c->kind), .aw = CL_ART_W, .ah = CL_ART_H });
	}
	for (int i = 0; i < CL_BURSTS; i++) {
		const struct cl_burst *b = &m->burst[i];
		float size = 0.6f + b->age * 6.0f;
		if (b->live)
			thing_add(f, list, &n, (struct thing){ .x = b->x, .y = b->y, .z = b->z - size * 0.375f, .wide = size, .high = size * 0.75f,
			                                       .art = cl_burst_art(), .aw = CL_ART_W, .ah = CL_ART_H });
	}
	for (int i = 0; i < n; i++)
		thing_draw(f, &list[i]);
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
	bool things = m->foes > 0 || m->pals > 0 || c->me;
	for (int i = 0; i < m->items; i++)
		things |= !m->item[i].taken;
	for (int i = 0; i < CL_SHOTS; i++)
		things |= m->shot[i].live;
	for (int i = 0; i < CL_BURSTS; i++)
		things |= m->burst[i].live;
	struct leaf leaf[LEAVES];
	int leaves = leaves_find(m, c, leaf);
	things |= leaves > 0;
	float *depth = things ? malloc((size_t)width * (size_t)height * sizeof *depth) : NULL;
	const struct frame f = { .leaf = leaf, .leaves = leaves, .depth = depth, .m = m, .x = c->x, .y = c->y, .z = c->z, .fx = cosf(c->yaw), .fy = sinf(c->yaw), .focal = focal,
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
	if (depth)
		things_draw(&f, c);
	free(depth);
}
