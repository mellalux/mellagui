/*
 * mellagui-pdf [FILE.pdf]: the PDF viewer. The pages one under another, a strip of small pages at the left, zoom (to the width, the whole page, any),
 * search, text that is marked with the pointer and copied, links, printing through CUPS (`lp`), and files locked with a password. Nothing of PDF is read here: poppler's tools do it, each as a child that is never waited for while the window lives - `pdfinfo` for the number
 * and the sizes of the pages (once, at opening; it takes milliseconds), `pdftoppm` for a page as a PPM on its stdout at exactly the buffer's pixels, and
 * `pdftotext -bbox` for the words and their places (search, marking) and `pdftohtml -xml` for the links (both once, after opening). Two pages are drawn at a time, what is seen first; a page at
 * the old zoom is shown stretched until the new one is there; pages far from the view give their pixels back.
 *
 * A link leads to a page of the file or opens an http, https or mailto address (xdg-open, or $MELLAGUI_PDF_XDG_OPEN); where it leads is shown while the pointer
 * is on it. $MELLAGUI_PDF_LP and $MELLAGUI_PDF_LPSTAT stand in for lp and lpstat (tests: nothing must come out of a printer).
 *
 * $MELLAGUI_PDF_DUMP=FILE: a line about what is shown, rewritten when it changes (tests).
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "theme.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "pathcomp.h"
#include "protocol.h"
#include "util.h"
#include "uikit.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlpicker.h"
#include "wlsbar.h"
#include "wltext.h"
#include "wlwin.h"

#define TOP_H 38
#define SIDE_W 152
#define TH_W 112
#define GAP 12
#define ZMIN 0.10
#define ZMAX 8.0
#define MAX_PX 6000                     /* a side of a rendered page */
#define NJOBS 2

enum { FIT_NONE, FIT_WIDTH, FIT_PAGE };
enum { B_OPEN, B_SIDE, B_PREV, B_NEXT, B_OUT, B_IN, B_WIDTH, B_PAGE, B_PRINT, NBTN };
enum { CARD_NONE, CARD_OPEN, CARD_PASSWORD, CARD_PRINT };
#define MAX_PRINTERS 32

struct pic {
	uint32_t *px;
	int w, h;
};

struct page {
	float wpt, hpt;
	struct pic full, thumb;
	int bad;                        /* 1 the page, 2 its small copy could not be drawn */
};

struct job {
	pid_t pid;
	int fd, page;                   /* page -1: the words of the search */
	bool thumb;
	char *buf;
	size_t len, cap;
};

struct word {
	int page;
	float x0, y0, x1, y1;           /* points, from the page's top left */
	size_t text, tlen;              /* in app.folded */
	size_t raw, rlen;               /* in app.raw: as it is written */
};

struct link {
	int page, to;                   /* to: the page it leads to, from 0; -1: `url` */
	float x0, y0, x1, y1;
	char url[512];
};

struct spot { int word, ch; };          /* a place between two characters */

struct hit { int first, last; };        /* words */

struct app {
	struct wlwin win;
	struct wlclip clip;
	char path[PATH_MAX];
	char error[256];
	struct page *pg;
	int n;
	struct job job[NJOBS], txt, lnk, lpstat, lp;
	char pw[128], pwflag[5];        /* the password that opened it, "-upw" or "-opw"; "" none */
	char locked[PATH_MAX];          /* the file the password is asked for */
	char secret[128];
	struct link *link;
	int nlinks, link_down;
	double press_x, press_y;
	struct spot sel_a, sel_b;
	bool sel;
	uint32_t click_ms;
	char toast[160];
	double toast_until;
	char printer[MAX_PRINTERS][128];
	int nprinters, pr, pr_top, pr_grab, copies, which;      /* which: 0 all, 1 this page, 2 the pages typed */
	bool pr_drag;
	char range[96];
	char *raw;
	double zoom, sx, sy;            /* logical pixels per point; the scroll */
	int fit;
	bool side;
	int th_top;
	double px, py;
	bool inside;
	int drag;                       /* 1 the bar, 2 the lying bar, 3 the strip's bar, 4 the pages themselves, 5 marking text */
	int grab;
	double drag_x, drag_y;
	int down;                       /* the button held, -1 */
	/* search */
	char query[160], asked[160];
	bool typing;
	int words_state;                /* 0 not read, 1 being read, 2 there, -1 could not */
	struct word *word;
	int nwords;
	char *folded;
	struct hit *hit;
	int nhits, at_hit;
	/* the cards */
	int card;
	int c_down;
	char pbuf[PATH_MAX], perr[512];
	struct wlpicker pk;
};

static void drop_pic(struct pic *p)
{
	free(p->px);
	*p = (struct pic){ 0 };
}

/* ---- the children ------------------------------------------------------------------------------------------------- */

static bool job_start_err(struct job *j, char *const argv[], bool with_stderr);
static bool job_start(struct job *j, char *const argv[]) { return job_start_err(j, argv, false); }

static bool job_start_err(struct job *j, char *const argv[], bool with_stderr)
{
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
		int nul = with_stderr ? p[1] : open("/dev/null", O_WRONLY);
		if (nul >= 0)
			dup2(nul, 2);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(p[1]);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	*j = (struct job){ .pid = pid, .fd = p[0] };
	return true;
}

/* 0 it still runs, 1 it ended well and j->buf has what it wrote (a 0 after it), -1 it ended badly. The caller frees j->buf. */
static int job_read(struct job *j)
{
	for (;;) {
		if (j->len + 65537 > j->cap) {
			size_t cap = j->cap ? j->cap * 2 : 1 << 18;
			char *b = realloc(j->buf, cap);
			if (!b)
				break;
			j->buf = b;
			j->cap = cap;
		}
		ssize_t k = read(j->fd, j->buf + j->len, j->cap - j->len - 1);
		if (k > 0) {
			j->len += (size_t)k;
		} else if (k < 0 && (errno == EAGAIN || errno == EINTR)) {
			return 0;
		} else {
			break;
		}
	}
	close(j->fd);
	int st = 0;
	pid_t r = waitpid(j->pid, &st, 0);
	j->pid = 0;
	if (j->buf)
		j->buf[j->len] = 0;
	return r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 && j->buf ? 1 : -1;
}

static void job_kill(struct job *j)
{
	if (j->pid) {
		kill(j->pid, SIGKILL);
		waitpid(j->pid, NULL, 0);
		close(j->fd);
	}
	free(j->buf);
	*j = (struct job){ 0 };
}

static bool ppm_read(const char *b, size_t len, struct pic *out)
{
	int w, h, max, at = 0;
	if (len < 12 || sscanf(b, "P6 %d %d %d%n", &w, &h, &max, &at) != 3 || max != 255 || w < 1 || h < 1 || w > MAX_PX + 8 || h > MAX_PX + 8)
		return false;
	at++;
	size_t count = (size_t)w * (size_t)h;
	if (len < (size_t)at + count * 3)
		return false;
	uint32_t *px = malloc(count * 4);
	if (!px)
		return false;
	const uint8_t *s = (const uint8_t *)b + at;
	for (size_t i = 0; i < count; i++, s += 3)
		px[i] = 0xff000000u | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
	drop_pic(out);
	*out = (struct pic){ px, w, h };
	return true;
}

/* ---- the document ------------------------------------------------------------------------------------------------- */

static void doc_close(struct app *a)
{
	for (int i = 0; i < NJOBS; i++)
		job_kill(&a->job[i]);
	job_kill(&a->txt);
	job_kill(&a->lnk);
	free(a->link);
	free(a->raw);
	a->link = NULL;
	a->raw = NULL;
	a->nlinks = 0;
	a->link_down = -1;
	a->sel = false;
	for (int i = 0; i < a->n; i++) {
		drop_pic(&a->pg[i].full);
		drop_pic(&a->pg[i].thumb);
	}
	free(a->pg);
	free(a->word);
	free(a->folded);
	free(a->hit);
	a->pg = NULL;
	a->word = NULL;
	a->folded = NULL;
	a->hit = NULL;
	a->n = a->nwords = a->nhits = a->words_state = a->th_top = 0;
	a->query[0] = a->asked[0] = a->error[0] = 0;
	a->typing = false;
	a->sx = a->sy = 0.0;
}

static void card_password(struct app *a);

/* argv = head..., the password's two words when there is one, tail... */
static void tool_argv(const struct app *a, char **argv, char *const head[], char *const tail[])
{
	int n = 0;
	for (int i = 0; head[i]; i++)
		argv[n++] = head[i];
	if (a->pw[0]) {
		argv[n++] = (char *)a->pwflag;
		argv[n++] = (char *)a->pw;
	}
	for (int i = 0; tail[i]; i++)
		argv[n++] = tail[i];
	argv[n] = NULL;
}

static void words_start(struct app *a);

