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
	/* the left arm, the back, the head */
	rod(c, 16, 30 - up, 4.0f, 9.0f - (float)step, 42 - up - (jump ? 14.0f : 0.0f), 3.2f, fur, 0);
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
	/* the tail: up and waving as it walks */
	float tip = 20.0f - 4.0f * (float)step;
	rod(c, 24, 45 - up, 3.0f, tip - 6.0f, 44 - up, 2.8f, fur, 0);
	rod(c, tip - 6.0f, 44 - up, 2.8f, tip - 10.0f, 31 - up, 2.5f, fur, 0);
	rod(c, tip - 10.0f, 31 - up, 2.5f, tip - 8.0f, 25 - up, 2.2f, dark, 0);
	/* the right arm and what it holds; in action it reaches further forward, which from here is up and in */
	float px = act ? 34.0f : 39.0f, py = (act ? 27.0f : 38.0f) - up;
	if (weapon == CL_W_FIZZ) {
		rod(c, px + 1, py + 3, 4.5f, px - 2, py - 9, 4.0f, 0xff2c7848u, 0);
		rod(c, px - 2, py - 9, 2.4f, px - 3, py - 16, 1.8f, 0xffe0b848u, 0);
	} else if (weapon == CL_W_DOUBLE) {
		rod(c, px + 2, py + 5, 3.4f, px, py - 2, 3.0f, wood, 0);
		rod(c, px - 2, py - 2, 1.8f, px - 5, py - 16, 1.6f, brass, 0);
		rod(c, px + 2, py - 2, 1.8f, px - 1, py - 16, 1.6f, brass, 0);
	} else if (weapon == CL_W_POPGUN) {
		rod(c, px + 2, py + 5, 3.2f, px, py - 2, 2.8f, wood, 0);
		rod(c, px, py - 2, 2.4f, px - 3, py - 16, 1.9f, brass, 0);
	}
	rod(c, 32, 30 - up, 4.0f, px, py, 3.4f, fur, 0);
	ball(c, px, py, 3.6f, fur);
	if (weapon == CL_W_CLAWS)
		for (int i = -1; i <= 1; i++)
			line(c, px + 2.4f * (float)i, py - 3, px + 3.4f * (float)i - (act ? 3.0f : 0.0f), py - (act ? 10.0f : 6.0f), 0.6f, 0xfff4f0e4u);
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

/* ---- the popgun ------------------------------------------------------------------------------------------------------ */

#define WOOD 0xff7a4a26u
#define FUR 0xffd88a3cu
#define STRIPE 0xffa8602au
#define PAD 0xffe8b0a0u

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
			float k = s > 0 ? kick : 0.0f, dx = (float)s * 190.0f - k * 210.0f, dy = 20.0f + k * 110.0f;
			ROD(dx + (float)s * 130.0f, -100 + dy * 0.3f, 66, dx, 30 + dy, 48, FUR);
			ROD(dx + (float)s * 66.0f, -40 + dy * 0.6f, 9, dx + (float)s * 40.0f, -6 + dy * 0.8f, 9, STRIPE);
			for (int i = -1; i <= 1; i++) {
				float tx = dx + (float)i * 32.0f - (float)s * 12.0f, ty = 82 + dy - (float)(i * i) * 10.0f;
				ROD(tx - (float)s * 6.0f, ty + 14, 6, tx - (float)s * 22.0f, ty + 46, 1, 0xfff4f0e4u);
				ROD(tx + (float)s * 4.0f, ty - 26, 19, tx, ty + 4, 17, FUR);
			}
		}
		return;
	}
	/* the left arm and its paw, under the barrel */
	ROD(-230, -80, 60, -52, 54, 34, FUR);
	ROD(-160, -30, 8, -130, -50, 8, STRIPE);
	ROD(-112, 8, 8, -84, -18, 8, STRIPE);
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
