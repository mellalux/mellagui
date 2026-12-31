/* See tomtree.h. */
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "tomtree.h"
#include "wlwin.h"
#include "../src/protocol.h"
#include "../src/util.h"
#include "../src/wlc.h"
#include "../src/lang.h"

static void today(int *year, int *month, int *day)
{
	time_t t = time(NULL);
	struct tm tm;
	localtime_r(&t, &tm);
	*year = tm.tm_year + 1900;
	*month = tm.tm_mon + 1;
	*day = tm.tm_mday;
	const char *e = getenv("MELLAGUI_TOM_DATE");
	int m, d;
	if (e && sscanf(e, "%d-%d", &m, &d) == 2) {
		*month = m;
		*day = d;
	}
}

bool tree_season(void)
{
	int y, m, d;
	today(&y, &m, &d);
	return m == 12 || (m == 1 && d <= 6);
}

bool tree_path(char *out, size_t n, const char *kind)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!dir || !disp || strchr(disp, '/'))
		return false;
	int k = snprintf(out, n, "%s/mellagui-tree.%s.%s", dir, disp, kind);
	return k > 0 && (size_t)k < n;
}

int tree_left(float span, float dock_x1, int room, float *z)
{
	float x = span - TREE_W - 30.0f;
	if (room >= 0 || dock_x1 <= 0.0f) {
		if (room >= 0)
			x = (float)room;
		*z = 0.0f;
	} else {
		x = dock_x1 - TREE_W + 30.0f;   /* no room beside it: up on its right end */
	}
	return (int)LM_CLAMP(x, 0.0f, LM_MAX(span - TREE_W, 0.0f));
}

/* ---- the program --------------------------------------------------------------------------------------------------------------- */

enum { GIFT_NONE, GIFT_CLOSED, GIFT_OPEN };
static const char *const gift_name[] = { "none", "closed", "open" };

#define BAUBLES 10
#define GROUND (TREE_H - 2.0f)
#define PI_F_TREE 3.14159265f

struct bauble {
	float x, y;                     /* where it hangs */
	uint32_t rgb;
	double fell;                    /* when it came off, 0 it hangs */
	float px, py, vx, vy;           /* ... and where it is now */
};

struct tree {
	struct wlwin win;
	uint32_t settings;
	float span, dock_x1, dock_top;
	int room;                       /* the setting tom-tree */
	struct bauble b[BAUBLES];
	int gift;
	bool boxed;                     /* a cat sits in the box: it draws it */
	bool screen_off, hidden;        /* the settings screen-off and tom-hidden: nobody sees it */
	double opened;                  /* when the present was opened, 0 not in this run */
	double shown;                   /* when a click on the tree brought the parcels out, 0 they are away */
	double unwrapped[3];            /* when each parcel was opened, 0 it is closed */
	int inside[3];                  /* ... and what was in it */
	int bag[12], left;              /* what the next parcels hold: all the gifts, shuffled, taken from the end */
	uint32_t rng;
	float px, py;                   /* where the pointer is in the window: said before every `grip` */
	time_t bat_seen;
	long bat_nsec;
	double t;
};

static volatile sig_atomic_t g_end;
static void on_end(int sig) { (void)sig; g_end = 1; }

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void gift_marker(char *out, size_t n)
{
	int y, m, d;
	today(&y, &m, &d);
	const char *st = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
	char dir[PATH_MAX - 64];
	if (st && *st)
		snprintf(dir, sizeof(dir), "%s", st);
	else
		snprintf(dir, sizeof(dir), "%s/.local/state", home ? home : "");
	mkdir(dir, 0700);
	snprintf(out, n, "%s/mellagui", dir);
	mkdir(out, 0700);
	snprintf(out, n, "%s/mellagui/tom-gift-%d", dir, y);
}

/* What a parcel may hold. */
enum { G_FISH, G_HEART, G_STAR, G_MOUSE, G_YARN, G_CANE, G_BELL, G_COIN, G_MILK, G_FLAKE, G_CROWN, G_UMBRELLA, GIFTS };
static const char *const gift_kind[GIFTS] = { "fish", "heart", "star", "mouse", "yarn", "cane", "bell", "coin", "milk", "snowflake", "crown", "umbrella" };

