/* photothumb.c - see photothumb.h. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exif.h"
#include "jpegenc.h"
#include "photothumb.h"
#include "util.h"

#define SLOTS 700
#define BIGS 4
#define WORKERS 2
#define MAX_BYTES ((size_t)96 << 20)
#define SQ_BYTES ((size_t)PT_SIZE * PT_SIZE * 4)

enum state { S_FREE, S_WANT, S_BUSY, S_DONE, S_FAIL };

struct slot {
    enum state state;
    char *path;
    int64_t mtime, size;
    uint32_t *px;                       /* the square (maybe the EXIF stand-in: final false) */
    bool final;
    bool quick_tried;                   /* the disk and the EXIF picture were looked at */
    uint64_t frame, order;
};

struct big {
    enum state state;
    char *path;
    int64_t mtime, size;
    int maxw, maxh;
    struct lm_image img;
    uint64_t used;
};

static struct slot g_s[SLOTS];
static struct big g_b[BIGS];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static uint64_t g_frame = 1, g_order, g_use;
static size_t g_bytes;
static bool g_started, g_fresh;
static int g_made, g_disk;
static uint32_t *g_retired[2 * SLOTS];  /* squares replaced while the window may still draw them: freed at the next pt_frame() */
static int g_nret;

static void retire(uint32_t *px)
{
    if (!px)
        return;
    if (g_nret < (int)(sizeof(g_retired) / sizeof(g_retired[0])))
        g_retired[g_nret++] = px;
    else
        free(px);                                                       /* (cannot happen: one stand-in a slot) */
}

/* ---------------------------------------------------------------- helpers ---------------------------------------------------------------- */

uint64_t pt_hash(const char *path, int64_t mtime, int64_t size)
{
    uint64_t h = 1469598103934665603ull;
    char tail[64];
    snprintf(tail, sizeof(tail), "\n%lld\n%lld", (long long)mtime, (long long)size);
    for (const char *p = path; *p; p++)
        h = (h ^ (unsigned char)*p) * 1099511628211ull;
    for (const char *p = tail; *p; p++)
        h = (h ^ (unsigned char)*p) * 1099511628211ull;
    return h;
}

static void cache_root(char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/photos", x);
    else
        snprintf(out, n, "%s/.cache/mellagui/photos", home ? home : "/tmp");
}

void pt_cache_path(const char *path, int64_t mtime, int64_t size, char *out, size_t n)
{
    char root[PATH_MAX - 64];
    cache_root(root, sizeof(root));
    uint64_t h = pt_hash(path, mtime, size);
    snprintf(out, n, "%s/thumbs/%02x/%016llx.jpg", root, (unsigned)(h >> 56), (unsigned long long)h);
}

void pt_mkdirs(const char *dir)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", dir);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0700);
            *s = '/';
        }
    mkdir(p, 0700);
}

bool pt_save_jpeg(const char *path, const uint32_t *px, int w, int h, int quality)
{
    char dir[PATH_MAX], tmp[PATH_MAX + 16];
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        pt_mkdirs(dir);
    }
    size_t len = 0;
    uint8_t *jpg = lm_jpeg_encode_xrgb(px, w, h, (size_t)w * 4, quality, &len);
    if (!jpg)
        return false;
    snprintf(tmp, sizeof(tmp), "%s.%d-%lx.new", path, (int)getpid(), (unsigned long)pthread_self());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = fd >= 0;
    for (size_t off = 0; ok && off < len;) {
        ssize_t k = write(fd, jpg + off, len - off);
        if (k <= 0)
            ok = false;
        else
            off += (size_t)k;
    }
    if (fd >= 0 && close(fd) != 0)
        ok = false;
    free(jpg);
    if (ok)
        ok = rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

/* the average of the source box [x0, x1) x [y0, y1) */
static uint32_t box(const struct lm_image *s, int x0, int y0, int x1, int y1)
{
    uint32_t r = 0, g = 0, b = 0, n = 0;
    for (int y = y0; y < y1; y++) {
        const uint32_t *row = s->px + (size_t)y * (size_t)s->w;
        for (int x = x0; x < x1; x++) {
            uint32_t p = row[x];
            r += p >> 16 & 255;
            g += p >> 8 & 255;
            b += p & 255;
            n++;
        }
    }
    if (!n)
        return 0;
    return (r / n) << 16 | (g / n) << 8 | (b / n);
}

