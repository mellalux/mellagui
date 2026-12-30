/* cellarart.c - see cellarart.h. */
#include "cellarart.h"
#include "uikit.h"

#include <math.h>
#include <string.h>
#include <pthread.h>
#include <stdlib.h>

/* ---- the brushes ----------------------------------------------------------------------------------------------------- */

struct canvas {
	uint32_t *px;
	int w, h, stride;
	float zoom;             /* what is painted is this many times the size it is told in (0: once) */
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
	float z = c->zoom > 0.0f ? c->zoom : 1.0f;
	x0 *= z, y0 *= z, r0 *= z, x1 *= z, y1 *= z, r1 *= z;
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
			/* (the rim is a hard step on a coarse picture, a soft one on a fine one) */
			float rim = z > 1.0f ? fminf(1.0f, fmaxf(0.0f, (d / rad - 0.65f) / 0.35f)) : d > rad * 0.82f ? 1.0f : 0.0f;
			float k = flat ? 1.0f : 1.0f - 0.30f * (dx + dy) / rad - 0.25f * rim;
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
	[CL_F_GHOST] = { 0 },           /* (painted by ghost()) */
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

/* a ghost: a round head on a sheet that ends in tatters. It glows a little by itself (alpha 0xfe), the view lets the world show through it. */
static void ghost(const struct canvas *c, int pose)
{
	const uint32_t sheet = 0xfed8ecffu, shade = 0xfeb0c8e8u, hole = 0xfe101830u;
	if (pose == CL_ART_BROKEN) {                             /* a puddle of what it was */
		rod(c, 20, 44, 3.0f, 44, 44, 3.0f, shade, 1);
		dot(c, 26, 41, 4.0f, sheet);
		dot(c, 38, 42, 3.0f, sheet);
		return;
	}
	int wave = pose == CL_ART_FRONT2 || pose == CL_ART_SIDE2 || pose == CL_ART_BACK2;
	float lean = pose == CL_ART_SIDE || pose == CL_ART_SIDE2 ? 3.0f : 0.0f;
	for (int i = -2; i <= 2; i++)                            /* the tatters */
		rod(c, 32.0f + 5.5f * (float)i, 30, 3.2f, 32.0f + 7.0f * (float)i + lean * 2.0f, 43.0f + (float)((i + wave) & 1) * 4.0f, 0.3f, sheet, 1);
	rod(c, 32, 15, 10.5f, 32.0f + lean * 0.5f, 26, 12.0f, sheet, 1);
	rod(c, 20, 25, 3.6f, 10, 30.0f - (float)wave * 3.0f, 1.4f, shade, 1);        /* the arms */
	rod(c, 44, 25, 3.6f, 54, 27.0f + (float)wave * 3.0f, 1.4f, shade, 1);
	ball(c, 32.0f - lean, 14, 11.5f, sheet);
	if (pose == CL_ART_BACK || pose == CL_ART_BACK2)
		return;
	dot(c, 27.0f - lean * 2.0f, 13, 2.8f, hole);
	dot(c, 37.0f - lean * 2.0f, 13, 2.8f, hole);
	rod(c, 32.0f - lean * 2.0f, 20, 2.4f, 32.0f - lean * 2.0f, 23, 2.8f, hole, 1);
}

/* ---- what lies about and what flies ------------------------------------------------------------------------------------ */

static void item_paint(const struct canvas *c, int kind)
{
	switch (kind) {
	case CL_IT_FISH:                                        /* a herring, head to the right */
		rod(c, 17, 36, 1.5f, 8, 28, 3.0f, 0xff5878a0u, 0);  /* the tail */
		rod(c, 17, 36, 1.5f, 8, 45, 3.0f, 0xff5878a0u, 0);
		rod(c, 30, 30, 2.0f, 36, 25, 1.0f, 0xff5878a0u, 0); /* the fin on its back */
		rod(c, 17, 36, 2.0f, 32, 36, 9.0f, 0xff90b0d0u, 0);
		rod(c, 32, 36, 9.0f, 56, 37, 2.5f, 0xff90b0d0u, 0);
		line(c, 21, 38, 50, 39, 2.2f, 0xffe8f0f8u);             /* the pale belly */
		line(c, 43, 30, 41, 36, 0.9f, 0xff405878u);             /* the gill */
		line(c, 41, 36, 43, 42, 0.9f, 0xff405878u);
		dot(c, 49, 35, 2.4f, 0xfff8f8f8u);
		dot(c, 49.5f, 35, 1.2f, 0xff101010u);
		break;
	case CL_IT_MILK:                                        /* a glass bottle of it: shoulders, neck, a foil cap, a label */
		rod(c, 32, 26, 9.0f, 32, 38, 9.0f, 0xfef4f4ecu, 0);
		rod(c, 27, 42, 4.0f, 37, 42, 4.0f, 0xfef4f4ecu, 0);
		rod(c, 32, 24, 8.5f, 32, 17, 4.5f, 0xfef4f4ecu, 0);
		rod(c, 32, 17, 4.5f, 32, 9, 4.0f, 0xfef4f4ecu, 0);
		line(c, 27, 8, 37, 8, 2.4f, 0xffd03830u);
		for (int y = 29; y <= 37; y++)
			line(c, 24, (float)y, 40, (float)y, 0.8f, 0xff3868c0u);
		for (int i = -1; i <= 1; i++)
			dot(c, 32.0f + 5.0f * (float)i, 33.0f + (float)(i & 1), 1.6f, 0xfff4f4ecu);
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
	case CL_IT_MINI:                                        /* the minigun: a bundle of barrels out of a fat body */
		rod(c, 6, 36, 9.0f, 24, 35, 9.0f, 0xff3a3e48u, 0);
		for (int i = -2; i <= 2; i++)
			rod(c, 24, 35.0f + 3.4f * (float)i, 1.6f, 60, 33.0f + 3.4f * (float)i, 1.5f, i & 1 ? 0xff6a707cu : 0xff4a505cu, 0);
		rod(c, 42, 25, 2.0f, 42, 43, 2.0f, 0xff2a2e36u, 0);
		rod(c, 56, 24, 2.0f, 56, 42, 2.0f, 0xff2a2e36u, 0);
		ball(c, 15, 44, 6.0f, 0xffc89c3cu);
		break;
	case CL_IT_AUTO:                                        /* the automatic: a drum under a short barrel */
		rod(c, 12, 34, 5.0f, 24, 31, 4.5f, 0xff7a4a26u, 0);
		rod(c, 22, 30, 5.5f, 42, 27, 5.0f, 0xff3c4048u, 0);
		rod(c, 40, 27, 2.8f, 58, 24, 2.6f, 0xff5a606cu, 0);
		ball(c, 34, 39, 8.0f, 0xff2c3038u);
		ball(c, 34, 39, 3.0f, 0xff8a6a30u);
		rod(c, 24, 34, 3.0f, 22, 44, 2.6f, 0xff7a4a26u, 0);
		break;
	case CL_IT_LASER:                                       /* the laser */
		rod(c, 16, 44, 4.5f, 22, 34, 4.0f, 0xff30343cu, 0);
		rod(c, 14, 34, 6.0f, 50, 27, 5.0f, 0xff8c98a8u, 0);
		rod(c, 26, 32, 6.6f, 28, 31.6f, 6.6f, 0xffd03830u, 0);
		rod(c, 36, 30, 6.4f, 38, 29.6f, 6.4f, 0xffd03830u, 0);
		ball(c, 55, 26, 4.5f, 0xfeff4838u);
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

static const uint32_t k_pal_fur[2][2] = { { 0xff9098a4u, 0xff5c646eu }, { 0xff34343cu, 0xff181820u } };

/* Tom from behind: the tail up. A weapon is held in both paws in front of him, so from here only the elbows show; bare clawed, both paws
 * are seen, and they strike in turn. (The colours are cl_draw_gun's.) */
static void cat_back(const struct canvas *c, int pose, int weapon, uint32_t fur, uint32_t dark)
{
	const uint32_t pad = 0xffe8b0a0u;
	int step = pose == CL_CAT_WALK ? 1 : pose == CL_CAT_WALK2 ? -1 : 0;
	bool jump = pose == CL_CAT_JUMP;
	float up = step ? 1.0f : 0.0f;
	/* the legs */
	for (int s = -1; s <= 1; s += 2) {
		float lift = jump ? 9.0f : s == step ? 6.0f : 0.0f, out = jump ? 5.0f : 0.0f;
		rod(c, 24.0f + 6.0f * (float)s, 43 - up, 5.5f, 24.0f + (8.0f + out) * (float)s, 58 - lift, 3.6f, fur, 0);
		ball(c, 24.0f + (8.5f + out) * (float)s, 60 - lift, 3.8f, 0xfff4e4c8u);
	}
	/* the arms, painted before the back so that it hides what is in front of him */
	for (int s = -1; s <= 1; s += 2) {
		if (weapon == CL_W_CLAWS) {
			bool strikes = pose == (s > 0 ? CL_CAT_ACT : CL_CAT_ACT2);
			float swing = (float)(s * step) * 2.5f;
			float px = 24.0f + (float)s * (strikes ? 16.0f : 12.0f), py = (strikes ? 21.0f : 39.0f - swing - (jump ? 8.0f : 0.0f)) - up;
			rod(c, 24.0f + 7.0f * (float)s, 30 - up, 4.0f, px, py, 3.2f, fur, 0);
			ball(c, px, py, 3.6f, fur);
		} else {
			rod(c, 24.0f + 7.0f * (float)s, 30 - up, 4.0f, 24.0f + 12.0f * (float)s, 37 - up, 3.0f, fur, 0);
		}
	}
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

/* ---- the helpers: a cat of rods in space, painted from any side ------------------------------------------------------------------- */

/* Its own coordinates: x across (the picture's right when it faces us), y down, z the way it faces. */
struct at {
	float x, y, z;
};

struct part {
	float depth, x0, y0, r0, x1, y1, r1;    /* as painted: the greater the depth, the nearer */
	uint32_t rgb;
	int flat;
};

struct body3d {
	struct part part[96];
	int n;
	float cos, sin;                         /* of the angle it is seen at (0: it faces us) */
};

/* `bias` puts a part in front of, or behind, what it would else tie with */
static void part3d(struct body3d *b, struct at p, float r0, struct at q, float r1, uint32_t rgb, int flat, float bias)
{
	if (b->n >= (int)(sizeof b->part / sizeof b->part[0]))
		return;
	float d0 = p.z * b->cos + p.x * b->sin, d1 = q.z * b->cos + q.x * b->sin;
	b->part[b->n++] = (struct part){ (d0 + d1) * 0.5f + bias, 24.0f + p.x * b->cos - p.z * b->sin, p.y, r0, 24.0f + q.x * b->cos - q.z * b->sin, q.y, r1,
	                                 rgb, flat };
}

static void ball3d(struct body3d *b, float x, float y, float z, float r, uint32_t rgb, float bias)
{
	part3d(b, (struct at){ x, y, z }, r, (struct at){ x, y, z }, r, rgb, 0, bias);
}

static void line3d(struct body3d *b, struct at p, struct at q, float r, uint32_t rgb)
{
	part3d(b, p, r, q, r, rgb, 1, 0.0f);
}

/* a point of the head, which turns by itself on the neck */
static struct at nod(float c, float s, float x, float y, float z)
{
	return (struct at){ x * c + z * s, y, z * c - x * s };
}

static int nearer(const void *a, const void *b)
{
	float d = ((const struct part *)a)->depth - ((const struct part *)b)->depth;
	return d < 0.0f ? -1 : d > 0.0f ? 1 : 0;
}

/* A helper with its popgun in both paws. angle: 0 faces us, pi is its back; head: its head's own turn; step: -1 .. 1. */
static void cat_round(const struct canvas *c, float angle, float step, float head, bool blink, uint32_t fur, uint32_t dark)
{
	static struct body3d b;
	const uint32_t pale = 0xffe8e4dcu, pad = 0xffe8b0a0u, black = 0xff101010u;
	float up = fabsf(step), hc = cosf(head), hs = sinf(head);
	b.n = 0, b.cos = cosf(angle), b.sin = sinf(angle);
	for (int s = -1; s <= 1; s += 2) {
		float side = (float)s, lift = fmaxf(0.0f, side * step) * 6.0f, fore = side * step * 4.0f;
		part3d(&b, (struct at){ 6 * side, 43 - up, 0 }, 5.5f, (struct at){ 8 * side, 58 - lift, fore }, 3.6f, fur, 0, -3.0f);
		ball3d(&b, 8.5f * side, 60 - lift, fore + 1.5f, 3.8f, pale, -2.0f);
		/* the arms, to the gun */
		struct at paw = { 6 * side, 38.0f - 2.0f * side - up, 10 };
		part3d(&b, (struct at){ 9 * side, 29 - up, 0 }, 3.6f, paw, 3.0f, fur, 0, 0.5f);
		ball3d(&b, paw.x, paw.y, paw.z + 0.5f, 3.2f, pale, 1.0f);
	}
	part3d(&b, (struct at){ 0, 29 - up, 0 }, 9.0f, (struct at){ 0, 43 - up, 0 }, 10.5f, fur, 0, 0.0f);
	ball3d(&b, 0, 37 - up, 4.0f, 7.0f, pale, 0.0f);
	for (int i = 0; i < 3; i++)
		for (int s = -1; s <= 1; s += 2)
			line3d(&b, (struct at){ 6.0f * (float)s, 29 + 5.0f * (float)i - up, -8.5f }, (struct at){ (float)s, 31 + 5.0f * (float)i - up, -10.5f }, 1.0f, dark);
	/* the popgun, across its chest: no wider than the chest, so that its back hides it */
	part3d(&b, (struct at){ -8, 41 - up, 10 }, 2.8f, (struct at){ 6, 35 - up, 10.5f }, 2.4f, 0xff7a4a26u, 0, 0.0f);
	part3d(&b, (struct at){ 2, 36 - up, 11 }, 2.0f, (struct at){ 9, 31 - up, 12 }, 1.6f, 0xffc89c3cu, 0, 0.0f);
	/* the head */
	ball3d(&b, 0, 17 - up, 0, 10.5f, fur, 1.0f);
	for (int s = -1; s <= 1; s += 2) {
		float side = (float)s;
		part3d(&b, nod(hc, hs, 7 * side, 12 - up, 0), 4.6f, nod(hc, hs, 10 * side, 3 - up, 0), 0.6f, fur, 0, 1.0f);
		part3d(&b, nod(hc, hs, 7.6f * side, 11 - up, 3), 1.5f, nod(hc, hs, 9 * side, 6 - up, 2), 1.2f, pad, 1, 1.0f);
		struct at eye = nod(hc, hs, 4.3f * side, 15 - up, 9.5f);
		if (blink) {
			line3d(&b, nod(hc, hs, 2 * side, 15.5f - up, 11), nod(hc, hs, 6.6f * side, 15.5f - up, 10), 1.1f, black);
		} else {
			ball3d(&b, eye.x, eye.y, eye.z, 2.6f, 0xffd8e048u, 1.0f);
			line3d(&b, nod(hc, hs, 4.3f * side, 13.5f - up, 12.5f), nod(hc, hs, 4.3f * side, 16.5f - up, 12.5f), 0.9f, black);
		}
		line3d(&b, nod(hc, hs, 4 * side, 21 - up, 11), nod(hc, hs, 14 * side, 19 - up, 8), 0.4f, pale);
		line3d(&b, nod(hc, hs, 4 * side, 22 - up, 11), nod(hc, hs, 14 * side, 23 - up, 8), 0.4f, pale);
	}
	for (int i = -1; i <= 1; i++) {
		line3d(&b, nod(hc, hs, 4.0f * (float)i, 8 - up, 8), nod(hc, hs, 3.0f * (float)i, 12 - up, 10.5f), 1.0f, dark);
		line3d(&b, nod(hc, hs, 4.0f * (float)i, 8 - up, -8), nod(hc, hs, 3.0f * (float)i, 15 - up, -10.5f), 1.0f, dark);
	}
	struct at muzzle = nod(hc, hs, 0, 21 - up, 9), nose = nod(hc, hs, 0, 19.5f - up, 13.5f);
	ball3d(&b, muzzle.x, muzzle.y, muzzle.z, 4.5f, pale, 1.0f);
	ball3d(&b, nose.x, nose.y, nose.z, 1.3f, pad, 1.0f);
	/* the collar, a ring round the neck */
	for (int i = 0; i < 12; i++) {
		float p = (float)i * (float)M_PI / 6.0f, q = p + (float)M_PI / 6.0f;
		part3d(&b, (struct at){ 8 * sinf(p), 27 - up, 8 * cosf(p) }, 1.2f, (struct at){ 8 * sinf(q), 27 - up, 8 * cosf(q) }, 1.2f, 0xff2868c0u, 1, 2.0f);
	}
	/* the tail, swaying */
	struct at last = { 0, 44 - up, -8 };
	for (int i = 1; i <= 8; i++) {
		float t = (float)i / 8.0f;
		struct at next = { -(5.0f + 3.0f * step) * t * t, 44.0f - up + 15.0f * t, -8.0f - 9.0f * t };
		part3d(&b, last, 2.7f - 0.08f * (float)(i - 1), next, 2.7f - 0.08f * (float)i, i == 4 || i == 6 || i == 8 ? dark : fur, 0, -1.0f);
		last = next;
	}
	qsort(b.part, (size_t)b.n, sizeof b.part[0], nearer);
	for (int i = 0; i < b.n; i++) {
		const struct part *p = &b.part[i];
		/* (what is round the collar's far side stays behind the neck) */
		if (p->rgb == 0xff2868c0u && p->depth < 0.0f)
			continue;
		rod(c, p->x0, p->y0, p->r0, p->x1, p->y1, p->r1, p->rgb, p->flat);
	}
}

static uint32_t g_deco[CL_DECO_N][CL_DECO_W * CL_DECO_H];

static void deco_paint(const struct canvas *c, int kind)
{
	if (kind == CL_DECO_CANDLE) {
		rod(c, 32, 95, 22.0f, 32, 88, 14.0f, 0xffc8a040u, 0);   /* the brass foot */
		rod(c, 32, 88, 9.0f, 32, 48, 8.0f, 0xfff0e8d0u, 0);
		line(c, 32, 46, 32, 38, 1.5f, 0xff302018u);
		ball(c, 32, 30, 9.0f, 0xfeffb030u);
		ball(c, 32, 24, 5.0f, 0xfefff0a0u);
		return;
	}
	if (kind == CL_DECO_LAMP) {                             /* a pole and a lit shade */
		rod(c, 24, 95, 3.0f, 40, 95, 3.0f, 0xff403830u, 0);
		rod(c, 32, 94, 2.5f, 32, 34, 2.0f, 0xffb89048u, 0);
		for (int i = 0; i < 9; i++)
			rod(c, 25.0f - (float)i * 1.6f, 12.0f + (float)i * 3.0f, 3.0f, 39.0f + (float)i * 1.6f, 12.0f + (float)i * 3.0f, 3.0f, i < 8 ? 0xfef0c878u : 0xfec89848u, 0);
		ball(c, 32, 40, 3.0f, 0xfefff4c0u);
		return;
	}
	if (kind == CL_DECO_FIRE) {                             /* two logs and the flames over them */
		rod(c, 6, 92, 6.0f, 56, 84, 6.0f, 0xff6a3c20u, 0);
		rod(c, 8, 84, 6.0f, 58, 92, 6.0f, 0xff7a4828u, 0);
		static const float at[5][3] = { { 14, 58, 7 }, { 24, 38, 9 }, { 33, 22, 10 }, { 43, 44, 9 }, { 52, 62, 6 } };
		for (int i = 0; i < 5; i++) {
			rod(c, at[i][0], 80, at[i][2], 32 + (at[i][0] - 32) * 0.7f, at[i][1], 1.0f, 0xfee86818u, 0);
			rod(c, at[i][0], 80, at[i][2] * 0.5f, at[i][0], (80 + at[i][1]) * 0.5f, 1.0f, 0xfeffd050u, 0);
		}
		return;
	}
	if (kind == CL_DECO_JUG) {
		ball(c, 30, 74, 20.0f, 0xff4878a8u);
		rod(c, 30, 58, 10.0f, 30, 42, 9.0f, 0xff4878a8u, 0);
		rod(c, 20, 40, 3.0f, 40, 40, 3.0f, 0xffe8e8e0u, 0);
		rod(c, 40, 48, 2.5f, 54, 62, 2.5f, 0xff4878a8u, 0);
		rod(c, 54, 62, 2.5f, 47, 76, 2.5f, 0xff4878a8u, 0);
		line(c, 16, 72, 44, 72, 2.0f, 0xffe8e8e0u);
		return;
	}
	if (kind == CL_DECO_POT) {
		rod(c, 32, 95, 12.0f, 32, 70, 18.0f, 0xffb05830u, 0);
		rod(c, 13, 69, 3.5f, 51, 69, 3.5f, 0xffc06838u, 0);
		for (int i = 0; i < 14; i++) {
			float a = -3.14f * ((float)i + 0.5f) / 14.0f, far = 20.0f + (float)(i * 7 % 18);
			rod(c, 32, 68, 1.5f, 32 + cosf(a) * far, 66 + sinf(a) * far, 1.0f, 0xff3f7a34u, 0);
			ball(c, 32 + cosf(a) * far, 66 + sinf(a) * far, 6.0f, i % 3 ? 0xff4a8a3cu : 0xff66a048u);
		}
		return;
	}
	if (kind == CL_DECO_PINE) {
		rod(c, 32, 95, 4.0f, 32, 70, 3.0f, 0xff5a3c24u, 0);
		for (int i = 0; i < 6; i++) {               /* boughs, wider the lower */
			float y = 14.0f + 12.0f * (float)i, half = 8.0f + 3.8f * (float)i;
			for (int k = 0; k <= 8; k++) {
				float u = (float)k / 4.0f - 1.0f;
				rod(c, 32, y - 9.0f, 3.0f, 32 + u * half, y + 6.0f - 2.0f * u * u, 4.0f, k & 1 ? 0xff2c5a38u : 0xff1f4a2eu, 0);
			}
		}
		return;
	}
	if (kind == CL_DECO_TREE) {
		rod(c, 32, 95, 4.5f, 32, 50, 3.0f, 0xff6a4a2cu, 0);
		rod(c, 32, 62, 2.0f, 18, 44, 1.5f, 0xff6a4a2cu, 0);
		rod(c, 32, 58, 2.0f, 47, 40, 1.5f, 0xff6a4a2cu, 0);
	}
	float cy = kind == CL_DECO_TREE ? 34.0f : 76.0f;
	for (int i = 0; i < 40; i++) {                  /* a crown of leaves: a tree's up high, a bush's on the ground */
		float a = (float)i * 2.4f, r = sqrtf((float)i / 40.0f);
		ball(c, 32 + cosf(a) * r * 22.0f, cy + sinf(a) * r * (kind == CL_DECO_TREE ? 25.0f : 13.0f), 8.0f, i % 3 ? 0xff3f7a34u : 0xff5a9440u);
	}
}

static void art_make(void)
{
	for (int i = 0; i < CL_DECO_N; i++) {
		const struct canvas c = { g_deco[i], CL_DECO_W, CL_DECO_H, CL_DECO_W, 0 };
		deco_paint(&c, i);
	}
	for (int p = 0; p < CL_CAT_N; p++)
		for (int w = 0; w < CL_W_N; w++) {
			const struct canvas c = { g_cat[p][w], CL_CAT_W, CL_CAT_H, CL_CAT_W, 0 };
			cat_back(&c, p, w, 0xffd88a3cu, 0xffa8602au);
		}
	for (int t = 0; t < CL_F_N; t++)
		for (int i = 0; i < CL_ART_N; i++) {
			const struct canvas c = { g_foe[t][i], CL_ART_W, CL_ART_H, CL_ART_W, 0 };
			const struct skin *k = &k_skin[t];
			if (t == CL_F_GHOST) {
				ghost(&c, i);
				continue;
			}
			switch (i) {
			case CL_ART_FRONT: case CL_ART_FRONT2: face_on(&c, k, i == CL_ART_FRONT2, 0, 0); break;
			case CL_ART_SIDE: case CL_ART_SIDE2: side_on(&c, k, i == CL_ART_SIDE2); break;
			case CL_ART_BACK: case CL_ART_BACK2: from_behind(&c, k, i == CL_ART_BACK2); break;
			case CL_ART_BITE: face_on(&c, k, 0, 1, t == CL_F_THROWER); break;
			default: in_pieces(&c, k); break;
			}
		}
	for (int i = 0; i < CL_IT_N; i++) {
		const struct canvas c = { g_item[i], CL_ART_W, CL_ART_H, CL_ART_W, 0 };
		item_paint(&c, i);
	}
	for (int i = 0; i < 3; i++) {
		const struct canvas c = { g_shot[i], CL_ART_W, CL_ART_H, CL_ART_W, 0 };
		if (i == CL_SHOT_NUT) {
			nut(&c, 32, 24, 23);
		} else {
			ball(&c, 32, 24, 23, i == CL_SHOT_FIZZ ? 0xfee0b848u : 0xfeb88a58u);
			dot(&c, 25, 19, 3, 0xfe8a6038u);
			dot(&c, 39, 30, 2.5f, 0xfe8a6038u);
			dot(&c, 36, 15, 2, 0xfe8a6038u);
		}
	}
	const struct canvas b = { g_burst, CL_ART_W, CL_ART_H, CL_ART_W, 0 };      /* foam */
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

const uint32_t *cl_deco_art(int kind)
{
	pthread_once(&g_once, art_make);
	return g_deco[kind >= 0 && kind < CL_DECO_N ? kind : 0];
}

const uint32_t *cl_cat_art(int pose, int weapon)
{
	pthread_once(&g_once, art_make);
	return g_cat[pose >= 0 && pose < CL_CAT_N ? pose : 0][weapon >= 0 && weapon < CL_W_N ? weapon : 0];
}

/* A helper is painted when it is asked for, and again only when it looks another way: it turns, steps and moves its head in small parts.
 * One picture each, so only one thread may ask (the one that gathers the things to draw). */
const uint32_t *cl_pal_art(int which, float angle, float step, float turn, bool blink)
{
	static uint32_t art[2][CL_PAL_W * CL_PAL_H];
	static int was[2];
	which &= 1;
	int a = (int)lroundf(angle / (2.0f * (float)M_PI) * 64.0f) & 63, s = (int)lroundf(fmaxf(-1.0f, fminf(1.0f, step)) * 16.0f),
	    t = (int)lroundf(fmaxf(-1.0f, fminf(1.0f, turn)) * 12.0f);
	int key = 1 + blink + 2 * a + 128 * (s + 16) + 128 * 33 * (t + 12);
	if (key != was[which]) {
		const struct canvas c = { art[which], CL_PAL_W, CL_PAL_H, CL_PAL_W, CL_PAL_ZOOM };
		float seen = (float)a / 64.0f * 2.0f * (float)M_PI;
		memset(art[which], 0, sizeof art[which]);
		/* (turn: the head to the picture's left or right, whichever side of it we see) */
		cat_round(&c, seen, (float)s / 16.0f, -(float)t / 12.0f * 0.7f * cosf(seen), blink, k_pal_fur[which][0], k_pal_fur[which][1]);
		was[which] = key;
	}
	return art[which];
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

/* A whole fore paw seen from above: the arm from (ex, ey) to the wrist (wx, wy), the paw and its four toes on from there, the thumb lower down on
 * the side `thumb` (1: the right, -1: the left - the side of the other paw). `out`: the claws. */
static void paw(const struct canvas *c, float ox, float oy, float u, float ex, float ey, float wx, float wy, int thumb, int out)
{
	float ax = wx - ex, ay = wy - ey, al = hypotf(ax, ay);
	ax /= al;
	ay /= al;
	float px = ay, py = -ax;                                             /* across, to the right of the way it points */
#define AT(f, s) wx + ax * (f) + px * (s), wy + ay * (f) + py * (s)
	struct limb l[8] = {
		{ ex, ey, 74, wx, wy, 43, 0, 0, 1 },
		{ AT(-8, 0), 44, AT(40, 0), 56, 0, 0, 0 },
		{ AT(20, -30), 30, AT(42, 30), 30, 0, 0, 0 },
		[7] = { AT(-6, (float)thumb * 36), 22, AT(38, (float)thumb * 80), 17, 1, 1, 0 },
	};
	static const float side[4] = { -45, -16, 16, 45 }, reach[4] = { 94, 104, 104, 94 };
	for (int i = 0; i < 4; i++)
		l[3 + i] = (struct limb){ AT(46, side[i] * 0.70f), 18, AT(reach[i] - (thumb ? 0.0f : 30.0f), side[i]), 19, 1, 1, 0 };
	if (out)
		for (int i = 0; i < 4; i++) {
			float tx = wx + ax * (reach[i] + 11.0f) + px * side[i] * 1.03f, ty = wy + ay * (reach[i] + 11.0f) + py * side[i] * 1.03f;
			claw(c, ox, oy, u, tx, ty, ax + px * side[i] / 300.0f, ay + py * side[i] / 300.0f, ax > 0.0f ? -0.7f : 0.7f, 32.0f);
		}
	if (out)
		claw(c, ox, oy, u, AT(46, (float)thumb * 89), ax + px * (float)thumb * 0.6f, ay + py * (float)thumb * 0.6f, thumb > 0 ? 0.6f : -0.6f, 28.0f);
	fur_paint(c, ox, oy, u, l, thumb ? 8 : 7);
#undef AT
}

/* ---- the popgun ------------------------------------------------------------------------------------------------------ */

/* A cylinder from (x0, y0) to (x1, y1), radius r0 to r1, shaded round with a streak of light. Seen from behind and a little above, so its ends (and
 * the edges of the rings put on it) are arcs that bulge the way it points. Picture coordinates. */
#define BULGE 0.55f             /* how far an edge arcs forward, of the radius */

static void tube(const struct canvas *c, float x0, float y0, float r0, float x1, float y1, float r1, uint32_t rgb)
{
	float r = fmaxf(r0, r1), ex = x1 - x0, ey = y1 - y0, len = hypotf(ex, ey);
	if (len < 0.5f)
		return;
	ex /= len;
	ey /= len;
	int xa = (int)fmaxf(0.0f, fminf(x0, x1) - r), xb = (int)fminf((float)c->w, fmaxf(x0, x1) + r + 1.0f);
	int ya = (int)fmaxf(0.0f, fminf(y0, y1) - r), yb = (int)fminf((float)c->h, fmaxf(y0, y1) + r + 1.0f);
	ya = (int)fmaxf(0.0f, fminf(y0, y1) - r * 2.0f);
	yb = (int)fminf((float)c->h, fmaxf(y0, y1) + r * 2.0f + 1.0f);
	for (int y = ya; y < yb; y++)
		for (int x = xa; x < xb; x++) {
			float px = (float)x + 0.5f - x0, py = (float)y + 0.5f - y0, along = px * ex + py * ey, rad = r0 + (r1 - r0) * unit(along / len);
			float q = (px * ey - py * ex) / rad;           /* -1 .. 1 across */
			if (fabsf(q) > 1.0f)
				continue;
			float round = sqrtf(1.0f - q * q), from = along - BULGE * rad * round;
			if (from < 0.0f || from > len)
				continue;
			float k = 0.45f + 0.65f * round + 0.45f * unit(1.0f - fabsf(q - 0.4f) * 5.0f);
			c->px[y * c->stride + x] = tint(rgb, k);
		}
}

#define CORK 0xffc89058u

/* The weapon leans away into the picture: of its length (-40 the near end .. 180 the far one) the farther parts are seen shorter and thinner.
 * lean(): how large things are there; leaned(): the height that place is seen at. */
static float lean(float y) { return 1.35f / (1.0f + 0.55f * (y + 40.0f) / 210.0f); }
static float leaned(float y) { return -40.0f + (y + 40.0f) * lean(y); }

/* A brass barrel from (x0, y0) to its mouth (x1, y1) (cl_draw_gun's coordinates), seen from behind and pointing away: a lip, and past it the end
 * of the cork on its string. */
static void barrel(const struct canvas *c, float ox, float oy, float u, float x0, float y0, float r0, float x1, float y1, float r1, int empty)
{
	r0 *= lean(y0);
	r1 *= lean(y1);
	y0 = leaned(y0);
	y1 = leaned(y1);
	float ax = ox + x0 * u, ay = oy - y0 * u, bx = ox + x1 * u, by = oy - y1 * u, len = hypotf(bx - ax, by - ay);
	float ex = (bx - ax) / len, ey = (by - ay) / len, m = r1 * u;
	float tx = bx + ex * 18 * u, ty = by + ey * 18 * u;
	if (!empty)
		tube(c, bx, by, m * 0.85f, tx, ty, m * 0.70f, CORK);
	tube(c, ax, ay, r0 * u, bx, by, m, 0xffc89c3cu);
	tube(c, bx - ex * 9 * u, by - ey * 9 * u, m * 1.2f, bx, by, m * 1.2f, 0xffd8ac48u);          /* the lip */
	if (empty)
		return;
	line(c, tx, ty, bx + m * 1.6f, by + 14 * u, 1.3f * u, 0xffe8e0d0u);
	line(c, bx + m * 1.6f, by + 14 * u, ax + r0 * u * 0.7f, ay - 24 * u, 1.3f * u, 0xffe8e0d0u);
}

/* the champagne, its neck to the front: label, gold foil, the fat cork in its wire */
static void bottle(const struct canvas *c, float ox, float oy, float u, int empty)
{
#define TUBE(y0, r0, y1, r1, col) tube(c, ox, oy - leaned(y0) * u, (r0) * lean(y0) * u, ox, oy - leaned(y1) * u, (r1) * lean(y1) * u, col)
	TUBE(-40, 70, 66, 54, 0xff1e6038u);
	TUBE(66, 54, 108, 26, 0xff1e6038u);                /* the shoulder */
	TUBE(108, 24, 148, 19, 0xff1e6038u);               /* the neck */
	TUBE(-2, 65, 46, 57.5f, 0xfff0e8d0u);              /* the label */
	TUBE(19, 62.5f, 28, 61, 0xffb02c28u);
	TUBE(128, 23, 154, 20, 0xffe0b840u);               /* the foil */
	if (!empty) {
		TUBE(154, 12, 164, 12, CORK);
		TUBE(164, 19, 180, 16, CORK);
		for (int i = -1; i <= 1; i++)                  /* the wire */
			line(c, ox + (float)i * 8 * u, oy - leaned(180 - (float)(i * i) * 3) * u, ox + (float)i * 14 * u, oy - leaned(154) * u, 1.4f * u, 0xff9098a0u);
	}
#undef TUBE
}

/* the laser: a steel body with red coils, getting slimmer towards the far end, which glows */
static void laser(const struct canvas *c, float ox, float oy, float u)
{
#define TUBE(y0, r0, y1, r1, col) tube(c, ox, oy - leaned(y0) * u, (r0) * lean(y0) * u, ox, oy - leaned(y1) * u, (r1) * lean(y1) * u, col)
	TUBE(-40, 60, 56, 42, 0xff3a3e48u);                /* the grip end */
	TUBE(52, 36, 118, 27, 0xff8c98a8u);                /* the body */
	for (int i = 0; i < 3; i++) {                       /* the coils */
		float y = 66.0f + 18.0f * (float)i, r = 38.0f - 3.0f * (float)i;
		TUBE(y, r, y + 8, r - 1, 0xffd03830u);
	}
	TUBE(118, 18, 148, 13, 0xffb8c4d4u);               /* the barrel */
	TUBE(144, 18, 156, 17, 0xff30343cu);               /* the collar */
	TUBE(156, 13, 161, 12, 0xffff4830u);               /* the light of the lens, from behind */
#undef TUBE
}

/* where the middle of the weapon is at height y, and how thick it is each way */
static void gun_at(int weapon, float y, float *mid, float *half)
{
	static const float shape[2][3][3] = {          /* { y, middle, half } : a gun, the champagne */
		{ { -40, 0, 62 }, { 60, 0, 35 }, { 156, 0, 20 } },
		{ { -40, 0, 74 }, { 80, 0, 52 }, { 150, 0, 22 } },
	};
	const float (*p)[3] = shape[weapon == CL_W_FIZZ];
	float seen = y;                                 /* (a height on the screen: find the place along the weapon) */
	y = -40.0f + (y + 40.0f) / (1.35f - 0.55f * (seen + 40.0f) / 210.0f);
	int i = y < p[1][0] ? 0 : 1;
	float t = (y - p[i][0]) / (p[i + 1][0] - p[i][0]);
	*mid = p[i][1] + (p[i + 1][1] - p[i][1]) * t;
	*half = (p[i][2] + (p[i + 1][2] - p[i][2]) * t) * lean(y);
}

/* the thumb of the paw that holds from the side `s` (-1 left, 1 right): from there over the top of the weapon */
static void thumb_over(const struct canvas *c, float ox, float oy, float u, int weapon, int s, float x, float y, float to_y)
{
	float mid, half;
	gun_at(weapon, to_y, &mid, &half);
	const struct limb l[2] = {
		{ x, y, 24, mid + (float)s * half * 0.9f, to_y - 8, 19, 0, 0, 0 },
		{ mid + (float)s * half * 0.9f, to_y - 8, 19, mid + (float)s * half * 0.45f, to_y + 4, 15, 0, 1, 0 },
	};
	fur_paint(c, ox, oy, u, l, 2);
}

void cl_draw_gun(uint32_t *dst, int w, int h, int stride, int weapon, float bob, float bob_k, float kick, int loading)
{
	const struct canvas c = { dst, w, h, stride, 0 };
	float u = (float)h / 600.0f;
	/* (x, y) below: from the middle of the bottom edge, in 600ths of the height, y upwards */
	float ox = (float)w * 0.5f + cosf(bob) * 14.0f * bob_k * u;
	float oy = (float)h + (-4.0f + fabsf(sinf(bob)) * 12.0f * bob_k + (weapon == CL_W_CLAWS ? 0.0f : 34.0f * kick)) * u;
#define X(x) (ox + (x) * u)
#define Y(y) (oy - (y) * u)
#define TUBE(x0, y0, r0, x1, y1, r1, col) tube(&c, X(x0), Y(leaned(y0)), (r0) * lean(y0) * u, X(x1), Y(leaned(y1)), (r1) * lean(y1) * u, col)
	if (weapon == CL_W_CLAWS) {
		/* two paws, the claws out; a swipe brings the right one across the middle */
		for (int s = -1; s <= 1; s += 2) {
			float k = (float)s * kick > 0.0f ? fabsf(kick) : 0.0f, dx = (float)s * (208.0f - k * 210.0f), dy = 40.0f + k * 110.0f;
			paw(&c, ox, oy, u, dx + (float)s * 112.0f, -130.0f + dy * 0.3f, dx, dy, -s, 1);
		}
		return;
	}
	/* Both paws hold alike: the whole paw goes under the weapon, painted before it, so the arm shows on its own side and the four toes come out
	 * on the other; then the thumb over the top. */
	float lm, lh, rm, rh;
	gun_at(weapon, 76.0f, &lm, &lh);
	gun_at(weapon, 10.0f, &rm, &rh);
	paw(&c, ox, oy, u, -262, -100, lm + lh - 42, 52, 0, 0);
	paw(&c, ox, oy, u, 300, -140, rm - rh + 38, -8, 0, 0);
	if (weapon == CL_W_FIZZ)
		bottle(&c, ox, oy, u, loading);
	else if (weapon == CL_W_LASER) {
		laser(&c, ox, oy, u);
	} else if (weapon == CL_W_MINI) {
		/* a big drum of a body that fills the paws, six barrels in a ring that turns as it fires (`loading` counts the shots), two clamps */
		TUBE(0, -40, 104, 0, 46, 82, 0xff3a3e48u);
		TUBE(0, 30, 90, 0, 52, 86, 0xff2a2e36u);
		TUBE(0, 14, 58, 0, 24, 56, 0xffc89c3cu);
		for (int pass = 0; pass < 2; pass++)            /* (the far barrels first) */
			for (int i = 0; i < 6; i++) {
				float a = 6.2832f * (float)i / 6.0f + 0.35f * (float)(loading % 3), sx = cosf(a) * 46.0f, sy = sinf(a) * 24.0f;
				if ((sy > 0.0f) != !pass)
					continue;
				TUBE(sx, 46.0f + sy, 17, sx * 0.62f, 196.0f + sy * 0.62f, 11, pass ? 0xff6a707cu : 0xff464c58u);
				ball(&c, X(sx * 0.62f), Y(leaned(196.0f + sy * 0.62f)), 8.0f * lean(196) * u, 0xff101216u);
			}
		TUBE(0, 104, 64, 0, 116, 62, 0xff2a2e36u);
		TUBE(0, 160, 48, 0, 170, 46, 0xff2a2e36u);
	} else if (weapon == CL_W_AUTO) {
		/* a wooden stock, an iron body with its drum on the near side, a ribbed barrel */
		TUBE(0, -40, 60, 0, 20, 46, WOOD);
		TUBE(0, 14, 46, 0, 88, 34, IRON);
		TUBE(0, 26, 52, 0, 46, 52, 0xff2a2e36u);
		TUBE(0, 40, 26, 0, 58, 24, BRASS);
		TUBE(0, 84, 19, 0, 160, 13, 0xff4a505cu);              /* a long iron barrel and its muzzle */
		TUBE(0, 156, 18, 0, 166, 16, 0xff2a2e36u);
		for (int i = 0; i < 4; i++)
			TUBE(0, 98.0f + 11.0f * (float)i, 19, 0, 102.0f + 11.0f * (float)i, 19, 0xff30343cu);
		/* the drum of corks, standing out on the left side */
		ball(&c, X(-60), Y(leaned(94)), 44.0f * lean(94) * u, 0xff3a3e48u);
		ball(&c, X(-60), Y(leaned(94)), 27.0f * lean(94) * u, 0xff5a606cu);
		ball(&c, X(-60), Y(leaned(94)), 9.0f * lean(94) * u, 0xffc89c3cu);
		for (int i = 0; i < 6; i++)                     /* the corks in it */
			ball(&c, X(-60.0f + cosf((float)i) * 34.0f), Y(leaned(94.0f + sinf((float)i) * 34.0f)), 7.0f * lean(94) * u, 0xffb88a58u);
		TUBE(-44, 90, 12, -20, 86, 12, 0xff2a2e36u);
	} else {
		TUBE(0, -40, 64, 0, 68, 40, WOOD);
		barrel(&c, ox, oy, u, 0, 58, 34, 0, 160, 18, loading);
		TUBE(0, 80, 33, 0, 96, 31, IRON);               /* an iron band */
	}
	thumb_over(&c, ox, oy, u, weapon, -1, lm - lh - 34, 30, 60);
	thumb_over(&c, ox, oy, u, weapon, 1, rm + rh + 34, -10, 18);
#undef TUBE
#undef X
#undef Y
}

void cl_draw_beam(uint32_t *dst, int w, int h, int stride, float x0, float y0, float x1, float y1, float u)
{
	const struct canvas c = { dst, w, h, stride, 0 };
	rod(&c, x0, y0, 7.0f * u, x1, y1, 3.0f * u, 0xffff2818u, 1);
	rod(&c, x0, y0, 2.5f * u, x1, y1, 1.2f * u, 0xffffe0d0u, 1);
	dot(&c, x1, y1, 7.0f * u, 0xffff5030u);
	dot(&c, x1, y1, 3.0f * u, 0xfffff0e0u);
}

/* ---- the face --------------------------------------------------------------------------------------------------------- */

void cl_draw_face(uint32_t *dst, int w, int h, int stride, int x, int y, int size, int face)
{
	const struct canvas c = { dst, w, h, stride, 0 };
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
	case CL_IC_LIFT:                                               /* a floor with an arrow up and one down */
		L(3, 21, 21, 21, 1.5f);
		L(8, 4, 8, 17, 1.4f);
		L(8, 4, 4.5f, 8, 1.4f);
		L(8, 4, 11.5f, 8, 1.4f);
		L(16, 4, 16, 17, 1.4f);
		L(16, 17, 12.5f, 13, 1.4f);
		L(16, 17, 19.5f, 13, 1.4f);
		break;
	case CL_IC_STAIRS:
		L(3, 20, 9, 20, 1.3f);
		L(9, 20, 9, 14, 1.3f);
		L(9, 14, 15, 14, 1.3f);
		L(15, 14, 15, 8, 1.3f);
		L(15, 8, 21, 8, 1.3f);
		L(21, 8, 21, 3, 1.3f);
		break;
	case CL_IC_THING:
		sprite(c, cl_item_art(CL_IT_FISH), s);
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
	case CL_IC_YARD:                                               /* grass under the sun */
		L(3, 20, 21, 20, 1.3f);
		for (float x = 5.0f; x <= 19.0f; x += 3.5f) {
			L(x, 20, x - 1.5f, 14, 0.9f);
			L(x, 20, x + 1.5f, 15, 0.9f);
		}
		L(16, 6, 16.1f, 6, 3.0f);
		break;
	case CL_IC_HOUSE:                                              /* a roof, two walls, a door */
		L(3, 11, 12, 3, 1.3f);
		L(12, 3, 21, 11, 1.3f);
		L(6, 11, 6, 21, 1.2f);
		L(18, 11, 18, 21, 1.2f);
		L(6, 21, 18, 21, 1.2f);
		L(12, 21, 12, 15, 2.2f);
		break;
	case CL_IC_WINDOW:                                             /* a frame with a cross */
		L(5, 5, 19, 5, 1.2f);
		L(5, 19, 19, 19, 1.2f);
		L(5, 5, 5, 19, 1.2f);
		L(19, 5, 19, 19, 1.2f);
		L(12, 5, 12, 19, 0.8f);
		L(5, 12, 19, 12, 0.8f);
		break;
	case CL_IC_BALCONY:                                            /* a floor with a rail */
		L(3, 10, 21, 10, 1.2f);
		L(3, 19, 21, 19, 1.8f);
		for (float x = 4.0f; x <= 20.0f; x += 4.0f)
			L(x, 10, x, 19, 0.9f);
		break;
	case CL_IC_WATER:                                              /* three waves */
		for (int k = 0; k < 3; k++)
			for (int i = 0; i < 4; i++) {
				float x = 4.0f + 4.0f * (float)i, y = 7.0f + 5.0f * (float)k;
				L(x, y + (i & 1 ? -1.5f : 1.5f), x + 4.0f, y + (i & 1 ? 1.5f : -1.5f), 1.1f);
			}
		break;
	case CL_IC_ROAD:                                               /* a road into the distance */
		L(5, 21, 10, 3, 1.3f);
		L(19, 21, 14, 3, 1.3f);
		L(12, 5, 12, 8, 0.8f);
		L(12, 12, 12, 15, 0.9f);
		L(12, 19, 12, 21, 1.0f);
		break;
	case CL_IC_FENCE:                                              /* stakes on two rails */
		for (float x = 5.0f; x <= 19.0f; x += 4.7f) {
			L(x, 7, x, 21, 1.4f);
			L(x - 1.2f, 7, x, 4.5f, 0.8f);
			L(x + 1.2f, 7, x, 4.5f, 0.8f);
		}
		L(3, 11, 21, 11, 0.9f);
		L(3, 17, 21, 17, 0.9f);
		break;
	case CL_IC_PINE:
		for (int k = 0; k < 3; k++) {
			float y = 8.0f + 4.5f * (float)k, w = 4.0f + 2.0f * (float)k;
			L(12, y - 5, 12 - w, y, 1.2f);
			L(12, y - 5, 12 + w, y, 1.2f);
			L(12 - w, y, 12 + w, y, 0.9f);
		}
		L(12, 17, 12, 22, 1.8f);
		break;
	case CL_IC_TREE:                                               /* a round crown on a trunk */
		L(12, 8, 12.1f, 8, 10.0f);
		L(8, 11, 8.1f, 11, 6.0f);
		L(16, 11, 16.1f, 11, 6.0f);
		L(12, 13, 12, 22, 2.0f);
		break;
	case CL_IC_BUSH:
		L(8, 16, 8.1f, 16, 8.0f);
		L(16, 16, 16.1f, 16, 8.0f);
		L(12, 12, 12.1f, 12, 8.0f);
		L(3, 21, 21, 21, 1.0f);
		break;
	case CL_IC_EXIT:                                               /* an open gate and an arrow through it */
		L(12, 3, 20, 3, 1.3f);
		L(20, 3, 20, 21, 1.3f);
		L(12, 21, 20, 21, 1.3f);
		L(3, 12, 15, 12, 1.4f);
		L(15, 12, 11, 8, 1.2f);
		L(15, 12, 11, 16, 1.2f);
		break;
	case CL_IC_PIECE + CL_P_CHAIR:
		L(7, 3, 7, 21, 1.6f);
		L(7, 13, 18, 13, 1.8f);
		L(17, 13, 17, 21, 1.4f);
		L(7, 7, 10, 7, 1.0f);
		break;
	case CL_IC_PIECE + CL_P_LAMP:
		L(8, 4, 16, 4, 1.4f);
		L(8, 4, 5, 11, 1.4f);
		L(16, 4, 19, 11, 1.4f);
		L(5, 11, 19, 11, 1.4f);
		L(12, 11, 12, 20, 1.2f);
		L(7, 21, 17, 21, 1.6f);
		break;
	case CL_IC_PIECE + CL_P_BARREL:
		L(7, 3, 17, 3, 1.4f);
		L(7, 21, 17, 21, 1.4f);
		L(7, 3, 4, 12, 1.4f);
		L(4, 12, 7, 21, 1.4f);
		L(17, 3, 20, 12, 1.4f);
		L(20, 12, 17, 21, 1.4f);
		L(5, 8, 19, 8, 1.0f);
		L(5, 16, 19, 16, 1.0f);
		break;
	case CL_IC_PIECE + CL_P_FIRE:
		L(2, 5, 22, 5, 2.2f);
		L(5, 7, 5, 21, 2.0f);
		L(19, 7, 19, 21, 2.0f);
		L(12, 10, 9, 16, 1.4f);
		L(9, 16, 12, 20, 1.4f);
		L(12, 20, 15, 16, 1.4f);
		L(15, 16, 12, 10, 1.4f);
		break;
	case CL_IC_PIECE + CL_P_BATH:
		L(2, 11, 22, 11, 1.8f);
		L(4, 12, 6, 18, 1.4f);
		L(6, 18, 18, 18, 1.4f);
		L(18, 18, 20, 12, 1.4f);
		L(7, 19, 6, 21, 1.2f);
		L(17, 19, 18, 21, 1.2f);
		L(20, 10, 20, 4, 1.2f);
		L(20, 4, 16, 4, 1.2f);
		L(16, 4, 16, 6, 1.2f);
		break;
	case CL_IC_PIECE + CL_P_TOILET:
		L(5, 3, 9, 3, 1.4f);
		L(5, 3, 5, 12, 1.4f);
		L(9, 3, 9, 11, 1.4f);
		L(5, 12, 20, 12, 1.8f);
		L(19, 13, 15, 18, 1.4f);
		L(6, 13, 10, 18, 1.4f);
		L(10, 18, 10, 21, 1.4f);
		L(15, 18, 15, 21, 1.4f);
		L(10, 21, 15, 21, 1.4f);
		break;
	case CL_IC_PIECE + CL_P_KITCHEN:                               /* a cooker with a pot */
		L(4, 11, 20, 11, 1.8f);
		L(4, 11, 4, 21, 1.4f);
		L(20, 11, 20, 21, 1.4f);
		L(4, 21, 20, 21, 1.4f);
		L(7, 15, 17, 15, 1.0f);
		L(7, 18, 17, 18, 1.0f);
		L(8, 5, 16, 5, 1.2f);
		L(9, 5, 9, 9, 1.2f);
		L(15, 5, 15, 9, 1.2f);
		L(9, 9, 15, 9, 1.2f);
		break;
	case CL_IC_PIECE + CL_P_SOFA:
	case CL_IC_FURNISH:                                            /* a sofa */
		L(4, 8, 20, 8, 1.6f);
		L(4, 8, 4, 18, 1.6f);
		L(20, 8, 20, 18, 1.6f);
		L(4, 14, 20, 14, 1.4f);
		L(4, 18, 20, 18, 1.6f);
		L(7, 18, 7, 21, 1.2f);
		L(17, 18, 17, 21, 1.2f);
		break;
	case CL_IC_PIECE + CL_P_BED:                                   /* head board, mattress, pillow */
		L(3, 7, 3, 20, 1.6f);
		L(3, 15, 21, 15, 2.6f);
		L(21, 12, 21, 20, 1.4f);
		L(6, 11, 9, 11, 2.2f);
		break;
	case CL_IC_PIECE + CL_P_TABLE:                                 /* a table with a candle */
		L(3, 13, 21, 13, 1.8f);
		L(6, 13, 6, 21, 1.3f);
		L(18, 13, 18, 21, 1.3f);
		L(12, 8, 12, 12, 1.6f);
		L(12, 3, 12, 5, 1.8f);
		break;
	case CL_IC_PIECE + CL_P_TABLE_JUG:                             /* a table with a jug */
		L(3, 13, 21, 13, 1.8f);
		L(6, 13, 6, 21, 1.3f);
		L(18, 13, 18, 21, 1.3f);
		L(9, 5, 14, 5, 1.2f);
		L(10, 5, 9, 11, 1.2f);
		L(13, 5, 14, 11, 1.2f);
		L(9, 11, 14, 11, 1.2f);
		L(14, 6, 17, 8, 1.0f);
		L(17, 8, 14, 10, 1.0f);
		break;
	case CL_IC_PIECE + CL_P_CABINET:                               /* two doors with knobs */
		L(5, 4, 19, 4, 1.4f);
		L(5, 4, 5, 19, 1.4f);
		L(19, 4, 19, 19, 1.4f);
		L(5, 19, 19, 19, 1.4f);
		L(12, 4, 12, 19, 1.0f);
		L(10, 11, 10, 12, 1.4f);
		L(14, 11, 14, 12, 1.4f);
		L(7, 19, 7, 21, 1.2f);
		L(17, 19, 17, 21, 1.2f);
		break;
	case CL_IC_PIECE + CL_P_BOOKS:                                 /* two shelves of books */
		L(4, 3, 4, 21, 1.2f);
		L(20, 3, 20, 21, 1.2f);
		L(4, 12, 20, 12, 1.2f);
		L(4, 21, 20, 21, 1.2f);
		L(7, 6, 7, 11, 1.8f);
		L(10, 5, 10, 11, 1.6f);
		L(14, 7, 17, 11, 1.6f);
		L(8, 15, 8, 20, 1.6f);
		L(14, 14, 14, 20, 1.8f);
		L(17, 15, 17, 20, 1.4f);
		break;
	case CL_IC_PIECE + CL_P_STOVE:                                 /* a stove with its pipe and fire */
		L(5, 9, 19, 9, 1.8f);
		L(5, 9, 5, 21, 1.4f);
		L(19, 9, 19, 21, 1.4f);
		L(5, 21, 19, 21, 1.4f);
		L(15, 2, 15, 8, 2.2f);
		L(9, 14, 15, 14, 1.0f);
		L(10, 18, 12, 16, 1.4f);
		L(12, 16, 14, 18, 1.4f);
		break;
	case CL_IC_PIECE + CL_P_CRATES:                                /* one crate on two */
		for (int i = 0; i < 3; i++) {
			float x = i == 2 ? 8.0f : i ? 13.0f : 3.0f, y = i == 2 ? 4.0f : 13.0f;
			L(x, y, x + 8, y, 1.2f);
			L(x, y + 8, x + 8, y + 8, 1.2f);
			L(x, y, x, y + 8, 1.2f);
			L(x + 8, y, x + 8, y + 8, 1.2f);
			L(x, y, x + 8, y + 8, 0.9f);
		}
		break;
	case CL_IC_CLEAN:                                              /* a house with a tick */
		L(3, 11, 12, 4, 1.4f);
		L(12, 4, 21, 11, 1.4f);
		L(5, 10, 5, 20, 1.2f);
		L(19, 10, 19, 20, 1.2f);
		L(5, 20, 19, 20, 1.2f);
		L(8, 14, 11, 17, 1.6f);
		L(11, 17, 16, 11, 1.6f);
		break;
	case CL_IC_BRIDGE:                                             /* an arched deck, its rail, water under */
		L(2, 17, 7, 12, 1.8f);
		L(7, 12, 17, 12, 1.8f);
		L(17, 12, 22, 17, 1.8f);
		L(7, 7, 17, 7, 1.0f);
		L(7, 7, 7, 12, 1.0f);
		L(12, 7, 12, 12, 1.0f);
		L(17, 7, 17, 12, 1.0f);
		L(6, 19, 9, 17, 1.0f);
		L(9, 17, 12, 19, 1.0f);
		L(12, 19, 15, 17, 1.0f);
		L(15, 17, 18, 19, 1.0f);
		break;
	case CL_IC_CELLAR:                                             /* the ground, and steps down under it */
		L(2, 7, 22, 7, 1.4f);
		L(5, 7, 5, 12, 1.2f);
		L(5, 12, 10, 12, 1.2f);
		L(10, 12, 10, 16, 1.2f);
		L(10, 16, 15, 16, 1.2f);
		L(15, 16, 15, 20, 1.2f);
		L(15, 20, 20, 20, 1.2f);
		L(20, 7, 20, 20, 1.2f);
		break;
	case CL_IC_WALL:                                               /* courses of stones */
		for (float y = 6.0f; y <= 21.0f; y += 5.0f)
			L(3, y, 21, y, 1.0f);
		L(9, 6, 9, 11, 0.9f);
		L(16, 6, 16, 11, 0.9f);
		L(6, 11, 6, 16, 0.9f);
		L(13, 11, 13, 16, 0.9f);
		L(9, 16, 9, 21, 0.9f);
		L(16, 16, 16, 21, 0.9f);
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
	const struct canvas c = { big, s, s, s, 0 };
	if (icon >= CL_IC_FOE && icon < CL_IC_PIECE)
		sprite(&c, cl_foe_art(icon - CL_IC_FOE, CL_ART_FRONT), s);
	else if (icon >= CL_IC_ITEM && icon < CL_IC_FOE) {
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
