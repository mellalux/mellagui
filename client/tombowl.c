/* See tombowl.h. */
#include <errno.h>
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

#include "tombowl.h"
#include "wlwin.h"
#include "../src/protocol.h"
#include "../src/util.h"
#include "../src/wlc.h"
#include "../src/lang.h"

#define EAT_S 14.0              /* a cat empties it in this */
#define STALE_S 240.0           /* food nobody eats is cleared away */

bool bowl_path(char *out, size_t n, const char *kind)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!dir || !disp || strchr(disp, '/'))
		return false;
	int k = snprintf(out, n, "%s/mellagui-bowl.%s.%s", dir, disp, kind);
	return k > 0 && (size_t)k < n;
}

/* A run of mellagui-smart that is not waited for. */
struct job {
	pid_t pid;
	int fd;
	char out[128];
	size_t len;
};

static bool job_start(struct job *j, const char *arg)
{
	char prog[PATH_MAX + 32];
	const char *own = getenv("MELLAGUI_SMART_BIN");
	if (own && *own) {
		snprintf(prog, sizeof(prog), "%s", own);
	} else {
		ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
		char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
		strcpy(slash ? slash + 1 : prog, "mellagui-smart");
	}
	int p[2];
	if (pipe2(p, O_CLOEXEC))
		return false;
	pid_t pid = fork();
	if (pid < 0) {
		close(p[0]);
		close(p[1]);
		return false;
	}
	if (pid == 0) {
		dup2(p[1], 1);
		execl(prog, prog, arg, (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	*j = (struct job){ .pid = pid, .fd = p[0] };
	return true;
}

/* 0 it still runs, 1 it ended well (j->out has what it said), -1 it ended badly. */
static int job_look(struct job *j)
{
	for (;;) {
		char buf[128];
		ssize_t k = read(j->fd, buf, sizeof(buf));
		if (k <= 0)
			break;
		size_t take = LM_MIN((size_t)k, sizeof(j->out) - 1 - j->len);
		memcpy(j->out + j->len, buf, take);
		j->len += take;
		j->out[j->len] = 0;
	}
	int st;
	pid_t r = waitpid(j->pid, &st, WNOHANG);
	if (r == 0)
		return 0;
	close(j->fd);
	j->pid = 0;
	return r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 1 : -1;
}

struct bowl {
	struct wlwin win;
	uint32_t settings;
	float span;
	int room;                       /* the setting tom-bowl: a free place on the floor, < 0 none */
	bool hidden, screen_off;
	bool shown;                     /* asked for from a cat's menu */
	float food;                     /* 0 empty .. 1 just served */
	double served, t;
};

static volatile sig_atomic_t g_end;
static void on_end(int sig) { (void)sig; g_end = 1; }

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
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

static void paint_point(const struct bowl *b, uint32_t *px, float x, float y)
{
	const float cx = BOWL_W * 0.5f, rim = BOWL_H - 24.0f, rx = 46.0f, ry = 9.0f;
	float u = (x - cx) / rx, e = u * u + ((y - rim) / ry) * ((y - rim) / ry);
	if (e < 1.0f)                                   /* the inside */
		put(px, shade(0x7c1f1b, 0.75f + 0.35f * (y - rim + ry) / (2.0f * ry)), 1.0f);
	if (y >= rim && fabsf(u) < 1.0f && e >= 1.0f) {
		float low = (y - rim - ry * sqrtf(1.0f - u * u)) / 15.0f;
		if (low < 1.0f - 0.35f * u * u)         /* the outside */
			put(px, shade(0xd63a2f, 1.08f - 0.42f * u - 0.22f * low), 1.0f);
	}
	if (e >= 0.80f && e < 1.0f)
		put(px, shade(0xf06a5e, 1.05f - 0.3f * u), 1.0f);
	float fx = x - cx, fy = y - (rim + 16.0f);      /* a little fish on its front */
	if ((fx / 9.0f) * (fx / 9.0f) + (fy / 4.5f) * (fy / 4.5f) < 1.0f || (fx < -7.0f && fx > -15.0f && fabsf(fy) < (-6.0f - fx) * 0.6f))
		put(px, 0xffe7b0, 0.95f);
	int pieces = (int)ceilf(b->food * 34.0f);
	for (int i = 0; i < pieces; i++) {              /* the food: a heap that gets lower */
		float a = (float)i * 2.39996f, r = sqrtf(((float)i + 0.5f) / 34.0f);
		float kx = cx + cosf(a) * r * 36.0f, ky = rim + sinf(a) * r * 5.5f - (1.0f - r) * 17.0f * b->food + 1.0f;
		float dx = (x - kx) / 4.6f, dy = (y - ky) / 3.6f, q = dx * dx + dy * dy;
		if (q < 1.0f)
			put(px, shade(i & 1 ? 0xb8793a : 0x96582a, 1.25f - 0.5f * q - 0.15f * dy), 1.0f);
	}
}

static bool seen(const struct bowl *b)
{
	return b->shown || b->food > 0.0f;
}

static void set_input(struct bowl *b)
{
	static const int hit[1][4] = { { 8, BOWL_H - 36, BOWL_W - 16, 36 } };
	if (seen(b))
		wlwin_input_rects(&b->win, hit, 1);
	else
		wlwin_input_through(&b->win);
}

/* Was the file of `kind` written since it was looked at last? */
static bool written(const char *kind, struct timespec *last)
{
	char path[PATH_MAX];
	struct stat st;
	if (!bowl_path(path, sizeof(path), kind) || stat(path, &st) || (st.st_mtim.tv_sec == last->tv_sec && st.st_mtim.tv_nsec == last->tv_nsec))
		return false;
	*last = st.st_mtim;
	return true;
}

static void paint(struct wlwin *win)
{
	struct bowl *b = win->data;
	memset(win->pixels, 0, (size_t)win->pw * (size_t)win->ph * 4);
	if (!seen(b))
		return;
	float sx = (float)win->pw / BOWL_W, sy = (float)win->ph / BOWL_H;
	for (int py = 0; py < win->ph; py++)
		for (int px = 0; px < win->pw; px++) {
			uint32_t *p = &win->pixels[(size_t)py * (size_t)win->pw + (size_t)px];
			float x = ((float)px + 0.5f) / sx, y = ((float)py + 0.5f) / sy;
			paint_point(b, p, x, y);
		}
}

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
	(void)c; (void)id;
	struct bowl *b = data;
	if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE || !args[0].s || !args[1].s)
		return;
	if (!strcmp(args[0].s, "tom-span"))
		b->span = (float)atoi(args[1].s);
	else if (!strcmp(args[0].s, "tom-bowl"))
		b->room = atoi(args[1].s);
	else if (!strcmp(args[0].s, "tom-hidden"))
		b->hidden = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "screen-off"))
		b->screen_off = !strcmp(args[1].s, "1");
}

