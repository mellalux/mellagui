/* smbfs - a Windows share's folders and files through libsmbclient, read where they are wanted (see smbfs.h). */
#include "smbfs.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

/* libsmbclient's own: the simple calls (libsmbclient.h) */
struct smbc_dirent {
    unsigned int smbc_type;
    unsigned int dirlen;
    unsigned int commentlen;
    char *comment;
    unsigned int namelen;
    char name[1];
};
enum { SMBC_FILE_SHARE = 3, SMBC_DIR = 7, SMBC_FILE = 8, SMBC_LINK = 9 };

typedef void (*auth_fn)(const char *, const char *, char *, int, char *, int, char *, int);

static struct {
    void *lib;
    bool tried;
    char why[120];
    int (*init)(auth_fn, int);
    int (*open)(const char *, int, mode_t);
    off_t (*lseek)(int, off_t, int);
    ssize_t (*read)(int, void *, size_t);
    int (*close)(int);
    int (*opendir)(const char *);
    struct smbc_dirent *(*readdir)(unsigned int);
    int (*closedir)(int);
    int (*stat)(const char *, struct stat *);
} L;

/* ---- who to be ---- */

#define MAX_LOGINS 16

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static struct {
    char host[128], user[64], pass[128];
} g_login[MAX_LOGINS];
static int g_nlogin;
static char g_user[64];                 /* who the call that runs now is for (the one thread that calls the library) */

void smbfs_password(const char *host, const char *user, const char *pass)
{
    pthread_mutex_lock(&g_mu);
    int k = 0;
    while (k < g_nlogin && (strcasecmp(g_login[k].host, host) || strcmp(g_login[k].user, user)))
        k++;
    if (k == g_nlogin && g_nlogin < MAX_LOGINS)
        g_nlogin++;
    if (k < g_nlogin) {
        snprintf(g_login[k].host, sizeof(g_login[k].host), "%s", host);
        snprintf(g_login[k].user, sizeof(g_login[k].user), "%s", user);
        snprintf(g_login[k].pass, sizeof(g_login[k].pass), "%s", pass);
    }
    pthread_mutex_unlock(&g_mu);
}

bool smbfs_get_password(const char *host, const char *user, char *out, size_t n)
{
    bool found = false;
    pthread_mutex_lock(&g_mu);
    for (int k = 0; k < g_nlogin && !found; k++)
        if (!strcasecmp(g_login[k].host, host) && !strcmp(g_login[k].user, user)) {
            found = true;
            if (out)
                snprintf(out, n, "%s", g_login[k].pass);
        }
    pthread_mutex_unlock(&g_mu);
    if (!found && out && n)
        out[0] = 0;
    return found;
}

static void auth(const char *srv, const char *shr, char *wg, int wglen, char *un, int unlen, char *pw, int pwlen)
{
    (void)shr, (void)wg, (void)wglen;
    char pass[128];
    smbfs_get_password(srv, g_user, pass, sizeof(pass));
    snprintf(un, (size_t)unlen, "%s", g_user[0] ? g_user : "guest");
    snprintf(pw, (size_t)pwlen, "%s", g_user[0] ? pass : "");
    memset(pass, 0, sizeof(pass));
}

static bool load(char *err, size_t errsz)
{
    if (L.lib)
        return true;
    if (!L.tried) {
        L.tried = true;
        const char *name = getenv("MELLAGUI_SMBLIB");
        void *lib = dlopen(name && *name ? name : "libsmbclient.so.0", RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            snprintf(L.why, sizeof(L.why), "libsmbclient is not installed (package smbclient)");
        } else {
            *(void **)&L.init = dlsym(lib, "smbc_init");
            *(void **)&L.open = dlsym(lib, "smbc_open");
            *(void **)&L.lseek = dlsym(lib, "smbc_lseek");
            *(void **)&L.read = dlsym(lib, "smbc_read");
            *(void **)&L.close = dlsym(lib, "smbc_close");
            *(void **)&L.opendir = dlsym(lib, "smbc_opendir");
            *(void **)&L.readdir = dlsym(lib, "smbc_readdir");
            *(void **)&L.closedir = dlsym(lib, "smbc_closedir");
            *(void **)&L.stat = dlsym(lib, "smbc_stat");
            if (!L.init || !L.open || !L.lseek || !L.read || !L.close || !L.opendir || !L.readdir || !L.closedir || !L.stat || L.init(auth, 0) < 0) {
                snprintf(L.why, sizeof(L.why), "libsmbclient cannot be used");
                dlclose(lib);
            } else {
                L.lib = lib;
            }
        }
    }
    if (!L.lib)
        snprintf(err, errsz, "%s", L.why);
    return L.lib != NULL;
}

