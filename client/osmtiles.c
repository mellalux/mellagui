/* osmtiles.c - see osmtiles.h. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "img.h"
#include "osmtiles.h"
#include "photothumb.h"
#include "util.h"

#define KEEP 160                        /* tiles in memory */
#define FETCHES 2
#define FRESH_DAYS 30
#define UA "MellaGUI-Photos/1.0"

struct tile {
    int z, x, y;
    uint32_t *px;                       /* NULL = not on disk yet / broken */
    bool tried;                         /* the disk was looked at */
    bool failed;                        /* the fetch failed: not again in this run */
    uint64_t used;
};

struct fetch {
    pid_t pid;
    int z, x, y;
    char out[PATH_MAX], tmp[PATH_MAX + 8];
};

static struct tile g_t[KEEP];
static struct fetch g_f[FETCHES];
static uint64_t g_use;
static int g_fetched;
static int g_want_n;
static struct {
    int z, x, y;
} g_want[64];                           /* asked for in this frame and not on disk: the first ones are fetched */

static const char *url_template(void)
{
    const char *e = getenv("MELLAGUI_PHOTOS_TILES");
    return e && *e ? e : "https://tile.openstreetmap.org/%d/%d/%d.png";
}

bool osm_enabled(void) { return strcmp(url_template(), "none") != 0; }

static void tile_path(int z, int x, int y, char *out, size_t n)
{
    const char *c = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (c && *c)
        snprintf(out, n, "%s/mellagui/photos/tiles/%d/%d/%d.png", c, z, x, y);
    else
        snprintf(out, n, "%s/.cache/mellagui/photos/tiles/%d/%d/%d.png", home ? home : "/tmp", z, x, y);
}

double osm_px(double lon, int z) { return (lon + 180.0) / 360.0 * (OSM_TILE << z); }

double osm_py(double lat, int z)
{
    lat = LM_CLAMP(lat, -85.05112878, 85.05112878);
    double r = lat * M_PI / 180.0;
    return (1.0 - log(tan(r) + 1.0 / cos(r)) / M_PI) / 2.0 * (OSM_TILE << z);
}

double osm_lon(double px, int z) { return px / (OSM_TILE << z) * 360.0 - 180.0; }

double osm_lat(double py, int z)
{
    double n = M_PI - 2.0 * M_PI * py / (OSM_TILE << z);
    return 180.0 / M_PI * atan(0.5 * (exp(n) - exp(-n)));
}

static bool fetching(int z, int x, int y)
{
    for (int i = 0; i < FETCHES; i++)
        if (g_f[i].pid > 0 && g_f[i].z == z && g_f[i].x == x && g_f[i].y == y)
            return true;
    return false;
}

static void start_fetch(int z, int x, int y)
{
    struct fetch *f = NULL;
    for (int i = 0; i < FETCHES && !f; i++)
        if (g_f[i].pid <= 0)
            f = &g_f[i];
    if (!f || fetching(z, x, y))
        return;
    char url[512];
    snprintf(url, sizeof(url), url_template(), z, x, y);
    tile_path(z, x, y, f->out, sizeof(f->out));
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", f->out);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        pt_mkdirs(dir);
    }
    snprintf(f->tmp, sizeof(f->tmp), "%s.part", f->out);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0)
        return;
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
        signal(SIGCHLD, SIG_DFL);
        const char *curl = getenv("MELLAGUI_PHOTOS_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-s", "-f", "-L", "--max-time", "20", "-A", UA, "-o", f->tmp, "--", url, (char *)NULL);
        _exit(127);
    }
    f->pid = pid;
    f->z = z;
    f->x = x;
    f->y = y;
}

static struct tile *find(int z, int x, int y)
{
    for (int i = 0; i < KEEP; i++)
        if (g_t[i].used && g_t[i].z == z && g_t[i].x == x && g_t[i].y == y)
            return &g_t[i];
    return NULL;
}

static struct tile *take(void)
{
    struct tile *old = &g_t[0];
    for (int i = 0; i < KEEP; i++) {
        if (!g_t[i].used)
            return &g_t[i];
        if (g_t[i].used < old->used)
            old = &g_t[i];
    }
    free(old->px);
    memset(old, 0, sizeof(*old));
    return old;
}

static bool load(struct tile *t, bool *stale)
{
    char p[PATH_MAX];
    tile_path(t->z, t->x, t->y, p, sizeof(p));
    struct stat st;
    *stale = false;
    if (stat(p, &st) != 0)
        return false;
    *stale = time(NULL) - st.st_mtime > FRESH_DAYS * 86400;
    struct lm_image img = { 0 };
    char err[80];
    if (lm_img_load(p, &img, err, sizeof(err)) != 0 || img.w != OSM_TILE || img.h != OSM_TILE) {
        lm_img_free(&img);
        unlink(p);                                                      /* (a broken file: fetched again) */
        *stale = true;
        return false;
    }
    free(t->px);
    t->px = img.px;
    return true;
}

void osm_frame(void)
{
    g_want_n = 0;
}

const uint32_t *osm_tile(int z, int x, int y)
{
    if (z < 0 || z > OSM_MAX_Z)
        return NULL;
    int n = 1 << z;
    if (y < 0 || y >= n)
        return NULL;
    x = ((x % n) + n) % n;
    struct tile *t = find(z, x, y);
    if (!t) {
        t = take();
        t->z = z;
        t->x = x;
        t->y = y;
    }
    t->used = ++g_use;
    if (!t->tried) {
        t->tried = true;
        bool stale = false;
        bool ok = load(t, &stale);
        if ((!ok || stale) && osm_enabled() && g_want_n < 64) {
            g_want[g_want_n].z = z;
            g_want[g_want_n].x = x;
            g_want[g_want_n].y = y;
            g_want_n++;
        }
    } else if (!t->px && !t->failed && osm_enabled() && g_want_n < 64 && !fetching(z, x, y)) {
        g_want[g_want_n].z = z;
        g_want[g_want_n].x = x;
        g_want[g_want_n].y = y;
        g_want_n++;
    }
    for (int i = 0; i < g_want_n; i++)                                  /* (two at a time: the first asked for first) */
        if (!fetching(g_want[i].z, g_want[i].x, g_want[i].y))
            start_fetch(g_want[i].z, g_want[i].x, g_want[i].y);
    return t->px;
}

bool osm_poll(void)
{
    bool came = false;
    for (int i = 0; i < FETCHES; i++) {
        struct fetch *f = &g_f[i];
        if (f->pid <= 0)
            continue;
        int status = 0;
        pid_t r = waitpid(f->pid, &status, WNOHANG);
        if (r == 0)
            continue;
        f->pid = 0;
        struct stat st;
        bool ok = ((r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) || (r < 0 && errno == ECHILD)) && stat(f->tmp, &st) == 0 && st.st_size > 0 &&
                  rename(f->tmp, f->out) == 0;
        if (!ok)
            unlink(f->tmp);
        struct tile *t = find(f->z, f->x, f->y);
        if (ok) {
            g_fetched++;
            if (t) {
                bool stale;
                load(t, &stale);
            }
            came = true;
        } else if (t) {
            t->failed = true;
        }
    }
    return came;
}

bool osm_busy(void)
{
    for (int i = 0; i < FETCHES; i++)
        if (g_f[i].pid > 0)
            return true;
    return false;
}

int osm_fetched(void) { return g_fetched; }
