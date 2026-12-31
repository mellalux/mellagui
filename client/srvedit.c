/* srvedit.c - see srvedit.h. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "srvedit.h"
#include "srvrules.h"
#include "../src/lang.h"

struct srv_draft *srv_draft_find(struct srv_drafts *ds, const char *path)
{
    for (int i = 0; i < SRV_MAX_DRAFTS; i++)
        if (ds->d[i].used && !strcmp(ds->d[i].path, path))
            return &ds->d[i];
    return NULL;
}

static bool write_copy(struct srv_draft *d, const char *text, size_t n)
{
    int fd = open(d->copy, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    size_t off = 0;
    while (off < n) {
        ssize_t k = write(fd, text + off, n - off);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            break;
        off += (size_t)k;
    }
    struct stat st;
    bool ok = off == n && fstat(fd, &st) == 0;
    if (ok) {
        d->mtime = st.st_mtim;
        d->size = st.st_size;
    }
    return close(fd) == 0 && ok;
}

static char *dup_text(const char *text, size_t n)
{
    char *p = malloc(n + 1);
    if (p) {
        if (n)
            memcpy(p, text, n);
        p[n] = 0;
    }
    return p;
}

static void compare(struct srv_draft *d)
{
    d->changed = d->nnow != d->norig || (d->norig && memcmp(d->now, d->orig, d->norig));
    if (!d->changed)
        d->err[0] = 0;
}

static bool set_orig(struct srv_draft *d, const char *text, size_t n, bool existed)
{
    char *o = dup_text(text, n), *w = dup_text(text, n);
    if (!o || !w || !write_copy(d, text, n)) {
        free(o);
        free(w);
        return false;
    }
    free(d->orig);
    free(d->now);
    d->orig = o;
    d->now = w;
    d->norig = d->nnow = n;
    if (existed)
        srv_hash(text, n, d->base);
    else
        snprintf(d->base, sizeof(d->base), "-");
    compare(d);
    return true;
}

static bool make_dir(struct srv_drafts *ds)
{
    if (ds->dir[0])
        return true;
    const char *run = getenv("XDG_RUNTIME_DIR");
    snprintf(ds->dir, sizeof(ds->dir), "%.3000s/mellagui-server-XXXXXX", run && *run ? run : "/tmp");
    if (!mkdtemp(ds->dir)) {
        ds->dir[0] = 0;
        return false;
    }
    return true;
}

struct srv_draft *srv_draft_open(struct srv_drafts *ds, const char *path, const char *text, size_t n, bool existed)
{
    struct srv_draft *d = srv_draft_find(ds, path);
    if (d) {
        if (!d->changed && !set_orig(d, text, n, existed))
            return NULL;
        return d;
    }
    for (int i = 0; i < SRV_MAX_DRAFTS && !d; i++)
        if (!ds->d[i].used)
            d = &ds->d[i];
    for (int i = 0; i < SRV_MAX_DRAFTS && !d; i++)             /* full: one without a change makes room */
        if (!ds->d[i].changed) {
            srv_draft_drop(&ds->d[i]);
            d = &ds->d[i];
        }
    if (!d || !make_dir(ds))
        return NULL;
    memset(d, 0, sizeof(*d));
    snprintf(d->path, sizeof(d->path), "%.255s", path);
    const char *slash = strrchr(path, '/');
    char sub[PATH_MAX - 300];
    snprintf(sub, sizeof(sub), "%s/%d", ds->dir, ++ds->serial);
    if (mkdir(sub, 0700) < 0)
        return NULL;
    snprintf(d->copy, sizeof(d->copy), "%s/%.255s", sub, slash ? slash + 1 : path);    /* (the file's own name: the editor colours by it) */
    if (!set_orig(d, text, n, existed)) {
        rmdir(sub);
        return NULL;
    }
    d->used = true;
    return d;
}

bool srv_draft_set(struct srv_draft *d, const char *text, size_t n)
{
    char *w = dup_text(text, n);
    if (!w || !write_copy(d, text, n)) {
        free(w);
        return false;
    }
    free(d->now);
    d->now = w;
    d->nnow = n;
    d->err[0] = 0;
    compare(d);
    return true;
}