/* The next gift out of the bag: every one of them comes before any comes again, and never the same twice in a row. */
static int gift_next(struct tree *t)
{
	if (t->left == 0) {
		int last = t->bag[0];
		bool first = t->rng == 0;
		if (first)
			t->rng = ((uint32_t)time(NULL) ^ (uint32_t)getpid() * 2654435761u) | 1u;
		for (int i = 0; i < GIFTS; i++)
			t->bag[i] = i;
		for (int i = GIFTS - 1; i > 0; i--) {
			t->rng ^= t->rng << 13;
			t->rng ^= t->rng >> 17;
			t->rng ^= t->rng << 5;
			int j = (int)(t->rng % (uint32_t)(i + 1)), v = t->bag[i];
			t->bag[i] = t->bag[j];
			t->bag[j] = v;
		}
		if (!first && t->bag[GIFTS - 1] == last) {
			t->bag[GIFTS - 1] = t->bag[0];
			t->bag[0] = last;
		}
		t->left = GIFTS;
	}
	return t->bag[--t->left];
}

/* The picture of a gift at (x, y) from its middle, about 16 to each side: is it there, and in which colour. */
static bool gift_point(int kind, float x, float y, uint32_t *c)
{
#define IN_ELL(ox, oy, rx, ry) (((x - (ox)) / (rx)) * ((x - (ox)) / (rx)) + ((y - (oy)) / (ry)) * ((y - (oy)) / (ry)) < 1.0f)
#define IN_BOX(x0, y0, x1, y1) (x >= (x0) && x < (x1) && y >= (y0) && y < (y1))
	float d = sqrtf(x * x + y * y);
	switch (kind) {
	case G_FISH:
		*c = IN_ELL(7, -2, 2, 2) ? 0x20160a : 0xffbe2e;
		return IN_ELL(0, 0, 14, 7) || (x < -11.0f && x > -23.0f && fabsf(y) < (-9.0f - x) * 0.7f);
	case G_HEART: {
		float hx = x / 13.0f, hy = -y / 13.0f, q = hx * hx + hy * hy - 1.0f;
		*c = 0xff4f6d;
		return q * q * q - hx * hx * hy * hy * hy < 0.0f;
	}
	case G_STAR: {
		float f = fabsf(fmodf(atan2f(x, -y) + 6.2831853f, 1.2566371f) / 1.2566371f - 0.5f) * 2.0f;
		*c = 0xffe14d;
		return d < 6.0f + 9.0f * f * f;
	}
	case G_MOUSE:
		if (IN_ELL(10, -2, 1.6f, 1.6f)) { *c = 0x15151a; return true; }
		if (IN_ELL(5, -8, 3, 3)) { *c = 0xf29db0; return true; }
		if (IN_ELL(5, -8, 5.5f, 5.5f) || IN_ELL(0, 0, 14, 8)) { *c = 0xa7abb8; return true; }
		if (IN_ELL(15, 1, 2.2f, 2.2f) || (x < -12.0f && x > -28.0f && fabsf(y - 4.0f - 4.0f * sinf(x * 0.3f)) < 1.6f)) { *c = 0xf29db0; return true; }
		return false;
	case G_YARN:
		if (d < 13.0f) {
			*c = fabsf(sinf((x * 0.8f + y * (x > 0.0f ? 0.6f : -0.3f)) * 0.75f)) < 0.35f ? 0xa8231f : 0xef5148;
			return true;
		}
		*c = 0xef5148;
		return x > 8.0f && x < 26.0f && fabsf(y - 10.0f - 3.0f * sinf(x * 0.45f)) < 1.6f;
	case G_CANE: {
		float r = sqrtf(x * x + (y + 8.0f) * (y + 8.0f));
		bool in = (y < -8.0f && r > 5.0f && r < 12.0f) || IN_BOX(5, -8, 12, 17) || IN_BOX(-12, -8, -5, -1);
		*c = fmodf(x + y + 100.0f, 10.0f) < 5.0f ? 0xe0322b : 0xfdf8f0;
		return in;
	}
	case G_BELL:
		if (IN_ELL(0, 13, 4, 4)) { *c = 0x9a6a10; return true; }
		if (IN_ELL(0, -15, 3.5f, 3.5f)) { *c = 0xe03e35; return true; }
		*c = x < -3.0f ? 0xffe27a : 0xf2b820;
		return (y < 0.0f && IN_ELL(0, 0, 10, 14)) || (y >= 0.0f && y < 11.0f && fabsf(x) < 10.0f + y * y * 0.05f);
	case G_COIN:
		*c = d > 11.5f ? 0xc98f0c : IN_ELL(0, 3, 6, 5) || IN_ELL(-6, -4, 2.6f, 3) || IN_ELL(0, -7, 2.6f, 3) || IN_ELL(6, -4, 2.6f, 3) ? 0xc98f0c : 0xffd23a;
		return d < 14.0f;
	case G_MILK:
		if (IN_BOX(-5, -17, 5, -11)) { *c = 0x2f6fd6; return true; }
		if (IN_BOX(-10, -2, 10, 7)) { *c = 0x57b7f2; return true; }
		*c = x < -5.0f ? 0xffffff : 0xe8eef6;
		return IN_BOX(-6, -12, 6, -5) || IN_BOX(-10, -5, 10, 17);
	case G_FLAKE: {
		float a = atan2f(y, x), arm = fabsf(fmodf(a + 6.2831853f + 0.5235988f, 1.0471976f) - 0.5235988f), off = d * sinf(arm), along = d * cosf(arm);
		*c = 0xbfe6ff;
		return d < 3.5f || (d < 16.0f && off < 1.8f) || (fabsf(along - 10.0f + off * 0.9f) < 1.6f && off < 6.0f);
	}
	case G_CROWN: {
		if (IN_ELL(0, 7, 2.8f, 2.8f)) { *c = 0xe03e35; return true; }
		if (IN_ELL(-9, 7, 2.3f, 2.3f) || IN_ELL(9, 7, 2.3f, 2.3f)) { *c = 0x2f9ee0; return true; }
		*c = 0xffc928;
		float tooth = fabsf(fmodf(x + 16.0f, 16.0f) - 8.0f);
		return IN_BOX(-16, 2, 16, 13) || (y < 2.0f && fabsf(x) < 16.0f && y > -12.0f + (8.0f - tooth) * 1.75f);
	}
	default: {                      /* an umbrella, the right way up for once */
		float u = x / 17.0f, v = (y + 1.0f) / 14.0f;
		if (v < 0.0f ? u * u + v * v < 1.0f : fabsf(u) < 1.0f && y + 1.0f < 2.5f * fabsf(sinf((u + 1.0f) * PI_F_TREE * 2.5f))) {
			*c = (int)floorf((u + 1.0f) * 2.5f) & 1 ? 0xf2e9dc : 0xd63a2f;
			return true;
		}
		*c = 0x8a6a48;
		return (fabsf(x) < 1.4f && y > -18.0f && y < 15.0f) || (y >= 12.0f && fabsf(sqrtf((x + 4.0f) * (x + 4.0f) + (y - 14.0f) * (y - 14.0f)) - 4.0f) < 1.4f && (y > 14.0f || x < 0.0f));
	}
	}
#undef IN_ELL
#undef IN_BOX
}

