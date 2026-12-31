#include "cctvconf.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "dvrip.h"
#include "../src/lang.h"

#define LINE_CAP 512

int cctvconf_parse(char *line, struct cctv_entry *e)
{
    char *save = NULL, *name = strtok_r(line, " \t\r\n", &save);
    if (!name || *name == '#')
        return 0;
    char *addr = strtok_r(NULL, " \t\r\n", &save), *user = strtok_r(NULL, " \t\r\n", &save), *pass = strtok_r(NULL, "\r\n", &save);
    if (!addr || !user)
        return -1;
    while (pass && (*pass == ' ' || *pass == '\t'))
        pass++;
    if (pass)
        for (size_t n = strlen(pass); n && (pass[n - 1] == ' ' || pass[n - 1] == '\t'); n--)
            pass[n - 1] = 0;
    if (!pass || !strcmp(pass, "-"))
        pass = "";
    if (strlen(name) >= sizeof(e->name) || strlen(user) >= sizeof(e->user) || strlen(pass) >= sizeof(e->pass) || strlen(addr) >= sizeof(e->host))
        return -1;
    int port = DV_PORT;
    char *colon = strrchr(addr, ':');
    if (colon && colon == strchr(addr, ':')) {             /* (an IPv6 address has several: it takes no port here) */
        char junk;
        if (sscanf(colon + 1, "%d%c", &port, &junk) != 1 || port < 1 || port > 65535)
            return -1;
        *colon = 0;
    }
    memset(e, 0, sizeof(*e));
    snprintf(e->name, sizeof(e->name), "%s", name);
    snprintf(e->host, sizeof(e->host), "%s", addr);
    snprintf(e->user, sizeof(e->user), "%s", user);
    snprintf(e->pass, sizeof(e->pass), "%s", pass);
    e->port = port;
    return 1;
}

int cctvconf_load(const char *path, struct cctv_entry *e, char *note, size_t cap)
{
    note[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(note, cap, "%s", errno == ENOENT ? tr("There is no list of cameras yet.") : strerror(errno));
        return 0;
    }
    struct stat st;
    if (fstat(fileno(f), &st) == 0 && (st.st_mode & 077))
        fprintf(stderr, "mellagui-cctv: %s holds passwords and others may read it: chmod 600 it\n", path);
    char line[LINE_CAP];
    int n = 0, ln = 0;
    while (fgets(line, sizeof(line), f)) {
        ln++;
        struct cctv_entry c;
        int k = cctvconf_parse(line, &c);
        if (k < 0)
            fprintf(stderr, "mellagui-cctv: %s line %d is not understood (name address user password)\n", path, ln);
        else if (k > 0 && n < CCTV_MAX)
            e[n++] = c;
        else if (k > 0)
            fprintf(stderr, "mellagui-cctv: %s line %d: at most %d cameras\n", path, ln, CCTV_MAX);
    }
    fclose(f);
    if (!n)
        snprintf(note, cap, tr("The list of cameras is empty."));
    return n;
}

bool cctvconf_same_login(const struct cctv_entry *a, const struct cctv_entry *b)
{
    return a->port == b->port && !strcmp(a->host, b->host) && !strcmp(a->user, b->user) && !strcmp(a->pass, b->pass);
}

bool cctvconf_same(const struct cctv_entry *a, const struct cctv_entry *b)
{
    return !strcmp(a->name, b->name) && cctvconf_same_login(a, b);
}

/* A space or a control character: it would cut a word of the line in two. */
static bool has_blank(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s <= 0x20 || *s == 0x7f)
            return true;
    return false;
}

