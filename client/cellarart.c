/* cellarart.c - see cellarart.h. */
#include "cellarart.h"

#include <math.h>
#include <pthread.h>

/* ---- the brushes ----------------------------------------------------------------------------------------------------- */

struct canvas {
	uint32_t *px;
	int w, h, stride;
};

static uint32_t tint(uint32_t rgb, float k)
{
	uint32_t out = rgb & 0xff000000u;
	for (int sh = 0; sh < 24; sh += 8) {
		float v = (float)(rgb >> sh & 255) * k;
		out |= (uint32_t)(v > 255.0f ? 255.0f : v < 0.0f ? 0.0f : v) << sh;
	}
	return out;
}

/* A rod from (x0, y0) to (x1, y1) with round ends of radius r0 and r1, lit from the upper left, its rim a little darker.
 * The two points may be the same: a ball. `flat` paints it in one colour. */
static void rod(const struct canvas *c, float x0, float y0, float r0, float x1, float y1, float r1, uint32_t rgb, int flat)
{
	float r = fmaxf(r0, r1), ex = x1 - x0, ey = y1 - y0, len2 = ex * ex + ey * ey;
	int xa = (int)fmaxf(0.0f, floorf(fminf(x0, x1) - r)), xb = (int)fminf((float)c->w, ceilf(fmaxf(x0, x1) + r));
	int ya = (int)fmaxf(0.0f, floorf(fminf(y0, y1) - r)), yb = (int)fminf((float)c->h, ceilf(fmaxf(y0, y1) + r));
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float px = (float)x + 0.5f - x0, py = (float)y + 0.5f - y0;
			float t = len2 > 1e-4f ? (px * ex + py * ey) / len2 : 0.0f;
			t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
			float dx = px - ex * t, dy = py - ey * t, rad = r0 + (r1 - r0) * t, d = hypotf(dx, dy);
			if (d > rad || rad <= 0.0f)
				continue;
			float k = flat ? 1.0f : 1.0f - 0.30f * (dx + dy) / rad - (d > rad * 0.82f ? 0.25f : 0.0f);
			c->px[y * c->stride + x] = tint(rgb, k);
		}
}

static void ball(const struct canvas *c, float x, float y, float r, uint32_t rgb)
{
	rod(c, x, y, r, x, y, r, rgb, 0);
}

static void dot(const struct canvas *c, float x, float y, float r, uint32_t rgb)
{
	rod(c, x, y, r, x, y, r, rgb, 1);
}

static void line(const struct canvas *c, float x0, float y0, float x1, float y1, float r, uint32_t rgb)
{
	rod(c, x0, y0, r, x1, y1, r, rgb, 1);
}

/* ---- the mice -------------------------------------------------------------------------------------------------------- */

#define STEEL 0xff8c939cu
#define IRON 0xff4a4d54u
#define COPPER 0xffc07848u
#define PINK 0xffd08a78u
#define BRASS 0xffd8a838u
#define TOOTH 0xfff0ecdcu
#define EYE 0xfeff3820u

static uint32_t g_art[CL_ART_N][CL_ART_W * CL_ART_H];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void wheel(const struct canvas *c, float x, float y, int turn)
{
	ball(c, x, y, 5.0f, IRON);
	line(c, x - (turn ? 3 : 0), y - (turn ? 0 : 3), x + (turn ? 3 : 0), y + (turn ? 0 : 3), 0.8f, STEEL);
	dot(c, x, y, 1.4f, BRASS);
}

/* the wind-up key on its back: the bow seen wide or edge on, as it turns */
static void winder(const struct canvas *c, float x, float y, int turn)
{
	line(c, x, y, x, y + 8, 1.4f, BRASS);
	if (turn) {
		rod(c, x, y - 5, 2.0f, x, y + 1, 2.0f, BRASS, 0);
	} else {
		ball(c, x - 4.5f, y - 1, 3.8f, BRASS);
		ball(c, x + 4.5f, y - 1, 3.8f, BRASS);
		dot(c, x - 4.5f, y - 1, 1.3f, IRON);
		dot(c, x + 4.5f, y - 1, 1.3f, IRON);
	}
}

