/*
 * mellagui-scan - scanning with SANE's `scanimage` (network scanners too).
 *
 *   mellagui-scan              the window
 *   mellagui-scan --selftest
 *
 * The scanners are asked for in the background (a network one takes seconds). Each scan adds a page; the pages are turned, removed and saved
 * together as one PDF, or as JPEG files (NAME.jpg, NAME-2.jpg ...) when the name ends so.
 *
 *   S / Enter   scan a page          Esc       stop the scan (else close, asking when pages are not saved)
 *   Ctrl+S      save                 Delete    remove the page          R    turn it
 *   M           colour / grey        D         resolution               N    the next scanner      F5   look for scanners again
 *   Left/Right  the page
 *
 * $MELLAGUI_SCANIMAGE names another program (the tests' fake), MELLAGUI_SCAN_DUMP=FILE writes the window's state there.
 * What was chosen (scanner, colour, resolution) is kept in ~/.config/mellagui/scan.conf.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "img.h"
#include "jpegenc.h"
#include "keymap.h"
#include "scandoc.h"
#include "theme.h"
#include "util.h"
#include "wlcard.h"
#include "wlpicker.h"
#include "wlrail.h"
#include "wlwin.h"
#include "../src/lang.h"

#define MAX_PAGES  50
#define PREVIEW    1400             /* the long side of a page's picture on the screen */
#define TOP_H      44
#define STRIP_H    112
#define FOOT_H     26

struct page {
    uint8_t *jpeg;
    size_t len;
    int w, h, dpi, turns;
    uint32_t *view;                 /* a smaller picture, turned */
    int vw, vh;
};

enum { R_SCAN, R_SAVE, R_TURN, R_REMOVE, R_FIND, R_COUNT };
enum card { C_NONE, C_SAVE, C_QUIT };

struct app {
    struct wlwin win;
    struct scan_device dev[SCAN_MAX_DEVICES];
    int ndev, cur_dev;
    char want_dev[192];
    bool gray;
    int dpi;
    struct page page[MAX_PAGES];
    int npages, cur;
    bool unsaved;
    pid_t job;                      /* scanimage, 0 = none */
    int job_fd;                     /* a scan: its progress; a search: the list */
    bool searching, stopped;
    int percent, job_dpi;
    char out[4096];                 /* what the job has said */
    size_t nout;
    char tmp[PATH_MAX];             /* where the scan goes */
    char msg[300];
    bool error;
    enum card card;
    char field[PATH_MAX], base[PATH_MAX], replace[PATH_MAX], saved[PATH_MAX];
    char offered[64];               /* the name an empty field (or one that ends in a slash) stands for */
    struct wlpicker pk;
    struct wlrail rail;
    struct wlrail_anim anim;
    double px, py;
    bool inside;
    const char *dump;
};

static const int DPIS[] = { 75, 150, 200, 300, 600 };

static void say(struct app *a, bool error, const char *fmt, const char *arg)
{
    snprintf(a->msg, sizeof(a->msg), fmt, arg);
    a->error = error;
    a->win.redraw = true;
}

/* ---- what is kept ----------------------------------------------------------------------------------------------------------------- */

static bool conf_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        return snprintf(out, n, "%s/mellagui/scan.conf", x) < (int)n;
    return h && *h && snprintf(out, n, "%s/.config/mellagui/scan.conf", h) < (int)n;
}

static void conf_load(struct app *a)
{
    char path[PATH_MAX], line[256];
    FILE *f = conf_path(path, sizeof(path)) ? fopen(path, "r") : NULL;
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        if (!strncmp(line, "device=", 7))
            snprintf(a->want_dev, sizeof(a->want_dev), "%.191s", line + 7);
        else if (!strncmp(line, "gray=", 5))
            a->gray = atoi(line + 5) != 0;
        else if (!strncmp(line, "dpi=", 4))
            for (size_t i = 0; i < sizeof(DPIS) / sizeof(DPIS[0]); i++)
                if (DPIS[i] == atoi(line + 4))
                    a->dpi = DPIS[i];
    }
    if (f)
        fclose(f);
}

static void conf_save(const struct app *a)
{
    char path[PATH_MAX];
    if (!conf_path(path, sizeof(path)))
        return;
    for (char *c = path + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(path, 0755);
            *c = '/';
        }
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "device=%s\ngray=%d\ndpi=%d\n", a->ndev ? a->dev[a->cur_dev].id : a->want_dev, a->gray, a->dpi);
    fclose(f);
}

/* ---- scanimage -------------------------------------------------------------------------------------------------------------------- */

static const char *scanimage(void)
{
    const char *p = getenv("MELLAGUI_SCANIMAGE");
    return p && *p ? p : "scanimage";
}

