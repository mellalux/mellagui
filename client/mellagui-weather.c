/*
 * mellagui-weather - the weather of a place in Estonia: now, hour by hour, four days, the rain radar and the warnings, from the Estonian Weather
 * Service (weather.h says where from). The desktop card is `mellagui-gadget weather`; the rail's Card button puts it on the desktop and takes it away.
 *
 *   mellagui-weather [--size WxH] [--view now|days|radar|warnings]
 *   mellagui-weather --selftest          the parsers (weather.c) and the radar map's projection
 *
 * Keys: 1 / N now, 2 / D days, 3 / R radar, 4 / W warnings, P the place, C the card, F5 or Ctrl+R fetch again, F1 help, Ctrl+Q.
 * On the radar: Space plays / stops, Left / Right a picture back / on. In the hours: Left / Right (and the wheel) scroll.
 *
 * The radar: WMS pictures of the service's composite (layer ilm:cmp_cap of ilmgs.envir.ee, every 5 minutes; we take the last two hours at 10 minute steps),
 * over the radars' reach (ilm:ilm_alus_radar) and the counties' borders (baasandmed:ehak_maakond of gsavalik.envir.ee), all for the same box in
 * L-EST97 (EPSG:3301) metres; the place is marked by projecting its latitude and longitude the same way (Lambert conformal conic, GRS80).
 * $MELLAGUI_WEATHER_RADAR_URL / $MELLAGUI_WEATHER_MAP_URL replace the two servers. $MELLAGUI_WEATHER_DUMP=FILE writes the state after every paint (tests).
 */
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "img.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "smartsun.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "weather.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlhelp.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wlwin.h"
#include "../src/lang.h"

#define STAT_H 28
#define PAD 18
#define COL_W 48
#define RADAR_W 768
#define RADAR_H 653
#define RADAR_FRAMES 12
#define RADAR_STEP 600
#define FRAME_MS 450
#define HOLD_MS 1600

/* the box every radar picture covers (EPSG:3301 metres, the service's own) */
static const double BOX[4] = { 118205.66461643262, 6218017.822032773, 863543.6119739232, 6852457.735700395 };

enum view { V_NOW, V_DAYS, V_RADAR, V_WARN, V_COUNT };
enum { B_NOW, B_DAYS, B_RADAR, B_WARN, B_PLACE, B_CARD, B_REFRESH, B_HELP, B_COUNT };
enum prompt { P_NONE, P_PLACE, P_HELP };

struct frame {
    time_t t;
    bool have;                          /* the file is there */
    struct lm_image img;                /* decoded (ARGB), px NULL = not yet */
};