static void face_on(const struct canvas *c, int turn, int bite)
{
	float up = bite ? -3.0f : 0.0f;
	winder(c, 32, 11 + up, turn);
	wheel(c, 17, 43, turn);
	wheel(c, 47, 43, !turn);
	ball(c, 17, 17 + up, 9, COPPER);
	ball(c, 47, 17 + up, 9, COPPER);
	dot(c, 17, 17 + up, 5, PINK);
	dot(c, 47, 17 + up, 5, PINK);
	ball(c, 32, 31 + up, 15, STEEL);
	for (int s = -1; s <= 1; s += 2) {                      /* rivets and whiskers of wire */
		dot(c, 32.0f + 12.0f * (float)s, 34 + up, 1.1f, IRON);
		line(c, 32.0f + 5.0f * (float)s, 35 + up, 32.0f + 24.0f * (float)s, 32 + up, 0.5f, 0xffc8ccd4u);
		line(c, 32.0f + 5.0f * (float)s, 37 + up, 32.0f + 23.0f * (float)s, 39 + up, 0.5f, 0xffc8ccd4u);
		dot(c, 32.0f + 6.5f * (float)s, 26 + up, 3.6f, IRON);
		dot(c, 32.0f + 6.5f * (float)s, 26 + up, 2.3f, EYE);
	}
	if (bite) {
		rod(c, 32, 36, 7.0f, 32, 41, 6.0f, 0xff200c0cu, 1);
		for (int s = -1; s <= 1; s++) {
			rod(c, 32.0f + 4.0f * (float)s, 32, 1.8f, 32.0f + 4.0f * (float)s, 37, 0.3f, TOOTH, 1);
			rod(c, 32.0f + 4.0f * (float)s, 46, 1.6f, 32.0f + 4.0f * (float)s, 42, 0.3f, TOOTH, 1);
		}
	} else {
		rod(c, 30.5f, 39, 1.3f, 30.5f, 42, 1.0f, TOOTH, 1);
		rod(c, 33.5f, 39, 1.3f, 33.5f, 42, 1.0f, TOOTH, 1);
	}
	dot(c, 32, 33 + up, 2.6f, PINK);
}

static void side_on(const struct canvas *c, int turn)
{
	/* the tail: a coiled wire */
	line(c, 16, 33, 9, 31 + (turn ? 3 : 0), 1.2f, PINK);
	line(c, 9, 31 + (turn ? 3 : 0), 3, 36 - (turn ? 3 : 0), 1.0f, PINK);
	winder(c, 23, 14, turn);
	rod(c, 22, 32, 11.0f, 38, 33, 10.0f, STEEL, 0);
	rod(c, 38, 33, 10.0f, 56, 37, 3.0f, STEEL, 0);          /* the head, down to the nose */
	line(c, 33, 24, 34, 42, 0.7f, IRON);                    /* the seam of the tin */
	for (int i = 0; i < 3; i++)
		dot(c, 30, 28.0f + 5.0f * (float)i, 0.9f, IRON);
	ball(c, 41, 20, 7.5f, COPPER);
	dot(c, 41, 20, 4.0f, PINK);
	dot(c, 47, 30, 3.0f, IRON);
	dot(c, 47, 30, 1.9f, EYE);
	dot(c, 57, 37, 2.2f, PINK);
	line(c, 53, 37, 62, 32, 0.5f, 0xffc8ccd4u);
	line(c, 53, 39, 62, 42, 0.5f, 0xffc8ccd4u);
	rod(c, 51, 40, 1.2f, 51, 43, 0.6f, TOOTH, 1);
	wheel(c, 20, 43, turn);
	wheel(c, 42, 43, turn);
}

static void from_behind(const struct canvas *c, int turn)
{
	wheel(c, 17, 43, turn);
	wheel(c, 47, 43, !turn);
	ball(c, 18, 18, 8.5f, COPPER);
	ball(c, 46, 18, 8.5f, COPPER);
	ball(c, 32, 31, 15, STEEL);
	line(c, 32, 17, 32, 45, 0.7f, IRON);
	for (int s = -1; s <= 1; s += 2)
		dot(c, 32.0f + 9.0f * (float)s, 33, 1.2f, IRON);
	line(c, 32, 40, 36 + (turn ? 3 : -3), 46, 1.3f, PINK);
	winder(c, 32, 22, turn);
}

/* what is left of one */
static void in_pieces(const struct canvas *c)
{
	rod(c, 20, 43, 5.0f, 34, 42, 6.0f, STEEL, 0);
	rod(c, 34, 42, 6.0f, 41, 45, 2.0f, IRON, 0);
	ball(c, 46, 44, 4.0f, COPPER);
	wheel(c, 12, 44, 1);
	wheel(c, 55, 45, 0);
	for (int i = 0; i < 8; i++) {                           /* a cog */
		float a = (float)i * 0.785f;
		line(c, 27, 38, 27 + cosf(a) * 5.0f, 38 + sinf(a) * 5.0f, 0.9f, BRASS);
	}
	ball(c, 27, 38, 3.2f, BRASS);
	dot(c, 27, 38, 1.1f, IRON);
	line(c, 38, 40, 44, 34, 0.8f, STEEL);                   /* a spring that came out */
	line(c, 44, 34, 40, 33, 0.8f, STEEL);
	line(c, 40, 33, 47, 28, 0.8f, STEEL);
	dot(c, 22, 41, 1.6f, IRON);                             /* its eye is out */
}

