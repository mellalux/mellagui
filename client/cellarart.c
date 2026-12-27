/* cellarart.c - see cellarart.h. */
#include "cellarart.h"
#include "uikit.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>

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
#define WIRE 0xffc8ccd4u

/* what tells the three enemies apart */
struct skin {
	uint32_t body, ear, inner, eye;
	float ear_r;
	int spikes, helmet;
};

static const struct skin k_skin[CL_F_N] = {
	[CL_F_MOUSE] = { STEEL, COPPER, PINK, 0xfeff3820u, 9.0f, 0, 0 },
	[CL_F_RAT] = { 0xff8a5c40u, 0xff605048u, 0xff9a6a60u, 0xfeffc820u, 6.5f, 1, 0 },
	[CL_F_THROWER] = { 0xff4c7cb8u, 0xffd8b060u, 0xfff0d8a0u, 0xfeff3820u, 8.0f, 0, 1 },
};

static uint32_t g_foe[CL_F_N][CL_ART_N][CL_ART_W * CL_ART_H], g_item[CL_IT_N][CL_ART_W * CL_ART_H], g_shot[3][CL_ART_W * CL_ART_H],
                g_burst[CL_ART_W * CL_ART_H], g_cat[CL_CAT_N][CL_W_N][CL_CAT_W * CL_CAT_H];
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

/* a thimble for a helmet */
static void helmet(const struct canvas *c, float x, float y)
{
	rod(c, x - 4, y, 6.0f, x + 4, y, 6.0f, 0xffc03028u, 0);
	line(c, x - 11, y + 5, x + 11, y + 5, 1.6f, IRON);
}

static void nut(const struct canvas *c, float x, float y, float r)
{
	ball(c, x, y, r, 0xffb0b4bcu);
	dot(c, x, y, r * 0.42f, 0xff20222au);
}

static void face_on(const struct canvas *c, const struct skin *k, int turn, int bite, int throws)
{
	float up = bite ? -3.0f : 0.0f;
	winder(c, 32, 11 + up, turn);
	wheel(c, 17, 43, turn);
	wheel(c, 47, 43, !turn);
	ball(c, 17, 17 + up, k->ear_r, k->ear);
	ball(c, 47, 17 + up, k->ear_r, k->ear);
	dot(c, 17, 17 + up, k->ear_r * 0.55f, k->inner);
	dot(c, 47, 17 + up, k->ear_r * 0.55f, k->inner);
	if (k->spikes)
		for (int i = -2; i <= 2; i++)
			rod(c, 32.0f + 6.0f * (float)i, 20 + up, 3.0f, 32.0f + 8.5f * (float)i, 9 + up + fabsf((float)i) * 2.0f, 0.4f, IRON, 1);
	ball(c, 32, 31 + up, 15, k->body);
	for (int s = -1; s <= 1; s += 2) {                      /* rivets and whiskers of wire */
		dot(c, 32.0f + 12.0f * (float)s, 34 + up, 1.1f, IRON);
		line(c, 32.0f + 5.0f * (float)s, 35 + up, 32.0f + 24.0f * (float)s, 32 + up, 0.5f, WIRE);
		line(c, 32.0f + 5.0f * (float)s, 37 + up, 32.0f + 23.0f * (float)s, 39 + up, 0.5f, WIRE);
		dot(c, 32.0f + 6.5f * (float)s, 26 + up, 3.6f, IRON);
		dot(c, 32.0f + 6.5f * (float)s, 26 + up, 2.3f, k->eye);
	}
	if (bite && !throws) {
		rod(c, 32, 36, 7.0f, 32, 41, 6.0f, 0xff200c0cu, 1);
		for (int s = -1; s <= 1; s++) {
			rod(c, 32.0f + 4.0f * (float)s, 32, 1.8f, 32.0f + 4.0f * (float)s, 37, 0.3f, TOOTH, 1);
			rod(c, 32.0f + 4.0f * (float)s, 46, 1.6f, 32.0f + 4.0f * (float)s, 42, 0.3f, TOOTH, 1);
		}
	} else {
		float l = k->spikes ? 3.0f : 0.0f;
		rod(c, 30.0f, 39, 1.5f, 30.0f, 42 + l, 0.8f, TOOTH, 1);
		rod(c, 34.0f, 39, 1.5f, 34.0f, 42 + l, 0.8f, TOOTH, 1);
	}
	dot(c, 32, 33 + up, 2.6f, PINK);
	if (k->helmet)
		helmet(c, 32, 16 + up);
	if (throws) {                                           /* a paw of wire up, a nut in it */
		line(c, 44, 35, 56, 22, 2.0f, IRON);
		nut(c, 56, 18, 6.0f);
	}
}

static void side_on(const struct canvas *c, const struct skin *k, int turn)
{
	/* the tail: a coiled wire */
	line(c, 16, 33, 9, 31 + (turn ? 3 : 0), 1.2f, PINK);
	line(c, 9, 31 + (turn ? 3 : 0), 3, 36 - (turn ? 3 : 0), 1.0f, PINK);
	winder(c, 23, 14, turn);
	if (k->spikes)
		for (int i = 0; i < 5; i++)
			rod(c, 18.0f + 6.0f * (float)i, 26, 2.8f, 15.0f + 6.0f * (float)i, 16, 0.4f, IRON, 1);
	rod(c, 22, 32, 11.0f, 38, 33, 10.0f, k->body, 0);
	rod(c, 38, 33, 10.0f, 56, 37, 3.0f, k->body, 0);        /* the head, down to the nose */
	line(c, 33, 24, 34, 42, 0.7f, IRON);                    /* the seam of the tin */
	for (int i = 0; i < 3; i++)
		dot(c, 30, 28.0f + 5.0f * (float)i, 0.9f, IRON);
	ball(c, 41, 20, k->ear_r * 0.85f, k->ear);
	dot(c, 41, 20, k->ear_r * 0.45f, k->inner);
	dot(c, 47, 30, 3.0f, IRON);
	dot(c, 47, 30, 1.9f, k->eye);
	dot(c, 57, 37, 2.2f, PINK);
	line(c, 53, 37, 62, 32, 0.5f, WIRE);
	line(c, 53, 39, 62, 42, 0.5f, WIRE);
	rod(c, 51, 40, 1.2f, 51, k->spikes ? 46 : 43, 0.6f, TOOTH, 1);
	if (k->helmet)
		helmet(c, 44, 20);
	wheel(c, 20, 43, turn);
	wheel(c, 42, 43, turn);
}

