/* mellagui-cellar - Tom's Cellar: a first person game in a cellar, seen through the cat's eyes (the map and the movement cellar.c, the picture
 * cellarview.c). Stage 1: the engine and one level to walk in. Doors, weapons and the mechanical mice come later.
 *
 * Click to play: the pointer is locked to the window (wlwin_lock_pointer) and its motion looks round. W A S D walk, Space jumps, Shift runs, the arrow
 * keys also turn and walk (without a pointer lock they are how to look round), Tab shows the map, Esc pauses, Ctrl+Q quits.
 *
 * Options: --size WxH, --render WxH (the size of the picture before it is scaled to the window), --threads N.
 * MELLAGUI_CELLAR_DUMP=FILE writes what the game holds there after every picture (for the tests). */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "cellar.h"
#include "cellarview.h"
#include "font.h"
#include "keymap.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlwin.h"

enum { K_ESC = 1, K_TAB = 15, K_Q = 16, K_W = 17, K_ENTER = 28, K_A = 30, K_S = 31, K_D = 32, K_LSHIFT = 42, K_RSHIFT = 54, K_SPACE = 57, K_F3 = 61,
       K_UP = 103, K_LEFT = 105, K_RIGHT = 106, K_DOWN = 108 };

#define TURN_RATE 2.4f                  /* radians a second by the arrow keys */
#define SENSITIVITY 0.0025f             /* radians a pixel of the locked pointer */
#define RENDER_W 960                    /* the picture is never made wider than this */

struct app {
	struct wlwin win;
	const struct cl_map *map;
	struct cl_player pl;
	bool playing, started, show_map, show_fps;
	bool k_w, k_a, k_s, k_d, k_up, k_down, k_left, k_right, k_shift, jump;
	double px, py;
	int hover, threads;
	int fix_w, fix_h;
	uint32_t *frame;
	size_t frame_cap;
	int64_t fps_t0;
	int fps_n, fps;
};

static const char *g_dump;

static void card_rect(const struct app *a, struct wlcard *c)
{
	c->w = LM_MIN(460, a->win.bw - 16);
	c->h = LM_MIN(178, a->win.bh - 16);
	wlcard_center(&a->win, c);
}

static void keys_release(struct app *a)
{
	a->k_w = a->k_a = a->k_s = a->k_d = a->k_up = a->k_down = a->k_left = a->k_right = a->k_shift = a->jump = false;
}

static void play(struct app *a)
{
	a->playing = a->started = true;
	a->hover = -1;
	wlwin_lock_pointer(&a->win, true);
	wlwin_hide_cursor(&a->win, true);
	a->win.redraw = true;
}

static void pause_game(struct app *a)
{
	a->playing = false;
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

/* the plan of the cellar: walls bright, edges where the floor changes dim, the cat an arrow */
static void paint_map(struct app *a)
{
	struct wlwin *w = &a->win;
	const struct cl_map *m = a->map;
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
			int l = (k + 1) % s->n, b = s->next[k];
			if (b >= 0 && m->s[b].floor == s->floor)
				continue;
			map_line(w, ox + s->x[k] * z, oy + s->y[k] * z, ox + s->x[l] * z, oy + s->y[l] * z, b < 0 ? 0xe8d8b0u : 0x6a5c44u);
		}
	}
	float cx = ox + a->pl.x * z, cy = oy + a->pl.y * z, c = cosf(a->pl.yaw), s = sinf(a->pl.yaw);
	map_line(w, cx + c * 10, cy + s * 10, cx - c * 6 - s * 6, cy - s * 6 + c * 6, 0xffa030u);
	map_line(w, cx + c * 10, cy + s * 10, cx - c * 6 + s * 6, cy - s * 6 - c * 6, 0xffa030u);
}