/* The parcels a click on the crown brings out; a click on one opens it. */
static const struct parcel {
	float x, w, h;
	uint32_t box, band;
} parcels[3] = {
	{ 66, 34, 30, 0x2f6fd6, 0xffe14d }, { 101, 39, 41, 0x2e9e57, 0xff5a4f }, { 141, 32, 25, 0x8b4fd1, 0x7fe9ff },
};

static int parcel_at(const struct tree *t)
{
	for (int i = 0; t->shown != 0 && i < 3; i++)
		if (t->px >= parcels[i].x - 2 && t->px < parcels[i].x + parcels[i].w + 2 && t->py >= GROUND - parcels[i].h - 10)
			return i;
	return -1;
}

static void say(struct tree *t)
{
	char path[PATH_MAX], tmp[PATH_MAX + 8];
	if (tree_path(path, sizeof(path), "gift")) {
		snprintf(tmp, sizeof(tmp), "%s.new", path);
		FILE *f = fopen(tmp, "we");
		if (f) {
			fprintf(f, "%s\n", gift_name[t->gift]);
			fclose(f);
			rename(tmp, path);
		}
	}
	const char *dump = getenv("MELLAGUI_TREE_DUMP");
	if (dump && *dump) {
		int fallen = 0;
		for (int i = 0; i < BAUBLES; i++)
			fallen += t->b[i].fell != 0;
		snprintf(tmp, sizeof(tmp), "%s.new", dump);
		FILE *f = fopen(tmp, "we");
		if (f) {
			fprintf(f, "gift=%s fallen=%d boxed=%d parcels=%d unwrapped=%d inside=%s,%s,%s\n", gift_name[t->gift], fallen, t->boxed, t->shown != 0,
				(t->unwrapped[0] != 0) + (t->unwrapped[1] != 0) + (t->unwrapped[2] != 0),
				t->unwrapped[0] ? gift_kind[t->inside[0]] : "-", t->unwrapped[1] ? gift_kind[t->inside[1]] : "-", t->unwrapped[2] ? gift_kind[t->inside[2]] : "-");
			fclose(f);
			rename(tmp, dump);
		}
	}
}