/* `secret`: the password to try, NULL for a file opened the ordinary way. */
static void doc_open(struct app *a, const char *path, const char *secret)
{
	char real[PATH_MAX];
	doc_close(a);
	a->fit = FIT_WIDTH;
	a->zoom = 0;
	a->path[0] = a->pw[0] = 0;
	if (!realpath(path, real)) {            /* (absolute: no name can look like an option to the tools) */
		snprintf(a->error, sizeof(a->error), "%s", strerror(errno));
		return;
	}
	snprintf(a->path, sizeof(a->path), "%s", real);
	struct job j = { 0 };
	int r = -1;
	bool locked = false;
	for (int try = 0; try < (secret ? 2 : 1) && r != 1; try++) {
		if (secret) {
			snprintf(a->pw, sizeof(a->pw), "%s", secret);
			strcpy(a->pwflag, try ? "-opw" : "-upw");
		}
		char *argv[12];
		tool_argv(a, argv, (char *[]){ "pdfinfo", "-f", "1", "-l", "20000", NULL }, (char *[]){ a->path, NULL });
		job_kill(&j);
		if (!job_start_err(&j, argv, true)) {
			snprintf(a->error, sizeof(a->error), "pdfinfo could not be started");
			return;
		}
		fcntl(j.fd, F_SETFL, 0);
		r = job_read(&j);
		locked = r != 1 && j.buf && strstr(j.buf, "Incorrect password");
	}
	if (locked) {
		job_kill(&j);
		a->pw[0] = 0;
		snprintf(a->locked, sizeof(a->locked), "%s", real);
		card_password(a);
		if (secret)
			snprintf(a->perr, sizeof(a->perr), "That is not the password");
		return;
	}
	const char *s = r == 1 ? strstr(j.buf, "Pages:") : NULL;
	int n = s ? atoi(s + 6) : 0;
	if (n < 1 || n > 20000 || !(a->pg = calloc((size_t)n, sizeof(*a->pg)))) {
		snprintf(a->error, sizeof(a->error), "This file cannot be opened: it is damaged or not a PDF");
		job_kill(&j);
		return;
	}
	a->n = n;
	for (int i = 0; i < n; i++) {
		a->pg[i].wpt = 595.0f;
		a->pg[i].hpt = 842.0f;
	}
	for (char *line = j.buf; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
		int p, rot;
		float w, h;
		if (sscanf(line, "Page %d size: %f x %f", &p, &w, &h) == 3 && p >= 1 && p <= n && w > 1 && h > 1) {
			a->pg[p - 1].wpt = w;
			a->pg[p - 1].hpt = h;
		} else if (sscanf(line, "Page %d rot: %d", &p, &rot) == 2 && p >= 1 && p <= n && (rot == 90 || rot == 270)) {
			float t = a->pg[p - 1].wpt;
			a->pg[p - 1].wpt = a->pg[p - 1].hpt;
			a->pg[p - 1].hpt = t;
		}
	}
	job_kill(&j);
	words_start(a);
	char *argv[16];
	tool_argv(a, argv, (char *[]){ "pdftohtml", "-xml", "-i", "-stdout", "-zoom", "1", NULL }, (char *[]){ a->path, NULL });
	job_start(&a->lnk, argv);
}

/* ---- where things are --------------------------------------------------------------------------------------------- */

static int side_w(const struct app *a) { return a->side && a->n > 0 ? SIDE_W : 0; }
static int area_w(const struct app *a) { return a->win.bw - side_w(a) - wlsbar_w(); }
static int area_h(const struct app *a) { return a->win.bh - TOP_H; }
static int page_w(const struct app *a, int i) { return LM_MAX((int)lround(a->pg[i].wpt * a->zoom), 1); }
static int page_h(const struct app *a, int i) { return LM_MAX((int)lround(a->pg[i].hpt * a->zoom), 1); }

static int page_top(const struct app *a, int i)
{
	int y = GAP;
	for (int k = 0; k < i; k++)
		y += page_h(a, k) + GAP;
	return y;
}

static int widest(const struct app *a)
{
	int w = 0;
	for (int i = 0; i < a->n; i++)
		w = LM_MAX(w, page_w(a, i));
	return w + 2 * GAP;
}

static int current_page(const struct app *a)
{
	int y = GAP, mark = (int)a->sy + area_h(a) / 3;
	for (int i = 0; i < a->n; i++) {
		y += page_h(a, i) + GAP;
		if (y > mark)
			return i;
	}
	return LM_MAX(a->n - 1, 0);
}

static void clamp_view(struct app *a)
{
	if (!a->n)
		return;
	if (a->fit != FIT_NONE) {
		int p = current_page(a);
		double zw = (area_w(a) - 2.0 * GAP) / a->pg[p].wpt, zh = (area_h(a) - 2.0 * GAP) / a->pg[p].hpt;
		double z = LM_CLAMP(a->fit == FIT_WIDTH ? zw : LM_MIN(zw, zh), ZMIN, ZMAX);
		if (fabs(z - a->zoom) > 1e-9) {
			double within = a->zoom > 0 ? (a->sy - page_top(a, p)) / page_h(a, p) : 0.0;
			bool first = a->zoom <= 0;
			a->zoom = z;
			a->sy = first ? 0 : page_top(a, p) + within * page_h(a, p);
		}
	}
	a->sy = LM_CLAMP(a->sy, 0.0, (double)LM_MAX(page_top(a, a->n) - area_h(a), 0));
	a->sx = LM_CLAMP(a->sx, 0.0, (double)LM_MAX(widest(a) - area_w(a), 0));
}

/* the left edge of page i and its top, in the window */
static int page_x(const struct app *a, int i)
{
	int room = LM_MAX(area_w(a), widest(a));
	return side_w(a) + (room - page_w(a, i)) / 2 - (int)a->sx;
}

static void go_page(struct app *a, int i)
{
	if (!a->n)
		return;
	i = LM_CLAMP(i, 0, a->n - 1);
	a->sy = page_top(a, i) - GAP;
	clamp_view(a);
	a->win.redraw = true;
}

static void zoom_to(struct app *a, double z, double at_x, double at_y)
{
	if (!a->n)
		return;
	z = LM_CLAMP(z, ZMIN, ZMAX);
	double k = z / a->zoom;
	a->sx = (a->sx + at_x) * k - at_x;
	a->sy = (a->sy + at_y) * k - at_y;
	a->zoom = z;
	a->fit = FIT_NONE;
	clamp_view(a);
	a->win.redraw = true;
}

static int thumb_h(const struct app *a, int i) { return LM_CLAMP((int)lround(TH_W * a->pg[i].hpt / a->pg[i].wpt), 20, 400); }
static int thumb_step(const struct app *a) { return (a->n ? thumb_h(a, 0) : 150) + 30; }
static struct wlsbar side_bar(const struct app *a)
{
	return (struct wlsbar){ SIDE_W - wlsbar_w(), TOP_H, wlsbar_w(), area_h(a), a->n * thumb_step(a) + 10, area_h(a), a->th_top };
}
static struct wlsbar page_bar(const struct app *a)
{
	return (struct wlsbar){ a->win.bw - wlsbar_w(), TOP_H, wlsbar_w(), area_h(a), a->n ? page_top(a, a->n) : 0, area_h(a), (int)a->sy };
}
static struct wlsbar lying_bar(const struct app *a)
{
	return (struct wlsbar){ side_w(a), a->win.bh - wlsbar_w(), area_w(a), wlsbar_w(), a->n ? widest(a) : 0, area_w(a), (int)a->sx };
}

/* ---- what is drawn next ------------------------------------------------------------------------------------------- */

static void want_size(const struct app *a, int i, int *w, int *h)
{
	double s = wlwin_scale(&a->win), pw = page_w(a, i) * s, ph = page_h(a, i) * s;
	double k = LM_MIN(1.0, MAX_PX / LM_MAX(pw, ph));
	*w = LM_MAX((int)lround(pw * k), 1);
	*h = LM_MAX((int)lround(ph * k), 1);
}

static bool in_work(const struct app *a, int page, bool thumb)
{
	for (int k = 0; k < NJOBS; k++)
		if (a->job[k].pid && a->job[k].page == page && a->job[k].thumb == thumb)
			return true;
	return false;
}

static void render_page(struct app *a, struct job *j, int i, bool thumb)
{
	int w, h;
	if (thumb) {
		w = TH_W * wlwin_scale(&a->win);
		h = thumb_h(a, i) * wlwin_scale(&a->win);
	} else {
		want_size(a, i, &w, &h);
	}
	char num[16], ws[16], hs[16];
	snprintf(num, sizeof(num), "%d", i + 1);
	snprintf(ws, sizeof(ws), "%d", w);
	snprintf(hs, sizeof(hs), "%d", h);
	char *argv[16];
	tool_argv(a, argv, (char *[]){ "pdftoppm", "-f", num, "-l", num, "-scale-to-x", ws, "-scale-to-y", hs, NULL }, (char *[]){ a->path, NULL });
	if (job_start(j, argv)) {
		j->page = i;
		j->thumb = thumb;
	} else {
		a->pg[i].bad |= thumb ? 2 : 1;
	}
}

static void schedule(struct app *a)
{
	if (!a->n)
		return;
	int first = -1, last = -1, y = GAP;
	for (int i = 0; i < a->n; i++) {
		int h = page_h(a, i);
		if (y + h > (int)a->sy && y < (int)a->sy + area_h(a)) {
			if (first < 0)
				first = i;
			last = i;
		}
		y += h + GAP;
	}
	if (first < 0)
		first = last = current_page(a);
	for (int i = 0; i < a->n; i++)
		if (i < first - 3 || i > last + 3)
			drop_pic(&a->pg[i].full);
	for (int k = 0; k < NJOBS; k++) {
		if (a->job[k].pid)
			continue;
		int pick = -1;
		bool thumb = false;
		for (int i = first; i <= LM_MIN(last + 1, a->n - 1) && pick < 0; i++) {
			int w, h;
			want_size(a, i, &w, &h);
			const struct pic *p = &a->pg[i].full;
			if (!(a->pg[i].bad & 1) && !in_work(a, i, false) && (!p->px || abs(p->w - w) > 1 || abs(p->h - h) > 1))
				pick = i;
		}
		if (pick < 0 && side_w(a)) {
			int from = a->th_top / thumb_step(a), to = (a->th_top + area_h(a)) / thumb_step(a);
			for (int i = from; i <= LM_MIN(to, a->n - 1) && pick < 0; i++)
				if (!(a->pg[i].bad & 2) && !a->pg[i].thumb.px && !in_work(a, i, true)) {
					pick = i;
					thumb = true;
				}
		}
		if (pick < 0)
			return;
		render_page(a, &a->job[k], pick, thumb);
	}
}

/* ---- search ------------------------------------------------------------------------------------------------------- */

static void words_start(struct app *a)
{
	char *argv[12];
	tool_argv(a, argv, (char *[]){ "pdftotext", "-bbox", NULL }, (char *[]){ a->path, "-", NULL });
	a->words_state = job_start(&a->txt, argv) ? 1 : -1;
}

