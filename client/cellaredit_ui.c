/* cellaredit_ui.c - see cellaredit_ui.h. */
#include "cellaredit_ui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cellarart.h"
#include "cellarview.h"
#include "font.h"
#include "keymap.h"
#include "theme.h"
#include "uikit.h"
#include "wlcard.h"
#include "wltext.h"
#include "../src/lang.h"

#define CELL_W 62               /* a button with an icon on the tools card */
#define CELL_H 50
#define ICON 26
#define COLS 4
#define CARD_PAD 10
#define CARD_W (COLS * CELL_W + 2 * CARD_PAD)
#define TITLE_H 30
#define STATUS_H 22
#define ROW_H 24
#define LEVELS_MAX 99

enum { T_SELECT, T_ROOM, T_DOOR, T_LIFT, T_STAIRS, T_THING, T_ENEMY, T_START, T_ERASE, T_YARD, T_HOUSE, T_WINDOW, T_BALCONY, T_WATER, T_ROAD, T_FENCE, T_PINE, T_TREE, T_BUSH, T_EXIT, T_WALL, T_CELLAR, T_FURN, T_SITE, T_BRIDGE, T_N };
enum { B_TOOL = 1, B_NEW, B_PREV, B_NEXT, B_SAVE, B_UNDO, B_PLAY, B_BACK, B_FLOOR, B_HEIGHT, B_TOP, B_LIGHT, B_STYLE, B_KIND, B_KEY, B_DELETE, B_THING,
       B_FOE, B_FROM, B_REDO, B_NAME, B_REMOVE, B_ZOOM, B_STOREY, B_HSTOREYS, B_HSTYLE, B_HOW, B_TAB, B_HROOF, B_WWIDE, B_WSILL, B_WHIGH, B_DELHOUSE, B_RADIUS, B_MODE, B_WIDTH, B_PIECE, B_SITEDEL, B_GROUP, B_MAT, B_HELP };
enum { D_NONE, D_NEW, D_MOVE, D_EDGE, D_CORNER, D_PAN, D_ITEM, D_FOE, D_PLANT, D_WINDOW, D_STROKE, D_PIECE, D_BRIDGE, D_TURN, D_HOUSE };

static const char *const k_tools[T_N] = { N_("Select"), N_("Room"), N_("Door"), N_("Lift"), N_("Stairs"), N_("Thing"), N_("Enemy"), N_("Start"), N_("Erase"), N_("Land"), N_("House"), N_("Window"), N_("Balcony"), N_("Water"), N_("Path"), N_("Fence"), N_("Pine"), N_("Tree"), N_("Bush"), N_("Exit"), N_("Wall"), N_("Cellar"), N_("Furnish"), N_("Clean"), N_("Bridge") };
static const int k_icons[T_N] = { CL_IC_SELECT, CL_IC_ROOM, CL_IC_DOOR, CL_IC_LIFT, CL_IC_STAIRS, CL_IC_THING, CL_IC_ENEMY, CL_IC_START, CL_IC_ERASE, CL_IC_YARD,
	CL_IC_HOUSE, CL_IC_WINDOW, CL_IC_BALCONY, CL_IC_WATER, CL_IC_ROAD, CL_IC_FENCE, CL_IC_PINE, CL_IC_TREE, CL_IC_BUSH, CL_IC_EXIT, CL_IC_WALL, CL_IC_CELLAR, CL_IC_FURNISH, CL_IC_CLEAN, CL_IC_BRIDGE };
/* the card's groups of tools; Select and Erase are in each */
#define TABS 3
#define TAB_TOOLS 12
static const char *const k_tabs[TABS] = { N_("Land"), N_("Building"), N_("Things") };
static const int k_group[TABS][TAB_TOOLS] = {
	{ T_SELECT, T_ERASE, T_YARD, T_ROAD, T_WATER, T_BRIDGE, T_FENCE, T_PINE, T_TREE, T_BUSH, -1, -1 },
	{ T_SELECT, T_ERASE, T_HOUSE, T_WALL, T_ROOM, T_DOOR, T_WINDOW, T_BALCONY, T_STAIRS, T_LIFT, T_CELLAR, -1 },
	{ T_SELECT, T_ERASE, T_THING, T_FURN, T_ENEMY, T_START, T_EXIT, T_SITE, -1, -1, -1, -1 },
};
static const char *const k_styles[CL_ST_N] = { N_("Brick"), N_("Stone"), N_("Racks"), N_("Coal"), N_("Metal"), N_("Earth"), N_("Garden"), N_("Path"), N_("House"), N_("Logs"), N_("Deck"), N_("Water"), N_("Land"), N_("Road"), N_("Fence"), N_("Wall"), N_("Cobble path"), N_("Gravel path"), N_("Sand path"), N_("Stone path"), N_("Brick path"), N_("Plank path") };
static const uint32_t k_style_rgb[CL_ST_N] = { 0x8a4a38u, 0x6e6a62u, 0x2e5a40u, 0x34343cu, 0x7a6258u, 0x685038u, 0x4c7a34u, 0x8c887cu, 0xc4b290u, 0x96683eu, 0xa8804cu, 0x2e6a9au, 0x3f6a2cu, 0x9a8460u, 0x8a5a30u, 0x8c887cu, 0x8c8880u, 0xa8a49cu, 0xc4aa76u, 0x7c786eu, 0x8a4a38u, 0x96683eu };
/* what a path or a bridge can be laid with */
static const int k_roads[] = { CL_ST_ROAD, CL_ST_COBBLE_ROAD, CL_ST_GRAVEL_ROAD, CL_ST_SAND_ROAD, CL_ST_STONE_ROAD, CL_ST_BRICK_ROAD, CL_ST_PLANK_ROAD };
static const char *const k_road_names[] = { N_("Earth"), N_("Cobbles"), N_("Gravel"), N_("Sand"), N_("Stone"), N_("Brick"), N_("Planks") };
#define N_ROADS ((int)(sizeof k_roads / sizeof k_roads[0]))
static const char *const k_kinds[] = { N_("Room"), N_("Door"), N_("Lift"), N_("Exit"), N_("Window") };
static const char *const k_keys[] = { N_("no key"), N_("brass"), N_("red") };
static const char *const k_hows[] = { N_("opens: as fits"), "swings", "slides", "rises" };

static int door_how(const struct cl_room *r) { return r->top == 1.0f || r->top == 2.0f || r->top == 3.0f ? (int)r->top : CL_DOOR_AUTO; }
static const char *const k_foes[CL_F_N] = { N_("Mouse"), N_("Rat"), N_("Thrower"), N_("Ghost") };
static const char *const k_froms[CL_SKILLS] = { N_("Kitten up"), N_("Cat up"), N_("Tiger only") };
static const char *const k_pieces[CL_P_N] = { N_("Bed"), N_("Table and candle"), N_("Table and jug"), N_("Sofa and rug"), N_("Cabinet"), N_("Bookshelf"), N_("Stove"), N_("Crates"),
	N_("Chair"), N_("Lamp"), N_("Barrel"), N_("Fireplace"), N_("Bathtub"), N_("Toilet"), N_("Cooker") };
static const uint32_t k_piece_rgb[CL_P_N] = { 0xc05048u, 0xb07838u, 0xb07838u, 0x60884cu, 0x885830u, 0x7c4c6cu, 0x707478u, 0xa89050u,
	0x8a6038u, 0xc8a040u, 0x8c5830u, 0xa84830u, 0x6890b0u, 0x8890a0u, 0x808890u };
/* what the Thing tool offers: a kind, and for a key which */
static const struct {
	const char *name, *mark;
	int kind, key;
} k_things[] = {
	{ N_("Brass key"), "K", CL_IT_KEY, CL_KEY_BRASS }, { N_("Red key"), "K", CL_IT_KEY, CL_KEY_RED }, { N_("Fish"), "f", CL_IT_FISH, 0 },
	{ N_("Milk"), "M", CL_IT_MILK, 0 }, { N_("Corks"), "c", CL_IT_CORKS, 0 }, { N_("Bottles"), "b", CL_IT_BOTTLES, 0 }, { N_("Laser"), "L", CL_IT_LASER, 0 },
	{ N_("Champagne"), "F", CL_IT_FIZZ, 0 }, { N_("Automatic"), "A", CL_IT_AUTO, 0 },
	{ N_("Minigun"), "G", CL_IT_MINI, 0 },
};
#define N_THINGS ((int)(sizeof k_things / sizeof k_things[0]))

/* ---- the files ------------------------------------------------------------------------------------------------------- */

static bool own_path(char *out, size_t n, int number, bool make)
{
	const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
	char dir[PATH_MAX];
	if (x && *x)
		snprintf(dir, sizeof dir, "%s", x);
	else if (h && *h)
		snprintf(dir, sizeof dir, "%s/.local/share", h);
	else
		return false;
	static const char *const parts[] = { "", "/mellagui", "/cellar" };
	for (int i = 0; i < 3; i++) {
		size_t len = strlen(dir);
		snprintf(dir + len, sizeof dir - len, "%s", parts[i]);
		if (make)
			mkdir(dir, 0700);
	}
	return (size_t)snprintf(out, n, "%s/level-%d.lvl", dir, number) < n;
}

static bool there(int number)
{
	char path[PATH_MAX];
	return own_path(path, sizeof path, number, false) && access(path, F_OK) == 0;
}

/* the game's own level as it comes with the program: beside the build, or where `make install` put it */
static bool shipped_path(char *out, size_t n)
{
	char exe[PATH_MAX];
	ssize_t len = readlink("/proc/self/exe", exe, sizeof exe - 1);
	if (len <= 0)
		return false;
	exe[len] = '\0';
	char *slash = strrchr(exe, '/');
	if (!slash)
		return false;
	*slash = '\0';
	static const char *const at[] = { "../data/cellar", "../share/mellagui/cellar" };
	for (int i = 0; i < 2; i++)
		if ((size_t)snprintf(out, n, "%s/%s/level-0.lvl", exe, at[i]) < n && access(out, R_OK) == 0)
			return true;
	return false;
}

/* level 0 is the game itself: put into one's own folder when it is not there, to be played and changed there */
static void give_level0(void)
{
	static struct cl_design d;
	char from[PATH_MAX], to[PATH_MAX], err[160];
	if (!there(0) && shipped_path(from, sizeof from) && own_path(to, sizeof to, 0, true) && ce_load(&d, from, err, sizeof err))
		ce_save(&d, to, err, sizeof err);
}

static void undo_clear(struct ced *e)
{
	while (e->undos)
		free(e->undo[--e->undos]);
	while (e->redos)
		free(e->redo[--e->redos]);
}

static void read_in(struct ced *e)
{
	char err[160];
	undo_clear(e);
	e->dirty = e->locked = false;
	e->sel = -1;
	e->house = false;
	e->in_turn = -1;
	e->drag = D_NONE;
	e->placed = e->naming = e->sure = e->rounding = e->judged = false;
	e->msg[0] = '\0';
	if (access(e->path, F_OK) != 0) {
		ce_meadow(&e->d);
		snprintf(e->msg, sizeof e->msg, tr("A new level: a meadow. Put houses, paths, water and trees on it, then Play."));
	} else if (!ce_load(&e->d, e->path, err, sizeof err)) {
		ce_new(&e->d);
		e->locked = true;
		snprintf(e->msg, sizeof e->msg, tr("%s The file is left as it is."), err);
	}
	ce_centre(&e->d);                       /* (written only if something is changed) */
}

static void open_number(struct ced *e, int number)
{
	e->number = number;
	own_path(e->path, sizeof e->path, number, false);
	read_in(e);
}

void ced_open(struct ced *e, const char *path)
{
	undo_clear(e);
	e->zoom = 0;
	e->thing = 2;
	e->storey = 0;
	e->house_storeys = 2;
	e->win_w = 1.2f;
	e->river_w = 3.0f;
	e->path_w = 2.0f;
	e->bridge_w = 3.0f;
	e->bridge_mat = N_ROADS - 1;                    /* (planks) */
	e->win_sill = CL_SILL;
	e->win_h = CL_PANE;
	e->house_logs = 0;
	e->from = e->foe = 0;
	e->tool = T_SELECT;
	e->hover = -1;
	if (path) {
		e->number = -1;
		snprintf(e->path, sizeof e->path, "%s", path);
		read_in(e);
		return;
	}
	give_level0();
	int first = 0;
	for (int i = LEVELS_MAX; i >= 0; i--)
		if (there(i))
			first = i;
	open_number(e, e->number >= 0 && there(e->number) ? e->number : first); /* (the one that was up last) */
}

bool ced_keep(struct ced *e)
{
	char err[160], dir[PATH_MAX];
	if (!e->dirty)
		return true;
	if (e->locked) {
		snprintf(e->msg, sizeof e->msg, tr("Not saved: the file could not be read and is left as it is. New makes another."));
		return false;
	}
	if (e->number >= 0)
		own_path(dir, sizeof dir, e->number, true);             /* (makes the folder) */
	if (!ce_save(&e->d, e->path, err, sizeof err)) {
		snprintf(e->msg, sizeof e->msg, "%s", err);
		return false;
	}
	e->dirty = false;
	return true;
}

bool ced_own_load(int number, struct cl_design *d)
{
	char path[PATH_MAX], err[160];
	if (number < 0 || number > LEVELS_MAX)
		return false;
	if (!number)
		give_level0();
	if (there(number) && own_path(path, sizeof path, number, false) && ce_load(d, path, err, sizeof err) && !ce_check(d, NULL))
		return true;
	/* (the game is always there: one's own copy taken away or spoilt, the program's) */
	return !number && shipped_path(path, sizeof path) && ce_load(d, path, err, sizeof err);
}

int ced_own_next(int after)
{
	static struct cl_design d;
	for (int i = after + 1; i <= LEVELS_MAX; i++)
		if (ced_own_load(i, &d))
			return i;
	return 0;
}

void ced_show(struct ced *e, int number)
{
	ced_keep(e);
	e->storey = 0;
	e->zoom = 0;
	open_number(e, number);
}

void ced_close(struct ced *e)
{
	ced_keep(e);
	undo_clear(e);
}

/* ---- changes --------------------------------------------------------------------------------------------------------- */

static void stack_push(struct cl_design **stack, int *n, const struct cl_design *d)
{
	struct cl_design *copy = malloc(sizeof *copy);
	if (!copy)
		return;
	*copy = *d;
	if (*n == CED_UNDO) {
		free(stack[0]);
		memmove(stack, stack + 1, (size_t)(--*n) * sizeof stack[0]);
	}
	stack[(*n)++] = copy;
}

/* before a change: `d` is how it was; what was taken back is gone with it */
static void undo_push(struct ced *e, const struct cl_design *d)
{
	stack_push(e->undo, &e->undos, d);
	while (e->redos)
		free(e->redo[--e->redos]);
	e->dirty = true;
}