struct app {
    struct wlwin win;
    struct wx wx;
    enum view view;
    enum prompt prompt;
    int hover;
    struct wlrail_anim ran;
    double px, py;
    bool has_pointer;
    int hscroll;                        /* the first hour shown */
    int vscroll;                        /* days / warnings: pixels scrolled */
    int vmax;
    char msg[200];
    int64_t msg_ms;
    /* the radar */
    struct wx_fetch rf;                 /* one fetch at a time: the index, a base map, a picture */
    int rf_kind;                        /* 0 none, 1 capabilities, 2 .. 4 the maps, 5 + k = picture k */
    time_t caps_got, caps_failed, radar_failed;
    time_t latest;                      /* the newest picture there is */
    struct frame fr[RADAR_FRAMES];      /* [0] the oldest */
    int nfr, cur;
    bool playing;
    int64_t next_ms;
    uint32_t *base;                     /* the map without rain (XRGB), RADAR_W x RADAR_H */
    bool base_tried;
    uint32_t *pic;                      /* the map with the current picture */
    int pic_of;                         /* which frame `pic` shows (-2 = remake) */
    /* the place card */
    char filter[48];
    int ptop, phover, pc_hover, pc_down;
    int psb_grab, vsb_grab, hsb_grab;   /* the scroll bars held: the stations' list, the page, the hours (-1 none) */
    struct wlsbar hsb;                  /* the hours' bar lying down, where the last paint put it (n 0: no hours shown) */
    int order[WX_STATIONS + 1], norder;
    /* help */
    struct wlhelp help;
    int help_hover, help_down;
    bool card_on;
    int64_t card_checked;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

/* ================================================================ the map's projection ================================================================ */

/* latitude / longitude (degrees) -> L-EST97 (EPSG:3301) easting / northing in metres: Lambert conformal conic with two standard parallels on GRS80 */
static void lest97(double lat, double lon, double *e, double *n)
{
    const double a = 6378137.0, f = 1 / 298.257222101, ec = sqrt(2 * f - f * f);
    const double p1 = (59 + 20.0 / 60) * M_PI / 180, p2 = 58 * M_PI / 180, p0 = 57.51755393055556 * M_PI / 180, l0 = 24 * M_PI / 180;
    const double E0 = 500000, N0 = 6375000;
#define MM(p) (cos(p) / sqrt(1 - ec * ec * sin(p) * sin(p)))
#define TT(p) (tan(M_PI / 4 - (p) / 2) / pow((1 - ec * sin(p)) / (1 + ec * sin(p)), ec / 2))
    double m1 = MM(p1), m2 = MM(p2), t1 = TT(p1), t2 = TT(p2), t0 = TT(p0);
    double nn = (log(m1) - log(m2)) / (log(t1) - log(t2)), F = m1 / (nn * pow(t1, nn));
    double r0 = a * F * pow(t0, nn);
    double p = lat * M_PI / 180, t = TT(p), r = a * F * pow(t, nn), th = nn * (lon * M_PI / 180 - l0);
#undef MM
#undef TT
    *e = E0 + r * sin(th);
    *n = N0 + r0 - r * cos(th);
}

static bool place_on_map(double lat, double lon, double *x, double *y)
{
    double e, n;
    lest97(lat, lon, &e, &n);
    *x = (e - BOX[0]) / (BOX[2] - BOX[0]) * RADAR_W;
    *y = (BOX[3] - n) / (BOX[3] - BOX[1]) * RADAR_H;
    return *x >= 0 && *y >= 0 && *x < RADAR_W && *y < RADAR_H;
}

/* ================================================================ the desktop card ================================================================ */

static bool card_conf_path(char *out, size_t cap)
{
    const char *own = getenv("MELLAGUI_GADGET_DIR"), *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char dir[PATH_MAX];
    if (own && *own)
        snprintf(dir, sizeof(dir), "%s", own);
    else if (xdg && *xdg)
        snprintf(dir, sizeof(dir), "%s/mellagui/gadgets", xdg);
    else if (home && *home)
        snprintf(dir, sizeof(dir), "%s/.config/mellagui/gadgets", home);
    else
        return false;
    for (char *c = dir + 1;; c++) {
        if (*c == '/' || !*c) {
            char keep = *c;
            *c = 0;
            mkdir(dir, 0700);
            *c = keep;
            if (!keep)
                break;
        }
    }
    return snprintf(out, cap, "%s/weather.conf", dir) < (int)cap;
}

/* the process of the weather card, 0 = none: the card writes its pid into card.pid of the cache (so a card of another session, with another cache, is
 * not ours), and the process must still be "mellagui-gadget weather" */
static int card_pid(void)
{
    char path[PATH_MAX], buf[512];
    wx_cache_path(path, sizeof(path), "card.pid");
    char *t = wx_read_file(path, 64, NULL);
    int pid = t ? atoi(t) : 0;
    free(t);
    if (pid <= 1)
        return 0;
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = 0;
    const char *arg0 = strrchr(buf, '/') ? strrchr(buf, '/') + 1 : buf;
    size_t l0 = strlen(buf);
    return !strcmp(arg0, "mellagui-gadget") && (ssize_t)l0 + 1 < n && !strcmp(buf + l0 + 1, "weather") ? pid : 0;
}

static void card_toggle(struct app *a)
{
    char path[PATH_MAX];
    int pid = card_pid();
    if (pid) {
        if (card_conf_path(path, sizeof(path)))
            unlink(path);
        kill(pid, SIGTERM);
        a->card_on = false;
        say(a, tr("The weather card is off the desktop"));
        return;
    }
    FILE *f = card_conf_path(path, sizeof(path)) ? fopen(path, "w") : NULL;
    if (f) {
        fprintf(f, "# The weather on the desktop, written by mellagui-weather; deleting this file takes the card away for good.\n"
                   "command = mellagui-gadget weather\nautostart = yes\nsize = 270x190\n");
        fclose(f);
    }
    char self[PATH_MAX], prog[PATH_MAX + 32];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[n > 0 ? n : 0] = 0;
    char *slash = strrchr(self, '/');
    if (slash)
        *slash = 0;
    snprintf(prog, sizeof(prog), "%s/mellagui-gadget", self);
    pid_t child = fork();                                       /* now (the compositor reads the file only when it starts) */
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            signal(SIGCHLD, SIG_DFL);
            if (slash && access(prog, X_OK) == 0)
                execl(prog, "mellagui-gadget", "weather", (char *)NULL);
            execlp("mellagui-gadget", "mellagui-gadget", "weather", (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
    a->card_on = true;
    say(a, f ? tr("The weather is now a card on the desktop") : tr("The card shows now, but could not be saved for the next time"));
}

/* ================================================================ the radar's files ================================================================ */

static const char *radar_url(void)
{
    const char *u = getenv("MELLAGUI_WEATHER_RADAR_URL");
    return u && *u ? u : "https://ilmgs.envir.ee/geoserver/ilm/wms";
}

static const char *map_url(void)
{
    const char *u = getenv("MELLAGUI_WEATHER_MAP_URL");
    return u && *u ? u : "https://gsavalik.envir.ee/geoserver/baasandmed/wms";
}

static void frame_file(time_t t, char *out, size_t n)
{
    char name[48];
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(name, sizeof(name), "radar-%Y%m%d%H%M.png", &tm);
    wx_cache_path(out, n, name);
}

static void getmap_url(char *out, size_t n, const char *server, const char *layer, const char *style, time_t t)
{
    char when[48] = "";
    if (t) {
        struct tm tm;
        gmtime_r(&t, &tm);
        strftime(when, sizeof(when), "&TIME=%Y-%m-%dT%H:%M:00Z", &tm);
    }
    snprintf(out, n, "%s?SERVICE=WMS&VERSION=1.1.1&REQUEST=GetMap&LAYERS=%s&STYLES=%s&SRS=EPSG:3301&BBOX=%.2f,%.2f,%.2f,%.2f&WIDTH=%d&HEIGHT=%d"
             "&FORMAT=image/png&TRANSPARENT=true%s", server, layer, style, BOX[0], BOX[1], BOX[2], BOX[3], RADAR_W, RADAR_H, when);
}

/* the newest time of the composite in the capabilities ("<Name>cmp_cap</Name> ... default="2026-12-11T10:05:00Z"") */
static time_t caps_latest(const char *text)
{
    const char *p = text ? strstr(text, "<Name>cmp_cap</Name>") : NULL;
    if (!p)
        p = text ? strstr(text, "<Name>ilm:cmp_cap</Name>") : NULL;
    const char *d = p ? strstr(p, "default=\"") : NULL;
    struct tm tm = { 0 };
    if (!d || sscanf(d + 9, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return timegm(&tm);
}

static void frames_set(struct app *a, time_t latest)
{
    if (latest == a->latest && a->nfr)
        return;
    struct frame old[RADAR_FRAMES];
    memcpy(old, a->fr, sizeof(old));
    a->latest = latest;
    a->nfr = RADAR_FRAMES;
    time_t first = latest - (RADAR_FRAMES - 1) * RADAR_STEP;
    for (int k = 0; k < RADAR_FRAMES; k++) {
        struct frame *f = &a->fr[k];
        memset(f, 0, sizeof(*f));
        f->t = first + (time_t)k * RADAR_STEP;
        for (int j = 0; j < RADAR_FRAMES; j++)                   /* a picture we have already */
            if (old[j].t == f->t && old[j].img.px) {
                *f = old[j];
                old[j].img.px = NULL;
            }
        char path[PATH_MAX];
        frame_file(f->t, path, sizeof(path));
        f->have = access(path, R_OK) == 0;
    }
    for (int j = 0; j < RADAR_FRAMES; j++)
        lm_img_free(&old[j].img);
    a->cur = RADAR_FRAMES - 1;
    a->pic_of = -2;
    char dir[PATH_MAX];                                          /* pictures older than three hours go */
    wx_cache_path(dir, sizeof(dir), "");
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        struct tm tm = { 0 };
        if (sscanf(e->d_name, "radar-%4d%2d%2d%2d%2d.png", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5)
            continue;
        tm.tm_year -= 1900;
        tm.tm_mon -= 1;
        if (timegm(&tm) < latest - 3 * 3600) {
            char p[PATH_MAX + 300];
            snprintf(p, sizeof(p), "%s%s", dir, e->d_name);
            unlink(p);
        }
    }
    if (d)
        closedir(d);
}

static bool fresh_file(const char *path, time_t now, int seconds)
{
    struct stat st;
    return stat(path, &st) == 0 && st.st_size > 0 && now - st.st_mtime < seconds;
}

/* the map without rain: sea and land (the counties' polygons filled), the counties' borders, and grey where the radars do not reach */
static void base_make(struct app *a)
{
    static const char *const NAMES[3] = { "map-reach.png", "map-borders.png", "map-land.png" };
    struct lm_image im[3];
    memset(im, 0, sizeof(im));
    for (int k = 0; k < 3; k++) {
        char path[PATH_MAX], err[128];
        wx_cache_path(path, sizeof(path), NAMES[k]);
        if (lm_img_load_alpha(path, &im[k], err, sizeof(err)) < 0 || im[k].w != RADAR_W || im[k].h != RADAR_H)
            lm_img_free(&im[k]);
    }
    if (im[2].px || im[0].px) {
        free(a->base);
        a->base = malloc((size_t)RADAR_W * RADAR_H * 4);
    }
    for (int i = 0; a->base && i < RADAR_W * RADAR_H; i++) {
        double land = im[2].px ? (im[2].px[i] >> 24) / 255.0 : 0;
        uint32_t out = lm_mix_rgb(0xcfe0ec, 0xf3f1e7, land);
        if (im[1].px)
            out = lm_mix_rgb(out, 0x5a5f66, (im[1].px[i] >> 24) / 255.0 * 0.8);
        if (im[0].px)
            out = lm_mix_rgb(out, 0x9aa0a8, (im[0].px[i] >> 24) / 255.0 * 0.45);
        a->base[i] = out;
    }
    for (int k = 0; k < 3; k++)
        lm_img_free(&im[k]);
    a->pic_of = -2;
}

static void radar_tick(struct app *a, time_t now)
{
    if (a->rf.pid > 0) {
        int r = wx_fetch_poll(&a->rf);
        if (r == 0)
            return;
        int kind = a->rf_kind;
        a->rf_kind = 0;
        a->win.redraw = true;
        if (r < 0) {
            if (kind == 1)
                a->caps_failed = now;
            else
                a->radar_failed = now;
            return;
        }
        if (kind == 1) {
            char path[PATH_MAX];
            wx_cache_path(path, sizeof(path), "radar-index.xml");
            char *t = wx_read_file(path, 4u << 20, NULL);
            time_t latest = caps_latest(t);
            free(t);
            if (latest) {
                a->caps_got = now;
                frames_set(a, latest);
            } else {
                a->caps_failed = now;
            }
        } else if (kind >= 2 && kind <= 4) {
            base_make(a);
        } else if (kind >= 5 && kind - 5 < a->nfr) {
            a->fr[kind - 5].have = true;
        }
    }
    if (a->view != V_RADAR && a->latest)                            /* the pictures are fetched only for the radar's view (the index once at the start) */
        return;
    if (a->radar_failed && now - a->radar_failed < 60)
        return;
    char path[PATH_MAX], url[1024];
    wx_cache_path(path, sizeof(path), "radar-index.xml");
    if ((!a->caps_got || now - a->caps_got >= 300) && (!a->caps_failed || now - a->caps_failed >= 120)) {
        if (fresh_file(path, now, 300) && !a->caps_got) {           /* another window fetched it a moment ago */
            char *t = wx_read_file(path, 4u << 20, NULL);
            time_t latest = caps_latest(t);
            free(t);
            if (latest) {
                a->caps_got = now;
                frames_set(a, latest);
                return;
            }
        }
        snprintf(url, sizeof(url), "%s?service=WMS&version=1.1.1&request=GetCapabilities", radar_url());
        if (wx_fetch_start(&a->rf, url, path, 30))
            a->rf_kind = 1;
        return;
    }
    if (a->view != V_RADAR)
        return;
    static const char *const NAMES[3] = { "map-reach.png", "map-borders.png", "map-land.png" };
    for (int k = 0; k < 3; k++) {
        wx_cache_path(path, sizeof(path), NAMES[k]);
        if (!fresh_file(path, now, 30 * 86400)) {
            if (k == 0)
                getmap_url(url, sizeof(url), radar_url(), "ilm:ilm_alus_radar", "", 0);
            else
                getmap_url(url, sizeof(url), map_url(), "baasandmed:ehak_maakond", k == 1 ? "piirid_tume" : "", 0);
            if (wx_fetch_start(&a->rf, url, path, 40))
                a->rf_kind = 2 + k;
            return;
        }
    }
    if (!a->base && !a->base_tried) {
        a->base_tried = true;
        base_make(a);
    }
    for (int k = a->nfr - 1; k >= 0; k--) {                         /* the newest first */
        if (a->fr[k].have)
            continue;
        frame_file(a->fr[k].t, path, sizeof(path));
        getmap_url(url, sizeof(url), radar_url(), "ilm:cmp_cap", "", a->fr[k].t);
        if (wx_fetch_start(&a->rf, url, path, 40))
            a->rf_kind = 5 + k;
        return;
    }
}

static int frames_ready(const struct app *a)
{
    int n = 0;
    for (int k = 0; k < a->nfr; k++)
        n += a->fr[k].have;
    return n;
}

/* the picture of frame k over the map, in a->pic */
static bool radar_picture(struct app *a, int k)
{
    if (!a->base || k < 0 || k >= a->nfr)
        return false;
    if (a->pic_of == k && a->pic)
        return true;
    struct frame *f = &a->fr[k];
    if (f->have && !f->img.px) {
        char path[PATH_MAX], err[128];
        frame_file(f->t, path, sizeof(path));
        if (lm_img_load_alpha(path, &f->img, err, sizeof(err)) < 0 || f->img.w != RADAR_W || f->img.h != RADAR_H) {
            lm_img_free(&f->img);
            f->have = false;
            unlink(path);
        }
    }
    if (!a->pic)
        a->pic = malloc((size_t)RADAR_W * RADAR_H * 4);
    if (!a->pic)
        return false;
    memcpy(a->pic, a->base, (size_t)RADAR_W * RADAR_H * 4);
    if (f->img.px)
        for (int i = 0; i < RADAR_W * RADAR_H; i++) {
            uint32_t s = f->img.px[i], al = s >> 24;
            if (al)
                a->pic[i] = lm_mix_rgb(a->pic[i], s & 0xffffff, al / 255.0);
        }
    a->pic_of = k;
    return true;
}

/* ================================================================ painting ================================================================ */

static int content_x(void) { return WLRAIL_W + PAD; }

static void clock_text(time_t t, char *out, size_t n)
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, n, "%H:%M", &tm);
}

static void day_name(const char *date, char *out, size_t n, bool longer)
{
    struct tm tm = { 0 };
    if (sscanf(date, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3) {
        snprintf(out, n, "%s", date);
        return;
    }
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_hour = 12;
    tm.tm_isdst = -1;
    time_t t = mktime(&tm), now = time(NULL);
    struct tm today;
    localtime_r(&now, &today);
    localtime_r(&t, &tm);
    int diff = (int)lround(difftime(t, now) / 86400.0 + (12 - today.tm_hour) / 24.0);
    if (diff == 0 && !longer)
        snprintf(out, n, tr("Today"));
    else if (diff == 1 && !longer)
        snprintf(out, n, tr("Tomorrow"));
    else
        strftime(out, n, longer ? "%A %e %B" : "%A", &tm);
}

static uint32_t temp_colour(double t)
{
    return isnan(t) ? lm_theme.text_dim : t < 0 ? 0x3b8ee8 : t >= 25 ? 0xe03131 : 0xe8790c;
}

static uint32_t level_colour(int level)
{
    return level >= 3 ? 0xe03131 : level == 2 ? 0xf08c00 : 0xf2c200;
}

/* the words of `s` in lines of at most `width` pixels: each line's start and length; returns how many */
static int wrap(const char *s, int width, const char **start, int *len, int max)
{
    int n = 0;
    while (*s && n < max) {
        while (*s == ' ')
            s++;
        if (!*s)
            break;
        const char *p = s, *fit = NULL;
        char buf[512];
        for (;;) {
            const char *e = p;
            while (*e && *e != ' ')
                e++;
            int l = (int)(e - s);
            if (l >= (int)sizeof(buf))
                l = (int)sizeof(buf) - 1;
            memcpy(buf, s, (size_t)l);
            buf[l] = 0;
            if (lm_font_text_width(buf) > width && fit)
                break;
            fit = e;
            if (!*e)
                break;
            p = e + 1;
        }
        start[n] = s;
        len[n] = (int)(fit - s);
        n++;
        s = fit;
    }
    return n;
}

static void text_n(struct wlwin *w, int x, int y, const char *s, int len, uint32_t c, int maxw)
{
    char buf[512];
    snprintf(buf, sizeof(buf), "%.*s", LM_MIN(len, (int)sizeof(buf) - 1), s);
    wlwin_text(w, x, y, buf, 1, c, maxw);
}

static void wind_arrow(struct wlwin *w, int cx, int cy, double deg, int r, uint32_t c)
{
    if (isnan(deg))
        return;
    double a = (deg + 90) * M_PI / 180;                             /* it blows from `deg`: the arrow points the other way (screen y down) */
    double dx = cos(a), dy = sin(a);
    int hx = (int)lround(cx + dx * r), hy = (int)lround(cy + dy * r), tx = (int)lround(cx - dx * r), ty = (int)lround(cy - dy * r);
    wlrail_line(w, tx, ty, hx, hy, 2, c);
    double l = r * 0.75;
    for (int s = -1; s <= 1; s += 2) {
        double b = a + M_PI + s * 0.5;
        wlrail_line(w, hx, hy, (int)lround(hx + cos(b) * l), (int)lround(hy + sin(b) * l), 2, c);
    }
}

static void stat_line(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[300], when[16] = "";
    if (a->wx.data.got_obs)
        clock_text(a->wx.data.got_obs, when, sizeof(when));
    const struct wx_data *d = &a->wx.data;
    char st[120] = "";
    if (d->has_obs)
        snprintf(st, sizeof(st), tr("   Station %s, %.0f km"), d->obs.station, d->obs.dist_km);
    snprintf(line, sizeof(line), tr("%s%s%s%s   Estonian Weather Service%s"), a->wx.place.name, st, when[0] ? tr("   Fetched ") : "", when,
             wx_busy(&a->wx) || a->rf.pid > 0 ? tr("   Fetching...") : "");
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, lm_theme.text_soft, w->bw - WLRAIL_W - 24);
}

/* the warnings' strip at the top of the "now" view; returns its height */
static int warn_strip(struct app *a, int y)
{
    struct wlwin *w = &a->win;
    const struct wx_data *d = &a->wx.data;
    char date[16];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(date, sizeof(date), "%Y-%m-%d", &tm);
    int level = wx_level(d, date), land = 0;
    for (int i = 0; i < d->nwarn; i++)
        land += !d->warn[i].sea;
    if (!level && !land)
        return 0;
    int x = content_x(), wd = w->bw - x - PAD, h = LM_FONT_H + 14;
    wlwin_round_fill(w, x, y, wd, h, h / 2, level_colour(level ? level : 1));
    char line[600];
    const struct wx_warn *first = NULL;
    for (int i = 0; i < d->nwarn && !first; i++)
        if (!d->warn[i].sea)
            first = &d->warn[i];
    if (first)
        snprintf(line, sizeof(line), land > 1 ? tr("Warnings: %s - %s") : tr("Warning: %s - %s"), first->area, first->text);
    else
        snprintf(line, sizeof(line), level >= 3 ? tr("A red warning for this place today. Press W for the warnings.") : level == 2 ? tr("An orange warning for this place today. Press W for the warnings.") : tr("A yellow warning for this place today. Press W for the warnings."));
    wlwin_text_bold(w, x + 14, y + 7, line, 1, 0x1a1a1a, wd - 28);
    return h + 12;
}

static void paint_now(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct wx_data *d = &a->wx.data;
    time_t now = time(NULL);
    int x0 = content_x(), y = PAD, right = w->bw - PAD;
    y += warn_strip(a, y);
    if (!d->has_obs && !d->nhour) {
        wlwin_text_sized(w, x0, y + 20, wx_busy(&a->wx) ? tr("Fetching the weather...") : tr("No weather yet: the service did not answer."), 1.4, false, lm_theme.text_dim, right - x0);
        return;
    }
    char phen[48], t[16];
    double temp = wx_temp_now(d, now, phen, sizeof(phen));
    int strength;
    enum wx_icon ic = wx_icon_of(phen, &strength);
    bool night = wx_is_night(&a->wx.place, now);
    int big = 104;
    wx_draw_icon(w, x0 + big / 2, y + big / 2 + 4, big, ic, strength, night, lm_theme.background);
    wx_temp_text(temp, t, sizeof(t));
    int tx = x0 + big + 18;
    wlwin_text_sized(w, tx, y + 4, t, 3.6, true, temp_colour(temp), 0);
    int ty = y + 4 + (int)(LM_FONT_H * 3.6) + 4;
    wlwin_text_sized(w, tx, ty, phen[0] ? phen : "-", 1.25, false, lm_theme.text, right - tx);
    int h = wx_hour_now(d, now);
    double wind = d->has_obs && !isnan(d->obs.wind) ? d->obs.wind : h >= 0 ? d->hour[h].wind : NAN;
    double feels = wx_feels(temp, wind);
    if (!isnan(feels) && lround(feels) != lround(temp)) {
        char f[64], ft[16];
        wx_temp_text(feels, ft, sizeof(ft));
        snprintf(f, sizeof(f), tr("Feels like %s"), ft);
        wlwin_text(w, tx, ty + (int)(LM_FONT_H * 1.25) + 6, f, 1, lm_theme.text_dim, right - tx);
    }
    /* the details at the right */
    int dx = LM_MAX(tx + 220, x0 + (right - x0) / 2), dy = y + 6, lh = LM_FONT_H + 8;
    char v[8][96];
    const char *k[8];
    int n = 0;
    double gust = d->has_obs && !isnan(d->obs.gust) ? d->obs.gust : h >= 0 ? d->hour[h].gust : NAN;
    double wdir = d->has_obs && !isnan(d->obs.wdir) ? d->obs.wdir : h >= 0 ? d->hour[h].wdir : NAN;
    if (!isnan(wind)) {
        k[n] = tr("Wind");
        if (!isnan(gust))
            snprintf(v[n++], 96, "%.0f m/s %s, gusts %.0f", wind, wx_compass(wdir), gust);
        else
            snprintf(v[n++], 96, "%.0f m/s %s", wind, wx_compass(wdir));
    }
    if (d->has_obs && !isnan(d->obs.hum)) {
        k[n] = tr("Humidity");
        snprintf(v[n++], 96, "%.0f %%", d->obs.hum);
    }
    double pr = d->has_obs && !isnan(d->obs.pressure) ? d->obs.pressure : h >= 0 ? d->hour[h].pressure : NAN;
    if (!isnan(pr)) {
        k[n] = tr("Pressure");
        snprintf(v[n++], 96, "%.0f hPa", pr);
    }
    if (d->has_obs && !isnan(d->obs.vis)) {
        k[n] = tr("Visibility");
        snprintf(v[n++], 96, "%.0f km", d->obs.vis);
    }
    if (d->has_obs && !isnan(d->obs.precip)) {
        k[n] = tr("Precipitation");
        snprintf(v[n++], 96, tr("%.1f mm in the last hour"), d->obs.precip);
    }
    int rise, set;
    if (sun_events(now, a->wx.place.lat, a->wx.place.lon, &rise, &set)) {
        k[n] = tr("Sun");
        snprintf(v[n++], 96, "up %02d:%02d, down %02d:%02d", rise / 60, rise % 60, set / 60, set % 60);
    }
    if (d->has_obs && !isnan(d->obs.water)) {
        k[n] = tr("Water");
        char wt[16];
        wx_temp_text(d->obs.water, wt, sizeof(wt));
        snprintf(v[n++], 96, "%s", wt);
    }
    for (int i = 0; i < n; i++) {
        wlwin_text(w, dx, dy + i * lh, k[i], 1, lm_theme.text_dim, 0);
        wlwin_text(w, dx + 110, dy + i * lh, v[i], 1, lm_theme.text, right - dx - 110);
    }
    y += LM_MAX(big + 16, n * lh + 12) + 6;
    /* the hours */
    a->hsb.n = 0;
    int first = h >= 0 ? h : 0;
    if (d->nhour > first) {
        int top = y, area_w = right - x0, cols = LM_MAX(1, area_w / COL_W);
        a->hscroll = LM_CLAMP(a->hscroll, 0, LM_MAX(0, d->nhour - first - cols));
        int i0 = first + a->hscroll, i1 = LM_MIN(d->nhour, i0 + cols);
        /* a bar lying down under the hours when they do not all fit: the card grows by it */
        a->hsb = (struct wlsbar){ x0, top + 248, area_w, wlsbar_w(), d->nhour - first, cols, a->hscroll };
        struct wlsbar hf = wlsbar_flip(&a->hsb);
        int card_h = 250 + (wlsbar_on(&hf) ? wlsbar_w() + 2 : 0);
        wlwin_round_fill(w, x0 - 8, top, area_w + 16, card_h, 12, lm_theme.card);
        wlsbar_h_paint(w, &a->hsb, a->hsb_grab >= 0 || (a->has_pointer && a->prompt == P_NONE && wlsbar_h_has(&a->hsb, a->px, a->py)));
        double lo = 1e9, hi = -1e9, pmax = 1.0;
        for (int i = i0; i < i1; i++) {
            if (!isnan(d->hour[i].temp)) {
                lo = LM_MIN(lo, d->hour[i].temp);
                hi = LM_MAX(hi, d->hour[i].temp);
            }
            if (!isnan(d->hour[i].precip))
                pmax = LM_MAX(pmax, d->hour[i].precip);
        }
        if (hi - lo < 4) {
            double mid = (hi + lo) / 2;
            lo = mid - 2;
            hi = mid + 2;
        }
        int ty0 = top + 82, th = 56, py0 = top + 160, ph = 34;
        int prevx = 0, prevy = 0;
        double prevt = NAN;
        for (int i = i0; i < i1; i++) {
            const struct wx_hour *o = &d->hour[i];
            int cx = x0 + (i - i0) * COL_W + COL_W / 2;
            struct tm tm;
            localtime_r(&o->t, &tm);
            char hl[16];
            if (i == first && a->hscroll == 0)
                snprintf(hl, sizeof(hl), tr("Now"));
            else
                snprintf(hl, sizeof(hl), "%02d", tm.tm_hour);
            if (tm.tm_hour == 0 && i > i0) {
                wlwin_fill(w, cx - COL_W / 2, top + 6, 1, 238, lm_theme.divider);
                char dn[32];
                strftime(dn, sizeof(dn), "%a", &tm);
                wlwin_text_small(w, cx - COL_W / 2 + 4, top + 6, dn, 0.8, lm_theme.accent, COL_W);
            }
            wlwin_text(w, cx - lm_font_text_width(hl) / 2, top + 20, hl, 1, i == first ? lm_theme.text_bright : lm_theme.text_dim, 0);
            int s;
            enum wx_icon hic = wx_icon_of(o->phen, &s);
            wx_draw_icon(w, cx, top + 54, 30, hic, s, wx_is_night(&a->wx.place, o->t + 1800), lm_theme.card);
            if (!isnan(o->temp)) {
                int yy = ty0 + th - (int)lround((o->temp - lo) / (hi - lo) * th);
                if (!isnan(prevt))
                    wlrail_line(w, prevx, prevy, cx, yy, 2, temp_colour((prevt + o->temp) / 2));
                wlwin_round_fill(w, cx - 3, yy - 3, 6, 6, 3, temp_colour(o->temp));
                char tt[16];
                wx_temp_text(o->temp, tt, sizeof(tt));
                wlwin_text_small(w, cx - lm_font_text_width(tt) * 4 / 10, yy - LM_FONT_H - 2, tt, 0.8, lm_theme.text, 0);
                prevx = cx;
                prevy = yy;
                prevt = o->temp;
            }
            if (!isnan(o->precip) && o->precip > 0) {
                int bh = LM_MAX(2, (int)lround(o->precip / pmax * ph));
                wlwin_round_fill(w, cx - 9, py0 + ph - bh, 18, bh, 3, 0x4dabf7);
                char pt[16];
                snprintf(pt, sizeof(pt), "%.1f", o->precip);
                wlwin_text_small(w, cx - lm_font_text_width(pt) * 4 / 10, py0 + ph + 2, pt, 0.75, lm_theme.text_dim, 0);
            }
            if (!isnan(o->wind)) {
                wind_arrow(w, cx, top + 230, o->wdir, 7, lm_theme.text_dim);
                char ws[16];
                snprintf(ws, sizeof(ws), "%.0f", o->wind);
                wlwin_text_small(w, cx + 10, top + 223, ws, 0.75, lm_theme.text_soft, 0);
            }
        }
        wlwin_text_small(w, x0 - 4, py0 + ph - LM_FONT_H + 2, tr("mm"), 0.7, lm_theme.text_dim, 0);
        wlwin_text_small(w, x0 - 4, top + 223, "m/s", 0.7, lm_theme.text_dim, 0);
        if (a->hscroll > 0)
            wlwin_text_bold(w, x0 - 4, top + 54 - LM_FONT_H / 2, "<", 1, lm_theme.accent, 0);
        if (i1 < d->nhour)
            wlwin_text_bold(w, right - 4, top + 54 - LM_FONT_H / 2, ">", 1, lm_theme.accent, 0);
        y = top + card_h + 14;
    } else if (d->hours_failed) {
        wlwin_text(w, x0, y, tr("The hours are known only for places in Estonia."), 1, lm_theme.text_dim, right - x0);
        y += LM_FONT_H + 14;
    }
    /* the days, small */
    int room = w->bh - STAT_H - PAD - y;
    if (d->nday && room >= 92) {
        int n4 = LM_MIN(d->nday, WX_DAYS), gap = 10, tw = (right - x0 + 16 - gap * (n4 - 1)) / n4;
        for (int i = 0; i < n4; i++) {
            const struct wx_day *dd = &d->day[i];
            int bx = x0 - 8 + i * (tw + gap);
            wlwin_round_fill(w, bx, y, tw, 84, 12, lm_theme.card);
            char dn[40];
            day_name(dd->date, dn, sizeof(dn), false);
            wlwin_text_bold(w, bx + 12, y + 8, dn, 1, lm_theme.text, tw - 24);
            for (int part = 0; part < 2; part++) {
                const struct wx_half *hf = part ? &dd->day : &dd->night;
                if (!hf->has)
                    continue;
                int s;
                enum wx_icon hic = wx_icon_of(hf->phen, &s);
                int ix = bx + 26 + part * (tw / 2);
                wx_draw_icon(w, ix, y + 52, 32, hic, s, !part, lm_theme.card);
                char tt[16];
                wx_temp_text(part ? hf->tmax : hf->tmin, tt, sizeof(tt));
                wlwin_text_bold(w, ix + 22, y + 44, tt, 1, temp_colour(part ? hf->tmax : hf->tmin), 0);
            }
        }
    }
}

/* the scroll bar of a page that scrolls (the days, the warnings): at the window's right */
static void page_sbar(const struct app *a, struct wlsbar *sb)
{
    int h = a->win.bh - STAT_H - 2 * 6;
    *sb = (struct wlsbar){ a->win.bw - wlsbar_w() - 2, 6, wlsbar_w(), h, a->vmax + h, h, a->vscroll };
}

static bool page_scrolls(const struct app *a) { return a->view == V_DAYS || a->view == V_WARN; }

static void paint_days(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct wx_data *d = &a->wx.data;
    int x0 = content_x(), right = w->bw - PAD - wlsbar_w(), y = PAD - a->vscroll, start = y;
    if (!d->nday) {
        wlwin_text_sized(w, x0, PAD + 20, wx_busy(&a->wx) ? tr("Fetching the forecast...") : tr("No forecast yet."), 1.4, false, lm_theme.text_dim, right - x0);
        a->vmax = 0;
        return;
    }
    int colw = (right - x0 - 16) / 2;
    for (int i = 0; i < d->nday; i++) {
        const struct wx_day *dd = &d->day[i];
        char dn[64];
        day_name(dd->date, dn, sizeof(dn), true);
        int lv = wx_level(d, dd->date);
        wlwin_text_sized(w, x0, y, dn, 1.3, true, lm_theme.text_bright, right - x0);
        if (lv) {
            const char *lt = lv >= 3 ? tr("Red warning") : lv == 2 ? tr("Orange warning") : tr("Yellow warning");
            int lw = lm_font_text_width(lt) + 20, lx = x0 + wlwin_text_sized_w(w, dn, 1.3, true) + 14;
            wlwin_round_fill(w, lx, y + 2, lw, LM_FONT_H + 6, (LM_FONT_H + 6) / 2, level_colour(lv));
            wlwin_text(w, lx + 10, y + 5, lt, 1, 0x1a1a1a, 0);
        }
        y += (int)(LM_FONT_H * 1.3) + 10;
        int hmax = 0;
        for (int part = 0; part < 2; part++) {
            const struct wx_half *hf = part ? &dd->day : &dd->night;
            int bx = x0 + part * (colw + 16);
            if (!hf->has)
                continue;
            const char *ls[24];
            int ll[24];
            int nl = wrap(hf->text, colw - 28, ls, ll, 24);
            int bh = 86 + nl * (LM_FONT_H + 3) + 10;
            wlwin_round_fill(w, bx, y, colw, bh, 12, lm_theme.card);
            int s;
            enum wx_icon hic = wx_icon_of(hf->phen, &s);
            wx_draw_icon(w, bx + 40, y + 40, 52, hic, s, !part, lm_theme.card);
            wlwin_text(w, bx + 80, y + 14, part ? tr("Day") : tr("Night"), 1, lm_theme.text_dim, 0);
            char tr[48], t1[16], t2[16];
            wx_temp_text(hf->tmin, t1, sizeof(t1));
            wx_temp_text(hf->tmax, t2, sizeof(t2));
            snprintf(tr, sizeof(tr), "%s .. %s", t1, t2);
            wlwin_text_sized(w, bx + 80, y + 32, tr, 1.3, true, temp_colour(part ? hf->tmax : hf->tmin), 0);
            wlwin_text(w, bx + 80, y + 58, hf->phen, 1, lm_theme.text, colw - 92);
            for (int k = 0; k < nl; k++)
                text_n(w, bx + 14, y + 86 + k * (LM_FONT_H + 3), ls[k], ll[k], lm_theme.text_soft, colw - 28);
            hmax = LM_MAX(hmax, bh);
        }
        y += hmax + 22;
    }
    a->vmax = LM_MAX(0, (y - start) - (w->bh - STAT_H - PAD));
}

static void paint_warn(struct app *a)
{
    struct wlwin *w = &a->win;
    const struct wx_data *d = &a->wx.data;
    int x0 = content_x(), right = w->bw - PAD - wlsbar_w(), y = PAD - a->vscroll, start = y;
    wlwin_text_sized(w, x0, y, tr("Warnings"), 1.5, true, lm_theme.text_bright, 0);
    y += (int)(LM_FONT_H * 1.5) + 12;
    bool any_level = false;
    for (int i = 0; i < d->nlevel; i++)
        if (d->level[i] > 0) {
            char dn[64], line[160];
            day_name(d->level_date[i], dn, sizeof(dn), false);
            snprintf(line, sizeof(line), d->level[i] >= 3 ? tr("%s: a red warning at %s") : d->level[i] == 2 ? tr("%s: an orange warning at %s") : tr("%s: a yellow warning at %s"), dn, a->wx.place.name);
            wlwin_round_fill(w, x0, y + 3, 12, 12, 6, level_colour(d->level[i]));
            wlwin_text(w, x0 + 20, y, line, 1, lm_theme.text, right - x0 - 20);
            y += LM_FONT_H + 8;
            any_level = true;
        }
    if (any_level)
        y += 10;
    if (!d->nwarn) {
        wlwin_text(w, x0, y, d->got_warn ? tr("No warnings are in force.") : tr("The warnings have not been fetched yet."), 1, lm_theme.text_dim, right - x0);
        a->vmax = 0;
        return;
    }
    bool sea_head = false;
    for (int i = 0; i < d->nwarn; i++) {
        const struct wx_warn *o = &d->warn[i];
        if (o->sea && !sea_head) {
            sea_head = true;
            y += 8;
            wlwin_text_bold(w, x0, y, tr("At sea and on the lakes"), 1, lm_theme.text_dim, 0);
            y += LM_FONT_H + 10;
        }
        const char *ls[16];
        int ll[16];
        int nl = wrap(o->text, right - x0 - 36, ls, ll, 16);
        int bh = 16 + LM_FONT_H + 6 + nl * (LM_FONT_H + 3) + 10;
        wlwin_round_fill(w, x0, y, right - x0, bh, 12, lm_theme.card);
        wlwin_fill(w, x0 + 6, y + 10, 4, bh - 20, o->sea ? 0x4dabf7 : 0xf2c200);
        char when[32] = "";
        if (o->t) {
            struct tm tm;
            localtime_r(&o->t, &tm);
            strftime(when, sizeof(when), "issued %e %b %H:%M", &tm);
        }
        wlwin_text_bold(w, x0 + 20, y + 10, o->area, 1, lm_theme.text, right - x0 - 200);
        wlwin_text(w, right - 16 - lm_font_text_width(when), y + 10, when, 1, lm_theme.text_dim, 0);
        for (int k = 0; k < nl; k++)
            text_n(w, x0 + 20, y + 16 + LM_FONT_H + 6 + k * (LM_FONT_H + 3), ls[k], ll[k], lm_theme.text_soft, right - x0 - 36);
        y += bh + 10;
    }
    a->vmax = LM_MAX(0, (y - start) - (w->bh - STAT_H - PAD));
}

/* where the radar's picture is drawn */
static void radar_rect(const struct app *a, int *x, int *y, int *wd, int *ht)
{
    int x0 = content_x(), top = PAD + LM_FONT_H * 2 + 16, aw = a->win.bw - PAD - x0, ah = a->win.bh - STAT_H - PAD - top;
    double s = LM_MIN((double)aw / RADAR_W, (double)ah / RADAR_H);
    *wd = LM_MAX(1, (int)(RADAR_W * s));
    *ht = LM_MAX(1, (int)(RADAR_H * s));
    *x = x0 + (aw - *wd) / 2;
    *y = top;
}

static void paint_radar(struct app *a)
{
    struct wlwin *w = &a->win;
    int x0 = content_x(), right = w->bw - PAD;
    wlwin_text_sized(w, x0, PAD - 4, tr("Rain radar"), 1.5, true, lm_theme.text_bright, 0);
    int rx, ry, rw, rh;
    radar_rect(a, &rx, &ry, &rw, &rh);
    int ready = frames_ready(a);
    char line[160];
    if (a->nfr && a->cur >= 0 && a->cur < a->nfr) {
        char ct[16];
        clock_text(a->fr[a->cur].t, ct, sizeof(ct));
        snprintf(line, sizeof(line), tr("%s   %s   picture %d of %d%s"), ct, a->playing ? tr("Playing (Space stops)") : tr("Stopped (Space plays, Left / Right step)"), a->cur + 1, a->nfr,
                 ready < a->nfr ? tr("   fetching the rest...") : "");
    } else {
        snprintf(line, sizeof(line), "%s", a->rf.pid > 0 ? tr("Fetching the radar...") : tr("The radar's pictures could not be fetched."));
    }
    wlwin_text(w, x0 + 170, PAD + 4, line, 1, lm_theme.text_soft, right - x0 - 170);
    if (!a->base || !radar_picture(a, a->cur)) {
        wlwin_round_fill(w, rx, ry, rw, rh, 12, lm_theme.card);
        wlwin_text(w, rx + 20, ry + 20, a->rf.pid > 0 || !a->base_tried ? tr("Fetching the map...") : tr("No map."), 1, lm_theme.text_dim, rw - 40);
        return;
    }
    wlwin_blit(w, rx, ry, rw, rh, a->pic, RADAR_W, RADAR_H, RADAR_W);
    double mx, my;
    if (place_on_map(a->wx.place.lat, a->wx.place.lon, &mx, &my)) {
        int px = rx + (int)lround(mx * rw / RADAR_W), py = ry + (int)lround(my * rh / RADAR_H);
        wlwin_round_fill(w, px - 7, py - 7, 14, 14, 7, 0x1a1a1a);
        wlwin_round_fill(w, px - 5, py - 5, 10, 10, 5, 0xff3b30);
        wlwin_text_bold(w, px + 10, py - LM_FONT_H / 2, a->wx.place.name, 1, 0x1a1a1a, 0);
    }
    /* the time line under the picture: a tick a picture, the current one lit */
    int ty = ry + rh + 6;
    if (ty + 8 < w->bh - STAT_H && a->nfr) {
        int step = rw / a->nfr;
        for (int k = 0; k < a->nfr; k++)
            wlwin_round_fill(w, rx + k * step + 2, ty, step - 4, 6, 3, k == a->cur ? lm_theme.accent : a->fr[k].have ? lm_theme.control : lm_theme.control_idle);
    }
}

/* ---- the rail ---- */

static void ic_now(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 5, cy - 5, 10, 10, 5, c);
    for (int k = 0; k < 8; k++) {
        double an = k * M_PI / 4;
        wlrail_line(w, cx + (int)lround(cos(an) * 7), cy + (int)lround(sin(an) * 7), cx + (int)lround(cos(an) * 9), cy + (int)lround(sin(an) * 9), 2, c);
    }
}

static void ic_days(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 8, cy - 7, 16, 15, 3, c);
    wlwin_fill(w, cx - 6, cy - 3, 12, 9, bg);
    for (int k = 0; k < 4; k++)
        wlwin_fill(w, cx - 5 + (k % 2) * 6, cy - 2 + (k / 2) * 4, 4, 3, c);
}

static void ic_radar(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 8, cy - 8, 16, 16, 8, c);
    wlwin_round_fill(w, cx - 6, cy - 6, 12, 12, 6, bg);
    wlwin_round_fill(w, cx - 3, cy - 3, 6, 6, 3, c);
    wlrail_line(w, cx, cy, cx + 7, cy - 6, 2, c);
}