static void paint_card(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	card_rect(a, &c);
	wlcard_frame(w, &c, c.w, c.h, a->started ? "Paused" : "Tom's Cellar", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
	int tx = c.x + WLCARD_PAD, ty = c.y + 44, tw = c.w - 2 * WLCARD_PAD;
	wlwin_text(w, tx, ty, a->started ? "Click Play to go on." : "Something is ticking down there. Click Play.", 1, lm_theme.text, tw);
	wlwin_text(w, tx, ty + LM_FONT_H + 5, "W A S D walk, Space jumps, Shift runs.", 1, lm_theme.text_dim, tw);
	wlwin_text(w, tx, ty + 2 * (LM_FONT_H + 5), "The mouse looks round, Tab shows the map, Esc pauses.", 1, lm_theme.text_dim, tw);
	const char *const labels[2] = { "Quit", "Play" };
	const uint32_t cols[2] = { lm_theme.btn_red, lm_theme.btn_green };
	wlcard_buttons(w, &c, labels, 2, cols, a->hover, -1, lm_theme.text_bright);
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
	fprintf(f, "state %s\npos %.3f %.3f %.3f\nlook %.3f %.3f\nsector %d\nmap %d\n", a->playing ? "playing" : "paused", a->pl.x, a->pl.y, a->pl.z,
	        a->pl.yaw, a->pl.pitch, a->pl.sector, a->show_map);
	if (!a->playing) {
		struct wlcard c;
		card_rect(a, &c);
		for (int k = 0; k < 2; k++) {
			int x, y, bw, bh;
			wlcard_button_rect(&c, k, 2, &x, &y, &bw, &bh);
			fprintf(f, "button %d %d %d %d %d\n", k, x, y, bw, bh);
		}
	}
	fclose(f);
	rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
	struct app *a = w->data;
	int rw = a->fix_w, rh = a->fix_h;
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
	const struct cl_camera cam = { a->pl.x, a->pl.y, cl_player_eye(&a->pl), a->pl.yaw, a->pl.pitch, a->pl.sector };
	cl_render(a->map, &cam, a->frame, rw, rh, rw, a->threads);
	wlwin_blit(w, 0, 0, w->bw, w->bh, a->frame, rw, rh, rw);
	if (a->show_map)
		paint_map(a);
	if (a->show_fps) {
		char t[64];
		snprintf(t, sizeof t, "%d fps  %dx%d", a->fps, rw, rh);
		wlwin_text(w, 9, 9, t, 1, 0x000000u, 0);
		wlwin_text(w, 8, 8, t, 1, 0xffffffu, 0);
	}
	if (!a->playing)
		paint_card(a);
	a->fps_n++;
	int64_t now = lm_mono_ms();
	if (now - a->fps_t0 >= 1000) {
		a->fps = (int)((int64_t)a->fps_n * 1000 / (now - a->fps_t0));
		a->fps_n = 0;
		a->fps_t0 = now;
	}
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
	if (a->playing)
		return;
	struct wlcard c;
	card_rect(a, &c);
	if (op == LM_WL_POINTER_EVT_MOTION) {
		if (wlcard_drag_motion(w, &c, a->px, a->py))
			return;
		int at = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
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
	int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
	if (k == 0)
		w->running = false;
	else if (k == 1)
		play(a);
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
	bool down = args[3].u != 0, held = down && a->playing;
	switch (code) {
	case K_W: a->k_w = held; break;
	case K_A: a->k_a = held; break;
	case K_S: a->k_s = held; break;
	case K_D: a->k_d = held; break;
	case K_UP: a->k_up = held; break;
	case K_DOWN: a->k_down = held; break;
	case K_LEFT: a->k_left = held; break;
	case K_RIGHT: a->k_right = held; break;
	case K_LSHIFT: case K_RSHIFT: a->k_shift = held; break;
	case K_SPACE:
		if (held)
			a->jump = true;                                  /* (kept until a step has seen it: a short tap counts) */
		break;
	default: break;
	}
	if (!down)
		return;
	if ((w->mods & LM_MOD_CTRL) && code == K_Q)
		w->running = false;
	else if (code == K_ESC)
		a->playing ? pause_game(a) : play(a);
	else if (code == K_ENTER && !a->playing)
		play(a);
	else if (code == K_TAB)
		a->show_map = !a->show_map;
	else if (code == K_F3)
		a->show_fps = !a->show_fps;
	w->redraw = true;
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
	cl_player_look(&a->pl, (float)dx * SENSITIVITY, (float)-dy * SENSITIVITY);
	w->redraw = true;
}

static void advance(struct app *a, float dt)
{
	if (a->k_left || a->k_right)
		cl_player_look(&a->pl, (float)(a->k_right - a->k_left) * TURN_RATE * dt, 0);
	struct cl_input in = { .fwd = (float)((a->k_w || a->k_up) - (a->k_s || a->k_down)), .strafe = (float)(a->k_d - a->k_a), .jump = a->jump, .run = a->k_shift };
	cl_player_step(a->map, &a->pl, &in, dt);
	a->jump = false;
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
	a.hover = -1;
	for (int i = 1; i < argc; i++) {
		char junk;
		if (!strcmp(argv[i], "--size") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d%c", &win_w, &win_h, &junk) == 2 && win_w >= 320 && win_h >= 240) {
			i++;
		} else if (!strcmp(argv[i], "--render") && i + 1 < argc && sscanf(argv[i + 1], "%dx%d%c", &a.fix_w, &a.fix_h, &junk) == 2 && a.fix_w >= 16 &&
		           a.fix_h >= 16 && a.fix_w <= 4096 && a.fix_h <= 4096) {
			i++;
		} else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
			int n = atoi(argv[++i]);
			a.threads = LM_CLAMP(n, 1, 8);
		} else {
			fprintf(stderr, "usage: mellagui-cellar [--size WxH] [--render WxH] [--threads N]\n");
			return 2;
		}
	}
	g_dump = getenv("MELLAGUI_CELLAR_DUMP");
	a.map = cl_map_cellar();
	cl_player_start(a.map, &a.pl);

	static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .lock = lock_event, .relative = relative_event };
	if (wlwin_connect(&a.win, "mellagui-cellar", &ops, &a) < 0)
		return 1;
	if (wlwin_open(&a.win, "Tom's Cellar", "mellagui.cellar", win_w, win_h, 480, 320) < 0)
		return 1;
	int64_t last = lm_mono_ms();
	a.fps_t0 = last;
	while (a.win.running) {
		if (!wlwin_step(&a.win, a.playing ? 4 : -1))
			break;
		int64_t now = lm_mono_ms();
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
	free(a.frame);
	wlwin_destroy(&a.win);
	return 0;
}