/* The XML entities of poppler's tools read. */
static size_t unescape(const char *s, size_t n, char *out)
{
	static const struct { const char *name; char c; } ent[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }, { "&#39;", '\'' }, { "&#34;", '"' } };
	size_t o = 0;
	for (size_t i = 0; i < n;) {
		if (s[i] == '&') {
			size_t e = 0, m = sizeof(ent) / sizeof(ent[0]);
			while (e < m && (n - i < strlen(ent[e].name) || memcmp(s + i, ent[e].name, strlen(ent[e].name))))
				e++;
			if (e < m) {
				out[o++] = ent[e].c;
				i += strlen(ent[e].name);
				continue;
			}
		}
		out[o++] = s[i++];
	}
	out[o] = 0;
	return o;
}

/* UTF-8 in lower case (ASCII, Latin-1 and Latin Extended-A, Greek, Cyrillic). */
static size_t fold(const char *s, size_t n, char *out)
{
	size_t o = 0;
	for (size_t i = 0; i < n;) {
		uint8_t c = (uint8_t)s[i];
		if (c < 0x80) {
			out[o++] = c >= 'A' && c <= 'Z' ? (char)(c + 32) : (char)c;
			i++;
		} else if (c >= 0xc2 && c <= 0xdf && i + 1 < n) {
			uint32_t u = (uint32_t)(c & 0x1f) << 6 | ((uint8_t)s[i + 1] & 0x3f);
			if ((u >= 0xc0 && u <= 0xde && u != 0xd7) || (u >= 0x391 && u <= 0x3a9) || (u >= 0x410 && u <= 0x42f))
				u += 32;
			else if (u >= 0x400 && u <= 0x40f)
				u += 80;
			else if ((u >= 0x100 && u <= 0x137 && !(u & 1)) || (u >= 0x14a && u <= 0x177 && !(u & 1)) || (((u >= 0x139 && u <= 0x148) || (u >= 0x179 && u <= 0x17e)) && (u & 1)))
				u++;
			out[o++] = (char)(0xc0 | u >> 6);
			out[o++] = (char)(0x80 | (u & 0x3f));
			i += 2;
		} else {
			out[o++] = (char)c;
			i++;
		}
	}
	out[o] = 0;
	return o;
}

static void words_parse(struct app *a, const char *xml, size_t len)
{
	a->folded = malloc(len + 1);
	a->raw = malloc(len + 1);
	if (!a->folded || !a->raw)
		return;
	int page = -1, cap = 0;
	size_t fo = 0, ro = 0;
	for (const char *s = xml; (s = strchr(s, '<')); s++) {
		if (!strncmp(s, "<page ", 6)) {
			page++;
		} else if (!strncmp(s, "<word ", 6) && page >= 0 && page < a->n) {
			struct word w = { .page = page };
			int at = 0;
			if (sscanf(s, "<word xMin=\"%f\" yMin=\"%f\" xMax=\"%f\" yMax=\"%f\">%n", &w.x0, &w.y0, &w.x1, &w.y1, &at) != 4 || !at)
				continue;
			const char *end = strstr(s + at, "</word>");
			if (!end)
				break;
			if (a->nwords == cap) {
				cap = cap ? cap * 2 : 1024;
				struct word *nw = realloc(a->word, (size_t)cap * sizeof(*nw));
				if (!nw)
					return;
				a->word = nw;
			}
			w.raw = ro;
			w.rlen = unescape(s + at, (size_t)(end - s - at), a->raw + ro);
			ro += w.rlen + 1;
			w.text = fo;
			w.tlen = fold(a->raw + w.raw, w.rlen, a->folded + fo);
			fo += w.tlen + 1;               /* (the tags round a word are longer than this: it fits) */
			a->word[a->nwords++] = w;
			s = end;
		}
	}
}

static void show_hit(struct app *a)
{
	if (a->nhits) {
		const struct word *w = &a->word[a->hit[a->at_hit].first];
		double top = page_top(a, w->page) + w->y0 * a->zoom;
		if (top < a->sy + 20 || top > a->sy + area_h(a) - 40)
			a->sy = top - area_h(a) / 3.0;
		clamp_view(a);
	}
	a->win.redraw = true;
}

static void find(struct app *a)
{
	free(a->hit);
	a->hit = NULL;
	a->nhits = a->at_hit = 0;
	snprintf(a->asked, sizeof(a->asked), "%s", a->query);
	a->win.redraw = true;
	if (!a->query[0] || !a->n)
		return;
	if (a->words_state != 2)
		return;                         /* (asked again when the words are there) */
	char q[sizeof(a->query)];
	size_t qn = fold(a->query, strlen(a->query), q);
	int cap = 0, here = current_page(a), from = -1;
	for (int i = 0; i < a->nwords;) {
		/* the text from word i on, its words joined by single blanks, as far as the query can reach */
		char line[512];
		size_t ln = 0;
		int ends[64], k = 0;
		for (int e = i; e < a->nwords && k < 64 && a->word[e].page == a->word[i].page; e++) {
			const struct word *w = &a->word[e];
			if (ln + w->tlen + 2 > sizeof(line))
				break;
			if (e > i)
				line[ln++] = ' ';
			memcpy(line + ln, a->folded + w->text, w->tlen);
			ln += w->tlen;
			ends[k++] = (int)ln;
			if (ln >= a->word[i].tlen + qn)
				break;
		}
		if (!k) {
			i++;
			continue;
		}
		line[ln] = 0;
		const char *m = strstr(line, q);
		if (m && m < line + ends[0]) {          /* it begins in word i */
			int last = 0;
			while (last < k - 1 && (size_t)ends[last] < (size_t)(m - line) + qn)
				last++;
			if (a->nhits == cap) {
				cap = cap ? cap * 2 : 64;
				struct hit *nh = realloc(a->hit, (size_t)cap * sizeof(*nh));
				if (!nh)
					break;
				a->hit = nh;
			}
			if (from < 0 && a->word[i].page >= here)
				from = a->nhits;
			a->hit[a->nhits++] = (struct hit){ i, i + last };
			i += last + 1;
		} else {
			i++;
		}
	}
	a->at_hit = LM_MAX(from, 0);
	show_hit(a);
}

/* ---- marking text ------------------------------------------------------------------------------------------------- */

static int chars_of(const struct app *a, int k)
{
	int n = 0;
	for (size_t i = 0; i < a->word[k].rlen; i++)
		n += ((uint8_t)a->raw[a->word[k].raw + i] & 0xc0) != 0x80;
	return n;
}

static size_t byte_of(const struct app *a, int k, int ch)
{
	const struct word *w = &a->word[k];
	size_t i = 0;
	for (; i < w->rlen; i++)
		if (((uint8_t)a->raw[w->raw + i] & 0xc0) != 0x80 && ch-- <= 0)
			break;
	return i;
}

/* The page under the window point (x, y) - the nearest one in height - and the point in that page's points. */
static int page_at(const struct app *a, double x, double y, double *ptx, double *pty)
{
	int top = TOP_H + GAP - (int)a->sy, i = 0;
	for (; i < a->n - 1; i++) {
		int h = page_h(a, i);
		if (y < top + h + GAP / 2)
			break;
		top += h + GAP;
	}
	*ptx = (x - page_x(a, i)) / a->zoom;
	*pty = (y - top) / a->zoom;
	return i;
}

/* The place in the text nearest to the window point; false when the page has no words. `off`: how far it is, in points. */
static bool spot_at(const struct app *a, double x, double y, struct spot *out, double *off)
{
	if (a->words_state != 2 || !a->n)
		return false;
	double px, py, best = 1e18;
	int page = page_at(a, x, y, &px, &py), found = -1;
	for (int k = 0; k < a->nwords; k++) {
		const struct word *w = &a->word[k];
		if (w->page != page)
			continue;
		double dx = LM_MAX(LM_MAX(w->x0 - px, px - w->x1), 0.0), dy = LM_MAX(LM_MAX(w->y0 - py, py - w->y1), 0.0);
		double d = dx + 6.0 * dy;
		if (d < best) {
			best = d;
			found = k;
			*off = LM_MAX(dx, dy);
		}
	}
	if (found < 0)
		return false;
	const struct word *w = &a->word[found];
	int n = chars_of(a, found);
	out->word = found;
	out->ch = w->x1 > w->x0 ? LM_CLAMP((int)lround((px - w->x0) / (w->x1 - w->x0) * n), 0, n) : 0;
	return true;
}

static void sel_ends(const struct app *a, struct spot *from, struct spot *to)
{
	bool fwd = a->sel_a.word < a->sel_b.word || (a->sel_a.word == a->sel_b.word && a->sel_a.ch <= a->sel_b.ch);
	*from = fwd ? a->sel_a : a->sel_b;
	*to = fwd ? a->sel_b : a->sel_a;
}

static void toast(struct app *a, const char *fmt, const char *what);

static void copy_marked(struct app *a)
{
	if (!a->sel)
		return;
	struct spot from, to;
	sel_ends(a, &from, &to);
	size_t cap = 1;
	for (int k = from.word; k <= to.word; k++)
		cap += a->word[k].rlen + 2;
	char *out = malloc(cap);
	if (!out)
		return;
	size_t o = 0;
	for (int k = from.word; k <= to.word; k++) {
		const struct word *w = &a->word[k];
		if (k > from.word) {
			const struct word *b = w - 1;
			out[o++] = w->page != b->page || w->y0 > (b->y0 + b->y1) / 2 || w->y1 < (b->y0 + b->y1) / 2 ? '\n' : ' ';
		}
		size_t lo = k == from.word ? byte_of(a, k, from.ch) : 0, hi = k == to.word ? byte_of(a, k, to.ch) : w->rlen;
		if (hi > lo) {
			memcpy(out + o, a->raw + w->raw + lo, hi - lo);
			o += hi - lo;
		}
	}
	out[o] = 0;
	if (o) {
		wlclip_copy(&a->clip, out);
		toast(a, "Copied%s", "");
	}
	free(out);
}

/* ---- links -------------------------------------------------------------------------------------------------------- */

static int utf8_len(const char *s, const char *end)
{
	int n = 0;
	for (; s < end; s++)
		n += ((uint8_t)*s & 0xc0) != 0x80;
	return n;
}

