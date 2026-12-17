/* See tomsnow.h. */
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "tomsnow.h"
#include "tomrain.h"
#include "wlwin.h"
#include "../src/protocol.h"
#include "../src/util.h"
#include "../src/wlc.h"

#define SNOW_H 48               /* the lying snow is within this much above the floor */
#define FLAKES_MAX 400
#define LEDGE_MAX 24
#define CAP_DEEP 13.0f          /* how deep it gets on a window */
#define SNOW_DEEP 28.0f         /* how deep it gets, in the middle of its hills and hollows */
#define GROW_S 120.0f
#define MELT_S 240.0f

static bool snow_path(char *out, size_t n, const char *kind)
{
	const char *dir = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
	if (!dir || !disp || strchr(disp, '/'))
		return false;
	int k = snprintf(out, n, "%s/mellagui-snow.%s.%s", dir, disp, kind);
	return k > 0 && (size_t)k < n;
}

/* `strength` 1 .. 3 into the file (0: only touched). */
static void touch(const char *kind, int strength)
{
	char path[PATH_MAX];
	if (!snow_path(path, sizeof(path), kind))
		return;
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	char digit = (char)('0' + strength);
	if (strength && pwrite(fd, &digit, 1, 0) < 0)
		strength = 0;
	futimens(fd, NULL);
	close(fd);
}

/* how hard it falls by the file `path`: 0 when it has not been written lately */
static int strength_of(const char *path)
{
	struct stat st;
	char digit = '2';
	if (stat(path, &st) || time(NULL) - st.st_mtime > SNOW_ALIVE_S)
		return 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, &digit, 1) != 1)
			digit = '2';
		close(fd);
	}
	return digit >= '1' && digit <= '3' ? digit - '0' : 2;
}