/* The present takes a press; the rest of the window lets everything through. */
static void set_input(struct tree *t)
{
	/* the crown takes a click (not the ground beside it: a cat there is to be picked up), the present while it is closed, and the parcels that are out */
	int r[7][4] = { { TREE_MID - 20, 10, 40, 56 }, { TREE_MID - 36, 66, 72, 48 }, { TREE_MID - 50, 114, 100, 48 } }, n = 3;
	if (t->gift == GIFT_CLOSED)
		memcpy(r[n++], (int[4]){ TREE_BOX - 29, TREE_H - 54, 58, 54 }, sizeof(r[0]));
	for (int i = 0; t->shown != 0 && i < 3; i++)
		memcpy(r[n++], (int[4]){ (int)parcels[i].x - 2, TREE_H - (int)parcels[i].h - 12, (int)parcels[i].w + 4, (int)parcels[i].h + 12 }, sizeof(r[0]));
	wlwin_input_rects(&t->win, (const int (*)[4])r, n);
}

static void put(uint32_t *px, uint32_t rgb, float k)
{
	uint32_t was = *px, out = (uint32_t)LM_MIN(255.0f * k + (float)(was >> 24) * (1.0f - k) + 0.5f, 255.0f) << 24;
	for (int j = 0; j < 3; j++) {
		int s = 16 - 8 * j;
		out |= (uint32_t)LM_MIN((float)(rgb >> s & 255u) * k + (float)(was >> s & 255u) * (1.0f - k) + 0.5f, 255.0f) << s;
	}
	*px = out;
}

static uint32_t shade(uint32_t rgb, float k)
{
	uint32_t out = 0;
	for (int s = 0; s <= 16; s += 8)
		out |= (uint32_t)LM_CLAMP((float)(rgb >> s & 255u) * k, 0.0f, 255.0f) << s;
	return out;
}

/* One point of the picture (window coordinates), over what is there. */
static void ball_at(uint32_t *px, float x, float y, float cx, float cy, float r, uint32_t rgb, float a)
{
	float dx = (x - cx) / r, dy = (y - cy) / r, q = dx * dx + dy * dy;
	if (q >= 1.0f)
		return;
	float lit = 0.55f + 0.65f * LM_MAX(1.0f - ((dx + 0.35f) * (dx + 0.35f) + (dy + 0.4f) * (dy + 0.4f)) * 0.6f, 0.0f);
	put(px, shade(rgb, lit), a * LM_MIN((1.0f - q) * r * 0.8f, 1.0f));
}

