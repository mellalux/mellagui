/* mellagui-cellar - Tom's Cellar: a first person game in a cellar, seen through the cat's eyes (the map and the movement cellar.c, the picture
 * cellarview.c). Claws and five guns, wind-up mice, rats and nut throwers, things to pick up and a panel, four levels, three ways
 * of how hard, music and sounds (hopsound.c), and an editor for levels of one's own (cellaredit_ui.c); doors, a lift and two keys; the way out is behind the red door.
 *
 * The keys below are the usual ones: the card "Controls" (its button, or F2) changes them, the mouse's speed and which way up is (cellarkeys.c, kept
 * in $XDG_CONFIG_HOME/mellagui/cellar-keys.conf).
 *
 * V sees the cat from behind (the third person); where there is no room behind it, the view is the cat's own.
 *
 * Click to play: the pointer is locked to the window (wlwin_lock_pointer) and its motion looks round. W A S D walk, Space jumps, Shift runs, the arrow
 * keys also turn and walk (without a pointer lock they are how to look round), the left button or Ctrl shoots (held: again and again), 1-6 or the wheel choose the weapon, E opens a door or calls the lift, Tab shows the map, M the music and N the sounds off and on, Esc pauses, Ctrl+Q quits.
 * Where one has got to, how hard and the sound switches are kept in $XDG_CONFIG_HOME/mellagui/cellar.conf.
 *
 * Options: --edit [FILE] (start in the editor), --size WxH, --render WxH (the size of the picture before it is scaled to the window), --threads N.
 * MELLAGUI_CELLAR_DUMP=FILE writes what the game holds there after every picture (for the tests). */
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "cellar.h"
#include "cellarart.h"
#include "cellarkeys.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "cellaredit_ui.h"
#include "cellarview.h"
#include "font.h"
#include "hopsound.h"
#include "keymap.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlwin.h"

enum { K_ESC = 1, K_Q = 16, K_ENTER = 28, K_F1 = 59, K_F2 = 60, K_F3 = 61, K_F4 = 62, K_F5 = 63, K_F6 = 64, K_SPACE = 57, K_HOME = 102, K_PGUP = 104, K_END = 107, K_PGDN = 109, K_1 = 2, K_BACKSPACE = 14, K_UP = 103, K_LEFT = 105, K_RIGHT = 106, K_DOWN = 108, K_DELETE = 111 };

#define TURN_RATE 2.4f                  /* radians a second by the arrow keys */
#define SENSITIVITY 0.00025f            /* radians a pixel of the locked pointer, times the Controls card's 1 .. 30 */
#define RENDER_W 960                    /* the picture is never made wider than this */
#define PANEL_H 68                      /* the panel at the bottom */

/* the buttons at the left (wlrail.h) */
enum { RB_PLAY, RB_RESTART, RB_NEW, RB_EDITOR, RB_VIEW, RB_MAP, RB_HELPERS, RB_MUSIC, RB_SOUNDS, RB_KEYS, RB_HELP, RB_N };
#define SURE_MS 3000                    /* Restart and New game want a second press within this */

struct app {
	struct wlwin win;
	struct cl_map map;              /* this game's copy: the doors, the lift, the keys taken */
	struct cl_player pl;
	bool playing, started, show_map, show_fps;
	bool held[256], jump;           /* keys that are down while playing */
	struct ck_keys keys;
	bool controls, waiting;         /* the Controls card is up; it waits for the key of the chosen place */
	int cell;                       /* the chosen place: act * CK_SLOTS + slot */
	char note[80];
	bool b_fire, shoot;             /* the button held, a press no step has seen yet */
	int shots;
	float kick;                     /* 1 .. 0 after a shot: the gun jumps */
	int lift_digit;                 /* the digit pressed last in a lift, and when: the first of two */
	double lift_at;
	bool left_paw;                  /* the claws strike with it this time: they take turns */
	float beam;                     /* seconds the laser's light is still seen */
	float behind;                   /* how far behind the cat the last picture was seen from, 0: through its eyes */
	double px, py;
	int hover, threads;
	int fix_w, fix_h;
	uint32_t *frame;
	size_t frame_cap;
	uint32_t face[64 * 64];
	int level, skill;               /* this game's */
	bool music, sounds;
	struct cl_player entry;         /* the cat as it came into the level: what dying or quitting goes back to */
	int foes_left;                  /* to hear one break */
	float seconds;                  /* in this level */
	bool helpers;                   /* the two cats of the computer's come along */
	unsigned clean;                 /* the world's buildings cleared, cl_sites_clean() */
	char note_clean[80];
	bool editing, custom;           /* the editor is up; the game on is a level of one's own, played from the editor */
	int own;                        /* the game has gone on to one's own levels: the number of the one that is up (0: not) */
	struct cl_design own_d;
	struct ced ed;
	int64_t jingle_ms;              /* a level's last tune is being played on the card: since when */
	const char *msg;
	int64_t msg_ms;
	float t;                        /* seconds played */
	int64_t fps_t0;
	int fps_n, fps;
	struct wlrail_anim ran;         /* the springs of the rail */
	int rail_hover;
	int sure;                       /* the rail's button pressed once that wants another press, and when */
	int64_t sure_ms;
	bool help_on;                   /* the help card is up */
	struct wlhelp help;
	bool has_pointer;
};

static const char *g_dump;

static void card_rect(const struct app *a, struct wlcard *c)
{
	c->w = LM_MIN(a->controls ? 520 : 500, a->win.bw - 16);
	c->h = LM_MIN(a->controls ? 344 : 244, a->win.bh - 16);       /* (eleven rows of keys) */
	wlcard_center(&a->win, c);
}

static void keys_release(struct app *a)
{
	memset(a->held, 0, sizeof a->held);
	a->jump = a->b_fire = a->shoot = false;
}

/* is one of the keys of an act down? */
static bool down_for(const struct app *a, int act)
{
	return a->held[a->keys.key[act][0]] || a->held[a->keys.key[act][1]];    /* (held[0] is never set) */
}

/* the first key of an act, to name it in a sentence */
static const char *key_of(const struct app *a, int act, char *out, size_t n)
{
	ck_key_name(a->keys.key[act][0] ? a->keys.key[act][0] : a->keys.key[act][1], out, n);
	return out;
}

static void say(struct app *a, const char *msg)
{
	a->msg = msg;
	a->msg_ms = lm_mono_ms();
	a->win.redraw = true;
}

/* ---- what is kept ---------------------------------------------------------------------------------------------------- */

static bool conf_path(char *out, size_t n, bool make)
{
	const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
	char dir[PATH_MAX];
	if (x && *x)
		snprintf(dir, sizeof dir, "%s", x);
	else if (h && *h)
		snprintf(dir, sizeof dir, "%s/.config", h);
	else
		return false;
	if (make)
		mkdir(dir, 0700);
	size_t len = strlen(dir);
	snprintf(dir + len, sizeof dir - len, "/mellagui");
	if (make)
		mkdir(dir, 0700);
	return (size_t)snprintf(out, n, "%s/cellar.conf", dir) < n;
}

static void conf_save(const struct app *a)
{
	char path[PATH_MAX], tmp[PATH_MAX + 8];
	if (a->custom || !conf_path(path, sizeof path, true))           /* (a level of one's own moves nothing on) */
		return;
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	/* a level got through: the next one is where one starts from here on (the last: the first again) */
	int level = a->level, own = a->own;
	unsigned clean = a->clean;
	if (a->pl.won && !a->own && a->level + 1 < CL_LEVELS)
		level++;
	else if (a->pl.won) {                   /* after the world come one's own, and after those the world again */
		own = ced_own_next(a->own);
		if (!own) {
			level = CL_WORLD;
			clean = 0;
		}
	}
	const struct cl_player *p = a->pl.won ? &a->pl : &a->entry;
	fprintf(f, "skill = %d\nmusic = %d\nsounds = %d\nlevel = %d\nhealth = %d\nweapon = %d\nowned = %u\ncorks = %d\nbottles = %d\n", a->skill, a->music,
	        a->sounds, level, p->health, p->weapon, p->owned, p->corks, p->bottles);
	fprintf(f, "own = %d\nhelpers = %d\nclean = %u\n", own, a->helpers, clean);
	if (fclose(f) == 0)
		rename(tmp, path);
}

/* the keys have their own file: they are the person's, whatever is being played */
static bool keys_path(char *out, size_t n, bool make)
{
	char path[PATH_MAX];
	if (!conf_path(path, sizeof path, make))
		return false;
	return (size_t)snprintf(out, n, "%.*s-keys.conf", (int)(strlen(path) - 5), path) < n;
}

static void keys_load(struct app *a)
{
	char path[PATH_MAX], text[4096];
	ck_defaults(&a->keys);
	FILE *f = keys_path(path, sizeof path, false) ? fopen(path, "r") : NULL;
	if (!f)
		return;
	text[fread(text, 1, sizeof text - 1, f)] = '\0';
	fclose(f);
	ck_parse(&a->keys, text);
}

static void keys_save(const struct app *a)
{
	char path[PATH_MAX], tmp[PATH_MAX + 8], text[4096];
	int len = ck_print(&a->keys, text, sizeof text);
	if (len < 0 || !keys_path(path, sizeof path, true))
		return;
	snprintf(tmp, sizeof tmp, "%s.tmp", path);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	bool ok = fwrite(text, 1, (size_t)len, f) == (size_t)len;
	if (fclose(f) == 0 && ok)
		rename(tmp, path);
}

static void conf_load(struct app *a)
{
	char path[PATH_MAX], line[128], key[32];
	long v;
	a->skill = CL_CAT;
	a->music = a->sounds = a->helpers = true;
	a->level = CL_WORLD;
	a->own = 0;
	a->clean = 0;
	a->entry = (struct cl_player){ .health = CL_HEALTH, .weapon = CL_W_POPGUN, .corks = CL_CORKS_START };
	FILE *f = conf_path(path, sizeof path, false) ? fopen(path, "r") : NULL;
	if (!f)
		return;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "%31s = %ld", key, &v) != 2 || v < 0 || v > 1000)
			continue;
		if (!strcmp(key, "skill") && v < CL_SKILLS)
			a->skill = (int)v;
		else if (!strcmp(key, "music"))
			a->music = v != 0;
		else if (!strcmp(key, "sounds"))
			a->sounds = v != 0;
		else if (!strcmp(key, "clean") && v < 1 << CL_SITES)
			a->clean = (unsigned)v;
		else if (!strcmp(key, "helpers"))
			a->helpers = v != 0;
		else if (!strcmp(key, "own"))
			a->own = (int)v;
		else if (!strcmp(key, "health"))
			a->entry.health = (int)v;
		else if (!strcmp(key, "weapon") && v < CL_W_N)
			a->entry.weapon = (int)v;
		else if (!strcmp(key, "owned"))
			a->entry.owned = (unsigned)v;
		else if (!strcmp(key, "corks"))
			a->entry.corks = (int)v;
		else if (!strcmp(key, "bottles"))
			a->entry.bottles = (int)v;
	}
	fclose(f);
	if (a->own && !ced_own_load(a->own, &a->own_d))          /* (it was taken away or broken since) */
		a->own = 0;
}

