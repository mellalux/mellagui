/* fthumbs.c - see fthumbs.h. */
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ficons.h"
#include "fthumbs.h"
#include "img.h"

#define SLOTS 600
#define MAX_BYTES ((size_t)64 << 20)

enum state { S_FREE, S_WANT, S_BUSY, S_DONE, S_FAIL };

struct slot {
    enum state state;
    char *path;
    time_t mtime;
    off_t size;
    int P;
    uint32_t *px;                       /* S_DONE */
    uint64_t frame, order;              /* the latest paint that asked, and the place in the queue in it */
};

static struct slot g_s[SLOTS];
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static uint64_t g_frame = 1, g_order;
static size_t g_bytes;
static bool g_started, g_fresh;

/* The next one to make: wanted by the latest paint, asked first. -1 = nothing. (The lock is held.) */
static int next_wanted(void)
{
    int best = -1;
    for (int i = 0; i < SLOTS; i++)
        if (g_s[i].state == S_WANT && g_s[i].frame == g_frame && (best < 0 || g_s[i].order < g_s[best].order))
            best = i;
    return best;
}

static uint32_t *make(const char *path, int P)
{
    struct stat st;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size >= FTHUMB_MAX_FILE)       /* (a pipe would be read for ever) */
        return NULL;
    struct lm_image img = { 0 };
    char err[80];
    if (lm_img_load_alpha(path, &img, err, sizeof(err)) != 0 || img.w <= 0 || img.h <= 0) {
        lm_img_free(&img);
        return NULL;
    }
    uint32_t *px = calloc((size_t)P * (size_t)P, 4);
    if (px)
        ficon_thumb(px, P, &img);
    lm_img_free(&img);
    return px;
}

static void *worker(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g_mu);
    for (;;) {
        int i = next_wanted();
        if (i < 0) {
            pthread_cond_wait(&g_cv, &g_mu);
            continue;
        }
        g_s[i].state = S_BUSY;                                          /* (a busy slot is never taken for another file) */
        const char *path = g_s[i].path;
        int P = g_s[i].P;
        pthread_mutex_unlock(&g_mu);
        uint32_t *px = make(path, P);
        pthread_mutex_lock(&g_mu);
        g_s[i].px = px;
        g_s[i].state = px ? S_DONE : S_FAIL;
        if (px)
            g_bytes += (size_t)P * (size_t)P * 4;
        g_fresh = true;
    }
    return NULL;
}

static void slot_free(struct slot *s)
{
    if (s->px)
        g_bytes -= (size_t)s->P * (size_t)s->P * 4;
    free(s->px);
    free(s->path);
    memset(s, 0, sizeof(*s));
}

/* A free slot with room for `need` more bytes, throwing out what was looked at longest ago; NULL when everything is in use. (The lock is held.) */
static struct slot *slot_take(size_t need)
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
        if (empty && g_bytes + need <= MAX_BYTES)
            return empty;
        if (!old)
            return g_bytes + need <= MAX_BYTES ? empty : NULL;
        slot_free(old);
    }
}

void fthumb_frame(void)
{
    pthread_mutex_lock(&g_mu);
    g_frame++;
    g_order = 0;
    pthread_mutex_unlock(&g_mu);
}

const uint32_t *fthumb_get(const char *path, time_t mtime, off_t size, int P)
{
    if (P <= 0 || P > 1024 || size <= 0 || size >= FTHUMB_MAX_FILE)
        return NULL;
    const uint32_t *res = NULL;
    pthread_mutex_lock(&g_mu);
    if (!g_started) {
        sigset_t all, old;
        sigfillset(&all);
        pthread_sigmask(SIG_BLOCK, &all, &old);                         /* (signals are the window thread's) */
        pthread_t th;
        if (pthread_create(&th, NULL, worker, NULL) == 0) {
            pthread_detach(th);
            g_started = true;
        }
        pthread_sigmask(SIG_SETMASK, &old, NULL);
    }
    struct slot *s = NULL;
    for (int i = 0; i < SLOTS && !s; i++)
        if (g_s[i].state != S_FREE && g_s[i].P == P && g_s[i].mtime == mtime && g_s[i].size == size && !strcmp(g_s[i].path, path))
            s = &g_s[i];
    if (!s && (s = slot_take((size_t)P * (size_t)P * 4))) {
        s->path = strdup(path);
        if (s->path) {
            s->state = S_WANT;
            s->mtime = mtime;
            s->size = size;
            s->P = P;
        } else {
            s = NULL;
        }
    }
    if (s) {
        if (s->frame != g_frame) {
            s->frame = g_frame;
            s->order = g_order++;
        }
        if (s->state == S_DONE)
            res = s->px;
        else if (s->state == S_WANT)
            pthread_cond_signal(&g_cv);
    }
    pthread_mutex_unlock(&g_mu);
    return res;
}

bool fthumb_busy(void)
{
    bool busy = false;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < SLOTS && !busy; i++)
        busy = g_s[i].state == S_BUSY || (g_started && g_s[i].state == S_WANT && g_s[i].frame == g_frame);
    pthread_mutex_unlock(&g_mu);
    return busy;
}

bool fthumb_fresh(void)
{
    pthread_mutex_lock(&g_mu);
    bool f = g_fresh;
    g_fresh = false;
    pthread_mutex_unlock(&g_mu);
    return f;
}

int fthumb_count(void)
{
    int n = 0;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < SLOTS; i++)
        n += g_s[i].state == S_DONE;
    pthread_mutex_unlock(&g_mu);
    return n;
}
