/* photofaces.c - see photofaces.h. */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cctvpeople.h"
#include "img.h"
#include "photofaces.h"
#include "photothumb.h"
#include "util.h"

#define LOOK_SIDE 1600                  /* the picture is made at most this big (its longer side) to look for faces in */

struct want {
    char *path;
    int64_t mtime, size;
};

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static struct want *g_want;
static int g_nwant, g_next;
static bool g_busy, g_started, g_bad;
static char g_err[200];
static struct pf_result *g_done;
static int g_ndone, g_capdone;
static struct cctv_people *g_cam;
static bool g_cam_ready;

/* ---------------------------------------------------------------- the store ---------------------------------------------------------------- */

static void root(char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/photos", x);
    else
        snprintf(out, n, "%s/.cache/mellagui/photos", home ? home : "/tmp");
}

void pf_crop_path(const char *path, int64_t mtime, int64_t size, int i, char *out, size_t n)
{
    char r[PATH_MAX - 64];
    root(r, sizeof(r));
    uint64_t h = pt_hash(path, mtime, size);
    snprintf(out, n, "%s/faces/%02x/%016llx-%d.jpg", r, (unsigned)(h >> 56), (unsigned long long)h, i);
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void pf_print_enc(const float print[FACEID_PRINT], char *out)
{
    const uint8_t *b = (const uint8_t *)print;
    size_t n = FACEID_PRINT * sizeof(float), k = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)b[i] << 16 | (i + 1 < n ? (uint32_t)b[i + 1] << 8 : 0) | (i + 2 < n ? b[i + 2] : 0);
        out[k++] = B64[v >> 18 & 63];
        out[k++] = B64[v >> 12 & 63];
        out[k++] = i + 1 < n ? B64[v >> 6 & 63] : '=';
        out[k++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[k] = 0;
}

bool pf_print_dec(const char *s, float print[FACEID_PRINT])
{
    uint8_t *b = (uint8_t *)print;
    size_t n = FACEID_PRINT * sizeof(float), k = 0;
    uint32_t v = 0;
    int bits = 0;
    for (; *s && *s != '=' && k < n; s++) {
        const char *p = strchr(B64, *s);
        if (!p || !*s)
            return false;
        v = v << 6 | (uint32_t)(p - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            b[k++] = (uint8_t)(v >> bits);
        }
    }
    return k == n;
}

static void store_path(char *out, size_t n)
{
    char r[PATH_MAX - 32];
    root(r, sizeof(r));
    snprintf(out, n, "%s/faces.tsv", r);
}

/* path \t mtime \t size \t n { \t x,y,w,h,score,print }  (n -1 = not readable) */
static void store_append(const struct pf_result *r)
{
    char p[PATH_MAX], dir[PATH_MAX];
    store_path(p, sizeof(p));
    snprintf(dir, sizeof(dir), "%s", p);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        pt_mkdirs(dir);
    }
    FILE *f = fopen(p, "a");
    if (!f)
        return;
    fprintf(f, "%s\t%lld\t%lld\t%d", r->path, (long long)r->mtime, (long long)r->size, r->n);
    for (int i = 0; i < r->n; i++) {
        char b[700];
        pf_print_enc(r->f[i].print, b);
        fprintf(f, "\t%.5f,%.5f,%.5f,%.5f,%.3f,%s", r->f[i].x, r->f[i].y, r->f[i].w, r->f[i].h, r->f[i].score, b);
    }
    fputc('\n', f);
    fclose(f);
}