static void art_make(void)
{
	for (int i = 0; i < CL_ART_N; i++) {
		const struct canvas c = { g_art[i], CL_ART_W, CL_ART_H, CL_ART_W };
		switch (i) {
		case CL_ART_FRONT: case CL_ART_FRONT2: face_on(&c, i == CL_ART_FRONT2, 0); break;
		case CL_ART_SIDE: case CL_ART_SIDE2: side_on(&c, i == CL_ART_SIDE2); break;
		case CL_ART_BACK: case CL_ART_BACK2: from_behind(&c, i == CL_ART_BACK2); break;
		case CL_ART_BITE: face_on(&c, 0, 1); break;
		case CL_ART_BROKEN: in_pieces(&c); break;
		default:                                            /* the cork, as large as the canvas */
			ball(&c, 32, 24, 23, 0xfeb88a58u);
			dot(&c, 25, 19, 3, 0xfe8a6038u);
			dot(&c, 39, 30, 2.5f, 0xfe8a6038u);
			dot(&c, 36, 15, 2, 0xfe8a6038u);
			break;
		}
	}
}

const uint32_t *cl_art(int what)
{
	pthread_once(&g_once, art_make);
	return g_art[what >= 0 && what < CL_ART_N ? what : 0];
}

/* ---- the popgun ------------------------------------------------------------------------------------------------------ */

#define WOOD 0xff7a4a26u
#define FUR 0xffd88a3cu
#define STRIPE 0xffa8602au
#define PAD 0xffe8b0a0u

void cl_draw_gun(uint32_t *dst, int w, int h, int stride, float bob, float bob_k, float kick, int loading)
{
	const struct canvas c = { dst, w, h, stride };
	float u = (float)h / 600.0f;
	/* (x, y) below: from the middle of the bottom edge, in 600ths of the height, y upwards */
	float ox = (float)w * 0.5f + (40.0f + cosf(bob) * 14.0f * bob_k + 14.0f * kick) * u;
	float oy = (float)h + (-4.0f + fabsf(sinf(bob)) * 12.0f * bob_k + 34.0f * kick) * u;
#define X(x) (ox + (x) * u)
#define Y(y) (oy - (y) * u)
#define ROD(x0, y0, r0, x1, y1, r1, col) rod(&c, X(x0), Y(y0), (r0) * u, X(x1), Y(y1), (r1) * u, col, 0)
	/* the left arm and its paw, under the barrel */
	ROD(-230, -80, 60, -52, 54, 34, FUR);
	ROD(-160, -30, 8, -130, -50, 8, STRIPE);
	ROD(-112, 8, 8, -84, -18, 8, STRIPE);
	/* the stock and the brass barrel, drawn towards the middle of the view */
	ROD(96, -40, 62, 36, 72, 40, WOOD);
	ROD(48, 58, 34, 4, 156, 22, 0xffc89c3cu);
	ROD(7, 82, 6, 69, 90, 6, IRON);                         /* two iron bands */
	ROD(-13, 142, 5, 27, 148, 5, IRON);
	if (!loading) {
		ROD(4, 158, 16, -2, 178, 14, 0xffb88a58u);
	} else {
		ROD(4, 158, 13, 4, 158, 13, 0xff181210u);
	}
	/* the toes over the barrel */
	for (int i = 0; i < 3; i++)
		ROD(-58.0f + 4.0f * (float)i, 36.0f + 30.0f * (float)i, 20, -16.0f + 2.0f * (float)i, 46.0f + 30.0f * (float)i, 15, FUR);
	/* the right paw on the stock */
	ROD(280, -90, 68, 128, 6, 44, FUR);
	ROD(208, -50, 9, 232, -20, 9, STRIPE);
	ROD(164, -26, 9, 186, 8, 9, STRIPE);
	ROD(126, 8, 36, 86, 24, 24, FUR);
	for (int i = 0; i < 3; i++)
		ROD(96.0f - 8.0f * (float)i, 46.0f - 24.0f * (float)i, 15, 64.0f - 6.0f * (float)i, 46.0f - 22.0f * (float)i, 12, FUR);
	ROD(132, 12, 10, 132, 12, 10, PAD);
#undef ROD
#undef X
#undef Y
}