static void undo_step(struct ced *e, bool again)
{
	struct cl_design **from = again ? e->redo : e->undo, **to = again ? e->undo : e->redo;
	int *nf = again ? &e->redos : &e->undos, *nt = again ? &e->undos : &e->redos;
	if (!*nf) {
		snprintf(e->msg, sizeof e->msg, again ? tr("Nothing to do again.") : tr("Nothing to take back."));
		return;
	}
	struct cl_design *d = from[--*nf];
	stack_push(to, nt, &e->d);
	e->d = *d;
	free(d);
	e->sel = -1;
	e->dirty = true;
}

/* ---- where ----------------------------------------------------------------------------------------------------------- */

static float to_x(const struct ced *e, double px) { return e->vx + (float)px / e->zoom; }
static float to_y(const struct ced *e, double py) { return e->vy + (float)py / e->zoom; }
static int at_x(const struct ced *e, float x) { return (int)lroundf((x - e->vx) * e->zoom); }
static int at_y(const struct ced *e, float y) { return (int)lroundf((y - e->vy) * e->zoom); }

static float snap(float v, float step)
{
	v = roundf(v / step) * step;
	return v < CE_GRID ? CE_GRID : v > CE_FAR ? CE_FAR : v;
}

/* what lies or stands at height z is drawn and picked on this storey */
static bool here(const struct ced *e, float z) { return (int)floorf((z + 0.4f) / CL_STOREY) == e->storey; }

static int item_at(const struct ced *e, float x, float y)
{
	for (int i = e->d.items - 1; i >= 0; i--)
		if (here(e, e->d.item[i].z) && hypotf(e->d.item[i].x - x, e->d.item[i].y - y) < 0.35f)
			return i;
	return -1;
}

static int foe_at_point(const struct ced *e, float x, float y)
{
	for (int i = e->d.foes - 1; i >= 0; i--)
		if (here(e, e->d.foe[i].z) && hypotf(e->d.foe[i].x - x, e->d.foe[i].y - y) < 0.35f)
			return i;
	return -1;
}

/* ---- the picture ----------------------------------------------------------------------------------------------------- */

static void line(struct wlwin *w, float x0, float y0, float x1, float y1, uint32_t rgb)
{
	int n = 1 + (int)fmaxf(fabsf(x1 - x0), fabsf(y1 - y0));
	if (n > 4000)
		return;
	for (int i = 0; i <= n; i++)
		wlwin_fill(w, (int)(x0 + (x1 - x0) * (float)i / (float)n), (int)(y0 + (y1 - y0) * (float)i / (float)n), 2, 2, rgb);
}

static void frame(struct wlwin *w, int x, int y, int ww, int hh, int t, uint32_t rgb)
{
	wlwin_fill(w, x, y, ww, t, rgb);
	wlwin_fill(w, x, y + hh - t, ww, t, rgb);
	wlwin_fill(w, x, y, t, hh, rgb);
	wlwin_fill(w, x + ww - t, y, t, hh, rgb);
}

/* the floor of a room, a row of pixels at a time */
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

/* The turned houses, as this picture knows them: what stands in the straight house is shown where the turned one is. */
static struct turned {
	int parts;
	float part[32][4];
} g_turned[CE_TURNS];

static void turned_read(const struct ced *e)
{
	for (int i = 0; i < e->d.turns; i++)
		g_turned[i].parts = ce_house_parts(&e->d, e->d.turn[i].x, e->d.turn[i].y, g_turned[i].part, 32);
}

/* the turned house that (x, y) of the straight design is in, -1 */
static int turned_at(const struct ced *e, float x, float y)
{
	for (int i = 0; i < e->d.turns; i++)
		for (int k = 0; k < g_turned[i].parts; k++) {
			const float *p = g_turned[i].part[k];
			if (x >= p[0] - 0.01f && x <= p[2] + 0.01f && y >= p[1] - 0.01f && y <= p[3] + 0.01f)
				return i;
		}
	return -1;
}

static void turn_by(const struct ced *e, int turn, float *x, float *y)
{
	if (turn >= 0 && turn < e->d.turns)
		ce_turn_point(&e->d.turn[turn], false, x, y);
}

/* a point of the design to where it is shown */
static void shown(const struct ced *e, float *x, float *y)
{
	turn_by(e, turned_at(e, *x, *y), x, y);
}

static int room_turn(const struct ced *e, const struct cl_room *r)
{
	float a, b, c, d;
	ce_bounds(r, &a, &b, &c, &d);
	return turned_at(e, (a + c) * 0.5f, (b + d) * 0.5f);
}

/* the pointer to the straight design: in the turned house that the press was in */
static void local(const struct ced *e, float *x, float *y)
{
	if (e->in_turn >= 0 && e->in_turn < e->d.turns)
		ce_turn_point(&e->d.turn[e->in_turn], true, x, y);
}

/* The two handles of the chosen house, over its north side: to turn it and to carry it. false: no house is chosen */
static bool handles(const struct ced *e, const struct wlwin *w, float *turn_x, float *turn_y, float *move_x, float *move_y)
{
	float part[32][4];
	if (!e->house || e->tool != T_SELECT || e->storey < 0 || !ce_house_parts(&e->d, e->house_x, e->house_y, part, 32))
		return false;
	float x = e->house_x, y = part[0][1], angle = 0;
	turned_read(e);
	int turn = turned_at(e, e->house_x, e->house_y);
	if (turn >= 0)
		angle = e->d.turn[turn].angle;
	turn_by(e, turn, &x, &y);
	float mx = (float)at_x(e, x) + sinf(angle) * 30.0f, my = (float)at_y(e, y) - cosf(angle) * 30.0f;
	*turn_x = clampf(mx + cosf(angle) * 20.0f, 16.0f, (float)w->bw - 16.0f);
	*turn_y = clampf(my + sinf(angle) * 20.0f, 16.0f, (float)(w->bh - STATUS_H) - 16.0f);
	*move_x = clampf(mx - cosf(angle) * 20.0f, 16.0f, (float)w->bw - 16.0f);
	*move_y = clampf(my - sinf(angle) * 20.0f, 16.0f, (float)(w->bh - STATUS_H) - 16.0f);
	return true;
}

static void paint_handles(struct ced *e, struct wlwin *w)
{
	float tx, ty, mx, my;
	if (!handles(e, w, &tx, &ty, &mx, &my))
		return;
	for (int k = 0; k < 2; k++) {
		int x = (int)(k ? mx : tx), y = (int)(k ? my : ty);
		wlwin_round_fill(w, x - 15, y - 15, 30, 30, 15, 0x101010u);
		wlwin_round_fill(w, x - 13, y - 13, 26, 26, 13, 0xffd040u);
		if (k) {                                                /* four arrows */
			for (int q = 0; q < 4; q++) {
				float dx = q == 0 ? 1.0f : q == 1 ? -1.0f : 0, dy = q == 2 ? 1.0f : q == 3 ? -1.0f : 0;
				line(w, (float)x, (float)y, (float)x + dx * 9, (float)y + dy * 9, 0x101010u);
				line(w, (float)x + dx * 9, (float)y + dy * 9, (float)x + dx * 5 - dy * 4, (float)y + dy * 5 + dx * 4, 0x101010u);
				line(w, (float)x + dx * 9, (float)y + dy * 9, (float)x + dx * 5 + dy * 4, (float)y + dy * 5 - dx * 4, 0x101010u);
			}
		} else {                                                /* an arrow round */
			for (float a = 0.4f; a < 5.2f; a += 0.4f)
				line(w, (float)x + cosf(a) * 8, (float)y + sinf(a) * 8, (float)x + cosf(a + 0.4f) * 8, (float)y + sinf(a + 0.4f) * 8, 0x101010u);
			float ex = (float)x + cosf(5.6f) * 8, ey = (float)y + sinf(5.6f) * 8;
			line(w, ex, ey, ex - 6, ey - 1, 0x101010u);
			line(w, ex, ey, ex + 1, ey + 6, 0x101010u);
		}
	}
}

static void fill_room(struct ced *e, struct wlwin *w, const struct cl_room *r, uint32_t rgb)
{
	float x0, y0, x1, y1;
	ce_bounds(r, &x0, &y0, &x1, &y1);
	int ya = LM_MAX(at_y(e, y0), 0), yb = LM_MIN(at_y(e, y1), w->bh - STATUS_H);
	for (int py = ya; py < yb; py++) {
		float y = to_y(e, (double)py + 0.5), cut[CL_ROOM_CORNERS];
		int n = 0;
		for (int k = 0, l = r->n - 1; k < r->n; l = k++)
			if ((r->y[k] > y) != (r->y[l] > y)) {
				float x = (r->x[l] - r->x[k]) * (y - r->y[k]) / (r->y[l] - r->y[k]) + r->x[k];
				int i = n++;
				while (i > 0 && cut[i - 1] > x) {
					cut[i] = cut[i - 1];
					i--;
				}
				cut[i] = x;
			}
		uint32_t c = r->kind == CL_LIFT && (py & 7) < 2 ? 0xd8c890u : rgb;
		for (int i = 0; i + 1 < n; i += 2)
			wlwin_fill(w, at_x(e, cut[i]), py, at_x(e, cut[i + 1]) - at_x(e, cut[i]), 1, c);
	}
}

static uint32_t room_rgb(const struct ced *e, const struct cl_room *r)
{
	uint32_t rgb = k_style_rgb[r->style];
	if (r->kind == CL_DOOR)
		rgb = r->key ? cl_key_rgb(r->key) : 0xb07840u;
	else if (r->kind == CL_EXIT)
		rgb = 0x3c9a4cu;
	float step = r->floor - CL_STOREY * (float)e->storey;     /* (lighter the higher, from this storey's floor) */
	return lm_mix_rgb(rgb, step > 0 ? 0xffffffu : 0x000000u, fminf(0.5f, fabsf(step) * 0.18f));
}

static void paint_bridge(struct ced *e, struct wlwin *w, const struct cl_bridge_at *g)
{
	struct cl_room t = { .n = 4 };
	ce_bridge_corners(g, t.x, t.y);
	fill_room(e, w, &t, k_style_rgb[g->style]);
	for (int i = 0; i < 4; i++) {                   /* (the rails darker than the ends) */
		int j = (i + 1) % 4;
		line(w, (float)at_x(e, t.x[i]) - 1, (float)at_y(e, t.y[i]) - 1, (float)at_x(e, t.x[j]) - 1, (float)at_y(e, t.y[j]) - 1, i & 1 ? 0x806040u : 0x201008u);
	}
}

/* the rounded corners of this storey over the square ones, and the chosen corner */
static void paint_rounds(struct ced *e, struct wlwin *w)
{
	for (int k = 0; k < e->d.rounds; k++) {
		const struct cl_round_at *o = &e->d.round[k];
		struct ce_round_shape s;
		if (!ce_round_shape(&e->d, o->x, o->y, o->storey, o->radius, &s) || (s.house ? e->storey < 0 : o->storey != e->storey))
			continue;
		int out = s.house ? ce_room_on(&e->d, o->x + (s.cx > o->x ? -0.1f : 0.1f), o->y + (s.cy > o->y ? -0.1f : 0.1f), e->storey) : s.outer;
		uint32_t rgb = out >= 0 ? room_rgb(e, &e->d.room[out]) : 0x181614u;
		int turn = turned_at(e, o->x, o->y);
		turn_by(e, turn, &s.x, &s.y);
		for (int i = 0; i <= CE_ARC; i++)
			turn_by(e, turn, &s.ax[i], &s.ay[i]);
		for (int i = 0; i < CE_ARC; i++) {
			struct cl_room t = { .n = 3, .x = { s.x, s.ax[i], s.ax[i + 1] }, .y = { s.y, s.ay[i], s.ay[i + 1] } };
			fill_room(e, w, &t, rgb);
		}
		for (int i = 0; i < CE_ARC; i++)
			line(w, (float)at_x(e, s.ax[i]) - 1, (float)at_y(e, s.ay[i]) - 1, (float)at_x(e, s.ax[i + 1]) - 1, (float)at_y(e, s.ay[i + 1]) - 1, 0x101010u);
	}
	if (e->rounding) {
		float rx = e->round_x, ry = e->round_y;
		shown(e, &rx, &ry);
		int x = at_x(e, rx), y = at_y(e, ry);
		wlwin_fill(w, x - 6, y - 6, 12, 12, 0x101010u);
		wlwin_fill(w, x - 5, y - 5, 10, 10, 0xffd040u);
	}
}

/* a line drawn by hand, on the plan */
static void paint_stroke(struct ced *e, struct wlwin *w, const struct cl_stroke *s, bool drawing)
{
	uint32_t rgb = k_style_rgb[s->style];
	if (s->lake && !drawing) {
		for (int py = 0; py < w->bh - STATUS_H; py++) {
			float y = to_y(e, (double)py + 0.5), cut[CE_POINTS];
			int n = 0;
			for (int k = 0, l = s->n - 1; k < s->n; l = k++)
				if ((s->y[k] > y) != (s->y[l] > y)) {
					float x = s->x[k] + (y - s->y[k]) * (s->x[l] - s->x[k]) / (s->y[l] - s->y[k]);
					int i = n++;
					for (; i > 0 && cut[i - 1] > x; i--)
						cut[i] = cut[i - 1];
					cut[i] = x;
				}
			for (int i = 0; i + 1 < n; i += 2) {
				int a = LM_MAX(at_x(e, cut[i]), 0), b = LM_MIN(at_x(e, cut[i + 1]), w->bw);
				if (b > a)
					wlwin_fill(w, a, py, b - a, 1, rgb);
			}
		}
		return;
	}
	int across = LM_MAX((int)(s->lake ? 2.0f : s->width * e->zoom), 2);
	for (int i = 0; i < s->n; i++) {
		int j = LM_MIN(i + 1, s->n - 1);
		float ax = (float)at_x(e, s->x[i]), ay = (float)at_y(e, s->y[i]), bx = (float)at_x(e, s->x[j]), by = (float)at_y(e, s->y[j]);
		int steps = 1 + (int)(hypotf(bx - ax, by - ay) / fmaxf(1.0f, (float)across * 0.2f));
		for (int k = 0; k <= steps; k++) {
			float t = (float)k / (float)steps;
			int px = (int)(ax + (bx - ax) * t), py = (int)(ay + (by - ay) * t);
			if (px - across / 2 >= 0 && py - across / 2 >= 0 && px + across / 2 < w->bw && py + across / 2 < w->bh - STATUS_H)
				wlwin_round_fill(w, px - across / 2, py - across / 2, across, across, across / 2, rgb);
		}
	}
}