void snow_tend(int snow, int rain)
{
	char path[PATH_MAX];
	if (snow)
		touch("falls", snow);
	if (rain)
		touch("rains", rain);
	touch("alive", 0);      /* (also when it has stopped: what lies has to melt or dry) */
	if ((!snow && !rain) || !snow_path(path, sizeof(path), "lock"))
		return;
	int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0)
		return;
	bool running = flock(lock, LOCK_EX | LOCK_NB) != 0;
	close(lock);
	if (running)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		if (fork() == 0) {
			execl("/proc/self/exe", "mellagui-tom", "--snow", (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
}

/* `depth` 0..1 of lying snow into dst (w x h, premultiplied ARGB, cleared). */
static float top_at(float x, float depth)
{
	float shape = 0.82f + 0.20f * sinf(x * 0.0061f + 1.3f) + 0.14f * sinf(x * 0.017f + 4.0f) + 0.07f * sinf(x * 0.047f + 2.1f) + 0.03f * sinf(x * 0.13f);
	return SNOW_DEEP * depth * depth * (3.0f - 2.0f * depth) * shape;
}

static void draw(uint32_t *dst, int w, int h, float scale, float depth)
{
	int first = LM_MAX(h - (int)ceilf(SNOW_H * scale), 0);
	for (int px = 0; px < w && depth > 0.0f; px++) {
		float x = ((float)px + 0.5f) / scale;
		float top = top_at(x, depth);
		if (top < 0.3f)
			continue;
		for (int py = LM_MAX(first, h - (int)ceilf((top + 1.0f) * scale)); py < h; py++) {
			float y = ((float)(h - py) - 0.5f) / scale;          /* above the floor */
			float cov = LM_CLAMP((top - y) * scale + 0.5f, 0.0f, 1.0f);
			if (cov <= 0.0f)
				continue;
			float down = LM_CLAMP((top - y) / (SNOW_DEEP * 0.9f), 0.0f, 1.0f);
			float r = 252.0f - 34.0f * down, g = 253.0f - 25.0f * down, b = 255.0f - 8.0f * down;
			if (top - y < 1.3f)             /* a bluish line along the top: it shows on a light wallpaper too */
				r -= 38.0f, g -= 26.0f, b -= 6.0f;
			unsigned hash = (unsigned)x * 2654435761u ^ (unsigned)y * 40503u;
			if ((hash >> 9) % 113 == 0)     /* a glint */
				r = g = b = 255.0f;
			dst[(size_t)py * w + px] = (uint32_t)(255.0f * cov + 0.5f) << 24 | (uint32_t)(r * cov) << 16 | (uint32_t)(g * cov) << 8 | (uint32_t)(b * cov);
		}
	}
}

/* The flakes are the screen's own: they fall where they fall, whatever the cats do. x along the floor, y down from the window's top. */
struct flake { float x, y, r, v, ph; bool on; };

static float rnd(void)
{
	static uint32_t s = 0x2545f491u;
	s ^= s << 13, s ^= s >> 17, s ^= s << 5;
	return (float)(s >> 8) / 16777216.0f;
}

static void flake_new(struct flake *f, int w, float y)
{
	*f = (struct flake){ rnd() * (float)w, y, 1.7f + 1.8f * rnd(), 0, rnd() * 6.28f, true };
	f->v = 16.0f + 15.0f * f->r;
}

/* how far (x, y) is from the line (0, 0) .. along (dx, dy), `len` long */
static float from_line(float x, float y, float dx, float dy, float len)
{
	float k = LM_CLAMP(x * dx + y * dy, 0.0f, len);
	return hypotf(x - dx * k, y - dy * k);
}

/* A crystal: six arms with a pair of twigs on each (the large ones two pairs); white, with a faint bluish edge for a light wallpaper. Working one out takes
 * trigonometry for every pixel, so each size and turn is worked out once (`g_sprite`) and then only laid over the picture. */
#define SIZES 8
#define TURNS 12                /* all six arms are one: a turn of 60 degrees is all there is */
#define SPRITE 40

struct sprite { float scale; int n; uint32_t px[SPRITE * SPRITE]; };
static struct sprite g_sprite[SIZES][TURNS];

static void sprite_make(struct sprite *s, float size, float rot, float scale)
{
	float r = size * scale, thin = 0.34f * scale + 0.03f * r, out_ = r + thin + 1.5f;
	int half = LM_MIN((int)out_ + 1, SPRITE / 2);
	s->scale = scale;
	s->n = 2 * half;
	for (int py = 0; py < s->n; py++)
		for (int px = 0; px < s->n; px++) {
			float ax = (float)(px - half) + 0.5f, ay = (float)(py - half) + 0.5f, far_ = hypotf(ax, ay);
			s->px[py * s->n + px] = 0;
			if (far_ > out_)
				continue;
			float a = fmodf(atan2f(ay, ax) - rot + 62.831853f, 1.04719755f);      /* folded into a sixth, and that in half */
			a = fabsf(a - 0.52359878f);
			a = 0.52359878f - a;
			float qx = far_ * cosf(a), qy = far_ * sinf(a);
			float d = from_line(qx, qy, 1.0f, 0.0f, r);
			d = LM_MIN(d, from_line(qx - 0.50f * r, qy, 0.5f, 0.8660254f, 0.38f * r));
			if (size > 2.8f)
				d = LM_MIN(d, from_line(qx - 0.75f * r, qy, 0.5f, 0.8660254f, 0.22f * r));
			float core = LM_CLAMP(thin + 0.5f - d, 0.0f, 1.0f), edge = 0.35f * LM_CLAMP(thin + 1.2f - d, 0.0f, 1.0f);
			float k = 0.55f * LM_MAX(core, edge);             /* (see-through) */
			if (k <= 0.0f)
				continue;
			uint32_t col = core > edge ? 0xf9fbff : 0xb9d0ee, o = (uint32_t)(255.0f * k) << 24;
			for (int j = 0; j < 24; j += 8)
				o |= (uint32_t)((float)(col >> j & 255) * k) << j;
			s->px[py * s->n + px] = o;
		}
}

static void flake_draw(uint32_t *dst, int w, int h, float scale, float x, float y, float size, float rot)
{
	int i = LM_CLAMP((int)((size - 1.7f) / 1.8f * SIZES), 0, SIZES - 1);
	float part = rot / 1.04719755f;
	int t = (int)((part - floorf(part)) * TURNS) % TURNS;
	struct sprite *s = &g_sprite[i][t];
	if (s->scale != scale)
		sprite_make(s, 1.7f + 1.8f * ((float)i + 0.5f) / SIZES, 1.04719755f * (float)t / TURNS, scale);
	int x0 = (int)lroundf(x * scale) - s->n / 2, y0 = (int)lroundf(y * scale) - s->n / 2;
	for (int py = LM_MAX(-y0, 0); py < s->n && y0 + py < h; py++)
		for (int px = LM_MAX(-x0, 0); px < s->n && x0 + px < w; px++) {
			uint32_t o = s->px[py * s->n + px];
			if (!o)
				continue;
			uint32_t *p = &dst[(size_t)(y0 + py) * w + x0 + px], was = *p, keep = 256u - (o >> 24);
			*p = o + (((was & 0x00ff00ffu) * keep >> 8 & 0x00ff00ffu) | ((was >> 8 & 0x00ff00ffu) * keep & 0xff00ff00u));
		}
}

/* The tops of the open windows (mellagui_menu_v1 `ledges`, what the cats walk on) and the snow on each. */
struct ledge { int id; float x0, x1, top; };
struct lying { int id; float depth, unseen; };

struct snow {
	struct wlwin win;
	struct ledge ledge[LEDGE_MAX];
	struct lying lying[LEDGE_MAX];
	int nledge;
	struct flake flake[FLAKES_MAX];
	int nflakes, high;
	uint32_t settings;
	bool screen_off, hidden;
	int span;
	float depth;
};

static void settings_event(struct wlc *c, uint32_t id, uint32_t op, const union lm_arg *args, void *data)
{
	(void)c;
	(void)id;
	struct snow *s = data;
	if (op != LM_MELLAGUI_SETTINGS_V1_EVT_VALUE)
		return;
	if (!strcmp(args[0].s, "tom-snow"))
		s->high = atoi(args[1].s);
	else if (!strcmp(args[0].s, "tom-span"))
		s->span = atoi(args[1].s);
	else if (!strcmp(args[0].s, "screen-off"))
		s->screen_off = !strcmp(args[1].s, "1");
	else if (!strcmp(args[0].s, "tom-hidden"))
		s->hidden = !strcmp(args[1].s, "1");
}

static void on_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
	(void)ver;
	struct snow *s = w->data;
	if (!strcmp(iface, "mellagui_settings_v1"))
		s->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, settings_event, s);
}