void pf_load(pf_each fn, void *ctx)
{
    char p[PATH_MAX];
    store_path(p, sizeof(p));
    FILE *f = fopen(p, "r");
    if (!f)
        return;
    char *line = NULL;
    size_t cap = 0;
    struct pf_result *r = malloc(sizeof(*r));
    while (r && getline(&line, &cap, f) > 0) {
        line[strcspn(line, "\n")] = 0;
        memset(r, 0, sizeof(*r));
        char *save = NULL, *tok = strtok_r(line, "\t", &save);
        if (!tok || tok[0] != '/')
            continue;
        r->path = tok;
        char *a = strtok_r(NULL, "\t", &save), *b = strtok_r(NULL, "\t", &save), *c = strtok_r(NULL, "\t", &save);
        if (!a || !b || !c)
            continue;
        r->mtime = strtoll(a, NULL, 10);
        r->size = strtoll(b, NULL, 10);
        r->n = atoi(c);
        if (r->n > PF_MAX || r->n < -1)
            continue;
        bool ok = true;
        for (int i = 0; i < r->n && ok; i++) {
            char *fc = strtok_r(NULL, "\t", &save), *pr;
            struct pf_face *x = &r->f[i];
            ok = fc && sscanf(fc, "%f,%f,%f,%f,%f", &x->x, &x->y, &x->w, &x->h, &x->score) == 5 && (pr = strrchr(fc, ',')) && pf_print_dec(pr + 1, x->print);
        }
        if (ok)
            fn(ctx, r);
    }
    free(r);
    free(line);
    fclose(f);
}

/* ---------------------------------------------------------------- the thread ---------------------------------------------------------------- */

static uint8_t *to_rgb(const struct lm_image *img)
{
    uint8_t *rgb = malloc((size_t)img->w * (size_t)img->h * 3);
    if (!rgb)
        return NULL;
    for (size_t i = 0, n = (size_t)img->w * (size_t)img->h; i < n; i++) {
        uint32_t p = img->px[i];
        rgb[i * 3] = (uint8_t)(p >> 16);
        rgb[i * 3 + 1] = (uint8_t)(p >> 8);
        rgb[i * 3 + 2] = (uint8_t)p;
    }
    return rgb;
}

/* a square cut around the face (half its size again on every side), PF_CROP big */
static void save_crop(const struct lm_image *img, const struct faceid_face *fc, const char *out)
{
    float cx = fc->x + fc->w / 2, cy = fc->y + fc->h / 2, side = LM_MAX(fc->w, fc->h) * 1.6f;
    int x0 = (int)(cx - side / 2), y0 = (int)(cy - side / 2), s = LM_MAX(1, (int)side);
    uint32_t *px = malloc((size_t)PF_CROP * PF_CROP * 4);
    if (!px)
        return;
    for (int y = 0; y < PF_CROP; y++)
        for (int x = 0; x < PF_CROP; x++) {
            int sx0 = x0 + x * s / PF_CROP, sy0 = y0 + y * s / PF_CROP, sx1 = LM_MAX(sx0 + 1, x0 + (x + 1) * s / PF_CROP), sy1 = LM_MAX(sy0 + 1, y0 + (y + 1) * s / PF_CROP);
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int yy = sy0; yy < sy1; yy++)
                for (int xx = sx0; xx < sx1; xx++) {
                    if (xx < 0 || yy < 0 || xx >= img->w || yy >= img->h)
                        continue;
                    uint32_t p = img->px[(size_t)yy * img->w + xx];
                    r += p >> 16 & 255;
                    g += p >> 8 & 255;
                    b += p & 255;
                    n++;
                }
            px[y * PF_CROP + x] = n ? (r / n) << 16 | (g / n) << 8 | (b / n) : 0x202020;
        }
    pt_save_jpeg(out, px, PF_CROP, PF_CROP, 85);
    free(px);
}

static void look(struct faceid *fid, const struct want *w, struct pf_result *r)
{
    r->path = strdup(w->path);
    r->mtime = w->mtime;
    r->size = w->size;
    r->n = -1;
    struct lm_image img = { 0 }, small = { 0 };
    char err[80];
    if (lm_img_load(w->path, &img, err, sizeof(err)) != 0 || img.w < 32 || img.h < 32) {
        lm_img_free(&img);
        return;
    }
    pt_store(w->path, w->mtime, w->size, &img);
    if (!pt_fit(&img, LOOK_SIDE, LOOK_SIDE, &small)) {
        lm_img_free(&img);
        return;
    }
    lm_img_free(&img);
    uint8_t *rgb = to_rgb(&small);
    struct faceid_face found[PF_MAX];
    int n = rgb ? faceid_find(fid, rgb, small.w, small.h, found, PF_MAX) : -1;
    r->n = 0;
    for (int i = 0; i < n; i++) {
        if (found[i].w < 24 || found[i].h < 24)                         /* (too small to tell anybody by) */
            continue;
        struct pf_face *x = &r->f[r->n];
        if (!faceid_print(fid, rgb, small.w, small.h, &found[i], x->print))
            continue;
        x->x = found[i].x / small.w;
        x->y = found[i].y / small.h;
        x->w = found[i].w / small.w;
        x->h = found[i].h / small.h;
        x->score = found[i].score;
        char cp[PATH_MAX];
        pf_crop_path(w->path, w->mtime, w->size, r->n, cp, sizeof(cp));
        save_crop(&small, &found[i], cp);
        r->n++;
    }
    free(rgb);
    lm_img_free(&small);
}