static void paint_room(struct ced *e, struct wlwin *w, const struct cl_room *r, bool chosen)
{
	if (!ce_on_storey(r, e->storey)) {              /* of another storey: only a shadow to draw by */
		fill_room(e, w, r, lm_mix_rgb(k_style_rgb[r->style], 0x181614u, 0.7f));
		return;
	}
	uint32_t rgb = room_rgb(e, r);
	fill_room(e, w, r, rgb);
	for (int k = 0; k < r->n; k++) {
		int l = (k + 1) % r->n;
		if (r->style != CL_ST_LAND || r->kind != CL_PLAIN)       /* (the land is one field, whatever it is cut into) */
			line(w, (float)at_x(e, r->x[k]) - 1, (float)at_y(e, r->y[k]) - 1, (float)at_x(e, r->x[l]) - 1, (float)at_y(e, r->y[l]) - 1,
			     chosen ? 0xffffffu : 0x101010u);
	}
	if (chosen && r->kind == CL_WINDOW)             /* (no corners to pull: all of it lights up) */
		fill_room(e, w, r, 0xffd040u);
	for (int k = 0; chosen && r->kind != CL_WINDOW && k < r->n; k++) {
		int x = at_x(e, r->x[k]), y = at_y(e, r->y[k]);
		wlwin_fill(w, x - 5, y - 5, 10, 10, 0x101010u);
		wlwin_fill(w, x - 4, y - 4, 8, 8, 0xffd040u);
	}
	float x0, y0, x1, y1;
	ce_bounds(r, &x0, &y0, &x1, &y1);
	char t[32];
	if (r->kind == CL_LIFT)
		snprintf(t, sizeof t, "%.1f-%.1f", (double)r->floor, (double)r->top);
	else
		snprintf(t, sizeof t, "%.1f", (double)r->floor);
	/* by the first corner, a little towards the middle: inside also when the walls are slanted */
	float mx = 0, my = 0;
	for (int k = 0; k < r->n; k++) {
		mx += r->x[k] / (float)r->n;
		my += r->y[k] / (float)r->n;
	}
	if (r->kind == CL_EXIT)
		snprintf(t, sizeof t, "%s", tr("EXIT"));
	if (lm_font_text_width(t) + 8 < at_x(e, x1) - at_x(e, x0) && at_y(e, y1) - at_y(e, y0) > LM_FONT_H + 6 && r->kind != CL_DOOR && !(ce_outdoors(r) && r->kind == CL_PLAIN))
		wlwin_text(w, at_x(e, r->x[0] + (mx - r->x[0]) * 0.25f), at_y(e, r->y[0] + (my - r->y[0]) * 0.25f) - LM_FONT_H / 2, t, 1, 0xf0e8d0u, 0);
}

static void paint_canvas(struct ced *e, struct wlwin *w)
{
	int cw = w->bw, ch = w->bh - STATUS_H;
	wlwin_fill(w, 0, 0, cw, ch, 0x181614u);
	for (int x = (int)ceilf(e->vx); at_x(e, (float)x) < cw; x++)
		if (e->zoom >= 8 || !(x % 5))
			wlwin_fill(w, at_x(e, (float)x), 0, 1, ch, x % 5 ? 0x262320u : 0x383430u);
	for (int y = (int)ceilf(e->vy); at_y(e, (float)y) < ch; y++)
		if (e->zoom >= 8 || !(y % 5))
			wlwin_fill(w, 0, at_y(e, (float)y), cw, 1, y % 5 ? 0x262320u : 0x383430u);
	{                                       /* the edge of the space: nothing is drawn beyond it */
		int x0 = at_x(e, CE_GRID), y0 = at_y(e, CE_GRID), x1 = at_x(e, CE_FAR), y1 = at_y(e, CE_FAR);
		if (x0 > 0)
			wlwin_fill(w, 0, 0, LM_MIN(x0, cw), ch, 0x40201cu);
		if (x1 < cw)
			wlwin_fill(w, LM_MAX(x1, 0), 0, cw - LM_MAX(x1, 0), ch, 0x40201cu);
		if (y0 > 0)
			wlwin_fill(w, 0, 0, cw, LM_MIN(y0, ch), 0x40201cu);
		if (y1 < ch)
			wlwin_fill(w, 0, LM_MAX(y1, 0), cw, ch - LM_MAX(y1, 0), 0x40201cu);
		/* and a line along it */
		int a = LM_MAX(x0, 0), b = LM_MIN(x1, cw), c = LM_MAX(y0, 0), d = LM_MIN(y1, ch);
		if (y0 >= 0 && y0 < ch)
			wlwin_fill(w, a, y0, b - a, 3, 0xe06050u);
		if (y1 > 2 && y1 <= ch)
			wlwin_fill(w, a, y1 - 3, b - a, 3, 0xe06050u);
		if (x0 >= 0 && x0 < cw)
			wlwin_fill(w, x0, c, 3, d - c, 0xe06050u);
		if (x1 > 2 && x1 <= cw)
			wlwin_fill(w, x1 - 3, c, 3, d - c, 0xe06050u);
	}
	turned_read(e);
	for (int pass = 0; pass < 3; pass++) {          /* the other storeys first, under this one; then its ground, what is drawn on it, the rest */
		for (int i = 0; pass == 1 && !e->storey && i < e->d.turns; i++)        /* (land where the turned houses stood straight) */
			for (int k = 0; k < g_turned[i].parts; k++) {
				const float *p = g_turned[i].part[k];
				wlwin_fill(w, at_x(e, p[0]), at_y(e, p[1]), at_x(e, p[2]) - at_x(e, p[0]), at_y(e, p[3]) - at_y(e, p[1]), k_style_rgb[CL_ST_LAND]);
			}
		for (int i = 0; i < e->d.rooms; i++) {
			const struct cl_room *r = &e->d.room[i];
			if (e->d.turns && room_turn(e, r) >= 0)
				continue;                       /* (after the ground that it stands on) */
			int when = !ce_on_storey(r, e->storey) ? 0 : ce_outdoors(r) ? 1 : 2;
			if (when == pass)
				paint_room(e, w, r, i == e->sel);
		}
		for (int i = 0; pass == 1 && !e->storey && i < 2 * e->d.strokes; i++)   /* (water, then the paths over it) */
			if (CL_IS_ROAD(e->d.stroke[i % e->d.strokes].style) == (i >= e->d.strokes))
				paint_stroke(e, w, &e->d.stroke[i % e->d.strokes], false);
		for (int i = 0; pass == 1 && !e->storey && e->d.strokes && i < e->d.rooms; i++)        /* (a path's rectangle: a bridge over them) */
			if (CL_IS_ROAD(e->d.room[i].style) && e->d.room[i].kind == CL_PLAIN && e->d.room[i].floor == 0.0f && ce_outdoors(&e->d.room[i]))
				paint_room(e, w, &e->d.room[i], i == e->sel);
	}
	for (int pass = 0; e->d.turns && pass < 2; pass++)     /* the turned houses, where they stand */
		for (int i = 0; i < e->d.rooms; i++) {
			int turn = room_turn(e, &e->d.room[i]);
			if (turn < 0 || ce_on_storey(&e->d.room[i], e->storey) != (pass == 1))
				continue;
			struct cl_room r = e->d.room[i];
			for (int k = 0; k < r.n; k++)
				turn_by(e, turn, &r.x[k], &r.y[k]);
			paint_room(e, w, &r, i == e->sel);
		}
	if (e->drag == D_STROKE)
		paint_stroke(e, w, &e->line, true);
	if (!e->storey) {                                       /* the bridges, those that a path over water makes too */
		static struct cl_design c;
		c = e->d;
		ce_path_bridges(&c);
		for (int i = 0; i < c.bridges; i++)
			paint_bridge(e, w, &c.bridge[i]);
	}
	if (e->drag == D_BRIDGE && hypotf(e->bx - e->ax, e->by - e->ay) > 0.3f) {
		const struct cl_bridge_at g = { e->ax, e->ay, e->bx, e->by, e->bridge_w, k_roads[e->bridge_mat] };
		paint_bridge(e, w, &g);
	}
	paint_rounds(e, w);
	for (int i = 0; e->storey == 0 && i < e->d.decos; i++) {      /* the trees, seen from above */
		const struct cl_deco *g = &e->d.deco[i];
		int big = g->kind == CL_DECO_BUSH ? (int)fmaxf(5.0f, e->zoom * 0.7f) : (int)fmaxf(7.0f, e->zoom * 1.3f);
		uint32_t rgb = g->kind == CL_DECO_PINE ? 0x1e4428u : g->kind == CL_DECO_TREE ? 0x5ca038u : 0x88b848u;
		int x = at_x(e, g->x), y = at_y(e, g->y);
		wlwin_round_fill(w, x - big / 2, y - big / 2, big, big, big / 2, rgb);
		if (g->kind == CL_DECO_PINE)
			wlwin_round_fill(w, x - big / 5, y - big / 5, big * 2 / 5, big * 2 / 5, big / 5, 0x3a7048u);
	}
	for (int i = 0; e->storey >= 0 && i < e->d.roofs; i++) {       /* a pitched roof: its ridge */
		const struct cl_roof_at *g = &e->d.roof[i];
		float ax = g->x0 + 0.3f, bx = g->x1 - 0.3f, ay = (g->y0 + g->y1) * 0.5f, by = ay;
		int turn = turned_at(e, (g->x0 + g->x1) * 0.5f, ay);
		turn_by(e, turn, &ax, &ay);
		turn_by(e, turn, &bx, &by);
		if (ce_room_on(&e->d, g->x0 + 0.1f, g->y0 + 0.1f, e->storey) >= 0)
			line(w, (float)at_x(e, ax), (float)at_y(e, ay), (float)at_x(e, bx), (float)at_y(e, by), 0x8a4a38u);
	}
	for (int i = 0; i < e->d.pieces; i++) {
		const struct cl_piece_at *p = &e->d.piece[i];
		if (!ce_piece_on(&e->d, p, e->storey))
			continue;
		float x0, y0, x1, y1;
		ce_piece_box(p, &x0, &y0, &x1, &y1);
		int a = at_x(e, x0), b = at_y(e, y0), pw = at_x(e, x1) - a, ph = at_y(e, y1) - b;
		int turn = turned_at(e, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f);
		if (turn >= 0) {                        /* (its corners turned with the house) */
			struct cl_room r = { .n = 4, .x = { x0, x1, x1, x0 }, .y = { y0, y0, y1, y1 } };
			float cx = (x0 + x1) * 0.5f, cy = (y0 + y1) * 0.5f;
			for (int k = 0; k < 4; k++)
				turn_by(e, turn, &r.x[k], &r.y[k]);
			fill_room(e, w, &r, k_piece_rgb[p->kind]);
			for (int k = 0; k < 4; k++)
				line(w, (float)at_x(e, r.x[k]), (float)at_y(e, r.y[k]), (float)at_x(e, r.x[(k + 1) % 4]), (float)at_y(e, r.y[(k + 1) % 4]), 0x181410u);
			turn_by(e, turn, &cx, &cy);
			a = at_x(e, cx) - pw / 2, b = at_y(e, cy) - ph / 2;
		} else {
			wlwin_fill(w, a, b, pw, ph, 0x181410u);
			wlwin_fill(w, a + 1, b + 1, pw - 2, ph - 2, k_piece_rgb[p->kind]);
		}
		if (pw > 40 && ph > LM_FONT_H)
			wlwin_text(w, a + 3, b + (ph - LM_FONT_H) / 2, k_pieces[p->kind], 1, 0xfff0d8u, pw - 4);
	}
	int s = (int)fmaxf(12.0f, e->zoom * 0.5f);
	for (int i = 0; i < e->d.items; i++) {
		const struct cl_item *it = &e->d.item[i];
		if (!here(e, it->z))
			continue;
		const char *mark = "?";
		for (int k = 0; k < N_THINGS; k++)
			if (k_things[k].kind == it->kind && (it->kind != CL_IT_KEY || k_things[k].key == it->key))
				mark = k_things[k].mark;
		float ix = it->x, iy = it->y;
		shown(e, &ix, &iy);
		int x = at_x(e, ix), y = at_y(e, iy);
		wlwin_round_fill(w, x - s / 2, y - s / 2, s, s, 3, it->kind == CL_IT_KEY ? cl_key_rgb(it->key) : 0xe8e0c8u);
		wlwin_text(w, x - lm_font_text_width(mark) / 2, y - LM_FONT_H / 2, mark, 1, 0x101010u, 0);
	}
	for (int i = 0; i < e->d.foes; i++) {
		const struct cl_foe_at *f = &e->d.foe[i];
		if (!here(e, f->z))
			continue;
		static const uint32_t rgb[CL_F_N] = { 0xb0b6c0u, 0xa86840u, 0x4c84c8u, 0xd8ecffu };
		float fx = f->x, fy = f->y;
		shown(e, &fx, &fy);
		int x = at_x(e, fx), y = at_y(e, fy), d = f->type == CL_F_RAT ? s + 6 : s;
		char mark[2] = { k_foes[f->type][0], 0 };
		wlwin_round_fill(w, x - d / 2, y - d / 2, d, d, d / 2, rgb[f->type]);
		if (e->tool == T_SITE && f->group)
			frame(w, x - d / 2 - 3, y - d / 2 - 3, d + 6, d + 6, 2, 0x80e070u);
		if (f->from == CL_TIGER)
			frame(w, x - d / 2 - 2, y - d / 2 - 2, d + 4, d + 4, 2, 0xff5040u);
		wlwin_text(w, x - lm_font_text_width(mark) / 2, y - LM_FONT_H / 2, mark, 1, 0x101010u, 0);
	}
	float sx = e->d.start_x, sy = e->d.start_y, yaw = e->d.start_yaw;
	int in = turned_at(e, sx, sy);
	if (in >= 0)
		yaw += e->d.turn[in].angle;
	turn_by(e, in, &sx, &sy);
	float cx = (float)at_x(e, sx), cy = (float)at_y(e, sy), c = cosf(yaw), sn = sinf(yaw);
	if (e->storey)                                  /* (the start is on the ground) */
		cx = cy = -100.0f;
	line(w, cx + c * 12, cy + sn * 12, cx - c * 7 - sn * 7, cy - sn * 7 + c * 7, 0xffa030u);
	line(w, cx + c * 12, cy + sn * 12, cx - c * 7 + sn * 7, cy - sn * 7 - c * 7, 0xffa030u);
	line(w, cx - c * 7 - sn * 7, cy - sn * 7 + c * 7, cx - c * 7 + sn * 7, cy - sn * 7 - c * 7, 0xffa030u);
	struct cl_room slant;
	const char *why = NULL;
	float gx = to_x(e, e->px), gy = to_y(e, e->py);
	local(e, &gx, &gy);
	if (e->drag == D_NEW && e->tool == T_DOOR &&
	    ce_slant_door(&e->d, e->rx, e->ry, gx, gy, 8.0f / e->zoom, &slant, &why) != 0) {
		if (ce_slant_door(&e->d, e->rx, e->ry, gx, gy, 8.0f / e->zoom, &slant, &why) > 0)
			for (int k = 0; k < slant.n; k++) {
				int l = (k + 1) % slant.n;
				line(w, (float)at_x(e, slant.x[k]) - 1, (float)at_y(e, slant.y[k]) - 1, (float)at_x(e, slant.x[l]) - 1, (float)at_y(e, slant.y[l]) - 1,
				     0xffffffu);
			}
	} else if (e->drag == D_NEW) {
		int x = at_x(e, fminf(e->ax, e->bx)), y = at_y(e, fminf(e->ay, e->by));
		int x1 = at_x(e, fmaxf(e->ax, e->bx)), y1 = at_y(e, fmaxf(e->ay, e->by));
		if (e->in_turn >= 0) {
			float qx[4] = { e->ax, e->bx, e->bx, e->ax }, qy[4] = { e->ay, e->ay, e->by, e->by };
			for (int k = 0; k < 4; k++)
				turn_by(e, e->in_turn, &qx[k], &qy[k]);
			for (int k = 0; k < 4; k++)
				line(w, (float)at_x(e, qx[k]), (float)at_y(e, qy[k]), (float)at_x(e, qx[(k + 1) % 4]), (float)at_y(e, qy[(k + 1) % 4]), 0xffffffu);
		} else {
			frame(w, x, y, x1 - x, y1 - y, 2, 0xffffffu);
		}
		if (e->tool == T_STAIRS && e->in_turn < 0) {                      /* the steps, and an arrow the way they go */
			bool along_x = fabsf(e->bx - e->ax) >= fabsf(e->by - e->ay);
			for (float m = CE_GRID; along_x ? at_x(e, fminf(e->ax, e->bx) + m) < x1 : at_y(e, fminf(e->ay, e->by) + m) < y1; m += CE_GRID)
				if (along_x)
					wlwin_fill(w, at_x(e, fminf(e->ax, e->bx) + m), y, 1, y1 - y, 0xb0b0b0u);
				else
					wlwin_fill(w, x, at_y(e, fminf(e->ay, e->by) + m), x1 - x, 1, 0xb0b0b0u);
			float cx = (float)(x + x1) * 0.5f, cy = (float)(y + y1) * 0.5f;
			float dx = along_x ? (e->bx < e->ax ? -1.0f : 1.0f) : 0.0f, dy = along_x ? 0.0f : (e->by < e->ay ? -1.0f : 1.0f);
			line(w, cx - dx * 14, cy - dy * 14, cx + dx * 14, cy + dy * 14, 0xffd040u);
			line(w, cx + dx * 14, cy + dy * 14, cx + dx * 6 - dy * 7, cy + dy * 6 + dx * 7, 0xffd040u);
			line(w, cx + dx * 14, cy + dy * 14, cx + dx * 6 + dy * 7, cy + dy * 6 - dx * 7, 0xffd040u);
		}
	}
	paint_handles(e, w);
}