bool srv_drafts_poll(struct srv_drafts *ds)
{
    bool any = false;
    for (int i = 0; i < SRV_MAX_DRAFTS; i++) {
        struct srv_draft *d = &ds->d[i];
        if (!d->used)
            continue;
        struct stat st;
        if (stat(d->copy, &st) < 0 || (st.st_mtim.tv_sec == d->mtime.tv_sec && st.st_mtim.tv_nsec == d->mtime.tv_nsec && st.st_size == d->size))
            continue;                                           /* (gone for a moment while it is saved: the next look) */
        if (st.st_size > SRV_MAX_FILE)
            continue;
        int fd = open(d->copy, O_RDONLY | O_CLOEXEC);
        if (fd < 0)
            continue;
        char *w = malloc((size_t)SRV_MAX_FILE + 1);
        size_t n = 0;
        ssize_t k = 0;
        while (w && n < SRV_MAX_FILE && ((k = read(fd, w + n, SRV_MAX_FILE - n)) > 0 || (k < 0 && errno == EINTR)))
            n += k > 0 ? (size_t)k : 0;
        close(fd);
        if (!w || k < 0) {
            free(w);
            continue;
        }
        d->mtime = st.st_mtim;
        d->size = st.st_size;
        if (n == d->nnow && !memcmp(w, d->now, n)) {
            free(w);
            continue;
        }
        char *fit = realloc(w, n + 1);
        free(d->now);
        d->now = fit ? fit : w;
        d->now[n] = 0;
        d->nnow = n;
        d->err[0] = 0;
        compare(d);
        any = true;
    }
    return any;
}

int srv_drafts_changed(const struct srv_drafts *ds)
{
    int n = 0;
    for (int i = 0; i < SRV_MAX_DRAFTS; i++)
        n += ds->d[i].used && ds->d[i].changed;
    return n;
}

void srv_draft_applied(struct srv_draft *d, const char *text, size_t n)
{
    char *o = dup_text(text, n);
    if (!o)
        return;
    free(d->orig);
    d->orig = o;
    d->norig = n;
    srv_hash(d->orig, d->norig, d->base);
    d->err[0] = 0;
    compare(d);
}

void srv_draft_discard(struct srv_draft *d)
{
    srv_draft_set(d, d->orig, d->norig);
}

void srv_draft_drop(struct srv_draft *d)
{
    if (d->copy[0]) {
        unlink(d->copy);
        char sub[PATH_MAX];
        snprintf(sub, sizeof(sub), "%s", d->copy);
        char *slash = strrchr(sub, '/');
        if (slash) {
            *slash = 0;
            rmdir(sub);                                         /* (stays if the editor left something of its own there) */
        }
    }
    free(d->orig);
    free(d->now);
    memset(d, 0, sizeof(*d));
}

void srv_drafts_end(struct srv_drafts *ds)
{
    for (int i = 0; i < SRV_MAX_DRAFTS; i++)
        if (ds->d[i].used)
            srv_draft_drop(&ds->d[i]);
    if (ds->dir[0])
        rmdir(ds->dir);
    ds->dir[0] = 0;
}

/* ---- the SSH form ------------------------------------------------------------------------------------------------------------ */

static const char *const ROOT_WORDS[] = { "no", "prohibit-password", "yes", "forced-commands-only" };

bool srv_ssh_parse(const char *text, struct srv_ssh *s)
{
    memset(s, 0, sizeof(*s));
    s->password = s->root = -1;
    for (const char *l = text; *l; l += strcspn(l, "\n"), l += *l == '\n') {
        char key[40], val[40];
        if (sscanf(l, "%39s %39s", key, val) != 2)
            continue;
        if (!strcmp(key, "port")) {
            if (s->nports < SRV_SSH_PORTS)
                s->ports[s->nports] = atoi(val);
            if (!s->nports++)
                s->port = atoi(val);
        } else if (!strcmp(key, "passwordauthentication")) {
            s->password = !strcmp(val, "yes");
        } else if (!strcmp(key, "permitrootlogin")) {
            if (!strcmp(val, "without-password"))
                s->root = 1;
            for (int i = 0; i < 4; i++)
                if (!strcmp(val, ROOT_WORDS[i]))
                    s->root = i;
        }
    }
    return s->nports > 0 && s->password >= 0 && s->root >= 0;
}

static const char *const SSH_KEYS[] = { "Port", "PasswordAuthentication", "PermitRootLogin" };