/* ---- addresses ---- */

bool smbfs_is_url(const char *s)
{
    return s && !strncasecmp(s, "smb://", 6);
}

static bool name_ok(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s < 32 || *s == 127 || *s == '\\')
            return false;
    return true;
}

bool smbfs_split(const char *url, struct smbfs_where *w)
{
    memset(w, 0, sizeof(*w));
    if (!smbfs_is_url(url) || !name_ok(url))
        return false;
    const char *p = url + 6, *slash = strchr(p, '/');
    if (!slash)
        return false;
    char auth_part[256];
    size_t al = (size_t)(slash - p);
    if (!al || al >= sizeof(auth_part))
        return false;
    memcpy(auth_part, p, al);
    auth_part[al] = 0;
    char *hostp = auth_part, *at = strrchr(auth_part, '@');
    if (at) {
        *at = 0;
        if (!auth_part[0] || strlen(auth_part) >= sizeof(w->user) || strchr(auth_part, ':'))
            return false;
        memcpy(w->user, auth_part, strlen(auth_part) + 1);           /* (its length was looked at) */
        hostp = at + 1;
    }
    char *colon = strchr(hostp, ':');
    if (colon) {
        *colon = 0;
        char *end;
        long port = strtol(colon + 1, &end, 10);
        if (*end || port <= 0 || port > 65535)
            return false;
        w->port = (int)port;
    }
    if (!hostp[0] || strlen(hostp) >= sizeof(w->host))
        return false;
    memcpy(w->host, hostp, strlen(hostp) + 1);
    p = slash + 1;
    const char *e = strchr(p, '/');
    size_t sl = e ? (size_t)(e - p) : strlen(p);
    if (!sl || sl >= sizeof(w->share))
        return false;
    memcpy(w->share, p, sl);
    w->share[sl] = 0;
    if (e) {
        while (*e == '/')
            e++;
        if (strlen(e) >= sizeof(w->path))
            return false;
        snprintf(w->path, sizeof(w->path), "%s", e);
        size_t l = strlen(w->path);
        while (l && w->path[l - 1] == '/')
            w->path[--l] = 0;
        if (strstr(w->path, "//"))
            return false;
    }
    return true;
}

void smbfs_join(const struct smbfs_where *w, char *out, size_t n)
{
    char port[16] = "";
    if (w->port)
        snprintf(port, sizeof(port), ":%d", w->port);
    snprintf(out, n, "smb://%s%s%s%s/%s%s%s", w->user, w->user[0] ? "@" : "", w->host, port, w->share, w->path[0] ? "/" : "", w->path);
}

static void encode(const char *s, char *out, size_t cap, bool slashes)
{
    size_t n = 0;
    for (; *s && n + 4 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' || c == '~' || (slashes && c == '/'))
            out[n++] = (char)c;
        else
            n += (size_t)snprintf(out + n, cap - n, "%%%02X", c);
    }
    out[n] = 0;
}

/* the library's address of ours (no user in it: that goes through auth()); g_user is set for the call */
static bool lib_url(const char *url, char *out, size_t n)
{
    struct smbfs_where w;
    if (!smbfs_split(url, &w))
        return false;
    char host[400], share[800], path[3 * PATH_MAX];
    encode(w.host, host, sizeof(host), false);
    encode(w.share, share, sizeof(share), false);
    encode(w.path, path, sizeof(path), true);
    char port[16] = "";
    if (w.port)
        snprintf(port, sizeof(port), ":%d", w.port);
    snprintf(g_user, sizeof(g_user), "%s", w.user);
    return (size_t)snprintf(out, n, "smb://%s%s/%s%s%s", host, port, share, path[0] ? "/" : "", path) < n;
}

static int code_of(int e, char *err, size_t errsz)
{
    switch (e) {
    case EACCES:
    case EPERM:
        snprintf(err, errsz, "Access denied");
        return SMBFS_AUTH;
    case ENOENT:
    case ENOTDIR:
    case ENODEV:
        snprintf(err, errsz, "Not found");
        return SMBFS_GONE;
    case ETIMEDOUT:
    case EHOSTUNREACH:
    case EHOSTDOWN:
    case ENETUNREACH:
    case ECONNREFUSED:
    case ECONNRESET:
    case ECONNABORTED:
        snprintf(err, errsz, "The server does not answer");
        return SMBFS_NET;
    default:
        snprintf(err, errsz, "%s", strerror(e));
        return SMBFS_OTHER;
    }
}

/* ---- folders ---- */

