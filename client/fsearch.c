/* fsearch.c - see fsearch.h. */
#include "fsearch.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WHAT_MAX 256
#define NOTE_TEXT 120                   /* bytes of the line a note shows */

struct fsearch {
    char root[PATH_MAX];
    char what[WHAT_MAX];                /* folded */
    bool contents, hidden, pattern;
    atomic_bool cancel;
    atomic_int refs;                    /* the caller and the thread: whoever lets go last frees */
    pthread_mutex_t mu;                 /* guards the rest */
    struct fsearch_hit *hit;
    int n, cap, taken, found;
    struct fsearch_stats st;
    bool over;
};

/* ---- folding ------------------------------------------------------------------------------------------------------------ */

/* The small letter of a capital one, for the letters whose two forms are equally long in UTF-8. */
static unsigned lower_of(unsigned c)
{
    if (c >= 'A' && c <= 'Z')
        return c + 32;
    if (c < 0xc0)
        return c;
    if (c <= 0xde)
        return c == 0xd7 ? c : c + 32;
    if (c >= 0x100 && c <= 0x177) {
        if (c >= 0x139 && c <= 0x148)
            return c & 1 ? c + 1 : c;
        if (c == 0x130 || c == 0x138 || c == 0x149)
            return c;
        return c & 1 ? c : c + 1;
    }
    if (c == 0x178)
        return 0xff;
    if (c >= 0x179 && c <= 0x17e)
        return c & 1 ? c + 1 : c;
    if (c >= 0x391 && c <= 0x3ab && c != 0x3a2)
        return c + 32;
    if (c >= 0x400 && c <= 0x40f)
        return c + 80;
    if (c >= 0x410 && c <= 0x42f)
        return c + 32;
    return c;
}

/* Makes the capitals small, in place (nothing moves; bytes that are no UTF-8 stay). */
static void fold(char *s, size_t n)
{
    unsigned char *p = (unsigned char *)s;
    for (size_t i = 0; i < n; i++) {
        if (p[i] < 0x80) {
            p[i] = (unsigned char)lower_of(p[i]);
        } else if (p[i] >= 0xc2 && p[i] <= 0xdf && i + 1 < n && (p[i + 1] & 0xc0) == 0x80) {
            unsigned c = lower_of((unsigned)(p[i] & 0x1f) << 6 | (p[i + 1] & 0x3f));
            p[i] = (unsigned char)(0xc0 | c >> 6);
            p[i + 1] = (unsigned char)(0x80 | (c & 0x3f));
            i++;
        }
    }
}

static const char *find(const char *hay, size_t n, const char *needle, size_t m)
{
    if (!m || m > n)
        return NULL;
    const char *end = hay + n - m + 1;
    for (const char *p = hay; p < end; p++) {
        p = memchr(p, needle[0], (size_t)(end - p));
        if (!p)
            return NULL;
        if (!memcmp(p, needle, m))
            return p;
    }
    return NULL;
}

static const char *next_char(const char *s)
{
    s++;
    while (((unsigned char)*s & 0xc0) == 0x80)
        s++;
    return s;
}

/* * stands for any run, ? for one character; the whole name has to fit. */
static bool glob_fits(const char *pat, const char *s)
{
    const char *star = NULL, *from = NULL;
    while (*s) {
        if (*pat == '*') {
            star = ++pat;
            from = s;
        } else if (*pat == '?') {
            pat++;
            s = next_char(s);
        } else if (*pat == *s) {
            pat++;
            s++;
        } else if (star) {
            pat = star;
            s = from = next_char(from);
        } else {
            return false;
        }
    }
    while (*pat == '*')
        pat++;
    return !*pat;
}

static bool folded_name_fits(const char *name, const char *what, bool pattern)
{
    char low[NAME_MAX + 1];
    snprintf(low, sizeof(low), "%s", name);
    fold(low, strlen(low));
    return pattern ? glob_fits(what, low) : strstr(low, what) != NULL;
}

bool fsearch_name_fits(const char *name, const char *what)
{
    char w[WHAT_MAX];
    snprintf(w, sizeof(w), "%s", what);
    fold(w, strlen(w));
    return w[0] && folded_name_fits(name, w, strpbrk(w, "*?") != NULL);
}

/* ---- the walk ------------------------------------------------------------------------------------------------------------ */