bool pt_square(const struct lm_image *src, int size, uint32_t *out)
{
    if (!src->px || src->w <= 0 || src->h <= 0 || size <= 0)
        return false;
    int side = LM_MIN(src->w, src->h), ox = (src->w - side) / 2, oy = (src->h - side) / 2;
    for (int y = 0; y < size; y++) {
        int y0 = oy + (int)((int64_t)y * side / size), y1 = LM_MAX(y0 + 1, oy + (int)((int64_t)(y + 1) * side / size));
        for (int x = 0; x < size; x++) {
            int x0 = ox + (int)((int64_t)x * side / size), x1 = LM_MAX(x0 + 1, ox + (int)((int64_t)(x + 1) * side / size));
            out[(size_t)y * size + x] = box(src, x0, y0, LM_MIN(x1, src->w), LM_MIN(y1, src->h));
        }
    }
    return true;
}

bool pt_fit(const struct lm_image *src, int maxw, int maxh, struct lm_image *out)
{
    memset(out, 0, sizeof(*out));
    if (!src->px || src->w <= 0 || src->h <= 0 || maxw <= 0 || maxh <= 0)
        return false;
    double k = LM_MIN(1.0, LM_MIN((double)maxw / src->w, (double)maxh / src->h));
    int w = LM_MAX(1, (int)(src->w * k + 0.5)), h = LM_MAX(1, (int)(src->h * k + 0.5));
    out->px = malloc((size_t)w * (size_t)h * 4);
    if (!out->px)
        return false;
    out->w = w;
    out->h = h;
    if (w == src->w && h == src->h) {
        memcpy(out->px, src->px, (size_t)w * (size_t)h * 4);
        return true;
    }
    for (int y = 0; y < h; y++) {
        int y0 = (int)((int64_t)y * src->h / h), y1 = LM_MAX(y0 + 1, (int)((int64_t)(y + 1) * src->h / h));
        for (int x = 0; x < w; x++) {
            int x0 = (int)((int64_t)x * src->w / w), x1 = LM_MAX(x0 + 1, (int)((int64_t)(x + 1) * src->w / w));
            out->px[(size_t)y * w + x] = box(src, x0, y0, LM_MIN(x1, src->w), LM_MIN(y1, src->h));
        }
    }
    return true;
}

bool pt_exif_thumb(const char *path, struct lm_image *out)
{
    memset(out, 0, sizeof(*out));
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    enum { HEAD = 128 << 10 };
    uint8_t *b = malloc(HEAD);
    ssize_t n = b ? pread(fd, b, HEAD, 0) : -1;
    close(fd);
    struct lm_exif x;
    bool ok = false;
    if (n > 0 && lm_exif_read_mem(b, (size_t)n, &x) && x.thumb_len && x.thumb_at + x.thumb_len <= (size_t)n) {
        char err[80];
        ok = lm_jpeg_decode(b + x.thumb_at, x.thumb_len, out, err, sizeof(err)) == 0 && out->w > 0 && out->h > 0;
        if (ok && x.orientation >= 2)
            lm_img_orient(out, x.orientation);
        if (!ok)
            lm_img_free(out);
    }
    free(b);
    return ok;
}

/* ---------------------------------------------------------------- making ---------------------------------------------------------------- */

static bool load_square(const char *file, uint32_t *px)
{
    struct lm_image img = { 0 };
    char err[80];
    bool ok = lm_img_load(file, &img, err, sizeof(err)) == 0 && img.w > 0 && img.h > 0;
    if (ok && img.w == PT_SIZE && img.h == PT_SIZE)
        memcpy(px, img.px, SQ_BYTES);
    else if (ok)
        ok = pt_square(&img, PT_SIZE, px);
    lm_img_free(&img);
    return ok;
}

/* the disk, else the EXIF picture: NULL = neither (final says which) */
static uint32_t *make_quick(const char *path, int64_t mtime, int64_t size, bool *final)
{
    char cp[PATH_MAX];
    pt_cache_path(path, mtime, size, cp, sizeof(cp));
    uint32_t *px = malloc(SQ_BYTES);
    if (!px)
        return NULL;
    if (load_square(cp, px)) {
        *final = true;
        pthread_mutex_lock(&g_mu);
        g_disk++;
        pthread_mutex_unlock(&g_mu);
        return px;
    }
    struct lm_image t;
    if (pt_exif_thumb(path, &t)) {
        bool ok = pt_square(&t, PT_SIZE, px);
        lm_img_free(&t);
        if (ok) {
            *final = false;
            return px;
        }
    }
    free(px);
    return NULL;
}

static void store_square(const char *path, int64_t mtime, int64_t size, const uint32_t *px)
{
    char cp[PATH_MAX];
    pt_cache_path(path, mtime, size, cp, sizeof(cp));
    pt_save_jpeg(cp, px, PT_SIZE, PT_SIZE, 85);
}