static void ic_warn(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx, cy - 8, cx - 8, cy + 7, 2, c);
    wlrail_line(w, cx, cy - 8, cx + 8, cy + 7, 2, c);
    wlrail_line(w, cx - 8, cy + 7, cx + 8, cy + 7, 2, c);
    wlwin_fill(w, cx - 1, cy - 3, 2, 5, c);
    wlwin_fill(w, cx - 1, cy + 4, 2, 2, c);
}

static void ic_place(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 6, cy - 9, 12, 12, 6, c);
    wlrail_line(w, cx - 5, cy - 1, cx, cy + 8, 2, c);
    wlrail_line(w, cx + 5, cy - 1, cx, cy + 8, 2, c);
    wlwin_round_fill(w, cx - 2, cy - 5, 4, 4, 2, bg);
}

static void ic_card(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 7, 18, 14, 3, c);
    wlwin_round_fill(w, cx - 7, cy - 5, 14, 10, 2, bg);
    wlwin_round_fill(w, cx - 5, cy - 3, 5, 5, 2, c);
    wlwin_fill(w, cx + 1, cy - 2, 4, 1, c);
    wlwin_fill(w, cx + 1, cy + 1, 4, 1, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { N_("Now  N"), N_("Four days  D"), N_("Rain radar  R"), N_("Warnings  W"), N_("Place  P"), N_("Card on the desktop  C"), N_("Fetch again  F5"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_now, ic_days, ic_radar, ic_warn, ic_place, ic_card, wlrail_ic_again, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_amber, lm_theme.btn_blue, lm_theme.btn_teal, lm_theme.btn_red, lm_theme.btn_purple, lm_theme.btn_green, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_teal_lit, lm_theme.btn_red_lit, lm_theme.btn_purple_lit, lm_theme.btn_green_lit,
                                     lm_theme.btn_slate_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .lit = (i < V_COUNT && (int)a->view == i) || (i == B_CARD && a->card_on), .gap = i == B_PLACE, .bottom = i == B_HELP };
}

/* ---- the place card ---- */

static void place_order(struct app *a)
{
    const struct wx_data *d = &a->wx.data;
    a->norder = 0;
    a->order[a->norder++] = -1;                                         /* the time zone's place */
    int tmp[WX_STATIONS], n = 0;
    for (int i = 0; i < d->nst; i++) {
        if (a->filter[0] && !strcasestr(d->st[i].name, a->filter))
            continue;
        tmp[n++] = i;
    }
    for (int i = 1; i < n; i++)                                         /* by name */
        for (int j = i; j > 0 && strcasecmp(d->st[tmp[j - 1]].name, d->st[tmp[j]].name) > 0; j--) {
            int t = tmp[j];
            tmp[j] = tmp[j - 1];
            tmp[j - 1] = t;
        }
    for (int i = 0; i < n; i++)
        a->order[a->norder++] = tmp[i];
}

static void place_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(520, a->win.bw - 16);
    c->h = LM_MIN(560, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static int place_rows(const struct wlcard *c) { return LM_MAX(1, (c->h - 90 - WLCARD_BTN_H - WLCARD_PAD - 10) / 26); }

/* the stations' scroll bar, at the list's right */
static void place_sbar(const struct app *a, const struct wlcard *c, struct wlsbar *sb)
{
    int rows = place_rows(c);
    *sb = (struct wlsbar){ c->x + c->w - WLCARD_PAD - wlsbar_w() + 6, c->y + 84, wlsbar_w(), rows * 26, a->norder, rows, a->ptop };
}

/* the right edge of the list's rows (they end before the scroll bar when there is one) */
static int place_right(const struct app *a, const struct wlcard *c)
{
    struct wlsbar sb;
    place_sbar(a, c, &sb);
    return c->x + c->w - WLCARD_PAD - (wlsbar_on(&sb) ? wlsbar_w() : 0);
}

static int place_at(const struct app *a, const struct wlcard *c, double px, double py)
{
    int y0 = c->y + 84, rows = place_rows(c);
    if (px < c->x + WLCARD_PAD || px >= place_right(a, c) || py < y0 || py >= y0 + rows * 26)
        return -1;
    int k = a->ptop + (int)((py - y0) / 26);
    return k < a->norder ? k : -1;
}

static void paint_place(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    place_rect(a, &c);
    wlcard_frame(w, &c, c.w, c.h, tr("Whose weather?"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    char line[120];
    snprintf(line, sizeof(line), tr("Type to find a station: %s_"), a->filter);
    wlwin_text(w, c.x + WLCARD_PAD, c.y + 50, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    int y0 = c.y + 84, rows = place_rows(&c);
    a->ptop = LM_CLAMP(a->ptop, 0, LM_MAX(0, a->norder - rows));
    const struct wx_data *d = &a->wx.data;
    int right = place_right(a, &c), lw = right - c.x - WLCARD_PAD;
    for (int r = 0; r < rows && a->ptop + r < a->norder; r++) {
        int k = a->ptop + r, i = a->order[k], y = y0 + r * 26;
        if (k == a->phover)
            wlwin_round_fill(w, c.x + WLCARD_PAD - 6, y, lw + 12 - (right < c.x + c.w - WLCARD_PAD ? 8 : 0), 24, 6, lm_theme.button_hover);
        if (i < 0) {
            wlwin_text(w, c.x + WLCARD_PAD, y + 4, tr("Where the computer's clock is (the time zone)"), 1, lm_theme.accent, lw);
            continue;
        }
        double km = wx_distance(a->wx.place.lat, a->wx.place.lon, d->st[i].lat, d->st[i].lon);
        char dist[32];
        snprintf(dist, sizeof(dist), "%.0f km", km);
        bool here = km < 0.5;
        wlwin_text(w, c.x + WLCARD_PAD, y + 4, d->st[i].name, 1, here ? lm_theme.accent : lm_theme.text, lw - 80);
        wlwin_text(w, right - 4 - lm_font_text_width(dist), y + 4, dist, 1, lm_theme.text_dim, 0);
    }
    struct wlsbar sb;
    place_sbar(a, &c, &sb);
    wlsbar_paint(w, &sb, a->psb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    if (!d->nst)
        wlwin_text(w, c.x + WLCARD_PAD, y0 + 30, tr("The stations come with the observations: they have not been fetched yet."), 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    const char *labels[1] = { N_("Close") };
    uint32_t cols[1] = { lm_theme.btn_grey };
    wlcard_buttons(w, &c, labels, 1, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void place_choose(struct app *a, int k)
{
    if (k < 0 || k >= a->norder)
        return;
    int i = a->order[k];
    struct wx_place p = { 0 };
    if (i < 0) {
        char path[PATH_MAX];
        const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
        if (x && *x)
            snprintf(path, sizeof(path), "%s/mellagui/weather.conf", x);
        else
            snprintf(path, sizeof(path), "%s/.config/mellagui/weather.conf", h && *h ? h : ".");
        unlink(path);
        wx_place_load(&p);
    } else {
        const struct wx_station *s = &a->wx.data.st[i];
        snprintf(p.name, sizeof(p.name), "%s", s->name);
        p.lat = s->lat;
        p.lon = s->lon;
        p.ok = true;
        wx_place_save(&p);
    }
    wx_set_place(&a->wx, &p);
    a->prompt = P_NONE;
    a->hscroll = 0;
    a->pic_of = -2;
    say(a, tr("The weather of %s"), p.name);
}

/* ---- help ---- */

static const char *const HP_WELCOME[] = {
    "# The weather",
    N_("The weather of one place in Estonia from the Estonian Weather Service (Keskkonnaagentuur): what a station near you measured, the forecast hour by hour for "
    "three days, four days in words, the rain radar of the last two hours and the warnings in force."),
    "",
    N_("- Now: the temperature (measured at the nearest station within 25 km, else the forecast's), the weather in words, the wind and its gusts, humidity, "
    "pressure, sunrise and sunset; under it the hours (temperature, precipitation in millimetres, wind in metres a second and where it blows to), "
    "and the next four days, small."),
    N_("- Four days: night and day with the lowest and highest temperature and the forecaster's text."),
    N_("- Rain radar: the radars' composite every ten minutes for two hours, played as a film; your place is the red dot."),
    N_("- Warnings: on land first, then at sea; a yellow, orange or red warning of your own place is said at the top."),
};
static const char *const HP_KEYS[] = {
    "# Keys",
    "|1  N|Now",
    N_("|2  D|Four days"),
    N_("|3  R|Rain radar"),
    "|4  W|Warnings",
    N_("|P|Choose the place"),
    N_("|C|Put the weather card on the desktop, or take it away"),
    N_("|F5  Ctrl+R|Fetch everything again"),
    N_("|Space|The radar: play or stop"),
    N_("|Left  Right|The radar: a picture back or on; Now: the hours"),
    N_("|Up  Down|Scroll the days and the warnings (the wheel too)"),
    N_("|F1|This help"),
    N_("|Ctrl+Q|Quit"),
};
static const char *const HP_PLACE[] = {
    "# The place",
    N_("At the start the place is the one of the computer's time zone (for Europe/Tallinn the middle of Tallinn), or the one chosen for the smart home's sunrise "
    "and sunset. P opens the list of the service's stations: type a part of a name to find one, click it. The choice is kept in weather.conf."),
    N_("The hours are known only for places in Estonia: elsewhere only the stations' measurements, the four days and the warnings are shown."),
    "# The desktop card",
    N_("C puts a small card on the desktop that shows the weather now, the next hours and a warning, and keeps it there when MellaGUI starts again. "
    "A double click on it opens this window. C again takes it away."),
    "# Where it comes from",
    N_("Everything comes from www.ilmateenistus.ee and its map servers, without a key. The measurements are fetched every 10 minutes, the hours every 30, "
    "the days every hour, the warnings every 15 minutes; the window and the card share what was fetched."),
};
static const struct wlhelp_page HELP[] = {
    { N_("The weather"), HP_WELCOME, WLHELP_N(HP_WELCOME) },
    { N_("Keys"), HP_KEYS, WLHELP_N(HP_KEYS) },
    { N_("Place and card"), HP_PLACE, WLHELP_N(HP_PLACE) },
};

static void help_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(820, a->win.bw - 16);
    c->h = LM_MIN(520, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_help(struct app *a)
{
    struct wlcard c;
    help_rect(a, &c);
    wlcard_frame(&a->win, &c, c.w, c.h, tr("Weather - help"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    wlhelp_paint(&a->help, &a->win, &c, a->px, a->py, a->has_pointer);
    const char *label[1] = { N_("Close") };
    uint32_t colour[1] = { lm_theme.btn_blue };
    wlcard_buttons(&a->win, &c, label, 1, colour, a->help_hover, a->help_down, lm_theme.on_colour);
}

/* ---- the whole picture ---- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    const struct wx_data *d = &a->wx.data;
    char phen[48];
    double t = wx_temp_now(d, time(NULL), phen, sizeof(phen));
    static const char *const VN[V_COUNT] = { "now", "days", "radar", "warnings" };
    fprintf(f, "state view=%s prompt=%d place=%s lat=%.4f lon=%.4f temp=%.1f phen=%s station=%s hours=%d days=%d warnings=%d stations=%d busy=%d card=%d\n",
            VN[a->view], (int)a->prompt, a->wx.place.name, a->wx.place.lat, a->wx.place.lon, t, phen, d->has_obs ? d->obs.station : "-", d->nhour, d->nday, d->nwarn,
            d->nst, wx_busy(&a->wx), a->card_on);
    fprintf(f, "radar frames=%d ready=%d cur=%d playing=%d base=%d latest=%lld\n", a->nfr, frames_ready(a), a->cur, a->playing, a->base != NULL, (long long)a->latest);
    for (int i = 0; i < d->nwarn; i++)
        fprintf(f, "warn %d %s\n", d->warn[i].sea, d->warn[i].area);
    if (a->prompt == P_PLACE) {
        struct wlcard c;
        place_rect(a, &c);
        int y0 = c.y + 84, rows = place_rows(&c);
        for (int r = 0; r < rows && a->ptop + r < a->norder; r++) {
            int i = a->order[a->ptop + r];
            fprintf(f, "prow %d %d %d %s\n", c.x + WLCARD_PAD + 10, y0 + r * 26 + 12, a->ptop + r, i < 0 ? "(time zone)" : d->st[i].name);
        }
    }
    if (a->prompt == P_PLACE) {
        struct wlcard c;
        place_rect(a, &c);
        struct wlsbar sb;
        place_sbar(a, &c, &sb);
        fprintf(f, "sbar places %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
        fprintf(f, "card %d %d %d %d\n", c.x, c.y, c.w, c.h);           /* (a card is a window of its own: the tests click it where it is) */
    } else if (a->view == V_NOW && a->hsb.n > 0) {
        struct wlsbar fl = wlsbar_flip(&a->hsb);                        /* sbar hours N VIS TOP X Y W ON: the track from X, W long, at Y */
        fprintf(f, "sbar hours %d %d %d %d %d %d %d\n", a->hsb.n, a->hsb.vis, a->hsb.top, a->hsb.x, a->hsb.y + a->hsb.h / 2, a->hsb.w, wlsbar_on(&fl));
    } else if (page_scrolls(a)) {
        struct wlsbar sb;
        page_sbar(a, &sb);
        fprintf(f, "sbar page %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
    }
    struct wlrail L;
    rails(a, &L);
    int ys[WLRAIL_MAX];
    wlrail_layout(&L, ys);
    for (int i = 0; i < L.n; i++)
        fprintf(f, "btn %d %d %d\n", i, L.x + WLRAIL_W / 2, ys[i] + WLRAIL_W / 2);
    if (a->msg[0])
        fprintf(f, "msg %s\n", a->msg);
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    switch (a->view) {
    case V_NOW: paint_now(a); break;
    case V_DAYS: paint_days(a); break;
    case V_RADAR: paint_radar(a); break;
    case V_WARN: paint_warn(a); break;
    default: break;
    }
    if (page_scrolls(a)) {
        a->vscroll = LM_CLAMP(a->vscroll, 0, a->vmax);
        struct wlsbar sb;
        page_sbar(a, &sb);
        wlsbar_paint(w, &sb, a->vsb_grab >= 0 || (a->has_pointer && a->prompt == P_NONE && wlsbar_has(&sb, a->px, a->py)));
    }
    if (a->msg[0] && now_ms() - a->msg_ms < 4000) {
        int tw = lm_font_text_width(a->msg) + 28, x = WLRAIL_W + (w->bw - WLRAIL_W - tw) / 2, y = w->bh - STAT_H - LM_FONT_H - 26;
        wlwin_round_fill(w, x, y, tw, LM_FONT_H + 12, (LM_FONT_H + 12) / 2, lm_theme.bar_deep);
        wlwin_text(w, x + 14, y + 6, a->msg, 1, lm_theme.bar_text_bright, 0);
    }
    stat_line(a);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt == P_PLACE)
        paint_place(a);
    else if (a->prompt == P_HELP)
        paint_help(a);
    write_dump(a);
}

/* ================================================================ input ================================================================ */

static void set_view(struct app *a, enum view v)
{
    a->view = v;
    a->vscroll = 0;
    if (v == V_RADAR) {
        a->playing = true;
        a->next_ms = now_ms() + FRAME_MS;
        if (a->nfr)
            a->cur = a->nfr - 1;
    }
    a->win.redraw = true;
}

static void open_place(struct app *a)
{
    a->prompt = P_PLACE;
    a->filter[0] = 0;
    a->phover = a->pc_hover = a->pc_down = -1;
    place_order(a);
    a->ptop = 0;
    const struct wx_data *d = &a->wx.data;
    for (int k = 0; k < a->norder; k++)                                 /* the chosen station is in sight */
        if (a->order[k] >= 0 && wx_distance(a->wx.place.lat, a->wx.place.lon, d->st[a->order[k]].lat, d->st[a->order[k]].lon) < 0.5)
            a->ptop = LM_MAX(0, k - 3);
    a->win.redraw = true;
}

static void open_help(struct app *a)
{
    a->prompt = P_HELP;
    a->help_hover = a->help_down = -1;
    wlhelp_open(&a->help);
    a->win.redraw = true;
}

static void refresh(struct app *a)
{
    wx_refresh(&a->wx);
    a->caps_got = 0;
    a->caps_failed = a->radar_failed = 0;
    say(a, tr("Fetching the weather again..."));
}

static void radar_step(struct app *a, int dir)
{
    if (!a->nfr)
        return;
    a->playing = false;
    a->cur = (a->cur + dir + a->nfr) % a->nfr;
    a->win.redraw = true;
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NOW: case B_DAYS: case B_RADAR: case B_WARN: set_view(a, (enum view)i); break;
    case B_PLACE: open_place(a); break;
    case B_CARD: card_toggle(a); break;
    case B_REFRESH: refresh(a); break;
    case B_HELP: open_help(a); break;
    default: break;
    }
    a->win.redraw = true;
}

static void scroll(struct app *a, int dir)
{
    if (a->view == V_NOW)
        a->hscroll = LM_MAX(0, a->hscroll + dir * 3);
    else if (a->view == V_RADAR)
        radar_step(a, dir);
    else
        a->vscroll = LM_CLAMP(a->vscroll + dir * 60, 0, a->vmax);
    a->win.redraw = true;
}

static void help_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    help_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            wlhelp_scroll(&a->help, &c, lm_fixed_to_double(args[2].f) > 0 ? WLHELP_LH * 3 : -WLHELP_LH * 3);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        wlhelp_motion(&a->help, &c, a->px, a->py);
        a->help_hover = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->help_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlhelp_press(&a->help, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    if (a->help_down < 0)
        wlhelp_release(&a->help, &c, a->px, a->py);
    else if (a->help_down == k)
        a->prompt = P_NONE;
    a->help.grab = -1;
    a->help_down = -1;
}

static void place_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    place_rect(a, &c);
    a->win.redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            a->ptop = LM_MAX(0, a->ptop + (lm_fixed_to_double(args[2].f) > 0 ? 3 : -3));
        return;
    }
    int k = wlcard_button_at(&c, 1, (int)a->px, (int)a->py);
    struct wlsbar sb;
    place_sbar(a, &c, &sb);
    if (op != LM_WL_POINTER_EVT_BUTTON) {
        if (a->psb_grab >= 0) {
            a->ptop = wlsbar_drag(&sb, a->py, a->psb_grab);
            return;
        }
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->pc_hover = k;
        a->phover = place_at(a, &c, a->px, a->py);
        return;
    }
    if (args[2].u != 272)
        return;
    if (args[3].u == 1) {
        int top = 0, r = wlsbar_press(&sb, a->px, a->py, &top, &a->psb_grab);
        if (r) {
            if (r == 2) {
                a->ptop = top;
                a->psb_grab = -1;
            }
            return;
        }
        int row = place_at(a, &c, a->px, a->py);
        if (row >= 0)
            place_choose(a, row);
        else if (k >= 0)
            a->pc_down = k;
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
        return;
    }
    wlcard_drag_release(&a->win);
    a->psb_grab = -1;
    if (a->pc_down >= 0 && a->pc_down == k)
        a->prompt = P_NONE;
    a->pc_down = -1;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = -1;
        a->has_pointer = false;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
        wlrail_release(&a->ran);
    if (a->prompt == P_HELP) {
        help_pointer(a, op, args);
        return;
    }
    if (a->prompt == P_PLACE) {
        place_pointer(a, op, args);
        return;
    }
    if (a->view == V_NOW && a->hsb.n > 0) {                             /* the hours' bar lying down */
        if (op == LM_WL_POINTER_EVT_MOTION && a->hsb_grab >= 0) {
            a->hscroll = wlsbar_h_drag(&a->hsb, a->px, a->hsb_grab);
            w->redraw = true;
            return;
        }
        if (op == LM_WL_POINTER_EVT_MOTION)
            w->redraw = true;
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
            a->hsb_grab = -1;
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
            int top = 0, r = wlsbar_h_press(&a->hsb, a->px, a->py, &top, &a->hsb_grab);
            if (r) {
                if (r == 2) {
                    a->hscroll = top;
                    a->hsb_grab = -1;
                }
                w->redraw = true;
                return;
            }
        }
    }
    if (page_scrolls(a)) {                                              /* the page's scroll bar */
        struct wlsbar sb;
        page_sbar(a, &sb);
        if (op == LM_WL_POINTER_EVT_MOTION && a->vsb_grab >= 0) {
            a->vscroll = LM_CLAMP(wlsbar_drag(&sb, a->py, a->vsb_grab), 0, a->vmax);
            w->redraw = true;
            return;
        }
        if (op == LM_WL_POINTER_EVT_MOTION)
            w->redraw = true;                                           /* (the bar lights under the pointer) */
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1)
            a->vsb_grab = -1;
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && args[2].u == 272) {
            int top = 0, r = wlsbar_press(&sb, a->px, a->py, &top, &a->vsb_grab);
            if (r) {
                if (r == 2) {
                    a->vscroll = LM_CLAMP(top, 0, a->vmax);
                    a->vsb_grab = -1;
                }
                w->redraw = true;
                return;
            }
        }
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        if (args[1].u == 0 || args[1].u == 1)
            scroll(a, v > 0 ? 1 : -1);
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int hover = wlrail_at(&L, a->px, a->py);
        if (hover != a->hover) {
            a->hover = hover;
            w->redraw = true;
        }
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272 || args[3].u != 1)
        return;
    int bi = wlrail_at(&L, a->px, a->py);
    if (bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        press_button(a, bi);
        return;
    }
    if (a->view == V_NOW && a->py < PAD + LM_FONT_H + 16 && a->px > WLRAIL_W) {     /* the warnings' strip */
        set_view(a, V_WARN);
        return;
    }
    if (a->view == V_RADAR) {
        int rx, ry, rw, rh;
        radar_rect(a, &rx, &ry, &rw, &rh);
        if (a->px >= rx && a->px < rx + rw && a->py >= ry && a->py < ry + rh + 14) {
            a->playing = !a->playing;
            a->next_ms = now_ms() + FRAME_MS;
            w->redraw = true;
        }
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    txt[tl > 0 ? tl : 0] = 0;
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'q')
            w->running = false;
        else if (c == 'r')
            refresh(a);
        return;
    }
    if (a->prompt == P_HELP) {
        struct wlcard hc;
        help_rect(a, &hc);
        if (ks == LM_KS_Escape || ks == LM_KS_F1 || ks == LM_KS_Return)
            a->prompt = P_NONE;
        else if (ks == LM_KS_Left || ks == LM_KS_Right)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Left ? WLHELP_LEFT : WLHELP_RIGHT, 0);
        else if (ks == LM_KS_Up || ks == LM_KS_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Up ? WLHELP_UP : WLHELP_DOWN, 0);
        else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down)
            wlhelp_nav(&a->help, &hc, ks == LM_KS_Page_Up ? WLHELP_PGUP : WLHELP_PGDN, 0);
        else if (c >= '1' && c <= '9')
            wlhelp_nav(&a->help, &hc, WLHELP_PAGE, c - '1');
        return;
    }
    if (a->prompt == P_PLACE) {
        if (ks == LM_KS_Escape) {
            a->prompt = P_NONE;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            place_choose(a, a->phover >= 0 ? a->phover : a->norder > 1 ? 1 : 0);
        } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
            a->phover = LM_CLAMP((a->phover < 0 ? 0 : a->phover) + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(0, a->norder - 1));
            struct wlcard pc;
            place_rect(a, &pc);
            int rows = place_rows(&pc);
            if (a->phover < a->ptop)
                a->ptop = a->phover;
            else if (a->phover >= a->ptop + rows)
                a->ptop = a->phover - rows + 1;
        } else if (ks == LM_KS_BackSpace) {
            size_t n = strlen(a->filter);
            while (n && ((unsigned char)a->filter[n - 1] & 0xc0) == 0x80)
                n--;
            if (n)
                a->filter[n - 1] = 0;
            place_order(a);
            a->ptop = 0;
            a->phover = -1;
        } else if (tl > 0 && (unsigned char)txt[0] >= 0x20 && strlen(a->filter) + (size_t)tl < sizeof(a->filter)) {
            strcat(a->filter, txt);
            place_order(a);
            a->ptop = 0;
            a->phover = a->norder > 1 ? 1 : -1;
        }
        return;
    }
    if (c == '1' || c == 'n')
        set_view(a, V_NOW);
    else if (c == '2' || c == 'd')
        set_view(a, V_DAYS);
    else if (c == '3' || c == 'r')
        set_view(a, V_RADAR);
    else if (c == '4' || c == 'w')
        set_view(a, V_WARN);
    else if (c == 'p')
        open_place(a);
    else if (c == 'c')
        card_toggle(a);
    else if (ks == LM_KS_F1 + 4)
        refresh(a);
    else if (ks == LM_KS_F1)
        open_help(a);
    else if (c == ' ' && a->view == V_RADAR) {
        a->playing = !a->playing;
        a->next_ms = now_ms() + FRAME_MS;
    } else if (ks == LM_KS_Left || ks == LM_KS_Right)
        scroll(a, ks == LM_KS_Left ? -1 : 1);
    else if (ks == LM_KS_Up || ks == LM_KS_Down)
        scroll(a, ks == LM_KS_Up ? -1 : 1);
    else if (ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        a->vscroll = LM_CLAMP(a->vscroll + (ks == LM_KS_Page_Up ? -1 : 1) * (w->bh - 120), 0, a->vmax);
    } else if (ks == LM_KS_Home)
        a->vscroll = a->hscroll = 0;
}