static void on_global(struct wlwin *win, uint32_t name, const char *iface, uint32_t ver)
{
	(void)ver;
	struct bowl *b = win->data;
	if (!strcmp(iface, "mellagui_settings_v1"))
		b->settings = wlc_bind(win->c, win->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, b);
}

static void serve(struct bowl *b, double now)
{
	b->food = 1.0f;
	b->served = now;
}

/* A click on the empty bowl: food on the screen and nothing more - the real feeder is not told. */
static void on_grip(struct wlwin *win, int how)
{
	struct bowl *b = win->data;
	if (how != 2 || !seen(b) || b->food > 0.0f)
		return;
	serve(b, now_s());
	win->redraw = true;
}

static void tell_food(const struct bowl *b, int at)
{
	static int told = -1;
	int v = b->food > 0.0f ? at : 0;
	char path[PATH_MAX], tmp[PATH_MAX + 8];
	if (v == told || !bowl_path(path, sizeof(path), "food"))
		return;
	snprintf(tmp, sizeof(tmp), "%s.new", path);
	FILE *f = fopen(tmp, "we");
	if (!f)
		return;
	fprintf(f, "%d\n", v);
	fclose(f);
	if (!rename(tmp, path))
		told = v;
}

int bowl_main(void)
{
	static struct bowl b;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint, .grip = on_grip };
	char path[PATH_MAX], alive[PATH_MAX], eat[PATH_MAX];
	if (!bowl_path(path, sizeof(path), "lock") || !bowl_path(alive, sizeof(alive), "alive") || !bowl_path(eat, sizeof(eat), "eat"))
		return 1;
	int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return 0;               /* (there is one) */
	signal(SIGCHLD, SIG_DFL);
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	const char *every = getenv("MELLAGUI_TOM_FEEDER_S");
	double period = every && atoi(every) > 0 ? atoi(every) : 10.0;
	struct stat st;

	struct timespec show_at = { 0 }, fed_at = { 0 };
	written("show", &show_at);              /* (what was asked of an earlier one is old news) */
	written("fed", &fed_at);

	/* first: is there a feeder at all? Without one there is no bowl, and the question is asked again only now and then */
	struct job ask = { 0 };
	double asked = -1e9;
	char state[24] = "";
	int report = -1;
	for (bool found = false; !found;) {
		double now = now_s();
		if (g_end || stat(alive, &st) || time(NULL) - st.st_mtime > BOWL_ALIVE_S)
			return 0;
		if (!ask.pid && now - asked >= (every ? period : 600.0)) {
			asked = now;
			job_start(&ask, "--feeder");
		} else if (ask.pid && job_look(&ask) == 1 && sscanf(ask.out, "%23s %d", state, &report) == 2) {
			found = true;
		}
		usleep(200000);
	}

	b.win.data = &b;
	b.room = -1;
	wlwin_argb();
	if (wlwin_connect(&b.win, "mellagui-bowl", &ops, &b) < 0 || !b.settings)
		return 1;
	wlc_roundtrip(b.win.c);
	if (wlwin_open(&b.win, N_("Food bowl"), "mellagui.bowl", BOWL_W, BOWL_H, BOWL_W, BOWL_H) < 0)
		return 1;
	set_input(&b);
	bool was_seen = false;
	int placed = -1, at = 0;
	double looked = 0.0, last = now_s();
	asked = last;
	b.win.redraw = true;
	while (!g_end && wlwin_step(&b.win, b.food > 0.0f ? 100 : 400)) {
		double now = now_s();
		float dt = (float)LM_MIN(now - last, 0.5), food = b.food;
		last = b.t = now;
		if (now - looked >= 0.4) {
			looked = now;
			if (stat(alive, &st) || time(NULL) - st.st_mtime > BOWL_ALIVE_S)
				break;
			if (written("show", &show_at))
				b.shown = !b.shown;
			if (written("fed", &fed_at) && (b.food <= 0.0f || now - b.served > 30.0))
				serve(&b, now);
		}
		if (ask.pid) {
			char is[24];
			int n;
			if (job_look(&ask) == 1 && sscanf(ask.out, "%23s %d", is, &n) == 2) {
				bool began = !strcmp(is, "feeding") && strcmp(state, "feeding");
				bool counted = n != report && report >= 0 && n > 0;
				if ((began || counted) && (b.food <= 0.0f || now - b.served > 30.0))
					serve(&b, now);
				snprintf(state, sizeof(state), "%s", is);
				report = n;
			}
		} else if (now - asked >= period && !b.hidden && !b.screen_off) {
			asked = now;
			job_start(&ask, "--feeder");
		}
		if (b.food > 0.0f) {
			if (!stat(eat, &st) && time(NULL) - st.st_mtime <= 2)
				b.food = LM_MAX(b.food - dt / (float)EAT_S, 0.0f);
			if (now - b.served > STALE_S)
				b.food = 0.0f;
		}
		if (food > 0.0f && b.food <= 0.0f)
			b.shown = false;                /* eaten up: the bowl goes away with the food */
		int x = b.room >= 0 ? LM_MAX(b.room - 40, 0) : 8;       /* (a step away from the dock: a cat eats from that side too, standing on the floor) */
		if (b.span > 1.0f && x != placed) {
			placed = x;
			wlwin_place_self(&b.win, x, 6);         /* (a little up from the screen's edge) */
			b.win.redraw = true;
		}
		at = x + BOWL_W / 2;
		tell_food(&b, at);
		if (food != b.food || seen(&b) != was_seen)
			b.win.redraw = true;
		if (seen(&b) != was_seen) {
			was_seen = seen(&b);
			set_input(&b);
		}
	}
	b.food = 0.0f;
	tell_food(&b, 0);
	wlwin_destroy(&b.win);
	return 0;
}
