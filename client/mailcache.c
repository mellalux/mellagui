/*
 * mailcache.c - the mail kept on this computer (mailcache.h).
 */
#include "mailcache.h"

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LIST_MAGIC "mellagui-mail-list 2\n"
#define LIST_MAX 200

static const char *g_root;              /* (the selftest's) */

static uint64_t hash(const char *s)
{
    uint64_t h = 14695981039346656037ull;
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return h;
}

static bool root(char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
    int k = g_root ? snprintf(out, n, "%s", g_root) : x && x[0] == '/' ? snprintf(out, n, "%s/mellagui/mail", x)
            : h && h[0] == '/' ? snprintf(out, n, "%s/.cache/mellagui/mail", h) : -1;
    return k > 0 && (size_t)k < n;
}

/* The account's directory; `make`: created with those above it. */
static bool account_dir(const char *account, bool make, char *out, size_t n)
{
    char r[PATH_MAX - 100];
    if (!root(r, sizeof(r)) || (size_t)snprintf(out, n, "%s/%016llx", r, (unsigned long long)hash(account)) >= n)
        return false;
    for (char *p = out + 1; make; p++) {
        if (*p == '/' || !*p) {
            char c = *p;
            *p = 0;
            mkdir(out, 0700);
            *p = c;
            if (!c)
                break;
        }
    }
    return true;
}

static bool body_path(const char *account, const char *folder, uint32_t validity, uint32_t uid, bool make, char *out, size_t n)
{
    char d[PATH_MAX - 60];
    return account_dir(account, make, d, sizeof(d)) && (size_t)snprintf(out, n, "%s/%016llx.%u.%u", d, (unsigned long long)hash(folder), validity, uid) < n;
}

static bool list_path(const char *account, const char *folder, bool make, char *out, size_t n)
{
    char d[PATH_MAX - 60];
    return account_dir(account, make, d, sizeof(d)) && (size_t)snprintf(out, n, "%s/%016llx.list", d, (unsigned long long)hash(folder)) < n;
}

static void write_file(const char *path, const char *data, size_t len)
{
    char tmp[PATH_MAX + 16];
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    bool ok = true;
    for (size_t at = 0; ok && at < len;) {
        ssize_t w = write(fd, data + at, len - at);
        ok = w > 0;
        at += ok ? (size_t)w : 0;
    }
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) < 0)
        unlink(tmp);
}

static char *read_file(const char *path, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    struct stat st;
    char *d = NULL;
    if (fstat(fd, &st) == 0 && st.st_size >= 0 && (uint64_t)st.st_size <= MC_LIMIT && (d = malloc((size_t)st.st_size + 1))) {
        size_t at = 0;
        while (at < (size_t)st.st_size) {
            ssize_t r = read(fd, d + at, (size_t)st.st_size - at);
            if (r <= 0)
                break;
            at += (size_t)r;
        }
        d[at] = 0;
        *len = at;
    }
    close(fd);
    return d;
}

void mc_body_put(const char *account, const char *folder, uint32_t validity, uint32_t uid, const char *data, size_t len)
{
    char p[PATH_MAX];
    if (validity && body_path(account, folder, validity, uid, true, p, sizeof(p)))
        write_file(p, data, len);
}

char *mc_body_get(const char *account, const char *folder, uint32_t validity, uint32_t uid, size_t *len)
{
    char p[PATH_MAX];
    return validity && body_path(account, folder, validity, uid, false, p, sizeof(p)) ? read_file(p, len) : NULL;
}

void mc_body_drop(const char *account, const char *folder, uint32_t validity, uint32_t uid)
{
    char p[PATH_MAX];
    if (body_path(account, folder, validity, uid, false, p, sizeof(p)))
        unlink(p);
}

/* A text of the list: its length, a colon, the bytes. */
static void put_str(FILE *f, const char *s)
{
    s = s ? s : "";
    fprintf(f, "%zu:%s", strlen(s), s);
}