static uint32_t ink_on(uint32_t fill)
{
	unsigned lum = ((fill >> 16 & 255) * 299 + (fill >> 8 & 255) * 587 + (fill & 255) * 114) / 1000;
	return lum > 140 ? 0x101010u : 0xffffffu;
}

/* a button's place and its fill: what every button of the card is */
static uint32_t plate(struct ced *e, struct wlwin *w, int x, int y, int bw, int bh, int id, int value, bool on)
{
	if (e->buttons == CED_BUTTONS)
		return lm_theme.background;
	int k = e->buttons++;
	e->button[k] = (struct ced_button){ x, y, bw, bh, id, value };
	uint32_t fill = on ? lm_theme.btn_green : lm_mix_rgb(lm_theme.background, lm_theme.text, e->hover == k ? 0.24 : 0.10);
	if (on && e->hover == k)
		fill = lm_mix_rgb(fill, 0xffffffu, 0.15);
	wlwin_round_fill(w, x + 1, y + 1, bw - 2, bh - 2, 7, fill);
	return fill;
}

static void icon_at(struct wlwin *w, int x, int y, int size, int icon, uint32_t bg, uint32_t ink)
{
	static uint32_t px[ICON * 4 * ICON * 4];
	int s = size * (wlwin_scale(w) > 1 ? 2 : 1);
	cl_editor_icon(px, s, icon, bg, ink);
	wlwin_blit(w, x, y, size, size, px, s, s, s);
}

/* a row of words, a small icon before them when there is one */
/* A label of the tables above as it is shown. Three of the words mean something else elsewhere in the desktop. */
static const char *ed_tr(const char *s)
{
	if (!strcmp(s, "Exit"))
		return trc("cellar", "Exit");
	if (!strcmp(s, "Start"))
		return trc("cellar", "Start");
	if (!strcmp(s, "Logs"))
		return trc("cellar", "Logs");
	if (!strcmp(s, "Undo"))
		return trc("cellar", "Undo");                  /* (the cell is narrow) */
	return tr(s);
}

static void button(struct ced *e, struct wlwin *w, int x, int y, int bw, int id, int value, const char *label, int icon, bool on)
{
	label = ed_tr(label);
	uint32_t fill = plate(e, w, x, y, bw, ROW_H, id, value, on);
	int tw = wlcard_text_w(label), iw = icon >= 0 ? 20 : 0, tx = x + (bw - tw - iw) / 2;
	if (icon >= 0)
		icon_at(w, tx, y + (ROW_H - 16) / 2, 16, icon, fill, ink_on(fill));
	wlwin_text(w, tx + iw, y + (ROW_H - LM_FONT_H) / 2, label, 1, ink_on(fill), bw - 4);
}

/* an icon with its name under it */
static void cell(struct ced *e, struct wlwin *w, int x, int y, int id, int value, int icon, const char *label, bool on)
{
	label = ed_tr(label);
	uint32_t fill = plate(e, w, x, y, CELL_W, CELL_H, id, value, on), ink = ink_on(fill);
	if (icon < 0) {                                         /* a key, in its colour */
		uint32_t rgb = cl_key_rgb(-icon);
		int kx = x + CELL_W / 2 - 10, ky = y + 7;
		wlwin_round_fill(w, kx, ky + 3, 12, 12, 6, rgb);
		wlwin_round_fill(w, kx + 4, ky + 7, 4, 4, 2, fill);
		wlwin_fill(w, kx + 10, ky + 8, 12, 3, rgb);
		wlwin_fill(w, kx + 17, ky + 11, 2, 4, rgb);
		wlwin_fill(w, kx + 21, ky + 11, 2, 4, rgb);
	} else
		icon_at(w, x + (CELL_W - ICON) / 2, y + 3, ICON, icon, fill, ink);
	int tw = wlcard_text_w(label);
	wlwin_text(w, x + (CELL_W - LM_MIN(tw, CELL_W - 4)) / 2, y + CELL_H - LM_FONT_H - 3, label, 1, ink, CELL_W - 4);
}

/* a value with - and + beside it */
static void stepper(struct ced *e, struct wlwin *w, int x, int y, int id, const char *name, float v)
{
	char t[40];
	int bw = COLS * CELL_W;
	snprintf(t, sizeof t, "%s %.1f", name, (double)v);
	wlwin_text(w, x + 4, y + (ROW_H - LM_FONT_H) / 2, t, 1, lm_theme.text, bw - 80);
	button(e, w, x + bw - 68, y, 34, id, -1, "-", -1, false);
	button(e, w, x + bw - 34, y, 34, id, 1, "+", -1, false);
}

static const char *const k_help[] = { N_("Drag: room, wall or corner."), N_("F1: all of the editor's help."), N_("Right click a wall: a new"), N_("corner; a corner: remove it."), N_("Shift: joined corners move."),
	                              N_("Right drag: pan. Wheel, + -: zoom."), N_("PgUp PgDn: storey. Tab: tools.") };
#define N_HELP ((int)(sizeof k_help / sizeof k_help[0]))

/* what depends on the tool and the chosen room, from (x, y) down; returns its height. `draw` false: only measure. */
static int paint_context(struct ced *e, struct wlwin *w, int x, int y, bool draw)
{
	static const char *const thing_names[N_THINGS] = { N_("Brass"), N_("Red"), N_("Fish"), N_("Milk"), N_("Corks"), N_("Bottles"), N_("Laser"), N_("Fizz"), N_("Auto"), N_("Minigun") };
	int bw = COLS * CELL_W, y0 = y;
	if (e->tool == T_THING) {
		for (int i = 0; draw && i < N_THINGS; i++)
			cell(e, w, x + i % COLS * CELL_W, y + i / COLS * CELL_H, B_THING, i,
			     k_things[i].kind == CL_IT_KEY ? -k_things[i].key : CL_IC_ITEM + k_things[i].kind, thing_names[i], e->thing == i);
		return (N_THINGS + COLS - 1) / COLS * CELL_H;
	}
	if (e->tool == T_FURN) {
		static const char *const short_names[CL_P_N] = { N_("Bed"), N_("Candle"), N_("Jug"), N_("Sofa"), N_("Cabinet"), N_("Shelf"), N_("Stove"), N_("Crates"), N_("Chair"), N_("Lamp"), N_("Barrel"), N_("Fire"), N_("Bath"), "WC", N_("Cooker") };
		int rows = (CL_P_N + COLS - 1) / COLS;
		for (int i = 0; draw && i < CL_P_N; i++)
			cell(e, w, x + i % COLS * CELL_W, y + i / COLS * CELL_H, B_PIECE, i, CL_IC_PIECE + i, short_names[i], e->piece == i);
		if (draw)
			wlwin_text(w, x + 4, y + rows * CELL_H + 6, tr("Click a floor. R turns it."), 1, lm_theme.text_dim, bw - 4);
		return rows * CELL_H + ROW_H;
	}
	if (e->tool == T_SITE) {
		if (draw) {
			wlwin_text(w, x + 4, y + 2, tr("Drag round the enemies of"), 1, lm_theme.text_dim, bw - 4);
			wlwin_text(w, x + 4, y + LM_FONT_H + 5, tr("a building to be cleared."), 1, lm_theme.text_dim, bw - 4);
			for (int i = 0; i < e->d.sites; i++) {
				char t[CL_NAME + 16];
				int left = 0;
				for (int k = 0; k < e->d.foes; k++)
					left += e->d.foe[k].group == i + 1;
				snprintf(t, sizeof t, "%s (%d)", e->d.site[i].name, left);
				wlwin_text(w, x + 4, y + (i + 1) * ROW_H + 12 + (ROW_H - LM_FONT_H) / 2, t, 1, lm_theme.text, bw - 40);
				button(e, w, x + bw - 34, y + (i + 1) * ROW_H + 12, 34, B_SITEDEL, i, "x", -1, false);
			}
		}
		return (e->d.sites + 1) * ROW_H + 14;
	}
	if (e->tool == T_HOUSE) {
		if (draw) {
			char floors[32];
			snprintf(floors, sizeof floors, "%d floor%s", e->house_storeys, e->house_storeys == 1 ? "" : "s");
			wlwin_text(w, x + 4, y + (ROW_H - LM_FONT_H) / 2, floors, 1, lm_theme.text, bw - 148);
			static const int by[4] = { -5, -1, 1, 5 };
			static const char *const sign[4] = { "-5", "-", "+", "+5" };
			for (int i = 0; i < 4; i++)
				button(e, w, x + bw - 136 + i * 34, y, 34, B_HSTOREYS, by[i], sign[i], -1, false);
			button(e, w, x, y + ROW_H + 2, bw, B_HSTYLE, 0, e->house_logs ? N_("Logs") : N_("Plaster"), -1, false);
			button(e, w, x, y + 2 * (ROW_H + 2), bw, B_HROOF, 0, e->flat ? tr("Flat roof") : tr("Pitched roof"), -1, false);
		}
		return 3 * ROW_H + 4;
	}
	if (e->tool == T_BRIDGE) {
		if (draw) {
			stepper(e, w, x, y, B_WIDTH, tr("Width"), e->bridge_w);
			button(e, w, x, y + ROW_H + 2, bw, B_MAT, 0, k_road_names[e->bridge_mat], -1, false);
			wlwin_text(w, x + 4, y + 2 * ROW_H + 8, tr("Drag from bank to bank."), 1, lm_theme.text_dim, bw - 4);
		}
		return 3 * ROW_H;
	}
	if (e->tool == T_WATER || e->tool == T_ROAD) {
		bool water = e->tool == T_WATER;
		int mode = water ? e->water_mode : e->path_mode, rect = water ? 2 : 1;
		if (draw) {
			button(e, w, x, y, bw, B_MODE, 0, mode == rect ? tr("Rectangle") : water ? mode ? tr("Lake, by hand") : tr("River, by hand") : tr("By hand"), -1, false);
			if (mode == 0)
				stepper(e, w, x, y + ROW_H + 2, B_WIDTH, tr("Width"), water ? e->river_w : e->path_w);
			if (!water)
				button(e, w, x, y + (mode == 0 ? 2 : 1) * (ROW_H + 2), bw, B_MAT, 0, k_road_names[e->path_mat], -1, false);
			wlwin_text(w, x + 4, y + (water ? 2 : 3) * ROW_H + 10, mode == rect ? tr("Drag corner to corner.") : mode ? tr("Draw round its shore.") : tr("Draw where it goes."), 1,
			           lm_theme.text_dim, bw - 4);
		}
		return (water ? 3 : 4) * ROW_H + 6;
	}
	if (e->rounding && e->tool == T_SELECT) {
		if (draw) {
			wlwin_text(w, x + 4, y + (ROW_H - LM_FONT_H) / 2, tr("Corner"), 1, lm_theme.text_bright, bw - 4);
			stepper(e, w, x, y + ROW_H, B_RADIUS, tr("Radius"), ce_round_radius(&e->d, e->round_x, e->round_y, e->storey));
			wlwin_text(w, x + 4, y + 2 * ROW_H + 4, tr("0: a sharp corner."), 1, lm_theme.text_dim, bw - 4);
		}
		return 3 * ROW_H;
	}
	bool window = e->sel >= 0 && e->sel < e->d.rooms && e->d.room[e->sel].kind == CL_WINDOW;
	if (e->tool == T_WINDOW && !window) {
		if (draw) {
			stepper(e, w, x, y, B_WWIDE, tr("Width"), e->win_w);
			stepper(e, w, x, y + ROW_H, B_WSILL, tr("Sill"), e->win_sill);
			stepper(e, w, x, y + 2 * ROW_H, B_WHIGH, tr("Height"), e->win_h);
			wlwin_text(w, x + 4, y + 3 * ROW_H + 4, tr("Click on a house wall."), 1, lm_theme.text_dim, bw - 4);
		}
		return 4 * ROW_H;
	}
	if (window) {
		const struct cl_room *r = &e->d.room[e->sel];
		float wide, sill, high;
		ce_window_size(r, &wide, &sill, &high);
		if (draw) {
			wlwin_text(w, x + 4, y + (ROW_H - LM_FONT_H) / 2, tr(k_kinds[CL_WINDOW]), 1, lm_theme.text_bright, bw - 4);
			stepper(e, w, x, y + ROW_H, B_WWIDE, tr("Width"), wide);
			stepper(e, w, x, y + 2 * ROW_H, B_WSILL, tr("Sill"), sill);
			stepper(e, w, x, y + 3 * ROW_H, B_WHIGH, tr("Height"), high);
			stepper(e, w, x, y + 4 * ROW_H, B_LIGHT, tr("Light"), r->light);
			button(e, w, x, y + 5 * ROW_H + 2, bw, B_STYLE, 0, k_styles[r->style], -1, false);
			button(e, w, x, y + 6 * ROW_H + 6, bw, B_DELETE, 0, tr("Delete window"), CL_IC_DELETE, false);
		}
		return 7 * ROW_H + 6;
	}
	if (e->tool == T_ENEMY) {
		for (int i = 0; draw && i < CL_F_N; i++)
			cell(e, w, x + i * CELL_W, y, B_FOE, i, CL_IC_FOE + i, k_foes[i], e->foe == i);
		if (draw)
			button(e, w, x, y + CELL_H + 4, bw, B_FROM, 0, k_froms[e->from], -1, false);
		if (!e->d.sites)
			return CELL_H + 4 + ROW_H;
		if (draw)
			button(e, w, x, y + CELL_H + 6 + ROW_H, bw, B_GROUP, 0, e->group && e->group <= e->d.sites ? e->d.site[e->group - 1].name : tr("Of no building"), -1,
			       false);
		return CELL_H + 6 + 2 * ROW_H;
	}
	if (e->sel >= 0 && e->sel < e->d.rooms) {
		const struct cl_room *r = &e->d.room[e->sel];
		if (draw)
			button(e, w, x, y, bw, B_KIND, 0, k_kinds[r->kind], -1, false);
		y += ROW_H + 2;
		const struct { const char *name; int id; float v; bool shown; } rows[] = {
			{ N_("Floor"), B_FLOOR, r->floor, true }, { N_("Height"), B_HEIGHT, r->height, true }, { N_("Top"), B_TOP, r->top, r->kind == CL_LIFT },
			{ N_("Light"), B_LIGHT, r->light, true },
		};
		for (int i = 0; i < 4; i++)
			if (rows[i].shown) {
				if (draw)
					stepper(e, w, x, y, rows[i].id, rows[i].name, rows[i].v);
				y += ROW_H;
			}
		y += 2;
		if (draw)
			button(e, w, x, y, bw, B_STYLE, 0, k_styles[r->style], -1, false);
		y += ROW_H;
		if (r->kind == CL_DOOR) {
			if (draw)
				button(e, w, x, y, bw, B_KEY, 0, k_keys[r->key], -1, false);
			y += ROW_H;
			if (draw)
				button(e, w, x, y, bw, B_HOW, 0, k_hows[door_how(r)], -1, false);
			y += ROW_H;
		}
		if (draw)
			button(e, w, x, y + 4, bw, B_DELETE, 0, tr("Delete room"), CL_IC_DELETE, false);
		y += 4 + ROW_H;
		float hx0, hy0, hx1, hy1, a, b, c, d;
		ce_bounds(r, &a, &b, &c, &d);
		if (e->storey >= 0 && ce_house_at(&e->d, (a + c) * 0.5f, (b + d) * 0.5f, &hx0, &hy0, &hx1, &hy1)) {
			if (draw)
				button(e, w, x, y + 4, bw, B_DELHOUSE, 0, tr("Delete house"), CL_IC_DELETE, false);
			y += 4 + ROW_H;
		}
		return y - y0;
	}
	if (draw) {
		button(e, w, x, y, bw / 3, B_NAME, 0, tr("Name"), CL_IC_NAME, e->naming);
		if (e->number >= 0)
			button(e, w, x + bw / 3, y, bw / 3, B_REMOVE, 0, e->sure ? tr("Really?") : tr("Delete"), CL_IC_DELETE, e->sure);
		button(e, w, x + bw - bw / 3, y, bw / 3, B_HELP, 0, tr("? Help"), -1, false);
	}
	y += ROW_H + 6;
	for (int i = 0; draw && i < N_HELP; i++)
		wlwin_text(w, x + 4, y + i * (LM_FONT_H + 3), tr(k_help[i]), 1, lm_theme.text_dim, bw - 4);
	return ROW_H + 6 + N_HELP * (LM_FONT_H + 3);
}