static void on_ledges(struct wlwin *w, const char *list)
{
	struct snow *s = w->data;
	int id, sides, used;
	float wx, x0, x1, top, wr, bot;
	rain_ledges(list, s->high);
	s->nledge = 0;
	while (s->nledge < LEDGE_MAX && sscanf(list, "%d,%f,%f,%f,%f,%f,%f,%d;%n", &id, &wx, &x0, &x1, &top, &wr, &bot, &sides, &used) == 8) {
		if (id > 0 && !(id & (LM_PET_STATUS | LM_PET_LAP)) && x1 > x0)         /* (a status bar is inside its window: no snow there) */
			s->ledge[s->nledge++] = (struct ledge){ id, x0, x1, top };
		list += used;
	}
	s->win.redraw = true;
}

static struct lying *lying_of(struct snow *s, int id)
{
	struct lying *free_ = NULL;
	for (int i = 0; i < LEDGE_MAX; i++) {
		if (s->lying[i].id == id)
			return &s->lying[i];
		if (!s->lying[i].id && !free_)
			free_ = &s->lying[i];
	}
	if (free_)
		*free_ = (struct lying){ id, 0.0f, 0.0f };
	return free_;
}

/* how high the snow stands over a ledge's edge at x */
static float cap_at(const struct ledge *l, float x, float depth)
{
	float in = LM_MIN(x - l->x0, l->x1 - x);
	if (in <= 0.0f)
		return 0.0f;
	float round_ = LM_MIN(in / 14.0f, 1.0f);
	round_ = sqrtf(round_ * (2.0f - round_));
	float shape = 0.84f + 0.16f * sinf(x * 0.031f + (float)l->id) + 0.10f * sinf(x * 0.083f + 2.0f * (float)l->id);
	return CAP_DEEP * depth * depth * (3.0f - 2.0f * depth) * shape * round_;
}

static void draw_caps(const struct snow *s, uint32_t *dst, int w, int h, float scale)
{
	for (int i = 0; i < s->nledge; i++) {
		const struct ledge *l = &s->ledge[i];
		float depth = 0.0f, edge = (float)s->high - l->top;
		for (int j = 0; j < LEDGE_MAX; j++)
			if (s->lying[j].id == l->id)
				depth = s->lying[j].depth;
		for (int px = LM_MAX((int)(l->x0 * scale), 0); px < (int)(l->x1 * scale) && px < w; px++) {
			float up = cap_at(l, ((float)px + 0.5f) / scale, depth);
			if (up < 0.3f)
				continue;
			for (int py = LM_MAX((int)((edge - up) * scale) - 1, 0); py < (int)(edge * scale + 0.5f) && py < h; py++) {
				float above = edge - ((float)py + 0.5f) / scale;
				float cov = LM_CLAMP((up - above) * scale + 0.5f, 0.0f, 1.0f);
				if (cov <= 0.0f)
					continue;
				float down = LM_CLAMP((up - above) / CAP_DEEP, 0.0f, 1.0f);
				float r = 252.0f - 34.0f * down, g = 253.0f - 25.0f * down, b = 255.0f - 8.0f * down;
				if (up - above < 1.3f)
					r -= 38.0f, g -= 26.0f, b -= 6.0f;
				dst[(size_t)py * w + px] = (uint32_t)(255.0f * cov + 0.5f) << 24 | (uint32_t)(r * cov) << 16 | (uint32_t)(g * cov) << 8 | (uint32_t)(b * cov);
			}
		}
	}
}

