/* A stand-in for libsmbclient ($MELLAGUI_SMBLIB), the simple calls that playing a file and reading a folder (the music player) use: smb://host[:port]/share/path is the file
 * $FAKE_SMB_ROOT/share/path. $FAKE_SMB_USER / $FAKE_SMB_PASS: the login the "server" wants. Built by the tests with gcc -shared. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

typedef void (*auth_fn)(const char *, const char *, char *, int, char *, int, char *, int);
static auth_fn g_auth;

int smbc_init(auth_fn fn, int debug)
{
    (void)debug;
    g_auth = fn;
    return 0;
}

static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }

/* the login the "server" wants, through the program's auth function (the server is always called "host" here) */
static int login_ok(void)
{
    const char *want_user = getenv("FAKE_SMB_USER"), *want_pass = getenv("FAKE_SMB_PASS");
    if (!want_user)
        return 1;
    char wg[64] = "", un[64] = "", pw[128] = "";
    g_auth("host", "share", wg, sizeof(wg), un, sizeof(un), pw, sizeof(pw));
    if (strcmp(un, want_user) || strcmp(pw, want_pass ? want_pass : "")) {
        errno = EACCES;
        return 0;
    }
    return 1;
}

/* smb://host[:port]/share/path -> $FAKE_SMB_ROOT/share/path (percent codes undone); $FAKE_SMB_DOWN: the server does not answer */
static int local_path(const char *url, char *path, size_t cap)
{
    const char *root = getenv("FAKE_SMB_ROOT");
    if (getenv("FAKE_SMB_DOWN")) {
        errno = EHOSTUNREACH;
        return 0;
    }
    const char *p = strncmp(url, "smb://", 6) ? NULL : strchr(url + 6, '/');
    if (!p || !root) {
        errno = EINVAL;
        return 0;
    }
    size_t n = (size_t)snprintf(path, cap, "%s", root);
    for (; *p && n + 1 < cap; p++) {
        if (*p == '%' && p[1] && p[2]) {
            path[n++] = (char)(hex(p[1]) * 16 + hex(p[2]));
            p += 2;
        } else {
            path[n++] = *p;
        }
    }
    path[n] = 0;
    return 1;
}

int smbc_open(const char *url, int flags, mode_t mode)
{
    (void)flags, (void)mode;
    char path[4096];
    if (!login_ok() || !local_path(url, path, sizeof(path)))
        return -1;
    return open(path, O_RDONLY);
}

int smbc_stat(const char *url, struct stat *st)
{
    char path[4096];
    if (!login_ok() || !local_path(url, path, sizeof(path)))
        return -1;
    return stat(path, st);
}

/* folders: libsmbclient's struct smbc_dirent, one handle at a time is enough for the tests */
struct smbc_dirent {
    unsigned int smbc_type;
    unsigned int dirlen;
    unsigned int commentlen;
    char *comment;
    unsigned int namelen;
    char name[1];
};

static DIR *g_dir;
static char g_dirpath[4096];
static union {
    struct smbc_dirent d;
    char room[sizeof(struct smbc_dirent) + 300];
} g_ent;

int smbc_opendir(const char *url)
{
    if (g_dir || !login_ok() || !local_path(url, g_dirpath, sizeof(g_dirpath)))
        return -1;
    g_dir = opendir(g_dirpath);
    return g_dir ? 7 : -1;
}

struct smbc_dirent *smbc_readdir(unsigned int dh)
{
    struct dirent *e;
    if (dh != 7 || !g_dir || !(e = readdir(g_dir)))
        return NULL;
    char p[4400];
    struct stat st;
    snprintf(p, sizeof(p), "%s/%s", g_dirpath, e->d_name);
    memset(&g_ent, 0, sizeof(g_ent));
    g_ent.d.smbc_type = stat(p, &st) == 0 && S_ISDIR(st.st_mode) ? 7 : 8;      /* SMBC_DIR, SMBC_FILE */
    snprintf(g_ent.d.name, 256, "%s", e->d_name);
    g_ent.d.namelen = (unsigned)strlen(g_ent.d.name);
    return &g_ent.d;
}

int smbc_closedir(int dh)
{
    if (dh != 7 || !g_dir)
        return -1;
    closedir(g_dir);
    g_dir = NULL;
    return 0;
}

off_t smbc_lseek(int fd, off_t off, int whence) { return lseek(fd, off, whence); }
ssize_t smbc_read(int fd, void *buf, size_t n) { return read(fd, buf, n > 61440 ? 61440 : n); }      /* (short reads, as over a network) */
int smbc_close(int fd) { return close(fd); }