static void unref(struct fsearch *s)
{
    if (atomic_fetch_sub(&s->refs, 1) != 1)
        return;
    for (int i = s->taken; i < s->n; i++) {
        free(s->hit[i].name);
        free(s->hit[i].note);
    }
    free(s->hit);
    pthread_mutex_destroy(&s->mu);
    free(s);
}

/* The line around byte `at`, without control characters, cut at a character's edge. */
static char *line_note(const char *text, size_t n, size_t at, size_t m)
{
    size_t from = at, to = at + m;
    long line = 1;
    for (size_t i = 0; i < at; i++)
        line += text[i] == '\n';
    while (from && text[from - 1] != '\n' && at - from < NOTE_TEXT / 3)
        from--;
    while (from < at && ((unsigned char)text[from] & 0xc0) == 0x80)
        from++;
    while (from < at && (text[from] == ' ' || text[from] == '\t'))
        from++;
    while (to < n && text[to] != '\n' && to - from < NOTE_TEXT)
        to++;
    while (to < n && to > from && ((unsigned char)text[to] & 0xc0) == 0x80)
        to--;
    size_t len = to > from ? to - from : 0;
    char *o = malloc(len + 48);
    if (!o)
        return NULL;
    int k = snprintf(o, 40, "line %ld: ", line);
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[from + i];
        o[k++] = c < 32 || c == 127 ? ' ' : (char)c;
    }
    o[k] = 0;
    return o;
}

/* Is `what` inside the file? A note of the first place, or NULL. */
static char *content_note(struct fsearch *s, const char *path, long long size)
{
    if (size <= 0 || size > FSEARCH_BIG)
        return NULL;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOCTTY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct stat st;
    char *text = NULL, *low = NULL, *note = NULL;
    size_t got = 0;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (text = malloc((size_t)size))) {
        while (got < (size_t)size && !atomic_load(&s->cancel)) {
            ssize_t r = read(fd, text + got, (size_t)size - got);
            if (r <= 0)
                break;
            got += (size_t)r;
        }
    }
    close(fd);
    if (got && !memchr(text, 0, got < 8192 ? got : 8192) && (low = malloc(got))) {
        memcpy(low, text, got);
        fold(low, got);
        const char *at = find(low, got, s->what, strlen(s->what));
        if (at)
            note = line_note(text, got, (size_t)(at - low), strlen(s->what));
    }
    free(low);
    free(text);
    return note;
}

/* Puts a hit on the list; false when there is no room for more. */
static bool add_hit(struct fsearch *s, const char *rel, char *note, const struct stat *st, bool dir, bool broken)
{
    pthread_mutex_lock(&s->mu);
    bool ok = s->found < FSEARCH_MAX;
    if (!ok)
        s->st.cut = true;
    if (ok && s->n == s->cap) {
        int nc = s->cap ? s->cap * 2 : 64;
        struct fsearch_hit *h = realloc(s->hit, (size_t)nc * sizeof(*h));
        if (h) {
            s->hit = h;
            s->cap = nc;
        } else {
            ok = false;
        }
    }
    char *name = ok ? strdup(rel) : NULL;
    if (name) {
        s->hit[s->n++] = (struct fsearch_hit){ .name = name, .note = note, .dir = dir, .broken = broken, .exec = !dir && !broken && (st->st_mode & 0111),
                                               .size = st->st_size, .mtime = st->st_mtime };
        s->found++;
    } else {
        free(note);
        ok = false;
    }
    pthread_mutex_unlock(&s->mu);
    return ok;
}

struct todo {
    struct todo *next;
    char rel[];                         /* "" = the root */
};

static bool left_alone(const struct fsearch *s, const char *path)
{
    static const char *const virt[] = { "/proc", "/sys", "/dev", "/run" };
    for (size_t i = 0; i < sizeof(virt) / sizeof(virt[0]); i++) {
        size_t l = strlen(virt[i]);
        if (!strcmp(path, virt[i]) && !(!strncmp(s->root, virt[i], l) && (!s->root[l] || s->root[l] == '/')))
            return true;
    }
    return false;
}

