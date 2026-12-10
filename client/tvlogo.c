/*
 * tvlogo.c - the channels' logos (see tvlogo.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "img.h"
#include "tvlist.h"
#include "tvlogo.h"

#define MAX_FILE (2 << 20)                      /* a logo file bigger than this is not decoded */
#define MAX_PIXELS (4096 * 4096)                /* nor one of more pixels (as its PNG header says) */
#define KEEP_SIDE 256                           /* what is kept of a logo in memory: its longer side at most this */
#define FRESH_DAYS 60
#define NONE_SECONDS (24 * 3600)                /* an empty file = no logo to be had: asked again after a day */
#define WANT_MS 5000

enum { L_NEW, L_QUEUED, L_FETCHING, L_HAVE, L_NONE };

struct fitted {
    uint32_t *px;
    int bw, bh, w, h;                           /* the box it was made for, and its size */
};

struct ent {
    uint64_t key;
    char *url;
    int state;
    int64_t want;                               /* when it was asked for last */
    struct lm_image img;                        /* at most KEEP_SIDE */
    bool light;
    struct fitted fit[2];                       /* two boxes (the list's and the big one), the older one goes */
    int fit_next;
};

struct tvlogo {
    char dir[PATH_MAX];
    struct ent *e;
    int n, cap;
    int *slot;                                  /* open addressing: index + 1, 0 = empty */
    int nslot;
    struct tvfetch fetch[TVLOGO_FETCHES];
    int fetch_ent[TVLOGO_FETCHES];
    unsigned gen;
};

static uint64_t hash_url(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++)
        h = (h ^ (uint8_t)*s) * 1099511628211ull;
    return h ? h : 1;
}

struct tvlogo *tvlogo_new(const char *dir)
{
    struct tvlogo *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    if (dir) {
        snprintf(t->dir, sizeof(t->dir), "%s", dir);
        mkdir(dir, 0755);
    } else {
        tvcache_path(t->dir, sizeof(t->dir), "logos/x");   /* (makes the folder) */
        char *sl = strrchr(t->dir, '/');
        if (sl)
            *sl = 0;
    }
    for (int i = 0; i < TVLOGO_FETCHES; i++)
        t->fetch_ent[i] = -1;
    return t;
}

static void drop_fits(struct ent *e)
{
    for (int i = 0; i < 2; i++) {
        free(e->fit[i].px);
        e->fit[i] = (struct fitted){ 0 };
    }
}

void tvlogo_free(struct tvlogo *t)
{
    if (!t)
        return;
    for (int i = 0; i < TVLOGO_FETCHES; i++)
        tvfetch_cancel(&t->fetch[i]);
    for (int i = 0; i < t->n; i++) {
        free(t->e[i].url);
        lm_img_free(&t->e[i].img);
        drop_fits(&t->e[i]);
    }
    free(t->e);
    free(t->slot);
    free(t);
}

static int find(const struct tvlogo *t, uint64_t key, const char *url)
{
    if (!t->nslot)
        return -1;
    for (int i = (int)(key & (uint64_t)(t->nslot - 1));; i = (i + 1) & (t->nslot - 1)) {
        int k = t->slot[i] - 1;
        if (k < 0)
            return -1;
        if (t->e[k].key == key && !strcmp(t->e[k].url, url))
            return k;
    }
}

static void put_slot(struct tvlogo *t, int k)
{
    int i = (int)(t->e[k].key & (uint64_t)(t->nslot - 1));
    while (t->slot[i])
        i = (i + 1) & (t->nslot - 1);
    t->slot[i] = k + 1;
}