static uint32_t *make_full(const char *path, int64_t mtime, int64_t size)
{
    struct lm_image img = { 0 };
    char err[80];
    if (lm_img_load(path, &img, err, sizeof(err)) != 0 || img.w <= 0 || img.h <= 0) {
        lm_img_free(&img);
        return NULL;
    }
    uint32_t *px = malloc(SQ_BYTES);
    if (px && !pt_square(&img, PT_SIZE, px)) {
        free(px);
        px = NULL;
    }
    lm_img_free(&img);
    if (px) {
        store_square(path, mtime, size, px);
        pthread_mutex_lock(&g_mu);
        g_made++;
        pthread_mutex_unlock(&g_mu);
    }
    return px;
}

void pt_store(const char *path, int64_t mtime, int64_t size, const struct lm_image *img)
{
    char cp[PATH_MAX];
    pt_cache_path(path, mtime, size, cp, sizeof(cp));
    struct stat st;
    if (stat(cp, &st) == 0)
        return;
    uint32_t *px = malloc(SQ_BYTES);
    if (px && pt_square(img, PT_SIZE, px))
        store_square(path, mtime, size, px);
    free(px);
}

/* ---------------------------------------------------------------- the workers ---------------------------------------------------------------- */

/* What to do next (the lock is held): a big picture first, then the quick looks of the latest frame, then the whole pictures, in the order asked. */
static int next_job(bool *big, bool *quick)
{
    for (int i = 0; i < BIGS; i++)
        if (g_b[i].state == S_WANT) {
            *big = true;
            return i;
        }
    *big = false;
    int best = -1;
    bool best_quick = false;
    for (int i = 0; i < SLOTS; i++) {
        struct slot *s = &g_s[i];
        if (s->state != S_WANT || s->frame != g_frame)
            continue;
        bool q = !s->quick_tried;
        if (best < 0 || (q && !best_quick) || (q == best_quick && s->order < g_s[best].order)) {
            best = i;
            best_quick = q;
        }
    }
    *quick = best_quick;
    return best;
}

static void *worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_mu);
    for (;;) {
        bool big, quick;
        int i = next_job(&big, &quick);
        if (i < 0) {
            pthread_cond_wait(&g_cv, &g_mu);
            continue;
        }
        if (big) {
            struct big *b = &g_b[i];
            b->state = S_BUSY;
            char *path = strdup(b->path);
            int mw = b->maxw, mh = b->maxh;
            pthread_mutex_unlock(&g_mu);
            struct lm_image img = { 0 }, fit = { 0 };
            char err[80];
            bool ok = path && lm_img_load(path, &img, err, sizeof(err)) == 0 && pt_fit(&img, mw, mh, &fit);
            lm_img_free(&img);
            free(path);
            pthread_mutex_lock(&g_mu);
            b->img = fit;
            b->state = ok ? S_DONE : S_FAIL;
            g_fresh = true;
            continue;
        }
        struct slot *s = &g_s[i];
        s->state = S_BUSY;                                              /* (a busy slot is never taken for another file) */
        char *path = strdup(s->path);
        int64_t mt = s->mtime, sz = s->size;
        pthread_mutex_unlock(&g_mu);
        uint32_t *px = NULL;
        bool final = false;
        if (path)
            px = quick ? make_quick(path, mt, sz, &final) : make_full(path, mt, sz);
        if (!quick && px)
            final = true;
        free(path);
        pthread_mutex_lock(&g_mu);
        if (quick) {
            s->quick_tried = true;
            if (px) {
                if (!s->px)
                    g_bytes += SQ_BYTES;
                retire(s->px);
                s->px = px;
                s->final = final;
                g_fresh = true;
            }
            s->state = final ? S_DONE : S_WANT;
        } else {
            if (px) {
                if (!s->px)
                    g_bytes += SQ_BYTES;
                retire(s->px);
                s->px = px;
                s->final = true;
            }
            s->state = px ? S_DONE : S_FAIL;
            g_fresh = true;
        }
    }
    return NULL;
}