static void paint_point(const struct tree *t, uint32_t *px, float x, float y)
{
	const float cx = TREE_MID;
	float root = LM_CLAMP((y - (GROUND - 13.0f)) / 13.0f, 0.0f, 1.0f);      /* at the ground the trunk widens into its roots */
	float foot = 9.0f + 13.0f * root * root * (0.82f + 0.18f * cosf((x - cx) * 0.55f));
	if (fabsf(x - cx) < foot && y > 190.0f && y < GROUND)
		put(px, shade(0x6b4a2b, 1.1f - 0.03f * (x - cx + 9.0f)), 1.0f);
	static const float tier[3][3] = { { 98.0f, 202.0f, 66.0f }, { 58.0f, 150.0f, 53.0f }, { 22.0f, 98.0f, 39.0f } };      /* top, bottom, half width */
	for (int i = 0; i < 3; i++) {
		float u = (y - tier[i][0]) / (tier[i][1] - tier[i][0]);
		if (u < 0.0f)
			continue;
		float droop = 7.0f * fabsf(sinf((x - cx) * 0.16f));
		if (y > tier[i][1] - droop)
			continue;
		float half = tier[i][2] * u + 2.5f * sinf(y * 0.55f + (float)i);
		if (fabsf(x - cx) > half)
			continue;
		float grain = sinf(x * 1.7f + y * 0.6f) * sinf(y * 1.3f - x * 0.4f);
		float lit = (0.78f - 0.30f * (x - cx) / tier[i][2] + 0.16f * grain) * (0.72f + 0.38f * u);
		put(px, shade(0x1f7a3a, lit), 1.0f);
	}
	for (int i = 0; i < 16; i++) {                  /* the lights */
		float ly = 48.0f + (float)i * 9.6f, lx = cx + sinf((float)i * 2.1f) * (ly - 22.0f) * 0.33f;
		float dx = x - lx, dy = y - ly, q = dx * dx + dy * dy;
		if (q > 90.0f)
			continue;
		static const uint32_t col[4] = { 0xffe14d, 0xff6a5f, 0x6fd8ff, 0xffa53a };
		float on = 0.55f + 0.45f * sinf((float)t->t * (1.6f + 0.23f * (float)(i % 5)) + (float)i * 1.9f);
		put(px, col[i & 3], q < 5.0f ? 0.6f + 0.4f * on : 0.30f * on * (1.0f - q / 90.0f));
	}
	for (int i = 0; i < BAUBLES; i++) {
		const struct bauble *b = &t->b[i];
		if (!b->fell)
			ball_at(px, x, y, b->x, b->y, 7.0f, b->rgb, 1.0f);
		else
			ball_at(px, x, y, b->px, b->py, 7.0f, b->rgb, LM_CLAMP(7.0f - (float)(t->t - b->fell), 0.0f, 1.0f));
	}
	float sx = x - cx, sy = y - 17.0f, ang = atan2f(sx, -sy), d = sqrtf(sx * sx + sy * sy);       /* the star */
	float f = fabsf(fmodf(ang + 6.2831853f, 1.2566371f) / 1.2566371f - 0.5f) * 2.0f;
	if (d < 7.0f + 10.0f * f * f)
		put(px, shade(0xffd23a, 1.15f - d * 0.025f), 1.0f);
	if (t->gift != GIFT_NONE && !t->boxed) {
		float bx = x - TREE_BOX, top = GROUND - 38.0f;
		bool open = t->gift == GIFT_OPEN;
		if (fabsf(bx) < 27.0f && y >= top && y < GROUND) {
			uint32_t c = fabsf(bx) < 5.0f ? 0xf2c230 : 0xc8322b;
			if (open && y < top + 7.0f)
				c = 0x5a1512;           /* one looks into it */
			put(px, shade(c, 1.05f - 0.006f * (bx + 27.0f)), 1.0f);
		}
		if (!open) {
			if (fabsf(bx) < 29.0f && y >= top - 9.0f && y < top)
				put(px, fabsf(bx) < 5.0f ? 0xffd84a : 0xe03e35, 1.0f);
			for (int s = -1; s <= 1; s += 2) {
				float ex = (bx - 10.0f * (float)s) / 10.0f, ey = (y - top + 15.0f) / 6.5f, q = ex * ex + ey * ey;
				if (q < 1.0f && q > 0.25f)
					put(px, 0xf2c230, 1.0f);
			}
		}
	}
	if (t->opened != 0 && t->t - t->opened < 5.0) {         /* the surprise: confetti, and a golden fish that leaps out */
		float s = (float)(t->t - t->opened), fade = LM_CLAMP(5.0f - s, 0.0f, 1.0f);
		for (int i = 0; i < 40; i++) {
			float a = -1.5708f + 1.1f * sinf((float)i * 12.9898f), v = 120.0f + 90.0f * fabsf(sinf((float)i * 78.233f));
			float px_ = TREE_BOX + cosf(a) * v * s * 0.7f, py_ = GROUND - 40.0f + sinf(a) * v * (1.0f - expf(-1.6f * s)) / 1.0f + 38.0f * s * s * 0.5f;
			if (fabsf(x - px_) < 2.6f && fabsf(y - py_) < 1.6f + 1.4f * fabsf(sinf(s * 6.0f + (float)i))) {
				static const uint32_t col[5] = { 0xff5fd2, 0x55e6ff, 0xffe14d, 0x8dff6a, 0xff6a3a };
				put(px, col[i % 5], fade);
			}
		}
		float k = s / 2.6f;
		if (k < 1.0f) {
			float fx = TREE_BOX + 30.0f * k, fy = GROUND - 40.0f - 130.0f * 4.0f * k * (1.0f - k);
			float tilt = -1.2f + 2.4f * k, c = cosf(tilt), n = sinf(tilt);
			float u = (x - fx) * c + (y - fy) * n, w = -(x - fx) * n + (y - fy) * c;
			bool body = (u / 19.0f) * (u / 19.0f) + (w / 9.0f) * (w / 9.0f) < 1.0f;
			bool tail = u < -15.0f && u > -31.0f && fabsf(w) < (-13.0f - u) * 0.7f;
			if (body || tail)
				put(px, (u - 10.0f) * (u - 10.0f) + (w + 2.5f) * (w + 2.5f) < 5.0f ? 0x20160a : shade(0xffbe2e, 1.05f - 0.03f * w), 1.0f);
		}
	}
}