static int add(struct tvlogo *t, uint64_t key, const char *url)
{
    if (t->n == t->cap) {
        int cap = t->cap ? t->cap * 2 : 64;
        struct ent *e = realloc(t->e, (size_t)cap * sizeof(*e));
        if (!e)
            return -1;
        t->e = e;
        t->cap = cap;
    }
    if ((t->n + 1) * 2 > t->nslot) {
        int ns = t->nslot ? t->nslot * 2 : 128;
        int *s = calloc((size_t)ns, sizeof(int));
        if (!s)
            return -1;
        free(t->slot);
        t->slot = s;
        t->nslot = ns;
        for (int k = 0; k < t->n; k++)
            put_slot(t, k);
    }
    char *u = strdup(url);
    if (!u)
        return -1;
    int k = t->n++;
    t->e[k] = (struct ent){ .key = key, .url = u };
    put_slot(t, k);
    return k;
}

static void file_of(const struct tvlogo *t, const struct ent *e, char *out, size_t n)
{
    if (e->url[0] == '/')
        snprintf(out, n, "%s", e->url);
    else
        snprintf(out, n, "%s/%016llx.img", t->dir, (unsigned long long)e->key);
}

/* A PNG whose header asks for too many pixels is not decoded (a small file can say it is huge). */
static bool header_ok(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    uint8_t h[24];
    ssize_t r = read(fd, h, sizeof(h));
    close(fd);
    if (r == (ssize_t)sizeof(h) && !memcmp(h, "\x89PNG\r\n\x1a\n", 8)) {
        uint32_t w = (uint32_t)h[16] << 24 | (uint32_t)h[17] << 16 | (uint32_t)h[18] << 8 | h[19];
        uint32_t hh = (uint32_t)h[20] << 24 | (uint32_t)h[21] << 16 | (uint32_t)h[22] << 8 | h[23];
        return w && hh && (uint64_t)w * hh <= MAX_PIXELS;
    }
    return r > 0;
}

/* Decodes the file of e: true = e is L_HAVE or L_NONE now, false = there is no usable file (fetch it). */
static bool load(struct tvlogo *t, struct ent *e)
{
    char path[PATH_MAX + 32];
    file_of(t, e, path, sizeof(path));
    struct stat st;
    bool local = e->url[0] == '/';
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
        if (local) {
            e->state = L_NONE;
            return true;
        }
        return false;
    }
    time_t age = time(NULL) - st.st_mtime;
    if (!local && st.st_size == 0) {
        if (age < NONE_SECONDS) {
            e->state = L_NONE;
            return true;
        }
        return false;
    }
    if (!local && age > FRESH_DAYS * 24 * 3600)
        return false;
    struct lm_image img = { 0 };
    char err[128];
    if (st.st_size > MAX_FILE || !header_ok(path) || lm_img_load_alpha(path, &img, err, sizeof(err)) != 0 || img.w <= 0 || img.h <= 0) {
        lm_img_free(&img);
        if (!local) {
            int fd = open(path, O_WRONLY | O_TRUNC | O_CLOEXEC);     /* not a picture (an error page?): remembered as none */
            if (fd >= 0)
                close(fd);
        }
        e->state = L_NONE;
        return true;
    }
    if (img.w > KEEP_SIDE || img.h > KEEP_SIDE) {
        int bw = img.w >= img.h ? KEEP_SIDE : (int)((long long)KEEP_SIDE * img.w / img.h), bh = img.h >= img.w ? KEEP_SIDE : (int)((long long)KEEP_SIDE * img.h / img.w);
        bw = bw < 1 ? 1 : bw;
        bh = bh < 1 ? 1 : bh;
        uint32_t *small = malloc((size_t)bw * (size_t)bh * 4);
        if (small) {
            int dw, dh;
            tvlogo_fit(img.px, img.w, img.h, bw, bh, small, &dw, &dh);
            free(img.px);
            img.px = small;
            img.w = dw;
            img.h = dh;
        }
    }
    e->img = img;
    e->light = tvlogo_is_light(img.px, img.w, img.h);
    e->state = L_HAVE;
    return true;
}

static bool fetchable(const char *url)
{
    return !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8);
}