/* the tools: a card of its own that floats over the plan and is carried by its title */
static void paint_card(struct ced *e, struct wlwin *w)
{
	static const struct {
		const char *name;
		int id, icon;
	} files[] = { { N_("New"), B_NEW, CL_IC_NEW }, { N_("Prev"), B_PREV, CL_IC_PREV }, { N_("Next"), B_NEXT, CL_IC_NEXT }, { N_("Save"), B_SAVE, CL_IC_SAVE },
		      { N_("Undo"), B_UNDO, CL_IC_UNDO }, { N_("Redo"), B_REDO, CL_IC_REDO }, { N_("Play"), B_PLAY, CL_IC_PLAY }, { N_("Back"), B_BACK, CL_IC_BACK } };
	int tools_h = ROW_H + 4 + (TAB_TOOLS + COLS - 1) / COLS * CELL_H, files_h = 2 * CELL_H;
	e->card_w = CARD_W;
	e->card_h = TITLE_H + tools_h + 8 + files_h + 4 + 2 * ROW_H + 8 + paint_context(e, w, 0, 0, false) + CARD_PAD;
	if (!wlwin_pane_shown(w, WLPANE_CARD)) {                /* (drawn in the window: kept inside it) */
		e->card_x = LM_MAX(LM_MIN(e->card_x, w->bw - e->card_w), 0);
		e->card_y = LM_MAX(LM_MIN(e->card_y, w->bh - e->card_h), 0);
	}
	int x = e->card_x, y = e->card_y;
	wlcard_pane(w, x, y, e->card_w, e->card_h, 15, lm_theme.accent, false);
	wlwin_round_fill(w, x - 1, y - 1, e->card_w + 2, e->card_h + 2, 15, lm_theme.accent);
	wlwin_round_fill(w, x, y, e->card_w, e->card_h, 14, lm_theme.background);
	wlwin_text(w, x + CARD_PAD + 2, y + (TITLE_H - LM_FONT_H) / 2, tr("Tools"), 1, lm_theme.text_bright, 0);
	for (int i = 0; i < 3; i++)                             /* (the grip) */
		wlwin_round_fill(w, x + e->card_w - CARD_PAD - 26 + i * 9, y + TITLE_H / 2 - 2, 5, 5, 2, lm_theme.text_dim);
	x += CARD_PAD;
	y += TITLE_H;
	for (int i = 0; i < TABS; i++)
		button(e, w, x + i * (COLS * CELL_W) / TABS, y, COLS * CELL_W / TABS, B_TAB, i, k_tabs[i], -1, e->tab == i);
	for (int i = 0; i < TAB_TOOLS; i++) {
		int t = k_group[e->tab][i];
		if (t >= 0)
			cell(e, w, x + i % COLS * CELL_W, y + ROW_H + 4 + i / COLS * CELL_H, B_TOOL, t, k_icons[t], k_tools[t], e->tool == t);
	}
	y += tools_h + 8;
	for (int i = 0; i < 8; i++)
		cell(e, w, x + i % COLS * CELL_W, y + i / COLS * CELL_H, files[i].id, 0, files[i].icon, files[i].name, false);
	y += files_h + 4;
	static const char *const zooms[3] = { N_("Zoom -"), N_("Fit"), N_("Zoom +") };
	for (int i = 0; i < 3; i++)
		button(e, w, x + i * (COLS * CELL_W) / 3, y, COLS * CELL_W / 3, B_ZOOM, i - 1, zooms[i], -1, false);
	y += ROW_H;
	char storey[32];
	if (e->storey < 0)
		snprintf(storey, sizeof storey, tr("Cellar %d"), -e->storey);
	else if (e->storey == 0 || e->storey == CE_HIGH)
		snprintf(storey, sizeof storey, "%s", e->storey ? tr("Roof") : tr("Ground"));
	else
		snprintf(storey, sizeof storey, tr("Floor %d"), e->storey + 1);
	button(e, w, x, y, COLS * CELL_W / 4, B_STOREY, -1, tr("Down"), -1, false);
	button(e, w, x + COLS * CELL_W / 4, y, COLS * CELL_W / 2, B_STOREY, 0, storey, -1, true);
	button(e, w, x + COLS * CELL_W * 3 / 4, y, COLS * CELL_W / 4, B_STOREY, 1, tr("Up"), -1, false);
	y += ROW_H + 8;
	paint_context(e, w, x, y, true);
	wlwin_pane_end(w);
}

/* the pointer is on the card */
static bool on_card(const struct ced *e, const struct wlwin *w, double px, double py)
{
	struct wlcard c = { e->card_x, e->card_y, e->card_w, e->card_h };
	return !e->hidden && wlcard_over(w, &c, (int)px, (int)py);
}

/* the whole plan in view */
static void fit(struct ced *e, const struct wlwin *w)
{
	float x0 = CE_FAR, y0 = CE_FAR, x1 = 0, y1 = 0;
	for (int i = 0; i < e->d.rooms; i++) {
		float a, b, c, d;
		ce_bounds(&e->d.room[i], &a, &b, &c, &d);
		x0 = fminf(x0, a);
		y0 = fminf(y0, b);
		x1 = fmaxf(x1, c);
		y1 = fmaxf(y1, d);
	}
	if (x1 <= x0) {
		x0 = y0 = 0;
		x1 = y1 = 20;
	}
	float cw = (float)(w->bw - CARD_W - 16), ch = (float)(w->bh - STATUS_H);   /* (beside the card) */
	e->zoom = fminf(48.0f, fmaxf(5.0f, fminf(cw / (x1 - x0 + 4), ch / (y1 - y0 + 4))));
	e->vx = (x0 + x1) * 0.5f - cw * 0.5f / e->zoom;
	e->vy = (y0 + y1) * 0.5f - ch * 0.5f / e->zoom;
	e->placed = true;
}

void ced_paint(struct ced *e, struct wlwin *w)
{
	e->far_zoom = fminf(5.0f, (float)(w->bh - STATUS_H) / (CE_FAR + 4));      /* (all the space fits in the window) */
	if (!e->placed) {
		fit(e, w);
		if (!e->card_w) {
			e->card_x = LM_MAX(w->bw - CARD_W - 8, 0);
			e->card_y = 8;
		}
	}
	paint_canvas(e, w);
	e->buttons = 0;
	wlwin_fill(w, 0, w->bh - STATUS_H, w->bw, STATUS_H, 0x1c1814u);
	char t[300];
	/* (the whole level is built to be checked: only when it has changed, and not in the middle of a drag) */
	if (!e->judged || (e->drag == D_NONE && memcmp(&e->checked, &e->d, sizeof e->d))) {
		e->checked = e->d;
		e->wrong = ce_check(&e->d, NULL);
		e->judged = true;
	}
	const char *wrong = e->wrong;
	char name[24 + CL_NAME] = "";
	snprintf(name, sizeof name, "%s", tr("file"));
	if (e->number >= 0)
		snprintf(name, sizeof name, tr("level %d"), e->number);
	if (e->d.name[0])
		snprintf(name + strlen(name), sizeof name - strlen(name), " \"%s\"", e->d.name);
	if (e->naming) {
		wlwin_text(w, 6, w->bh - STATUS_H + (STATUS_H - LM_FONT_H) / 2, tr("Name:"), 1, 0xffd890u, 0);
		int x = 12 + lm_font_text_width(tr("Name:"));
		wltext_paint(w, x, w->bh - STATUS_H + (STATUS_H - LM_FONT_H) / 2, w->bw - x - 8, e->name, true, 0xffffffu, lm_theme.accent, 0xffd890u);
	} else {
		snprintf(t, sizeof t, "%s%s: %s%s", name, e->dirty ? " *" : "", e->msg[0] ? e->msg : wrong ? wrong : tr("Ready to play."), e->hidden ? tr("  (Tab: tools)") : "");
		wlwin_text(w, 6, w->bh - STATUS_H + (STATUS_H - LM_FONT_H) / 2, t, 1, wrong && !e->msg[0] ? 0xffb060u : 0xd8d0c0u, w->bw - 12);
	}
	if (!e->hidden && !e->covered)          /* (the help's card and this one would be one card window, jumping to and fro) */
		paint_card(e, w);
}

/* ---- the pointer and the keys ---------------------------------------------------------------------------------------- */

static float round1(float v) { return roundf(v * 10.0f) / 10.0f; }

static enum ced_result play(struct ced *e)
{
	int room;
	const char *wrong = ce_check(&e->d, &room);
	if (wrong) {
		snprintf(e->msg, sizeof e->msg, "%s", wrong);
		if (room >= 0)
			e->sel = room;
		return CED_STAY;
	}
	ced_keep(e);
	return CED_PLAY;
}

/* nearer or farther, what is at (px, py) staying there */
static void zoom_at(struct ced *e, double px, double py, float by)
{
	float x = to_x(e, px), y = to_y(e, py);
	e->zoom = fminf(160.0f, fmaxf(e->far_zoom, e->zoom * by));
	e->vx = x - (float)px / e->zoom;
	e->vy = y - (float)py / e->zoom;
}

/* the buttons' and keys' zoom: -1 farther, 1 nearer, 0 the whole plan; round the middle of the window */
static void zoom_step(struct ced *e, const struct wlwin *w, int step)
{
	if (!step)
		e->placed = false;              /* (the next picture fits it) */
	else if (e->zoom > 0)
		zoom_at(e, (double)w->bw * 0.5, (double)(w->bh - STATUS_H) * 0.5, step > 0 ? 1.25f : 0.8f);
}