/* Runs it with its `fd` (1 = the output, 2 = the progress) into a pipe. */
static bool job_start(struct app *a, char *const argv[], int fd)
{
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0)
        return false;
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        dup2(p[1], fd);
        setenv("LC_ALL", "C", 1);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(p[1]);
    if (pid < 0) {
        close(p[0]);
        return false;
    }
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    a->job = pid;
    a->job_fd = p[0];
    a->nout = 0;
    a->out[0] = 0;
    a->stopped = false;
    return true;
}

static void find_scanners(struct app *a)
{
    if (a->job)
        return;
    char *argv[] = { (char *)scanimage(), "--formatted-device-list", SCAN_LIST_FORMAT, NULL };
    a->searching = job_start(a, argv, 1);
    say(a, !a->searching, "%s", a->searching ? tr("Looking for scanners...") : tr("Cannot start scanimage"));
}

static void scan(struct app *a)
{
    if (a->job)
        return;
    if (!a->ndev) {
        find_scanners(a);
        return;
    }
    if (a->npages >= MAX_PAGES) {
        say(a, true, "%s", tr("That is enough pages: save them first"));
        return;
    }
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(a->tmp, sizeof(a->tmp), "%s/mellagui-scan.XXXXXX", rt && *rt ? rt : "/tmp");
    int fd = mkstemp(a->tmp);
    if (fd < 0) {
        say(a, true, tr("Cannot make a temporary file: %s"), strerror(errno));
        return;
    }
    close(fd);
    char dpi[16];
    snprintf(dpi, sizeof(dpi), "%d", a->dpi);
    char *argv[] = { (char *)scanimage(), "-d", a->dev[a->cur_dev].id, "--mode", a->gray ? "Gray" : "Color", "--resolution", dpi,
                     "--format=pnm", "-p", "-o", a->tmp, NULL };
    a->percent = 0;
    a->job_dpi = a->dpi;
    a->searching = false;
    if (!job_start(a, argv, 2)) {
        unlink(a->tmp);
        say(a, true, "%s", tr("Cannot start scanimage"));
        return;
    }
    say(a, false, "%s", tr("Scanning...   Esc stops"));
}

static void stop_scan(struct app *a)
{
    if (a->job && !a->searching) {
        a->stopped = true;
        kill(a->job, SIGINT);                                       /* (scanimage then parks the scanner's head) */
        say(a, false, "%s", tr("Stopping..."));
    }
}

/* The small picture of a page as it is turned now. */
static bool page_view(struct page *p, const uint32_t *full)
{
    uint32_t *decoded = NULL;
    int w = p->w, h = p->h;
    if (!full) {
        struct lm_image img;
        if (lm_jpeg_decode(p->jpeg, p->len, &img, NULL, 0) < 0)
            return false;
        decoded = img.px;
        full = decoded;
        w = img.w;
        h = img.h;
    }
    int step = (LM_MAX(w, h) + PREVIEW - 1) / PREVIEW, sw = LM_MAX(w / step, 1), sh = LM_MAX(h / step, 1);
    uint32_t *small = malloc((size_t)sw * (size_t)sh * 4);
    for (int y = 0; small && y < sh; y++)
        for (int x = 0; x < sw; x++) {                              /* the mean of the block: thin lines of text stay */
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int j = y * step; j < (y + 1) * step && j < h; j++)
                for (int i = x * step; i < (x + 1) * step && i < w; i++, n++) {
                    uint32_t c = full[(size_t)j * (size_t)w + (size_t)i];
                    r += c >> 16 & 255;
                    g += c >> 8 & 255;
                    b += c & 255;
                }
            small[(size_t)y * (size_t)sw + (size_t)x] = 0xff000000u | (r / n) << 16 | (g / n) << 8 | b / n;
        }
    free(decoded);
    if (!small)
        return false;
    uint32_t *turned = scan_rotate(small, &sw, &sh, p->turns);
    free(small);
    if (!turned)
        return false;
    free(p->view);
    p->view = turned;
    p->vw = sw;
    p->vh = sh;
    return true;
}

static void add_page(struct app *a)
{
    FILE *f = fopen(a->tmp, "rb");
    struct stat st;
    uint8_t *data = f && fstat(fileno(f), &st) == 0 && st.st_size > 0 && st.st_size < 500000000 ? malloc((size_t)st.st_size) : NULL;
    size_t len = data ? fread(data, 1, (size_t)st.st_size, f) : 0;
    if (f)
        fclose(f);
    struct page p = { .dpi = a->job_dpi };
    uint32_t *px = data ? scan_parse_pnm(data, len, &p.w, &p.h) : NULL;
    free(data);
    if (px)
        p.jpeg = lm_jpeg_encode_xrgb(px, p.w, p.h, (size_t)p.w * 4, 90, &p.len);
    if (p.jpeg && page_view(&p, px)) {
        a->cur = a->npages;
        a->page[a->npages++] = p;
        a->unsaved = true;
        say(a, false, "%s", tr("Scanned. S scans the next page, Ctrl+S saves"));
    } else {
        free(p.jpeg);
        say(a, true, "%s", tr("The scan could not be read"));
    }
    free(px);
}

