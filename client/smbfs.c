/* smbfs - a Windows share's folders and files through libsmbclient, read where they are wanted (see smbfs.h). */
#include "smbfs.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sftp.h"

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
    return s && (!strncasecmp(s, "smb://", 6) || !strncasecmp(s, "sftp://", 7));
}

bool smbfs_is_sftp(const char *s) { return s && !strncasecmp(s, "sftp://", 7); }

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
    w->sftp = smbfs_is_sftp(url);
    const char *p = url + (w->sftp ? 7 : 6), *slash = strchr(p, '/');
    if (!slash && w->sftp)
        slash = p + strlen(p);                                          /* sftp://host = its root */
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
    if (w->sftp) {                                                      /* the path from the root, no share */
        if (!sftp_target_ok(w->user, w->host))
            return false;
        p = slash;
        while (*p == '/')
            p++;
        if (strlen(p) >= sizeof(w->path))
            return false;
        snprintf(w->path, sizeof(w->path), "%s", p);
        size_t l = strlen(w->path);
        while (l && w->path[l - 1] == '/')
            w->path[--l] = 0;
        return !strstr(w->path, "//");
    }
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
    if (w->sftp)
        snprintf(out, n, "sftp://%s%s%s%s/%s", w->user, w->user[0] ? "@" : "", w->host, port, w->path);
    else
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

static int sftp_list(const struct smbfs_where *w, struct smbfs_ent **out, int *n, char *err, size_t errsz);