int smbfs_list(const char *url, struct smbfs_ent **out, int *n, char *err, size_t errsz)
{
    *out = NULL;
    *n = 0;
    if (!load(err, errsz))
        return SMBFS_NOLIB;
    char u[4 * PATH_MAX];
    if (!lib_url(url, u, sizeof(u) - 300)) {
        snprintf(err, errsz, "Not an address of a share");
        return SMBFS_OTHER;
    }
    errno = 0;
    int dh = L.opendir(u);
    if (dh < 0)
        return code_of(errno ? errno : EIO, err, errsz);
    int cap = 0;
    struct smbc_dirent *d;
    size_t ul = strlen(u);
    while ((d = L.readdir((unsigned int)dh))) {
        if (d->name[0] == '.' || (d->smbc_type != SMBC_DIR && d->smbc_type != SMBC_FILE && d->smbc_type != SMBC_LINK))
            continue;
        if (*n == cap) {
            cap = cap ? cap * 2 : 64;
            struct smbfs_ent *m = realloc(*out, (size_t)cap * sizeof(**out));
            if (!m)
                break;
            *out = m;
        }
        struct smbfs_ent *e = &(*out)[*n];
        memset(e, 0, sizeof(*e));
        snprintf(e->name, sizeof(e->name), "%s", d->name);
        e->dir = d->smbc_type == SMBC_DIR;
        (*n)++;
    }
    L.closedir(dh);
    /* the size and the time of the files: a stat each (the simple calls' readdir does not say them) */
    for (int i = 0; i < *n; i++) {
        struct smbfs_ent *e = &(*out)[i];
        if (e->dir)
            continue;
        char name[800];
        encode(e->name, name, sizeof(name), false);
        u[ul] = 0;
        if (ul + 1 + strlen(name) >= sizeof(u))
            continue;
        strcat(u, "/");
        strcat(u, name);
        struct stat st;
        if (L.stat(u, &st) == 0) {
            e->dir = S_ISDIR(st.st_mode);
            e->size = (int64_t)st.st_size;
            e->mtime = (int64_t)st.st_mtime;
        }
    }
    return SMBFS_OK;
}

/* ---- files ---- */

#define BLOCK 65536

struct smbfs_file {
    int fd;
    int64_t size;
    struct {
        int64_t at;                     /* -1 = empty */
        size_t len;
        uint64_t used;
        uint8_t data[BLOCK];
    } blk[2];
    uint64_t clock;
};

struct smbfs_file *smbfs_open(const char *url, int *code, char *err, size_t errsz)
{
    *code = SMBFS_OK;
    if (!load(err, errsz)) {
        *code = SMBFS_NOLIB;
        return NULL;
    }
    char u[4 * PATH_MAX];
    if (!lib_url(url, u, sizeof(u))) {
        snprintf(err, errsz, "Not an address of a share");
        *code = SMBFS_OTHER;
        return NULL;
    }
    errno = 0;
    int fd = L.open(u, O_RDONLY, 0);
    if (fd < 0) {
        *code = code_of(errno ? errno : EIO, err, errsz);
        return NULL;
    }
    off_t end = L.lseek(fd, 0, SEEK_END);
    struct smbfs_file *f = end >= 0 ? calloc(1, sizeof(*f)) : NULL;
    if (!f) {
        *code = end < 0 ? code_of(errno ? errno : EIO, err, errsz) : SMBFS_OTHER;
        if (end >= 0)
            snprintf(err, errsz, "Out of memory");
        L.close(fd);
        return NULL;
    }
    f->fd = fd;
    f->size = (int64_t)end;
    f->blk[0].at = f->blk[1].at = -1;
    return f;
}

int64_t smbfs_size(const struct smbfs_file *f) { return f ? f->size : 0; }

static bool raw(struct smbfs_file *f, uint8_t *buf, size_t n, int64_t off, size_t *got)
{
    *got = 0;
    if (L.lseek(f->fd, (off_t)off, SEEK_SET) < 0)
        return false;
    while (*got < n) {
        ssize_t k = L.read(f->fd, buf + *got, n - *got);
        if (k < 0)
            return false;
        if (!k)
            break;
        *got += (size_t)k;
    }
    return true;
}