static void start(void)
{
    if (g_started)
        return;
    lm_jpeg_encode_init();
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);                             /* (signals are the window thread's) */
    for (int i = 0; i < WORKERS; i++) {
        pthread_t th;
        if (pthread_create(&th, NULL, worker, NULL) == 0) {
            pthread_detach(th);
            g_started = true;
        }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

static void slot_free(struct slot *s)
{
    if (s->px)
        g_bytes -= SQ_BYTES;
    free(s->px);
    free(s->path);
    memset(s, 0, sizeof(*s));
}

static struct slot *slot_take(void)
{
    for (;;) {
        struct slot *empty = NULL, *old = NULL;
        for (int i = 0; i < SLOTS; i++) {
            struct slot *s = &g_s[i];
            if (s->state == S_FREE)
                empty = s;
            else if (s->state != S_BUSY && s->frame != g_frame && (!old || s->frame < old->frame))
                old = s;
        }
        if (empty && g_bytes + SQ_BYTES <= MAX_BYTES)
            return empty;
        if (!old)
            return empty;
        slot_free(old);
    }
}

/* ---------------------------------------------------------------- the window's side ---------------------------------------------------------------- */

void pt_frame(void)
{
    pthread_mutex_lock(&g_mu);
    g_frame++;
    g_order = 0;
    for (int i = 0; i < g_nret; i++)
        free(g_retired[i]);
    g_nret = 0;
    pthread_mutex_unlock(&g_mu);
}

const uint32_t *pt_get(const char *path, int64_t mtime, int64_t size, bool *final, bool *failed)
{
    *final = *failed = false;
    const uint32_t *res = NULL;
    pthread_mutex_lock(&g_mu);
    start();
    struct slot *s = NULL;
    for (int i = 0; i < SLOTS && !s; i++)
        if (g_s[i].state != S_FREE && g_s[i].mtime == mtime && g_s[i].size == size && !strcmp(g_s[i].path, path))
            s = &g_s[i];
    if (!s && (s = slot_take())) {
        s->path = strdup(path);
        if (s->path) {
            s->state = S_WANT;
            s->mtime = mtime;
            s->size = size;
        } else {
            s = NULL;
        }
    }
    if (s) {
        if (s->frame != g_frame) {
            s->frame = g_frame;
            s->order = g_order++;
        }
        res = s->px;
        *final = s->final;
        *failed = s->state == S_FAIL;
        if (s->state == S_WANT)
            pthread_cond_signal(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);
    return res;
}

const struct lm_image *pt_big(const char *path, int64_t mtime, int64_t size, int maxw, int maxh, bool ahead, bool *failed)
{
    *failed = false;
    const struct lm_image *res = NULL;
    pthread_mutex_lock(&g_mu);
    start();
    struct big *b = NULL;
    for (int i = 0; i < BIGS && !b; i++)
        if (g_b[i].state != S_FREE && g_b[i].mtime == mtime && g_b[i].size == size && g_b[i].maxw == maxw && g_b[i].maxh == maxh && !strcmp(g_b[i].path, path))
            b = &g_b[i];
    if (!b) {
        struct big *old = NULL;                                         /* the one used longest ago, never a busy one */
        for (int i = 0; i < BIGS; i++)
            if (g_b[i].state != S_BUSY && (!old || g_b[i].state == S_FREE || (old->state != S_FREE && g_b[i].used < old->used)))
                old = &g_b[i];
        if (old) {
            free(old->path);
            lm_img_free(&old->img);
            memset(old, 0, sizeof(*old));
            old->path = strdup(path);
            if (old->path) {
                old->state = S_WANT;
                old->mtime = mtime;
                old->size = size;
                old->maxw = maxw;
                old->maxh = maxh;
                b = old;
                pthread_cond_signal(&g_cv);
            }
        }
    }
    if (b) {
        b->used = ++g_use + (ahead ? 0 : 1000000);                     /* (the one shown outlives the ones made ahead) */
        if (b->state == S_DONE && !ahead)
            res = &b->img;
        *failed = b->state == S_FAIL;
    }
    pthread_mutex_unlock(&g_mu);
    return res;
}

bool pt_busy(void)
{
    bool busy = false;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < BIGS && !busy; i++)
        busy = g_b[i].state == S_WANT || g_b[i].state == S_BUSY;
    for (int i = 0; i < SLOTS && !busy; i++)
        busy = g_s[i].state == S_BUSY || (g_started && g_s[i].state == S_WANT && g_s[i].frame == g_frame);
    pthread_mutex_unlock(&g_mu);
    return busy;
}

bool pt_fresh(void)
{
    pthread_mutex_lock(&g_mu);
    bool f = g_fresh;
    g_fresh = false;
    pthread_mutex_unlock(&g_mu);
    return f;
}

int pt_made(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_made;
    pthread_mutex_unlock(&g_mu);
    return n;
}

int pt_from_disk(void)
{
    pthread_mutex_lock(&g_mu);
    int n = g_disk;
    pthread_mutex_unlock(&g_mu);
    return n;
}