/* How many characters of the text between s and end show (tags do not). */
static int shown(const char *s, const char *end)
{
	int n = 0;
	while (s < end) {
		if (*s == '<') {
			const char *gt = memchr(s, '>', (size_t)(end - s));
			s = gt ? gt + 1 : end;
		} else if (*s == '&') {
			const char *sc = memchr(s, ';', (size_t)(end - s));
			s = sc && sc - s < 8 ? sc + 1 : s + 1;
			n++;
		} else {
			const char *e = s;
			while (e < end && *e != '<' && *e != '&')
				e++;
			n += utf8_len(s, e);
			s = e;
		}
	}
	return n;
}

/* pdftohtml says which run of a line of text is a link; where in the line it lies is worked out from the number of characters before it. */
static void links_parse(struct app *a, const char *xml)
{
	int page = -1, cap = 0;
	for (const char *s = xml; (s = strchr(s, '<')); s++) {
		if (!strncmp(s, "<page number=\"", 14)) {
			page = atoi(s + 14) - 1;
			continue;
		}
		int top, left, width, height, at = 0;
		if (strncmp(s, "<text ", 6) || page < 0 || page >= a->n ||
		    sscanf(s, "<text top=\"%d\" left=\"%d\" width=\"%d\" height=\"%d\"%n", &top, &left, &width, &height, &at) != 4 || !at)
			continue;
		const char *body = strchr(s + at, '>'), *end = body ? strstr(body, "</text>") : NULL;
		if (!end)
			break;
		body++;
		int total = LM_MAX(shown(body, end), 1);
		for (const char *h = body; (h = strstr(h, "<a href=\"")) && h < end;) {
			const char *url = h + 9, *q = strchr(url, '"'), *close = q ? strstr(q, "</a>") : NULL;
			if (!close || close > end)
				break;
			struct link l = { .page = page, .to = -1 };
			char raw[512];
			if ((size_t)(q - url) < sizeof(raw)) {
				unescape(url, (size_t)(q - url), raw);
				const char *hash = strrchr(raw, '#');
				if (!strncasecmp(raw, "http://", 7) || !strncasecmp(raw, "https://", 8) || !strncasecmp(raw, "mailto:", 7))
					snprintf(l.url, sizeof(l.url), "%s", raw);
				else if (hash && !strchr(raw, ':') && hash - raw > 5 && !strncmp(hash - 5, ".html", 5) && atoi(hash + 1) >= 1 && atoi(hash + 1) <= a->n)
					l.to = atoi(hash + 1) - 1;
			}
			if (l.url[0] || l.to >= 0) {
				l.x0 = (float)left + (float)width * (float)shown(body, h) / (float)total;
				l.x1 = (float)left + (float)width * (float)shown(body, close) / (float)total;
				l.y0 = (float)top;
				l.y1 = (float)(top + height);
				if (a->nlinks == cap) {
					cap = cap ? cap * 2 : 64;
					struct link *nl = realloc(a->link, (size_t)cap * sizeof(*nl));
					if (!nl)
						return;
					a->link = nl;
				}
				a->link[a->nlinks++] = l;
			}
			h = close + 4;
		}
		s = end;
	}
}

static int link_at(const struct app *a, double x, double y)
{
	if (!a->n || a->card || y < TOP_H || x < side_w(a) || x >= side_w(a) + area_w(a))
		return -1;
	double px, py;
	int page = page_at(a, x, y, &px, &py);
	for (int i = 0; i < a->nlinks; i++) {
		const struct link *l = &a->link[i];
		if (l->page == page && px >= l->x0 - 1 && px <= l->x1 + 1 && py >= l->y0 - 1 && py <= l->y1 + 1)
			return i;
	}
	return -1;
}