/* ---- the game -------------------------------------------------------------------------------------------------------- */

static void sound_state(const struct app *a)
{
	hs_set(a->music, a->sounds, a->playing);
}

/* a->level from its start, with what the cat had on coming in (a new game: as new); of the world, what is clean stays clean */
static void level_start(struct app *a)
{
	if (a->custom)
		cl_map_design(&a->map, &a->ed.d, a->skill);
	else if (a->own)
		cl_map_design(&a->map, &a->own_d, a->skill);
	else
		cl_map_load(&a->map, a->level, a->skill);
	bool world = !a->custom && !a->own && a->level == CL_WORLD;
	if (world)
		cl_clear_sites(&a->map, a->clean);
	cl_player_enter(&a->map, &a->pl, !a->custom && (a->own || a->level != CL_WORLD || a->clean) ? &a->entry : NULL);
	if (!a->custom)
		a->entry = a->pl;
	cl_pals(&a->map, &a->pl, a->helpers ? CL_PALS : 0);
	a->foes_left = cl_foes_left(&a->map);
	a->seconds = 0.0f;
	a->msg = NULL;
	a->started = a->show_map = false;
	a->shots = 0;
	a->kick = 0.0f;
	hs_tune(a->custom ? HS_CEL1 : HS_CEL1 + (a->own ? a->own : a->level) % 3);
}

static const char *game_name(const struct app *a)
{
	const struct cl_design *d = a->custom ? &a->ed.d : a->own ? &a->own_d : NULL;
	return !d ? cl_level_name(a->level) : d->name[0] ? d->name : "Your level";
}

static void play(struct app *a)
{
	if (a->seconds == 0.0f)
		say(a, game_name(a));
	a->jingle_ms = 0;
	a->playing = a->started = true;
	sound_state(a);
	a->hover = -1;
	wlwin_lock_pointer(&a->win, true);
	wlwin_hide_cursor(&a->win, true);
	a->win.redraw = true;
}

static void pause_game(struct app *a)
{
	a->playing = false;
	sound_state(a);
	keys_release(a);
	wlwin_lock_pointer(&a->win, false);
	wlwin_hide_cursor(&a->win, false);
	a->win.redraw = true;
}

/* ---- the picture ----------------------------------------------------------------------------------------------------- */

static void map_line(struct wlwin *w, float x0, float y0, float x1, float y1, uint32_t rgb)
{
	int n = 1 + (int)fmaxf(fabsf(x1 - x0), fabsf(y1 - y0));
	for (int i = 0; i <= n; i++)
		wlwin_fill(w, (int)(x0 + (x1 - x0) * (float)i / (float)n), (int)(y0 + (y1 - y0) * (float)i / (float)n), 2, 2, rgb);
}

static void panel_text(struct wlwin *w, int cx, int y, const char *s, int scale, uint32_t rgb)
{
	int x = cx - lm_font_text_width(s) * scale / 2;
	wlwin_text(w, x + 1, y + 1, s, scale, 0x000000u, 0);
	wlwin_text(w, x, y, s, scale, rgb, 0);
}

/* the plan of the cellar: walls bright, edges where the floor changes dim, the cat an arrow */
static void paint_map(struct app *a)
{
	struct wlwin *w = &a->win;
	const struct cl_map *m = &a->map;
	float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
	for (int i = 0; i < m->n; i++)
		for (int k = 0; k < m->s[i].n; k++) {
			x0 = fminf(x0, m->s[i].x[k]);
			y0 = fminf(y0, m->s[i].y[k]);
			x1 = fmaxf(x1, m->s[i].x[k]);
			y1 = fmaxf(y1, m->s[i].y[k]);
		}
	float z = fminf((float)(w->bw - 80) / (x1 - x0), (float)(w->bh - 80) / (y1 - y0));
	float ox = ((float)w->bw - (x1 - x0) * z) * 0.5f - x0 * z, oy = ((float)w->bh - (y1 - y0) * z) * 0.5f - y0 * z;
	wlwin_shade(w, 0, 0, w->bw, w->bh, 0x000000u, 170);
	for (int i = 0; i < m->n; i++) {
		const struct cl_sector *s = &m->s[i];
		for (int k = 0; k < s->n; k++) {
			int l = (k + 1) % s->n, b = s->next[k][0];
			uint32_t rgb = b < 0 ? 0xe8d8b0u : 0x6a5c44u;
			if (s->kind == CL_DOOR)
				rgb = s->key ? cl_key_rgb(s->key) : 0xb07840u;
			else if (b >= 0 && m->s[b].floor == s->floor)
				continue;
			map_line(w, ox + s->x[k] * z, oy + s->y[k] * z, ox + s->x[l] * z, oy + s->y[l] * z, rgb);
		}
	}
	for (int i = 0; i < m->items; i++)
		if (!m->item[i].taken)
			wlwin_fill(w, (int)(ox + m->item[i].x * z) - 3, (int)(oy + m->item[i].y * z) - 3, 7, 7, cl_key_rgb(m->item[i].key));
	for (int i = 0; m->level == CL_WORLD && !a->custom && !a->own && i < CL_SITES; i++) {
		float x, y;
		cl_site_at(i, &x, &y);
		char name[48];
		bool done = !cl_left(m, i + 1);
		snprintf(name, sizeof name, "%s%s", cl_site_name(i), done ? ": clean" : "");
		panel_text(w, (int)(ox + x * z), (int)(oy + y * z) - LM_FONT_H / 2, name, 1, done ? 0x80e070u : 0xff9070u);
	}
	float cx = ox + a->pl.x * z, cy = oy + a->pl.y * z, c = cosf(a->pl.yaw), s = sinf(a->pl.yaw);
	map_line(w, cx + c * 10, cy + s * 10, cx - c * 6 - s * 6, cy - s * 6 + c * 6, 0xffa030u);
	map_line(w, cx + c * 10, cy + s * 10, cx - c * 6 + s * 6, cy - s * 6 - c * 6, 0xffa030u);
}

/* in a lift: its buttons, the floor it is at lit */
static void paint_lift(struct app *a)
{
	struct wlwin *w = &a->win;
	int low, high, now;
	if (!cl_lift_floors(&a->map, &a->pl, &low, &high, &now))
		return;
	int n = high - low + 1, size = n > 10 ? 34 : 40, gap = 8, cols = LM_MIN(n, 10), rows = (n + cols - 1) / cols;
	int wide = cols * size + (cols - 1) * gap, x0 = (w->bw - wide) / 2, y = w->bh - PANEL_H - rows * (size + gap) - 6;
	panel_text(w, w->bw / 2, y - LM_FONT_H - 8, low < 1 ? "LIFT: press the floor's number (0 is the cellar)" : "LIFT: press the floor's number", 1, 0xffffffu);
	for (int i = 0; i < n; i++) {
		int floor = low + i, x = x0 + i % cols * (size + gap), top = y + i / cols * (size + gap);
		char t[8];
		snprintf(t, sizeof t, "%d", floor);
		wlwin_fill(w, x, top, size, size, 0x8a6a40u);
		wlwin_fill(w, x + 2, top + 2, size - 4, size - 4, floor == now ? 0xd8a040u : 0x1c1814u);
		panel_text(w, x + size / 2, top + size / 2 - LM_FONT_H, t, 2, floor == now ? 0x1c1814u : 0xffd890u);
	}
}

/* the panel: health, what is left to shoot, the weapons, the cat's face, the keys, the enemies; and what was last said at the top */
static void paint_hud(struct app *a)
{
	struct wlwin *w = &a->win;
	const struct cl_player *p = &a->pl;
	int top = w->bh - PANEL_H, col = w->bw / 6, big = top + 8, small = top + PANEL_H - LM_FONT_H - 6;
	char t[48];
	wlwin_fill(w, 0, top, w->bw, PANEL_H, 0x1c1814u);
	wlwin_fill(w, 0, top, w->bw, 2, 0x8a6a40u);
	for (int i = 1; i < 6; i++)
		wlwin_fill(w, i * col, top + 6, 1, PANEL_H - 12, 0x5a4830u);

	snprintf(t, sizeof t, "%d", p->health);
	panel_text(w, col / 2, big, t, 2, p->health > 30 ? 0xffd890u : 0xff5040u);
	panel_text(w, col / 2, small, "HEALTH", 1, 0xa89878u);

	int w_ = p->weapon, n = w_ == CL_W_FIZZ ? p->bottles : w_ == CL_W_LASER ? (int)p->charge : p->corks;
	if (w_ == CL_W_CLAWS)
		snprintf(t, sizeof t, "-");
	else
		snprintf(t, sizeof t, "%d", n);
	panel_text(w, col + col / 2, big, t, 2, w_ == CL_W_CLAWS || n > 0 ? 0xffd890u : 0xff5040u);
	panel_text(w, col + col / 2, small, w_ == CL_W_FIZZ ? "BOTTLES" : w_ == CL_W_LASER ? "CHARGE" : "CORKS", 1, 0xa89878u);

	static const char *const names[CL_W_N] = { "CLAWS", "POPGUN", "LASER", "FIZZ", "AUTO", "MINI" };
	int slot = (col - 8) / CL_W_N;
	for (int i = 0; i < CL_W_N; i++) {
		int x = 2 * col + 4 + i * slot;
		bool has = p->owned & 1u << i;
		if (i == p->weapon)
			wlwin_fill(w, x + 1, big, slot - 2, LM_FONT_H * 2, 0x6a5030u);
		snprintf(t, sizeof t, "%d", i + 1);
		panel_text(w, x + slot / 2, big, t, 2, has ? cl_loaded(p, i) ? 0xffd890u : 0x9a5040u : 0x4a4238u);
	}
	panel_text(w, 2 * col + col / 2, small, names[p->weapon], 1, 0xa89878u);

	int face = p->health <= 0 ? CL_FACE_DOWN : p->hurt > 0.0f ? CL_FACE_HIT : p->health < 50 ? CL_FACE_WORRIED : CL_FACE_FINE;
	for (int i = 0; i < 64 * 64; i++)
		a->face[i] = 0xff1c1814u;
	cl_draw_face(a->face, 64, 64, 64, 0, 0, 64, face);
	wlwin_blit(w, 3 * col + (col - 60) / 2, top + 5, 60, 60, a->face, 64, 64, 64);

	for (int key = CL_KEY_BRASS; key <= CL_KEY_RED; key++) {
		int x = 4 * col + col / 2 - CL_KEY_ART_W * 2 / 2, y = top + 8 + (key - CL_KEY_BRASS) * 20;
		for (int r = 0; r < CL_KEY_ART_H; r++)
			for (int c = 0; c < CL_KEY_ART_W; c++)
				if (cl_key_art[r][c] == '#' || cl_key_art[r][c] == '+')
					wlwin_fill(w, x + c * 2, y + r * 2, 2, 2, p->keys & 1u << key ? cl_key_rgb(key) : 0x3a342cu);
	}
	panel_text(w, 4 * col + col / 2, small, "KEYS", 1, 0xa89878u);

	bool world = a->map.level == CL_WORLD && !a->custom && !a->own;
	if (world)
		snprintf(t, sizeof t, "%d/%d", __builtin_popcount(cl_sites_clean(&a->map)), CL_SITES);
	else
		snprintf(t, sizeof t, "%d/%d", cl_foes_left(&a->map), a->map.foes);
	panel_text(w, 5 * col + col / 2, big, t, 2, 0xffd890u);
	panel_text(w, 5 * col + col / 2, small, world ? "CLEAN" : "ENEMIES", 1, 0xa89878u);

	if (a->msg && lm_mono_ms() - a->msg_ms < 3000)
		panel_text(w, w->bw / 2, 28, a->msg, 1, 0xffffffu);
}