static void from_behind(const struct canvas *c, const struct skin *k, int turn)
{
	wheel(c, 17, 43, turn);
	wheel(c, 47, 43, !turn);
	ball(c, 18, 18, k->ear_r * 0.95f, k->ear);
	ball(c, 46, 18, k->ear_r * 0.95f, k->ear);
	if (k->spikes)
		for (int i = -2; i <= 2; i++)
			rod(c, 32.0f + 6.0f * (float)i, 20, 3.0f, 32.0f + 8.5f * (float)i, 9 + fabsf((float)i) * 2.0f, 0.4f, IRON, 1);
	ball(c, 32, 31, 15, k->body);
	line(c, 32, 17, 32, 45, 0.7f, IRON);
	for (int s = -1; s <= 1; s += 2)
		dot(c, 32.0f + 9.0f * (float)s, 33, 1.2f, IRON);
	line(c, 32, 40, 36 + (turn ? 3 : -3), 46, 1.3f, PINK);
	winder(c, 32, 22, turn);
	if (k->helmet)
		helmet(c, 32, 15);
}

/* what is left of one */
static void in_pieces(const struct canvas *c, const struct skin *k)
{
	rod(c, 20, 43, 5.0f, 34, 42, 6.0f, k->body, 0);
	rod(c, 34, 42, 6.0f, 41, 45, 2.0f, IRON, 0);
	ball(c, 46, 44, 4.0f, k->ear);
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

/* ---- what lies about and what flies ------------------------------------------------------------------------------------ */

static void item_paint(const struct canvas *c, int kind)
{
	switch (kind) {
	case CL_IT_CHEESE:
		for (int i = 0; i <= 14; i++)                       /* a wedge, row by row */
			line(c, 14.0f + (float)i * 2.2f, 30.0f - (float)i * 0.4f, 50, 30.0f - (float)i * 0.4f, 1.2f, 0xfff0c040u);
		for (int y = 30; y < 45; y += 2)
			line(c, 15, (float)y, 50, (float)y, 1.3f, 0xffd8a020u);
		dot(c, 24, 38, 3.0f, 0xffa87010u);
		dot(c, 40, 35, 2.2f, 0xffa87010u);
		dot(c, 45, 42, 1.8f, 0xffa87010u);
		break;
	case CL_IT_MILK:                                        /* a saucer of it */
		rod(c, 18, 40, 7.0f, 46, 40, 7.0f, 0xff5078c0u, 0);
		rod(c, 17, 36, 4.0f, 47, 36, 4.0f, 0xfefcfaf0u, 1);
		break;
	case CL_IT_CORKS:                                       /* a little sack of them */
		ball(c, 32, 34, 13, 0xff9a7a50u);
		line(c, 24, 22, 40, 22, 2.0f, IRON);
		for (int i = -1; i <= 1; i++)
			rod(c, 32.0f + 7.0f * (float)i, 20, 4.0f, 32.0f + 9.0f * (float)i, 13, 4.0f, 0xffc89868u, 0);
		break;
	case CL_IT_BOTTLES:                                     /* a crate with three */
		for (int i = -1; i <= 1; i++) {
			rod(c, 32.0f + 13.0f * (float)i, 34, 5.0f, 32.0f + 13.0f * (float)i, 22, 5.0f, 0xff2c6840u, 0);
			rod(c, 32.0f + 13.0f * (float)i, 20, 2.0f, 32.0f + 13.0f * (float)i, 12, 2.0f, 0xfed8b040u, 1);
		}
		for (int y = 34; y <= 46; y += 6)
			line(c, 10, (float)y, 54, (float)y, 2.4f, 0xff8a5c30u);
		line(c, 10, 34, 10, 46, 2.4f, 0xff6a4420u);
		line(c, 54, 34, 54, 46, 2.4f, 0xff6a4420u);
		break;
	case CL_IT_DOUBLE:                                      /* the double popgun */
		rod(c, 8, 42, 5.0f, 26, 36, 4.0f, 0xff7a4a26u, 0);
		rod(c, 24, 32, 2.8f, 58, 24, 2.8f, 0xfec89c3cu, 0);
		rod(c, 26, 39, 2.8f, 60, 31, 2.8f, 0xfec89c3cu, 0);
		ball(c, 60, 23, 3.0f, 0xfeb88a58u);
		ball(c, 62, 30, 3.0f, 0xfeb88a58u);
		break;
	case CL_IT_FIZZ:                                        /* the big bottle */
		rod(c, 14, 40, 8.0f, 38, 32, 8.0f, 0xff2c7848u, 0);
		rod(c, 40, 31, 5.0f, 54, 26, 3.5f, 0xfee0b848u, 0);
		rod(c, 20, 37, 7.0f, 30, 34, 7.0f, 0xfef0e8d0u, 0);
		ball(c, 57, 25, 3.5f, 0xffb88a58u);
		break;
	default:
		break;
	}
}

/* Tom from behind: the tail up, a paw with the weapon to the right. (The colours are cl_draw_gun's.) */
static void cat_back(const struct canvas *c, int pose, int weapon)
{
	const uint32_t fur = 0xffd88a3cu, dark = 0xffa8602au, pad = 0xffe8b0a0u, wood = 0xff7a4a26u, brass = 0xffc89c3cu;
	int step = pose == CL_CAT_WALK ? 1 : pose == CL_CAT_WALK2 ? -1 : 0, jump = pose == CL_CAT_JUMP, act = pose == CL_CAT_ACT;
	float up = step ? 1.0f : 0.0f;
	/* the legs */
	for (int s = -1; s <= 1; s += 2) {
		float lift = jump ? 9.0f : s == step ? 6.0f : 0.0f, out = jump ? 5.0f : 0.0f;
		rod(c, 24.0f + 6.0f * (float)s, 43 - up, 5.5f, 24.0f + (8.0f + out) * (float)s, 58 - lift, 3.6f, fur, 0);
		ball(c, 24.0f + (8.5f + out) * (float)s, 60 - lift, 3.8f, 0xfff4e4c8u);
	}
	/* The arms and what they hold are in front of him: painted first, so the back and the head hide them and only what reaches past his side shows.
	 * No claws from behind. In action the right paw reaches further forward, which from here is up and in. */
	rod(c, 17, 30 - up, 4.0f, 12, 38 - up - (jump ? 8.0f : 0.0f), 3.2f, fur, 0);
	float px = act ? 34.0f : 37.0f, py = (act ? 28.0f : 37.0f) - up;
	if (weapon == CL_W_FIZZ) {
		rod(c, px + 1, py + 3, 4.5f, px, py - 9, 4.0f, 0xff2c7848u, 0);
		rod(c, px, py - 9, 2.4f, px - 1, py - 16, 1.8f, 0xffe0b848u, 0);
	} else if (weapon == CL_W_DOUBLE) {
		rod(c, px + 2, py + 5, 3.4f, px + 1, py - 2, 3.0f, wood, 0);
		rod(c, px - 1, py - 2, 1.8f, px - 2, py - 17, 1.6f, brass, 0);
		rod(c, px + 3, py - 2, 1.8f, px + 2, py - 17, 1.6f, brass, 0);
	} else if (weapon == CL_W_POPGUN) {
		rod(c, px + 2, py + 5, 3.2f, px + 1, py - 2, 2.8f, wood, 0);
		rod(c, px + 1, py - 2, 2.4f, px, py - 17, 1.9f, brass, 0);
	}
	rod(c, 31, 30 - up, 4.0f, px, py, 3.4f, fur, 0);
	ball(c, px, py, 3.6f, fur);
	/* the back, the head */
	rod(c, 24, 29 - up, 9.0f, 24, 43 - up, 10.5f, fur, 0);
	for (int i = 0; i < 3; i++) {
		line(c, 18, 29 + (float)i * 5.0f - up, 23, 31 + (float)i * 5.0f - up, 1.0f, dark);
		line(c, 30, 29 + (float)i * 5.0f - up, 25, 31 + (float)i * 5.0f - up, 1.0f, dark);
	}
	for (int s = -1; s <= 1; s += 2) {
		rod(c, 24.0f + 7.0f * (float)s, 12 - up, 4.6f, 24.0f + 10.0f * (float)s, 3 - up, 0.6f, fur, 0);
		line(c, 24.0f + 7.6f * (float)s, 11 - up, 24.0f + 9.0f * (float)s, 6 - up, 1.0f, pad);
		line(c, 24.0f + 9.0f * (float)s, 20 - up, 24.0f + 14.0f * (float)s, 19 - up, 0.4f, 0xffd8c0a0u);
	}
	ball(c, 24, 17 - up, 10.5f, fur);
	for (int i = -1; i <= 1; i++)
		line(c, 24.0f + 4.0f * (float)i, 8 - up, 24.0f + 3.0f * (float)i, 15 - up, 1.0f, dark);
	/* the collar */
	line(c, 18, 27 - up, 30, 27 - up, 1.2f, 0xffc03028u);
	/* the tail: from the rump down between his legs, ringed, its end swaying as he walks (higher up it would pass for a third arm) */
	float sway = 3.0f * (float)step, x = 24.0f, y = 44.0f - up;
	for (int i = 1; i <= 8; i++) {
		float t = (float)i / 8.0f, nx = 24.0f + (7.0f + sway) * t * t, ny = 44.0f - up + 15.0f * t - (jump ? 5.0f * t * t : 0.0f);
		rod(c, x, y, 2.7f - 0.08f * (float)(i - 1), nx, ny, 2.7f - 0.08f * (float)i, i == 4 || i == 6 || i == 8 ? dark : fur, 0);
		x = nx;
		y = ny;
	}
}

static void art_make(void)
{
	for (int p = 0; p < CL_CAT_N; p++)
		for (int w = 0; w < CL_W_N; w++) {
			const struct canvas c = { g_cat[p][w], CL_CAT_W, CL_CAT_H, CL_CAT_W };
			cat_back(&c, p, w);
		}
	for (int t = 0; t < CL_F_N; t++)
		for (int i = 0; i < CL_ART_N; i++) {
			const struct canvas c = { g_foe[t][i], CL_ART_W, CL_ART_H, CL_ART_W };
			const struct skin *k = &k_skin[t];
			switch (i) {
			case CL_ART_FRONT: case CL_ART_FRONT2: face_on(&c, k, i == CL_ART_FRONT2, 0, 0); break;
			case CL_ART_SIDE: case CL_ART_SIDE2: side_on(&c, k, i == CL_ART_SIDE2); break;
			case CL_ART_BACK: case CL_ART_BACK2: from_behind(&c, k, i == CL_ART_BACK2); break;
			case CL_ART_BITE: face_on(&c, k, 0, 1, t == CL_F_THROWER); break;
			default: in_pieces(&c, k); break;
			}
		}
	for (int i = 0; i < CL_IT_N; i++) {
		const struct canvas c = { g_item[i], CL_ART_W, CL_ART_H, CL_ART_W };
		item_paint(&c, i);
	}
	for (int i = 0; i < 3; i++) {
		const struct canvas c = { g_shot[i], CL_ART_W, CL_ART_H, CL_ART_W };
		if (i == CL_SHOT_NUT) {
			nut(&c, 32, 24, 23);
		} else {
			ball(&c, 32, 24, 23, i == CL_SHOT_FIZZ ? 0xfee0b848u : 0xfeb88a58u);
			dot(&c, 25, 19, 3, 0xfe8a6038u);
			dot(&c, 39, 30, 2.5f, 0xfe8a6038u);
			dot(&c, 36, 15, 2, 0xfe8a6038u);
		}
	}
	const struct canvas b = { g_burst, CL_ART_W, CL_ART_H, CL_ART_W };      /* foam */
	for (int i = 0; i < 26; i++) {
		float a = (float)i * 2.4f, r = 4.0f + (float)(i * 7 % 17);
		dot(&b, 32 + cosf(a) * r * 1.25f, 24 + sinf(a) * r, 3.0f + (float)(i % 4), i % 3 ? 0xfefff0c0u : 0xfeffb030u);
	}
}

const uint32_t *cl_foe_art(int type, int pose)
{
	pthread_once(&g_once, art_make);
	return g_foe[type >= 0 && type < CL_F_N ? type : 0][pose >= 0 && pose < CL_ART_N ? pose : 0];
}

const uint32_t *cl_cat_art(int pose, int weapon)
{
	pthread_once(&g_once, art_make);
	return g_cat[pose >= 0 && pose < CL_CAT_N ? pose : 0][weapon >= 0 && weapon < CL_W_N ? weapon : 0];
}

const uint32_t *cl_item_art(int kind)
{
	pthread_once(&g_once, art_make);
	return g_item[kind >= 0 && kind < CL_IT_N ? kind : 0];
}

const uint32_t *cl_shot_art(int kind)
{
	pthread_once(&g_once, art_make);
	return g_shot[kind >= 0 && kind < 3 ? kind : 0];
}

const uint32_t *cl_burst_art(void)
{
	pthread_once(&g_once, art_make);
	return g_burst;
}

/* ---- the paws -------------------------------------------------------------------------------------------------------- */

#define WOOD 0xff7a4a26u
#define FUR 0xffd88a3cu
#define STRIPE 0xffa8602au
#define PAD 0xffe8b0a0u
#define CREAM 0xfff2e2c6u

/* A paw is a few round-ended limbs run together and painted as one furry body. Its coordinates are cl_draw_gun's: 600ths of the picture's height from
 * the middle of the bottom edge, y upwards. */
struct limb {
	float x0, y0, r0, x1, y1, r1;
	int toe;                /* between two toes there is a furrow */
	int sock;               /* cream fur */
	int stripes;            /* tabby rings */
};

static float hash2(int x, int y)
{
	uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
	h = (h ^ (h >> 13)) * 1274126177u;
	return (float)((h ^ (h >> 16)) & 1023u) / 1023.0f;
}

static float noise2(float x, float y)
{
	int ix = (int)floorf(x), iy = (int)floorf(y);
	float fx = x - (float)ix, fy = y - (float)iy;
	fx = fx * fx * (3.0f - 2.0f * fx);
	fy = fy * fy * (3.0f - 2.0f * fy);
	float a = hash2(ix, iy) + (hash2(ix + 1, iy) - hash2(ix, iy)) * fx;
	float b = hash2(ix, iy + 1) + (hash2(ix + 1, iy + 1) - hash2(ix, iy + 1)) * fx;
	return a + (b - a) * fy;
}

static float unit(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static uint32_t mix(uint32_t a, uint32_t b, float t)
{
	uint32_t out = 0xff000000u;
	for (int sh = 0; sh < 24; sh += 8) {
		float va = (float)(a >> sh & 255), vb = (float)(b >> sh & 255);
		out |= (uint32_t)(va + (vb - va) * t + 0.5f) << sh;
	}
	return out;
}

static void fur_paint(const struct canvas *c, float ox, float oy, float u, const struct limb *l, int n)
{
	float xa = 1e9f, xb = -1e9f, ya = 1e9f, yb = -1e9f;
	for (int i = 0; i < n; i++) {
		float r = fmaxf(l[i].r0, l[i].r1) + 6.0f;
		xa = fminf(xa, fminf(l[i].x0, l[i].x1) - r);
		xb = fmaxf(xb, fmaxf(l[i].x0, l[i].x1) + r);
		ya = fminf(ya, fminf(l[i].y0, l[i].y1) - r);
		yb = fmaxf(yb, fmaxf(l[i].y0, l[i].y1) + r);
	}
	int x0 = (int)fmaxf(0.0f, ox + xa * u), x1 = (int)fminf((float)c->w, ox + xb * u + 1.0f);
	int y0 = (int)fmaxf(0.0f, oy - yb * u), y1 = (int)fminf((float)c->h, oy - ya * u + 1.0f);
	for (int py = y0; py < y1; py++)
		for (int px = x0; px < x1; px++) {
			float x = ((float)px + 0.5f - ox) / u, y = (oy - (float)py - 0.5f) / u;
			float dist = 1e9f, toe1 = 1e9f, toe2 = 1e9f, best = 1e9f;
			float nx = 0, ny = 0, nz = 0, sum = 0, sock = 0, along = 0, across = 0;
			int near = 0;
			for (int i = 0; i < n; i++) {
				const struct limb *m = &l[i];
				float ex = m->x1 - m->x0, ey = m->y1 - m->y0, len2 = ex * ex + ey * ey;
				float t = len2 > 1e-4f ? unit(((x - m->x0) * ex + (y - m->y0) * ey) / len2) : 0.0f;
				float dx = x - m->x0 - ex * t, dy = y - m->y0 - ey * t, r = m->r0 + (m->r1 - m->r0) * t, h = hypotf(dx, dy), d = h - r;
				if (d > 24.0f)
					continue;
				float q = fminf(1.0f, h / r), w = expf(-fmaxf(d, -30.0f) / 4.0f), inv = h > 1e-3f ? q / h : 0.0f;
				nx += w * dx * inv;
				ny += w * dy * inv;
				nz += w * sqrtf(fmaxf(0.0f, 1.0f - q * q));
				sock += w * (float)m->sock;
				sum += w;
				/* a smooth union: the limbs grow into each other */
				float k = unit(0.5f + (dist - d) / 16.0f);
				dist = dist > 1e8f ? d : dist + (d - dist) * k - 8.0f * k * (1.0f - k);
				if (d < best) {
					float len = sqrtf(len2);
					best = d;
					near = i;
					along = t * len;
					across = len > 1e-3f ? (dx * ey - dy * ex) / (len * r) : dx / r;
				}
				if (m->toe) {
					if (d < toe1) {
						toe2 = toe1;
						toe1 = d;
					} else if (d < toe2)
						toe2 = d;
				}
			}
			if (sum <= 0.0f)
				continue;
			/* strands along the limb: long one way, fine the other; they also fray the outline */
			const struct limb *m = &l[near];
			float ax = m->x1 - m->x0, ay = m->y1 - m->y0, al = hypotf(ax, ay);
			ax = al > 1e-3f ? ax / al : 0.0f;
			ay = al > 1e-3f ? ay / al : 1.0f;
			float rx = x - m->x0, ry = y - m->y0, s_along = rx * ax + ry * ay, s_across = rx * ay - ry * ax;
			float strand = noise2(s_across / 3.0f + 40.0f * (float)near, s_along / 9.0f), grain = noise2(x / 2.4f, y / 2.4f);
			dist += (strand - 0.5f) * 4.5f;
			float cover = unit(0.5f - dist * u);
			if (cover <= 0.0f)
				continue;
			float nl = sqrtf(nx * nx + ny * ny + nz * nz);
			float light = nl > 1e-4f ? (nx * -0.45f + ny * 0.55f + nz * 0.70f) / nl : 0.7f;
			uint32_t col = FUR;
			if (m->stripes) {
				float wave = sinf(along / 13.0f + across * across * 2.2f + noise2(across * 3.0f, along / 20.0f) * 1.6f);
				col = mix(col, STRIPE, unit((wave - 0.35f) * 3.0f) * unit((1.0f - fabsf(across)) * 2.5f));
			}
			col = mix(col, CREAM, unit((sock / sum - 0.62f) * 3.0f + (strand - 0.5f) * 0.9f));
			float k = 0.50f + 0.62f * fmaxf(0.0f, light) + (strand - 0.5f) * 0.20f + (grain - 0.5f) * 0.10f;
			k -= 0.18f * unit((dist + 7.0f) / 7.0f);                     /* (the rim) */
			if (toe2 < 7.0f)                                             /* the furrow between two toes */
				k -= 0.50f * unit(1.0f - (toe2 - toe1) / 7.0f);
			col = tint(col, k);
			uint32_t *out = &c->px[py * c->stride + px];
			*out = cover >= 1.0f ? col : mix(*out, col, cover);
		}
}

/* a claw: from (x, y) out along (dx, dy), bending towards `hook`, thinning to a point */
static void claw(const struct canvas *c, float ox, float oy, float u, float x, float y, float dx, float dy, float hook, float len)
{
	float px = x, py = y, a = atan2f(dy, dx);
	for (int i = 0; i < 5; i++) {
		float nx = px + cosf(a) * len / 5.0f, ny = py + sinf(a) * len / 5.0f;
		float r0 = 6.5f * (1.0f - (float)i / 5.2f), r1 = 6.5f * (1.0f - (float)(i + 1) / 5.2f);
		rod(c, ox + px * u, oy - py * u, r0 * u, ox + nx * u, oy - ny * u, r1 * u, i < 1 ? 0xffc8a898u : 0xfff2eee2u, 0);
		px = nx;
		py = ny;
		a += hook / 5.0f;
	}
}

/* A whole fore paw seen from above: the arm from (ex, ey) to the wrist (wx, wy), the paw and its four toes on from there. `out`: the claws. */
static void paw(const struct canvas *c, float ox, float oy, float u, float ex, float ey, float wx, float wy, int out)
{
	float ax = wx - ex, ay = wy - ey, al = hypotf(ax, ay);
	ax /= al;
	ay /= al;
	float px = ay, py = -ax;                                             /* across, to the right of the way it points */
#define AT(f, s) wx + ax * (f) + px * (s), wy + ay * (f) + py * (s)
	struct limb l[8] = {
		{ ex, ey, 74, wx, wy, 43, 0, 0, 1 },
		{ AT(-8, 0), 44, AT(40, 0), 56, 0, 0, 0 },
		{ AT(20, -30), 30, AT(42, 30), 30, 0, 1, 0 },
	};
	static const float side[4] = { -52, -19, 19, 52 }, reach[4] = { 80, 100, 102, 84 };
	for (int i = 0; i < 4; i++)
		l[3 + i] = (struct limb){ AT(46, side[i] * 0.70f), 18, AT(reach[i], side[i]), 19, 1, 1, 0 };
	if (out)
		for (int i = 0; i < 4; i++) {
			float tx = wx + ax * (reach[i] + 11.0f) + px * side[i] * 1.03f, ty = wy + ay * (reach[i] + 11.0f) + py * side[i] * 1.03f;
			claw(c, ox, oy, u, tx, ty, ax + px * side[i] / 300.0f, ay + py * side[i] / 300.0f, ax > 0.0f ? -0.7f : 0.7f, 32.0f);
		}
	fur_paint(c, ox, oy, u, l, 7);
#undef AT
}

/* ---- the popgun ------------------------------------------------------------------------------------------------------ */

void cl_draw_gun(uint32_t *dst, int w, int h, int stride, int weapon, float bob, float bob_k, float kick, int loading)
{
	const struct canvas c = { dst, w, h, stride };
	float u = (float)h / 600.0f;
	/* (x, y) below: from the middle of the bottom edge, in 600ths of the height, y upwards */
	float side = weapon == CL_W_CLAWS ? 0.0f : 40.0f;
	float ox = (float)w * 0.5f + (side + cosf(bob) * 14.0f * bob_k + 14.0f * (weapon == CL_W_CLAWS ? 0.0f : kick)) * u;
	float oy = (float)h + (-4.0f + fabsf(sinf(bob)) * 12.0f * bob_k + (weapon == CL_W_CLAWS ? 0.0f : 34.0f * kick)) * u;
#define X(x) (ox + (x) * u)
#define Y(y) (oy - (y) * u)
#define ROD(x0, y0, r0, x1, y1, r1, col) rod(&c, X(x0), Y(y0), (r0) * u, X(x1), Y(y1), (r1) * u, col, 0)
	if (weapon == CL_W_CLAWS) {
		/* two paws, the claws out; a swipe brings the right one across the middle */
		for (int s = -1; s <= 1; s += 2) {
			float k = s > 0 ? kick : 0.0f, dx = (float)s * 208.0f - k * 210.0f, dy = 40.0f + k * 110.0f;
			paw(&c, ox, oy, u, dx + (float)s * 112.0f, -130.0f + dy * 0.3f, dx, dy, 1);
		}
		return;
	}
	/* the left arm, under the barrel */
	static const struct limb left[] = {
		{ -268, -112, 70, -96, 4, 40, 0, 0, 1 },
		{ -100, 2, 40, -48, 52, 37, 0, 0, 0 },
	};
	fur_paint(&c, ox, oy, u, left, 2);
	if (weapon == CL_W_FIZZ) {
		ROD(96, -40, 74, 36, 80, 56, 0xff2c7848u);          /* the bottle, its neck to the front */
		ROD(64, 24, 62, 46, 60, 58, 0xfff0e8d0u);
		ROD(34, 90, 40, 8, 150, 22, 0xff2c7848u);
		ROD(14, 136, 25, 4, 160, 20, 0xffe0b848u);
		if (!loading) {
			ROD(3, 166, 20, -2, 186, 18, 0xffb88a58u);
		} else {
			ROD(3, 164, 13, 3, 164, 13, 0xff101c14u);
		}
	} else if (weapon == CL_W_DOUBLE) {
		ROD(96, -40, 68, 36, 72, 48, WOOD);
		for (int s = -1; s <= 1; s += 2) {
			float o = (float)s * 22.0f;
			ROD(48 + o, 58, 24, 4 + o * 0.7f, 166, 17, 0xffc89c3cu);
			if (!loading) {
				ROD(4 + o * 0.7f, 168, 12, -1 + o * 0.7f, 186, 11, 0xffb88a58u);
			} else {
				ROD(4 + o * 0.7f, 168, 10, 4 + o * 0.7f, 168, 10, 0xff181210u);
			}
		}
		ROD(-12, 110, 8, 58, 112, 8, IRON);
	} else {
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
	}
	/* the left toes curl over the barrel */
	static const struct limb grip_l[] = {
		{ -60, 32, 26, -40, 52, 24, 0, 0, 0 },
		{ -48, 34, 17, 4, 42, 15, 1, 1, 0 },
		{ -52, 60, 18, 2, 72, 15, 1, 1, 0 },
		{ -50, 86, 17, -2, 101, 14, 1, 1, 0 },
		{ -46, 111, 14, -12, 126, 12, 1, 1, 0 },
	};
	fur_paint(&c, ox, oy, u, grip_l, 5);
	/* the right paw on the stock */
	static const struct limb right[] = {
		{ 318, -124, 78, 156, -8, 42, 0, 0, 1 },
		{ 160, -6, 43, 108, 26, 37, 0, 0, 0 },
		{ 110, 46, 17, 58, 52, 14, 1, 1, 0 },
		{ 106, 20, 18, 50, 24, 15, 1, 1, 0 },
		{ 108, -6, 17, 58, -6, 14, 1, 1, 0 },
	};
	fur_paint(&c, ox, oy, u, right, 5);
#undef ROD
#undef X
#undef Y
}

/* ---- the face --------------------------------------------------------------------------------------------------------- */

void cl_draw_face(uint32_t *dst, int w, int h, int stride, int x, int y, int size, int face)
{
	const struct canvas c = { dst, w, h, stride };
	float u = (float)size / 64.0f;
#define X(v) ((float)x + (v) * u)
#define Y(v) ((float)y + (v) * u)
#define ROD(x0, y0, r0, x1, y1, r1, col, flat) rod(&c, X(x0), Y(y0), (r0) * u, X(x1), Y(y1), (r1) * u, col, flat)
	for (int s = -1; s <= 1; s += 2) {
		ROD(32 + s * 19, 24, 9, 32 + s * 24, 5, 1, FUR, 0);          /* the ears */
		ROD(32 + s * 19, 21, 4, 32 + s * 22, 11, 1, PAD, 1);
	}
	ROD(30, 36, 25, 34, 36, 25, FUR, 0);
	for (int i = -1; i <= 1; i++)
		ROD(32 + i * 7, 13, 2, 32 + i * 5, 21, 1.2f, STRIPE, 1);
	ROD(27, 46, 9, 37, 46, 9, 0xfff4e4c8u, 1);                       /* the muzzle */
	for (int s = -1; s <= 1; s += 2) {
		float ex = 32.0f + 11.0f * (float)s;
		if (face == CL_FACE_DOWN) {                                  /* crosses */
			ROD(ex - 4, 28, 1.5f, ex + 4, 36, 1.5f, 0xff201410u, 1);
			ROD(ex - 4, 36, 1.5f, ex + 4, 28, 1.5f, 0xff201410u, 1);
		} else if (face == CL_FACE_HIT) {                            /* screwed up */
			ROD(ex - (float)s * 5.0f, 32, 1.8f, ex + (float)s * 4.0f, 28, 1.8f, 0xff201410u, 1);
			ROD(ex - (float)s * 5.0f, 32, 1.8f, ex + (float)s * 4.0f, 36, 1.8f, 0xff201410u, 1);
		} else {
			ROD(ex, 32, 6, ex, 32, 6, 0xffd8f070u, 1);
			ROD(ex, 30, face == CL_FACE_FINE ? 1.8f : 3.5f, ex, 34, face == CL_FACE_FINE ? 1.8f : 3.5f, 0xff141008u, 1);
			if (face == CL_FACE_WORRIED)
				ROD(ex - 6, 24 + s * -2.0f, 1.5f, ex + 6, 24 + s * 2.0f, 1.5f, STRIPE, 1);
		}
		for (int i = 0; i < 2; i++)
			ROD(32 + s * 8, 45 + i * 3, 0.6f, 32 + s * 30, 41 + i * 8, 0.6f, 0xfff4f0e4u, 1);
	}
	ROD(30, 41, 2.2f, 34, 41, 2.2f, 0xffc06868u, 1);
	if (face == CL_FACE_FINE) {
		ROD(32, 44, 1, 27, 50, 1, 0xff4a2410u, 1);
		ROD(32, 44, 1, 37, 50, 1, 0xff4a2410u, 1);
	} else {
		ROD(28, 52, 1.2f, 32, 49, 1.2f, 0xff4a2410u, 1);
		ROD(32, 49, 1.2f, 36, 52, 1.2f, 0xff4a2410u, 1);
	}
#undef ROD
#undef X
#undef Y
}

/* ---- the editor's icons ---------------------------------------------------------------------------------------------- */

#define ICON_SS 3               /* painted this much larger, then averaged down */

/* what is painted of a CL_ART_W x CL_ART_H picture, as large as fits an s x s square, over what is there */
static void sprite(const struct canvas *c, const uint32_t *art, int s)
{
	int x0 = CL_ART_W, y0 = CL_ART_H, x1 = 0, y1 = 0;
	for (int i = 0; i < CL_ART_W * CL_ART_H; i++)
		if (art[i]) {
			x0 = LM_MIN(x0, i % CL_ART_W);
			x1 = LM_MAX(x1, i % CL_ART_W + 1);
			y0 = LM_MIN(y0, i / CL_ART_W);
			y1 = LM_MAX(y1, i / CL_ART_W + 1);
		}
	if (x1 <= x0)
		return;
	int side = LM_MAX(x1 - x0, y1 - y0), ww = (x1 - x0) * s / side, hh = (y1 - y0) * s / side;
	for (int y = 0; y < hh; y++)
		for (int x = 0; x < ww; x++) {
			uint32_t p = art[(y0 + y * side / s) * CL_ART_W + x0 + x * side / s];
			if (p)
				c->px[(y + (s - hh) / 2) * c->stride + x + (s - ww) / 2] = p | 0xff000000u;
		}
}

static void paint_icon(const struct canvas *c, int icon, int s, uint32_t ink)
{
	float u = (float)s / 24.0f;
#define L(x0, y0, x1, y1, r) line(c, (x0) * u, (y0) * u, (x1) * u, (y1) * u, (r) * u, ink)
#define D(x, y, r, col) dot(c, (x) * u, (y) * u, (r) * u, col)
	switch (icon) {
	case CL_IC_SELECT:
		for (float t = 0.0f; t <= 1.0f; t += 0.1f)            /* (an arrow head, filled) */
			L(6, 3, 6 + t * 11.0f, 18 - t * 4.0f, 1.1f);
		L(11, 14, 14.5f, 21, 1.8f);
		break;
	case CL_IC_ROOM:
		L(4, 5, 20, 5, 1.6f);
		L(20, 5, 20, 19, 1.6f);
		L(20, 19, 4, 19, 1.6f);
		L(4, 19, 4, 5, 1.6f);
		break;
	case CL_IC_DOOR:
		L(6, 21, 6, 3, 1.4f);
		L(6, 3, 18, 3, 1.4f);
		L(18, 3, 18, 21, 1.4f);
		L(3, 21, 21, 21, 1.2f);
		D(15, 12.5f, 1.7f, ink);
		break;
	case CL_IC_THING:
		sprite(c, cl_item_art(CL_IT_CHEESE), s);
		break;
	case CL_IC_ENEMY:
		sprite(c, cl_foe_art(CL_F_MOUSE, CL_ART_FRONT), s);
		break;
	case CL_IC_START:                                              /* a flag */
		L(6, 3, 6, 21, 1.3f);
		for (float y = 4.0f; y <= 12.0f; y += 0.8f)
			L(7, y, 19 - fabsf(y - 8.0f) * 2.0f, y, 0.8f);
		break;
	case CL_IC_ERASE:
		rod(c, 8 * u, 15 * u, 4.5f * u, 16 * u, 7 * u, 4.5f * u, 0xffe87880u, 1);
		rod(c, 7 * u, 16 * u, 4.5f * u, 10 * u, 13 * u, 4.5f * u, ink, 1);
		L(4, 21, 20, 21, 1.1f);
		break;
	case CL_IC_NEW:
		L(5, 3, 14, 3, 1.2f);
		L(14, 3, 19, 8, 1.2f);
		L(5, 3, 5, 21, 1.2f);
		L(5, 21, 19, 21, 1.2f);
		L(19, 8, 19, 21, 1.2f);
		L(12, 9, 12, 17, 1.4f);
		L(8, 13, 16, 13, 1.4f);
		break;
	case CL_IC_PREV:
		L(15, 4, 7, 12, 2.2f);
		L(7, 12, 15, 20, 2.2f);
		break;
	case CL_IC_NEXT:
		L(9, 4, 17, 12, 2.2f);
		L(17, 12, 9, 20, 2.2f);
		break;
	case CL_IC_SAVE:                                               /* a floppy disk */
		L(4, 4, 17, 4, 1.3f);
		L(17, 4, 20, 7, 1.3f);
		L(20, 7, 20, 20, 1.3f);
		L(20, 20, 4, 20, 1.3f);
		L(4, 20, 4, 4, 1.3f);
		L(8, 5, 8, 9, 1.1f);
		L(8, 9, 15, 9, 1.1f);
		L(15, 9, 15, 5, 1.1f);
		for (float y = 14.0f; y <= 18.0f; y += 1.0f)
			L(8, y, 16, y, 0.8f);
		break;
	case CL_IC_UNDO:
	case CL_IC_REDO: {
#define MX(x) (icon == CL_IC_UNDO ? (x) : 24.0f - (x))
		float px = 6, py = 9;
		for (int i = 1; i <= 10; i++) {
			float a = -2.0f + (float)i * 0.4f, qx = 12.0f + 7.5f * sinf(a), qy = 13.0f - 6.5f * cosf(a);
			if (i > 1)
				L(MX(px), py, MX(qx), qy, 1.5f);
			px = qx;
			py = qy;
		}
		L(MX(4), 4, MX(4.5f), 11, 1.5f);
		L(MX(4.5f), 11, MX(11.5f), 10, 1.5f);
		break;
#undef MX
	}
	case CL_IC_PLAY:
		for (float y = 4.0f; y <= 20.0f; y += 0.6f)
			L(8, y, 19 - fabsf(y - 12.0f) * 1.35f, y, 0.7f);
		break;
	case CL_IC_BACK:                                               /* out through a doorway */
		L(13, 4, 20, 4, 1.3f);
		L(20, 4, 20, 20, 1.3f);
		L(20, 20, 13, 20, 1.3f);
		L(3, 12, 15, 12, 1.6f);
		L(3, 12, 8, 7, 1.6f);
		L(3, 12, 8, 17, 1.6f);
		break;
	case CL_IC_NAME:                                               /* a pencil */
		L(6, 18, 17, 7, 2.6f);
		D(18.5f, 5.5f, 2.6f, 0xffe87880u);
		L(3.5f, 20.5f, 6, 18, 0.9f);
		break;
	case CL_IC_DELETE:                                             /* a bin */
		L(4, 6, 20, 6, 1.3f);
		L(9, 3, 15, 3, 1.3f);
		L(6, 8, 7.5f, 21, 1.3f);
		L(18, 8, 16.5f, 21, 1.3f);
		L(7.5f, 21, 16.5f, 21, 1.3f);
		L(10, 10, 10.4f, 17, 0.9f);
		L(14, 10, 13.6f, 17, 0.9f);
		break;
	default:
		break;
	}
#undef L
#undef D
}

void cl_editor_icon(uint32_t *px, int size, int icon, uint32_t bg, uint32_t ink)
{
	int s = size * ICON_SS;
	uint32_t *big = malloc((size_t)s * (size_t)s * sizeof *big);
	for (int i = 0; i < size * size; i++)
		px[i] = 0xff000000u | bg;
	if (!big)
		return;
	for (int i = 0; i < s * s; i++)
		big[i] = 0xff000000u | bg;
	const struct canvas c = { big, s, s, s };
	if (icon >= CL_IC_FOE)
		sprite(&c, cl_foe_art(icon - CL_IC_FOE, CL_ART_FRONT), s);
	else if (icon >= CL_IC_ITEM) {
		sprite(&c, cl_item_art(icon - CL_IC_ITEM), s);
	} else
		paint_icon(&c, icon, s, 0xff000000u | ink);
	for (int y = 0; y < size; y++)
		for (int x = 0; x < size; x++) {
			unsigned r = 0, g = 0, b = 0;
			for (int j = 0; j < ICON_SS; j++)
				for (int i = 0; i < ICON_SS; i++) {
					uint32_t p = big[(y * ICON_SS + j) * s + x * ICON_SS + i];
					r += p >> 16 & 255;
					g += p >> 8 & 255;
					b += p & 255;
				}
			px[y * size + x] = 0xff000000u | r / 9 << 16 | g / 9 << 8 | b / 9;
		}
	free(big);
}