static enum ced_result press_button(struct ced *e, int id, int value)
{
	struct cl_room *r = e->sel >= 0 && e->sel < e->d.rooms ? &e->d.room[e->sel] : NULL;
	e->msg[0] = '\0';
	if (id != B_REMOVE)
		e->sure = false;
	if (e->naming && id != B_NAME)
		e->naming = false;
	switch (id) {
	case B_HELP:
		return CED_HELP;
	case B_TOOL:
		e->tool = value;
		e->rounding = false;
		if (value != T_SELECT)
			e->sel = -1;
		return CED_STAY;
	case B_TAB:
		e->tab = value;
		e->rounding = false;
		e->tool = T_SELECT;
		return CED_STAY;
	case B_HROOF:
		e->flat = !e->flat;
		return CED_STAY;
	case B_MODE:
		if (e->tool == T_WATER)
			e->water_mode = (e->water_mode + 1) % 3;
		else
			e->path_mode = !e->path_mode;
		return CED_STAY;
	case B_WIDTH: {
		float *width = e->tool == T_WATER ? &e->river_w : e->tool == T_BRIDGE ? &e->bridge_w : &e->path_w;
		*width = clampf(*width + 0.5f * (float)value, CE_WIDTH_MIN, CE_WIDTH_MAX);
		return CED_STAY;
	}
	case B_MAT:
		if (e->tool == T_BRIDGE)
			e->bridge_mat = (e->bridge_mat + 1) % N_ROADS;
		else
			e->path_mat = (e->path_mat + 1) % N_ROADS;
		return CED_STAY;
	case B_RADIUS: {
		if (!e->rounding)
			return CED_STAY;
		float had = ce_round_radius(&e->d, e->round_x, e->round_y, e->storey), want = fmaxf(0.0f, had + 0.5f * (float)value);
		struct cl_design before = e->d;
		float got = ce_round_set(&e->d, e->round_x, e->round_y, e->storey, want);
		if (got < 0.0f || (value > 0 && got <= had + 0.001f))
			snprintf(e->msg, sizeof e->msg, tr("There is no room for a rounder corner."));
		if (got >= 0.0f && memcmp(&before, &e->d, sizeof before))
			undo_push(e, &before);
		return CED_STAY;
	}
	case B_WWIDE:
	case B_WSILL:
	case B_WHIGH: {
		bool window = r && r->kind == CL_WINDOW;
		float wide = e->win_w, sill = e->win_sill, high = e->win_h, step = 0.1f * (float)value;
		if (window)
			ce_window_size(r, &wide, &sill, &high);
		wide += id == B_WWIDE ? step : 0;
		sill += id == B_WSILL ? step : 0;
		high += id == B_WHIGH ? step : 0;
		ce_window_fit(&wide, &sill, &high);
		if (window) {
			const char *why = NULL;
			struct cl_design before = e->d;
			if (!ce_window_set(&e->d, e->sel, NAN, NAN, wide, sill, high, &why)) {
				snprintf(e->msg, sizeof e->msg, "%s", why);
				return CED_STAY;
			}
			undo_push(e, &before);
		}
		/* (the next window is put in like this one) */
		e->win_w = wide;
		e->win_sill = sill;
		e->win_h = high;
		return CED_STAY;
	}
	case B_STOREY:
		e->rounding = false;
		e->storey = value < 0 ? LM_MAX(e->storey - 1, CE_LOW) : value > 0 ? LM_MIN(e->storey + 1, CE_HIGH) : e->storey;
		e->sel = -1;
		return CED_STAY;
	case B_HSTOREYS:
		e->house_storeys = LM_MIN(LM_MAX(e->house_storeys + value, 1), CE_HOUSE);
		return CED_STAY;
	case B_HSTYLE:
		e->house_logs = !e->house_logs;
		return CED_STAY;
	case B_THING:
		e->thing = value;
		return CED_STAY;
	case B_PIECE:
		e->piece = value;
		return CED_STAY;
	case B_GROUP:
		e->group = (e->group + 1) % (e->d.sites + 1);
		return CED_STAY;
	case B_SITEDEL:
		undo_push(e, &e->d);
		ce_site_delete(&e->d, value);
		e->group = 0;
		return CED_STAY;
	case B_FOE:
		e->foe = value;
		return CED_STAY;
	case B_FROM:
		e->from = (e->from + 1) % CL_SKILLS;
		return CED_STAY;
	case B_UNDO:
	case B_REDO:
		undo_step(e, id == B_REDO);
		return CED_STAY;
	case B_NAME:
		e->naming = true;
		memcpy(e->name, e->d.name, sizeof e->name);
		wltext_end(e->name);
		snprintf(e->msg, sizeof e->msg, tr("Type it, then Enter."));
		e->msg[0] = '\0';
		return CED_STAY;
	case B_REMOVE: {
		if (e->number < 0)
			return CED_STAY;
		if (!e->sure) {
			e->sure = true;
			snprintf(e->msg, sizeof e->msg, tr("Press it again to delete this level for good."));
			return CED_STAY;
		}
		int gone = e->number;
		if (unlink(e->path) != 0 && access(e->path, F_OK) == 0) {
			snprintf(e->msg, sizeof e->msg, tr("Cannot delete it."));
			return CED_STAY;
		}
		e->dirty = false;
		int next = -1;
		for (int i = LEVELS_MAX; i >= 0; i--)
			if (there(i))
				next = i;
		open_number(e, next >= 0 ? next : gone);
		snprintf(e->msg, sizeof e->msg, tr("Deleted level %d."), gone);
		return CED_STAY;
	}
	case B_SAVE:
		e->dirty = true;
		if (ced_keep(e))
			snprintf(e->msg, sizeof e->msg, tr("Saved."));
		return CED_STAY;
	case B_PLAY:
		return play(e);
	case B_BACK:
		return ced_keep(e) || e->locked ? CED_BACK : CED_STAY;
	case B_NEW:
	case B_PREV:
	case B_NEXT: {
		if (!ced_keep(e) && !e->locked)
			return CED_STAY;
		int now = e->number, next = -1;
		if (id == B_NEW) {
			for (int i = 1; i <= LEVELS_MAX && next < 0; i++)
				if (!there(i) && i != now)
					next = i;
		} else {
			for (int i = 1; i <= LEVELS_MAX + 1 && next < 0; i++) {
				int all = LEVELS_MAX + 1, k = (((now < 0 ? 0 : now) + (id == B_NEXT ? i : -i)) % all + all) % all;
				if (there(k))
					next = k;
			}
		}
		if (next >= 0 && next != now) {
			open_number(e, next);
			if (id == B_NEW) {
				e->dirty = true;                        /* (it is there from now on) */
				ced_keep(e);
			}
		} else {
			snprintf(e->msg, sizeof e->msg, id == B_NEW ? tr("No room for more levels.") : tr("There is no other level. New makes one."));
		}
		return CED_STAY;
	}
	default:
		break;
	}
	if (!r)
		return CED_STAY;
	undo_push(e, &e->d);
	switch (id) {
	case B_FLOOR:
		r->floor = round1(clampf(r->floor + 0.3f * (float)value, -9.0f, CL_STOREY * (float)CE_HIGH));
		break;
	case B_HEIGHT:
		r->height = round1(clampf(r->height + 0.2f * (float)value, 0.9f, CL_SKY_H));
		break;
	case B_TOP:
		r->top = round1(clampf(r->top + 0.3f * (float)value, r->floor + 0.3f, CL_STOREY * (float)CE_HIGH + 3.0f));
		break;
	case B_LIGHT:
		r->light = round1(clampf(r->light + 0.1f * (float)value, 0.2f, 1.0f));
		break;
	case B_STYLE:
		if (r->style < CL_ST_WATER)         /* (water, land, paths and fences have tools of their own) */
			r->style = (r->style + 1) % CL_ST_WATER;
		break;
	case B_KIND:
		r->kind = (r->kind + 1) % 4;
		if (r->kind == CL_LIFT && r->top <= r->floor)
			r->top = round1(r->floor + 1.2f);
		if (r->kind != CL_DOOR)
			r->key = CL_KEY_NONE;
		else
			r->top = 0.0f;
		break;
	case B_HOW:
		r->top = (float)((door_how(r) + 1) % CL_DOOR_N);
		break;
	case B_KEY:
		r->key = (r->key + 1) % 3;
		break;
	case B_DELHOUSE: {
		float a, b, c, d;
		ce_bounds(r, &a, &b, &c, &d);
		ce_house_delete(&e->d, (a + c) * 0.5f, (b + d) * 0.5f);
		e->sel = -1;
		break;
	}
	case B_DELETE:
		ce_room_delete(&e->d, e->sel);
		e->sel = -1;
		break;
	default:
		break;
	}
	return CED_STAY;
}

/* the corner of room r near (x, y), -1 none */
static int corner_near(const struct ced *e, const struct cl_room *r, float x, float y)
{
	for (int k = 0; k < r->n; k++)
		if (hypotf(r->x[k] - x, r->y[k] - y) < 8.0f / e->zoom)
			return k;
	return -1;
}

/* the wall of room r near (x, y): its first corner, -1 none */
static int wall_near(const struct ced *e, const struct cl_room *r, float x, float y)
{
	for (int k = 0; k < r->n; k++) {
		int l = (k + 1) % r->n;
		float ex = r->x[l] - r->x[k], ey = r->y[l] - r->y[k];
		float t = ((x - r->x[k]) * ex + (y - r->y[k]) * ey) / (ex * ex + ey * ey);
		t = t < 0 ? 0 : t > 1 ? 1 : t;
		if (hypotf(r->x[k] + ex * t - x, r->y[k] + ey * t - y) < 7.0f / e->zoom)
			return k;
	}
	return -1;
}

/* is (x, y) in a house, walls and all? */
static bool house_here(const struct ced *e, float x, float y)
{
	float x0, y0, x1, y1;
	return ce_house_at(&e->d, x, y, &x0, &y0, &x1, &y1);
}

/* a corner or a wall under the pointer (the chosen room's first): start dragging it */
static bool grab(struct ced *e, float x, float y)
{
	for (int pass = 0; pass < 2; pass++)
		for (int i = -1; i < e->d.rooms; i++) {
			int room = i < 0 ? e->sel : i;
			if (room < 0 || room >= e->d.rooms || !ce_on_storey(&e->d.room[room], e->storey) || e->d.room[room].style == CL_ST_LAND ||
			    e->d.room[room].kind == CL_WINDOW)     /* (its size is set on the card) */
				continue;
			int k = pass ? wall_near(e, &e->d.room[room], x, y) : corner_near(e, &e->d.room[room], x, y);
			if (k < 0)
				continue;
			e->sel = e->drag_index = room;
			e->corner = k;
			e->drag = pass ? D_EDGE : D_CORNER;
			return true;
		}
	return false;
}

/* a right click on the chosen room: on a corner it goes, on a wall a new one comes */
static bool corner_click(struct ced *e, float x, float y)
{
	struct cl_room r = e->d.room[e->sel];
	int k = corner_near(e, &r, x, y);
	if (k >= 0) {
		if (r.n <= 3) {
			snprintf(e->msg, sizeof e->msg, tr("A room has at least three corners."));
			return true;
		}
		for (int i = k; i + 1 < r.n; i++) {
			r.x[i] = r.x[i + 1];
			r.y[i] = r.y[i + 1];
		}
		r.n--;
	} else {
		k = wall_near(e, &r, x, y);
		if (k < 0)
			return false;
		if (r.n >= CL_ROOM_CORNERS) {
			snprintf(e->msg, sizeof e->msg, tr("No more corners for this room."));
			return true;
		}
		for (int i = r.n; i > k + 1; i--) {
			r.x[i] = r.x[i - 1];
			r.y[i] = r.y[i - 1];
		}
		r.x[k + 1] = snap(x, CE_GRID);
		r.y[k + 1] = snap(y, CE_GRID);
		r.n++;
	}
	if (ce_room_bad(&r) || ce_overlaps(&e->d, &r, e->sel)) {
		snprintf(e->msg, sizeof e->msg, tr("Not there: walls would cross or rooms overlap."));
		return true;
	}
	undo_push(e, &e->d);
	e->d.room[e->sel] = r;
	return true;
}