static void helpers_switch(struct app *a)
{
	a->helpers = !a->helpers;
	cl_pals(&a->map, &a->pl, a->helpers ? CL_PALS : 0);
	conf_save(a);
	say(a, a->helpers ? "Smoke and Pepper are with you." : "You go alone.");
}

static void sound_switch(struct app *a, bool music)
{
	bool *on = music ? &a->music : &a->sounds;
	*on = !*on;
	sound_state(a);
	conf_save(a);
	if (a->playing)
		say(a, music ? (a->music ? "Music on." : "Music off.") : (a->sounds ? "Sounds on." : "Sounds off."));
}

/* what the card's buttons do, the main one last */
enum act { ACT_QUIT, ACT_EDITOR, ACT_SKILL, ACT_NEW, ACT_RESTART, ACT_PLAY, ACT_NEXT, ACT_AGAIN };

#define BUTTONS 5

/* is there somewhere to go on to? */
static bool level_done(const struct app *a)
{
	if (!a->pl.won)
		return false;
	if (a->custom)
		return a->ed.number && ced_own_next(a->ed.number);
	return (!a->own && a->level + 1 < CL_LEVELS) || ced_own_next(a->own);    /* (the world is after the levels) */
}

/* a game saved to go on with? */
static bool gone_on(const struct app *a)
{
	return a->own || a->level != CL_WORLD || a->clean;
}

static int card_acts(const struct app *a, int *acts)
{
	int n = 0;
	if (level_done(a)) {
		acts[n++] = ACT_NEXT;
	} else if (a->pl.health <= 0 || (a->custom && a->pl.won)) {
		if (!a->custom)
			acts[n++] = ACT_SKILL;
		acts[n++] = ACT_RESTART;                        /* ("Again": the only way on from here) */
	} else if (a->pl.won) {
		acts[n++] = ACT_SKILL;
		acts[n++] = ACT_AGAIN;                          /* a new game */
	} else {
		if (!a->started && !a->custom) {
			acts[n++] = ACT_SKILL;
			if (gone_on(a))
				acts[n++] = ACT_NEW;
		}
		acts[n++] = ACT_PLAY;
	}
	return n;
}

static const char *const k_skill_names[CL_SKILLS] = { "Kitten", "Cat", "Tiger" };

/* the editor takes the window; the campaign waits where its file says */
static void editor_open(struct app *a, const char *file)
{
	if (!a->custom) {
		conf_save(a);
		ced_open(&a->ed, file);
	}
	a->editing = true;
	a->started = false;
	a->jingle_ms = 0;
	sound_state(a);
	a->win.redraw = true;
}

static void editor_leave(struct app *a)
{
	bool music = a->music, sounds = a->sounds;
	int skill = a->skill;
	ced_close(&a->ed);
	a->editing = a->custom = false;
	conf_load(a);
	a->music = music;
	a->sounds = sounds;
	a->skill = skill;
	level_start(a);
	conf_save(a);
	a->win.redraw = true;
}

static void editor_did(struct app *a, enum ced_result r)
{
	if (r == CED_PLAY) {
		a->editing = false;
		a->custom = true;
		level_start(a);
		play(a);
	} else if (r == CED_BACK) {
		editor_leave(a);
	}
	a->win.redraw = true;
}

static void do_act(struct app *a, int act)
{
	switch (act) {
	case ACT_QUIT:
		a->win.running = false;
		return;
	case ACT_EDITOR:
		editor_open(a, NULL);
		return;
	case ACT_SKILL:
		a->skill = (a->skill + 1) % CL_SKILLS;
		/* (a game not yet begun is laid out again; a finished one waits for Again) */
		if (!a->started)
			level_start(a);
		break;
	case ACT_NEW:
	case ACT_AGAIN:
		a->level = CL_WORLD;
		a->own = 0;
		a->clean = 0;
		level_start(a);
		if (act == ACT_AGAIN)
			play(a);
		break;
	case ACT_RESTART:
		level_start(a);
		play(a);
		break;
	case ACT_NEXT:
		if (a->custom) {
			ced_show(&a->ed, ced_own_next(a->ed.number));
		} else if (!a->own && a->level + 1 < CL_LEVELS) {
			a->level++;
		} else {
			int next = ced_own_next(a->own);
			if (!ced_own_load(next, &a->own_d))
				break;
			a->own = next;
		}
		a->entry = a->pl;
		level_start(a);
		play(a);
		break;
	default:
		play(a);
		break;
	}
	conf_save(a);
	a->hover = -1;
	a->win.redraw = true;
}

/* Enter and Esc on the card: the main button */
static void do_main(struct app *a)
{
	int acts[BUTTONS], n = card_acts(a, acts);
	do_act(a, acts[n - 1]);
}

/* ---- the Controls card ----------------------------------------------------------------------------------------------- */

#define CELLS (CK_N * CK_SLOTS)
#define ROWS ((CK_N + 1) / 2)
#define CTL_BUTTONS 4           /* mouse slower, faster, invert, and (the card's own row) defaults, done */

struct rect {
	int x, y, w, h;
};

static struct rect cell_rect(const struct wlcard *c, int cell)
{
	int act = cell / CK_SLOTS, slot = cell % CK_SLOTS, half = (c->w - 2 * WLCARD_PAD) / 2;
	int key_w = (half - 92) / CK_SLOTS;
	return (struct rect){ c->x + WLCARD_PAD + (act / ROWS) * half + 86 + slot * key_w, c->y + 38 + (act % ROWS) * 20, key_w - 3, 18 };
}

/* 0 slower, 1 faster, 2 invert, 3 defaults, 4 done */
static struct rect ctl_rect(const struct wlcard *c, int k)
{
	int y = c->y + 38 + ROWS * 20 + 6, x = c->x + WLCARD_PAD;
	if (k == 0)
		return (struct rect){ x + 96, y, 26, 24 };
	if (k == 1)
		return (struct rect){ x + 154, y, 26, 24 };
	if (k == 2)
		return (struct rect){ x + 196, y, LM_MIN(150, c->w - 2 * WLCARD_PAD - 196), 24 };
	return (struct rect){ c->x + c->w - WLCARD_PAD - (k == 3 ? 186 : 86), c->y + c->h - 34, k == 3 ? 92 : 86, 26 };
}