bool tvlogo_get(struct tvlogo *t, const char *url, int bw, int bh, int64_t now, struct tvlogo_pic *out)
{
    *out = (struct tvlogo_pic){ 0 };
    if (!t || !url || !url[0] || bw <= 0 || bh <= 0 || strlen(url) > 2000 || (url[0] != '/' && !fetchable(url)))
        return false;
    uint64_t key = hash_url(url);
    int k = find(t, key, url);
    if (k < 0 && (k = add(t, key, url)) < 0)
        return false;
    struct ent *e = &t->e[k];
    if (e->state == L_NEW && !load(t, e))
        e->state = L_QUEUED;
    if (e->state == L_QUEUED || e->state == L_FETCHING)
        e->want = now;
    if (e->state != L_HAVE)
        return false;
    struct fitted *f = NULL;
    for (int i = 0; i < 2; i++)
        if (e->fit[i].px && e->fit[i].bw == bw && e->fit[i].bh == bh)
            f = &e->fit[i];
    if (!f) {
        f = &e->fit[e->fit_next];
        e->fit_next ^= 1;
        free(f->px);
        *f = (struct fitted){ .px = malloc((size_t)bw * (size_t)bh * 4), .bw = bw, .bh = bh };
        if (!f->px)
            return false;
        tvlogo_fit(e->img.px, e->img.w, e->img.h, bw, bh, f->px, &f->w, &f->h);
    }
    *out = (struct tvlogo_pic){ .px = f->px, .w = f->w, .h = f->h, .light = e->light };
    return true;
}

bool tvlogo_poll(struct tvlogo *t, int64_t now)
{
    if (!t)
        return false;
    bool changed = false;
    for (int i = 0; i < TVLOGO_FETCHES; i++) {
        if (t->fetch_ent[i] < 0)
            continue;
        int r = tvfetch_poll(&t->fetch[i]);
        if (r == 0)
            continue;
        struct ent *e = &t->e[t->fetch_ent[i]];
        t->fetch_ent[i] = -1;
        if (r < 0) {                                        /* no logo there: an empty file says so for a day */
            char path[PATH_MAX + 32];
            file_of(t, e, path, sizeof(path));
            int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (fd >= 0)
                close(fd);
            e->state = L_NONE;
        } else if (!load(t, e)) {
            e->state = L_NONE;
        }
        changed = true;
    }
    for (int i = 0; i < TVLOGO_FETCHES; i++) {
        if (t->fetch_ent[i] >= 0)
            continue;
        int best = -1;
        for (int k = 0; k < t->n; k++) {
            struct ent *e = &t->e[k];
            if (e->state != L_QUEUED)
                continue;
            if (now - e->want > WANT_MS) {                  /* scrolled away: let it go (it is queued again when painted) */
                e->state = L_NEW;
                continue;
            }
            if (best < 0 || e->want > t->e[best].want)
                best = k;
        }
        if (best < 0)
            break;
        struct ent *e = &t->e[best];
        char path[PATH_MAX + 32];
        file_of(t, e, path, sizeof(path));
        if (tvfetch_start(&t->fetch[i], e->url, path, 15)) {
            e->state = L_FETCHING;
            t->fetch_ent[i] = best;
        } else {
            e->state = L_NONE;
            changed = true;
        }
    }
    if (changed)
        t->gen++;
    return changed;
}

bool tvlogo_busy(const struct tvlogo *t)
{
    if (!t)
        return false;
    for (int i = 0; i < TVLOGO_FETCHES; i++)
        if (t->fetch_ent[i] >= 0)
            return true;
    for (int k = 0; k < t->n; k++)
        if (t->e[k].state == L_QUEUED)
            return true;
    return false;
}

unsigned tvlogo_gen(const struct tvlogo *t) { return t ? t->gen : 0; }

/* ---- pictures ---- */

static inline void unpack(uint32_t p, double *r, double *g, double *b, double *a)
{
    *a = (double)(p >> 24) / 255.0;
    *r = (double)((p >> 16) & 255) * *a;
    *g = (double)((p >> 8) & 255) * *a;
    *b = (double)(p & 255) * *a;
}