/* The last line with something in it. */
static const char *last_line(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' '))
        s[--n] = 0;
    while (n && s[n - 1] != '\n' && s[n - 1] != '\r')
        n--;
    return s + n;
}

/* Reads what the job says; takes its result when it has ended. */
static void job_step(struct app *a)
{
    if (!a->job)
        return;
    bool ended = false;
    for (;;) {
        char buf[512];
        ssize_t k = read(a->job_fd, buf, sizeof(buf));
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            ended = k == 0;
            break;
        }
        if (a->nout + (size_t)k >= sizeof(a->out)) {                /* (progress lines: only the newest matter) */
            size_t half = a->nout / 2;
            memmove(a->out, a->out + half, a->nout - half);
            a->nout -= half;
        }
        memcpy(a->out + a->nout, buf, (size_t)k);
        a->nout += (size_t)k;
        a->out[a->nout] = 0;
        for (char *p = a->out; (p = strstr(p, "Progress: ")) != NULL; p += 10) {
            int v = atoi(p + 10);
            if (v != a->percent && v >= 0 && v <= 100) {
                a->percent = v;
                a->win.redraw = true;
            }
        }
    }
    if (!ended)
        return;
    int status = 0;
    while (waitpid(a->job, &status, 0) < 0 && errno == EINTR) {}
    close(a->job_fd);
    a->job = 0;
    bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (a->searching) {
        a->searching = false;
        a->ndev = ok ? scan_parse_devices(a->out, a->dev, SCAN_MAX_DEVICES) : 0;
        a->cur_dev = 0;
        for (int i = 0; i < a->ndev; i++)
            if (!strcmp(a->dev[i].id, a->want_dev))
                a->cur_dev = i;
        say(a, !a->ndev, "%s", a->ndev ? tr("S scans a page") : ok ? tr("No scanner found. Is it on? F5 looks again") : tr("scanimage could not be run (sane-utils)"));
    } else {
        if (a->stopped)
            say(a, false, "%s", tr("Stopped"));
        else if (ok)
            add_page(a);
        else
            say(a, true, tr("Scanning failed: %s"), a->nout ? last_line(a->out) : tr("scanimage ended"));
        unlink(a->tmp);
    }
    a->win.redraw = true;
}

/* ---- pages ------------------------------------------------------------------------------------------------------------------------ */

static void turn_page(struct app *a)
{
    if (!a->npages)
        return;
    struct page *p = &a->page[a->cur];
    p->turns = (p->turns + 1) & 3;
    page_view(p, NULL);
    a->unsaved = true;
    a->win.redraw = true;
}

static void remove_page(struct app *a)
{
    if (!a->npages)
        return;
    free(a->page[a->cur].jpeg);
    free(a->page[a->cur].view);
    memmove(&a->page[a->cur], &a->page[a->cur + 1], (size_t)(--a->npages - a->cur) * sizeof(a->page[0]));
    a->cur = LM_CLAMP(a->cur, 0, LM_MAX(a->npages - 1, 0));
    a->unsaved = a->npages > 0;
    say(a, false, "%s", tr("Page removed"));
}

/* ---- saving ----------------------------------------------------------------------------------------------------------------------- */

static bool name_ends(const char *s, const char *ext)
{
    size_t n = strlen(s), e = strlen(ext);
    return n > e && !strcasecmp(s + n - e, ext);
}