static bool in_rect(struct rect r, double x, double y)
{
	return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* white words cannot be read on a light button (a theme's accent may be one): dark ones there */
static uint32_t ink_on(uint32_t fill)
{
	unsigned lum = ((fill >> 16 & 255) * 299 + (fill >> 8 & 255) * 587 + (fill & 255) * 114) / 1000;
	return lum > 140 ? 0x101010u : 0xffffffu;
}

static void paint_controls(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	card_rect(a, &c);
	wlcard_frame(w, &c, c.w, c.h, "Controls", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
	for (int i = 0; i < CELLS; i++) {
		struct rect r = cell_rect(&c, i);
		char t[24];
		if (i % CK_SLOTS == 0)
			wlwin_text(w, r.x - 86, r.y + (r.h - LM_FONT_H) / 2, ck_act_name(i / CK_SLOTS), 1, lm_theme.text, 84);
		ck_key_name(a->keys.key[i / CK_SLOTS][i % CK_SLOTS], t, sizeof t);
		bool chosen = i == a->cell;
		if (chosen && a->waiting)
			snprintf(t, sizeof t, "press");
		wlwin_round_fill(w, r.x, r.y, r.w, r.h, 4, chosen ? (a->waiting ? lm_theme.btn_green : lm_theme.accent) : lm_theme.button_hover);
		int tw = lm_font_text_width(t);
		wlwin_text(w, r.x + LM_MAX(2, (r.w - tw) / 2), r.y + (r.h - LM_FONT_H) / 2, t, 1, chosen ? ink_on(a->waiting ? lm_theme.btn_green : lm_theme.accent) : lm_theme.text, r.w - 4);
	}
	struct rect r = ctl_rect(&c, 0);
	char t[32];
	wlwin_text(w, c.x + WLCARD_PAD, r.y + (r.h - LM_FONT_H) / 2, "Mouse speed", 1, lm_theme.text, 94);
	snprintf(t, sizeof t, "%d", a->keys.sens);
	wlwin_text(w, r.x + 30, r.y + (r.h - LM_FONT_H) / 2, t, 1, lm_theme.text_bright, 0);
	static const char *const names[] = { "-", "+", NULL, "Defaults", "Done" };
	for (int k = 0; k < 5; k++) {
		struct rect b = ctl_rect(&c, k);
		const char *label = k == 2 ? a->keys.invert ? "Up/down: inverted" : "Up/down: normal" : names[k];
		wlcard_drop(w, b.x, b.y, b.w, b.h, k == 4 ? lm_theme.btn_green : lm_theme.accent, a->hover == k, false, label, ink_on(k == 4 ? lm_theme.btn_green : lm_theme.accent));
	}
	wlwin_text(w, c.x + WLCARD_PAD, c.y + c.h - 34 + (26 - LM_FONT_H) / 2, a->note[0] ? a->note : "Click, then press a key.", 1,
	           lm_theme.text_dim, c.w - 2 * WLCARD_PAD - 192);
}

static void controls_open(struct app *a, bool on)
{
	a->controls = on;
	a->waiting = false;
	a->note[0] = '\0';
	a->hover = -1;
	a->win.redraw = true;
}

static void control_do(struct app *a, int k)
{
	a->waiting = false;
	a->note[0] = '\0';
	if (k == 0 && a->keys.sens > 1)
		a->keys.sens--;
	else if (k == 1 && a->keys.sens < CK_SENS_MAX)
		a->keys.sens++;
	else if (k == 2)
		a->keys.invert = !a->keys.invert;
	else if (k == 3) {
		bool third = a->keys.third;                     /* (the view is not on this card) */
		ck_defaults(&a->keys);
		a->keys.third = third;
	}
	else if (k == 4)
		controls_open(a, false);
	if (k < 4)
		keys_save(a);
	a->win.redraw = true;
}

/* a key put into the chosen place */
static void control_bind(struct app *a, int code)
{
	int from = ck_bind(&a->keys, a->cell / CK_SLOTS, a->cell % CK_SLOTS, code);
	a->waiting = false;
	a->note[0] = '\0';
	if (from >= 0)
		snprintf(a->note, sizeof a->note, "Taken from %s.", ck_act_name(from));
	keys_save(a);
}

static void control_key(struct app *a, int code)
{
	if (a->waiting) {
		if (code == K_ESC)
			a->waiting = false;
		else if (ck_reserved(code))
			snprintf(a->note, sizeof a->note, "That key stays what it is.");
		else
			control_bind(a, code);
		return;
	}
	int act = a->cell / CK_SLOTS;
	if (code == K_ESC || code == K_F1)
		controls_open(a, false);
	else if (code == K_ENTER)
		a->waiting = true;
	else if (code == K_DELETE || code == K_BACKSPACE)
		control_bind(a, 0);
	else if (code == K_LEFT)
		a->cell = (a->cell + CELLS - 1) % CELLS;
	else if (code == K_RIGHT)
		a->cell = (a->cell + 1) % CELLS;
	else if (code == K_UP && act > 0)
		a->cell -= CK_SLOTS;
	else if (code == K_DOWN && act + 1 < CK_N)
		a->cell += CK_SLOTS;
}

/* the little button in the card's top corner */
static struct rect controls_button(const struct wlcard *c)
{
	return (struct rect){ c->x + c->w - WLCARD_PAD - 92, c->y + 10, 92, 24 };
}

static void paint_card(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	card_rect(a, &c);
	bool dead = a->pl.health <= 0, done = level_done(a);
	char title[64], line[128];
	if (done)
		snprintf(title, sizeof title, "%s: done", game_name(a));
	else
		snprintf(title, sizeof title, "%s", a->pl.won ? a->level == CL_WORLD && !a->custom && !a->own ? "All clean!" : "Out of the cellar" : dead ? "Tom is down" : a->started ? "Paused" : "Tom's Cellar");
	wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
	int tx = c.x + WLCARD_PAD, ty = c.y + 44, tw = c.w - 2 * WLCARD_PAD;
	if (a->pl.won || dead)
		snprintf(line, sizeof line, "%s %d of %d enemies broken, %d:%02d.", done ? "On to the next." : a->pl.won ? "Tom is out." : "They were too many.",
		         a->map.foes - cl_foes_left(&a->map), a->map.foes, (int)a->seconds / 60, (int)a->seconds % 60);
	else if (a->custom)
		snprintf(line, sizeof line, "%s. %s.", a->ed.d.name[0] ? a->ed.d.name : "A level of your own", k_skill_names[a->skill]);
	else if (a->own)
		snprintf(line, sizeof line, "Your level %d: %s. %s.", a->own, game_name(a), k_skill_names[a->skill]);
	else if (a->level == CL_WORLD)
		snprintf(line, sizeof line, "Clear the six buildings, in any order: %d done. %s.", __builtin_popcount(a->clean), k_skill_names[a->skill]);
	else
		snprintf(line, sizeof line, "Level %d of %d: %s. %s.", a->level + 1, CL_LEVELS, cl_level_name(a->level), k_skill_names[a->skill]);
	wlwin_text(w, tx, ty, line, 1, lm_theme.text, tw);
	char help[4][160], k[7][16];
	snprintf(help[0], sizeof help[0], "%s %s %s %s walk, %s jumps, %s runs.", key_of(a, CK_FORWARD, k[0], 16), key_of(a, CK_LEFT, k[1], 16),
	         key_of(a, CK_BACK, k[2], 16), key_of(a, CK_RIGHT, k[3], 16), key_of(a, CK_JUMP, k[4], 16), key_of(a, CK_RUN, k[5], 16));
	snprintf(help[1], sizeof help[1], "Click or %s shoots, %s shows the map, Esc pauses.", key_of(a, CK_SHOOT, k[0], 16), key_of(a, CK_MAP, k[1], 16));
	snprintf(help[2], sizeof help[2], "%s: a door or a lift. %s", key_of(a, CK_USE, k[0], 16), a->custom || a->own ? "The way out is the green Exit room." :
	         a->level == CL_WORLD ? "The map shows the buildings." : "The way out is behind the red one.");
	snprintf(help[3], sizeof help[3], "Fish heals. Wheel: weapons. %s: view, %s: helpers.", key_of(a, CK_VIEW, k[0], 16),
	         key_of(a, CK_HELPERS, k[1], 16));
	for (int i = 0; i < 4; i++)
		wlwin_text(w, tx, ty + (i + 1) * (LM_FONT_H + 5), help[i], 1, lm_theme.text_dim, tw);
	struct rect b = controls_button(&c);
	wlcard_drop(w, b.x, b.y, b.w, b.h, lm_theme.accent, a->hover == BUTTONS, false, "Controls", ink_on(lm_theme.accent));
	snprintf(line, sizeof line, "%s: music %s.   %s: sounds %s.", key_of(a, CK_MUSIC, k[0], 16), a->music ? "on" : "off", key_of(a, CK_SOUNDS, k[1], 16),
	         a->sounds ? "on" : "off");
	wlwin_text(w, tx, ty + 5 * (LM_FONT_H + 5), line, 1, lm_theme.text_dim, tw);
	int acts[BUTTONS], n = card_acts(a, acts);
	const char *labels[BUTTONS];
	uint32_t cols[BUTTONS];
	for (int i = 0; i < n; i++) {
		static const char *const name[] = { "Quit", "Editor", NULL, "New game", "Again", "Play", "Next level", "Again" };
		labels[i] = acts[i] == ACT_SKILL ? k_skill_names[a->skill] : acts[i] == ACT_PLAY && !a->started && gone_on(a) ? "Continue" : name[acts[i]];
		cols[i] = i == n - 1 ? lm_theme.btn_green : lm_theme.accent;
	}
	for (int k = 0; k < n; k++) {
		int x, y, bw, bh;
		wlcard_button_rect(&c, k, n, &x, &y, &bw, &bh);
		wlcard_drop(w, x, y, bw, bh, cols[k], a->hover == k, false, labels[k], ink_on(cols[k]));
	}
}

/* ---- the help: pages of text with a list of topics (wlhelp.h; a feature of the game needs its line here) ---------------------------------------- */

static const char *const HP_WELCOME[] = {
	"# Tom's Cellar",
	"A first person game. Tom the cat goes through six buildings and breaks the wind-up mice and rats that have taken them.",
	"# How to win",
	"- Clear all six buildings, in any order. The panel at the bottom shows CLEAN n/6.",
	"- A building is clean when no enemy is left in it, upstairs and cellar too.",
	"- A cleared building stays cleared: Restart and the next start go on from there.",
	"- Tom is down when the health is 0. Again then puts you back with what you had.",
	"# How hard",
	"Kitten, Cat or Tiger, chosen on the first card: how much a bite costs, how quick the enemies are and how many of them there are.",
	"# After the six",
	"The game goes on to the levels you have made yourself in the editor.",
};
static const char *const HP_MOVING[] = {
	"# Moving",
	"|W A S D|Walk. The arrow keys walk forward and back and turn.",
	"|Mouse|Look round.",
	"|Space|Jump.",
	"|Shift|Run.",
	"|E|Open a door, call a lift, ride it.",
	"# Looking",
	"|V|From Tom's eyes, or from behind him.",
	"|Tab|The plan of the world, with the names of the buildings.",
	"|Esc|Pause: the mouse is let go, and the buttons at the left can be pressed.",
	"# Other keys",
	"The keys above are the usual ones. F2, or the Controls button, changes them and the speed of the mouse.",
};
static const char *const HP_WEAPONS[] = {
	"# The weapons",
	"The number keys or the mouse wheel choose. Click or Ctrl shoots; held, it shoots again and again.",
	"|1  Claws|Always yours. For what is right in front of you; the paws strike in turn.",
	"|2  Popgun|One cork, one hit.",
	"|3  Laser|Hits at once. Its charge fills again by itself.",
	"|4  Fizz|A bottle of champagne that bursts: a heavy blow to everything near where it lands, Tom too.",
	"|5  Automatic|About ten corks a second, straying a little.",
	"|6  Minigun|Very fast, and uses corks as fast.",
	"# Getting them",
	"The stronger weapons lie about in the buildings: walk over one to take it. A number is dim until you have that weapon.",
};
static const char *const HP_ENEMIES[] = {
	"# Who is in the way",
	"|Mouse|Quick and small. Rears up, then bites.",
	"|Rat|Slower, bigger, takes many corks and bites hard.",
	"|Thrower|Stands off and throws nuts. Step aside.",
	"|Ghost|You see through it. It does not bite, but while it touches Tom his health drips away. Shoot it like the rest.",
	"# Good to know",
	"- They wake when they see you or are hit, and come after you through the rooms.",
	"- A shut door stops them, and hides you.",
};
static const char *const HP_THINGS[] = {
	"# Things to pick up",
	"|Fish|Health +10.",
	"|Milk|Health +25.",
	"|Corks|Twelve more corks.",
	"|Bottles|Three more bottles of fizz.",
	"|Keys|A brass key opens every brass door, a red key every red one.",
	"Something you have no room for is left lying.",
	"# The panel",
	"Health, what is left to shoot, the six weapons, Tom's face, the keys you carry and how many buildings are clean.",
};
static const char *const HP_DOORS[] = {
	"# Doors",
	"Press E in front of a door. It shuts by itself after a while.",
	"- The front doors of the houses swing on hinges, always outwards. Tom steps back for it.",
	"- Doors inside slide apart.",
	"- A locked door goes up once you have its key.",
	"# Stairs and lifts",
	"- Stairs: just walk.",
	"- A lift is a metal cabin behind sliding doors. E at the doors calls it; the lamp over them is green when it is there.",
	"- In the cabin press the number of the floor: 1 is the ground, 0 the cellar. The mouse wheel still changes the weapon.",
};
static const char *const HP_HELPERS[] = {
	"# Smoke and Pepper",
	"Two cats who come along and fight the enemies near you. Nothing of the enemy's hurts them.",
	"|H|Send them away, or call them back.",
	"- Do not shoot them: a helper you hit runs off and is gone until it is called back (H twice) or a level begins.",
};
static const char *const HP_EDITOR[] = {
	"# Your own levels",
	"F4, or the pencil button, opens the level editor. Draw rooms on the plan, put in doors, lifts, stairs, things and enemies, and set where Tom starts.",
	"- A new level is a meadow with forest and mountains round it. The tools are in three groups: Land, Building, Things.",
	"- Path and Water are drawn by hand (a river, a lake by its shore) or as rectangles: the button on the card. Width: how wide.",
	"- Tom can wade through water, but each second in it takes a tenth of his life.",
	"- Select: click a corner of water, a path, a room or a house to set its Radius and round it.",
	"- Land: Land, Path, Water, Fence, Pine, Tree, Bush. Drag trees to plant many. Land or a Path across water is a bridge.",
	"- Building: House (1 to 25 floors, plaster or logs, pitched or flat roof), Wall, Room, Door, Window, Balcony, Stairs, Lift, Cellar.",
	"- Cellar: drag it (4.5 x 2 m or more) in a house or on the meadow: a room underground with its stairs. Down / Up change storey.",
	"- Window: click a house wall. The card sets its width, sill (height from the floor) and height; drag it along the wall.",
	"- Inside a house: Room, Door and Lift are cut into the floor there. A thin door drawn across a room is a wall with a door.",
	"- A way out: click with Exit on the land or in a house. A locked door needs its key somewhere.",
	"- Drag to draw. Choose a room to change its floor, height, light, style, kind, key and how its door opens.",
	"- PgUp and PgDn change the storey; the wheel zooms.",
	"- Erase takes away a tree or a thing; a path, water or fence becomes land again; a house's floor or wall: the whole house.",
	"A level is saved by itself on Play, on Back, when you take another and when you quit.",
};
static const char *const HP_KEYS[] = {
	"# The buttons at the left",
	"Paused, click them with the mouse. While you play the pointer is locked, and each button shows the key that does the same.",
	"Play or pause, Restart, New game, Editor, view, map, helpers, music, sounds, Controls and this help.",
	"# Keys",
	"|Enter|Play.",
	"|Esc|Pause, or close a card.",
	"|M|Music off and on.",
	"|N|Sounds off and on.",
	"|V  Tab  H|View, map, helpers.",
	"|F1|This help.",
	"|F2|Controls.",
	"|F4|The level editor, and back.",
	"|F5|Restart. Twice, in a game under way.",
	"|F6|New game. Twice, in a game under way.",
	"|F3|Frames a second.",
	"|Ctrl+Q|Quit.",
};
static const struct wlhelp_page CELLAR_HELP[] = {
	{ "Welcome", HP_WELCOME, WLHELP_N(HP_WELCOME) },
	{ "Moving", HP_MOVING, WLHELP_N(HP_MOVING) },
	{ "Weapons", HP_WEAPONS, WLHELP_N(HP_WEAPONS) },
	{ "Enemies", HP_ENEMIES, WLHELP_N(HP_ENEMIES) },
	{ "Things", HP_THINGS, WLHELP_N(HP_THINGS) },
	{ "Doors and lifts", HP_DOORS, WLHELP_N(HP_DOORS) },
	{ "Helpers", HP_HELPERS, WLHELP_N(HP_HELPERS) },
	{ "The editor", HP_EDITOR, WLHELP_N(HP_EDITOR) },
	{ "Buttons and keys", HP_KEYS, WLHELP_N(HP_KEYS) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
	c->w = LM_MIN(900, a->win.bw - 16);
	c->h = LM_MIN(560, a->win.bh - 16);
	wlcard_center(&a->win, c);
}

static void paint_help(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	help_rect(a, &c);
	wlcard_frame(w, &c, c.w, c.h, "Help", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
	wlhelp_paint(&a->help, w, &c, a->px, a->py, a->has_pointer);
	int x, y, bw, bh;
	wlcard_button_rect(&c, 0, 1, &x, &y, &bw, &bh);
	wlcard_drop(w, x, y, bw, bh, lm_theme.btn_green, a->hover == 0, false, "Close", ink_on(lm_theme.btn_green));
}

static void help_open(struct app *a, bool on)
{
	if (on && a->playing)
		pause_game(a);
	if (on)
		wlhelp_open(&a->help);
	a->help_on = on;
	a->hover = -1;
	a->win.redraw = true;
}

static void help_key(struct app *a, int code)
{
	struct wlcard c;
	help_rect(a, &c);
	int act = code == K_LEFT ? WLHELP_LEFT : code == K_RIGHT ? WLHELP_RIGHT : code == K_UP ? WLHELP_UP : code == K_DOWN ? WLHELP_DOWN :
	          code == K_PGUP ? WLHELP_PGUP : code == K_PGDN || code == K_SPACE ? WLHELP_PGDN : code == K_HOME ? WLHELP_HOME : code == K_END ? WLHELP_END : 0;
	if (code == K_ESC || code == K_F1 || code == K_ENTER)
		help_open(a, false);
	else if (act)
		wlhelp_nav(&a->help, &c, act, 0);
	else if (code >= K_1 && code < K_1 + 9)
		wlhelp_nav(&a->help, &c, WLHELP_PAGE, code - K_1);
	a->win.redraw = true;
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	help_rect(a, &c);
	int x, y, bw, bh;
	wlcard_button_rect(&c, 0, 1, &x, &y, &bw, &bh);
	bool on_close = a->px >= x && a->px < x + bw && a->py >= y && a->py < y + bh;
	if (op == LM_WL_POINTER_EVT_MOTION) {
		if (!wlcard_drag_motion(w, &c, a->px, a->py)) {
			wlhelp_motion(&a->help, &c, a->px, a->py);
			a->hover = on_close ? 0 : -1;
		}
	} else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && args[2].f != 0) {
		wlhelp_scroll(&a->help, &c, args[2].f > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
	} else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u) {
		if (on_close)
			help_open(a, false);
		else if (!wlhelp_press(&a->help, &c, a->px, a->py) && a->py < c.y + 36)
			wlcard_drag_press(w, &c, a->px, a->py);
	} else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
		wlcard_drag_release(w);
		wlhelp_release(&a->help, &c, a->px, a->py);
	}
	w->redraw = true;
}

/* ---- the rail --------------------------------------------------------------------------------------------------------------------------------- */

static void ic_play(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	for (int i = 0; i < 12; i++)
		wlwin_fill(w, cx - 4 + i, cy - 7 + i * 7 / 12, 1, 15 - i * 14 / 12, c);
}

static void ic_again(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	wlwin_round_fill(w, cx - 7, cy - 6, 14, 14, 7, c);
	wlwin_round_fill(w, cx - 4, cy - 3, 8, 8, 4, bg);
	wlwin_fill(w, cx - 1, cy - 8, 9, 6, bg);                /* the gap, and the arrow's head in it */
	for (int i = 0; i < 5; i++)
		wlwin_fill(w, cx + i, cy - 9 + i, 1, 10 - 2 * i, c);
}

static void ic_pencil(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	wlrail_line(w, cx - 4, cy + 3, cx + 5, cy - 6, 4, c);
	wlrail_line(w, cx - 7, cy + 7, cx - 5, cy + 5, 2, c);
}

static void ic_pals(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	for (int s = -1; s <= 1; s += 2) {                      /* two cats' heads */
		int x = cx + s * 5;
		wlwin_round_fill(w, x - 4, cy - 3 + s * 2, 9, 8, 4, c);
		wlwin_fill(w, x - 4, cy - 5 + s * 2, 2, 4, c);
		wlwin_fill(w, x + 3, cy - 5 + s * 2, 2, 4, c);
	}
}

static void ic_music(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	wlwin_round_fill(w, cx - 7, cy + 2, 7, 6, 3, c);
	wlwin_fill(w, cx - 2, cy - 8, 2, 13, c);
	wlrail_line(w, cx - 1, cy - 8, cx + 5, cy - 4, 2, c);
}

static void ic_sound(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	wlwin_fill(w, cx - 8, cy - 2, 4, 6, c);
	for (int i = 0; i < 5; i++)
		wlwin_fill(w, cx - 4 + i, cy - 2 - i, 1, 6 + 2 * i, c);
	wlwin_fill(w, cx + 4, cy - 3, 2, 8, c);
	wlwin_fill(w, cx + 7, cy - 5, 2, 12, c);
}

static void ic_keys(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
	(void)bg;
	wlrail_box(w, cx - 8, cy - 5, 17, 12, c);
	for (int i = 0; i < 4; i++)
		wlwin_fill(w, cx - 5 + i * 3, cy - 2, 2, 2, c);
	wlwin_fill(w, cx - 4, cy + 2, 9, 2, c);
}

static void rail_build(const struct app *a, struct wlrail *L)
{
	memset(L, 0, sizeof *L);
	L->y1 = a->win.bh;
	L->n = RB_N;
	struct wlrail_item *it = L->it;
	bool game = !a->editing;
	it[RB_PLAY] = (struct wlrail_item){ .tip = a->editing ? "Back to the game" : a->playing ? "Pause  Esc" : "Play  Enter",
	        .icon = a->editing ? wlrail_ic_home : a->playing ? wlrail_ic_pause : ic_play, .base = lm_theme.btn_green, .lite = lm_theme.btn_green_lit, .show = true };
	it[RB_RESTART] = (struct wlrail_item){ .tip = "Restart", .icon = ic_again, .base = lm_theme.btn_amber, .lite = lm_theme.btn_amber_lit, .show = game };
	it[RB_NEW] = (struct wlrail_item){ .tip = "New game", .icon = wlrail_ic_new, .base = lm_theme.btn_teal, .lite = lm_theme.btn_teal_lit,
	        .show = game && !a->custom };
	it[RB_EDITOR] = (struct wlrail_item){ .tip = "Level editor", .icon = ic_pencil, .base = lm_theme.btn_lime, .lite = lm_theme.btn_lime_lit, .show = game };
	it[RB_VIEW] = (struct wlrail_item){ .tip = "View  V", .icon = wlrail_ic_eye, .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit, .show = game,
	        .lit = a->keys.third, .gap = true };
	it[RB_MAP] = (struct wlrail_item){ .tip = "Map  Tab", .icon = wlrail_ic_panes, .base = lm_theme.btn_blue, .lite = lm_theme.btn_blue_lit, .show = game,
	        .lit = a->show_map };
	it[RB_HELPERS] = (struct wlrail_item){ .tip = a->helpers ? "Helpers: with you  H" : "Helpers: away  H", .icon = ic_pals, .base = lm_theme.btn_blue,
	        .lite = lm_theme.btn_blue_lit, .show = game, .lit = a->helpers };
	it[RB_MUSIC] = (struct wlrail_item){ .tip = a->music ? "Music: on  M" : "Music: off  M", .icon = ic_music, .base = lm_theme.btn_slate,
	        .lite = lm_theme.btn_slate_lit, .show = game, .lit = a->music };
	it[RB_SOUNDS] = (struct wlrail_item){ .tip = a->sounds ? "Sounds: on  N" : "Sounds: off  N", .icon = ic_sound, .base = lm_theme.btn_slate,
	        .lite = lm_theme.btn_slate_lit, .show = game, .lit = a->sounds };
	it[RB_KEYS] = (struct wlrail_item){ .tip = "Controls  F2", .icon = ic_keys, .base = lm_theme.btn_slate, .lite = lm_theme.btn_slate_lit, .show = game,
	        .lit = a->controls, .bottom = true };
	it[RB_HELP] = (struct wlrail_item){ .tip = "Help  F1", .text = "?", .base = lm_theme.btn_green, .lite = lm_theme.btn_green_lit, .show = true,
	        .lit = a->help_on, .bottom = true };
	/* while playing the pointer is locked and nothing here can be clicked: each button shows the key that does it */
	static const char *const key[RB_N] = { "Esc", "F5", "F6", "F4", "V", "Tab", "H", "M", "N", "F2", "F1" };
	static const int act[RB_N] = { [RB_VIEW] = CK_VIEW + 1, [RB_MAP] = CK_MAP + 1, [RB_HELPERS] = CK_HELPERS + 1, [RB_MUSIC] = CK_MUSIC + 1,
	                               [RB_SOUNDS] = CK_SOUNDS + 1 };
	static char chosen[RB_N][16];
	for (int i = 0; a->playing && !a->editing && i < RB_N; i++) {
		it[i].icon = NULL;
		it[i].text = act[i] ? key_of(a, act[i] - 1, chosen[i], sizeof chosen[i]) : key[i];   /* (one's own key, if changed) */
		if (strlen(it[i].text) > 3) {                   /* (a long name does not fit the drop) */
			snprintf(chosen[i], sizeof chosen[i], "%.3s", it[i].text);
			it[i].text = chosen[i];
		}
	}
}

static void rail_action(struct app *a, int i)
{
	bool sure = a->sure == i + 1 && lm_mono_ms() - a->sure_ms < SURE_MS;
	a->sure = 0;
	a->win.redraw = true;
	if (i == RB_HELP) {
		help_open(a, !a->help_on);
		return;
	}
	a->help_on = false;
	if (a->editing) {
		if (i == RB_PLAY)
			editor_leave(a);
		return;
	}
	a->controls = i == RB_KEYS ? a->controls : false;
	a->waiting = false;
	if ((i == RB_RESTART || i == RB_NEW) && a->started && !sure) {
		a->sure = i + 1;
		a->sure_ms = lm_mono_ms();
		say(a, i == RB_NEW ? "Press F6 (New game) again to start over." : "Press F5 (Restart) again.");
		return;
	}
	switch (i) {
	case RB_PLAY:
		a->playing ? pause_game(a) : do_main(a);
		break;
	case RB_RESTART:
		do_act(a, ACT_RESTART);
		break;
	case RB_NEW:
		if (a->playing)
			pause_game(a);
		do_act(a, ACT_NEW);
		break;
	case RB_EDITOR:
		if (a->playing)
			pause_game(a);
		do_act(a, ACT_EDITOR);
		break;
	case RB_VIEW:
		a->keys.third = !a->keys.third;
		keys_save(a);
		break;
	case RB_MAP:
		a->show_map = !a->show_map;
		break;
	case RB_HELPERS:
		helpers_switch(a);
		break;
	case RB_MUSIC:
	case RB_SOUNDS:
		sound_switch(a, i == RB_MUSIC);
		break;
	case RB_KEYS:
		if (a->playing)
			pause_game(a);
		controls_open(a, !a->controls);
		break;
	default:
		break;
	}
}

static void write_dump(const struct app *a)
{
	if (!g_dump)
		return;
	char tmp[600];
	snprintf(tmp, sizeof tmp, "%s.tmp", g_dump);
	FILE *f = fopen(tmp, "w");
	if (!f)
		return;
	fprintf(f, "third %d\nbehind %.2f\n", a->keys.third, a->behind);
	struct wlrail rail;
	int ry[WLRAIL_MAX];
	rail_build(a, &rail);
	wlrail_layout(&rail, ry);
	for (int i = 0; i < rail.n; i++)                        /* (the middle of each, in window pixels) */
		if (ry[i] >= 0)
			fprintf(f, "rail%d %d %d\n", i, WLRAIL_W / 2, ry[i] + WLRAIL_D / 2);
	fprintf(f, "help %d\nhelppage %d\n", a->help_on, a->help.page);
	fprintf(f, "controls %d\nwaiting %d\nforward %d\n", a->controls, a->waiting, a->keys.key[CK_FORWARD][0]);
	fprintf(f, "edit %d\ncustom %d\nrooms %d\n", a->editing, a->custom, a->editing ? a->ed.d.rooms : 0);
	fprintf(f, "own %d\npals %d\n", a->own, a->map.pals);
	fprintf(f, "level %d\nskill %d\nmusic %d\nsounds %d\n", a->level, a->skill, a->music, a->sounds);
	fprintf(f, "weapon %d\ncorks %d\nbottles %d\n", a->pl.weapon, a->pl.corks, a->pl.bottles);
	fprintf(f, "health %d\nenemies %d\nshots %d\nkeys %u\nwon %d\nstate %s\npos %.3f %.3f %.3f\nlook %.3f %.3f\nsector %d\nmap %d\n", a->pl.health, cl_foes_left(&a->map), a->shots, a->pl.keys, a->pl.won, a->playing ? "playing" : "paused", a->pl.x, a->pl.y, a->pl.z,
	        a->pl.yaw, a->pl.pitch, a->pl.sector, a->show_map);
	if (!a->playing) {
		struct wlcard c;
		card_rect(a, &c);
		int acts[BUTTONS], n = card_acts(a, acts);
		for (int k = 0; k < n; k++) {
			int x, y, bw, bh;
			wlcard_button_rect(&c, k, n, &x, &y, &bw, &bh);
			fprintf(f, "button %d %d %d %d %d\n", k, x, y, bw, bh);
		}
	}
	fclose(f);
	rename(tmp, g_dump);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
	struct app *a = w->data;
	wlclip_global(&a->ed.clip, w, name, iface, ver);       /* (the clipboard, for the name of a level) */
}

/* The laser seen from behind Tom: from the gun he holds in front of him to the sight, hidden where his picture (the one the camera took) is in
 * the way of it. */
static void beam_behind(struct app *a, const struct cl_camera *cam, int rw, int rh, float u)
{
	const float wide_m = 0.69f, high_m = 0.92f;             /* (the size cellarview.c draws him) */
	float fx = cosf(cam->yaw), fy = sinf(cam->yaw), depth = (cam->me_x - cam->x) * fx + (cam->me_y - cam->y) * fy;
	if (depth < 0.15f)
		return;
	float focal = (float)rh * 0.5f / tanf(CL_FOV_Y * 0.5f), horizon = (float)rh * 0.5f + tanf(cam->pitch) * focal, per = focal / depth;
	float side = -(cam->me_x - cam->x) * fy + (cam->me_y - cam->y) * fx;
	float wide = wide_m * per, high = high_m * per, left = (float)rw * 0.5f + side * per - wide * 0.5f, top = horizon - (cam->me_z - cam->z) * per - high;
	float sx = 24.0f, sy = 30.0f;                           /* (the gun is in front of his chest) */
	uint32_t *before = malloc((size_t)rw * (size_t)rh * 4);
	if (before)
		memcpy(before, a->frame, (size_t)rw * (size_t)rh * 4);
	cl_draw_beam(a->frame, rw, rh, rw, left + sx / CL_CAT_W * wide, top + sy / CL_CAT_H * high, (float)rw * 0.5f, (float)rh * 0.5f, u);
	for (int y = LM_MAX((int)top, 0); before && y < rh && (float)y < top + high; y++)
		for (int x = LM_MAX((int)left, 0); x < rw && (float)x < left + wide; x++) {
			int ax = (int)(((float)x + 0.5f - left) / wide * CL_CAT_W), ay = (int)(((float)y + 0.5f - top) / high * CL_CAT_H);
			if (ax >= 0 && ax < CL_CAT_W && ay >= 0 && ay < CL_CAT_H && cam->me[ay * CL_CAT_W + ax])
				a->frame[y * rw + x] = before[y * rw + x];
		}
	free(before);
}

static void paint_rail(struct app *a)
{
	struct wlrail rail;
	rail_build(a, &rail);
	wlwin_pane_end(&a->win);                /* (a card has a window of its own: the rail is the game window's) */
	wlrail_paint(&a->win, &rail, &a->ran, a->has_pointer && !(a->playing && a->win.lockobj) ? a->rail_hover : -1, wlrail_now(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text_soft);
}

static void paint(struct wlwin *w)
{
	struct app *a = w->data;
	int rw = a->fix_w, rh = a->fix_h;
	if (a->editing) {
		ced_paint(&a->ed, w);
		if (a->help_on)
			paint_help(a);
		paint_rail(a);
		write_dump(a);
		return;
	}
	if (!rw) {
		int pw = w->bw * wlwin_scale(w), ph = w->bh * wlwin_scale(w);
		int k = (pw + RENDER_W - 1) / RENDER_W;                 /* a whole number of screen pixels a picture pixel */
		k = k < 1 ? 1 : k;
		rw = LM_MAX(pw / k, 1);
		rh = LM_MAX(ph / k, 1);
	}
	size_t need = (size_t)rw * (size_t)rh;
	if (need > a->frame_cap) {
		free(a->frame);
		a->frame = malloc(need * 4);
		a->frame_cap = a->frame ? need : 0;
	}
	if (!a->frame) {
		wlwin_fill(w, 0, 0, w->bw, w->bh, 0x000000u);
		return;
	}
	struct cl_camera cam = { .x = a->pl.x, .y = a->pl.y, .z = cl_player_eye(&a->pl), .yaw = a->pl.yaw, .pitch = a->pl.pitch, .sector = a->pl.sector, .t = a->t };
	a->behind = 0.0f;
	if (a->keys.third) {
		float x, y, z;
		int sector;
		float d = cl_chase(&a->map, &a->pl, &x, &y, &z, &sector);
		if (d >= CL_CHASE_NEAR) {
			int pose = a->kick > 0.0f ? (a->left_paw ? CL_CAT_ACT2 : CL_CAT_ACT) : !a->pl.on_ground ? CL_CAT_JUMP
			           : a->pl.bob_k < 0.2f ? CL_CAT_STAND : sinf(a->pl.bob) > 0.0f ? CL_CAT_WALK : CL_CAT_WALK2;
			cam.x = x;
			cam.y = y;
			cam.z = z;
			cam.sector = sector;
			cam.me = cl_cat_art(pose, a->pl.weapon);
			cam.me_x = a->pl.x;
			cam.me_y = a->pl.y;
			cam.me_z = a->pl.z;
			a->behind = d;
		}
	}
	cl_render(&a->map, &cam, a->frame, rw, rh, rw, a->threads);
	int gun_h = rh - PANEL_H * rh / LM_MAX(w->bh, 1);
	if (a->beam > 0.0f) {                                   /* the laser's light, from its lens to the sight */
		float u = (float)gun_h / 600.0f;
		if (cam.me)
			beam_behind(a, &cam, rw, rh, u);
		else
			cl_draw_beam(a->frame, rw, rh, rw, (float)rw * 0.5f, (float)gun_h - 148.0f * u, (float)rw * 0.5f, (float)rh * 0.5f, u);
	}
	/* the weapon stands on the panel */
	if (!cam.me)
		cl_draw_gun(a->frame, rw, gun_h, rw, a->pl.weapon, a->pl.bob, a->pl.bob_k, a->pl.weapon == CL_W_CLAWS && a->left_paw ? -a->kick : a->kick,
	            a->pl.weapon == CL_W_MINI ? a->shots : a->pl.reload > 0.0f || !cl_loaded(&a->pl, a->pl.weapon));
	wlwin_blit(w, 0, 0, w->bw, w->bh, a->frame, rw, rh, rw);
	if (a->pl.hurt > 0.0f)
		wlwin_shade(w, 0, 0, w->bw, w->bh, 0xc01008u, (int)(a->pl.hurt / 0.35f * 110.0f));
	for (int s = -1; s <= 1; s += 2) {                      /* the sight */
		wlwin_fill(w, w->bw / 2 + s * 7 - 3, w->bh / 2 - 1, 6, 2, 0xfff0c0u);
		wlwin_fill(w, w->bw / 2 - 1, w->bh / 2 + s * 7 - 3, 2, 6, 0xfff0c0u);
	}
	if (a->show_map)
		paint_map(a);
	paint_hud(a);
	if (a->playing)
		paint_lift(a);
	if (a->show_fps) {
		char t[64];
		snprintf(t, sizeof t, "%d fps  %dx%d", a->fps, rw, rh);
		wlwin_text(w, 9, 9, t, 1, 0x000000u, 0);
		wlwin_text(w, 8, 8, t, 1, 0xffffffu, 0);
	}
	if (!a->playing) {
		if (a->help_on)
			paint_help(a);
		else if (a->controls)
			paint_controls(a);
		else
			paint_card(a);
	}
	a->fps_n++;
	int64_t now = lm_mono_ms();
	if (now - a->fps_t0 >= 1000) {
		a->fps = (int)((int64_t)a->fps_n * 1000 / (now - a->fps_t0));
		a->fps_n = 0;
		a->fps_t0 = now;
	}
	paint_rail(a);
	write_dump(a);
}

/* ---- input ----------------------------------------------------------------------------------------------------------- */

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
	struct app *a = w->data;
	if (op == LM_WL_POINTER_EVT_ENTER) {
		a->px = lm_fixed_to_double(args[2].f);
		a->py = lm_fixed_to_double(args[3].f);
		if (a->playing)
			wlwin_hide_cursor(w, true);
	} else if (op == LM_WL_POINTER_EVT_MOTION) {
		a->px = lm_fixed_to_double(args[1].f);
		a->py = lm_fixed_to_double(args[2].f);
	}
	a->has_pointer = op != LM_WL_POINTER_EVT_LEAVE;
	{                                                               /* the rail at the left (its pointer is in window pixels) */
		struct wlrail rail;
		rail_build(a, &rail);
		bool over = a->has_pointer && w->rpx < WLRAIL_W && !(a->playing && w->lockobj);
		int at = over ? wlrail_at(&rail, w->rpx, w->rpy) : -1;
		if (at != a->rail_hover) {
			a->rail_hover = at;
			w->redraw = true;
		}
		if (op == LM_WL_POINTER_EVT_BUTTON && !args[3].u)
			wlrail_release(&a->ran);
		if (over && !w->card_drag && (op == LM_WL_POINTER_EVT_AXIS || (op == LM_WL_POINTER_EVT_BUTTON && args[3].u))) {
			if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && at >= 0) {
				wlrail_press(&a->ran, at, wlrail_now());
				rail_action(a, at);
			}
			w->redraw = true;
			return;
		}
	}
	if (a->help_on) {
		help_pointer(a, op, args);
		return;
	}
	if (a->editing) {
		if (op == LM_WL_POINTER_EVT_MOTION)
			ced_motion(&a->ed, w, a->px, a->py);
		else if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u)
			editor_did(a, ced_press(&a->ed, w, a->px, a->py, (int)args[2].u));
		else if (op == LM_WL_POINTER_EVT_BUTTON)
			ced_release(&a->ed);
		else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && args[2].f != 0)
			ced_wheel(&a->ed, w, args[2].f > 0 ? 1 : -1);
		w->redraw = true;
		return;
	}
	if (a->playing) {
		if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
			a->b_fire = args[3].u != 0;
			a->shoot |= a->b_fire;                            /* (a short click counts) */
		} else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0 && args[2].f != 0) {
			cl_cycle(&a->pl, args[2].f > 0 ? 1 : -1);
			w->redraw = true;
		}
		return;
	}
	struct wlcard c;
	card_rect(a, &c);
	if (a->controls) {
		int hit = -1;
		for (int k = 0; k < 5; k++)
			if (in_rect(ctl_rect(&c, k), a->px, a->py))
				hit = k;
		if (op == LM_WL_POINTER_EVT_MOTION) {
			if (!wlcard_drag_motion(w, &c, a->px, a->py) && hit != a->hover) {
				a->hover = hit;
				w->redraw = true;
			}
		} else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && !args[3].u) {
			wlcard_drag_release(w);
		} else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
			for (int i = 0; i < CELLS; i++)
				if (in_rect(cell_rect(&c, i), a->px, a->py)) {
					a->cell = i;
					a->waiting = true;
					a->note[0] = '\0';
					w->redraw = true;
					return;
				}
			if (hit >= 0)
				control_do(a, hit);
			else
				wlcard_drag_press(w, &c, a->px, a->py);
		}
		return;
	}
	int acts[BUTTONS], n = card_acts(a, acts);
	bool on_controls = in_rect(controls_button(&c), a->px, a->py);
	if (op == LM_WL_POINTER_EVT_MOTION) {
		if (wlcard_drag_motion(w, &c, a->px, a->py))
			return;
		int at = on_controls ? BUTTONS : wlcard_button_at(&c, n, (int)a->px, (int)a->py);
		if (at != a->hover) {
			a->hover = at;
			w->redraw = true;
		}
		return;
	}
	if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
		return;
	if (args[3].u == 0) {
		wlcard_drag_release(w);
		return;
	}
	int k = wlcard_button_at(&c, n, (int)a->px, (int)a->py);
	if (on_controls)
		controls_open(a, true);
	else if (k >= 0)
		do_act(a, acts[k]);
	else
		wlcard_drag_press(w, &c, a->px, a->py);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
	struct app *a = w->data;
	if (op == LM_WL_KEYBOARD_EVT_LEAVE) {
		if (a->playing)
			pause_game(a);
		return;
	}
	if (op != LM_WL_KEYBOARD_EVT_KEY)
		return;
	uint32_t code = args[2].u;
	bool down = args[3].u != 0;
	if (a->help_on || (down && code == K_F1 && !a->waiting)) {
		if (down && (w->mods & LM_MOD_CTRL) && code == K_Q)
			w->running = false;
		else if (down && a->help_on)
			help_key(a, (int)code);
		else if (down)
			help_open(a, true);
		w->redraw = true;
		return;
	}
	if (a->editing) {
		if (down && (w->mods & LM_MOD_CTRL) && code == K_Q && !a->ed.naming)
			w->running = false;
		else if (down && code == K_F4 && !a->ed.naming)
			editor_leave(a);
		else if (down)
			editor_did(a, ced_keypress(&a->ed, w, code));
		w->redraw = true;
		return;
	}
	if (code > 0 && code < 256)
		a->held[code] = down && a->playing;
	if (!down)
		return;
	w->redraw = true;
	if ((w->mods & LM_MOD_CTRL) && code == K_Q && !a->waiting) {
		w->running = false;
		return;
	}
	if (a->controls) {
		control_key(a, (int)code);
		return;
	}
	if (code == K_ESC) {
		a->playing ? pause_game(a) : do_main(a);
		return;
	}
	if (code == K_ENTER && !a->playing) {
		do_main(a);
		return;
	}
	if (code == K_F2) {
		if (a->playing)
			pause_game(a);
		controls_open(a, true);
		return;
	}
	if (code == K_F4 || code == K_F5 || code == K_F6) {
		if (code != K_F6 || !a->custom)
			rail_action(a, code == K_F4 ? RB_EDITOR : code == K_F5 ? RB_RESTART : RB_NEW);
		return;
	}
	if (code == K_F3)
		a->show_fps = !a->show_fps;
	int c = (int)code;
	if (ck_is(&a->keys, CK_MUSIC, c) || ck_is(&a->keys, CK_SOUNDS, c))
		sound_switch(a, ck_is(&a->keys, CK_MUSIC, c));
	if (ck_is(&a->keys, CK_VIEW, c)) {
		a->keys.third = !a->keys.third;
		keys_save(a);
	}
	if (ck_is(&a->keys, CK_MAP, c))
		a->show_map = !a->show_map;
	if (!a->playing)
		return;
	if (ck_is(&a->keys, CK_JUMP, c))
		a->jump = true;                                     /* (kept until a step has seen it: a short tap counts) */
	if (ck_is(&a->keys, CK_SHOOT, c))
		a->shoot = true;
	/* in a lift the number keys are its buttons (KEY_1 .. KEY_9 are 2 .. 10, KEY_0 is 11); the wheel still changes the weapon */
	int low, high, now;
	bool lift = cl_lift_floors(&a->map, &a->pl, &low, &high, &now) && c >= 2 && c <= 11;
	if (lift) {                             /* (floor 25: 2 and then 5, while the doors shut) */
		int digit = c == 11 ? 0 : (int)c - 1;
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		double at = (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
		int both = at - a->lift_at < 1.2 ? a->lift_digit * 10 + digit : digit;
		int floor = both != digit && both <= high ? both : digit;
		a->lift_digit = floor == digit ? digit : 0;
		a->lift_at = at;
		if (cl_lift_to(&a->map, &a->pl, floor))
			hs_play(HS_C_LIFT);
	}
	for (int i = 0; !lift && i < CL_W_N; i++)
		if (ck_is(&a->keys, CK_W1 + i, c) && !cl_select(&a->pl, i))
			say(a, "You do not have that one yet.");
	if (ck_is(&a->keys, CK_HELPERS, c))
		helpers_switch(a);
	if (ck_is(&a->keys, CK_USE, c)) {
		int did = cl_use(&a->map, &a->pl);
		if (did == CL_USE_DOOR)
			hs_play(HS_C_DOOR);
		else if (did == CL_USE_LIFT)
			hs_play(HS_C_LIFT);
		if (did == CL_USE_NEEDS_BRASS)
			say(a, "Locked. It needs the brass key.");
		else if (did == CL_USE_NEEDS_RED)
			say(a, "Locked. It needs the red key.");
		else if (did == CL_USE_NEEDS_CLEAR)
			say(a, "Not yet: there are still rats in the last building.");
	}
}

