/* cellaredit_ui.c - see cellaredit_ui.h. */
#include "cellaredit_ui.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cellarview.h"
#include "font.h"
#include "theme.h"
#include "uikit.h"
#include "wlcard.h"

#define BAR_H 60                /* two rows of buttons */
#define PANEL_W 156
#define STATUS_H 22
#define ROW_H 24
#define LEVELS_MAX 99

enum { T_SELECT, T_ROOM, T_DOOR, T_THING, T_ENEMY, T_START, T_ERASE, T_N };
enum { B_TOOL = 1, B_NEW, B_PREV, B_NEXT, B_SAVE, B_UNDO, B_PLAY, B_BACK, B_FLOOR, B_HEIGHT, B_TOP, B_LIGHT, B_STYLE, B_KIND, B_KEY, B_DELETE, B_THING,
       B_FOE, B_FROM };
enum { D_NONE, D_NEW, D_MOVE, D_EDGE, D_PAN, D_ITEM, D_FOE };

static const char *const k_tools[T_N] = { "Select", "Room", "Door", "Thing", "Enemy", "Start", "Erase" };
static const char *const k_styles[CL_ST_N] = { "Brick", "Stone", "Racks", "Coal", "Metal", "Earth" };
static const uint32_t k_style_rgb[CL_ST_N] = { 0x8a4a38u, 0x6e6a62u, 0x2e5a40u, 0x34343cu, 0x7a6258u, 0x685038u };
static const char *const k_kinds[] = { "Room", "Door", "Lift", "Exit" };
static const char *const k_keys[] = { "no key", "brass", "red" };
static const char *const k_foes[CL_F_N] = { "Mouse", "Rat", "Thrower" };
static const char *const k_froms[CL_SKILLS] = { "Kitten up", "Cat up", "Tiger only" };
/* what the Thing tool offers: a kind, and for a key which */
static const struct {
	const char *name, *mark;
	int kind, key;
} k_things[] = {
	{ "Brass key", "K", CL_IT_KEY, CL_KEY_BRASS }, { "Red key", "K", CL_IT_KEY, CL_KEY_RED }, { "Cheese", "C", CL_IT_CHEESE, 0 },
	{ "Milk", "M", CL_IT_MILK, 0 }, { "Corks", "c", CL_IT_CORKS, 0 }, { "Bottles", "b", CL_IT_BOTTLES, 0 }, { "Double gun", "2", CL_IT_DOUBLE, 0 },
	{ "Champagne", "F", CL_IT_FIZZ, 0 },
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

static void undo_clear(struct ced *e)
{
	while (e->undos)
		free(e->undo[--e->undos]);
}

static void read_in(struct ced *e)
{
	char err[160];
	undo_clear(e);
	e->dirty = e->locked = false;
	e->sel = -1;
	e->drag = D_NONE;
	e->placed = false;
	e->msg[0] = '\0';
	if (access(e->path, F_OK) != 0) {
		ce_new(&e->d);
		snprintf(e->msg, sizeof e->msg, "A new level. Draw rooms that touch; a door goes between two.");
	} else if (!ce_load(&e->d, e->path, err, sizeof err)) {
		ce_new(&e->d);
		e->locked = true;
		snprintf(e->msg, sizeof e->msg, "%s The file is left as it is.", err);
	}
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
	e->from = e->foe = 0;
	e->tool = T_SELECT;
	e->hover = -1;
	if (path) {
		e->number = 0;
		snprintf(e->path, sizeof e->path, "%s", path);
		read_in(e);
		return;
	}
	int first = 1;
	for (int i = LEVELS_MAX; i >= 1; i--)
		if (there(i))
			first = i;
	open_number(e, e->number && there(e->number) ? e->number : first);      /* (the one that was up last) */
}

bool ced_keep(struct ced *e)
{
	char err[160], dir[PATH_MAX];
	if (!e->dirty)
		return true;
	if (e->locked) {
		snprintf(e->msg, sizeof e->msg, "Not saved: the file could not be read and is left as it is. New makes another.");
		return false;
	}
	if (e->number)
		own_path(dir, sizeof dir, e->number, true);             /* (makes the folder) */
	if (!ce_save(&e->d, e->path, err, sizeof err)) {
		snprintf(e->msg, sizeof e->msg, "%s", err);
		return false;
	}
	e->dirty = false;
	return true;
}

void ced_close(struct ced *e)
{
	ced_keep(e);
	undo_clear(e);
}

/* ---- changes --------------------------------------------------------------------------------------------------------- */

static void undo_push(struct ced *e, const struct cl_design *d)
{
	struct cl_design *copy = malloc(sizeof *copy);
	if (!copy)
		return;
	*copy = *d;
	if (e->undos == CED_UNDO) {
		free(e->undo[0]);
		memmove(e->undo, e->undo + 1, (size_t)(--e->undos) * sizeof e->undo[0]);
	}
	e->undo[e->undos++] = copy;
	e->dirty = true;
}

static void undo_pop(struct ced *e)
{
	if (!e->undos)
		return;
	struct cl_design *d = e->undo[--e->undos];
	e->d = *d;
	free(d);
	e->sel = -1;
	e->dirty = true;
}

/* ---- where ----------------------------------------------------------------------------------------------------------- */

static float to_x(const struct ced *e, double px) { return e->vx + (float)px / e->zoom; }
static float to_y(const struct ced *e, double py) { return e->vy + (float)(py - BAR_H) / e->zoom; }
static int at_x(const struct ced *e, float x) { return (int)lroundf((x - e->vx) * e->zoom); }
static int at_y(const struct ced *e, float y) { return BAR_H + (int)lroundf((y - e->vy) * e->zoom); }

static float snap(float v, float step)
{
	v = roundf(v / step) * step;
	return v < CE_GRID ? CE_GRID : v > CE_FAR ? CE_FAR : v;
}

static int item_at(const struct ced *e, float x, float y)
{
	for (int i = e->d.items - 1; i >= 0; i--)
		if (hypotf(e->d.item[i].x - x, e->d.item[i].y - y) < 0.35f)
			return i;
	return -1;
}

static int foe_at_point(const struct ced *e, float x, float y)
{
	for (int i = e->d.foes - 1; i >= 0; i--)
		if (hypotf(e->d.foe[i].x - x, e->d.foe[i].y - y) < 0.35f)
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

static void paint_room(struct ced *e, struct wlwin *w, const struct cl_room *r, bool chosen)
{
	int x = at_x(e, r->x0), y = at_y(e, r->y0), ww = at_x(e, r->x1) - x, hh = at_y(e, r->y1) - y;
	uint32_t rgb = k_style_rgb[r->style];
	if (r->kind == CL_DOOR)
		rgb = r->key ? cl_key_rgb(r->key) : 0xb07840u;
	else if (r->kind == CL_EXIT)
		rgb = 0x3c9a4cu;
	rgb = lm_mix_rgb(rgb, r->floor > 0 ? 0xffffffu : 0x000000u, fminf(0.5f, fabsf(r->floor) * 0.18f));
	wlwin_fill(w, x, y, ww, hh, rgb);
	if (r->kind == CL_LIFT)
		for (int s = 4; s < hh; s += 8)
			wlwin_fill(w, x + 2, y + s, ww - 4, 2, 0xd8c890u);
	frame(w, x, y, ww, hh, chosen ? 3 : 1, chosen ? 0xffffffu : 0x101010u);
	char t[32];
	if (r->kind == CL_LIFT)
		snprintf(t, sizeof t, "%.1f-%.1f", (double)r->floor, (double)r->top);
	else
		snprintf(t, sizeof t, "%.1f", (double)r->floor);
	if (lm_font_text_width(t) + 8 < ww && hh > LM_FONT_H + 6 && r->kind != CL_DOOR)
		wlwin_text(w, x + 4, y + 3, t, 1, 0xf0e8d0u, 0);
}

static void paint_canvas(struct ced *e, struct wlwin *w)
{
	int cw = w->bw - PANEL_W, ch = w->bh - BAR_H - STATUS_H;
	wlwin_fill(w, 0, BAR_H, cw, ch, 0x181614u);
	for (int x = (int)ceilf(e->vx); at_x(e, (float)x) < cw; x++)
		wlwin_fill(w, at_x(e, (float)x), BAR_H, 1, ch, x % 5 ? 0x262320u : 0x383430u);
	for (int y = (int)ceilf(e->vy); at_y(e, (float)y) < BAR_H + ch; y++)
		wlwin_fill(w, 0, at_y(e, (float)y), cw, 1, y % 5 ? 0x262320u : 0x383430u);
	for (int i = 0; i < e->d.rooms; i++)
		paint_room(e, w, &e->d.room[i], i == e->sel);
	int s = (int)fmaxf(12.0f, e->zoom * 0.5f);
	for (int i = 0; i < e->d.items; i++) {
		const struct cl_item *it = &e->d.item[i];
		const char *mark = "?";
		for (int k = 0; k < N_THINGS; k++)
			if (k_things[k].kind == it->kind && (it->kind != CL_IT_KEY || k_things[k].key == it->key))
				mark = k_things[k].mark;
		int x = at_x(e, it->x), y = at_y(e, it->y);
		wlwin_round_fill(w, x - s / 2, y - s / 2, s, s, 3, it->kind == CL_IT_KEY ? cl_key_rgb(it->key) : 0xe8e0c8u);
		wlwin_text(w, x - lm_font_text_width(mark) / 2, y - LM_FONT_H / 2, mark, 1, 0x101010u, 0);
	}
	for (int i = 0; i < e->d.foes; i++) {
		const struct cl_foe_at *f = &e->d.foe[i];
		static const uint32_t rgb[CL_F_N] = { 0xb0b6c0u, 0xa86840u, 0x4c84c8u };
		int x = at_x(e, f->x), y = at_y(e, f->y), d = f->type == CL_F_RAT ? s + 6 : s;
		char mark[2] = { k_foes[f->type][0], 0 };
		wlwin_round_fill(w, x - d / 2, y - d / 2, d, d, d / 2, rgb[f->type]);
		if (f->from == CL_TIGER)
			frame(w, x - d / 2 - 2, y - d / 2 - 2, d + 4, d + 4, 2, 0xff5040u);
		wlwin_text(w, x - lm_font_text_width(mark) / 2, y - LM_FONT_H / 2, mark, 1, 0x101010u, 0);
	}
	float cx = (float)at_x(e, e->d.start_x), cy = (float)at_y(e, e->d.start_y), c = cosf(e->d.start_yaw), sn = sinf(e->d.start_yaw);
	line(w, cx + c * 12, cy + sn * 12, cx - c * 7 - sn * 7, cy - sn * 7 + c * 7, 0xffa030u);
	line(w, cx + c * 12, cy + sn * 12, cx - c * 7 + sn * 7, cy - sn * 7 - c * 7, 0xffa030u);
	line(w, cx - c * 7 - sn * 7, cy - sn * 7 + c * 7, cx - c * 7 + sn * 7, cy - sn * 7 - c * 7, 0xffa030u);
	if (e->drag == D_NEW) {
		int x = at_x(e, fminf(e->ax, e->bx)), y = at_y(e, fminf(e->ay, e->by));
		frame(w, x, y, at_x(e, fmaxf(e->ax, e->bx)) - x, at_y(e, fmaxf(e->ay, e->by)) - y, 2, 0xffffffu);
	}
}

static void button(struct ced *e, struct wlwin *w, int x, int y, int bw, int bh, int id, int value, const char *label, bool on)
{
	if (e->buttons == CED_BUTTONS)
		return;
	int k = e->buttons++;
	e->button[k] = (struct ced_button){ x, y, bw, bh, id, value };
	uint32_t fill = on ? lm_theme.btn_green : lm_theme.accent;
	wlcard_drop(w, x + 1, y + 1, bw - 2, bh - 2, fill, e->hover == k, false, label, lm_theme.text_bright);
}

/* a value with - and + beside it */
static void stepper(struct ced *e, struct wlwin *w, int y, int id, const char *name, float v)
{
	char t[40];
	int x = w->bw - PANEL_W + 4;
	snprintf(t, sizeof t, "%s %.1f", name, (double)v);
	wlwin_text(w, x + 2, y + (ROW_H - LM_FONT_H) / 2, t, 1, lm_theme.text, PANEL_W - 60);
	button(e, w, w->bw - 56, y, 26, ROW_H, id, -1, "-", false);
	button(e, w, w->bw - 30, y, 26, ROW_H, id, 1, "+", false);
}

static void paint_panel(struct ced *e, struct wlwin *w)
{
	int x = w->bw - PANEL_W, y = BAR_H + 4, bw = PANEL_W - 8;
	wlwin_fill(w, x, BAR_H, PANEL_W, w->bh - BAR_H - STATUS_H, lm_theme.background);
	x += 4;
	if (e->tool == T_THING) {
		for (int i = 0; i < N_THINGS; i++, y += ROW_H)
			button(e, w, x, y, bw, ROW_H, B_THING, i, k_things[i].name, e->thing == i);
	} else if (e->tool == T_ENEMY) {
		for (int i = 0; i < CL_F_N; i++, y += ROW_H)
			button(e, w, x, y, bw, ROW_H, B_FOE, i, k_foes[i], e->foe == i);
		y += 8;
		button(e, w, x, y, bw, ROW_H, B_FROM, 0, k_froms[e->from], false);
	} else if (e->sel >= 0 && e->sel < e->d.rooms) {
		const struct cl_room *r = &e->d.room[e->sel];
		button(e, w, x, y, bw, ROW_H, B_KIND, 0, k_kinds[r->kind], false);
		y += ROW_H + 2;
		stepper(e, w, y, B_FLOOR, "Floor", r->floor);
		y += ROW_H;
		stepper(e, w, y, B_HEIGHT, "Height", r->height);
		y += ROW_H;
		if (r->kind == CL_LIFT) {
			stepper(e, w, y, B_TOP, "Top", r->top);
			y += ROW_H;
		}
		stepper(e, w, y, B_LIGHT, "Light", r->light);
		y += ROW_H + 2;
		button(e, w, x, y, bw, ROW_H, B_STYLE, 0, k_styles[r->style], false);
		y += ROW_H;
		if (r->kind == CL_DOOR) {
			button(e, w, x, y, bw, ROW_H, B_KEY, 0, k_keys[r->key], false);
			y += ROW_H;
		}
		button(e, w, x, y + 4, bw, ROW_H, B_DELETE, 0, "Delete", false);
	} else {
		static const char *const help[] = { "Select a room", "to change it.", "", "Drag: move it,", "its edge: size.", "", "Right drag: pan", "Wheel: zoom",
			                            "Ctrl+Z: undo", "Enter: play" };
		for (size_t i = 0; i < sizeof help / sizeof help[0]; i++)
			wlwin_text(w, x + 2, y + (int)i * (LM_FONT_H + 4), help[i], 1, lm_theme.text_dim, bw);
	}
}

/* the whole plan in view */
static void fit(struct ced *e, const struct wlwin *w)
{
	float x0 = CE_FAR, y0 = CE_FAR, x1 = 0, y1 = 0;
	for (int i = 0; i < e->d.rooms; i++) {
		x0 = fminf(x0, e->d.room[i].x0);
		y0 = fminf(y0, e->d.room[i].y0);
		x1 = fmaxf(x1, e->d.room[i].x1);
		y1 = fmaxf(y1, e->d.room[i].y1);
	}
	if (x1 <= x0) {
		x0 = y0 = 0;
		x1 = y1 = 20;
	}
	float cw = (float)(w->bw - PANEL_W), ch = (float)(w->bh - BAR_H - STATUS_H);
	e->zoom = fminf(48.0f, fmaxf(10.0f, fminf(cw / (x1 - x0 + 4), ch / (y1 - y0 + 4))));
	e->vx = (x0 + x1) * 0.5f - cw * 0.5f / e->zoom;
	e->vy = (y0 + y1) * 0.5f - ch * 0.5f / e->zoom;
	e->placed = true;
}

void ced_paint(struct ced *e, struct wlwin *w)
{
	if (!e->placed)
		fit(e, w);
	paint_canvas(e, w);
	e->buttons = 0;
	wlwin_fill(w, 0, 0, w->bw, BAR_H, lm_theme.background);
	int tw = w->bw / T_N;
	for (int i = 0; i < T_N; i++)
		button(e, w, i * tw, 2, tw, 28, B_TOOL, i, k_tools[i], e->tool == i);
	static const struct {
		const char *name;
		int id;
	} files[] = { { "New", B_NEW }, { "Prev", B_PREV }, { "Next", B_NEXT }, { "Save", B_SAVE }, { "Undo", B_UNDO }, { "Play", B_PLAY }, { "Back", B_BACK } };
	for (int i = 0; i < 7; i++)
		button(e, w, i * tw, 31, tw, 28, files[i].id, 0, files[i].name, false);
	paint_panel(e, w);
	wlwin_fill(w, 0, w->bh - STATUS_H, w->bw, STATUS_H, 0x1c1814u);
	char t[300];
	int room;
	const char *wrong = ce_check(&e->d, &room);
	char name[24] = "file";
	if (e->number)
		snprintf(name, sizeof name, "level %d", e->number);
	snprintf(t, sizeof t, "%s%s: %s", name, e->dirty ? " *" : "", e->msg[0] ? e->msg : wrong ? wrong : "Ready to play.");
	wlwin_text(w, 6, w->bh - STATUS_H + (STATUS_H - LM_FONT_H) / 2, t, 1, wrong && !e->msg[0] ? 0xffb060u : 0xd8d0c0u, w->bw - 12);
}

/* ---- the pointer and the keys ---------------------------------------------------------------------------------------- */

static float round1(float v) { return roundf(v * 10.0f) / 10.0f; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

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

static enum ced_result press_button(struct ced *e, int id, int value)
{
	struct cl_room *r = e->sel >= 0 && e->sel < e->d.rooms ? &e->d.room[e->sel] : NULL;
	e->msg[0] = '\0';
	switch (id) {
	case B_TOOL:
		e->tool = value;
		if (value != T_SELECT)
			e->sel = -1;
		return CED_STAY;
	case B_THING:
		e->thing = value;
		return CED_STAY;
	case B_FOE:
		e->foe = value;
		return CED_STAY;
	case B_FROM:
		e->from = (e->from + 1) % CL_SKILLS;
		return CED_STAY;
	case B_UNDO:
		undo_pop(e);
		return CED_STAY;
	case B_SAVE:
		e->dirty = true;
		if (ced_keep(e))
			snprintf(e->msg, sizeof e->msg, "Saved.");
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
		int now = e->number, next = 0;
		if (id == B_NEW) {
			for (int i = 1; i <= LEVELS_MAX && !next; i++)
				if (!there(i) && i != now)
					next = i;
		} else {
			for (int i = 1; i <= LEVELS_MAX && !next; i++) {
				int k = ((now - 1 + (id == B_NEXT ? i : -i)) % LEVELS_MAX + LEVELS_MAX) % LEVELS_MAX + 1;
				if (there(k))
					next = k;
			}
		}
		if (next && next != now) {
			open_number(e, next);
			if (id == B_NEW) {
				e->dirty = true;                        /* (it is there from now on) */
				ced_keep(e);
			}
		} else {
			snprintf(e->msg, sizeof e->msg, id == B_NEW ? "No room for more levels." : "There is no other level. New makes one.");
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
		r->floor = round1(clampf(r->floor + 0.3f * (float)value, -1.5f, 2.4f));
		break;
	case B_HEIGHT:
		r->height = round1(clampf(r->height + 0.2f * (float)value, 0.9f, 5.0f));
		break;
	case B_TOP:
		r->top = round1(clampf(r->top + 0.3f * (float)value, r->floor + 0.3f, 3.6f));
		break;
	case B_LIGHT:
		r->light = round1(clampf(r->light + 0.1f * (float)value, 0.2f, 1.0f));
		break;
	case B_STYLE:
		r->style = (r->style + 1) % CL_ST_N;
		break;
	case B_KIND:
		r->kind = (r->kind + 1) % 4;
		if (r->kind == CL_LIFT && r->top <= r->floor)
			r->top = round1(r->floor + 1.2f);
		if (r->kind != CL_DOOR)
			r->key = CL_KEY_NONE;
		break;
	case B_KEY:
		r->key = (r->key + 1) % 3;
		break;
	case B_DELETE:
		ce_room_delete(&e->d, e->sel);
		e->sel = -1;
		break;
	default:
		break;
	}
	return CED_STAY;
}

enum ced_result ced_press(struct ced *e, struct wlwin *w, double px, double py, int btn)
{
	e->px = px;
	e->py = py;
	if (e->drag != D_NONE)
		return CED_STAY;
	if (btn == 272)
		for (int k = 0; k < e->buttons; k++) {
			const struct ced_button *b = &e->button[k];
			if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
				return press_button(e, b->id, b->value);
		}
	if (px >= w->bw - PANEL_W || py < BAR_H || py >= w->bh - STATUS_H || e->zoom <= 0)
		return CED_STAY;
	float x = to_x(e, px), y = to_y(e, py);
	e->msg[0] = '\0';
	e->before = e->d;
	e->ax = e->bx = x;
	e->ay = e->by = y;
	if (btn != 272) {
		e->drag = D_PAN;
		return CED_STAY;
	}
	int item = item_at(e, x, y), foe = foe_at_point(e, x, y), room = ce_room_at(&e->d, x, y);
	switch (e->tool) {
	case T_SELECT:
		if (item >= 0) {
			e->drag = D_ITEM;
			e->drag_index = item;
		} else if (foe >= 0) {
			e->drag = D_FOE;
			e->drag_index = foe;
		} else if (room >= 0) {
			const struct cl_room *r = &e->d.room[room];
			float near = 7.0f / e->zoom;
			e->sel = e->drag_index = room;
			e->edge = (x - r->x0 < near ? 1 : r->x1 - x < near ? 2 : 0) | (y - r->y0 < near ? 4 : r->y1 - y < near ? 8 : 0);
			e->drag = e->edge ? D_EDGE : D_MOVE;
		} else {
			e->sel = -1;
			e->drag = D_PAN;
		}
		break;
	case T_ROOM:
	case T_DOOR:
		e->drag = D_NEW;
		e->ax = e->bx = snap(x, CE_GRID);
		e->ay = e->by = snap(y, CE_GRID);
		break;
	case T_THING:
		if (room < 0 || item >= 0 || e->d.items >= CL_ITEMS)
			snprintf(e->msg, sizeof e->msg, room < 0 ? "Things go inside a room." : item >= 0 ? "Something lies there already." : "No more things.");
		else {
			undo_push(e, &e->d);
			e->d.item[e->d.items++] = (struct cl_item){ .x = snap(x, 0.1f), .y = snap(y, 0.1f), .kind = k_things[e->thing].kind, .key = k_things[e->thing].key };
		}
		break;
	case T_ENEMY:
		if (room < 0 || foe >= 0 || e->d.foes >= CL_FOES)
			snprintf(e->msg, sizeof e->msg, room < 0 ? "Enemies go inside a room." : foe >= 0 ? "One stands there already." : "No more enemies.");
		else {
			undo_push(e, &e->d);
			e->d.foe[e->d.foes++] = (struct cl_foe_at){ .x = snap(x, 0.1f), .y = snap(y, 0.1f), .type = e->foe, .from = e->from };
		}
		break;
	case T_START:
		if (room < 0)
			snprintf(e->msg, sizeof e->msg, "The start goes inside a room.");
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
	case T_ERASE:
		if (item >= 0 || foe >= 0 || room >= 0) {
			undo_push(e, &e->d);
			if (item >= 0) {
				memmove(&e->d.item[item], &e->d.item[item + 1], (size_t)(--e->d.items - item) * sizeof e->d.item[0]);
			} else if (foe >= 0) {
				memmove(&e->d.foe[foe], &e->d.foe[foe + 1], (size_t)(--e->d.foes - foe) * sizeof e->d.foe[0]);
			} else {
				ce_room_delete(&e->d, room);
				e->sel = -1;
			}
		}
		break;
	default:
		break;
	}
	return CED_STAY;
}

void ced_motion(struct ced *e, double px, double py)
{
	double ox = e->px, oy = e->py;
	e->px = px;
	e->py = py;
	int hover = -1;
	for (int k = 0; k < e->buttons; k++) {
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
	if (e->drag == D_NEW) {
		e->bx = snap(x, CE_GRID);
		e->by = snap(y, CE_GRID);
		return;
	}
	if (e->drag == D_ITEM || e->drag == D_FOE) {
		if (ce_room_at(&e->d, x, y) < 0)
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
	/* a room moved or sized, from how it was when the drag began */
	const struct cl_room was = e->before.room[e->drag_index];
	struct cl_room r = was;
	float dx = roundf((x - e->ax) / CE_GRID) * CE_GRID, dy = roundf((y - e->ay) / CE_GRID) * CE_GRID;
	if (e->drag == D_MOVE) {
		dx = clampf(dx, CE_GRID - was.x0, CE_FAR - was.x1);
		dy = clampf(dy, CE_GRID - was.y0, CE_FAR - was.y1);
		r.x0 += dx;
		r.x1 += dx;
		r.y0 += dy;
		r.y1 += dy;
	} else {
		if (e->edge & 1)
			r.x0 = clampf(was.x0 + dx, CE_GRID, was.x1 - CE_GRID);
		if (e->edge & 2)
			r.x1 = clampf(was.x1 + dx, was.x0 + CE_GRID, CE_FAR);
		if (e->edge & 4)
			r.y0 = clampf(was.y0 + dy, CE_GRID, was.y1 - CE_GRID);
		if (e->edge & 8)
			r.y1 = clampf(was.y1 + dy, was.y0 + CE_GRID, CE_FAR);
	}
	if (ce_overlaps(&e->before, &r, e->drag_index))
		return;                                         /* (it stops at its neighbour) */
	e->d = e->before;
	e->d.room[e->drag_index] = r;
	if (e->drag == D_MOVE) {                                /* what is in it goes along */
		for (int i = 0; i < e->d.items; i++)
			if (ce_room_at(&e->before, e->d.item[i].x, e->d.item[i].y) == e->drag_index) {
				e->d.item[i].x += dx;
				e->d.item[i].y += dy;
			}
		for (int i = 0; i < e->d.foes; i++)
			if (ce_room_at(&e->before, e->d.foe[i].x, e->d.foe[i].y) == e->drag_index) {
				e->d.foe[i].x += dx;
				e->d.foe[i].y += dy;
			}
		if (ce_room_at(&e->before, e->d.start_x, e->d.start_y) == e->drag_index) {
			e->d.start_x += dx;
			e->d.start_y += dy;
		}
	}
}

void ced_release(struct ced *e)
{
	int drag = e->drag;
	e->drag = D_NONE;
	if (drag == D_NEW) {
		struct cl_room r = { .x0 = fminf(e->ax, e->bx), .y0 = fminf(e->ay, e->by), .x1 = fmaxf(e->ax, e->bx), .y1 = fmaxf(e->ay, e->by),
		                     .height = 2.5f, .light = 0.7f, .style = CL_ST_BRICK };
		if (r.x1 - r.x0 < CE_GRID || r.y1 - r.y0 < CE_GRID) {
			snprintf(e->msg, sizeof e->msg, "Drag from corner to corner.");
			return;
		}
		if (e->tool == T_DOOR) {
			r.kind = CL_DOOR;
			r.height = 2.0f;
			r.style = CL_ST_STONE;
		}
		if (e->d.rooms >= CL_SECTORS || ce_overlaps(&e->d, &r, -1)) {
			snprintf(e->msg, sizeof e->msg, e->d.rooms >= CL_SECTORS ? "No more rooms." : "Rooms may touch, not lie on each other.");
			return;
		}
		/* (a new room takes the floor of the one it is drawn against) */
		for (int i = 0; i < e->d.rooms; i++) {
			const struct cl_room *o = &e->d.room[i];
			if (r.x0 <= o->x1 && o->x0 <= r.x1 && r.y0 <= o->y1 && o->y0 <= r.y1) {
				r.floor = o->floor;
				break;
			}
		}
		undo_push(e, &e->d);
		e->d.room[e->d.rooms] = r;
		e->sel = e->d.rooms++;
		return;
	}
	if ((drag == D_MOVE || drag == D_EDGE || drag == D_ITEM || drag == D_FOE) && memcmp(&e->d, &e->before, sizeof e->d))
		undo_push(e, &e->before);
}

void ced_wheel(struct ced *e, int step)
{
	if (e->zoom <= 0)
		return;
	float x = to_x(e, e->px), y = to_y(e, e->py);
	e->zoom = clampf(e->zoom * (step < 0 ? 1.2f : 1.0f / 1.2f), 8.0f, 96.0f);
	e->vx = x - (float)e->px / e->zoom;                     /* (what is under the pointer stays there) */
	e->vy = y - (float)(e->py - BAR_H) / e->zoom;
}

enum ced_result ced_keypress(struct ced *e, struct wlwin *w, uint32_t code, bool ctrl)
{
	(void)w;
	if (e->drag != D_NONE)
		return CED_STAY;
	if (ctrl && code == 31)                                 /* Ctrl+S */
		return press_button(e, B_SAVE, 0);
	if (ctrl && code == 44)                                 /* Ctrl+Z */
		return press_button(e, B_UNDO, 0);
	if (code == 28)                                         /* Enter */
		return play(e);
	if (code == 1)                                          /* Esc */
		return press_button(e, B_BACK, 0);
	if (code == 111 && e->sel >= 0)                         /* Delete */
		return press_button(e, B_DELETE, 0);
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