static void paint(struct wlwin *w)
{
	struct snow *s = w->data;
	float scale = (float)w->ph / (float)s->high;
	draw(w->pixels, w->pw, w->ph, scale, s->depth);
	draw_caps(s, w->pixels, w->pw, w->ph, scale);
	for (int i = 0; i < FLAKES_MAX; i++)
		if (s->flake[i].on)
			flake_draw(w->pixels, w->pw, w->ph, scale, s->flake[i].x + 14.0f * sinf(s->flake[i].ph), s->flake[i].y, s->flake[i].r, s->flake[i].ph * (i & 1 ? 0.45f : -0.35f));
	rain_paint(w->pixels, w->pw, w->ph, scale);
}

static volatile sig_atomic_t g_end;

static void on_end(int sig)
{
	(void)sig;
	g_end = 1;
}

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

int snow_main(void)
{
	static struct snow s;
	static const struct wlwin_ops ops = { .global = on_global, .paint = paint, .ledges = on_ledges };
	char path[PATH_MAX], alive[PATH_MAX], falls[PATH_MAX], rains[PATH_MAX];
	if (!snow_path(path, sizeof(path), "lock") || !snow_path(alive, sizeof(alive), "alive") || !snow_path(falls, sizeof(falls), "falls") ||
	    !snow_path(rains, sizeof(rains), "rains"))
		return 1;
	int lock = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0 || flock(lock, LOCK_EX | LOCK_NB))
		return 0;               /* (there is one) */
	s.win.data = &s;
	wlwin_argb();
	if (wlwin_connect(&s.win, "mellagui-snow", &ops, &s) < 0 || !s.settings)
		return 1;
	wlc_roundtrip(s.win.c);
	wlc_roundtrip(s.win.c);
	if (s.high < 100 || s.span < 1) {
		sleep(60);              /* an older compositor would make an ordinary window of it (the lock is held: the cats do not ask again at once) */
		return 0;
	}
	int span = s.span, high = s.high;
	s.nflakes = 0;
	if (wlwin_open(&s.win, "Snow", "mellagui.snow", span, high, span, high) < 0)
		return 1;
	wlwin_input_through(&s.win);
	struct sigaction sa = { .sa_handler = on_end };
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	bool placed = false;
	double last = now_s(), looked = 0.0;
	bool wet = false;
	int snow = 0, rain = 0;         /* how hard: 0 not, 1 .. 3 */
	double drawn = 0.0;
	while (!g_end && wlwin_step(&s.win, s.screen_off || s.hidden ? 500 : 50)) {
		double now = now_s();
		float dt = (float)LM_MIN(now - last, 2.0);
		last = now;
		if (now - looked >= 1.0) {
			looked = now;
			struct stat st;
			time_t wall = time(NULL);
			if (stat(alive, &st) || wall - st.st_mtime > SNOW_ALIVE_S || s.span != span || s.high != high)
				break;          /* (another screen: the cats start a new one as wide as that) */
			snow = strength_of(falls);
			rain = strength_of(rains);
			static const float k_flakes[3] = { 0.45f, 1.0f, 1.8f };
			int want = snow ? LM_MIN((int)((float)(span * high / 11000) * k_flakes[snow - 1] * (rain ? 0.5f : 1.0f)), FLAKES_MAX) : s.nflakes;
			for (int i = s.nflakes; i < want; i++)
				if (!s.flake[i].on)
					flake_new(&s.flake[i], span, -rnd() * (float)high);     /* (new ones begin spread from above the top) */
			s.nflakes = want;
		}
		bool sleet = snow && rain;      /* both at once: half of each, and the snow does not stay */
		wet = rain_step((float)dt, rain, sleet, span, high);
		static const float k_grow[3] = { 0.5f, 1.0f, 1.8f };
		float change = snow && !sleet ? dt * k_grow[snow - 1] / GROW_S : -dt / MELT_S * (rain ? 3.0f : 1.0f);    /* (rain takes the snow away) */
		s.depth = LM_CLAMP(s.depth + change, 0.0f, 1.0f);
		bool caps = false;
		for (int i = 0; i < LEDGE_MAX; i++)
			if (s.lying[i].id)
				s.lying[i].unseen += dt;
		for (int i = 0; i < s.nledge; i++) {
			struct lying *y = lying_of(&s, s.ledge[i].id);
			if (y)
				y->unseen = 0.0f;
		}
		for (int i = 0; i < LEDGE_MAX; i++) {
			struct lying *y = &s.lying[i];
			if (!y->id)
				continue;
			if (y->unseen > 30.0f) {        /* the window has been gone for a while */
				y->id = 0;
				continue;
			}
			if (y->unseen <= 0.0f)
				y->depth = LM_CLAMP(y->depth + change, 0.0f, 1.0f);
			caps = caps || y->depth > 0.0f;
		}
		int falling = 0;
		for (int i = 0; i < FLAKES_MAX; i++) {
			struct flake *f = &s.flake[i];
			if (f->on) {
				float was = f->y;
				f->y += f->v * dt;
				for (int j = 0; j < s.nledge; j++) {
					const struct ledge *l = &s.ledge[j];
					struct lying *ly = lying_of(&s, l->id);
					float edge = (float)high - l->top - (ly ? cap_at(l, f->x, ly->depth) : 0.0f);
					if (f->x > l->x0 && f->x < l->x1 && was <= edge && f->y > edge)
						f->on = false;  /* it has landed on a window */
				}
				f->ph += dt * 1.1f;
				if (f->y > (float)high - top_at(f->x, s.depth))
					f->on = false;          /* it has landed */
			}
			if (!f->on && snow && i < s.nflakes)
				flake_new(f, span, -10.0f - 40.0f * rnd());
			falling += f->on;
		}
		if (!snow && s.depth <= 0.0f && !falling && !caps && !wet)
			break;
		if (!placed) {
			placed = true;
			wlwin_place_self(&s.win, 0, 0);
			s.win.redraw = true;
		}
		if (!s.screen_off && !s.hidden && now - drawn >= 0.066) {
			drawn = now;
			s.win.redraw = true;
		}
	}
	wlwin_destroy(&s.win);
	return 0;
}