static void lock_event(struct wlwin *w, bool locked)
{
	struct app *a = w->data;
	if (!locked && a->playing)                              /* the focus went elsewhere: the game waits */
		pause_game(a);
}

static void relative_event(struct wlwin *w, double dx, double dy)
{
	struct app *a = w->data;
	if (!a->playing)
		return;
	float speed = SENSITIVITY * (float)a->keys.sens;
	cl_player_look(&a->pl, (float)dx * speed, (float)(a->keys.invert ? dy : -dy) * speed);
	w->redraw = true;
}

static void advance(struct app *a, float dt)
{
	int turn = down_for(a, CK_TURN_RIGHT) - down_for(a, CK_TURN_LEFT);
	if (turn)
		cl_player_look(&a->pl, (float)turn * TURN_RATE * dt, 0);
	struct cl_input in = { .fwd = (float)(down_for(a, CK_FORWARD) - down_for(a, CK_BACK)), .strafe = (float)(down_for(a, CK_RIGHT) - down_for(a, CK_LEFT)),
	                       .jump = a->jump, .run = down_for(a, CK_RUN) };
	cl_player_step(&a->map, &a->pl, &in, dt);
	a->jump = false;
	a->t += dt;
	a->kick = fmaxf(0.0f, a->kick - dt * 5.0f);
	a->beam = fmaxf(0.0f, a->beam - dt);
	if ((down_for(a, CK_SHOOT) || a->b_fire || a->shoot) && cl_fire(&a->map, &a->pl)) {
		static const int bang[CL_W_N] = { HS_C_CLAW, HS_C_CORK, HS_C_LASER, HS_C_FIZZ, HS_C_CORK, HS_C_CORK };
		hs_play(bang[a->pl.weapon]);
		a->shots++;
		a->kick = a->pl.weapon == CL_W_AUTO ? 0.55f : a->pl.weapon == CL_W_MINI ? 0.4f : 1.0f;
		if (a->pl.weapon == CL_W_CLAWS)
			a->left_paw = !a->left_paw;
		a->beam = a->pl.weapon == CL_W_LASER ? 0.09f : 0.0f;
		a->shoot = false;
	}
	/* out of corks or bottles: take what still shoots */
	if (a->pl.reload <= 0.0f && a->pl.weapon != CL_W_LASER && !cl_loaded(&a->pl, a->pl.weapon)) {   /* (the laser fills again) */
		cl_select(&a->pl, CL_W_CLAWS);
		cl_cycle(&a->pl, -1);
	}
	unsigned ev = cl_world_step(&a->map, &a->pl, dt);
	a->seconds += dt;
	if (cl_foes_left(&a->map) < a->foes_left)
		hs_play(HS_C_BREAK);
	a->foes_left = cl_foes_left(&a->map);
	/* a building of the world has just been cleared: it stays so, and that is where one goes on from */
	if (a->map.level == CL_WORLD && !a->custom && !a->own && a->pl.health > 0) {
		unsigned now = cl_sites_clean(&a->map), fresh = now & ~a->clean;
		if (fresh) {
			char *msg = a->note_clean;
			snprintf(msg, sizeof a->note_clean, "%s is clean! %d of %d.", cl_site_name(__builtin_ctz(fresh)), __builtin_popcount(now), CL_SITES);
			say(a, msg);
			a->clean = now;
			a->entry = a->pl;
			conf_save(a);
		}
	}
	if (ev & CL_EV_WOKE)
		hs_play(HS_C_SQUEAK);
	if (ev & CL_EV_THREW)
		hs_play(HS_C_NUT);
	if (ev & CL_EV_BURST)
		hs_play(HS_C_BURST);
	if (ev & CL_EV_BITTEN)
		hs_play(HS_C_BITE);
	if (ev & (CL_EV_BRASS | CL_EV_RED))
		hs_play(HS_C_KEY);
	if (ev & (CL_EV_FISH | CL_EV_MILK | CL_EV_CORKS | CL_EV_BOTTLES | CL_EV_LASER | CL_EV_FIZZ | CL_EV_AUTO | CL_EV_MINI))
		hs_play(HS_C_ITEM);
	if (ev & (CL_EV_PAL_0 | CL_EV_PAL_1))
		say(a, (ev & CL_EV_PAL_0) && (ev & CL_EV_PAL_1) ? "Smoke and Pepper ran off!" :
		       ev & CL_EV_PAL_0 ? "You hit Smoke! Smoke runs away." : "You hit Pepper! Pepper runs away.");
	if (ev & CL_EV_BRASS)
		say(a, "You have the brass key.");
	if (ev & CL_EV_RED)
		say(a, "You have the red key.");
	if (ev & CL_EV_FISH)
		say(a, "A fish. Better.");
	if (ev & CL_EV_MILK)
		say(a, "A bottle of milk. Much better.");
	if (ev & CL_EV_CORKS)
		say(a, "Corks.");
	if (ev & CL_EV_BOTTLES)
		say(a, "Bottles of fizz.");
	if (ev & CL_EV_LASER)
		say(a, "You found the laser!");
	if (ev & CL_EV_MINI)
		say(a, "THE MINIGUN! Hold the button and nothing is left.");
	if (ev & CL_EV_AUTO)
		say(a, "An automatic! Hold the button. It eats corks.");
	if (ev & CL_EV_FIZZ)
		say(a, "You found the champagne! Not too close.");
	if (ev & (CL_EV_WON | CL_EV_DOWN)) {
		if (ev & CL_EV_WON)
			conf_save(a);
		pause_game(a);
		/* (the tune stops with the game; the last sound is still heard) */
		hs_set(false, a->sounds, true);
		hs_play(ev & CL_EV_WON ? HS_WON : HS_OVER);
		a->jingle_ms = lm_mono_ms();
	}
}