int smbfs_list(const char *url, struct smbfs_ent **out, int *n, char *err, size_t errsz)
{
    *out = NULL;
    *n = 0;
    if (smbfs_is_sftp(url)) {
        struct smbfs_where w;
        if (!smbfs_split(url, &w)) {
            snprintf(err, errsz, "Not an address of a server");
            return SMBFS_OTHER;
        }
        return sftp_list(&w, out, n, err, errsz);
    }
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


/* ---- SSH servers: one `ssh -s HOST sftp`, the SFTP protocol version 3 ---- */

enum { FX_INIT = 1, FX_VERSION = 2, FX_OPEN = 3, FX_CLOSE = 4, FX_READ = 5, FX_LSTAT = 7, FX_FSTAT = 8, FX_OPENDIR = 11, FX_READDIR = 12,
       FX_STAT = 17, FX_STATUS = 101, FX_HANDLE = 102, FX_DATA = 103, FX_NAME = 104, FX_ATTRS = 105 };
#define SPIECE 32768
#define SPIECES 8

static struct {
    pid_t pid;
    int in, out, errfd;
    uint32_t id;
    char host[128], user[64];
    int port;
    uint8_t *msg;                       /* the last message's body */
    uint32_t mlen, mcap;
} S = { .in = -1, .out = -1, .errfd = -1 };

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static bool s_write(const void *b, size_t n)
{
    const uint8_t *p = b;
    while (n) {
        ssize_t k = write(S.in, p, n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static bool s_send(uint8_t type, const uint8_t *body, size_t n)
{
    uint8_t h[5];
    put32(h, (uint32_t)n + 1);
    h[4] = type;
    return S.in >= 0 && s_write(h, 5) && s_write(body, n);
}

static bool s_read(uint8_t *p, size_t n)
{
    while (n) {
        struct pollfd pf = { .fd = S.out, .events = POLLIN };
        int r = poll(&pf, 1, 20000);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            return false;
        ssize_t k = read(S.out, p, n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

/* the next message: its type, the body in S.msg; -1 = the connection is gone */
static int s_next(void)
{
    uint8_t h[5];
    if (S.out < 0 || !s_read(h, 5))
        return -1;
    uint32_t n = get32(h);
    if (n < 1 || n - 1 > (4u << 20))
        return -1;
    if (n - 1 > S.mcap) {
        uint8_t *m = realloc(S.msg, n - 1);
        if (!m)
            return -1;
        S.msg = m;
        S.mcap = n - 1;
    }
    if (!s_read(S.msg, n - 1))
        return -1;
    S.mlen = n - 1;
    return h[4];
}

void smbfs_end(void)
{
    if (S.in >= 0)
        close(S.in);
    if (S.out >= 0)
        close(S.out);
    if (S.errfd >= 0)
        close(S.errfd);
    S.in = S.out = S.errfd = -1;
    if (S.pid > 0) {
        kill(S.pid, SIGTERM);
        waitpid(S.pid, NULL, 0);
    }
    S.pid = 0;
}

static bool s_spawn(const struct smbfs_where *w)
{
    char self[PATH_MAX], askpass[PATH_MAX + 16], pass[160], port[16], target[200];
    ssize_t sl = readlink("/proc/self/exe", self, sizeof(self) - 1);
    int in[2], out[2], er[2];
    if (sl <= 0 || pipe2(in, O_CLOEXEC) < 0)
        return false;
    if (pipe2(out, O_CLOEXEC) < 0) {
        close(in[0]), close(in[1]);
        return false;
    }
    if (pipe2(er, O_CLOEXEC) < 0) {
        close(in[0]), close(in[1]), close(out[0]), close(out[1]);
        return false;
    }
    self[sl] = 0;
    bool has_pass = w->user[0] && smbfs_get_password(w->host, w->user, pass, sizeof(pass)) && pass[0];
    const char *prog = getenv("MELLAGUI_SSH");
    if (!prog || !*prog)
        prog = "ssh";
    const char *argv[32];
    int n = 0;
    argv[n++] = prog;
    argv[n++] = "-x";
    argv[n++] = "-a";
    argv[n++] = "-o";
    argv[n++] = "ClearAllForwardings=yes";
    argv[n++] = "-o";
    argv[n++] = "StrictHostKeyChecking=accept-new";
    argv[n++] = "-o";
    argv[n++] = "ConnectTimeout=12";
    argv[n++] = "-o";
    argv[n++] = "ServerAliveInterval=15";
    argv[n++] = "-o";
    argv[n++] = has_pass ? "NumberOfPasswordPrompts=1" : "BatchMode=yes";
    if (w->port > 0 && w->port != 22) {
        snprintf(port, sizeof(port), "%d", w->port);
        argv[n++] = "-p";
        argv[n++] = port;
    }
    if (w->user[0])
        snprintf(target, sizeof(target), "%s@%s", w->user, w->host);
    else
        snprintf(target, sizeof(target), "%s", w->host);
    argv[n++] = "-s";
    argv[n++] = "--";                                                   /* (what follows is never an option) */
    argv[n++] = target;
    argv[n++] = "sftp";
    argv[n] = NULL;
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(er[1], 2);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        setenv("LC_ALL", "C", 1);
        setsid();                                                       /* (no terminal: ssh asks through askpass or not at all) */
        if (has_pass) {
            snprintf(askpass, sizeof(askpass), "%.*s", PATH_MAX - 1, self);
            setenv("SSH_ASKPASS", askpass, 1);
            setenv("SSH_ASKPASS_REQUIRE", "force", 1);
            setenv("MELLAGUI_ASKPASS", "1", 1);
            setenv("MELLAGUI_SFTP_PASS", pass, 1);
        }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    memset(pass, 0, sizeof(pass));
    close(in[0]);
    close(out[1]);
    close(er[1]);
    if (pid < 0) {
        close(in[1]), close(out[0]), close(er[0]);
        return false;
    }
    S.pid = pid;
    S.in = in[1];
    S.out = out[0];
    S.errfd = er[0];
    fcntl(S.errfd, F_SETFL, O_NONBLOCK);
    signal(SIGPIPE, SIG_IGN);
    return true;
}

/* why ssh ended: its own words (SMBFS_AUTH for a refused login) */
static int s_why(char *err, size_t errsz)
{
    char said[600];
    ssize_t k = S.errfd >= 0 ? read(S.errfd, said, sizeof(said) - 1) : -1;
    if (k <= 0 && S.errfd >= 0) {                                       /* (ssh may still be writing it) */
        struct pollfd p = { .fd = S.errfd, .events = POLLIN };
        if (poll(&p, 1, 1500) > 0)
            k = read(S.errfd, said, sizeof(said) - 1);
    }
    said[k > 0 ? k : 0] = 0;
    smbfs_end();
    bool login = false;
    if (said[0])
        sftp_explain(said, err, errsz, &login);
    else
        snprintf(err, errsz, "The server does not answer");
    return login ? SMBFS_AUTH : strstr(err, "Not found") ? SMBFS_GONE : SMBFS_NET;
}

/* the connection to w's server, started when there is none (or one to another) */
static int s_begin(const struct smbfs_where *w, char *err, size_t errsz)
{
    if (S.pid > 0) {
        bool gone = waitpid(S.pid, NULL, WNOHANG) != 0;                 /* (ssh dies with the thread that started it: PDEATHSIG) */
        if (gone)
            S.pid = 0;
        if (gone || strcasecmp(S.host, w->host) || strcmp(S.user, w->user) || S.port != w->port)
            smbfs_end();
    }
    if (S.pid > 0)
        return SMBFS_OK;
    if (!s_spawn(w)) {
        snprintf(err, errsz, "ssh cannot be started");
        return SMBFS_NOLIB;
    }
    snprintf(S.host, sizeof(S.host), "%s", w->host);
    snprintf(S.user, sizeof(S.user), "%s", w->user);
    S.port = w->port;
    uint8_t b[4];
    put32(b, 3);
    if (!s_send(FX_INIT, b, 4) || s_next() != FX_VERSION)
        return s_why(err, errsz);
    return SMBFS_OK;
}

/* a request with one string (a path or a handle) after its id */
static bool s_req(uint8_t type, const void *str, size_t len, const uint8_t *more, size_t morelen)
{
    uint8_t *b = malloc(8 + len + morelen);
    if (!b)
        return false;
    put32(b, ++S.id);
    put32(b + 4, (uint32_t)len);
    memcpy(b + 8, str, len);
    if (morelen)
        memcpy(b + 8 + len, more, morelen);
    bool ok = s_send(type, b, 8 + len + morelen);
    free(b);
    return ok;
}

static int s_status(char *err, size_t errsz)
{
    uint32_t code = S.mlen >= 8 ? get32(S.msg + 4) : 4;
    snprintf(err, errsz, "%s", code == 2 ? "Not found" : code == 3 ? "Access denied" : "The server could not do that");
    return code == 2 ? SMBFS_GONE : SMBFS_OTHER;
}

/* attributes at *p (of at most `left` bytes): size, the kind, the time; the bytes it took, 0 = bad */
static size_t s_attrs(const uint8_t *p, size_t left, int64_t *size, uint32_t *perm, int64_t *mtime)
{
    if (left < 4)
        return 0;
    uint32_t fl = get32(p);
    size_t at = 4;
    *perm = 0;
    if (fl & 1) {
        if (left < at + 8)
            return 0;
        *size = (int64_t)((uint64_t)get32(p + at) << 32 | get32(p + at + 4));
        at += 8;
    }
    if (fl & 2)
        at += 8;
    if (fl & 4) {
        if (left < at + 4)
            return 0;
        *perm = get32(p + at);
        at += 4;
    }
    if (fl & 8) {
        if (left < at + 8)
            return 0;
        *mtime = get32(p + at + 4);
        at += 8;
    }
    if (fl & 0x80000000u) {
        if (left < at + 4)
            return 0;
        uint32_t k = get32(p + at);
        at += 4;
        for (uint32_t i = 0; i < 2 * k; i++) {
            if (left < at + 4 || get32(p + at) > left - at - 4)
                return 0;
            at += 4 + get32(p + at);
        }
    }
    return at <= left ? at : 0;
}

static void s_path(const struct smbfs_where *w, const char *name, char *out, size_t n)
{
    int k = snprintf(out, n, "/%s%s%s", w->path, name && w->path[0] ? "/" : "", name ? name : "");
    if (k < 0 || (size_t)k >= n)
        out[0] = 0;                                                     /* (too long: asked as nothing, the server says not found) */
}

static int sftp_list(const struct smbfs_where *w, struct smbfs_ent **out, int *n, char *err, size_t errsz)
{
    int code = s_begin(w, err, errsz);
    if (code)
        return code;
    char path[PATH_MAX + 2];
    s_path(w, NULL, path, sizeof(path));
    if (!s_req(FX_OPENDIR, path, strlen(path), NULL, 0))
        return s_why(err, errsz);
    int t = s_next();
    if (t < 0)
        return s_why(err, errsz);
    if (t == FX_STATUS)
        return s_status(err, errsz);
    uint8_t handle[256];
    uint32_t hl = S.mlen >= 8 ? get32(S.msg + 4) : 0;
    if (t != FX_HANDLE || !hl || hl > sizeof(handle) || hl > S.mlen - 8) {
        snprintf(err, errsz, "The server answers strangely");
        return SMBFS_OTHER;
    }
    memcpy(handle, S.msg + 8, hl);
    int cap = 0, links = 0;
    code = SMBFS_OK;
    for (;;) {
        if (!s_req(FX_READDIR, handle, hl, NULL, 0) || (t = s_next()) < 0) {
            free(*out);
            *out = NULL;
            *n = 0;
            return s_why(err, errsz);
        }
        if (t == FX_STATUS)                                             /* 1 = no more */
            break;
        if (t != FX_NAME || S.mlen < 8)
            break;
        uint32_t count = get32(S.msg + 4);
        size_t at = 8;
        for (uint32_t i = 0; i < count; i++) {
            if (at + 4 > S.mlen)
                break;
            uint32_t nl = get32(S.msg + at);
            if (nl > S.mlen - at - 4)
                break;
            char name[256];
            snprintf(name, sizeof(name), "%.*s", (int)(nl < 255 ? nl : 255), (const char *)S.msg + at + 4);
            at += 4 + nl;
            if (at + 4 > S.mlen)
                break;
            uint32_t ll = get32(S.msg + at);
            if (ll > S.mlen - at - 4)
                break;
            char kind = ll ? (char)S.msg[at + 4] : 0;                  /* the long name starts like ls -l: d, l, - */
            at += 4 + ll;
            int64_t size = 0, mtime = 0;
            uint32_t perm = 0;
            size_t used = s_attrs(S.msg + at, S.mlen - at, &size, &perm, &mtime);
            if (!used)
                break;
            at += used;
            if (name[0] == '.' || nl > 255)
                continue;
            uint32_t type = perm & 0170000;
            bool dir = type ? type == 0040000 : kind == 'd', link = type ? type == 0120000 : kind == 'l';
            if (type && !dir && !link && type != 0100000)
                continue;                                               /* (devices, sockets, pipes) */
            if (*n == cap) {
                cap = cap ? cap * 2 : 64;
                struct smbfs_ent *m = realloc(*out, (size_t)cap * sizeof(**out));
                if (!m)
                    break;
                *out = m;
            }
            struct smbfs_ent *e = &(*out)[*n];
            memset(e, 0, sizeof(*e));
            snprintf(e->name, sizeof(e->name), "%s", name);
            e->dir = dir;
            e->size = link ? -1 : size;                                 /* (-1: a link, looked at below) */
            e->mtime = mtime;
            links += link;
            (*n)++;
        }
    }
    s_req(FX_CLOSE, handle, hl, NULL, 0);
    if (s_next() < 0)
        return s_why(err, errsz);
    for (int i = 0; i < *n && links; i++) {                             /* a link is what it points at */
        struct smbfs_ent *e = &(*out)[i];
        if (e->size != -1)
            continue;
        links--;
        s_path(w, e->name, path, sizeof(path));
        e->size = 0;
        if (!s_req(FX_STAT, path, strlen(path), NULL, 0) || (t = s_next()) < 0)
            return s_why(err, errsz);
        uint32_t perm = 0;
        if (t == FX_ATTRS && S.mlen > 4 && s_attrs(S.msg + 4, S.mlen - 4, &e->size, &perm, &e->mtime))
            e->dir = (perm & 0170000) == 0040000;
    }
    return code;
}

/* pieces asked for together (one after another would wait for the network every time); `got` = as far as there is no gap */
static bool s_pread(const uint8_t *handle, uint32_t hl, uint8_t *buf, size_t n, int64_t off, size_t *got)
{
    *got = 0;
    while (*got < n) {
        uint32_t first = S.id + 1, asked = 0;
        uint32_t len[SPIECES] = { 0 };
        size_t base = *got;
        for (size_t at = base; at < n && asked < SPIECES; at += SPIECE, asked++) {
            uint8_t more[12];
            uint64_t o = (uint64_t)off + at;
            put32(more, (uint32_t)(o >> 32));
            put32(more + 4, (uint32_t)o);
            put32(more + 8, (uint32_t)(n - at < SPIECE ? n - at : SPIECE));
            if (!s_req(FX_READ, handle, hl, more, 12))
                return false;
        }
        for (uint32_t i = 0; i < asked; i++) {
            int t = s_next();
            if (t < 0 || S.mlen < 4)
                return false;
            uint32_t k = get32(S.msg) - first;
            if (k >= asked)
                return false;
            if (t == FX_DATA && S.mlen >= 8) {
                uint32_t l = get32(S.msg + 4);
                size_t room = n - base - (size_t)k * SPIECE < SPIECE ? n - base - (size_t)k * SPIECE : SPIECE;
                if (l > S.mlen - 8 || l > room)
                    return false;
                memcpy(buf + base + (size_t)k * SPIECE, S.msg + 8, l);
                len[k] = l;
            } else if (!(t == FX_STATUS && S.mlen >= 8 && get32(S.msg + 4) == 1)) {      /* 1 = the end of the file */
                return false;
            }
        }
        bool short_piece = false;
        for (uint32_t k = 0; k < asked && !short_piece; k++) {
            *got += len[k];
            short_piece = len[k] < SPIECE && base + (size_t)k * SPIECE + len[k] < n;
        }
        if (short_piece || !asked)
            break;
    }
    return true;
}

/* ---- files ---- */

#define BLOCK 65536

struct smbfs_file {
    bool sftp;
    uint8_t handle[256];                /* sftp */
    uint32_t hlen;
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

static struct smbfs_file *sftp_open(const char *url, int *code, char *err, size_t errsz)
{
    struct smbfs_where w;
    if (!smbfs_split(url, &w)) {
        snprintf(err, errsz, "Not an address of a server");
        *code = SMBFS_OTHER;
        return NULL;
    }
    if ((*code = s_begin(&w, err, errsz)))
        return NULL;
    char path[PATH_MAX + 2];
    s_path(&w, NULL, path, sizeof(path));
    uint8_t more[8] = { 0, 0, 0, 1, 0, 0, 0, 0 };                     /* to be read, no attributes */
    int t;
    if (!s_req(FX_OPEN, path, strlen(path), more, 8) || (t = s_next()) < 0) {
        *code = s_why(err, errsz);
        return NULL;
    }
    if (t == FX_STATUS) {
        *code = s_status(err, errsz);
        return NULL;
    }
    struct smbfs_file *f = calloc(1, sizeof(*f));
    uint32_t hl = S.mlen >= 8 ? get32(S.msg + 4) : 0;
    if (!f || t != FX_HANDLE || !hl || hl > sizeof(f->handle) || hl > S.mlen - 8) {
        free(f);
        snprintf(err, errsz, "The server answers strangely");
        *code = SMBFS_OTHER;
        return NULL;
    }
    f->sftp = true;
    f->hlen = hl;
    memcpy(f->handle, S.msg + 8, hl);
    f->fd = -1;
    f->blk[0].at = f->blk[1].at = -1;
    uint32_t perm;
    int64_t mtime;
    if (!s_req(FX_FSTAT, f->handle, f->hlen, NULL, 0) || (t = s_next()) != FX_ATTRS || S.mlen < 4 ||
        !s_attrs(S.msg + 4, S.mlen - 4, &f->size, &perm, &mtime)) {
        free(f);
        *code = t < 0 ? s_why(err, errsz) : SMBFS_OTHER;
        if (t >= 0)
            snprintf(err, errsz, "The server does not tell the size");
        return NULL;
    }
    return f;
}

struct smbfs_file *smbfs_open(const char *url, int *code, char *err, size_t errsz)
{
    *code = SMBFS_OK;
    if (smbfs_is_sftp(url))
        return sftp_open(url, code, err, errsz);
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
    if (f->sftp)
        return s_pread(f->handle, f->hlen, buf, n, off, got);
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
    if (f->sftp) {
        if (s_req(FX_CLOSE, f->handle, f->hlen, NULL, 0))
            s_next();
    } else {
        L.close(f->fd);
    }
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
    T(smbfs_split("sftp://mari@nas:2222/home/mari/Muusika/", &w) && w.sftp && !strcmp(w.user, "mari") && !strcmp(w.host, "nas") && w.port == 2222 &&
          !w.share[0] && !strcmp(w.path, "home/mari/Muusika"),
      "an SSH server");
    smbfs_join(&w, back, sizeof(back));
    T(!strcmp(back, "sftp://mari@nas:2222/home/mari/Muusika"), "an SSH server joined again");
    T(smbfs_split("sftp://nas", &w) && w.sftp && !w.path[0] && smbfs_is_url("SFTP://x/y") && smbfs_is_sftp("sftp://x") && !smbfs_is_sftp("smb://x/y"),
      "an SSH server's root");
    T(!smbfs_split("sftp://-oProxyCommand=x/a", &w) && !smbfs_split("sftp://a b/c", &w) && !smbfs_split("sftp:///c", &w), "not SSH servers");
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