int snow_shot(const char *file, float depth)
{
	enum { SW = 960 };
	static uint32_t px[SW * SNOW_H];
	draw(px, SW, SNOW_H, 1.0f, depth);
	FILE *f = fopen(file, "wb");
	if (!f)
		return 1;
	fprintf(f, "P6\n%d %d\n255\n", SW, SNOW_H);
	for (int i = 0; i < SW * SNOW_H; i++) {
		uint32_t p = px[i], a = p >> 24, bg[3] = { 0x3a, 0x52, 0x70 };
		for (int j = 0; j < 3; j++)
			fputc((int)LM_MIN((p >> (16 - 8 * j) & 255) + bg[j] * (255 - a) / 255, 255u), f);
	}
	fclose(f);
	return 0;
}

/* The rain `secs` after it began, over two made-up windows on a dull wallpaper. */
int rain_shot(const char *file, float secs, int strength)
{
	enum { SW = 960, SH = 560 };
	static uint32_t px[SW * SH];
	static const int box[2][4] = { { 90, 110, 500, 380 }, { 420, 230, 860, 470 } };       /* x0, top, x1, bottom */
	char list[200];
	snprintf(list, sizeof(list), "1,%d,%d,%d,%d,%d,%d,3;2,%d,%d,%d,%d,%d,%d,3;", box[0][0], box[0][0], box[0][2], SH - box[0][1], box[0][2], SH - box[0][3],
		 box[1][0], box[1][0], box[1][2], SH - box[1][1], box[1][2], SH - box[1][3]);
	rain_ledges(list, SH);
	for (float t = 0.0f; t < secs; t += 1.0f / 30.0f)
		rain_step(1.0f / 30.0f, strength, false, SW, SH);
	rain_paint(px, SW, SH, 1.0f);
	FILE *f = fopen(file, "wb");
	if (!f)
		return 1;
	fprintf(f, "P6\n%d %d\n255\n", SW, SH);
	for (int y = 0; y < SH; y++)
		for (int x = 0; x < SW; x++) {
			uint32_t p = px[y * SW + x], a = p >> 24, bg = 0x3a5270;
			for (int i = 0; i < 2; i++)
				if (x >= box[i][0] && x < box[i][2] && y >= box[i][1] && y < box[i][3])
					bg = y < box[i][1] + 28 ? 0x2b2d33 : i ? 0xd9dbe0 : 0x1d1f24;
			for (int j = 0; j < 3; j++)
				fputc((int)LM_MIN((p >> (16 - 8 * j) & 255) + (bg >> (16 - 8 * j) & 255) * (255 - a) / 255, 255u), f);
		}
	fclose(f);
	return 0;
}