enum ced_result ced_press(struct ced *e, struct wlwin *w, double px, double py, int btn)
{
	e->px = px;
	e->py = py;
	if (e->drag != D_NONE)
		return CED_STAY;
	if (on_card(e, w, px, py)) {
		if (btn != 272)
			return CED_STAY;
		for (int k = 0; k < e->buttons; k++) {
			const struct ced_button *b = &e->button[k];
			if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h) {
				if (b->id != B_ZOOM)
					return press_button(e, b->id, b->value);
				zoom_step(e, w, b->value);
				return CED_STAY;
			}
		}
		if (py < e->card_y + TITLE_H) {                 /* the title: carry it */
			if (wlwin_pane_shown(w, WLPANE_CARD))
				wlwin_pane_move(w, WLPANE_CARD);
			else {
				e->moving = true;
				e->grab_x = px - e->card_x;
				e->grab_y = py - e->card_y;
			}
		}
		return CED_STAY;
	}
	if (py >= w->bh - STATUS_H || e->zoom <= 0)
		return CED_STAY;
	float x = to_x(e, px), y = to_y(e, py);
	e->msg[0] = '\0';
	e->sure = e->naming = false;
	e->before = e->d;
	float tx, ty, mx, my;
	if (btn == 272 && handles(e, w, &tx, &ty, &mx, &my)) {
		bool turn = hypot(px - tx, py - ty) <= 16.0;
		if (turn || hypot(px - mx, py - my) <= 16.0) {
			int i = turned_at(e, e->house_x, e->house_y);
			float angle = i >= 0 ? e->d.turn[i].angle : 0.0f;
			e->from_x = e->house_x, e->from_y = e->house_y;
			e->turn_from = atan2f(y - e->house_y, x - e->house_x) - angle;
			e->ax = x, e->ay = y;
			e->in_turn = -1;
			e->sel = -1;
			e->drag = turn ? D_TURN : D_HOUSE;
			return CED_STAY;
		}
	}
	turned_read(e);
	e->in_turn = ce_turn_hit(&e->d, x, y);
	if (e->in_turn < 0 && turned_at(e, x, y) >= 0 && btn == 272) {  /* (the straight house's place, the turned one not over it) */
		e->house = false;
		e->drag = D_PAN;
		e->sel = -1;
		return CED_STAY;
	}
	local(e, &x, &y);
	if (btn == 272 && e->tool == T_SELECT) {
		float part[32][4];
		e->house = e->storey >= 0 && ce_house_parts(&e->d, x, y, part, 32);
		if (e->house)
			e->house_x = 0.5f * (part[0][0] + part[0][2]), e->house_y = 0.5f * (part[0][1] + part[0][3]);
	}
	e->ax = e->bx = e->rx = x;
	e->ay = e->by = e->ry = y;
	if (btn != 272) {
		if (e->tool == T_SELECT && e->sel >= 0 && e->d.room[e->sel].kind != CL_WINDOW && corner_click(e, x, y))
			return CED_STAY;
		e->drag = D_PAN;
		return CED_STAY;
	}
	e->joined = (w->mods & LM_MOD_SHIFT) != 0;
	e->rounding = false;
	int item = item_at(e, x, y), foe = foe_at_point(e, x, y), room = ce_room_on(&e->d, x, y, e->storey);
	float z = room >= 0 ? fmaxf(e->d.room[room].floor, CL_STOREY * (float)e->storey) : 0.0f;
	switch (e->tool) {
	case T_SELECT:
		if (item >= 0) {
			e->drag = D_ITEM;
			e->drag_index = item;
		} else if (foe >= 0) {
			e->drag = D_FOE;
			e->drag_index = foe;
		} else if (ce_piece_at(&e->d, x, y, e->storey) >= 0) {
			e->drag = D_PIECE;
			e->drag_index = ce_piece_at(&e->d, x, y, e->storey);
			e->sel = -1;
		} else if (room >= 0 && e->d.room[room].kind == CL_WINDOW) {
			e->sel = e->drag_index = room;
			e->drag = D_WINDOW;
		} else if (ce_round_find(&e->d, x, y, e->storey, 8.0f / e->zoom, &e->round_x, &e->round_y)) {
			e->rounding = true;                             /* (a click chooses it, a drag still pulls a room's corner) */
			if (grab(e, x, y) && e->drag != D_CORNER)
				e->drag = D_NONE;
			if (e->drag != D_CORNER)
				e->sel = -1;
		} else if (grab(e, x, y)) {
			break;
		} else if (room >= 0 && !(e->d.room[room].style == CL_ST_LAND && e->d.room[room].kind == CL_PLAIN)) {
			e->sel = e->drag_index = room;
			e->drag = D_MOVE;
		} else {
			e->sel = -1;
			e->drag = D_PAN;
		}
		break;
	case T_WATER:
	case T_ROAD:
		if ((e->tool == T_WATER && e->water_mode != 2) || (e->tool == T_ROAD && e->path_mode != 1)) {
			if (e->storey) {
				snprintf(e->msg, sizeof e->msg, tr("Draw on the ground storey."));
				break;
			}
			e->line = (struct cl_stroke){ .style = e->tool == T_WATER ? CL_ST_WATER : k_roads[e->path_mat], .lake = e->tool == T_WATER && e->water_mode == 1,
			                              .width = e->tool == T_WATER ? e->river_w : e->path_w };
			ce_stroke_point(&e->line, x, y);
			e->drag = D_STROKE;
			break;
		}
		e->drag = D_NEW;
		e->ax = e->bx = snap(x, CE_GRID);
		e->ay = e->by = snap(y, CE_GRID);
		break;
	case T_ROOM:
	case T_DOOR:
	case T_LIFT:
	case T_STAIRS:
	case T_YARD:
	case T_HOUSE:
	case T_BALCONY:
	case T_FENCE:
	case T_WALL:
	case T_CELLAR:
	case T_SITE:
		e->drag = D_NEW;
		e->ax = e->bx = snap(x, CE_GRID);
		e->ay = e->by = snap(y, CE_GRID);
		break;
	case T_PINE:
	case T_TREE:
	case T_BUSH:
		if (e->storey || !ce_plant(&e->d, x, y, e->tool == T_PINE ? CL_DECO_PINE : e->tool == T_TREE ? CL_DECO_TREE : CL_DECO_BUSH))
			snprintf(e->msg, sizeof e->msg, tr("Trees grow on the land, a little apart."));
		e->drag = D_PLANT;                      /* (dragged on: more of them) */
		break;
	case T_EXIT: {
		const char *why = NULL;
		struct cl_design before = e->d;
		int made = ce_exit(&e->d, x, y, e->storey, &why);
		if (made < 0)
			snprintf(e->msg, sizeof e->msg, "%s", why);
		else
			undo_push(e, &before);
		break;
	}
	case T_WINDOW: {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (room >= 0 && e->d.room[room].kind == CL_WINDOW) {    /* (one that is there: chosen, to be changed or slid) */
			e->sel = e->drag_index = room;
			e->drag = D_WINDOW;
			break;
		}
		e->sel = -1;
		int made = ce_opening(&e->d, x, y, e->storey, false, e->win_w, e->win_sill, e->win_h, &why);
		if (made < 0)
			snprintf(e->msg, sizeof e->msg, "%s", why);
		else {
			undo_push(e, &before);
			e->sel = made;                  /* (the card now sizes this one) */
		}
		break;
	}
	case T_FURN: {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (ce_piece_place(&e->d, e->piece, x, y, e->storey, e->face, &why))
			undo_push(e, &before);
		else
			snprintf(e->msg, sizeof e->msg, "%s", why);
		break;
	}
	case T_THING:
		if (room >= 0 && (e->d.room[room].style == CL_ST_WATER || e->d.room[room].style == CL_ST_FENCE || e->d.room[room].style == CL_ST_WALL))
			snprintf(e->msg, sizeof e->msg, tr("Not in the water, on a fence or in a wall."));
		else if (room < 0 || item >= 0 || e->d.items >= CL_ITEMS)
			snprintf(e->msg, sizeof e->msg, room < 0 ? tr("Things go inside a room.") : item >= 0 ? tr("Something lies there already.") : tr("No more things."));
		else {
			undo_push(e, &e->d);
			e->d.item[e->d.items++] = (struct cl_item){ .x = snap(x, 0.1f), .y = snap(y, 0.1f), .kind = k_things[e->thing].kind, .key = k_things[e->thing].key,
			                                          .z = z };
		}
		break;
	case T_ENEMY:
		if (room >= 0 && (e->d.room[room].style == CL_ST_WATER || e->d.room[room].style == CL_ST_FENCE || e->d.room[room].style == CL_ST_WALL))
			snprintf(e->msg, sizeof e->msg, tr("Not in the water, on a fence or in a wall."));
		else if (room < 0 || foe >= 0 || e->d.foes >= CL_FOES)
			snprintf(e->msg, sizeof e->msg, room < 0 ? tr("Enemies go inside a room.") : foe >= 0 ? tr("One stands there already.") : tr("No more enemies."));
		else {
			undo_push(e, &e->d);
			e->d.foe[e->d.foes++] = (struct cl_foe_at){ .x = snap(x, 0.1f), .y = snap(y, 0.1f), .type = e->foe, .from = e->from, .z = z,
			                                         .group = e->group <= e->d.sites ? e->group : 0 };
		}
		break;
	case T_START:
		if (room < 0 || e->storey)
			snprintf(e->msg, sizeof e->msg, tr("The start goes inside a room on the ground."));
		else {
			undo_push(e, &e->d);
			if (hypotf(x - e->d.start_x, y - e->d.start_y) < 0.4f)     /* on it again: he turns */
				e->d.start_yaw = remainderf(e->d.start_yaw + 1.5708f, 6.2832f);
			else {
				e->d.start_x = snap(x, 0.1f);
				e->d.start_y = snap(y, 0.1f);
			}
		}
		break;
	case T_BRIDGE:
		if (e->storey) {
			snprintf(e->msg, sizeof e->msg, tr("Bridges are on the ground."));
			break;
		}
		e->ax = e->bx = x, e->ay = e->by = y;
		e->drag = D_BRIDGE;
		break;
	case T_ERASE: {
		int tree = e->storey ? -1 : ce_deco_at(&e->d, x, y);
		int piece = ce_piece_at(&e->d, x, y, e->storey);
		if (item < 0 && foe < 0 && !e->storey && ce_bridge_at(&e->d, x, y) >= 0) {
			undo_push(e, &e->d);
			ce_bridge_delete(&e->d, ce_bridge_at(&e->d, x, y));
		} else if (item < 0 && foe < 0 && piece >= 0) {
			undo_push(e, &e->d);
			ce_piece_delete(&e->d, piece);
		} else if (item < 0 && foe < 0 && tree >= 0) {
			undo_push(e, &e->d);
			memmove(&e->d.deco[tree], &e->d.deco[tree + 1], (size_t)(--e->d.decos - tree) * sizeof e->d.deco[0]);
		} else if (item < 0 && foe < 0 && e->storey >= 0 && (room < 0 || e->d.room[room].kind == CL_PLAIN) && house_here(e, x, y)) {
			struct cl_design before = e->d;         /* (its floor, its wall, or where only walls are left: all of the house) */
			if (ce_house_delete(&e->d, x, y)) {
				undo_push(e, &before);
				e->sel = -1;
				snprintf(e->msg, sizeof e->msg, tr("The house is gone. Undo brings it back."));
			}
		} else if (item < 0 && foe < 0 && !e->storey && (room < 0 || ce_outdoors(&e->d.room[room])) && ce_stroke_at(&e->d, x, y) >= 0) {
			undo_push(e, &e->d);
			ce_stroke_delete(&e->d, ce_stroke_at(&e->d, x, y));
		} else if (item < 0 && foe < 0 && room >= 0 && e->d.room[room].style == CL_ST_LAND && e->d.room[room].kind == CL_PLAIN) {
			snprintf(e->msg, sizeof e->msg, tr("That is the land itself."));
		} else if (item >= 0 || foe >= 0 || room >= 0) {
			undo_push(e, &e->d);
			if (item >= 0) {
				memmove(&e->d.item[item], &e->d.item[item + 1], (size_t)(--e->d.items - item) * sizeof e->d.item[0]);
			} else if (foe >= 0) {
				memmove(&e->d.foe[foe], &e->d.foe[foe + 1], (size_t)(--e->d.foes - foe) * sizeof e->d.foe[0]);
			} else {
				if (!ce_gate_delete(&e->d, room) && (e->d.room[room].kind != CL_PLAIN || !ce_to_land(&e->d, room)))
					ce_room_delete(&e->d, room);
				e->sel = -1;
			}
		}
		break;
	}
	default:
		break;
	}
	return CED_STAY;
}

void ced_motion(struct ced *e, struct wlwin *w, double px, double py)
{
	double ox = e->px, oy = e->py;
	e->px = px;
	e->py = py;
	if (e->moving) {
		e->card_x = (int)(px - e->grab_x);
		e->card_y = (int)(py - e->grab_y);
		return;
	}
	int hover = -1;
	for (int k = 0; on_card(e, w, px, py) && k < e->buttons; k++) {
		const struct ced_button *b = &e->button[k];
		if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
			hover = k;
	}
	e->hover = hover;
	if (e->drag == D_NONE || e->zoom <= 0)
		return;
	if (e->drag == D_PAN) {
		e->vx -= (float)(px - ox) / e->zoom;
		e->vy -= (float)(py - oy) / e->zoom;
		return;
	}
	float x = to_x(e, px), y = to_y(e, py);
	if (e->drag == D_TURN) {
		float step = (w->mods & LM_MOD_SHIFT ? 1.0f : 5.0f) * 0.01745329f;
		float angle = remainderf(atan2f(y - e->from_y, x - e->from_x) - e->turn_from, 6.2831853f);
		angle = roundf(angle / step) * step;
		const char *why = NULL;
		if (ce_house_turn(&e->d, e->from_x, e->from_y, angle, &why))
			snprintf(e->msg, sizeof e->msg, tr("Turned %d degrees (Shift: by one)."), (int)lroundf(angle / 0.01745329f));
		else
			snprintf(e->msg, sizeof e->msg, "%s", why);
		return;
	}
	if (e->drag == D_HOUSE) {
		static struct cl_design next;
		float dx = roundf((x - e->ax) / CE_GRID) * CE_GRID, dy = roundf((y - e->ay) / CE_GRID) * CE_GRID;
		const char *why = NULL;
		next = e->before;
		if ((dx == 0 && dy == 0) || ce_house_move(&next, e->from_x, e->from_y, dx, dy, &why)) {
			e->d = next;
			e->house_x = e->from_x + dx, e->house_y = e->from_y + dy;
			e->msg[0] = '\0';
		} else {
			snprintf(e->msg, sizeof e->msg, "%s", why);
		}
		return;
	}
	local(e, &x, &y);
	if (e->drag == D_PLANT) {
		ce_plant(&e->d, x, y, e->tool == T_PINE ? CL_DECO_PINE : e->tool == T_TREE ? CL_DECO_TREE : CL_DECO_BUSH);
		return;
	}
	if (e->drag == D_BRIDGE) {
		e->bx = x, e->by = y;
		return;
	}
	if (e->drag == D_STROKE) {
		ce_stroke_point(&e->line, x, y);
		return;
	}
	if (e->drag == D_PIECE) {
		struct cl_design *was = malloc(sizeof *was);
		if (was) {
			const char *why = NULL;
			*was = e->d;
			int kind = e->d.piece[e->drag_index].kind, face = e->d.piece[e->drag_index].dir;
			ce_piece_delete(&e->d, e->drag_index);
			if (ce_piece_place(&e->d, kind, x, y, e->storey, face, &why))
				e->drag_index = e->d.pieces - 1;
			else
				e->d = *was;
			free(was);
		}
		return;
	}
	if (e->drag == D_WINDOW) {                              /* (slid along its wall) */
		float wide, sill, high;
		const char *why = NULL;
		ce_window_size(&e->d.room[e->drag_index], &wide, &sill, &high);
		ce_window_set(&e->d, e->drag_index, x, y, wide, sill, high, &why);
		return;
	}
	if (e->drag == D_NEW) {
		e->bx = snap(x, CE_GRID);
		e->by = snap(y, CE_GRID);
		return;
	}
	if (e->drag == D_ITEM || e->drag == D_FOE) {
		if (ce_room_on(&e->d, x, y, e->storey) < 0)
			return;
		if (e->drag == D_ITEM) {
			e->d.item[e->drag_index].x = snap(x, 0.1f);
			e->d.item[e->drag_index].y = snap(y, 0.1f);
		} else {
			e->d.foe[e->drag_index].x = snap(x, 0.1f);
			e->d.foe[e->drag_index].y = snap(y, 0.1f);
		}
		return;
	}
	/* a room, a wall or a corner moved, from how it was when the drag began */
	const struct cl_room was = e->before.room[e->drag_index];
	float dx = roundf((x - e->ax) / CE_GRID) * CE_GRID, dy = roundf((y - e->ay) / CE_GRID) * CE_GRID;
	bool moves[CL_ROOM_CORNERS] = { false };
	for (int k = 0; k < was.n; k++)
		moves[k] = e->drag == D_MOVE || (e->drag == D_CORNER && k == e->corner) ||
		           (e->drag == D_EDGE && (k == e->corner || k == (e->corner + 1) % was.n));
	if (e->drag == D_EDGE) {                                /* a straight wall goes only across itself */
		int l = (e->corner + 1) % was.n;
		if (was.x[e->corner] == was.x[l])
			dy = 0;
		else if (was.y[e->corner] == was.y[l])
			dx = 0;
	}
	for (int k = 0; k < was.n; k++)
		if (moves[k]) {                                  /* (all stay on the plan) */
			dx = clampf(dx, CE_GRID - was.x[k], CE_FAR - was.x[k]);
			dy = clampf(dy, CE_GRID - was.y[k], CE_FAR - was.y[k]);
		}
	struct cl_design next = e->before;
	for (int i = 0; i < next.rooms; i++) {
		struct cl_room *r = &next.room[i];
		bool changed = i == e->drag_index;
		for (int k = 0; k < r->n; k++) {
			bool go = i == e->drag_index && moves[k];
			/* Shift: corners of the others at the same spot are dragged along, so shared walls stay shared */
			for (int q = 0; !go && e->joined && e->drag != D_MOVE && i != e->drag_index && q < was.n; q++)
				go = moves[q] && was.x[q] == r->x[k] && was.y[q] == r->y[k];
			if (go) {
				r->x[k] += dx;
				r->y[k] += dy;
				changed = true;
			}
		}
		if (changed && (ce_room_bad(r) || ce_overlaps(&next, r, i)) && i == e->drag_index && !e->joined)
			return;                                  /* (it stops at its neighbour) */
	}
	if (e->joined)
		for (int i = 0; i < next.rooms; i++)
			if (ce_room_bad(&next.room[i]) || ce_overlaps(&next, &next.room[i], i))
				return;
	e->d = next;
	if (e->drag == D_MOVE) {                                /* what is in it goes along */
		for (int i = 0; i < e->d.items; i++)
			if (ce_room_z(&e->before, e->d.item[i].x, e->d.item[i].y, e->d.item[i].z) == e->drag_index) {
				e->d.item[i].x += dx;
				e->d.item[i].y += dy;
			}
		for (int i = 0; i < e->d.foes; i++)
			if (ce_room_z(&e->before, e->d.foe[i].x, e->d.foe[i].y, e->d.foe[i].z) == e->drag_index) {
				e->d.foe[i].x += dx;
				e->d.foe[i].y += dy;
			}
		if (ce_room_z(&e->before, e->d.start_x, e->d.start_y, 0.0f) == e->drag_index) {
			e->d.start_x += dx;
			e->d.start_y += dy;
		}
	}
}