/* ================================================================ main ================================================================ */

static int selftest(void)
{
    int bad = wx_selftest();
    double e, n;
    lest97(59.437, 24.745, &e, &n);                                     /* Tallinn, the town hall square: about 542 000 E, 6 589 000 N */
    if (fabs(e - 542000) > 3000 || fabs(n - 6589000) > 3000) {
        fprintf(stderr, "selftest: L-EST97 of Tallinn is %.0f %.0f\n", e, n);
        bad++;
    }
    lest97(57.51755393055556, 24, &e, &n);
    if (fabs(e - 500000) > 1 || fabs(n - 6375000) > 1) {
        fprintf(stderr, "selftest: the origin is %.2f %.2f\n", e, n);
        bad++;
    }
    const char *caps = "<Layer><Name>cmp_cap</Name><Extent name=\"time\" default=\"2026-12-11T10:05:00Z\">2026-12-08T22:00:00.000Z</Extent></Layer>";
    if (caps_latest(caps) != 1796983500) {
        fprintf(stderr, "selftest: capabilities time %lld\n", (long long)caps_latest(caps));
        bad++;
    }
    const char *ls[8];
    int ll[8];
    if (wrap("one two three", lm_font_text_width("one two") + 1, ls, ll, 8) != 2 || ll[0] != 7) {
        fprintf(stderr, "selftest: wrap\n");
        bad++;
    }
    printf("mellagui-weather selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 980, win_h = 700;
    enum view view = V_NOW;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else if (!strcmp(argv[i], "--view") && v) {
            view = !strcmp(v, "days") ? V_DAYS : !strcmp(v, "radar") ? V_RADAR : !strcmp(v, "warnings") ? V_WARN : V_NOW;
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-weather [--size WxH] [--view now|days|radar|warnings] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_WEATHER_DUMP");
    static struct app a;
    a.hover = -1;
    a.psb_grab = a.vsb_grab = a.hsb_grab = -1;
    a.pic_of = -2;
    wx_init(&a.wx);
    wlrail_init(&a.ran);
    wlhelp_init(&a.help, HELP, WLHELP_N(HELP));
    a.card_on = card_pid() != 0;
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-weather", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Weather"), "mellagui.weather", win_w, win_h, 640, 480) < 0)
        return 1;
    set_view(&a, view);
    while (a.win.running) {
        time_t now = time(NULL);
        if (wx_tick(&a.wx, now)) {
            wx_write_summary(&a.wx, now);
            a.win.redraw = true;
        }
        radar_tick(&a, now);
        int64_t ms = now_ms();
        if (a.view == V_RADAR && a.playing && a.nfr && ms >= a.next_ms) {
            int ready = frames_ready(&a);
            if (ready > 1) {
                int k = a.cur;
                do
                    k = (k + 1) % a.nfr;
                while (!a.fr[k].have && k != a.cur);
                a.cur = k;
                a.win.redraw = true;
            }
            a.next_ms = ms + (a.cur == a.nfr - 1 ? HOLD_MS : FRAME_MS);
        }
        if (ms - a.card_checked > 3000) {
            a.card_checked = ms;
            bool on = card_pid() != 0;
            if (on != a.card_on) {
                a.card_on = on;
                a.win.redraw = true;
            }
        }
        if (a.msg[0] && ms - a.msg_ms >= 4000 && ms - a.msg_ms < 4300)
            a.win.redraw = true;
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int want = wx_busy(&a.wx) || a.rf.pid > 0 ? 200 : a.view == V_RADAR && a.playing ? 100 : 5000;
        if (a.msg[0] && ms - a.msg_ms < 4300)
            want = LM_MIN(want, 300);
        if (timeout < 0 || timeout > want)
            timeout = want;
        if (!wlwin_step(&a.win, timeout))
            break;
    }
    wx_free(&a.wx);
    wx_fetch_cancel(&a.rf);
    for (int k = 0; k < RADAR_FRAMES; k++)
        lm_img_free(&a.fr[k].img);
    free(a.base);
    free(a.pic);
    wlwin_destroy(&a.win);
    return 0;
}