static inline uint32_t pack(double r, double g, double b, double a)
{
    if (a <= 0.0005)
        return 0;
    int R = (int)(r / a + 0.5), G = (int)(g / a + 0.5), B = (int)(b / a + 0.5), A = (int)(a * 255 + 0.5);
    R = R > 255 ? 255 : R;
    G = G > 255 ? 255 : G;
    B = B > 255 ? 255 : B;
    A = A > 255 ? 255 : A;
    return (uint32_t)A << 24 | (uint32_t)R << 16 | (uint32_t)G << 8 | (uint32_t)B;
}

void tvlogo_fit(const uint32_t *src, int sw, int sh, int bw, int bh, uint32_t *dst, int *dw, int *dh)
{
    int w = bw, h = (int)((long long)sh * bw / sw);
    if (h > bh) {
        h = bh;
        w = (int)((long long)sw * bh / sh);
    }
    w = w < 1 ? 1 : w > bw ? bw : w;
    h = h < 1 ? 1 : h > bh ? bh : h;
    *dw = w;
    *dh = h;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double r = 0, g = 0, b = 0, a = 0;
            if (w <= sw && h <= sh) {                       /* smaller: the average of the source pixels it covers */
                int x0 = (int)((long long)x * sw / w), x1 = (int)((long long)(x + 1) * sw / w);
                int y0 = (int)((long long)y * sh / h), y1 = (int)((long long)(y + 1) * sh / h);
                x1 = x1 > x0 ? x1 : x0 + 1;
                y1 = y1 > y0 ? y1 : y0 + 1;
                int n = 0;
                for (int yy = y0; yy < y1 && yy < sh; yy++)
                    for (int xx = x0; xx < x1 && xx < sw; xx++, n++) {
                        double pr, pg, pb, pa;
                        unpack(src[(size_t)yy * (size_t)sw + (size_t)xx], &pr, &pg, &pb, &pa);
                        r += pr;
                        g += pg;
                        b += pb;
                        a += pa;
                    }
                if (n) {
                    r /= n;
                    g /= n;
                    b /= n;
                    a /= n;
                }
            } else {                                        /* larger: bilinear */
                double fx = ((double)x + 0.5) * sw / w - 0.5, fy = ((double)y + 0.5) * sh / h - 0.5;
                fx = fx < 0 ? 0 : fx;
                fy = fy < 0 ? 0 : fy;
                int x0 = (int)fx, y0 = (int)fy, x1 = x0 + 1 < sw ? x0 + 1 : x0, y1 = y0 + 1 < sh ? y0 + 1 : y0;
                double tx = fx - x0, ty = fy - y0;
                const int xs[4] = { x0, x1, x0, x1 }, ys[4] = { y0, y0, y1, y1 };
                const double ws[4] = { (1 - tx) * (1 - ty), tx * (1 - ty), (1 - tx) * ty, tx * ty };
                for (int i = 0; i < 4; i++) {
                    double pr, pg, pb, pa;
                    unpack(src[(size_t)ys[i] * (size_t)sw + (size_t)xs[i]], &pr, &pg, &pb, &pa);
                    r += pr * ws[i];
                    g += pg * ws[i];
                    b += pb * ws[i];
                    a += pa * ws[i];
                }
            }
            dst[(size_t)y * (size_t)w + (size_t)x] = pack(r, g, b, a);
        }
}

bool tvlogo_is_light(const uint32_t *px, int w, int h)
{
    double lum = 0, seen = 0;
    size_t n = (size_t)w * (size_t)h, clear = 0;
    for (size_t i = 0; i < n; i++) {
        uint32_t p = px[i], a = p >> 24;
        if (a < 128)
            clear++;
        double wa = a / 255.0;
        lum += wa * (0.2126 * ((p >> 16) & 255) + 0.7152 * ((p >> 8) & 255) + 0.0722 * (p & 255)) / 255.0;
        seen += wa;
    }
    return n && clear * 10 >= n && seen > 0 && lum / seen > 0.82;
}