ssize_t smbfs_pread(struct smbfs_file *f, void *buf, size_t n, uint64_t off)
{
    if (!f || (int64_t)off >= f->size)
        return 0;
    if ((int64_t)(off + n) > f->size)
        n = (size_t)(f->size - (int64_t)off);
    size_t done = 0;
    while (done < n) {
        int64_t want = (int64_t)(off + done), base = want / BLOCK * BLOCK;
        size_t left = n - done;
        if (left >= BLOCK && want == base) {                            /* a big read goes past the blocks */
            size_t got;
            if (!raw(f, (uint8_t *)buf + done, left, want, &got))
                return -1;
            return (ssize_t)(done + got);
        }
        int b = f->blk[0].at == base ? 0 : f->blk[1].at == base ? 1 : -1;
        if (b < 0) {
            b = f->blk[0].used <= f->blk[1].used ? 0 : 1;
            size_t got;
            f->blk[b].at = -1;
            if (!raw(f, f->blk[b].data, BLOCK, base, &got))
                return -1;
            f->blk[b].at = base;
            f->blk[b].len = got;
        }
        f->blk[b].used = ++f->clock;
        size_t in = (size_t)(want - base);
        if (in >= f->blk[b].len)
            break;
        size_t k = f->blk[b].len - in < left ? f->blk[b].len - in : left;
        memcpy((uint8_t *)buf + done, f->blk[b].data + in, k);
        done += k;
    }
    return (ssize_t)done;
}

void smbfs_close(struct smbfs_file *f)
{
    if (!f)
        return;
    L.close(f->fd);
    free(f);
}

int smbfs_read_all(const char *url, size_t max, uint8_t **data, size_t *len, char *err, size_t errsz)
{
    *data = NULL;
    *len = 0;
    int code;
    struct smbfs_file *f = smbfs_open(url, &code, err, errsz);
    if (!f)
        return code;
    if (f->size <= 0 || (uint64_t)f->size > max) {
        snprintf(err, errsz, "%s", f->size <= 0 ? "Empty" : "Too big");
        smbfs_close(f);
        return SMBFS_OTHER;
    }
    uint8_t *b = malloc((size_t)f->size);
    size_t got = 0;
    bool ok = b && raw(f, b, (size_t)f->size, 0, &got) && got == (size_t)f->size;
    smbfs_close(f);
    if (!ok) {
        free(b);
        snprintf(err, errsz, "It could not be read");
        return SMBFS_NET;
    }
    *data = b;
    *len = got;
    return SMBFS_OK;
}

/* ---- self test ---- */

int smbfs_selftest(void)
{
    int bad = 0;
    struct smbfs_where w;
    char back[PATH_MAX + 600];
#define T(cond, what)                                                                                                                        \
    do {                                                                                                                                     \
        if (!(cond)) {                                                                                                                       \
            fprintf(stderr, "smbfs selftest: %s\n", what);                                                                                   \
            bad++;                                                                                                                           \
        }                                                                                                                                    \
    } while (0)
    T(smbfs_split("smb://nas/music", &w) && !strcmp(w.host, "nas") && !strcmp(w.share, "music") && !w.path[0] && !w.user[0] && !w.port, "a share");
    T(smbfs_split("SMB://mari@192.168.1.1:4450/USB Disk/Muusika/Ärid/", &w) && !strcmp(w.user, "mari") && !strcmp(w.host, "192.168.1.1") &&
          w.port == 4450 && !strcmp(w.share, "USB Disk") && !strcmp(w.path, "Muusika/Ärid"),
      "user, port, spaces, a slash at the end");
    smbfs_join(&w, back, sizeof(back));
    T(!strcmp(back, "smb://mari@192.168.1.1:4450/USB Disk/Muusika/Ärid"), "joined again");
    T(!smbfs_split("smb://nas", &w) && !smbfs_split("smb://nas/", &w) && !smbfs_split("smb:///share", &w) && !smbfs_split("/home/x", &w) &&
          !smbfs_split("smb://nas/s/a//b", &w) && !smbfs_split("smb://nas:0/s", &w) && !smbfs_split("smb://nas/s\\x", &w) && !smbfs_split("smb://@nas/s", &w),
      "not addresses");
    char u[600];
    T(lib_url("smb://mari@nas/My Music/A&B/x#1.mp3", u, sizeof(u)) && !strcmp(u, "smb://nas/My%20Music/A%26B/x%231.mp3") && !strcmp(g_user, "mari"),
      "the library's address");
    smbfs_password("NAS", "mari", "s3cret");
    char p[64];
    T(smbfs_get_password("nas", "mari", p, sizeof(p)) && !strcmp(p, "s3cret") && !smbfs_get_password("nas", "jaan", NULL, 0), "passwords");
    char un[64], pw[64];
    auth("nas", "s", NULL, 0, un, sizeof(un), pw, sizeof(pw));
    T(!strcmp(un, "mari") && !strcmp(pw, "s3cret"), "auth gives the login");
    g_user[0] = 0;
    auth("nas", "s", NULL, 0, un, sizeof(un), pw, sizeof(pw));
    T(!strcmp(un, "guest") && !pw[0], "auth gives a guest");
    return bad;
}