static void *walk(void *arg)
{
    struct fsearch *s = arg;
    struct todo *head = calloc(1, sizeof(*head) + 1), *tail = head;
    bool go = true;
    while (head) {
        struct todo *t = head;
        char dir[PATH_MAX];
        bool fits = snprintf(dir, sizeof(dir), "%s%s%s", s->root, t->rel[0] && strcmp(s->root, "/") ? "/" : "", t->rel) < (int)sizeof(dir);
        DIR *d = go && fits && !atomic_load(&s->cancel) ? opendir(dir) : NULL;
        if (go && fits && !d && !atomic_load(&s->cancel)) {
            pthread_mutex_lock(&s->mu);
            s->st.unread++;
            pthread_mutex_unlock(&s->mu);
        }
        long files = 0;
        struct dirent *de;
        while (d && go && !atomic_load(&s->cancel) && (de = readdir(d))) {
            const char *nm = de->d_name;
            if (!strcmp(nm, ".") || !strcmp(nm, "..") || (nm[0] == '.' && !s->hidden))
                continue;
            char rel[PATH_MAX], path[PATH_MAX];
            if (snprintf(rel, sizeof(rel), "%s%s%s", t->rel, t->rel[0] ? "/" : "", nm) >= (int)sizeof(rel) ||
                snprintf(path, sizeof(path), "%s/%s", strcmp(dir, "/") ? dir : "", nm) >= (int)sizeof(path))
                continue;
            struct stat st, ls;
            if (lstat(path, &ls) < 0)
                continue;
            bool link = S_ISLNK(ls.st_mode), broken = false;
            if (!link)
                st = ls;
            else if (stat(path, &st) < 0) {
                st = ls;
                broken = true;
            }
            bool isdir = !broken && S_ISDIR(st.st_mode);
            files += !isdir;
            if (folded_name_fits(nm, s->what, s->pattern)) {
                go = add_hit(s, rel, NULL, &st, isdir, broken);
            } else if (s->contents && !isdir && !broken && S_ISREG(st.st_mode)) {
                char *note = content_note(s, path, st.st_size);
                if (note)
                    go = add_hit(s, rel, note, &st, false, false);
            }
            if (isdir && !link && !left_alone(s, path)) {
                size_t l = strlen(rel);
                struct todo *n = malloc(sizeof(*n) + l + 1);
                if (n) {
                    n->next = NULL;
                    memcpy(n->rel, rel, l + 1);
                    tail->next = n;
                    tail = n;
                }
            }
        }
        if (d) {
            closedir(d);
            pthread_mutex_lock(&s->mu);
            s->st.folders++;
            s->st.files += files;
            pthread_mutex_unlock(&s->mu);
        }
        head = t->next;
        free(t);
    }
    pthread_mutex_lock(&s->mu);
    s->over = true;
    pthread_mutex_unlock(&s->mu);
    unref(s);
    return NULL;
}

struct fsearch *fsearch_start(const char *root, const char *what, bool contents, bool hidden)
{
    if (!what[0])
        return NULL;
    struct fsearch *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    snprintf(s->root, sizeof(s->root), "%s", root);
    snprintf(s->what, sizeof(s->what), "%s", what);
    fold(s->what, strlen(s->what));
    s->pattern = strpbrk(s->what, "*?") != NULL;
    s->contents = contents;
    s->hidden = hidden;
    atomic_init(&s->refs, 2);
    pthread_mutex_init(&s->mu, NULL);
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);        /* nobody waits: a walk stuck on a dead mount stays where it is */
    pthread_t th;
    int r = pthread_create(&th, &at, walk, s);
    pthread_attr_destroy(&at);
    if (r) {
        pthread_mutex_destroy(&s->mu);
        free(s);
        return NULL;
    }
    return s;
}

int fsearch_take(struct fsearch *s, struct fsearch_hit *out, int max)
{
    pthread_mutex_lock(&s->mu);
    int k = s->n - s->taken < max ? s->n - s->taken : max;
    if (k > 0)
        memcpy(out, s->hit + s->taken, (size_t)k * sizeof(*out));
    s->taken += k;
    if (s->taken == s->n)
        s->taken = s->n = 0;
    pthread_mutex_unlock(&s->mu);
    return k;
}

bool fsearch_done(struct fsearch *s)
{
    pthread_mutex_lock(&s->mu);
    bool done = s->over && s->taken == s->n;
    pthread_mutex_unlock(&s->mu);
    return done;
}

void fsearch_stats(struct fsearch *s, struct fsearch_stats *st)
{
    pthread_mutex_lock(&s->mu);
    *st = s->st;
    pthread_mutex_unlock(&s->mu);
}

void fsearch_stop(struct fsearch *s)
{
    if (!s)
        return;
    atomic_store(&s->cancel, true);
    unref(s);
}