static void *worker(void *arg)
{
    (void)arg;
    char dir[PATH_MAX], err[200] = "";
    faceid_dir(dir, sizeof(dir));
    struct faceid *fid = faceid_open(dir, err, sizeof(err));
    if (!fid) {
        pthread_mutex_lock(&g_mu);
        g_bad = true;
        snprintf(g_err, sizeof(g_err), "%s", err);
        pthread_mutex_unlock(&g_mu);
        return NULL;
    }
    /* the people of the cameras */
    char conf[PATH_MAX], pdir[PATH_MAX];
    const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(conf, sizeof(conf), "%s/mellagui/cctv.conf", x);
    else
        snprintf(conf, sizeof(conf), "%s/.config/mellagui/cctv.conf", home ? home : "/tmp");
    cctv_people_dir(pdir, sizeof(pdir), conf);
    struct stat st;
    struct cctv_people *cam = stat(pdir, &st) == 0 && S_ISDIR(st.st_mode) ? cctv_people_load(fid, pdir, "ffmpeg") : NULL;
    pthread_mutex_lock(&g_mu);
    g_cam = cam;
    g_cam_ready = true;
    for (;;) {
        if (g_next >= g_nwant) {
            g_busy = false;
            pthread_cond_wait(&g_cv, &g_mu);
            continue;
        }
        struct want w = g_want[g_next++];
        w.path = strdup(w.path);
        g_busy = true;
        pthread_mutex_unlock(&g_mu);
        struct pf_result r;
        memset(&r, 0, sizeof(r));
        if (w.path) {
            look(fid, &w, &r);
            if (r.path)
                store_append(&r);
        }
        free(w.path);
        pthread_mutex_lock(&g_mu);
        if (r.path) {
            if (g_ndone == g_capdone) {
                int cap = g_capdone ? g_capdone * 2 : 16;
                struct pf_result *d = realloc(g_done, (size_t)cap * sizeof(*d));
                if (d) {
                    g_done = d;
                    g_capdone = cap;
                }
            }
            if (g_ndone < g_capdone)
                g_done[g_ndone++] = r;
            else
                free(r.path);
        }
    }
    return NULL;
}

bool pf_installed(void) { return faceid_installed(); }

void pf_want(char *const *paths, const int64_t *mtime, const int64_t *size, int n)
{
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_nwant; i++)
        free(g_want[i].path);
    free(g_want);
    g_want = n > 0 ? calloc((size_t)n, sizeof(*g_want)) : NULL;
    g_nwant = 0;
    g_next = 0;
    for (int i = 0; g_want && i < n; i++) {
        g_want[g_nwant].path = strdup(paths[i]);
        g_want[g_nwant].mtime = mtime[i];
        g_want[g_nwant].size = size[i];
        if (g_want[g_nwant].path)
            g_nwant++;
    }
    if (!g_started && g_nwant && !g_bad) {
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_BLOCK, &all, &old);
        pthread_t th;
        if (pthread_create(&th, NULL, worker, NULL) == 0) {
            pthread_detach(th);
            g_started = true;
        }
        pthread_sigmask(SIG_SETMASK, &old, NULL);
    }
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

int pf_left(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_bad ? 0 : g_nwant - g_next + (g_busy ? 1 : 0);
    pthread_mutex_unlock(&g_mu);
    return n;
}

bool pf_failed(char *msg, size_t cap)
{
    pthread_mutex_lock(&g_mu);
    bool bad = g_bad;
    if (bad && msg)
        snprintf(msg, cap, "%s", g_err);
    pthread_mutex_unlock(&g_mu);
    return bad;
}

