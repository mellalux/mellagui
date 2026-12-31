#include "cctvlamp.h"

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "dvrip.h"
#include "json.h"
#include "smartsun.h"
#include "util.h"
#include "../src/lang.h"

#define LAMP_ON "KeepOpen"
#define LAMP_TRIES 3

struct cctv_lamp {
    pthread_t thread;
    pthread_mutex_t lock;
    char host[128], user[64], pass[96], file[PATH_MAX];
    int port;
    /* under the lock */
    int64_t until;
    bool done;
    int news;
};

bool cctv_lamp_night(void)
{
    time_t now = time(NULL);
    struct tm tm;
    int rise, set;
    localtime_r(&now, &tm);
    int at = tm.tm_hour * 60 + tm.tm_min;
    if (!sun_today(now, &rise, &set)) {
        rise = 7 * 60;
        set = 20 * 60;
    }
    return at < rise || at >= set;
}

/* Only letters: it goes back into the camera's JSON. */
static bool mode_word(const char *s)
{
    for (const char *p = s; *p; p++)
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
            return false;
    return *s != 0;
}

static bool file_read(const char *path, char *out, size_t cap)
{
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, out, cap - 1);
    close(fd);
    out[n > 0 ? n : 0] = 0;
    out[strcspn(out, "\n")] = 0;
    return mode_word(out);
}

static bool file_write(const char *path, const char *mode)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    bool ok = write(fd, mode, strlen(mode)) == (ssize_t)strlen(mode);
    return close(fd) == 0 && ok;
}

/* One visit to the camera: its lamp's mode into `was`, and `to` written over it when the mode is `only` (NULL = whatever it is). A new session each
 * time: between two visits there are minutes. 0 = done, 1 = it will not do (refused login, no lamp), -1 = it may do another time. */
static int visit(struct cctv_lamp *l, const char *only, const char *to, char *was, size_t cap)
{
    struct dv_session s;
    char err[160] = "", *reply = NULL;
    dv_init(&s);
    int r = dv_login(&s, l->host, l->port, l->user, l->pass, -1, err, sizeof(err));
    if (r != 0) {
        dv_close(&s);
        return r > 0 ? 1 : -1;
    }
    r = dv_config_get(&s, "Camera.WhiteLight", &reply, -1);
    if (r == 0) {
        struct json *j = json_parse(reply);
        snprintf(was, cap, "%s", json_str(j ? json_get(j, "Camera.WhiteLight") : NULL, "WorkMode", ""));
        json_free(j);
        if (!mode_word(was))
            r = 1;
        else if (to && (!only || !strcmp(was, only))) {
            char *value = dv_config_change(reply, "Camera.WhiteLight", "WorkMode", to);
            r = value ? dv_config_set(&s, "Camera.WhiteLight", value, -1) : 1;
            free(value);
            if (r == 603)
                r = 0;
        }
    }
    free(reply);
    dv_close(&s);
    return r < 0 ? -1 : r ? 1 : 0;
}

static void tell_news(struct cctv_lamp *l, int news)
{
    pthread_mutex_lock(&l->lock);
    l->news = news;
    pthread_mutex_unlock(&l->lock);
}

static bool expired(struct cctv_lamp *l, bool finish)
{
    pthread_mutex_lock(&l->lock);
    bool over = lm_mono_ms() >= l->until;
    if (over && finish)
        l->done = true;
    pthread_mutex_unlock(&l->lock);
    return over;
}

/* What was there goes back. The file stays when the camera could not be told. */
static void put_back(struct cctv_lamp *l, const char *before)
{
    char now[24];
    for (int i = 0; i < LAMP_TRIES; i++) {
        int r = visit(l, LAMP_ON, before, now, sizeof(now));
        if (r >= 0) {
            if (r == 0)
                unlink(l->file);
            return;
        }
        poll(NULL, 0, 1000);
    }
}

static void *lamp_thread(void *ud)
{
    struct cctv_lamp *l = ud;
    for (;;) {
        char saved[24] = "", mode[24] = "", before[24] = "";
        bool have = file_read(l->file, saved, sizeof(saved));
        if (visit(l, NULL, NULL, mode, sizeof(mode)) != 0) {
            if (!expired(l, false))
                tell_news(l, -1);
            break;
        }
        bool on = !strcmp(mode, LAMP_ON);
        if (have && on)
            snprintf(before, sizeof(before), "%s", saved);      /* (left on by us) */
        else if (!on && !expired(l, false))
            snprintf(before, sizeof(before), "%s", mode);
        else if (have)
            unlink(l->file);
        if (before[0]) {
            if (!file_write(l->file, before))
                break;                          /* (what cannot be remembered is not changed) */
            if (!on && !expired(l, false)) {
                if (visit(l, NULL, LAMP_ON, mode, sizeof(mode)) != 0) {
                    tell_news(l, -1);
                    put_back(l, before);
                    break;
                }
                tell_news(l, 1);
            }
            while (!expired(l, false))
                poll(NULL, 0, 100);
            put_back(l, before);
        }
        if (expired(l, true))
            return NULL;                        /* (else: asked for again while it was being put back) */
    }
    pthread_mutex_lock(&l->lock);
    l->done = true;
    pthread_mutex_unlock(&l->lock);
    return NULL;
}

struct cctv_lamp *cctv_lamp_start(const struct cctv_target *t, const char *state_file, int ms)
{
    struct cctv_lamp *l = calloc(1, sizeof(*l));
    if (!l)
        return NULL;
    snprintf(l->host, sizeof(l->host), "%s", t->host);
    snprintf(l->user, sizeof(l->user), "%s", t->user);
    snprintf(l->pass, sizeof(l->pass), "%s", t->password);
    snprintf(l->file, sizeof(l->file), "%s", state_file);
    l->port = t->port;
    l->until = lm_mono_ms() + ms;
    pthread_mutex_init(&l->lock, NULL);
    if (pthread_create(&l->thread, NULL, lamp_thread, l) != 0) {
        free(l);
        return NULL;
    }
    return l;
}

bool cctv_lamp_keep(struct cctv_lamp *l, int ms)
{
    pthread_mutex_lock(&l->lock);
    bool alive = !l->done;
    if (alive)
        l->until = lm_mono_ms() + ms;
    pthread_mutex_unlock(&l->lock);
    return alive;
}

void cctv_lamp_off(struct cctv_lamp *l) { cctv_lamp_keep(l, 0); }

bool cctv_lamp_done(struct cctv_lamp *l)
{
    pthread_mutex_lock(&l->lock);
    bool done = l->done;
    pthread_mutex_unlock(&l->lock);
    return done;
}

int cctv_lamp_news(struct cctv_lamp *l)
{
    pthread_mutex_lock(&l->lock);
    int news = l->news;
    l->news = 0;
    pthread_mutex_unlock(&l->lock);
    return news;
}

void cctv_lamp_free(struct cctv_lamp *l)
{
    if (!l)
        return;
    cctv_lamp_off(l);
    pthread_join(l->thread, NULL);
    pthread_mutex_destroy(&l->lock);
    free(l);
}