void ced_release(struct ced *e)
{
	int drag = e->drag;
	e->drag = D_NONE;
	e->moving = false;
	if (drag == D_NEW && (e->tool == T_HOUSE || e->tool == T_BALCONY)) {
		const char *why = NULL;
		struct cl_design before = e->d;
		float x0 = fminf(e->ax, e->bx), y0 = fminf(e->ay, e->by), x1 = fmaxf(e->ax, e->bx), y1 = fmaxf(e->ay, e->by);
		bool ok = e->tool == T_HOUSE ? ce_house(&e->d, x0, y0, x1, y1, e->house_storeys, e->house_logs ? CL_ST_LOGS : CL_ST_HOUSE, &why)
		                              : ce_balcony(&e->d, x0, y0, x1, y1, e->storey, &why);
		if (!ok) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
		if (e->tool == T_HOUSE && !e->flat)
			ce_roof(&e->d, x0, y0, x1, y1, e->house_storeys);
		undo_push(e, &before);
		e->sel = -1;
		return;
	}
	if (drag == D_NEW && (e->tool == T_YARD || e->tool == T_WATER || e->tool == T_ROAD || e->tool == T_FENCE)) {
		const char *why = NULL;
		struct cl_design before = e->d;
		float x0 = fminf(e->ax, e->bx), y0 = fminf(e->ay, e->by), x1 = fmaxf(e->ax, e->bx), y1 = fmaxf(e->ay, e->by);
		if (x1 - x0 < CE_GRID || y1 - y0 < CE_GRID) {
			snprintf(e->msg, sizeof e->msg, tr("Drag from corner to corner."));
			return;
		}
		int style = e->tool == T_WATER ? CL_ST_WATER : e->tool == T_ROAD ? k_roads[e->path_mat] : e->tool == T_FENCE ? CL_ST_FENCE : CL_ST_LAND;
		if (!ce_ground(&e->d, x0, y0, x1, y1, style, &why)) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
		undo_push(e, &before);
		e->sel = -1;
		return;
	}
	if (drag == D_NEW && e->tool == T_WALL) {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (!ce_wall(&e->d, fminf(e->ax, e->bx), fminf(e->ay, e->by), fmaxf(e->ax, e->bx), fmaxf(e->ay, e->by), e->storey, &why)) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
		undo_push(e, &before);
		e->sel = -1;
		return;
	}
	if (drag == D_BRIDGE) {
		const char *why = NULL;
		struct cl_design before = e->d;
		const struct cl_bridge_at g = { e->ax, e->ay, e->bx, e->by, e->bridge_w, k_roads[e->bridge_mat] };
		if (ce_bridge_add(&e->d, &g, &why))
			undo_push(e, &before);
		else
			snprintf(e->msg, sizeof e->msg, "%s", why);
		return;
	}
	if (drag == D_STROKE) {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (ce_stroke_add(&e->d, &e->line, &why))
			undo_push(e, &before);
		else
			snprintf(e->msg, sizeof e->msg, "%s", why);
		e->line.n = 0;
		return;
	}
	if (drag == D_NEW && e->tool == T_CELLAR) {
		const char *why = NULL;
		struct cl_design before = e->d;
		int made = ce_cellar(&e->d, fminf(e->ax, e->bx), fminf(e->ay, e->by), fmaxf(e->ax, e->bx), fmaxf(e->ay, e->by), e->storey, &why);
		if (made < 0) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
		undo_push(e, &before);
		e->sel = -1;
		if (e->storey >= 0)
			e->storey = -1;                 /* (to see what was dug) */
		snprintf(e->msg, sizeof e->msg, tr("A cellar, and stairs up out of it."));
		return;
	}
	if (drag == D_NEW && e->tool == T_STAIRS) {
		const char *why = NULL;
		struct cl_design before = e->d;
		float mx = (e->ax + e->bx) * 0.5f, my = (e->ay + e->by) * 0.5f;
		int under = ce_room_on(&e->d, mx, my, e->storey), over = ce_room_on(&e->d, mx, my, e->storey + 1);
		/* (in a house that has a floor above: up to it) */
		bool house = under >= 0 && over >= 0 && under != over;
		int n = house ? ce_house_stairs(&e->d, e->ax, e->ay, e->bx, e->by, e->storey, &why) : ce_stairs(&e->d, e->ax, e->ay, e->bx, e->by, &why);
		if (!n) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
		undo_push(e, &before);
		e->sel = e->d.rooms - 1;
		snprintf(e->msg, sizeof e->msg, tr("%d steps, up to %.1f."), n, (double)e->d.room[e->sel].floor);
		return;
	}
	if (drag == D_NEW && (e->tool == T_ROOM || e->tool == T_DOOR || e->tool == T_LIFT)) {       /* inside a house: cut into it */
		const char *why = NULL;
		struct cl_design before = e->d;
		int made = ce_inside(&e->d, fminf(e->ax, e->bx), fminf(e->ay, e->by), fmaxf(e->ax, e->bx), fmaxf(e->ay, e->by), e->storey,
		                     e->tool == T_ROOM ? CL_PLAIN : e->tool == T_DOOR ? CL_DOOR : CL_LIFT, &why);
		if (made >= 0) {
			undo_push(e, &before);
			e->sel = made;
			return;
		}
		if (made == -1) {
			snprintf(e->msg, sizeof e->msg, "%s", why);
			return;
		}
	}
	if (drag == D_NEW && e->tool == T_DOOR) {
		struct cl_room r;
		const char *why = NULL;
		struct cl_design before = e->d;
		int made = ce_opening(&e->d, e->rx, e->ry, e->storey, true, 0, 0, 0, &why);         /* (on a house wall: a door in it) */
		if (made >= 0) {
			undo_push(e, &before);
			e->sel = made;
			return;
		}
		why = NULL;
		int got = ce_slant_door(&e->d, e->rx, e->ry, to_x(e, e->px), to_y(e, e->py), 8.0f / e->zoom, &r, &why);
		if (got < 0 || (got > 0 && e->d.rooms >= CL_SECTORS)) {
			snprintf(e->msg, sizeof e->msg, "%s", got < 0 ? why : tr("No more rooms."));
			return;
		}
		if (got > 0) {
			undo_push(e, &e->d);
			e->d.room[e->d.rooms] = r;
			e->sel = e->d.rooms++;
			return;
		}
	}
	if (drag == D_NEW && e->tool == T_SITE) {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (ce_site_add(&e->d, fminf(e->ax, e->bx), fminf(e->ay, e->by), fmaxf(e->ax, e->bx), fmaxf(e->ay, e->by), &why))
			undo_push(e, &before);
		else {
			e->d = before;
			snprintf(e->msg, sizeof e->msg, "%s", why);
		}
		return;
	}
	if (drag == D_NEW) {
		float x0 = fminf(e->ax, e->bx), y0 = fminf(e->ay, e->by), x1 = fmaxf(e->ax, e->bx), y1 = fmaxf(e->ay, e->by);
		struct cl_room r = { .floor = CL_STOREY * (float)e->storey, .height = 2.5f, .light = 0.7f, .style = CL_ST_BRICK };
		ce_rect(&r, x0, y0, x1, y1);
		if (x1 - x0 < CE_GRID || y1 - y0 < CE_GRID) {
			snprintf(e->msg, sizeof e->msg, tr("Drag from corner to corner."));
			return;
		}
		if (e->tool == T_DOOR) {
			r.kind = CL_DOOR;
			r.height = 2.0f;
			r.style = CL_ST_STONE;
		}
		/* (a new room takes the floor of the one it is drawn against, on this storey) */
		for (int i = 0; i < e->d.rooms; i++) {
			const struct cl_room *o = &e->d.room[i];
			float a, b, c, d;
			ce_bounds(o, &a, &b, &c, &d);
			if (x0 <= c && a <= x1 && y0 <= d && b <= y1 && o->floor >= r.floor - 0.05f && o->floor < r.floor + CL_STOREY - 0.3f) {
				r.floor = o->floor;
				break;
			}
		}
		if (e->d.rooms >= CL_SECTORS || ce_overlaps(&e->d, &r, -1)) {
			int on = ce_room_on(&e->d, (x0 + x1) * 0.5f, (y0 + y1) * 0.5f, e->storey);
			snprintf(e->msg, sizeof e->msg, e->d.rooms >= CL_SECTORS ? tr("No more rooms.") :
			         on >= 0 && ce_outdoors(&e->d.room[on]) ? tr("Out of doors draw a House first, then rooms in it.") : tr("Rooms may touch, not lie on each other."));
			return;
		}
		if (e->tool == T_LIFT) {                        /* from the floor beside it, 1.2 m up */
			r.kind = CL_LIFT;
			r.style = CL_ST_METAL;
			r.top = r.floor + 1.2f;
		}
		undo_push(e, &e->d);
		e->d.room[e->d.rooms] = r;
		e->sel = e->d.rooms++;
		return;
	}
	if ((drag == D_MOVE || drag == D_EDGE || drag == D_CORNER || drag == D_ITEM || drag == D_FOE || drag == D_PLANT || drag == D_WINDOW || drag == D_PIECE || drag == D_TURN || drag == D_HOUSE) && memcmp(&e->d, &e->before, sizeof e->d))
		undo_push(e, &e->before), e->rounding = false;
	else if (drag == D_CORNER && e->rounding)
		e->sel = -1;                    /* (only clicked: the corner is chosen, not the room) */
}

void ced_wheel(struct ced *e, struct wlwin *w, int step)
{
	if (e->zoom <= 0 || on_card(e, w, e->px, e->py))
		return;
	zoom_at(e, e->px, e->py, step < 0 ? 1.2f : 1.0f / 1.2f);       /* (what is under the pointer stays there) */
}

static void turn_piece(struct ced *e, const struct wlwin *w)
{
	static const char *const facing[4] = { "south", "north", "east", "west" };
	static const int next[4] = { CL_DIR_WEST, CL_DIR_EAST, CL_DIR_SOUTH, CL_DIR_NORTH };
	int i = -1;
	if (e->zoom > 0 && !on_card(e, w, e->px, e->py)) {
		float x = to_x(e, e->px), y = to_y(e, e->py);
		turned_read(e);
		e->in_turn = ce_turn_hit(&e->d, x, y);
		local(e, &x, &y);
		i = ce_piece_at(&e->d, x, y, e->storey);
	}
	if (i >= 0) {
		const char *why = NULL;
		struct cl_design before = e->d;
		if (ce_piece_turn(&e->d, i, &why))
			undo_push(e, &before);
		else
			snprintf(e->msg, sizeof e->msg, "%s", why);
	} else if (e->tool == T_FURN) {
		e->face = next[e->face];
		snprintf(e->msg, sizeof e->msg, tr("Away from a wall it will face %s."), facing[e->face]);
	}
}

enum ced_result ced_keypress(struct ced *e, struct wlwin *w, uint32_t code)
{
	bool ctrl = (w->mods & LM_MOD_CTRL) != 0, shift = (w->mods & LM_MOD_SHIFT) != 0;
	if (e->drag != D_NONE)
		return CED_STAY;
	if (e->naming) {
		uint32_t ks = lm_keymap_keysym(code, w->mods);
		if (ks == LM_KS_Escape) {
			e->naming = false;
		} else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
			e->naming = false;
			if (strcmp(e->name, e->d.name)) {
				undo_push(e, &e->d);
				memcpy(e->d.name, e->name, sizeof e->d.name);
			}
		} else {
			wltext_edit(&e->clip, e->name, sizeof e->name, ks, w->mods);
		}
		return CED_STAY;
	}
	if (code == 15) {                                       /* Tab */
		e->hidden = !e->hidden;
		e->moving = false;
		return CED_STAY;
	}
	if (!ctrl && code == 19 && (e->tool == T_FURN || e->tool == T_SELECT)) {      /* R: the furniture under the pointer, or the next one */
		turn_piece(e, w);
		return CED_STAY;
	}
	if (ctrl && code == 31)                                 /* Ctrl+S */
		return press_button(e, B_SAVE, 0);
	if (ctrl && code == 44)                                 /* Ctrl+Z, with Shift: again */
		return press_button(e, shift ? B_REDO : B_UNDO, 0);
	if (ctrl && code == 21)                                 /* Ctrl+Y */
		return press_button(e, B_REDO, 0);
	if (code == 28)                                         /* Enter */
		return play(e);
	if (code == 1)                                          /* Esc */
		return press_button(e, B_BACK, 0);
	if (code == 104 || code == 109)                         /* PgUp, PgDn: the storeys */
		return press_button(e, B_STOREY, code == 104 ? 1 : -1);
	if (code == 111 && e->sel >= 0)                         /* Delete */
		return press_button(e, B_DELETE, 0);
	if (code == 13 || code == 78)                           /* + and -, 0: all of it */
		zoom_step(e, w, 1);
	else if (code == 12 || code == 74)
		zoom_step(e, w, -1);
	else if (code == 11 || code == 82)
		zoom_step(e, w, 0);
	if (e->zoom > 0) {
		float step = 40.0f / e->zoom;
		if (code == 105)
			e->vx -= step;
		else if (code == 106)
			e->vx += step;
		else if (code == 103)
			e->vy -= step;
		else if (code == 108)
			e->vy += step;
	}
	return CED_STAY;
}