const char *cctvconf_check(const struct cctv_entry *e, const struct cctv_entry *others, int n, int skip, bool login_only)
{
    if (!login_only) {
        if (!e->name[0])
            return tr("Give the camera a name");
        if (has_blank(e->name))
            return tr("The name cannot have spaces");
        if (e->name[0] == '#')
            return tr("The name cannot begin with #");
        for (int i = 0; i < n; i++)
            if (i != skip && !strcmp(others[i].name, e->name))
                return tr("Another camera has that name");
        if (skip < 0 && n >= CCTV_MAX)
            return tr("The list is full: 8 cameras at most");
    }
    if (!e->host[0])
        return tr("The address is missing");
    if (has_blank(e->host))
        return tr("The address cannot have spaces");
    const char *colon = strchr(e->host, ':');
    if (colon && colon == strrchr(e->host, ':'))
        return tr("The port goes into its own field");
    if (e->port < 1 || e->port > 65535)
        return tr("The port is a number from 1 to 65535");
    if (colon && e->port != DV_PORT)
        return tr("An IPv6 address cannot have another port here");
    if (!e->user[0] || !strcmp(e->user, "-"))
        return tr("A user name is needed (often admin)");
    if (has_blank(e->user))
        return tr("The user name cannot have spaces");
    if (!strcmp(e->pass, "-"))
        return tr("A password that is only - cannot be kept in the list");
    size_t len = strlen(e->pass);
    if (len && (e->pass[0] == ' ' || e->pass[len - 1] == ' '))
        return tr("The password cannot begin or end with a space");
    for (size_t i = 0; i < len; i++)
        if ((unsigned char)e->pass[i] < 0x20 || e->pass[i] == 0x7f)
            return tr("The password has a character that cannot be kept");
    return NULL;
}

static void put_line(FILE *f, const struct cctv_entry *e)
{
    char addr[160];
    if (e->port == DV_PORT)
        snprintf(addr, sizeof(addr), "%s", e->host);
    else
        snprintf(addr, sizeof(addr), "%s:%d", e->host, e->port);
    fprintf(f, "%-10s %-18s %-8s %s\n", e->name, addr, e->user, e->pass[0] ? e->pass : "-");
}

/* Make the folders of `path` (not the last part), for the owner only. */
static void make_folders(const char *path)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = strchr(dir + 1, '/'); p; p = strchr(p + 1, '/')) {
        *p = 0;
        mkdir(dir, 0700);
        *p = '/';
    }
}

bool cctvconf_save(const char *path, const struct cctv_entry *from, const struct cctv_entry *to, char *err, size_t errsz)
{
    char real[PATH_MAX], tmp[PATH_MAX + 8];
    if (!realpath(path, real))                              /* a link to the list stays a link: what it points to is written */
        snprintf(real, sizeof(real), "%s", path);
    FILE *in = fopen(real, "r");
    if (!in && errno != ENOENT) {
        snprintf(err, errsz, tr("The list cannot be read: %s"), strerror(errno));
        return false;
    }
    make_folders(real);
    snprintf(tmp, sizeof(tmp), "%s.new", real);
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    FILE *out = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!out) {
        snprintf(err, errsz, tr("The list cannot be written: %s"), strerror(errno));
        if (fd >= 0)
            close(fd);
        if (in)
            fclose(in);
        return false;
    }
    if (!in)
        fprintf(out, "# name    address[:port]   user    password (- = none)\n");
    bool found = false, taken = false, ended = true;
    char *line = NULL;
    size_t cap = 0;
    ssize_t len;
    while (in && (len = getline(&line, &cap, in)) >= 0) {
        char copy[LINE_CAP];
        snprintf(copy, sizeof(copy), "%s", line);
        struct cctv_entry e;
        bool camera = cctvconf_parse(copy, &e) > 0;
        if (camera && from && !found && cctvconf_same(&e, from)) {
            found = true;
            if (to)
                put_line(out, to);
            ended = true;
            continue;
        }
        if (camera && to && !from && !strcmp(e.name, to->name))
            taken = true;
        fwrite(line, 1, (size_t)len, out);
        ended = len > 0 && line[len - 1] == '\n';
    }
    free(line);
    bool read_ok = !in || !ferror(in);
    if (in)
        fclose(in);
    if (!from && to) {
        if (!ended)
            fputc('\n', out);
        put_line(out, to);
    }
    bool ok = read_ok && !ferror(out) && fflush(out) == 0 && fsync(fileno(out)) == 0;
    ok = fclose(out) == 0 && ok;
    if ((from && !found) || taken) {
        snprintf(err, errsz, tr("The list was changed meanwhile: close this window and open it again"));
        ok = false;
    } else if (!ok || rename(tmp, real) != 0) {
        snprintf(err, errsz, tr("The list cannot be written: %s"), strerror(errno));
        ok = false;
    }
    if (!ok)
        unlink(tmp);
    return ok;
}