static char *get_str(const char **p, const char *end)
{
    size_t n = 0;
    const char *s = *p;
    while (s < end && *s >= '0' && *s <= '9' && n < 1000000)
        n = n * 10 + (size_t)(*s++ - '0');
    if (s >= end || *s != ':' || n > (size_t)(end - s - 1))
        return NULL;
    char *out = strndup(s + 1, n);
    *p = s + 1 + n;
    return out;
}

void mc_list_put(const char *account, const char *folder, uint32_t validity, const struct imap_msg *m, int n)
{
    char p[PATH_MAX], *data = NULL;
    size_t len = 0;
    if (!validity || n < 0 || !list_path(account, folder, true, p, sizeof(p)))
        return;
    FILE *f = open_memstream(&data, &len);
    if (!f)
        return;
    fprintf(f, LIST_MAGIC "%u\n", validity);
    for (int i = 0; i < n && i < LIST_MAX; i++) {
        fprintf(f, "%u %u %u %lld ", m[i].uid, m[i].flags, m[i].size, (long long)m[i].date);
        put_str(f, m[i].subject);
        put_str(f, m[i].from);
        put_str(f, m[i].from_addr);
        put_str(f, m[i].to);
        put_str(f, m[i].msgid);
        put_str(f, m[i].ref ? m[i].ref : "");
        fputc('\n', f);
    }
    if (fclose(f) == 0)
        write_file(p, data, len);
    free(data);
}

int mc_list_get(const char *account, const char *folder, uint32_t *validity, struct imap_msg **m)
{
    char p[PATH_MAX];
    size_t len = 0;
    *m = NULL;
    *validity = 0;
    char *data = list_path(account, folder, false, p, sizeof(p)) ? read_file(p, &len) : NULL;
    int n = 0;
    if (data && !strncmp(data, LIST_MAGIC, sizeof(LIST_MAGIC) - 1) && (*m = calloc(LIST_MAX, sizeof(**m)))) {
        const char *s = data + sizeof(LIST_MAGIC) - 1, *end = data + len;
        char *after;
        *validity = (uint32_t)strtoul(s, &after, 10);
        for (s = after + (*after == '\n'); n < LIST_MAX && s < end;) {
            struct imap_msg *g = &(*m)[n];
            g->uid = (uint32_t)strtoul(s, &after, 10);
            g->flags = (unsigned)strtoul(after, &after, 10);
            g->size = (uint32_t)strtoul(after, &after, 10);
            g->date = (time_t)strtoll(after, &after, 10);
            if (*after != ' ' || !g->uid)
                break;
            s = after + 1;
            g->subject = get_str(&s, end);
            g->from = g->subject ? get_str(&s, end) : NULL;
            g->from_addr = g->from ? get_str(&s, end) : NULL;
            g->to = g->from_addr ? get_str(&s, end) : NULL;
            g->msgid = g->to ? get_str(&s, end) : NULL;
            g->ref = g->msgid ? get_str(&s, end) : NULL;
            if (!g->ref) {                                      /* a damaged end: what came whole stays */
                imap_msg_free(g);
                memset(g, 0, sizeof(*g));
                break;
            }
            n++;
            s += s < end && *s == '\n';
        }
    }
    free(data);
    if (!n) {
        free(*m);
        *m = NULL;
    }
    return n;
}

void mc_folder_drop(const char *account, const char *folder)
{
    char d[PATH_MAX], p[PATH_MAX + 300], pre[24];
    if (!account_dir(account, false, d, sizeof(d)))
        return;
    snprintf(pre, sizeof(pre), "%016llx.", (unsigned long long)hash(folder));
    DIR *dir = opendir(d);
    for (struct dirent *e; dir && (e = readdir(dir));)
        if (!strncmp(e->d_name, pre, strlen(pre))) {
            snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
            unlink(p);
        }
    if (dir)
        closedir(dir);
}