static void paint_parcels(const struct tree *t, uint32_t *px, float x, float y)
{
	for (int i = 0; i < 3; i++) {
		float s = LM_CLAMP((float)(t->t - t->shown - 0.09 * i) / 0.45f, 0.0f, 1.0f);
		if (s <= 0.0f)
			continue;
		float k = 1.0f + 2.7f * (s - 1.0f) * (s - 1.0f) * (s - 1.0f) + 1.7f * (s - 1.0f) * (s - 1.0f);      /* a little too big, then right */
		float w = parcels[i].w * k, h = parcels[i].h * k, mid = parcels[i].x + parcels[i].w * 0.5f, top = GROUND - h;
		float u = x - mid;
		bool open = t->unwrapped[i] != 0;
		if (fabsf(u) < w * 0.5f && y >= top && y < GROUND)
			put(px, open && y < top + 6.0f ? shade(parcels[i].box, 0.35f) : shade(fabsf(u) < 3.5f ? parcels[i].band : parcels[i].box, 1.08f - 0.30f * (u / w + 0.5f)), 1.0f);
		if (!open) {
			for (int e = -1; e <= 1; e += 2) {
				float ex = (u - 6.5f * (float)e) / 7.0f, ey = (y - top + 4.0f) / 4.6f, q = ex * ex + ey * ey;
				if (q < 1.0f && q > 0.2f)
					put(px, parcels[i].band, 1.0f);
			}
			continue;
		}
		float age = (float)(t->t - t->unwrapped[i]), fade = LM_CLAMP(4.0f - age, 0.0f, 1.0f);
		if (fade <= 0.0f)
			continue;
		for (int j = 0; j < 24; j++) {          /* confetti ... */
			float a = -1.5708f + 0.9f * sinf((float)j * 12.9898f), v = 90.0f + 70.0f * fabsf(sinf((float)j * 78.233f));
			float cx = mid + cosf(a) * v * age * 0.6f, cy = top + sinf(a) * v * (1.0f - expf(-1.6f * age)) + 30.0f * age * age * 0.5f;
			if (fabsf(x - cx) < 2.4f && fabsf(y - cy) < 1.5f + 1.3f * fabsf(sinf(age * 6.0f + (float)j))) {
				static const uint32_t col[5] = { 0xff5fd2, 0x55e6ff, 0xffe14d, 0x8dff6a, 0xff6a3a };
				put(px, col[j % 5], fade);
			}
		}
		/* ... and what was in it, rising out */
		float up = 1.0f - expf(-2.2f * age);
		uint32_t c;
		if (gift_point(t->inside[i], u, y - (top - 6.0f - 48.0f * up), &c))
			put(px, c, fade);
	}
}

/* Said by the compositor just before a `grip`: where in the window the press is. */
static void on_pointer(struct wlwin *win, int x, int y, bool over)
{
	(void)over;
	struct tree *t = win->data;
	t->px = (float)x;
	t->py = (float)y;
}