static void follow(struct app *a, const struct link *l)
{
	if (l->to >= 0) {
		go_page(a, l->to);
		return;
	}
	const char *own = getenv("MELLAGUI_PDF_XDG_OPEN");
	char *prog = own && *own ? (char *)own : "xdg-open";
	pid_t pid = fork();                     /* twice: the browser is nobody's child here */
	if (pid == 0) {
		if (fork() == 0) {
			setsid();
			execlp(prog, prog, l->url, (char *)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

/* ---- a few words at the bottom of the window ----------------------------------------------------------------------- */

static double now_s(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static void toast(struct app *a, const char *fmt, const char *what)
{
	snprintf(a->toast, sizeof(a->toast), fmt, what);
	a->toast_until = now_s() + 3.5;
	a->win.redraw = true;
}

static void paint_note(struct app *a)
{
	char t[540] = "";
	int l = a->inside && !a->drag ? link_at(a, a->px, a->py) : -1;
	if (l >= 0 && a->link[l].to >= 0)
		snprintf(t, sizeof(t), "Page %d", a->link[l].to + 1);
	else if (l >= 0)
		snprintf(t, sizeof(t), "%s", a->link[l].url);
	else if (a->toast[0])
		snprintf(t, sizeof(t), "%s", a->toast);
	if (!t[0])
		return;
	int room = area_w(a) - 24, tw = LM_MIN(lm_font_text_width(t), room - 20);
	wlwin_round_fill(&a->win, side_w(a) + 10, a->win.bh - 36, tw + 20, 26, 9, lm_theme.bar_deep);
	wlwin_text(&a->win, side_w(a) + 20, a->win.bh - 36 + (26 - LM_FONT_H) / 2, t, 1, lm_theme.text_bright, tw + 2);
}

/* ---- printing ----------------------------------------------------------------------------------------------------- */

static void print_open(struct app *a)
{
	if (!a->n)
		return;
	if (a->lp.pid) {
		toast(a, "Still sending the last one%s", "");
		return;
	}
	a->card = CARD_PRINT;
	a->typing = false;
	a->c_down = -1;
	a->nprinters = a->pr = a->pr_top = a->which = 0;
	a->pr_drag = false;
	a->copies = 1;
	a->range[0] = 0;
	snprintf(a->perr, sizeof(a->perr), "Looking for printers...");
	const char *own = getenv("MELLAGUI_PDF_LPSTAT");
	char *argv[] = { "sh", "-c", "LC_ALL=C; export LC_ALL; \"$0\" -d; \"$0\" -e", own && *own ? (char *)own : "lpstat", NULL };
	job_kill(&a->lpstat);
	job_start(&a->lpstat, argv);
	a->win.redraw = true;
}

static void printers_read(struct app *a, char *out)
{
	static const char def[] = "system default destination: ";
	char preferred[128] = "";
	for (char *line = strtok(out, "\n"); line; line = strtok(NULL, "\n")) {
		if (!strncmp(line, def, sizeof(def) - 1))
			snprintf(preferred, sizeof(preferred), "%s", line + sizeof(def) - 1);
		else if (!strchr(line, ' ') && line[0] != '-' && strlen(line) < 128 && a->nprinters < MAX_PRINTERS)
			strcpy(a->printer[a->nprinters++], line);
	}
	for (int i = 0; i < a->nprinters; i++)
		if (!strcmp(a->printer[i], preferred))
			a->pr = i;
}

static void print_send(struct app *a)
{
	if (!a->nprinters)
		return;
	char range[96] = "";
	if (a->which == 1) {
		snprintf(range, sizeof(range), "%d", current_page(a) + 1);
	} else if (a->which == 2) {
		size_t o = 0;
		for (const char *s = a->range; *s; s++)
			if (*s != ' ')
				range[o++] = *s;
		range[o] = 0;
		if (!o || range[strspn(range, "0123456789,-")] || range[0] < '1' || range[0] > '9') {
			snprintf(a->perr, sizeof(a->perr), "Write the pages like 1-3,5");
			return;
		}
	}
	const char *own = getenv("MELLAGUI_PDF_LP");
	char copies[8];
	snprintf(copies, sizeof(copies), "%d", a->copies);
	char *argv[24];
	int n = 0;
	argv[n++] = "sh";
	argv[n++] = "-c";
	if (a->pw[0]) {         /* CUPS cannot read a locked file: it gets an open copy, gone as soon as lp has taken it */
		argv[n++] = "f=$1 w=$2 p=$3; shift 3; d=$(mktemp -d \"${XDG_RUNTIME_DIR:-/tmp}/mellagui-pdf.XXXXXX\") || exit 1; "
			    "pdftocairo -pdf \"$f\" \"$w\" \"$p\" \"$d/print.pdf\" && \"$@\" \"$d/print.pdf\"; r=$?; rm -f \"$d/print.pdf\"; rmdir \"$d\"; exit $r";
		argv[n++] = "sh";
		argv[n++] = a->pwflag;
		argv[n++] = a->pw;
		argv[n++] = a->path;
	} else {
		argv[n++] = "exec \"$@\"";
		argv[n++] = "sh";
	}
	argv[n++] = own && *own ? (char *)own : "lp";
	argv[n++] = "-d";
	argv[n++] = a->printer[a->pr];
	argv[n++] = "-n";
	argv[n++] = copies;
	if (range[0]) {
		argv[n++] = "-P";
		argv[n++] = range;
	}
	argv[n++] = "--";
	if (!a->pw[0])
		argv[n++] = a->path;
	argv[n] = NULL;
	a->card = CARD_NONE;
	if (job_start(&a->lp, argv))
		toast(a, "Sending to %s...", a->printer[a->pr]);
	else
		toast(a, "Printing could not be started%s", "");
}

/* ---- the toolbar -------------------------------------------------------------------------------------------------- */

static const char *const k_label[NBTN] = { "Open", "Pages", "<", ">", "-", "+", "Width", "Page", "Print" };
static const int k_bx[NBTN] = { 8, 66, 134, 246, 286, 372, 406, 468, 522 };
static const int k_bw[NBTN] = { 54, 58, 28, 28, 28, 28, 58, 50, 50 };
#define FIND_X 580

static int btn_at(double x, double y)
{
	if (y < 6 || y >= TOP_H - 6)
		return -1;
	for (int i = 0; i < NBTN; i++)
		if (x >= k_bx[i] && x < k_bx[i] + k_bw[i])
			return i;
	return -1;
}

static void card_open(struct app *a);

static void press_btn(struct app *a, int b)
{
	switch (b) {
	case B_OPEN: card_open(a); break;
	case B_PRINT: print_open(a); break;
	case B_SIDE: a->side = !a->side; clamp_view(a); break;
	case B_PREV: go_page(a, current_page(a) - 1); break;
	case B_NEXT: go_page(a, current_page(a) + 1); break;
	case B_OUT: zoom_to(a, a->zoom / 1.2, area_w(a) / 2.0, area_h(a) / 2.0); break;
	case B_IN: zoom_to(a, a->zoom * 1.2, area_w(a) / 2.0, area_h(a) / 2.0); break;
	case B_WIDTH: a->fit = FIT_WIDTH; clamp_view(a); break;
	case B_PAGE:
		a->fit = FIT_PAGE;
		clamp_view(a);
		go_page(a, current_page(a));
		break;
	}
	a->win.redraw = true;
}

static void paint_top(struct app *a)
{
	struct wlwin *w = &a->win;
	wlwin_fill(w, 0, 0, w->bw, TOP_H, lm_theme.bar_deep);
	for (int i = 0; i < NBTN; i++) {
		bool on = (i == B_SIDE && a->side) || (i == B_WIDTH && a->fit == FIT_WIDTH) || (i == B_PAGE && a->fit == FIT_PAGE);
		wlwin_drop(w, k_bx[i], 7, k_bw[i], TOP_H - 14, lm_button_radius((TOP_H - 14) / 2), i == B_OPEN || on ? lm_theme.btn_blue : lm_theme.btn_grey);
		int tw = lm_font_text_width(k_label[i]);
		wlwin_text(w, k_bx[i] + (k_bw[i] - tw) / 2, (TOP_H - LM_FONT_H) / 2, k_label[i], 1, lm_theme.text_bright, k_bw[i]);
	}
	char s[64];
	if (a->n) {
		snprintf(s, sizeof(s), "%d / %d", current_page(a) + 1, a->n);
		int tw = lm_font_text_width(s);
		wlwin_text(w, 204 - tw / 2, (TOP_H - LM_FONT_H) / 2, s, 1, lm_theme.bar_text, 82);
		snprintf(s, sizeof(s), "%d%%", (int)lround(a->zoom * 100));
		tw = lm_font_text_width(s);
		wlwin_text(w, 343 - tw / 2, (TOP_H - LM_FONT_H) / 2, s, 1, lm_theme.bar_text, 56);
	}
	int fw = LM_MIN(260, w->bw - FIND_X - 8);
	if (fw < 60)
		return;
	wlwin_round_fill(w, FIND_X, 6, fw, TOP_H - 12, 8, lm_theme.field);
	char note[48] = "";
	if (a->query[0] && !strcmp(a->query, a->asked)) {
		if (a->words_state == 1)
			snprintf(note, sizeof(note), "...");
		else if (a->nhits)
			snprintf(note, sizeof(note), "%d/%d", a->at_hit + 1, a->nhits);
		else
			snprintf(note, sizeof(note), "none");
	}
	int nw = note[0] ? lm_font_text_width(note) + 8 : 0;
	if (a->typing || a->query[0])
		wltext_paint(w, FIND_X + 9, (TOP_H - LM_FONT_H) / 2, fw - 18 - nw, a->query, a->typing, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
	else
		wlwin_text(w, FIND_X + 9, (TOP_H - LM_FONT_H) / 2, "Search  Ctrl+F", 1, lm_theme.text_dim, fw - 18);
	if (nw)
		wlwin_text(w, FIND_X + fw - nw, (TOP_H - LM_FONT_H) / 2, note, 1, lm_theme.text_dim, nw);
}

/* ---- the Open card ------------------------------------------------------------------------------------------------ */

static int card_rows(const struct app *a) { return wlpicker_fit(a->win.bh, 170); }

static void card_rect(const struct app *a, struct wlcard *c)
{
	int rows = card_rows(a);
	c->w = LM_MIN(560, a->win.bw - 16);
	c->h = LM_MIN(rows ? 170 + rows * WLPICKER_ROW_H : 150, a->win.bh - 16);
	wlcard_center(&a->win, c);
}

static int card_field_y(const struct wlcard *c) { return c->y + 42 + LM_FONT_H + 8; }
static int card_list_y(const struct wlcard *c) { return card_field_y(c) + 30; }

static void card_base(const struct app *a, char *base, size_t n)
{
	const char *slash = a->path[0] ? strrchr(a->path, '/') : NULL, *home = getenv("HOME");
	if (slash)
		snprintf(base, n, "%.*s", (int)(slash - a->path + 1), a->path);
	else
		snprintf(base, n, "%s/", home && *home ? home : "");
}

static bool card_want(const char *name)
{
	size_t n = strlen(name);
	return n > 4 && !strcasecmp(name + n - 4, ".pdf");
}

static void card_open(struct app *a)
{
	a->card = CARD_OPEN;
	a->typing = false;
	card_base(a, a->pbuf, sizeof(a->pbuf));
	a->perr[0] = 0;
	a->c_down = -1;
	wlpicker_reset(&a->pk);
	wltext_end(a->pbuf);
	a->win.redraw = true;
}

static void card_accept(struct app *a)
{
	char base[PATH_MAX], path[PATH_MAX];
	card_base(a, base, sizeof(base));
	lm_resolve_path(base, a->pbuf, path, sizeof(path));
	struct stat st;
	a->win.redraw = true;
	if (!a->pbuf[0] || stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
		snprintf(a->perr, sizeof(a->perr), "Pick a PDF file");
		return;
	}
	a->card = CARD_NONE;
	doc_open(a, path, NULL);
}

static void card_key(struct app *a, uint32_t ks)
{
	char base[PATH_MAX];
	card_base(a, base, sizeof(base));
	int rows = card_rows(a);
	if (ks == LM_KS_Escape) {
		a->card = CARD_NONE;
	} else if (rows && (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down ||
			    ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->pk.sel >= 0))) {
		if (wlpicker_key(&a->pk, base, a->pbuf, sizeof(a->pbuf), rows, ks) == WLPICKER_OPEN)
			card_accept(a);
	} else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
		card_accept(a);
	} else if (ks == LM_KS_Tab) {
		char list[512];
		int n = lm_complete_path(base, a->pbuf, sizeof(a->pbuf), true, list, sizeof(list));
		snprintf(a->perr, sizeof(a->perr), "%s", n > 1 ? list : "");
		wltext_end(a->pbuf);
		wlpicker_typed(&a->pk);
	} else if (wltext_edit(&a->clip, a->pbuf, sizeof(a->pbuf), ks, a->win.mods)) {
		a->perr[0] = 0;
		wlpicker_typed(&a->pk);
	}
	a->win.redraw = true;
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
	struct wlcard c;
	card_rect(a, &c);
	char base[PATH_MAX];
	card_base(a, base, sizeof(base));
	int rows = card_rows(a), fx = c.x + WLCARD_PAD, fw = c.w - 2 * WLCARD_PAD, ly = card_list_y(&c);
	a->win.redraw = true;
	if (op == LM_WL_POINTER_EVT_MOTION) {
		if (!wlcard_drag_motion(&a->win, &c, a->px, a->py) && rows)
			wlpicker_motion(&a->pk, base, a->pbuf, ly, rows, a->py);
		return;
	}
	if (op == LM_WL_POINTER_EVT_AXIS) {
		if (rows && args[1].u == 0)
			wlpicker_wheel(&a->pk, args[2].f > 0 ? 1 : -1);
		return;
	}
	if (op != LM_WL_POINTER_EVT_BUTTON)
		return;
	int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
	if (args[3].u != 1) {
		wlcard_drag_release(&a->win);
		wlpicker_release(&a->pk);
		int was = a->c_down;
		a->c_down = -1;
		if (was >= 0 && was == k) {
			if (k == 0)
				a->card = CARD_NONE;
			else
				card_accept(a);
		}
		return;
	}
	if (args[2].u != 272)
		return;
	if (k >= 0) {
		a->c_down = k;
	} else if (wlcard_drag_press(&a->win, &c, a->px, a->py)) {
		return;
	} else if (!wlcard_has(&c, (int)a->px, (int)a->py)) {
		a->card = CARD_NONE;
	} else if (a->py >= card_field_y(&c) && a->py < card_field_y(&c) + 26) {
		wltext_click(a->pbuf, (int)a->px - (c.x + WLCARD_PAD + 8), (a->win.mods & LM_MOD_SHIFT) != 0);
	} else if (rows) {
		if (wlpicker_press(&a->pk, base, a->pbuf, sizeof(a->pbuf), fx, ly, fw, rows, a->px, a->py, args[1].u, (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
			card_accept(a);
	}
}

static void paint_card(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	card_rect(a, &c);
	wlcard_frame(w, &c, c.w, c.h, "Open a PDF", lm_theme.accent, lm_theme.card, lm_theme.text_bright);
	wlwin_text(w, c.x + WLCARD_PAD, c.y + 42, "Pick a file below, or type a path (Tab completes)", 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
	int fy = card_field_y(&c), rows = card_rows(a);
	wlwin_round_fill(w, c.x + WLCARD_PAD, fy, c.w - 2 * WLCARD_PAD, 26, 8, lm_theme.field);
	wltext_paint(w, c.x + WLCARD_PAD + 8, fy + 5, c.w - 2 * WLCARD_PAD - 16, a->pbuf, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
	char base[PATH_MAX];
	card_base(a, base, sizeof(base));
	if (rows)
		wlpicker_paint(w, &a->pk, base, a->pbuf, c.x + WLCARD_PAD, card_list_y(&c), c.w - 2 * WLCARD_PAD, rows, a->px, a->py, a->inside);
	if (a->perr[0])
		wlwin_text(w, c.x + WLCARD_PAD, c.y + c.h - WLCARD_PAD - WLCARD_BTN_H - 22, a->perr, 1, lm_theme.error, c.w - 2 * WLCARD_PAD);
	const char *labels[2] = { "Cancel", "Open" };
	const uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_blue };
	for (int i = 0; i < 2; i++) {
		int x = c.x + c.w - WLCARD_PAD - (2 - i) * WLCARD_BTN_W - (1 - i) * 10, y = c.y + c.h - WLCARD_PAD - WLCARD_BTN_H;
		wlwin_drop(w, x, y, WLCARD_BTN_W, WLCARD_BTN_H, lm_button_radius(WLCARD_BTN_H / 2), cols[i]);
		wlwin_text(w, x + (WLCARD_BTN_W - lm_font_text_width(labels[i])) / 2, y + (WLCARD_BTN_H - LM_FONT_H) / 2, labels[i], 1, lm_theme.text_bright, WLCARD_BTN_W);
	}
}

/* ---- the password card and the print card ------------------------------------------------------------------------- */

#define PR_ROWS 5
#define PR_ROW_H 26

static void card_password(struct app *a)
{
	a->card = CARD_PASSWORD;
	a->typing = false;
	a->c_down = -1;
	a->secret[0] = a->perr[0] = 0;
	wltext_end(a->secret);
	a->win.redraw = true;
}

static void small_rect(const struct app *a, struct wlcard *c)
{
	c->w = LM_MIN(400, a->win.bw - 16);
	c->h = a->card == CARD_PASSWORD ? 190 : 410;
	wlcard_center(&a->win, c);
}

static struct wlsbar printers_bar(const struct app *a, const struct wlcard *c)
{
	return (struct wlsbar){ c->x + c->w - WLCARD_PAD - wlsbar_w(), c->y + 66, wlsbar_w(), PR_ROWS * PR_ROW_H, a->nprinters, PR_ROWS, a->pr_top };
}

static void small_accept(struct app *a)
{
	if (a->card == CARD_PASSWORD) {
		char secret[128], path[PATH_MAX];
		snprintf(secret, sizeof(secret), "%s", a->secret);
		snprintf(path, sizeof(path), "%s", a->locked);
		if (!secret[0]) {
			snprintf(a->perr, sizeof(a->perr), "Type the password");
			return;
		}
		a->card = CARD_NONE;
		doc_open(a, path, secret);              /* (a wrong one opens the card again) */
		memset(a->secret, 0, sizeof(a->secret));
		memset(secret, 0, sizeof(secret));
	} else {
		print_send(a);
	}
}

static void small_cancel(struct app *a)
{
	if (a->card == CARD_PASSWORD) {
		memset(a->secret, 0, sizeof(a->secret));
		snprintf(a->error, sizeof(a->error), "This PDF is locked with a password");
	}
	a->card = CARD_NONE;
}

static void small_key(struct app *a, uint32_t ks)
{
	a->win.redraw = true;
	if (ks == LM_KS_Escape) {
		small_cancel(a);
	} else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
		small_accept(a);
	} else if (a->card == CARD_PASSWORD) {
		if (wltext_edit(&a->clip, a->secret, sizeof(a->secret), ks, a->win.mods))
			a->perr[0] = 0;
	} else if (a->which == 2 && wltext_edit(&a->clip, a->range, sizeof(a->range), ks, a->win.mods)) {
		a->perr[0] = 0;
	}
}

static void small_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
	struct wlcard c;
	small_rect(a, &c);
	struct wlsbar sb = printers_bar(a, &c);
	bool print = a->card == CARD_PRINT;
	a->win.redraw = true;
	if (op == LM_WL_POINTER_EVT_MOTION) {
		if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
			return;
		if (a->pr_drag)
			a->pr_top = wlsbar_drag(&sb, a->py, a->pr_grab);
		return;
	}
	if (op == LM_WL_POINTER_EVT_AXIS) {
		if (print && args[1].u == 0)
			a->pr_top = LM_CLAMP(a->pr_top + (args[2].f > 0 ? 1 : -1), 0, LM_MAX(a->nprinters - PR_ROWS, 0));
		return;
	}
	if (op != LM_WL_POINTER_EVT_BUTTON)
		return;
	int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
	if (args[3].u != 1) {
		wlcard_drag_release(&a->win);
		a->pr_drag = false;
		int was = a->c_down;
		a->c_down = -1;
		if (was >= 0 && was == k) {
			if (k == 0)
				small_cancel(a);
			else
				small_accept(a);
		}
		return;
	}
	if (args[2].u != 272)
		return;
	if (k >= 0) {
		a->c_down = k;
		return;
	}
	if (wlcard_drag_press(&a->win, &c, a->px, a->py))
		return;
	if (!wlcard_has(&c, (int)a->px, (int)a->py)) {
		small_cancel(a);
		return;
	}
	if (!print)
		return;
	int x = (int)a->px - c.x - WLCARD_PAD, y = (int)a->py - c.y, r;
	if ((r = wlsbar_press(&sb, a->px, a->py, &a->pr_top, &a->pr_grab))) {
		a->pr_drag = r == 1;
	} else if (y >= 66 && y < 66 + PR_ROWS * PR_ROW_H) {
		int i = a->pr_top + (y - 66) / PR_ROW_H;
		if (i < a->nprinters)
			a->pr = i;
	} else if (y >= 232 && y < 260 && x >= 0 && x < 3 * 122) {
		a->which = x / 122;
		a->perr[0] = 0;
	} else if (y >= 312 && y < 340) {
		if (x >= 70 && x < 98)
			a->copies = LM_MAX(a->copies - 1, 1);
		else if (x >= 140 && x < 168)
			a->copies = LM_MIN(a->copies + 1, 99);
	}
}

static void paint_small(struct app *a)
{
	struct wlwin *w = &a->win;
	struct wlcard c;
	small_rect(a, &c);
	bool print = a->card == CARD_PRINT;
	int x = c.x + WLCARD_PAD, inner = c.w - 2 * WLCARD_PAD;
	wlcard_frame(w, &c, c.w, c.h, print ? "Print" : "This PDF is locked", lm_theme.accent, lm_theme.card, lm_theme.text_bright);
	if (!print) {
		wlwin_text(w, x, c.y + 46, "Type the password of the file", 1, lm_theme.text_dim, inner);
		wlwin_round_fill(w, x, c.y + 74, inner, 28, 8, lm_theme.field);
		wltext_paint_secret(w, x + 8, c.y + 74 + (28 - LM_FONT_H) / 2, inner - 16, a->secret, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
		if (a->perr[0])
			wlwin_text(w, x, c.y + 112, a->perr, 1, lm_theme.error, inner);
	} else {
		wlwin_text(w, x, c.y + 42, "Printer", 1, lm_theme.text_dim, inner);
		struct wlsbar sb = printers_bar(a, &c);
		wlwin_round_fill(w, x, c.y + 64, inner, PR_ROWS * PR_ROW_H + 4, 8, lm_theme.field);
		for (int i = a->pr_top; i < a->nprinters && i < a->pr_top + PR_ROWS; i++) {
			int ry = c.y + 66 + (i - a->pr_top) * PR_ROW_H, rw = inner - 4 - (wlsbar_on(&sb) ? wlsbar_w() : 0);
			if (i == a->pr)
				wlwin_round_fill(w, x + 2, ry, rw, PR_ROW_H, 7, lm_theme.btn_blue);
			wlwin_text(w, x + 12, ry + (PR_ROW_H - LM_FONT_H) / 2, a->printer[i], 1, lm_theme.text_bright, rw - 16);
		}
		wlsbar_paint(w, &sb, a->pr_drag);
		wlwin_text(w, x, c.y + 209, "Pages", 1, lm_theme.text_dim, inner);
		const char *which[3] = { "All", "This page", "These:" };
		for (int i = 0; i < 3; i++) {
			wlwin_drop(w, x + i * 122, c.y + 232, 114, 28, lm_button_radius(14), i == a->which ? lm_theme.btn_blue : lm_theme.btn_grey);
			wlwin_text(w, x + i * 122 + (114 - lm_font_text_width(which[i])) / 2, c.y + 232 + (28 - LM_FONT_H) / 2, which[i], 1, lm_theme.text_bright, 112);
		}
		if (a->which == 2) {
			wlwin_round_fill(w, x, c.y + 268, inner, 28, 8, lm_theme.field);
			if (a->range[0])
				wltext_paint(w, x + 8, c.y + 268 + (28 - LM_FONT_H) / 2, inner - 16, a->range, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.accent);
			else
				wlwin_text(w, x + 8, c.y + 268 + (28 - LM_FONT_H) / 2, "1-3,5", 1, lm_theme.text_dim, inner - 16);
		}
		wlwin_text(w, x, c.y + 312 + (28 - LM_FONT_H) / 2, "Copies", 1, lm_theme.text_dim, 66);
		const char *pm[2] = { "-", "+" };
		for (int i = 0; i < 2; i++) {
			wlwin_drop(w, x + 70 + i * 70, c.y + 312, 28, 28, lm_button_radius(14), lm_theme.btn_grey);
			wlwin_text(w, x + 70 + i * 70 + (28 - lm_font_text_width(pm[i])) / 2, c.y + 312 + (28 - LM_FONT_H) / 2, pm[i], 1, lm_theme.text_bright, 28);
		}
		char num[8];
		snprintf(num, sizeof(num), "%d", a->copies);
		wlwin_text(w, x + 119 - lm_font_text_width(num) / 2, c.y + 312 + (28 - LM_FONT_H) / 2, num, 1, lm_theme.text_bright, 40);
		if (a->perr[0])
			wlwin_text(w, x + 182, c.y + 312 + (28 - LM_FONT_H) / 2, a->perr, 1, a->nprinters ? lm_theme.error : lm_theme.text_dim, inner - 182);
	}
	const char *labels[2] = { "Cancel", print ? "Print" : "Open" };
	const uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_blue };
	for (int i = 0; i < 2; i++) {
		int bx = c.x + c.w - WLCARD_PAD - (2 - i) * WLCARD_BTN_W - (1 - i) * 10, by = c.y + c.h - WLCARD_PAD - WLCARD_BTN_H;
		wlwin_drop(w, bx, by, WLCARD_BTN_W, WLCARD_BTN_H, lm_button_radius(WLCARD_BTN_H / 2), cols[i]);
		wlwin_text(w, bx + (WLCARD_BTN_W - lm_font_text_width(labels[i])) / 2, by + (WLCARD_BTN_H - LM_FONT_H) / 2, labels[i], 1, lm_theme.text_bright, WLCARD_BTN_W);
	}
}

/* ---- the picture -------------------------------------------------------------------------------------------------- */

static void put_pic(struct wlwin *w, const struct pic *p, int x, int y, int lw, int lh, int cx, int cy, int cw, int ch)
{
	int s = wlwin_scale(w);
	if (abs(p->w - lw * s) <= s + 1 && abs(p->h - lh * s) <= s + 1)
		wlwin_blit_px(w, x, y, p->px, p->w, p->h, p->w, cx, cy, cw, ch);
	else
		wlwin_blit(w, x, y, lw, lh, p->px, p->w, p->h, p->w);
}

static void paint(struct wlwin *w)
{
	struct app *a = w->data;
	clamp_view(a);
	wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.card);
	int left = side_w(a);
	int y = TOP_H + GAP - (int)a->sy;
	for (int i = 0; i < a->n; i++) {
		int pw = page_w(a, i), ph = page_h(a, i), x = page_x(a, i);
		if (y + ph > TOP_H && y < w->bh) {
			wlwin_shade(w, x + 2, y + 2, pw + 1, ph + 1, 0x000000, 70);
			if (a->pg[i].full.px)
				put_pic(w, &a->pg[i].full, x, y, pw, ph, left, TOP_H, w->bw - left, area_h(a));
			else
				wlwin_fill(w, x, y, pw, ph, 0xf4f4f4);
			if (!a->pg[i].full.px && (a->pg[i].bad & 1))
				wlwin_text(w, x + 12, LM_MAX(y, TOP_H) + 12, "This page cannot be drawn", 1, 0x803030, pw - 20);
			for (int h = 0; h < a->nhits; h++)
				for (int k = a->hit[h].first; k <= a->hit[h].last; k++) {
					const struct word *wd = &a->word[k];
					if (wd->page == i)
						wlwin_shade(w, x + (int)(wd->x0 * a->zoom) - 1, y + (int)(wd->y0 * a->zoom), (int)((wd->x1 - wd->x0) * a->zoom) + 2,
							    (int)((wd->y1 - wd->y0) * a->zoom) + 1, h == a->at_hit ? 0xff7a00 : 0xffd400, h == a->at_hit ? 120 : 90);
				}
			if (a->sel) {
				struct spot from, to;
				sel_ends(a, &from, &to);
				for (int k = from.word; k <= to.word; k++) {
					const struct word *wd = &a->word[k];
					if (wd->page != i)
						continue;
					double n = LM_MAX(chars_of(a, k), 1), x0 = wd->x0, x1 = wd->x1;
					if (k == to.word)
						x1 = wd->x0 + (wd->x1 - wd->x0) * to.ch / n;
					else if (k < to.word && wd[1].page == i && wd[1].x0 > wd->x1 && wd[1].y0 < (wd->y0 + wd->y1) / 2 && wd[1].y1 > (wd->y0 + wd->y1) / 2)
						x1 = wd[1].x0;          /* (the blank before the next word of the line) */
					if (k == from.word)
						x0 = wd->x0 + (wd->x1 - wd->x0) * from.ch / n;
					if (x1 > x0)
						wlwin_shade(w, x + (int)(x0 * a->zoom), y + (int)(wd->y0 * a->zoom), (int)lround((x1 - x0) * a->zoom), (int)((wd->y1 - wd->y0) * a->zoom) + 1, 0x2f7df6, 80);
				}
			}
		}
		y += ph + GAP;
	}
	if (!a->n) {
		const char *t = a->error[0] ? a->error : "Open a PDF with the Open button or Ctrl+O";
		int tw = lm_font_text_width(t);
		wlwin_text(w, LM_MAX((w->bw - tw) / 2, 10), w->bh / 2, t, 1, a->error[0] ? lm_theme.error : lm_theme.text_dim, w->bw - 20);
	}
	if (left) {
		wlwin_fill(w, 0, TOP_H, left, area_h(a), lm_theme.bar_deep);
		int cur = current_page(a), step = thumb_step(a);
		for (int i = a->th_top / step; i < a->n; i++) {
			int ty = TOP_H + 10 + i * step - a->th_top, th = thumb_h(a, i), tx = (SIDE_W - wlsbar_w() - TH_W) / 2;
			if (ty > w->bh)
				break;
			if (i == cur)
				wlwin_round_fill(w, tx - 4, ty - 4, TH_W + 8, th + 8, 6, lm_theme.accent);
			if (a->pg[i].thumb.px)
				put_pic(w, &a->pg[i].thumb, tx, ty, TH_W, th, 0, TOP_H, SIDE_W, area_h(a));
			else
				wlwin_fill(w, tx, ty, TH_W, th, 0xe4e4e4);
			char num[16];
			snprintf(num, sizeof(num), "%d", i + 1);
			wlwin_text_small(w, tx + (TH_W - lm_font_text_width(num) * 4 / 5) / 2, ty + th + 6, num, 0.8, lm_theme.bar_text, TH_W);
		}
		struct wlsbar sb = side_bar(a);
		wlsbar_paint(w, &sb, a->drag == 3);
	}
	struct wlsbar pb = page_bar(a), lb = lying_bar(a);
	wlsbar_paint(w, &pb, a->drag == 1);
	wlsbar_h_paint(w, &lb, a->drag == 2);
	paint_note(a);
	paint_top(a);
	if (a->card == CARD_OPEN)
		paint_card(a);
	else if (a->card)
		paint_small(a);
}

/* ---- input -------------------------------------------------------------------------------------------------------- */

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
	struct app *a = w->data;
	if (op == LM_WL_POINTER_EVT_ENTER) {
		a->px = lm_fixed_to_double(args[2].f);
		a->py = lm_fixed_to_double(args[3].f);
		a->inside = true;
		return;
	}
	if (op == LM_WL_POINTER_EVT_LEAVE) {
		a->inside = false;
		return;
	}
	if (op == LM_WL_POINTER_EVT_MOTION) {
		a->px = lm_fixed_to_double(args[1].f);
		a->py = lm_fixed_to_double(args[2].f);
	}
	if (op == LM_WL_POINTER_EVT_BUTTON)
		a->clip.serial = args[0].u;
	if (a->card == CARD_OPEN) {
		card_pointer(a, op, args);
		return;
	} else if (a->card) {
		small_pointer(a, op, args);
		return;
	}
	if (op == LM_WL_POINTER_EVT_MOTION && !a->drag) {
		static int hovered = -1;
		int l = link_at(a, a->px, a->py);
		if (l != hovered) {
			hovered = l;
			w->redraw = true;
		}
	}
	struct wlsbar pb = page_bar(a), lb = lying_bar(a), sb = side_bar(a);
	if (op == LM_WL_POINTER_EVT_MOTION && a->drag) {
		if (a->drag == 1) {
			a->sy = wlsbar_drag(&pb, a->py, a->grab);
		} else if (a->drag == 2) {
			a->sx = wlsbar_h_drag(&lb, a->px, a->grab);
		} else if (a->drag == 3) {
			a->th_top = wlsbar_drag(&sb, a->py, a->grab);
		} else if (a->drag == 5) {
			if (a->py < TOP_H)
				a->sy -= 40;
			else if (a->py > w->bh)
				a->sy += 40;
			clamp_view(a);
			struct spot s;
			double off;
			if (spot_at(a, a->px, a->py, &s, &off)) {
				a->sel_b = s;
				a->sel = s.word != a->sel_a.word || s.ch != a->sel_a.ch;
			}
		} else {
			a->sx -= a->px - a->drag_x;
			a->sy -= a->py - a->drag_y;
			a->drag_x = a->px;
			a->drag_y = a->py;
		}
		clamp_view(a);
		w->redraw = true;
	} else if (op == LM_WL_POINTER_EVT_AXIS && a->n) {
		double d = lm_fixed_to_double(args[2].f);
		if (w->mods & LM_MOD_CTRL) {
			if (d != 0)
				zoom_to(a, a->zoom * (d < 0 ? 1.15 : 1 / 1.15), a->px - side_w(a), a->py - TOP_H);
		} else if (a->px < side_w(a)) {
			a->th_top = LM_CLAMP(a->th_top + (int)(d * 6), 0, LM_MAX(sb.n - sb.vis, 0));
		} else if (args[1].u == 1 || (w->mods & LM_MOD_SHIFT)) {
			a->sx += d * 6;
		} else {
			a->sy += d * 6;
		}
		clamp_view(a);
		w->redraw = true;
	} else if (op == LM_WL_POINTER_EVT_BUTTON) {
		uint32_t button = args[2].u;
		if (args[3].u != 1) {
			if (button == 274 && a->drag == 4)
				a->drag = 0;
			if (button == 272) {
				int l = a->link_down;
				a->link_down = -1;
				if (l >= 0 && l == link_at(a, a->px, a->py) && fabs(a->px - a->press_x) + fabs(a->py - a->press_y) < 6) {
					a->drag = 0;
					a->sel = false;
					follow(a, &a->link[l]);
				}
				int b = btn_at(a->px, a->py);
				if (a->down >= 0 && a->down == b)
					press_btn(a, b);
				a->down = -1;
				a->drag = 0;
				w->redraw = true;
			}
			return;
		}
		if (button == 274 && a->n && a->px >= side_w(a) && a->py >= TOP_H) {   /* the middle button carries the pages */
			a->drag = 4;
			a->drag_x = a->px;
			a->drag_y = a->py;
			return;
		}
		if (button != 272)
			return;
		a->typing = false;
		w->redraw = true;
		int top = 0, r;
		if (a->py < TOP_H) {
			a->down = btn_at(a->px, a->py);
			if (a->down < 0 && a->px >= FIND_X && a->n) {
				a->typing = true;
				wltext_click(a->query, (int)a->px - (FIND_X + 9), false);
			}
		} else if ((r = wlsbar_press(&pb, a->px, a->py, &top, &a->grab))) {
			if (r == 1)
				a->drag = 1;
			else
				a->sy = top;
		} else if ((r = wlsbar_h_press(&lb, a->px, a->py, &top, &a->grab))) {
			if (r == 1)
				a->drag = 2;
			else
				a->sx = top;
		} else if (a->px < side_w(a)) {
			if ((r = wlsbar_press(&sb, a->px, a->py, &top, &a->grab))) {
				if (r == 1)
					a->drag = 3;
				else
					a->th_top = top;
			} else {
				int i = ((int)a->py - TOP_H - 4 + a->th_top) / thumb_step(a);
				if (i >= 0 && i < a->n)
					go_page(a, i);
			}
		} else if (a->n) {
			struct spot s;
			double off = 1e9;
			bool near = spot_at(a, a->px, a->py, &s, &off) && off < 8;
			bool twice = near && args[1].u - a->click_ms < (uint32_t)lm_metrics.double_click_ms && fabs(a->px - a->press_x) + fabs(a->py - a->press_y) < 6;
			a->click_ms = args[1].u;
			a->press_x = a->drag_x = a->px;
			a->press_y = a->drag_y = a->py;
			a->link_down = link_at(a, a->px, a->py);
			a->sel = false;
			if (twice) {            /* a double click marks the word */
				a->sel_a = (struct spot){ s.word, 0 };
				a->sel_b = (struct spot){ s.word, chars_of(a, s.word) };
				a->sel = true;
			} else if (near) {
				a->sel_a = a->sel_b = s;
				a->drag = 5;
			} else {
				a->drag = 4;
			}
		}
		clamp_view(a);
	}
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
	struct app *a = w->data;
	if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
		return;
	a->clip.serial = args[0].u;
	uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
	if (a->card == CARD_OPEN) {
		card_key(a, ks);
		return;
	} else if (a->card) {
		small_key(a, ks);
		return;
	}
	bool ctrl = (w->mods & LM_MOD_CTRL) != 0, shift = (w->mods & LM_MOD_SHIFT) != 0;
	w->redraw = true;
	if (ctrl && (ks == 'f' || ks == 'F')) {
		a->typing = a->n > 0;
		wltext_end(a->query);
		return;
	}
	if (ctrl && (ks == 'p' || ks == 'P')) {
		print_open(a);
		return;
	}
	if (!a->typing && ctrl && (ks == 'c' || ks == 'C')) {
		copy_marked(a);
		return;
	}
	if (!a->typing && ctrl && (ks == 'a' || ks == 'A')) {
		if (a->nwords) {
			a->sel_a = (struct spot){ 0, 0 };
			a->sel_b = (struct spot){ a->nwords - 1, chars_of(a, a->nwords - 1) };
			a->sel = true;
		}
		return;
	}
	if (ctrl && (ks == 'o' || ks == 'O')) {
		card_open(a);
		return;
	}
	if (ctrl && (ks == 'w' || ks == 'W' || ks == 'q' || ks == 'Q')) {
		w->running = false;
		return;
	}
	if (a->typing) {
		if (ks == LM_KS_Escape) {
			a->typing = false;
			a->query[0] = 0;
			find(a);
		} else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
			if (strcmp(a->query, a->asked)) {
				find(a);
			} else if (a->nhits) {
				a->at_hit = (a->at_hit + (shift ? a->nhits - 1 : 1)) % a->nhits;
				show_hit(a);
			}
		} else {
			wltext_edit(&a->clip, a->query, sizeof(a->query), ks, w->mods);
		}
		return;
	}
	if (!a->n)
		return;
	int page = area_h(a) - 30;
	switch (ks) {
	case LM_KS_Escape:
		a->sel = false;
		a->query[0] = 0;
		find(a);
		break;
	case LM_KS_Up: a->sy -= 60; break;
	case LM_KS_Down: a->sy += 60; break;
	case LM_KS_Left:
		if (widest(a) > area_w(a))
			a->sx -= 60;
		else
			go_page(a, current_page(a) - 1);
		break;
	case LM_KS_Right:
		if (widest(a) > area_w(a))
			a->sx += 60;
		else
			go_page(a, current_page(a) + 1);
		break;
	case LM_KS_Page_Up: a->sy -= page; break;
	case LM_KS_Page_Down: a->sy += page; break;
	case ' ': a->sy += shift ? -page : page; break;
	case LM_KS_Home: a->sy = 0; break;
	case LM_KS_End: a->sy = page_top(a, a->n); break;
	case '+': case '=': press_btn(a, B_IN); break;
	case '-': press_btn(a, B_OUT); break;
	case '0': press_btn(a, B_WIDTH); break;
	case '9': press_btn(a, B_PAGE); break;
	}
	clamp_view(a);
}

static void dump(struct app *a, const char *file)
{
	static char was[400];
	char now[400], tmp[PATH_MAX];
	int ready = 0, thumbs = 0;
	for (int i = 0; i < a->n; i++) {
		ready += a->pg[i].full.px != NULL;
		thumbs += a->pg[i].thumb.px != NULL;
	}
	snprintf(now, sizeof(now), "pages=%d page=%d zoom=%d fit=%d side=%d ready=%d thumbs=%d hits=%d hit=%d card=%d error=%d words=%d links=%d sel=%d printers=%d sending=%d "
		 "bw=%d bh=%d left=%d top=%d z=%d\n", a->n, a->n ? current_page(a) + 1 : 0, (int)lround(a->zoom * 100), a->fit, a->side, ready > 0, thumbs > 0, a->nhits,
		 a->nhits ? a->at_hit + 1 : 0, a->card, a->error[0] != 0, a->nwords, a->nlinks, a->sel, a->nprinters, a->lp.pid != 0,
		 a->win.bw, a->win.bh, a->n ? page_x(a, 0) : 0, a->n ? TOP_H + GAP - (int)a->sy : 0, (int)lround(a->zoom * 10000));
	if (!strcmp(now, was))
		return;
	snprintf(tmp, sizeof(tmp), "%s.new", file);
	FILE *f = fopen(tmp, "we");
	if (!f)
		return;
	fputs(now, f);
	fclose(f);
	if (!rename(tmp, file))
		strcpy(was, now);
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
	struct app *a = w->data;
	wlclip_global(&a->clip, w, name, iface, version);
}

int main(int argc, char **argv)
{
	static struct app a;
	wlwin_hidpi();
	signal(SIGCHLD, SIG_DFL);               /* (Files starts us with it ignored) */
	signal(SIGPIPE, SIG_IGN);
	a.side = true;
	a.down = a.c_down = a.link_down = -1;
	wlpicker_init(&a.pk, card_want);
	static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event };
	if (wlwin_connect(&a.win, "mellagui-pdf", &ops, &a) < 0)
		return 1;
	char title[300] = "PDF";
	if (argc > 1) {
		const char *slash = strrchr(argv[1], '/');
		snprintf(title, sizeof(title), "%s", slash ? slash + 1 : argv[1]);
	}
	if (wlwin_open(&a.win, title, "mellagui.pdf", 900, 760, 700, 440) < 0)
		return 1;
	wlclip_attach(&a.clip, &a.win);
	if (argc > 1)
		doc_open(&a, argv[1], NULL);
	else
		card_open(&a);
	const char *dumpf = getenv("MELLAGUI_PDF_DUMP");
	while (a.win.running) {
		if (!wlwin_step(&a.win, 0))
			break;
		if (a.win.configured)
			schedule(&a);
		if (dumpf && *dumpf)
			dump(&a, dumpf);
		struct job *side[4] = { &a.txt, &a.lnk, &a.lpstat, &a.lp };
		struct pollfd pf[5 + NJOBS] = { { .fd = wlc_fd(a.win.c), .events = POLLIN } };
		for (int k = 0; k < 4; k++)
			pf[1 + k] = (struct pollfd){ .fd = side[k]->pid ? side[k]->fd : -1, .events = POLLIN };
		for (int k = 0; k < NJOBS; k++)
			pf[5 + k] = (struct pollfd){ .fd = a.job[k].pid ? a.job[k].fd : -1, .events = POLLIN };
		int timeout = a.win.redraw && a.win.configured && !a.win.buffer_busy ? 0 : -1;
		if (a.toast[0] && timeout < 0)
			timeout = 500;
		poll(pf, 5 + NJOBS, timeout);
		if (a.toast[0] && now_s() > a.toast_until) {
			a.toast[0] = 0;
			a.win.redraw = true;
		}
		if (a.lnk.pid && pf[2].revents) {
			int r = job_read(&a.lnk);
			if (r) {
				if (r == 1)
					links_parse(&a, a.lnk.buf);
				job_kill(&a.lnk);
			}
		}
		if (a.lpstat.pid && pf[3].revents) {
			int r = job_read(&a.lpstat);
			if (r) {
				if (a.lpstat.buf)
					printers_read(&a, a.lpstat.buf);
				job_kill(&a.lpstat);
				snprintf(a.perr, sizeof(a.perr), "%s", a.nprinters ? "" : "No printers found");
				a.win.redraw = true;
			}
		}
		if (a.lp.pid && pf[4].revents) {
			int r = job_read(&a.lp);
			if (r) {
				job_kill(&a.lp);
				if (r == 1)
					toast(&a, "Sent to %s", a.printer[a.pr]);
				else
					toast(&a, "%s did not take it", a.printer[a.pr]);
			}
		}
		if (a.txt.pid && pf[1].revents) {
			int r = job_read(&a.txt);
			if (r) {
				if (r == 1)
					words_parse(&a, a.txt.buf, a.txt.len);
				a.words_state = r == 1 ? 2 : -1;
				job_kill(&a.txt);
				if (a.query[0])
					find(&a);
				a.win.redraw = true;
			}
		}
		for (int k = 0; k < NJOBS; k++) {
			struct job *j = &a.job[k];
			if (!j->pid || !pf[5 + k].revents)
				continue;
			int r = job_read(j);
			if (!r)
				continue;
			struct page *p = &a.pg[j->page];
			if (r != 1 || !ppm_read(j->buf, j->len, j->thumb ? &p->thumb : &p->full))
				p->bad |= j->thumb ? 2 : 1;
			job_kill(j);
			a.win.redraw = true;
		}
	}
	doc_close(&a);
	wlpicker_free(&a.pk);
	wlwin_destroy(&a.win);
	return 0;
}