int main(int argc, char **argv)
{
	wlwin_hidpi();
	lm_theme_load_env();
	signal(SIGPIPE, SIG_IGN);
	static struct app a;
	int win_w = 960, win_h = 600;
	long cpus = sysconf(_SC_NPROCESSORS_ONLN);
	a.threads = (int)LM_CLAMP(cpus, 1, 8);
	a.hover = a.rail_hover = -1;
	wlhelp_init(&a.help, CELLAR_HELP, WLHELP_N(CELLAR_HELP));
	wlrail_init(&a.ran);
	bool edit = false;
	const char *edit_file = NULL;
	int go_to = 0;                  /* --level N: begin there */
	for (int i = 1; i < argc; i++) {
		char junk;
		if (!strcmp(argv[i], "--edit")) {
			edit = true;
			if (i + 1 < argc && argv[i + 1][0] != '-')
				edit_file = argv[++i];
			continue;
		}
		if (!strcmp(argv[i], "--size") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d%c", &win_w, &win_h, &junk) == 2 && win_w >= 320 && win_h >= 240) {
			i++;
		} else if (!strcmp(argv[i], "--render") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d%c", &a.fix_w, &a.fix_h, &junk) == 2 && a.fix_w >= 16 &&
		           a.fix_h >= 16 && a.fix_w <= 4096 && a.fix_h <= 4096) {
			i++;
		} else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
			int n = atoi(argv[++i]);
			a.threads = LM_CLAMP(n, 1, 8);
		} else if (!strcmp(argv[i], "--level") && i + 1 < argc && atoi(argv[i + 1]) >= 1 && atoi(argv[i + 1]) <= CL_LEVELS) {
			go_to = atoi(argv[++i]);
		} else {
			fprintf(stderr, "usage: mellagui-cellar [--edit [FILE]] [--level N] [--size WxH] [--render WxH] [--threads N]\n");
			return 2;
		}
	}
	g_dump = getenv("MELLAGUI_CELLAR_DUMP");
	conf_load(&a);
	if (go_to) {
		a.level = go_to - 1;
		a.entry = (struct cl_player){ .health = CL_HEALTH, .weapon = CL_W_POPGUN, .corks = CL_CORKS_START };
	}
	keys_load(&a);
	hs_open();
	/* (level_start takes what the cat carries from a->entry) */
	level_start(&a);

	static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .lock = lock_event, .relative = relative_event, .global = global_event };
	if (wlwin_connect(&a.win, "mellagui-cellar", &ops, &a) < 0)
		return 1;
	wlclip_attach(&a.ed.clip, &a.win);
	wlwin_set_inset(&a.win, WLRAIL_W);                      /* the rail: the window is that much wider than the picture */
	if (wlwin_open(&a.win, "Tom's Cellar", "mellagui.cellar", win_w, win_h, 480, 320) < 0)
		return 1;
	if (edit)
		editor_open(&a, edit_file);
	int64_t last = lm_mono_ms();
	a.fps_t0 = last;
	while (a.win.running) {
		struct wlrail rail;
		rail_build(&a, &rail);
		if (!wlwin_step(&a.win, wlrail_loop(&a.win, &a.ran, &rail, a.rail_hover, a.playing ? 4 : a.jingle_ms ? 200 : -1)))
			break;
		int64_t now = lm_mono_ms();
		if (a.jingle_ms && now - a.jingle_ms > 2500) {
			a.jingle_ms = 0;
			sound_state(&a);                        /* (no player runs while there is nothing to hear) */
		}
		if (a.playing) {
			float dt = (float)(now - last) / 1000.0f;
			if (dt >= 0.004f) {
				advance(&a, dt);
				a.win.redraw = true;
				last = now;
			}
		} else {
			last = now;
		}
	}
	wlwin_lock_pointer(&a.win, false);
	if (a.editing || a.custom)
		ced_close(&a.ed);                       /* (what was drawn is kept) */
	hs_close();
	free(a.frame);
	wlwin_destroy(&a.win);
	return 0;
}