static void paint(struct wlwin *win)
{
	struct tree *t = win->data;
	memset(win->pixels, 0, (size_t)win->pw * (size_t)win->ph * 4);
	float sx = (float)win->pw / TREE_W, sy = (float)win->ph / TREE_H;
	for (int py = 0; py < win->ph; py++)
		for (int px = 0; px < win->pw; px++)
		{
			uint32_t *at = &win->pixels[(size_t)py * (size_t)win->pw + (size_t)px];
			float x = ((float)px + 0.5f) / sx, y = ((float)py + 0.5f) / sy;
			paint_point(t, at, x, y);
			if (t->shown != 0)
				paint_parcels(t, at, x, y);
		}
}

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
	(void)c; (void)id;
	struct tree *t = data;
	if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE || !args[0].s || !args[1].s)
		return;
	if (!strcmp(args[0].s, "tom-tree")) {
		t->room = atoi(args[1].s);
	} else if (!strcmp(args[0].s, "screen-off")) {
		t->screen_off = !strcmp(args[1].s, "1");
	} else if (!strcmp(args[0].s, "tom-hidden")) {
		t->hidden = !strcmp(args[1].s, "1");
	} else if (!strcmp(args[0].s, "tom-span")) {
		t->span = (float)atoi(args[1].s);
	} else if (!strcmp(args[0].s, "tom-dock")) {
		int x0 = 0, x1 = 0, top = 0;
		if (sscanf(args[1].s, "%d,%d,%d", &x0, &x1, &top) == 3) {
			t->dock_x1 = (float)x1;
			t->dock_top = (float)top;
		}
	}
}

/* Does anything move besides the lights? */
static bool moving(const struct tree *t)
{
	if (t->opened != 0 && t->t - t->opened < 5.2)
		return true;
	if (t->shown != 0 && t->t - t->shown < 1.0)
		return true;
	for (int i = 0; i < 3; i++)
		if (t->unwrapped[i] != 0 && t->t - t->unwrapped[i] < 4.2)
			return true;
	for (int i = 0; i < BAUBLES; i++)
		if (t->b[i].fell != 0 && t->t - t->b[i].fell < 7.2)
			return true;
	return false;
}

static void on_global(struct wlwin *win, uint32_t name, const char *iface, uint32_t ver)
{
	(void)ver;
	struct tree *t = win->data;
	if (!strcmp(iface, "mellagui_settings_v1"))
		t->settings = wlc_bind(win->c, win->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, t);
}