int srv_ssh_ports_in(const char *text, int *ports, int max)
{
    int n = 0;
    bool in_match = false;
    for (const char *l = text; *l; l += strcspn(l, "\n"), l += *l == '\n') {
        const char *s = l + strspn(l, " \t");
        if (!strncasecmp(s, "Match", 5) && (s[5] == ' ' || s[5] == '\t'))
            in_match = true;
        if (!in_match && !strncasecmp(s, "Port", 4) && (s[4] == ' ' || s[4] == '\t' || s[4] == '=')) {
            int v = atoi(s + 5);
            if (v > 0 && v < 65536) {
                if (n < max)
                    ports[n] = v;
                n++;
            }
        }
    }
    return n;
}

int srv_ports_parse(const char *text, int *ports, int max)
{
    int n = 0;
    for (const char *p = text; *p;) {
        if (*p == ',' || *p == ' ') {
            p++;
            continue;
        }
        if (*p < '0' || *p > '9')
            return -1;
        long v = 0;
        while (*p >= '0' && *p <= '9' && v < 100000)
            v = v * 10 + (*p++ - '0');
        if (v < 1 || v > 65535 || (*p && *p != ',' && *p != ' '))
            return -1;
        bool seen = false;
        for (int i = 0; i < n; i++)
            seen |= ports[i] == v;
        if (seen)
            continue;
        if (n >= max)
            return -1;
        ports[n++] = (int)v;
    }
    return n;
}

void srv_ports_text(const int *ports, int n, char *out, size_t cap)
{
    size_t k = 0;
    out[0] = 0;
    for (int i = 0; i < n && k + 8 < cap; i++)
        k += (size_t)snprintf(out + k, cap - k, "%s%d", i ? ", " : "", ports[i]);
}

char *srv_ssh_dropin(const char *old, size_t n, const int *ports, int nports, int password, int root, size_t *len)
{
    char val[3][96] = { "", "", "" };
    bool want[3] = { nports != 0, password >= 0, root >= 0 && root < 4 };
    if (nports > 0) {
        size_t k = 0;
        for (int i = 0; i < nports && k + 12 < sizeof(val[0]); i++)
            k += (size_t)snprintf(val[0] + k, sizeof(val[0]) - k, "%s%d", i ? "\nPort " : "", ports[i]);   /* (the lines after the first carry their key) */
    }
    if (password >= 0)
        snprintf(val[1], sizeof(val[1]), "%s", password ? "yes" : "no");
    if (root >= 0 && root < 4)
        snprintf(val[2], sizeof(val[2]), "%s", ROOT_WORDS[root]);
    static const char head[] = "# Written by mellagui-server. sshd takes the first value it reads of a setting, and this file is read first.\n";
    size_t cap = n + sizeof(head) + 400, k = 0;
    char *out = malloc(cap);
    if (!out)
        return NULL;
    if (!n)
        k += (size_t)snprintf(out, cap, "%s", head);
    bool put[3] = { false, false, false }, in_match = false;
    for (size_t i = 0;;) {
        const char *e = i < n ? memchr(old + i, '\n', n - i) : NULL;
        size_t l = i < n ? (e ? (size_t)(e - (old + i)) : n - i) : 0;
        const char *s = i < n ? old + i : "", *end = s + l;
        while (s < end && (*s == ' ' || *s == '\t'))
            s++;
        bool match = end - s >= 5 && !strncasecmp(s, "Match", 5);
        if ((match || i >= n) && !in_match) {                   /* what was not there goes before the first Match block, or to the end */
            for (int j = 0; j < 3; j++)
                if (val[j][0] && !put[j])
                    k += (size_t)snprintf(out + k, cap - k, "%s %s\n", SSH_KEYS[j], val[j]);
            in_match = true;
        }
        if (i >= n)
            break;
        int hit = -1;
        for (int j = 0; !in_match && j < 3; j++) {
            size_t kl = strlen(SSH_KEYS[j]);
            if (want[j] && (size_t)(end - s) > kl && !strncasecmp(s, SSH_KEYS[j], kl) && (s[kl] == ' ' || s[kl] == '\t' || s[kl] == '='))
                hit = j;
        }
        if (hit < 0) {
            memcpy(out + k, old + i, l);
            k += l;
            out[k++] = '\n';
        } else if (!put[hit]) {                                 /* (a second line of the same setting says nothing, and a second Port would add one) */
            if (val[hit][0])
                k += (size_t)snprintf(out + k, cap - k, "%s %s\n", SSH_KEYS[hit], val[hit]);
            put[hit] = true;
        }
        i += l + 1;
    }
    out[k] = 0;
    *len = k;
    return out;
}