struct pf_result *pf_take(int *n)
{
    pthread_mutex_lock(&g_mu);
    struct pf_result *r = g_done;
    *n = g_ndone;
    g_done = NULL;
    g_ndone = g_capdone = 0;
    pthread_mutex_unlock(&g_mu);
    return r;
}

void pf_result_free(struct pf_result *r) { free(r->path); }

const struct cctv_people *pf_camera_people(void)
{
    pthread_mutex_lock(&g_mu);
    const struct cctv_people *p = g_cam_ready ? g_cam : NULL;
    pthread_mutex_unlock(&g_mu);
    return p;
}

/* ---------------------------------------------------------------- grouping ---------------------------------------------------------------- */

static void normalise(float *v)
{
    double s = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        s += (double)v[i] * v[i];
    float k = s > 0 ? (float)(1.0 / sqrt(s)) : 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        v[i] *= k;
}

static float dot(const float *a, const float *b)
{
    float s = 0;
    for (int i = 0; i < FACEID_PRINT; i++)
        s += a[i] * b[i];
    return s;
}

static const float *g_sort_score;
static int by_score(const void *x, const void *y)
{
    float a = g_sort_score[*(const int *)x], b = g_sort_score[*(const int *)y];
    return a > b ? -1 : a < b;
}

int pf_group(const float (*print)[FACEID_PRINT], const float *score, int n, int *group)
{
    if (n <= 0)
        return 0;
    int *order = malloc((size_t)n * sizeof(int)), *size = calloc((size_t)n, sizeof(int)), *rank = malloc((size_t)n * sizeof(int));
    float (*sum)[FACEID_PRINT] = calloc((size_t)n, sizeof(*sum)), (*mid)[FACEID_PRINT] = calloc((size_t)n, sizeof(*mid));
    if (!order || !size || !rank || !sum || !mid) {
        for (int i = 0; i < n; i++)
            group[i] = i;
        free(order);
        free(size);
        free(rank);
        free(sum);
        free(mid);
        return n;
    }
    for (int i = 0; i < n; i++)
        order[i] = i;
    g_sort_score = score;
    qsort(order, (size_t)n, sizeof(int), by_score);                     /* the clearest faces start the groups */
    int ng = 0;
    for (int k = 0; k < n; k++) {
        int i = order[k], best = -1;
        float bs = PF_SAME;
        for (int g = 0; g < ng; g++) {
            float s = dot(print[i], mid[g]);
            if (s >= bs) {
                bs = s;
                best = g;
            }
        }
        if (best < 0)
            best = ng++;
        group[i] = best;
        size[best]++;
        for (int d = 0; d < FACEID_PRINT; d++)
            sum[best][d] += print[i][d];
        memcpy(mid[best], sum[best], sizeof(mid[0]));
        normalise(mid[best]);
    }
    /* once more against the averages as they ended (an early face may fit a later group better) */
    memset(size, 0, (size_t)n * sizeof(int));
    for (int i = 0; i < n; i++) {
        int best = group[i];
        float bs = dot(print[i], mid[best]);
        for (int g = 0; g < ng; g++) {
            float s = dot(print[i], mid[g]);
            if (s > bs + 0.02f) {
                bs = s;
                best = g;
            }
        }
        group[i] = best;
        size[best]++;
    }
    /* numbered by size */
    for (int g = 0; g < ng; g++)
        order[g] = g;
    for (int a = 1; a < ng; a++)                                        /* (insertion sort: stable, the groups are few) */
        for (int b = a; b > 0 && size[order[b]] > size[order[b - 1]]; b--) {
            int t = order[b];
            order[b] = order[b - 1];
            order[b - 1] = t;
        }
    int used = 0;
    for (int k = 0; k < ng; k++) {
        rank[order[k]] = size[order[k]] ? used : -1;
        if (size[order[k]])
            used++;
    }
    for (int i = 0; i < n; i++)
        group[i] = rank[group[i]];
    free(order);
    free(size);
    free(rank);
    free(sum);
    free(mid);
    return used;
}
