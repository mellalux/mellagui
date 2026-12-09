/*
 * wlwatch.h - one folder watched with inotify, a burst of changes is ONE event (header only).
 *
 * A program that lists a folder (a picture viewer's strip, the Open / Save as list) shows what was there when it read the folder; a file that a
 * download, a terminal or another program makes, moves or removes meanwhile did not show. This tells when to read it again.
 *
 *   struct wlwatch k = {0};                     (all zero = off)
 *   wlwatch_set(&k, "/home/me/Pictures");       start watching (the same folder again does nothing; NULL or "" stops)
 *   poll(.. wlwatch_fd(&k) ..), timeout wlwatch_timeout(&k, t)
 *   if (wlwatch_poll(&k)) read the folder again   (true once, after the changes were quiet for 200 ms, or 1 s after the first of a long stream)
 *
 * Only this folder, not the ones below it. A network folder is never watched by the programs (inotify says nothing about the other side).
 */
#ifndef LM_WLWATCH_H
#define LM_WLWATCH_H

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>

#define WLWATCH_QUIET_MS 200
#define WLWATCH_LONGEST_MS 1000

struct wlwatch {
    bool on;
    int fd, wd;
    char dir[PATH_MAX];
    int64_t first, due;                         /* ms (monotonic) of the first change of the burst and when it is taken as over; due 0 = nothing waits */
};

static inline int64_t wlwatch_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static inline void wlwatch_stop(struct wlwatch *k)
{
    if (k->on)
        close(k->fd);                           /* (closing the descriptor ends its watch too) */
    memset(k, 0, sizeof(*k));
}

/* False when the folder cannot be watched (it is not there, no watches left): nothing then waits for it. */
static inline bool wlwatch_set(struct wlwatch *k, const char *dir)
{
    if (!dir || !dir[0]) {
        wlwatch_stop(k);
        return true;
    }
    if (k->on && !strcmp(k->dir, dir))
        return true;
    wlwatch_stop(k);
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (fd < 0)
        return false;
    int wd = inotify_add_watch(fd, dir, IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB | IN_DELETE_SELF | IN_MOVE_SELF);
    if (wd < 0) {
        close(fd);
        return false;
    }
    k->on = true;
    k->fd = fd;
    k->wd = wd;
    snprintf(k->dir, sizeof(k->dir), "%s", dir);
    return true;
}

static inline int wlwatch_fd(const struct wlwatch *k)
{
    return k->on ? k->fd : -1;
}

/* Reads what came; true once when a change has settled. A folder that went away ends the watch (the program reads it again once, finds it gone). */
static inline bool wlwatch_poll(struct wlwatch *k)
{
    if (!k->on)
        return false;
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    bool any = false, gone = false;
    ssize_t r;
    while ((r = read(k->fd, buf, sizeof(buf))) > 0) {
        any = true;
        for (char *p = buf; p < buf + r;) {
            const struct inotify_event *e = (const struct inotify_event *)(const void *)p;
            if (e->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF))
                gone = true;
            p += sizeof(*e) + e->len;
        }
    }
    int64_t now = wlwatch_now();
    if (any) {
        if (!k->due)
            k->first = now;
        k->due = now + WLWATCH_QUIET_MS;
        if (k->due > k->first + WLWATCH_LONGEST_MS)
            k->due = k->first + WLWATCH_LONGEST_MS;
    }
    if (gone) {                                 /* the folder was moved or removed: the watch is over, the program reads it once more (and sets it again) */
        wlwatch_stop(k);
        return true;
    }
    if (k->due && now >= k->due) {
        k->due = 0;
        return true;
    }
    return false;
}

/* How long a poll may wait (milliseconds) without missing the end of a burst: `t` (-1 = for ever) or less. */
static inline int wlwatch_timeout(const struct wlwatch *k, int t)
{
    if (!k->due)
        return t;
    int64_t left = k->due - wlwatch_now();
    int w = left < 0 ? 0 : left > 2000 ? 2000 : (int)left;
    return t < 0 || w < t ? w : t;
}

#endif