void mc_forget(const char *account)
{
    char d[PATH_MAX], p[PATH_MAX + 300];
    if (!account_dir(account, false, d, sizeof(d)))
        return;
    DIR *dir = opendir(d);
    for (struct dirent *e; dir && (e = readdir(dir));)
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) {
            snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
            unlink(p);                                          /* (only files are ever made there) */
        }
    if (dir)
        closedir(dir);
    rmdir(d);
}

struct kept { char *path; off_t size; time_t at; };

static int older(const void *a, const void *b)
{
    const struct kept *x = a, *y = b;
    return x->at < y->at ? -1 : x->at > y->at;
}

void mc_trim(uint64_t limit)
{
    char r[PATH_MAX - 600], p[PATH_MAX];
    if (!root(r, sizeof(r)))
        return;
    struct kept *k = NULL;
    size_t n = 0, cap = 0;
    uint64_t total = 0;
    DIR *top = opendir(r);
    for (struct dirent *a; top && (a = readdir(top));) {
        if (a->d_name[0] == '.')
            continue;
        snprintf(p, sizeof(p), "%s/%.255s", r, a->d_name);
        DIR *d = opendir(p);
        for (struct dirent *e; d && (e = readdir(d));) {
            struct stat st;
            if (e->d_name[0] == '.' || fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) < 0 || !S_ISREG(st.st_mode))
                continue;
            if (n == cap) {
                size_t nc = cap ? cap * 2 : 256;
                struct kept *nk = realloc(k, nc * sizeof(*k));
                if (!nk)
                    break;
                k = nk;
                cap = nc;
            }
            char full[PATH_MAX + 300];
            snprintf(full, sizeof(full), "%s/%s", p, e->d_name);
            if (!(k[n].path = strdup(full)))
                break;
            k[n].size = st.st_size;
            k[n++].at = st.st_mtime;
            total += (uint64_t)st.st_size;
        }
        if (d)
            closedir(d);
    }
    if (top)
        closedir(top);
    if (total > limit)
        qsort(k, n, sizeof(*k), older);
    for (size_t i = 0; i < n; i++) {
        if (total > limit && unlink(k[i].path) == 0)
            total -= (uint64_t)k[i].size;
        free(k[i].path);
    }
    free(k);
}

int mc_selftest(void)
{
    char dir[] = "/tmp/mailcache-XXXXXX";
    if (!mkdtemp(dir))
        return 0;
    g_root = dir;
    int bad = 0;
    struct imap_msg in[2] = { { .uid = 7, .flags = IMAP_SEEN, .size = 9, .date = 1000, .subject = "a 3:b\nc", .from = "F", .from_addr = "f@x", .to = "", .msgid = "<1>", .ref = "<0>" },
                              { .uid = 3, .subject = "", .from = "", .from_addr = "", .to = "", .msgid = "" } }, *out = NULL;
    uint32_t v = 0;
    mc_list_put("me@host", "INBOX", 5, in, 2);
    int n = mc_list_get("me@host", "INBOX", &v, &out);
    if (n != 2 || v != 5 || strcmp(out[0].subject, in[0].subject) || out[0].uid != 7 || out[0].date != 1000 || strcmp(out[0].msgid, "<1>") || strcmp(out[0].ref, "<0>") || out[1].uid != 3)
        bad = 1;
    for (int i = 0; i < n; i++)
        imap_msg_free(&out[i]);
    free(out);
    size_t len = 0;
    mc_body_put("me@host", "INBOX", 5, 7, "hello", 5);
    char *b = mc_body_get("me@host", "INBOX", 5, 7, &len);
    if (!b || len != 5 || strcmp(b, "hello") || mc_body_get("me@host", "INBOX", 6, 7, &len))
        bad = 1;
    free(b);
    mc_trim(0);
    if (mc_body_get("me@host", "INBOX", 5, 7, &len))
        bad = 1;
    mc_forget("me@host");
    char sub[PATH_MAX];
    if (account_dir("me@host", false, sub, sizeof(sub)) && access(sub, F_OK) == 0)
        bad = 1;
    rmdir(dir);
    g_root = NULL;
    puts(bad ? "mailcache check failed" : "mailcache selftest ok");
    return bad;
}