/* Writes through a temporary file next to the goal, so that a failure leaves what was there. */
static bool write_file(const char *path, const struct scan_pdf_page *pdf, int n, const uint8_t *jpeg, size_t len)
{
    char tmp[PATH_MAX + 16];
    snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
    int fd = mkstemp(tmp);
    FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    bool ok = pdf ? scan_write_pdf(f, pdf, n) : fwrite(jpeg, 1, len, f) == len;
    ok = fchmod(fd, 0644) == 0 && ok;
    ok = fclose(f) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

static void jpg_name(const char *path, int i, char *out, size_t n)
{
    const char *dot = strrchr(path, '.');
    if (i == 0)
        snprintf(out, n, "%s", path);
    else
        snprintf(out, n, "%.*s-%d%s", (int)(dot - path), path, i + 1, dot);
}

static void save(struct app *a)
{
    char path[PATH_MAX], typed[PATH_MAX + 64];
    size_t n = strlen(a->field);
    snprintf(typed, sizeof(typed), "%s%s", a->field, !n || a->field[n - 1] == '/' ? a->offered : "");
    lm_resolve_path(a->base, typed, path, sizeof(path) - 32);
    bool jpg = name_ends(path, ".jpg") || name_ends(path, ".jpeg");
    if (!jpg && !name_ends(path, ".pdf"))
        strcat(path, ".pdf");
    struct stat st;
    bool there = false;
    for (int i = 0; i < (jpg ? a->npages : 1); i++) {
        char one[PATH_MAX];
        jpg_name(path, jpg ? i : 0, one, sizeof(one));
        there = there || stat(one, &st) == 0;
    }
    if (there && strcmp(a->replace, path)) {
        snprintf(a->replace, sizeof(a->replace), "%s", path);
        say(a, true, "%s", tr("The file is there already: Save again replaces it"));
        return;
    }
    bool ok = true;
    if (jpg) {
        for (int i = 0; ok && i < a->npages; i++) {
            const struct page *p = &a->page[i];
            const uint8_t *data = p->jpeg;
            uint8_t *turned = NULL;
            size_t len = p->len;
            if (p->turns) {                                         /* a JPEG has no "turned" mark that everything obeys: the pixels are turned */
                struct lm_image img;
                if (lm_jpeg_decode(p->jpeg, p->len, &img, NULL, 0) < 0) {
                    ok = false;
                    break;
                }
                int w = img.w, h = img.h;
                uint32_t *r = scan_rotate(img.px, &w, &h, p->turns);
                free(img.px);
                turned = r ? lm_jpeg_encode_xrgb(r, w, h, (size_t)w * 4, 90, &len) : NULL;
                free(r);
                data = turned;
            }
            char one[PATH_MAX];
            jpg_name(path, i, one, sizeof(one));
            ok = data && write_file(one, NULL, 0, data, len);
            free(turned);
        }
    } else {
        struct scan_pdf_page pdf[MAX_PAGES];
        for (int i = 0; i < a->npages; i++) {
            const struct page *p = &a->page[i];
            pdf[i] = (struct scan_pdf_page){ p->jpeg, p->len, p->w, p->h, p->dpi, p->turns };
        }
        ok = write_file(path, pdf, a->npages, NULL, 0);
    }
    a->replace[0] = 0;
    if (!ok) {
        say(a, true, tr("Cannot save: %s"), strerror(errno));
        return;
    }
    snprintf(a->saved, sizeof(a->saved), "%s", path);
    a->unsaved = false;
    a->card = C_NONE;
    say(a, false, tr("Saved %s   (O opens it)"), path);
}

static void open_save(struct app *a)
{
    if (!a->npages)
        return;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(a->offered, sizeof(a->offered), tr("Scan %Y-%m-%d %H.%M.pdf"), &tm);
    a->card = C_SAVE;
    a->replace[0] = 0;
    wlpicker_reset(&a->pk);
    a->win.redraw = true;
}

static void open_saved(struct app *a)
{
    if (!a->saved[0])
        return;
    char self[PATH_MAX], prog[PATH_MAX + 32];
    ssize_t k = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[k > 0 ? k : 0] = 0;
    char *slash = strrchr(self, '/');
    const char *name = name_ends(a->saved, ".pdf") ? "mellagui-pdf" : "mellagui-view";
    snprintf(prog, sizeof(prog), "%.*s%s", slash ? (int)(slash + 1 - self) : 0, self, name);
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execlp(prog, prog, a->saved, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* ---- the picture ------------------------------------------------------------------------------------------------------------------ */

struct box { int x, y, w, h; };

static bool in(const struct app *a, struct box b) { return a->px >= b.x && a->px < b.x + b.w && a->py >= b.y && a->py < b.y + b.h; }

static struct box btn_dev(const struct app *a) { return (struct box){ 12, 8, LM_MAX(a->win.bw - 12 - 12 - 100 - 8 - 100 - 8, 120), 28 }; }
static struct box btn_mode(const struct app *a) { return (struct box){ a->win.bw - 12 - 100 - 8 - 100, 8, 100, 28 }; }
static struct box btn_dpi(const struct app *a) { return (struct box){ a->win.bw - 12 - 100, 8, 100, 28 }; }
static struct box thumb_box(int i, int first, int bh) { return (struct box){ 12 + (i - first) * 84, bh - FOOT_H - STRIP_H + 8, 76, STRIP_H - 16 }; }
static int thumb_first(const struct app *a)
{
    int vis = LM_MAX((a->win.bw - 16) / 84, 1);
    return LM_CLAMP(a->cur - vis / 2, 0, LM_MAX(a->npages - vis, 0));
}

static void button(struct wlwin *w, const struct app *a, struct box b, const char *label)
{
    wlwin_drop(w, b.x, b.y, b.w, b.h, lm_button_radius(b.h / 2), in(a, b) && a->card == C_NONE ? lm_theme.button_hover : lm_theme.button);
    int tw = lm_font_text_width(tr(label));
    wlwin_text(w, b.x + LM_MAX((b.w - tw) / 2, 8), b.y + (b.h - LM_FONT_H) / 2, tr(label), 1, lm_theme.text, b.w - 16);
}

static void fit_picture(struct wlwin *w, const struct page *p, struct box area)
{
    double s = LM_MIN((double)area.w / p->vw, (double)area.h / p->vh);
    int dw = LM_MAX((int)(p->vw * s), 1), dh = LM_MAX((int)(p->vh * s), 1);
    wlwin_blit(w, area.x + (area.w - dw) / 2, area.y + (area.h - dh) / 2, dw, dh, p->view, p->vw, p->vh, p->vw);
}

static void rail_fill(struct app *a)
{
    static const struct { const char *tip, *text; } it[R_COUNT] = {
        [R_SCAN] = { N_("Scan a page (S)"), N_("Scan") }, [R_SAVE] = { N_("Save (Ctrl+S)"), NULL }, [R_TURN] = { N_("Turn the page (R)"), NULL },
        [R_REMOVE] = { N_("Remove the page (Delete)"), NULL }, [R_FIND] = { N_("Look for scanners (F5)"), NULL },
    };
    a->rail.n = R_COUNT;
    a->rail.x = 0;
    a->rail.y0 = 0;
    a->rail.y1 = a->win.bh;
    for (int i = 0; i < R_COUNT; i++)
        a->rail.it[i] = (struct wlrail_item){ .tip = it[i].tip, .base = lm_theme.button, .lite = lm_theme.button_hover, .show = true };
    a->rail.it[R_SCAN].icon = wlrail_ic_camera;
    a->rail.it[R_SCAN].base = lm_theme.accent;
    a->rail.it[R_SCAN].idle = a->job != 0;
    a->rail.it[R_SAVE].icon = wlrail_ic_save;
    a->rail.it[R_TURN].icon = wlrail_ic_again;
    a->rail.it[R_REMOVE].icon = wlrail_ic_trash;
    a->rail.it[R_SAVE].idle = a->rail.it[R_TURN].idle = a->rail.it[R_REMOVE].idle = !a->npages;
    a->rail.it[R_FIND].icon = wlrail_ic_find;
    a->rail.it[R_FIND].bottom = true;
}

static int card_rows(const struct app *a) { return wlpicker_fit(a->win.bh, 170); }

static struct wlcard save_card(const struct app *a)
{
    struct wlcard c = { .w = LM_MIN(520, a->win.bw - 16), .h = LM_MIN(146 + card_rows(a) * WLPICKER_ROW_H, a->win.bh - 16) };
    wlcard_center(&a->win, &c);
    return c;
}

static void dump_state(const struct app *a)
{
    if (!a->dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%s.tmp", a->dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "devices=%d dev=%s gray=%d dpi=%d pages=%d cur=%d scanning=%d percent=%d unsaved=%d card=%d\nmsg=%s\nsaved=%s\n", a->ndev,
            a->ndev ? a->dev[a->cur_dev].id : "-", a->gray, a->dpi, a->npages, a->cur, a->job && !a->searching, a->percent, a->unsaved, a->card, a->msg,
            a->saved);
    for (int i = 0; i < a->npages; i++)
        fprintf(f, "page w=%d h=%d dpi=%d turns=%d view=%dx%d\n", a->page[i].w, a->page[i].h, a->page[i].dpi, a->page[i].turns, a->page[i].vw, a->page[i].vh);
    if (fclose(f) == 0)
        rename(tmp, a->dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    char t[64];
    button(w, a, btn_dev(a), a->ndev ? a->dev[a->cur_dev].name : a->searching ? tr("Looking for scanners...") : tr("No scanner"));
    button(w, a, btn_mode(a), a->gray ? tr("Grey") : tr("Colour"));
    snprintf(t, sizeof(t), "%d dpi", a->dpi);
    button(w, a, btn_dpi(a), t);
    struct box area = { 12, TOP_H, w->bw - 24, w->bh - TOP_H - FOOT_H - (a->npages ? STRIP_H : 0) - 6 };
    if (a->npages && area.w > 0 && area.h > 0) {
        fit_picture(w, &a->page[a->cur], area);
        int first = thumb_first(a);
        for (int i = first; i < a->npages && thumb_box(i, first, w->bh).x + 76 <= w->bw; i++) {
            struct box b = thumb_box(i, first, w->bh);
            if (i == a->cur)
                wlwin_round_fill(w, b.x - 3, b.y - 3, b.w + 6, b.h + 6, 4, lm_theme.accent);
            wlwin_fill(w, b.x, b.y, b.w, b.h, lm_theme.field);
            fit_picture(w, &a->page[i], b);
        }
    } else {
        const char *hint = tr("Put the paper on the glass and press Scan");
        wlwin_text(w, LM_MAX((w->bw - lm_font_text_width(hint)) / 2, 12), w->bh / 2 - 8, hint, 1, lm_theme.text_dim, w->bw - 24);
    }
    if (a->job && !a->searching) {
        wlwin_fill(w, 12, w->bh - FOOT_H - 4, w->bw - 24, 3, lm_theme.button);
        wlwin_fill(w, 12, w->bh - FOOT_H - 4, (w->bw - 24) * a->percent / 100, 3, lm_theme.accent);
    }
    wlwin_text(w, 12, w->bh - FOOT_H + 5, a->msg, 1, a->error ? lm_theme.error : lm_theme.text_dim, w->bw - 24);
    if (a->npages) {
        snprintf(t, sizeof(t), tr("Page %d / %d"), a->cur + 1, a->npages);
        int tw = lm_font_text_width(t);
        if (lm_font_text_width(a->msg) + tw + 36 < w->bw)
            wlwin_text(w, w->bw - tw - 12, w->bh - FOOT_H + 5, t, 1, lm_theme.text, 0);
    }
    rail_fill(a);
    wlrail_paint(w, &a->rail, &a->anim, a->card == C_NONE ? wlrail_at(&a->rail, w->rpx, w->rpy) : -1, wlrail_now(), lm_theme.card, lm_theme.card,
                 lm_theme.accent, lm_theme.text);
    if (a->card == C_SAVE) {
        struct wlcard c = save_card(a);
        wlcard_frame_at(w, &c, c.x, c.y, c.w, c.h, tr("Save as (.pdf or .jpg)"), lm_theme.accent, lm_theme.card, lm_theme.text, true);
        int fx = c.x + WLCARD_PAD, fw = c.w - 2 * WLCARD_PAD;
        wlwin_fill(w, fx, c.y + 40, fw, 26, lm_theme.field);
        wlwin_text(w, fx + 6, c.y + 45, a->field[0] ? a->field : a->offered, 1, a->field[0] ? lm_theme.text : lm_theme.text_dim, fw - 12);
        wlwin_fill(w, fx + 6 + LM_MIN(lm_font_text_width(a->field), fw - 14), c.y + 45, 2, LM_FONT_H, lm_theme.accent);
        if (card_rows(a) > 0)
            wlpicker_paint(w, &a->pk, a->base, a->field, fx, c.y + 70, fw, card_rows(a), a->px, a->py, a->inside);
        if (a->error)
            wlwin_text(w, fx, c.y + c.h - 30, a->msg, 1, lm_theme.error, fw - 2 * (WLCARD_BTN_W + 8));
        const char *labels[] = { N_("Cancel"), N_("Save") };
        const uint32_t colours[] = { lm_theme.button, lm_theme.ok };
        wlcard_buttons(w, &c, labels, 2, colours, wlcard_button_at(&c, 2, (int)a->px, (int)a->py), -1, lm_theme.text);
    } else if (a->card == C_QUIT) {
        struct wlcard c;
        wlcard_frame(w, &c, 380, 130, tr("Close without saving?"), lm_theme.accent, lm_theme.card, lm_theme.text);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, tr("The scanned pages will be lost."), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
        const char *labels[] = { N_("Discard"), N_("Keep") };
        const uint32_t colours[] = { lm_theme.alert, lm_theme.button };
        wlcard_buttons(w, &c, labels, 2, colours, wlcard_button_at(&c, 2, (int)a->px, (int)a->py), -1, lm_theme.text);
    }
    dump_state(a);
}

/* ---- input ------------------------------------------------------------------------------------------------------------------------ */

static void want_close(struct app *a)
{
    if (a->unsaved) {
        a->card = C_QUIT;
        a->win.redraw = true;
    } else {
        a->win.running = false;
    }
}

static bool on_close(struct wlwin *w)
{
    struct app *a = w->data;
    want_close(a);
    return !w->running;
}

static void next_mode(struct app *a)
{
    a->gray = !a->gray;
    conf_save(a);
}

static void next_dpi(struct app *a)
{
    size_t n = sizeof(DPIS) / sizeof(DPIS[0]), i = 0;
    while (i < n && DPIS[i] != a->dpi)
        i++;
    a->dpi = DPIS[(i + 1) % n];
    conf_save(a);
}

static void next_scanner(struct app *a)
{
    if (a->ndev > 1 && !a->job) {
        a->cur_dev = (a->cur_dev + 1) % a->ndev;
        conf_save(a);
    } else if (!a->ndev) {
        find_scanners(a);
    }
}

static void rail_do(struct app *a, int i)
{
    if (i == R_SCAN)
        scan(a);
    else if (i == R_SAVE)
        open_save(a);
    else if (i == R_TURN)
        turn_page(a);
    else if (i == R_REMOVE)
        remove_page(a);
    else if (i == R_FIND)
        find_scanners(a);
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    int rows = card_rows(a);
    struct wlcard c = save_card(a);
    w->redraw = true;
    if (op == LM_WL_POINTER_EVT_LEAVE)
        a->inside = false;
    if (op == LM_WL_POINTER_EVT_ENTER || op == LM_WL_POINTER_EVT_MOTION) {
        int base = op == LM_WL_POINTER_EVT_ENTER ? 2 : 1;
        a->px = lm_fixed_to_double(args[base].f);                   /* (the library has taken the rail's width off) */
        a->py = lm_fixed_to_double(args[base + 1].f);
        a->inside = true;
        if (a->card == C_SAVE)
            wlpicker_motion(&a->pk, a->base, a->field, c.y + 70, rows, a->py);
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        double v = lm_fixed_to_double(args[2].f);
        if (a->card == C_SAVE)
            wlpicker_wheel(&a->pk, v > 0 ? 1 : -1);
        else if (a->npages)
            a->cur = LM_CLAMP(a->cur + (v > 0 ? 1 : -1), 0, a->npages - 1);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    if (args[3].u == 0) {
        wlpicker_release(&a->pk);
        wlrail_release(&a->anim);
        return;
    }
    if (a->card == C_SAVE) {
        int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
        if (k == 0 || !wlcard_has(&c, (int)a->px, (int)a->py))
            a->card = C_NONE;
        else if (k == 1)
            save(a);
        else if (rows > 0 && wlpicker_press(&a->pk, a->base, a->field, sizeof(a->field), c.x + WLCARD_PAD, c.y + 70, c.w - 2 * WLCARD_PAD, rows, a->px,
                                            a->py, args[1].u, (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
            save(a);
        return;
    }
    if (a->card == C_QUIT) {
        struct wlcard q = { .w = LM_MIN(380, w->bw - 16), .h = LM_MIN(130, w->bh - 16) };
        wlcard_center(w, &q);
        int k = wlcard_button_at(&q, 2, (int)a->px, (int)a->py);
        if (k == 0)
            w->running = false;
        else if (k == 1 || !wlcard_has(&q, (int)a->px, (int)a->py))
            a->card = C_NONE;
        return;
    }
    rail_fill(a);
    int i = wlrail_at(&a->rail, w->rpx, w->rpy);
    if (i >= 0) {
        wlrail_press(&a->anim, i, wlrail_now());
        rail_do(a, i);
    } else if (in(a, btn_dev(a))) {
        next_scanner(a);
    } else if (in(a, btn_mode(a))) {
        next_mode(a);
    } else if (in(a, btn_dpi(a))) {
        next_dpi(a);
    } else {
        int first = thumb_first(a);
        for (int k = first; k < a->npages; k++)
            if (in(a, thumb_box(k, first, w->bh)))
                a->cur = k;
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    w->redraw = true;
    if (a->card == C_SAVE) {
        int rows = card_rows(a);
        size_t n = strlen(a->field);
        if (ks == LM_KS_Escape) {
            a->card = C_NONE;
        } else if (rows && (wlpicker_arrow(&a->pk, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down ||
                            ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->pk.sel >= 0))) {
            if (wlpicker_key(&a->pk, a->base, a->field, sizeof(a->field), rows, ks) == WLPICKER_OPEN)
                save(a);
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            save(a);
        } else if (ks == LM_KS_BackSpace && n) {
            do                                                      /* a whole letter, not one byte of it */
                n--;
            while (n && (a->field[n] & 0xc0) == 0x80);
            a->field[n] = 0;
            wlpicker_typed(&a->pk);
        } else if (ks >= 0x20 && ks < 0x7f && !ctrl && n + 1 < sizeof(a->field)) {
            a->field[n] = (char)ks;
            a->field[n + 1] = 0;
            wlpicker_typed(&a->pk);
        } else if (ctrl && (ks == 'u' || ks == 'U')) {
            a->field[0] = 0;
            wlpicker_typed(&a->pk);
        }
        return;
    }
    if (a->card == C_QUIT) {
        if (ks == LM_KS_Escape)
            a->card = C_NONE;
        return;
    }
    if (ks == LM_KS_Escape) {
        if (a->job && !a->searching)
            stop_scan(a);
        else
            want_close(a);
    } else if (ctrl && (ks == 's' || ks == 'S')) {
        open_save(a);
    } else if (ks == 's' || ks == 'S' || ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        scan(a);
    } else if (ks == 'r' || ks == 'R') {
        turn_page(a);
    } else if (ks == LM_KS_Delete) {
        remove_page(a);
    } else if (ks == 'm' || ks == 'M') {
        next_mode(a);
    } else if (ks == 'd' || ks == 'D') {
        next_dpi(a);
    } else if (ks == 'n' || ks == 'N') {
        next_scanner(a);
    } else if (ks == 'o' || ks == 'O') {
        open_saved(a);
    } else if (ks == LM_KS_F1 + 4) {
        find_scanners(a);
    } else if (ks == LM_KS_Left && a->cur > 0) {
        a->cur--;
    } else if (ks == LM_KS_Right && a->cur + 1 < a->npages) {
        a->cur++;
    }
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, what) do { if (!(cond)) { fprintf(stderr, "mellagui-scan selftest: %s\n", what); bad++; } } while (0)
    struct scan_device d[4];
    int n = scan_parse_devices("escl:https://1.2.3.4:443\tCanon\tTS3100 series\nnoise\nairscan:e0:Canon TS3100\teSCL\tCanon TS3100 series\n", d, 4);
    CHECK(n == 1 && !strcmp(d[0].id, "airscan:e0:Canon TS3100") && !strcmp(d[0].name, "Canon TS3100 series"), "devices");
    static const uint8_t pnm[] = "P6\n# c\n2 1\n255\n\xff\0\0\0\xff\0";
    int w = 0, h = 0;
    uint32_t *px = scan_parse_pnm(pnm, sizeof(pnm) - 1, &w, &h);
    CHECK(px && w == 2 && h == 1 && px[0] == 0xff0000 && px[1] == 0x00ff00, "pnm");
    CHECK(!scan_parse_pnm(pnm, sizeof(pnm) - 3, &w, &h), "a cut pnm");
    if (px) {
        uint32_t *r = scan_rotate(px, &w, &h, 1);
        CHECK(r && w == 1 && h == 2 && r[0] == 0xff0000 && r[1] == 0x00ff00, "rotate");
        free(r);
    }
    free(px);
#undef CHECK
    if (!bad)
        printf("mellagui-scan selftest ok\n");
    return bad != 0;
}

int main(int argc, char **argv)
{
    signal(SIGCHLD, SIG_DFL);                                       /* (inherited as ignored, waitpid would tell nothing about a scan) */
    signal(SIGPIPE, SIG_IGN);
    wlwin_hidpi();
    lm_theme_load_env();
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest();
    if (argc > 1) {
        fprintf(stderr, "usage: mellagui-scan | --selftest\n");
        return 2;
    }
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .close = on_close };
    static struct app a = { .dpi = 300 };
    a.dump = getenv("MELLAGUI_SCAN_DUMP");
    conf_load(&a);
    const char *home = getenv("HOME");
    struct stat st;
    snprintf(a.base, sizeof(a.base), "%s/Documents", home && *home ? home : "");
    if (stat(a.base, &st) < 0 || !S_ISDIR(st.st_mode))
        snprintf(a.base, sizeof(a.base), "%s", home && *home ? home : "/");
    wlpicker_init(&a.pk, NULL);
    if (wlwin_connect(&a.win, "mellagui-scan", &ops, &a) < 0)
        return 1;
    wlwin_set_inset(&a.win, WLRAIL_W);
    if (wlwin_open(&a.win, N_("Scanner"), "mellagui.scan", 640, 720, 420, 360) < 0) {
        wlwin_destroy(&a.win);
        return 1;
    }
    find_scanners(&a);
    while (a.win.running) {
        job_step(&a);
        rail_fill(&a);
        int hover = a.card == C_NONE ? wlrail_at(&a.rail, a.win.rpx, a.win.rpy) : -1;
        int timeout = wlrail_loop(&a.win, &a.anim, &a.rail, hover, 500);
        if (!(a.job ? wlwin_step_fd(&a.win, timeout, a.job_fd) : wlwin_step(&a.win, timeout)))
            break;
    }
    if (a.job) {                                                    /* (closed while scanning) */
        kill(a.job, SIGINT);
        waitpid(a.job, NULL, 0);
        if (!a.searching)
            unlink(a.tmp);
    }
    wlpicker_free(&a.pk);
    wlwin_destroy(&a.win);
    return 0;
}