static void on_grip(struct wlwin *win, int how)
{
	struct tree *t = win->data;
	if (how != 2)
		return;
	int i = parcel_at(t);
	bool present = t->gift == GIFT_CLOSED && t->px < TREE_BOX + 30 && t->py >= TREE_H - 56;
	if (!present) {
		t->t = now_s();
		if (i >= 0) {
			if (t->unwrapped[i] == 0) {
				t->inside[i] = gift_next(t);
				t->unwrapped[i] = t->t;
			}
		} else {                        /* the crown: the parcels come out (wrapped), or go back */
			t->shown = t->shown != 0 ? 0 : t->t;
			memset(t->unwrapped, 0, sizeof(t->unwrapped));
			set_input(t);
		}
		win->redraw = true;
		say(t);
		return;
	}
	char path[PATH_MAX];
	gift_marker(path, sizeof(path));
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd >= 0)
		close(fd);
	t->gift = GIFT_OPEN;
	t->opened = now_s();
	t->t = t->opened;
	set_input(t);
	say(t);
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			char prog[PATH_MAX + 32];
			ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
			char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
			strcpy(slash ? slash + 1 : prog, "mellagui-notify");
			setenv("MELLAGUI_NOTIFY_FROM", "Tom", 1);
			execl(prog, prog, tr("Merry Christmas!"), tr("A golden fish, from Tom. He would like the box back."), (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void bauble_drop(struct tree *t)
{
	int best = -1;
	for (int i = 0; i < BAUBLES; i++)               /* the lowest one that hangs: that is what a cat reaches */
		if (!t->b[i].fell && (best < 0 || t->b[i].y > t->b[best].y))
			best = i;
	if (best < 0)
		return;
	struct bauble *b = &t->b[best];
	b->fell = t->t;
	b->px = b->x;
	b->py = b->y;
	b->vx = -55.0f + 9.0f * (float)best;
	b->vy = -60.0f;
	say(t);
}

int tree_main(void)
{
	static struct tree t;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint, .pet_pointer = on_pointer, .grip = on_grip };
	static const struct { float x, y; uint32_t rgb; } hang[BAUBLES] = {
		{ 74, 186, 0xd63a2f }, { 148, 188, 0x2f6fd6 }, { 110, 178, 0xf2c230 }, { 88, 138, 0x2f6fd6 }, { 136, 140, 0xd63a2f },
		{ 112, 120, 0xb04fd6 }, { 97, 88, 0xf2c230 }, { 128, 92, 0x2fb45a }, { 111, 64, 0xd63a2f }, { 116, 160, 0x2fb45a },
	};
	for (int i = 0; i < BAUBLES; i++)
		t.b[i] = (struct bauble){ .x = hang[i].x, .y = hang[i].y, .rgb = hang[i].rgb };
	char path[PATH_MAX], alive[PATH_MAX], bat[PATH_MAX], box[PATH_MAX];
	if (!tree_path(path, sizeof(path), "lock") || !tree_path(alive, sizeof(alive), "alive") || !tree_path(bat, sizeof(bat), "bat") || !tree_path(box, sizeof(box), "box"))
		return 1;
	int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return 0;               /* (there is one) */
	struct stat st;
	if (!stat(bat, &st)) {
		t.bat_seen = st.st_mtim.tv_sec;
		t.bat_nsec = st.st_mtim.tv_nsec;
	}
	t.win.data = &t;
	t.room = -1;
	wlwin_argb();
	if (wlwin_connect(&t.win, "mellagui-tree", &ops, &t) < 0)
		return 1;
	if (!t.settings)
		return 1;
	wlc_roundtrip(t.win.c);
	if (wlwin_open(&t.win, N_("Christmas tree"), "mellagui.tree", TREE_W, TREE_H, TREE_W, TREE_H) < 0)
		return 1;
	signal(SIGCHLD, SIG_DFL);
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	int gift = -1, placed = -1, placed_z = -1;
	double looked = 0.0, last = now_s(), drawn = 0.0;
	while (!g_end && wlwin_step(&t.win, t.screen_off || t.hidden ? 400 : moving(&t) ? 80 : 200)) {
		double now = now_s();
		float dt = (float)LM_MIN(now - last, 0.1);
		last = t.t = now;
		if (now - looked >= 0.4) {
			looked = now;
			time_t wall = time(NULL);
			if (!tree_season() || stat(alive, &st) || wall - st.st_mtime > TREE_ALIVE_S)
				break;
			int y, m, d;
			today(&y, &m, &d);
			char marker[PATH_MAX];
			gift_marker(marker, sizeof(marker));
			t.gift = m != 12 || d < 24 || d > 26 ? GIFT_NONE : access(marker, F_OK) ? GIFT_CLOSED : GIFT_OPEN;
			bool boxed = !stat(box, &st) && wall - st.st_mtime <= 3;
			if (t.gift != gift || boxed != t.boxed) {
				gift = t.gift;
				t.boxed = boxed;
				set_input(&t);
				say(&t);
			}
			if (!stat(bat, &st) && (st.st_mtim.tv_sec != t.bat_seen || st.st_mtim.tv_nsec != t.bat_nsec)) {
				t.bat_seen = st.st_mtim.tv_sec;
				t.bat_nsec = st.st_mtim.tv_nsec;
				bauble_drop(&t);
			}
		}
		for (int i = 0; i < BAUBLES; i++) {
			struct bauble *b = &t.b[i];
			if (!b->fell)
				continue;
			if (now - b->fell > 120.0) {            /* somebody hung it up again */
				b->fell = 0;
				say(&t);
				continue;
			}
			b->vy += 700.0f * dt;
			b->px += b->vx * dt;
			b->py += b->vy * dt;
			if (b->py > GROUND - 7.0f) {
				b->py = GROUND - 7.0f;
				b->vy = b->vy > 70.0f ? -b->vy * 0.42f : 0.0f;
				b->vx *= 0.94f;
			}
			b->px = LM_CLAMP(b->px, 8.0f, TREE_W - 8.0f);
		}
		float z = t.dock_top;
		int x = tree_left(t.span, t.dock_x1, t.room, &z);
		if (z <= 0.0f)
			z = 6.0f;               /* on the floor (its foot is 2 px up in the window):: a little up from the screen's edge */
		if (t.span > 1.0f && (x != placed || (int)z != placed_z)) {
			placed = x;
			placed_z = (int)z;
			wlwin_place_self(&t.win, x, (int)z);
		}
		/* wlwin_step comes back for every event, the last picture's frame callback too: the pace is kept here */
		if (!t.screen_off && !t.hidden && now - drawn >= (moving(&t) ? 0.075 : 0.19)) {
			drawn = now;
			t.win.redraw = true;
		}
	}
	wlwin_destroy(&t.win);
	return 0;
}
