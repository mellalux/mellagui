/*
 * mellagui-server-helper - the part of mellagui-server that runs as root. The window starts it with `sudo -S`, it talks over its standard input
 * and output (the protocol is in srvrules.h) and ends when the window closes the pipe, logs out, or has said nothing for a quarter of an hour.
 *
 * It does a fixed list of things only: systemctl enable / disable / restart / reload / start / stop of a named unit, reading, writing and
 * removing the settings files of srvrules.h (and reading their backups), `sshd -T`, and the people and groups with numbers from SRV_UID_MIN up
 * (add, password, delete, administrator, members: the rules are in account_cmd / group_cmd). A write keeps the old file in /var/backups/mellagui-server, runs the program that checks the settings and puts the
 * old file back when that says no (or when taking the change into use fails). A change that could lock the machine away (SSH, the network, the
 * firewall) is taken back by this program unless the window confirms it within SRV_GUARD_S seconds - also when the window dies.
 *
 * For the tests, and ONLY when it does not run as root: $MELLAGUI_HELPER_ROOT is put before every file, $MELLAGUI_HELPER_BIN is a folder of
 * stand-ins for the programs, $MELLAGUI_HELPER_GUARD another number of seconds.
 */
#include <dirent.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "srvbackup.h"
#include "srvcont.h"
#include "srvcron.h"
#include "srvdisk.h"
#include "srvfstab.h"
#include "srvmail.h"
#include "srvrules.h"
#include "srvufw.h"
#include "util.h"
#include "../src/lang.h"

#define BACKUPS "/var/backups/mellagui-server"
#define IDLE_MS (15 * 60 * 1000)

static const char *g_root = "", *g_bin = "";
static int g_guard_s = SRV_GUARD_S;
static volatile sig_atomic_t g_stop;

static struct {                         /* a change that waits to be confirmed */
    bool on;
    char path[PATH_MAX];                /* as it was named */
    char *old;                          /* what it held (NULL: it did not exist) */
    size_t oldlen;
    char kept[PATH_MAX];                /* the backup made of it */
    long long until;
    bool ufw;                           /* the firewall: the three files of UFW_PATHS as they were (NULL: not there), not `path` / `old` */
    char *snap[3];
    size_t snaplen[3];
} g_wait;

static const char *const UFW_PATHS[3] = { "/etc/ufw/user.rules", "/etc/ufw/user6.rules", "/etc/ufw/ufw.conf" };

static bool write_all(int fd, const char *p, size_t n)
{
    while (n) {
        ssize_t k = write(fd, p, n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static void reply_data(const char *word, const char *data, size_t n)
{
    char head[64];
    int h = snprintf(head, sizeof(head), "%s %zu\n", word, n);
    if (write_all(1, head, (size_t)h))
        write_all(1, data, n);
}

static void reply(const char *word, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void reply(const char *word, const char *fmt, ...)
{
    char text[4096];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    reply_data(word, text, n < 0 ? 0 : (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1);
}

/* Runs a program, its output (both streams) into out; the exit status, -1 when it could not run or took too long. `input` (a few hundred bytes at
 * most: it goes into the pipe before the program has read any) is what the program reads; NULL: nothing. */
static int run_in(const char *const *argv, char *out, size_t n, const char *input, size_t inlen)
{
    out[0] = 0;
    int po[2], pi[2] = { -1, -1 };
    if (pipe2(po, O_CLOEXEC) < 0)
        return -1;
    if (input && pipe2(pi, O_CLOEXEC) < 0) {
        close(po[0]);
        close(po[1]);
        return -1;
    }
    pid_t pid = fork();
    if (pid < 0) {
        close(po[0]);
        close(po[1]);
        if (input) {
            close(pi[0]);
            close(pi[1]);
        }
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        int nul = input ? pi[0] : open("/dev/null", O_RDONLY);
        dup2(nul, 0);
        dup2(po[1], 1);
        dup2(po[1], 2);
        setenv("LC_ALL", "C", 1);
        setenv("SYSTEMD_PAGER", "", 1);
        char *av[16];
        int i = 0;
        for (; argv[i] && i < 15; i++)
            av[i] = (char *)argv[i];
        av[i] = NULL;
        if (g_bin[0]) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", g_bin, av[0]);
            execv(p, av);
        } else {
            execvp(av[0], av);
        }
        printf("%s is not there: %s\n", argv[0], strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    close(po[1]);
    if (input) {
        close(pi[0]);
        signal(SIGPIPE, SIG_IGN);
        write_all(pi[1], input, inlen < 4096 ? inlen : 4096);
        close(pi[1]);
    }
    size_t len = 0;
    long long t0 = lm_mono_ms();
    bool late = false;
    for (;;) {
        struct pollfd p = { po[0], POLLIN, 0 };
        int r = poll(&p, 1, 200);
        if (r > 0) {
            char buf[4096];
            ssize_t k = read(po[0], buf, sizeof(buf));
            if (k <= 0)
                break;
            size_t take = len + (size_t)k < n - 1 ? (size_t)k : n - 1 - len;
            memcpy(out + len, buf, take);
            len += take;
            out[len] = 0;
        }
        if (lm_mono_ms() - t0 > 60000) {
            late = true;
            kill(-pid, SIGKILL);
            break;
        }
    }
    close(po[0]);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    return !late && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static int run(const char *const *argv, char *out, size_t n)
{
    return run_in(argv, out, n, NULL, 0);
}

/* The file a name stands for: a link (sites-enabled/x) is followed, and must still lead to an allowed place. False with a reply sent. */
static bool resolve(const char *path, char *real, size_t n, bool *there, bool make)
{
    if (!srv_path_ok(path)) {
        reply("err", tr("%s is not one of the settings files this program may touch"), path);
        return false;
    }
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s%s", g_root, path);
    char *r = realpath(full, NULL);
    if (r) {
        const char *in = r;
        char *rootr = g_root[0] ? realpath(g_root, NULL) : NULL;
        if (rootr && !strncmp(r, rootr, strlen(rootr)))
            in = r + strlen(rootr);
        bool ok = srv_path_ok(in);
        free(rootr);
        struct stat st;
        if (!ok || stat(r, &st) < 0 || !S_ISREG(st.st_mode)) {
            reply("err", tr("%s leads to %s, which this program may not touch"), path, r);
            free(r);
            return false;
        }
        snprintf(real, n, "%s", r);
        free(r);
        *there = true;
        return true;
    }
    struct stat st;
    if (errno != ENOENT || lstat(full, &st) == 0) {
        reply("err", "%s: %s", path, strerror(errno));
        return false;
    }
    char dir[PATH_MAX];                                                 /* a new file: its folder must be a real, allowed one */
    snprintf(dir, sizeof(dir), "%s", full);
    char *slash = strrchr(dir, '/');
    *slash = 0;
    char *rd = realpath(dir, NULL);
    size_t dl = strlen(dir);
    if (!rd && make && errno == ENOENT && dl > 2 && !strcmp(dir + dl - 2, ".d") && mkdir(dir, 0755) == 0)      /* (a folder of drop-ins: resolved.conf.d) */
        rd = realpath(dir, NULL);
    bool ok = rd != NULL;
    if (ok) {
        const char *in = rd;
        char *rootr = g_root[0] ? realpath(g_root, NULL) : NULL;
        if (rootr && !strncmp(rd, rootr, strlen(rootr)))
            in = rd + strlen(rootr);
        char probe[PATH_MAX];
        snprintf(probe, sizeof(probe), "%s/%s", in, slash + 1);
        ok = srv_path_ok(probe);
        free(rootr);
        if (ok)
            snprintf(real, n, "%s/%s", rd, slash + 1);
    }
    free(rd);
    if (!ok) {
        reply("err", tr("%s: there is no such folder"), path);
        return false;
    }
    *there = false;
    return true;
}

static char *slurp(const char *file, size_t *len)
{
    int fd = open(file, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    char *buf = malloc(SRV_MAX_FILE + 1);
    size_t n = 0;
    while (buf && n <= SRV_MAX_FILE) {
        ssize_t k = read(fd, buf + n, SRV_MAX_FILE + 1 - n);
        if (k < 0 && errno == EINTR)
            continue;
        if (k < 0) {
            free(buf);
            buf = NULL;
        }
        if (k <= 0)
            break;
        n += (size_t)k;
    }
    close(fd);
    if (buf && n > SRV_MAX_FILE) {
        free(buf);
        errno = EFBIG;
        return NULL;
    }
    *len = n;
    return buf;
}

/* Puts `data` into `real` in one step (a temporary file beside it, then a rename), keeping the owner and the mode it had. */
static bool put_file(const char *real, const char *data, size_t n)
{
    struct stat st;
    bool had = stat(real, &st) == 0;
    char tmp[PATH_MAX];
    const char *slash = strrchr(real, '/');
    snprintf(tmp, sizeof(tmp), "%.*s/.mellagui-XXXXXX", (int)(slash - real), real);
    int fd = mkostemp(tmp, O_CLOEXEC);
    if (fd < 0)
        return false;
    bool ok = write_all(fd, data, n);
    if (ok && had && fchown(fd, st.st_uid, st.st_gid) < 0)
        ok = false;
    if (ok && fchmod(fd, had ? st.st_mode & 07777 : strstr(real, "/etc/netplan/") ? 0600 : 0644) < 0)
        ok = false;
    if (ok && fsync(fd) < 0)
        ok = false;
    if (close(fd) < 0)
        ok = false;
    if (ok && rename(tmp, real) < 0)
        ok = false;
    if (!ok)
        unlink(tmp);
    return ok;
}

/* BACKUPS/<path with % for />.<time>: only root reads them (settings may hold secrets). */
static void backup_prefix(const char *path, char *out, size_t n)
{
    char flat[512];
    snprintf(flat, sizeof(flat), "%s", path + 1);
    for (char *c = flat; *c; c++)
        if (*c == '/')
            *c = '%';
    snprintf(out, n, "%s%s/%.250s.", g_root, BACKUPS, flat);
}

/* Keeps `data` as the newest old version of `path`; the file's name goes to `name` (PATH_MAX). A change that did not last takes it away again,
 * so the newest one is always what was there before what is there now. */
static bool backup(const char *path, const char *data, size_t n, char *name)
{
    char dir[PATH_MAX], pre[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s/var", g_root);
    mkdir(dir, 0755);
    snprintf(dir, sizeof(dir), "%s/var/backups", g_root);
    mkdir(dir, 0755);
    snprintf(dir, sizeof(dir), "%s%s", g_root, BACKUPS);
    if (mkdir(dir, 0700) < 0 && errno != EEXIST)
        return false;
    backup_prefix(path, pre, sizeof(pre));
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if ((size_t)snprintf(name, PATH_MAX, "%s%010lld.%03ld", pre, (long long)ts.tv_sec, ts.tv_nsec / 1000000) >= PATH_MAX)
        return false;
    int fd = open(name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        return false;
    bool ok = write_all(fd, data, n);
    return close(fd) == 0 && ok;
}

static void prepare_check(const struct srv_rule *r)
{
    if (r->check[0] && !strcmp(r->check[0], "sshd")) {                  /* sshd wants it even to test, and socket activation may not have made it */
        char d[PATH_MAX];
        snprintf(d, sizeof(d), "%s/run/sshd", g_root);
        mkdir(d, 0755);
    }
}

/* The programs that take a change into use; false with the first one's output when it failed. */
static bool apply(const struct srv_rule *r, char *out, size_t n)
{
    for (int i = 0; i < 3 && r->apply[i][0]; i++)
        if (run(r->apply[i], out, n) != 0)
            return false;
    return true;
}

static void put_back(const char *path, const char *real, const char *old, size_t oldlen)
{
    struct srv_rule r;
    srv_rule(path, &r);
    if (old)
        put_file(real, old, oldlen);
    else
        unlink(real);
    char out[1024];
    apply(&r, out, sizeof(out));
}

static void ufw_restore(void);

/* `why` has one %s: "the old file is" / "the old rules are". */
static void wait_end(bool revert, const char *word, const char *why)
{
    if (!g_wait.on)
        return;
    const char *noun = g_wait.ufw ? tr("the old rules are") : tr("the old file is");
    if (revert && g_wait.ufw) {
        ufw_restore();
    } else if (revert) {
        char full[PATH_MAX], *real;
        snprintf(full, sizeof(full), "%s%s", g_root, g_wait.path);
        real = realpath(full, NULL);
        put_back(g_wait.path, real ? real : full, g_wait.old, g_wait.oldlen);
        if (g_wait.kept[0])
            unlink(g_wait.kept);
        free(real);
    }
    free(g_wait.old);
    g_wait.old = NULL;
    for (int i = 0; i < 3; i++) {
        free(g_wait.snap[i]);
        g_wait.snap[i] = NULL;
    }
    g_wait.on = g_wait.ufw = false;
    char text[300];
    snprintf(text, sizeof(text), why, noun);
    reply(word, "%s: %s", g_wait.path, text);
}

/* The whole way of a change: compare, keep the old file, write (`data` NULL: remove), check, take into use, wait for the word where it matters. */
static void change(const char *path, const char *basehash, const char *data, size_t n)
{
    if (g_wait.on) {
        reply("err", tr("Another change waits to be confirmed first"));
        return;
    }
    char real[PATH_MAX];
    bool there;
    if (!resolve(path, real, sizeof(real), &there, true))
        return;
    if (!there && !data) {
        reply("err", tr("%s was changed by someone else meanwhile: it is not there"), path);
        return;
    }
    char *old = NULL;
    size_t oldlen = 0;
    if (there && !(old = slurp(real, &oldlen))) {
        reply("err", "%s: %s", path, strerror(errno));
        return;
    }
    if (basehash) {
        char have[2 * LM_SHA256_LEN + 1] = "-";
        if (there)
            srv_hash(old, oldlen, have);
        if (strcmp(have, basehash)) {
            reply("err", tr("%s was changed by someone else meanwhile: nothing was written. Open it again."), path);
            free(old);
            return;
        }
    }
    struct srv_rule r;
    srv_rule(path, &r);
    char kept[PATH_MAX] = "";
    if (there && !backup(path, old, oldlen, kept)) {
        reply("err", tr("No backup could be made (%s): nothing was written"), strerror(errno));
        free(old);
        return;
    }
    if (data ? !put_file(real, data, n) : unlink(real) < 0) {
        reply("err", tr("%s could not be written: %s"), path, strerror(errno));
        free(old);
        return;
    }
    char out[3000];
    if (r.check[0]) {
        prepare_check(&r);
        if (run(r.check, out, sizeof(out)) != 0) {
            if (old)
                put_file(real, old, oldlen);
            else
                unlink(real);
            unlink(kept);
            reply("err", tr("The check refused it, the old file is back:\n%s"), out);
            free(old);
            return;
        }
    }
    if (!apply(&r, out, sizeof(out))) {
        put_back(path, real, old, oldlen);
        unlink(kept);
        reply("err", tr("It could not be taken into use, the old file is back:\n%s"), out);
        free(old);
        return;
    }
    if (r.guard) {
        g_wait.on = true;
        snprintf(g_wait.path, sizeof(g_wait.path), "%s", path);
        g_wait.old = old;
        g_wait.oldlen = oldlen;
        memcpy(g_wait.kept, kept, sizeof(g_wait.kept));
        g_wait.until = lm_mono_ms() + g_guard_s * 1000LL;
        reply("guard", "%d", g_guard_s);
        return;
    }
    free(old);
    reply("ok", tr("%s is %s%s%s"), path, data ? tr("saved") : tr("removed"), r.check[0] ? tr(", checked") : tr(" (there is no check for it)"), r.apply[0][0] ? tr(" and in use") : "");
}

/* The newest backup of a file: what was there before what is there now. */
static void previous(const char *path)
{
    if (!srv_path_ok(path)) {
        reply("err", tr("%s is not one of the settings files this program may touch"), path);
        return;
    }
    char pre[PATH_MAX], dir[PATH_MAX], best[300] = "";
    backup_prefix(path, pre, sizeof(pre));
    snprintf(dir, sizeof(dir), "%s%s", g_root, BACKUPS);
    const char *base = strrchr(pre, '/') + 1;
    DIR *d = opendir(dir);
    for (struct dirent *e; d && (e = readdir(d));)
        if (!strncmp(e->d_name, base, strlen(base)) && strlen(e->d_name) == strlen(base) + 14 && strcmp(e->d_name, best) > 0)
            snprintf(best, sizeof(best), "%s", e->d_name);
    if (d)
        closedir(d);
    if (!best[0]) {
        reply("err", tr("There is no backup of %s"), path);
        return;
    }
    char file[PATH_MAX + 320];
    snprintf(file, sizeof(file), "%s/%s", dir, best);
    size_t n = 0;
    char *data = slurp(file, &n);
    if (!data) {
        reply("err", tr("The backup cannot be read: %s"), strerror(errno));
        return;
    }
    reply_data("ok", data, n);
    free(data);
}

/* Units as they were: first what starts at boot, then what runs. */
static void state_cmd(char *args)
{
    char *save, *unit[4], *want[4];
    int n = 0;
    for (char *u = strtok_r(args, " ", &save); u; u = strtok_r(NULL, " ", &save)) {
        char *w = strtok_r(NULL, " ", &save);
        if (n >= 4 || !srv_unit_ok(u) || !w || strlen(w) != 2 || !strchr("01-", w[0]) || !strchr("01-", w[1])) {
            reply("err", tr("Not something this program does"));
            return;
        }
        unit[n] = u;
        want[n++] = w;
    }
    if (!n) {
        reply("err", tr("Not something this program does"));
        return;
    }
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            if (want[i][pass] == '-')
                continue;
            bool yes = want[i][pass] == '1';
            const char *argv[] = { "systemctl", pass ? yes ? "start" : "stop" : yes ? "enable" : "disable", unit[i], NULL };
            char out[2000];
            if (run(argv, out, sizeof(out)) != 0) {
                reply("err", "%s %s: %s", argv[1], unit[i], out[0] ? out : tr("systemctl failed"));
                return;
            }
        }
    reply("ok", "done");
}

static void unit_cmd(char *args)
{
    char *save, *verb = strtok_r(args, " ", &save), *u1 = strtok_r(NULL, " ", &save), *u2 = strtok_r(NULL, " ", &save);
    bool timer = u1 && srv_timer_ok(u1);                                /* (a timer is turned on and off only, and alone) */
    if (!verb || !u1 || strtok_r(NULL, " ", &save) || !(srv_unit_ok(u1) || timer) || (u2 && !srv_unit_ok(u2)) ||
        (timer && (u2 || (strcmp(verb, "enable") && strcmp(verb, "disable")))) ||
        (strcmp(verb, "enable") && strcmp(verb, "disable") && strcmp(verb, "restart") && strcmp(verb, "reload"))) {
        reply("err", tr("Not something this program does"));
        return;
    }
    const char *argv[8];
    int n = 0;
    argv[n++] = "systemctl";
    argv[n++] = verb;
    if (!strcmp(verb, "enable") || !strcmp(verb, "disable"))
        argv[n++] = "--now";
    argv[n++] = u1;
    if (u2)
        argv[n++] = u2;
    argv[n] = NULL;
    char out[2000];
    int rc = run(argv, out, sizeof(out));
    if (rc == 0)
        reply("ok", "done");
    else
        reply("err", "%s", out[0] ? out : tr("systemctl failed"));
}

static void read_cmd(const char *path)
{
    char real[PATH_MAX];
    bool there;
    if (!resolve(path, real, sizeof(real), &there, false))
        return;
    if (!there) {
        reply("err", tr("%s does not exist"), path);
        return;
    }
    size_t n = 0;
    char *data = slurp(real, &n);
    if (!data) {
        reply("err", "%s: %s", path, strerror(errno));
        return;
    }
    reply_data("ok", data, n);
    free(data);
}

static void sshd_cmd(void)
{
    struct srv_rule r;
    srv_rule("/etc/ssh/sshd_config", &r);
    prepare_check(&r);
    static char out[32768];
    const char *argv[] = { "sshd", "-T", NULL };
    if (run(argv, out, sizeof(out)) == 0)
        reply_data("ok", out, strlen(out));
    else
        reply_data("err", out, strlen(out));
}

/* ---- people and groups ---------------------------------------------------------------------------------------------------- */

/* The fields of the line of /etc/passwd or /etc/group that starts with `name` (f[0] is the name); false when there is none. */
static bool db_find(const char *file, const char *name, char f[7][160], int nf)
{
    char path[PATH_MAX];
    snprintf(path, sizeof(path), "%s%s", g_root, file);
    size_t n = 0;
    char *d = slurp(path, &n);
    if (!d)
        return false;
    d[n] = 0;
    bool found = false;
    for (char *p = d; *p && !found;) {
        size_t l = strcspn(p, "\n");
        const char *line = p;
        p += l + (p[l] ? 1 : 0);
        if (strncmp(line, name, strlen(name)) || line[strlen(name)] != ':')
            continue;
        found = true;
        for (int i = 0; i < nf; i++) {
            size_t k = 0;
            while (k < l && line[k] != ':')
                k++;
            snprintf(f[i], 160, "%.*s", (int)(k < 159 ? k : 159), line);
            line += k < l ? k + 1 : k;
            l -= k < l ? k + 1 : k;
        }
    }
    free(d);
    return found;
}

static bool member_of(const char *members, const char *name)
{
    size_t nl = strlen(name);
    for (const char *s = members; *s;) {
        size_t k = strcspn(s, ",");
        if (k == nl && !strncmp(s, name, nl))
            return true;
        s += k + (s[k] ? 1 : 0);
    }
    return false;
}

/* The group that makes an administrator here: sudo, else admin, else wheel. */
static bool admin_group(char *name, char *members, size_t n)
{
    static const char *const names[] = { "sudo", "admin", "wheel" };
    for (size_t i = 0; i < 3; i++) {
        char f[7][160];
        if (db_find("/etc/group", names[i], f, 4)) {
            snprintf(name, 32, "%s", names[i]);
            snprintf(members, n, "%s", f[3]);
            return true;
        }
    }
    return false;
}

static int count_members(const char *members)
{
    int k = 0;
    for (const char *s = members; *s;) {
        size_t l = strcspn(s, ",");
        k += l > 0;
        s += l + (s[l] ? 1 : 0);
    }
    return k;
}

/* A person of this program's (a number in SRV_UID_MIN..SRV_UID_MAX). False, with the reply sent, otherwise. */
static bool person(const char *name, unsigned *gid)
{
    char f[7][160];
    if (!db_find("/etc/passwd", name, f, 7)) {
        reply("err", tr("There is nobody called %s"), name);
        return false;
    }
    unsigned long uid = strtoul(f[2], NULL, 10);
    if (uid < SRV_UID_MIN || uid > SRV_UID_MAX) {
        reply("err", tr("%s belongs to the system: this program leaves it alone"), name);
        return false;
    }
    if (gid)
        *gid = (unsigned)strtoul(f[3], NULL, 10);
    return true;
}

static bool is_self(const char *name)
{
    const char *me = getenv("SUDO_USER");
    return me && !strcmp(me, name);
}

static bool password_ok(const char *pw, size_t n)
{
    if (n < 1 || n > SRV_PW_MAX)
        return false;
    for (size_t i = 0; i < n; i++)
        if (pw[i] == '\n' || pw[i] == 0)
            return false;
    return true;
}

/* chpasswd reads "name:password" lines. */
static int set_password(const char *name, const char *pw, size_t n, char *out, size_t on)
{
    char line[SRV_PW_MAX + 80];
    int k = snprintf(line, sizeof(line), "%s:", name);
    memcpy(line + k, pw, n);
    line[k + n] = '\n';
    const char *argv[] = { "chpasswd", NULL };
    int rc = run_in(argv, out, on, line, (size_t)k + n + 1);
    explicit_bzero(line, sizeof(line));
    return rc;
}

static void done(int rc, const char *out, const char *ok_text)
{
    if (rc == 0)
        reply("ok", "%s", ok_text);
    else
        reply("err", "%s", out[0] ? out : tr("The program failed"));
}

/* How many bytes follow the line of an account request (0 for most); false when the line is not right (and nothing can be trusted after it). */
static bool account_len(const char *line, size_t *n)
{
    char verb[16], name[64];
    unsigned long long k = 0;
    *n = 0;
    if (strncmp(line, "account ", 8))
        return true;
    if (sscanf(line + 8, "%15s %63s %llu", verb, name, &k) >= 2 && (!strcmp(verb, "add") || !strcmp(verb, "passwd"))) {
        if (sscanf(line + 8, "%15s %63s %llu", verb, name, &k) != 3 || k > SRV_PW_MAX)
            return false;
        *n = (size_t)k;
    }
    return true;
}

static void account_cmd(const char *line, const char *data, size_t n)
{
    char buf[1024], *sv, out[2000];
    snprintf(buf, sizeof(buf), "%s", line + 8);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    if (!verb || !name || !srv_name_ok(name)) {
        reply("err", tr("Not something this program does"));
        return;
    }
    char f[7][160];
    unsigned gid;
    if (!strcmp(verb, "add")) {
        strtok_r(NULL, " ", &sv);                                       /* (the length of the password) */
        char *full = sv ? sv : "";
        while (*full == ' ')
            full++;
        if (!srv_gecos_ok(full) || (n && !password_ok(data, n))) {
            reply("err", tr("The name or the password is not one this program takes"));
            return;
        }
        if (db_find("/etc/passwd", name, f, 7) || db_find("/etc/group", name, f, 4)) {
            reply("err", tr("There is a person or a group called %s already"), name);
            return;
        }
        const char *argv[] = { "useradd", "-m", "-s", "/bin/bash", "-c", full, "--", name, NULL };
        int rc = run(argv, out, sizeof(out));
        if (rc == 0 && n && set_password(name, data, n, out, sizeof(out)) != 0) {
            char gone[400];
            const char *undo[] = { "userdel", "-r", name, NULL };
            run(undo, gone, sizeof(gone));
            reply("err", tr("The password was not accepted, nobody was added:\n%s"), out);
            return;
        }
        done(rc, out, "added");
    } else if (!strcmp(verb, "passwd")) {
        if (!person(name, NULL))
            return;
        if (!password_ok(data, n)) {
            reply("err", tr("That is not a password this program takes"));
            return;
        }
        done(set_password(name, data, n, out, sizeof(out)), out, "changed");
    } else if (!strcmp(verb, "del")) {
        char *home = strtok_r(NULL, " ", &sv);
        if (!home || (strcmp(home, "0") && strcmp(home, "1"))) {
            reply("err", tr("Not something this program does"));
            return;
        }
        if (!person(name, &gid))
            return;
        if (is_self(name)) {
            reply("err", tr("%s is the one who is logged in: nobody deletes themselves here"), name);
            return;
        }
        char ag[32], am[400];
        if (admin_group(ag, am, sizeof(am)) && member_of(am, name) && count_members(am) < 2) {
            reply("err", tr("%s is the last administrator"), name);
            return;
        }
        const char *argv[] = { "userdel", home[0] == '1' ? "-r" : "--", name, NULL };
        done(run(argv, out, sizeof(out)), out, "deleted");
    } else if (!strcmp(verb, "admin")) {
        char *on = strtok_r(NULL, " ", &sv);
        char ag[32], am[400];
        if (!on || (strcmp(on, "0") && strcmp(on, "1"))) {
            reply("err", tr("Not something this program does"));
            return;
        }
        if (!person(name, NULL))
            return;
        if (!admin_group(ag, am, sizeof(am))) {
            reply("err", tr("This machine has no sudo, admin or wheel group"));
            return;
        }
        if (on[0] == '0' && is_self(name)) {
            reply("err", tr("%s is the one who is logged in: take someone else out of the administrators"), name);
            return;
        }
        if (on[0] == '0' && member_of(am, name) && count_members(am) < 2) {
            reply("err", tr("%s is the last administrator"), name);
            return;
        }
        const char *argv[] = { "gpasswd", on[0] == '1' ? "-a" : "-d", name, ag, NULL };
        done(run(argv, out, sizeof(out)), out, on[0] == '1' ? tr("is an administrator") : tr("is no administrator"));
    } else {
        reply("err", tr("Not something this program does"));
    }
}

/* Samba's own passwords: `smbuser list` (the names that have one), `smbuser set NAME LEN` + the password (smbpasswd -a adds the name or changes
 * the password), `smbuser del NAME` (smbpasswd -x). Only people of this program's (as with `account`): a system account never gets one here. */
static bool smbuser_len(const char *line, size_t *n)
{
    char verb[16], name[64];
    unsigned long long k = 0;
    *n = 0;
    if (strncmp(line, "smbuser ", 8))
        return true;
    if (sscanf(line + 8, "%15s", verb) == 1 && !strcmp(verb, "set")) {
        if (sscanf(line + 8, "%15s %63s %llu", verb, name, &k) != 3 || k > SRV_PW_MAX)
            return false;
        *n = (size_t)k;
    }
    return true;
}

static void smbuser_cmd(const char *line, const char *data, size_t n)
{
    char buf[256], *sv, out[4000];
    snprintf(buf, sizeof(buf), "%.250s", line + 8);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    if (verb && !strcmp(verb, "list") && !name) {
        const char *argv[] = { "pdbedit", "-L", NULL };
        int rc = run(argv, out, sizeof(out));
        if (rc != 0) {
            reply("err", "%s", out[0] ? out : tr("pdbedit failed"));
            return;
        }
        char names[2000];
        size_t k = 0;
        for (const char *l = out; *l;) {                                /* "name:uid:Full name" lines: the names only */
            size_t len = strcspn(l, "\n"), nl = strcspn(l, ":");
            if (nl > len)
                nl = len;
            if (nl > 0 && nl < 64 && k + nl + 1 < sizeof(names)) {
                memcpy(names + k, l, nl);
                k += nl;
                names[k++] = '\n';
            }
            l += len + (l[len] ? 1 : 0);
        }
        reply_data("ok", names, k);
        return;
    }
    if (!verb || !name || !srv_name_ok(name) || (strcmp(verb, "set") && strcmp(verb, "del"))) {
        reply("err", tr("Not something this program does"));
        return;
    }
    if (!person(name, NULL))
        return;
    if (!strcmp(verb, "del")) {
        const char *argv[] = { "smbpasswd", "-x", name, NULL };
        done(run(argv, out, sizeof(out)), out, "removed");
        return;
    }
    if (!password_ok(data, n)) {
        reply("err", tr("That is not a password this program takes"));
        return;
    }
    char in[2 * SRV_PW_MAX + 4];                                        /* smbpasswd -s reads the password and the same once more */
    memcpy(in, data, n);
    in[n] = '\n';
    memcpy(in + n + 1, data, n);
    in[2 * n + 1] = '\n';
    const char *argv[] = { "smbpasswd", "-a", "-s", name, NULL };
    int rc = run_in(argv, out, sizeof(out), in, 2 * n + 2);
    explicit_bzero(in, sizeof(in));
    done(rc, out, "set");
}

/* Makes a folder and the ones above it (the places of srv_mount_dir_ok only, so nothing odd is made). */
static void make_dirs(const char *path)
{
    char full[PATH_MAX];
    snprintf(full, sizeof(full), "%s%s", g_root, path);
    for (char *c = full + strlen(g_root) + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(full, 0755);
            *c = '/';
        }
    mkdir(full, 0755);
}

/* Where a device is mounted (one target a line, "" when it is not). */
static void mounted_at(const char *dev, char *out, size_t n)
{
    const char *argv[] = { "findmnt", "-rn", "-o", "TARGET", "-S", dev, NULL };
    if (run(argv, out, n) != 0)
        out[0] = 0;
}

/* What a device holds that this program does not wipe quietly (a volume of LVM or RAID, an encrypted or a ZFS one, swap ...): the name of it, or NULL. */
static const char *keeps_type(const char *dev)
{
    static const char *const KEEP[] = { "LVM2_member", "linux_raid_member", "crypto_LUKS", "swap", "zfs_member", N_("BitLocker"), NULL };
    char out[4000];
    const char *probe[] = { "blkid", "-o", "value", "-s", "TYPE", dev, NULL };
    run(probe, out, sizeof(out));
    for (int i = 0; KEEP[i]; i++)
        if (strstr(out, KEEP[i]))
            return KEEP[i];
    return NULL;
}

/* Is something of a whole disk in use (the disk or one of its partitions mounted, swapped on, or held by another device, as LVM does)? The reason, or "". */
static void disk_busy(const char *disk, char *why, size_t n)
{
    char path[PATH_MAX], dev[64], at[1000];
    why[0] = 0;
    snprintf(path, sizeof(path), "%s/proc/swaps", g_root);
    size_t sn = 0;
    char *swaps = slurp(path, &sn);
    snprintf(path, sizeof(path), "%s/sys/block/%s", g_root, disk);
    DIR *d = opendir(path);
    for (struct dirent *e = d ? readdir(d) : NULL; d && e && !why[0]; e = readdir(d)) {
        char sub[PATH_MAX + 300];
        const char *name = e->d_name[0] == '.' ? NULL : e->d_name;
        if (!name)
            continue;
        snprintf(sub, sizeof(sub), "%s/sys/class/block/%.200s/partition", g_root, name);
        if (access(sub, F_OK) != 0)
            continue;
        snprintf(dev, sizeof(dev), "/dev/%.50s", name);
        mounted_at(dev, at, sizeof(at));
        if (at[0])
            snprintf(why, n, tr("%s is mounted (at %.*s): let go of everything on %s first"), name, (int)strcspn(at, "\n"), at, disk);
        else if (swaps && strstr(swaps, dev))
            snprintf(why, n, tr("%s is used as swap: turn that off first"), name);
        else {
            snprintf(sub, sizeof(sub), "%s/sys/class/block/%.200s/holders", g_root, name);
            DIR *h = opendir(sub);
            for (struct dirent *he = h ? readdir(h) : NULL; h && he; he = readdir(h))
                if (he->d_name[0] != '.')
                    snprintf(why, n, tr("%s is used by %.60s: this program leaves it alone"), name, he->d_name);
            if (h)
                closedir(h);
        }
    }
    if (d)
        closedir(d);
    if (!why[0]) {
        snprintf(dev, sizeof(dev), "/dev/%s", disk);
        mounted_at(dev, at, sizeof(at));
        if (at[0])
            snprintf(why, n, tr("%s is mounted (at %.*s)"), disk, (int)strcspn(at, "\n"), at);
        else if (swaps && strstr(swaps, dev))
            snprintf(why, n, tr("%s is used as swap"), disk);
    }
    free(swaps);
}

/* The whole disk a partition is on (the folder of /sys/block that has it), "" when there is none. */
static void disk_of(const char *part, char *disk, size_t n)
{
    char path[PATH_MAX];
    disk[0] = 0;
    snprintf(path, sizeof(path), "%s/sys/block", g_root);
    DIR *d = opendir(path);
    for (struct dirent *e = d ? readdir(d) : NULL; d && e && !disk[0]; e = readdir(d)) {
        if (e->d_name[0] == '.' || !srv_disk_name_ok(e->d_name))
            continue;
        snprintf(path, sizeof(path), "%s/sys/block/%.60s/%s", g_root, e->d_name, part);
        if (access(path, F_OK) == 0)
            snprintf(disk, n, "%.60s", e->d_name);
    }
    if (d)
        closedir(d);
}

/* `disk newtable DISK` - an empty GPT on a disk that has no partitions (and holds no file system or volume itself: nothing is wiped but an old, empty table);
 * `disk newpart DISK SIZE` - a new partition (type Linux) in the free space of a disk that has a table: SIZE is "max" or srv_part_size_ok (the first free
 * place, sfdisk --append); `disk delpart NAME` - takes one partition out of its table: it must not be mounted, swapped on, held by another device, or hold
 * what keeps_type lists. All three refuse when ANYTHING of the whole disk is in use (a mounted partition, swap, a volume on it): the kernel could not read
 * the new table back, and the disk that holds the system is never touched. The program asked for is sfdisk and nothing else. */
static void table_cmd(const char *line)
{
    char buf[256], *sv, out[4000], path[PATH_MAX], why[400], disk[64], dev[64];
    snprintf(buf, sizeof(buf), "%.250s", line + 5);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv), *size = strtok_r(NULL, " ", &sv);
    bool newtable = !strcmp(verb, "newtable"), newpart = !strcmp(verb, "newpart");
    if (!name || !srv_disk_name_ok(name) || (newpart != (size != NULL)) || strtok_r(NULL, " ", &sv) || (newpart && !srv_part_size_ok(size))) {
        reply("err", tr("Not something this program does"));
        return;
    }
    int number = 0;
    if (newtable || newpart) {
        snprintf(disk, sizeof(disk), "%s", name);
        snprintf(path, sizeof(path), "%s/sys/block/%s", g_root, disk);
        if (access(path, F_OK) != 0) {
            reply("err", tr("There is no disk called %s"), disk);
            return;
        }
        snprintf(path, sizeof(path), "%s/sys/class/block/%s/partition", g_root, disk);
        if (access(path, F_OK) == 0) {
            reply("err", tr("%s is a partition: this works on whole disks"), disk);
            return;
        }
    } else {
        snprintf(path, sizeof(path), "%s/sys/class/block/%s/partition", g_root, name);
        size_t pn = 0;
        char *num = slurp(path, &pn);
        number = num ? atoi(num) : 0;
        free(num);
        disk_of(name, disk, sizeof(disk));
        if (number < 1 || !disk[0]) {
            reply("err", tr("%s is not a partition: this program takes partitions out of a table only"), name);
            return;
        }
    }
    disk_busy(disk, why, sizeof(why));
    if (why[0]) {
        reply("err", "%s", why);
        return;
    }
    snprintf(dev, sizeof(dev), "/dev/%s", disk);
    if (!newtable && !newpart) {                                        /* delpart: what the partition holds */
        char pdev[64];
        snprintf(pdev, sizeof(pdev), "/dev/%s", name);
        const char *k = keeps_type(pdev);
        if (k) {
            reply("err", tr("%s holds %s: this program leaves it alone"), name, k);
            return;
        }
        char num[16];
        snprintf(num, sizeof(num), "%d", number);
        const char *argv[] = { "sfdisk", "--delete", dev, num, NULL };
        int rc = run(argv, out, sizeof(out));
        if (rc == 127 || rc == -1)
            reply("err", tr("sfdisk is not installed here"));
        else
            done(rc, out, tr("taken out of the table"));
        return;
    }
    if (newtable) {
        snprintf(path, sizeof(path), "%s/sys/block/%s", g_root, disk);
        DIR *d = opendir(path);
        for (struct dirent *e = d ? readdir(d) : NULL; d && e; e = readdir(d)) {
            char sub[PATH_MAX + 300];
            snprintf(sub, sizeof(sub), "%s/sys/class/block/%.200s/partition", g_root, e->d_name);
            if (e->d_name[0] != '.' && access(sub, F_OK) == 0) {
                closedir(d);
                reply("err", tr("%s has partitions: take them out of the table first"), disk);
                return;
            }
        }
        if (d)
            closedir(d);
        const char *k = keeps_type(dev);
        const char *probe[] = { "blkid", "-o", "value", "-s", "TYPE", dev, NULL };
        bool has_fs = run(probe, out, sizeof(out)) == 0 && out[0] && out[0] != '\n';     /* (blkid says nothing and fails for a disk with no signature) */
        if (k || has_fs) {
            reply("err", tr("%s holds %s itself: this program leaves it alone"), disk, k ? k : tr("a file system"));
            return;
        }
        const char *argv[] = { "sfdisk", dev, NULL };
        int rc = run_in(argv, out, sizeof(out), "label: gpt\n", 11);
        if (rc == 127 || rc == -1)
            reply("err", tr("sfdisk is not installed here"));
        else
            done(rc, out, tr("a new table is on it"));
        return;
    }
    const char *dump[] = { "sfdisk", "-d", dev, NULL };                 /* newpart: there must be a table to put it in */
    int rc = run(dump, out, sizeof(out));
    if (rc == 127 || rc == -1) {
        reply("err", tr("sfdisk is not installed here"));
        return;
    }
    if (rc != 0 || !strstr(out, "label:")) {
        reply("err", tr("%s has no partition table: make a new table first"), disk);
        return;
    }
    char script[40];
    int sl = snprintf(script, sizeof(script), ",%s%s\n", strcmp(size, "max") ? " " : "", strcmp(size, "max") ? size : "");
    const char *argv[] = { "sfdisk", "--append", dev, NULL };
    rc = run_in(argv, out, sizeof(out), script, (size_t)sl);
    done(rc, out, tr("a new partition is there"));
}

/* `disk format NAME FS [LABEL]` - a NEW file system (ext4, xfs or vfat) on a PARTITION: everything on it is gone. Refused: a device that is not a partition, one
 * that is mounted anywhere or used as swap, one that holds something this program does not wipe quietly (a volume of LVM or RAID, an encrypted or a
 * ZFS one, swap). The label is of letters, digits, _ and - (16 at most). The program asked for is mkfs.FS and nothing else. */
static void format_cmd(const char *line)
{
    char buf[256], *sv, out[4000], dev[48], path[PATH_MAX];
    snprintf(buf, sizeof(buf), "%.250s", line + 5);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv), *fs = strtok_r(NULL, " ", &sv), *label = strtok_r(NULL, " ", &sv);
    (void)verb;
    if (!name || !fs || !srv_disk_name_ok(name) || strtok_r(NULL, " ", &sv) || (strcmp(fs, "ext4") && strcmp(fs, "xfs") && strcmp(fs, "vfat"))) {
        reply("err", tr("Not something this program does"));
        return;
    }
    if (label) {
        size_t l = strlen(label);
        bool ok = l > 0 && l <= 16;
        for (const char *c = label; ok && *c; c++)
            ok = isalnum((unsigned char)*c) || *c == '_' || *c == '-';
        if (!ok) {
            reply("err", tr("A label: letters, digits, _ and -, 16 at most"));
            return;
        }
    }
    snprintf(path, sizeof(path), "%s/sys/class/block/%s/partition", g_root, name);
    if (access(path, F_OK) != 0) {
        reply("err", tr("%s is not a partition: this program formats partitions only"), name);
        return;
    }
    snprintf(dev, sizeof(dev), "/dev/%s", name);
    char at[1000];
    mounted_at(dev, at, sizeof(at));
    if (at[0]) {
        reply("err", tr("%s is mounted (at %.*s): let go of it first"), name, (int)strcspn(at, "\n"), at);
        return;
    }
    snprintf(path, sizeof(path), "%s/proc/swaps", g_root);
    size_t sn = 0;
    char *swaps = slurp(path, &sn);
    bool swapping = swaps && strstr(swaps, dev);
    free(swaps);
    if (swapping) {
        reply("err", tr("%s is used as swap: turn that off first"), name);
        return;
    }
    const char *keep = keeps_type(dev);
    if (keep) {
        reply("err", tr("%s holds %s: this program leaves it alone"), name, keep);
        return;
    }
    char mk[24];
    snprintf(mk, sizeof(mk), "mkfs.%s", fs);
    const char *argv[8];
    int n = 0;
    argv[n++] = mk;
    if (!strcmp(fs, "ext4")) {
        argv[n++] = "-F";
        argv[n++] = "-q";
        if (label) {
            argv[n++] = "-L";
            argv[n++] = label;
        }
    } else if (!strcmp(fs, "xfs")) {
        argv[n++] = "-f";
        if (label) {
            argv[n++] = "-L";
            argv[n++] = label;
        }
    } else if (label) {
        argv[n++] = "-n";
        argv[n++] = label;
    }
    argv[n++] = dev;
    argv[n] = NULL;
    int rc = run(argv, out, sizeof(out));
    if (rc == 127 || rc == -1)
        reply("err", tr("%s is not installed here"), mk);
    else
        done(rc, out, "formatted");
}

/* `disk smart NAME` - what smartctl says about a whole disk (health, attributes, identity); smartctl's exit status is a bit mask that is not 0 for a disk with
 * an old error, so the text decides. Reading only.
 * `disk selftest NAME` - starts a SHORT self test (smartctl -t short) of a whole disk; the result is read with `disk smart` (its log).
 * `disk mount NAME DIR` / `disk umount NAME` - a partition (or a disk with a file system on it) is mounted at a place of srv_mount_dir_ok, or let go. What holds
 * the system (srv_mount_protected) is never let go, nor is a device that is mounted in several places. */
static void disk_cmd(const char *line)
{
    char buf[256], *sv, out[16000], dev[48], path[PATH_MAX];
    snprintf(buf, sizeof(buf), "%.250s", line + 5);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv), *dir = strtok_r(NULL, " ", &sv);
    bool mount = verb && !strcmp(verb, "mount"), umount = verb && !strcmp(verb, "umount"), smart = verb && !strcmp(verb, "smart");
    bool selftest = verb && !strcmp(verb, "selftest");
    if (verb && !strcmp(verb, "format")) {
        format_cmd(line);
        return;
    }
    if (verb && (!strcmp(verb, "newtable") || !strcmp(verb, "newpart") || !strcmp(verb, "delpart"))) {
        table_cmd(line);
        return;
    }
    if (!name || !srv_disk_name_ok(name) || !(smart || selftest || mount || umount) || (mount != (dir != NULL)) || strtok_r(NULL, " ", &sv)) {
        reply("err", tr("Not something this program does"));
        return;
    }
    snprintf(path, sizeof(path), "%s/sys/%s/%s", g_root, smart || selftest ? "block" : "class/block", name);        /* smart: a whole disk, not a partition */
    if (access(path, F_OK) != 0) {
        reply("err", tr("There is no %s called %s"), smart || selftest ? "disk" : "device", name);
        return;
    }
    snprintf(dev, sizeof(dev), "/dev/%s", name);
    if (smart) {
        const char *argv[] = { "smartctl", "-H", "-A", "-i", "-l", "selftest", dev, NULL };
        int rc = run(argv, out, sizeof(out));
        if (strstr(out, "SMART") || strstr(out, "Model") || strstr(out, "Device"))
            reply_data("ok", out, strlen(out));
        else if (rc == 127 || !out[0])
            reply("err", tr("smartctl is not installed here (the package smartmontools)"));
        else
            reply_data("err", out, strlen(out));
        return;
    }
    if (selftest) {                                                     /* a short self test runs inside the disk, a minute or two, and the disk stays usable */
        const char *argv[] = { "smartctl", "-t", "short", dev, NULL };
        int rc = run(argv, out, sizeof(out));
        const char *w = strstr(out, "Please wait ");
        if (rc == 0 && strstr(out, "begun"))
            reply("ok", "started%s%.*s", w ? ", about " : "", w ? (int)strcspn(w + 12, "\n") : 0, w ? w + 12 : "");
        else if (rc == 127 || !out[0])
            reply("err", tr("smartctl is not installed here (the package smartmontools)"));
        else
            reply("err", "%.1500s", out);
        return;
    }
    char at[1000];
    mounted_at(dev, at, sizeof(at));
    if (mount) {
        if (!srv_mount_dir_ok(dir)) {
            reply("err", tr("%s is not a place this program mounts at (below /mnt, /media, /srv, /disks or /data)"), dir);
            return;
        }
        if (at[0]) {
            reply("err", tr("%s is mounted already (at %.*s)"), name, (int)strcspn(at, "\n"), at);
            return;
        }
        char other[400];
        const char *probe[] = { "findmnt", "-rn", "-o", "SOURCE", "-M", dir, NULL };
        if (run(probe, other, sizeof(other)) == 0 && other[0]) {
            reply("err", tr("Something is mounted at %s already"), dir);
            return;
        }
        snprintf(path, sizeof(path), "%s%s", g_root, dir);
        struct stat lst;
        if (lstat(path, &lst) == 0 && !S_ISDIR(lst.st_mode)) {
            reply("err", tr("%s is not a folder"), dir);
            return;
        }
        make_dirs(dir);
        const char *argv[] = { "mount", dev, dir, NULL };
        done(run(argv, out, sizeof(out)), out, "mounted");
        return;
    }
    if (!at[0]) {
        reply("err", tr("%s is not mounted"), name);
        return;
    }
    int n = 0;
    for (const char *l = at; *l; l += strcspn(l, "\n") + (l[strcspn(l, "\n")] ? 1 : 0)) {
        char target[200];
        snprintf(target, sizeof(target), "%.*s", (int)strcspn(l, "\n"), l);
        if (!target[0])
            break;
        n++;
        if (srv_mount_protected(target)) {
            reply("err", tr("%s holds the system (%s): this program leaves it alone"), name, target);
            return;
        }
    }
    if (n > 1) {
        reply("err", tr("%s is mounted in %d places: this program leaves it alone"), name, n);
        return;
    }
    const char *argv[] = { "umount", dev, NULL };
    done(run(argv, out, sizeof(out)), out, "unmounted");
}

/* `ctr list` - the containers of Docker and of LXD, each section the program's own output ("@@docker", "@@lxd"; a program that is not there or does not
 * answer gives one line "!why"); reading only.
 * `ctr start|stop|restart ENGINE NAME` - one container (or VM) of Docker or LXD; `ctr logs ENGINE NAME` - its newest lines of log (reading);
 * `ctr rm ENGINE NAME` - takes one that is NOT running away (the program refuses a running one: there is no --force; Docker's volumes stay).
 * `ctr list` also answers with Docker's images and volumes (sections @@images and @@volumes); `ctr rmi ID` / `ctr rmv NAME` - one image / one volume (never forced: Docker refuses what a container uses).
 * Nothing else of those programs is reachable from here: no run, no exec, no pull, no build, no prune. */
static void ctr_cmd(const char *line)
{
    char buf[256], *sv, out[60000];
    snprintf(buf, sizeof(buf), "%.250s", line + 4);
    char *verb = strtok_r(buf, " ", &sv), *engine = strtok_r(NULL, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    if (verb && !strcmp(verb, "list") && !engine) {                     /* four sections: Docker's containers, LXD's, Docker's images and volumes (ONE answer: the window is not kept busy twice) */
        static char all[4 * 30000 + 400];
        size_t at = 0;
        bool docker_ok = true;
        for (int e = 0; e < 4; e++) {
            static const char *const HEAD[] = { "docker", "lxd", "images", "volumes" };
            const char *prog[][8] = { { "docker", "ps", "-a", "--no-trunc", "--format", "{{json .}}", NULL }, { "lxc", "list", "--format", "json", NULL },
                                      { "docker", "images", "--format", "{{json .}}", NULL }, { "docker", "volume", "ls", "--format", "{{json .}}", NULL } };
            at += (size_t)snprintf(all + at, sizeof(all) - at, "@@%s\n", HEAD[e]);
            int rc = e >= 2 && !docker_ok ? -2 : run(prog[e], out, 30000);
            if (e == 0)
                docker_ok = rc == 0;
            if (rc == 0) {
                at += (size_t)snprintf(all + at, sizeof(all) - at, "%s\n", out);
            } else {
                for (char *p = out; *p; p++)
                    if (*p == '\n')
                        *p = ' ';
                at += (size_t)snprintf(all + at, sizeof(all) - at, "!%.200s\n", rc == -2 ? tr("Docker did not answer") : rc == 127 || rc == -1 ? tr("not installed here") : out[0] ? out : tr("it did not answer"));
            }
        }
        reply_data("ok", all, at < sizeof(all) ? at : sizeof(all) - 1);
        return;
    }
    if (verb && (!strcmp(verb, "rmi") || !strcmp(verb, "rmv")) && engine && !name) {      /* one image (by its id) or one volume, never forced: Docker itself refuses what is in use */
        bool image = !strcmp(verb, "rmi");
        if (image ? !srv_ctr_id_ok(engine) : !srv_ctr_volume_ok(engine)) {
            reply("err", tr("Not something this program does"));
            return;
        }
        const char *ri[] = { "docker", "rmi", engine, NULL }, *rv[] = { "docker", "volume", "rm", engine, NULL };
        done(run(image ? ri : rv, out, sizeof(out)), out, "removed");
        return;
    }
    bool ok = verb && (!strcmp(verb, "start") || !strcmp(verb, "stop") || !strcmp(verb, "restart") || !strcmp(verb, "rm") || !strcmp(verb, "logs"));
    if (!ok || !engine || !name || strtok_r(NULL, " ", &sv) || !srv_ctr_engine_ok(engine) || !srv_ctr_name_ok(name)) {
        reply("err", tr("Not something this program does"));
        return;
    }
    bool docker = !strcmp(engine, "docker");
    if (!strcmp(verb, "logs")) {                                        /* the newest lines of what it said (Docker: its output; LXD: the log of its last start) */
        const char *dl[] = { "docker", "logs", "--tail", "60", name, NULL }, *ll[] = { "lxc", "info", name, "--show-log", NULL };
        int rc = run(docker ? dl : ll, out, sizeof(out));
        if (rc == 0)
            reply_data("ok", out, strlen(out));
        else
            reply("err", "%.1500s", out[0] ? out : tr("It did not answer"));
        return;
    }
    if (!strcmp(verb, "rm")) {                                          /* only one that is not running: no --force, so the program itself refuses a running one */
        const char *dr[] = { "docker", "rm", name, NULL }, *lr[] = { "lxc", "delete", name, NULL };
        done(run(docker ? dr : lr, out, sizeof(out)), out, "removed");
        return;
    }
    const char *argv[] = { docker ? "docker" : "lxc", verb, name, NULL };
    const char *past = !strcmp(verb, "start") ? "started" : !strcmp(verb, "stop") ? "stopped" : "restarted";
    done(run(argv, out, sizeof(out)), out, past);
}

/* `crontab list` - the crontabs of the people (/var/spool/cron/crontabs/USER: only root reads them), as sections "@@USER" and the text of each;
 * `crontab add USER WHEN COMMAND` - puts one job at the end of a person's crontab (WHEN: five fields or @word, srv_cron_when_ok; COMMAND: srv_cron_cmd_ok; the
 * person must be in /etc/passwd); what the crontab becomes goes to `crontab -u USER -` (4000 bytes at most);
 * `crontab del USER LINENO HASH` - takes one line away: LINENO is the line the window saw and HASH (srv_cron_hash) the text it saw there, and when the
 * line is not that any more (the file changed) nothing happens. What is left is given to `crontab -u USER -`, which checks it and puts it where cron reads it. */
#define CRON_SPOOL "/var/spool/cron/crontabs"
static void crontab_cmd(const char *line)
{
    char path[PATH_MAX];
    if (!strcmp(line, "crontab list")) {
        static char all[60000];
        size_t at = 0;
        snprintf(path, sizeof(path), "%s" CRON_SPOOL, g_root);
        DIR *d = opendir(path);
        char names[64][32];
        int nn = 0;
        for (struct dirent *e = d ? readdir(d) : NULL; e && nn < 64; e = readdir(d))
            if (srv_cron_user_ok(e->d_name) && e->d_name[0] != '.')
                snprintf(names[nn++], sizeof(names[0]), "%.31s", e->d_name);
        if (d)
            closedir(d);
        for (int i = 0; i < nn; i++)
            for (int j = i + 1; j < nn; j++)
                if (strcmp(names[j], names[i]) < 0) {
                    char t[32];
                    memcpy(t, names[i], sizeof(t));
                    memcpy(names[i], names[j], sizeof(t));
                    memcpy(names[j], t, sizeof(t));
                }
        for (int i = 0; i < nn; i++) {
            snprintf(path, sizeof(path), "%s" CRON_SPOOL "/%s", g_root, names[i]);
            size_t n = 0;
            char *t = slurp(path, &n);
            if (!t)
                continue;
            if (n > 8000)
                n = 8000;
            if (at + n + 64 < sizeof(all)) {
                at += (size_t)snprintf(all + at, sizeof(all) - at, "@@%s\n", names[i]);
                memcpy(all + at, t, n);
                at += n;
                if (!n || all[at - 1] != '\n')
                    all[at++] = '\n';
            }
            free(t);
        }
        reply_data("ok", all, at);
        return;
    }
    if (!strncmp(line, "crontab add ", 12)) {
        char user[40], when[64], *sv, copy[64];
        snprintf(copy, sizeof(copy), "%.60s", line + 12);
        char *u = strtok_r(copy, " ", &sv);
        const char *rest = u ? line + 12 + strlen(u) : "";
        while (*rest == ' ')
            rest++;
        size_t wl = 0;
        if (*rest == '@') {                                             /* @daily echo hi */
            wl = strcspn(rest, " ");
        } else {                                                        /* five fields, then the command */
            const char *p = rest;
            for (int f = 0; f < 5 && *p; f++) {
                p += strcspn(p, " ");
                if (f < 4)
                    while (*p == ' ')
                        p++;
            }
            wl = (size_t)(p - rest);
        }
        const char *cmd = rest + wl;
        while (*cmd == ' ')
            cmd++;
        snprintf(when, sizeof(when), "%.*s", (int)(wl < sizeof(when) - 1 ? wl : sizeof(when) - 1), rest);
        snprintf(user, sizeof(user), "%s", u ? u : "");
        if (!u || !srv_cron_user_ok(user) || wl >= sizeof(when) || !srv_cron_when_ok(when) || !srv_cron_cmd_ok(cmd)) {
            reply("err", tr("Not something this program does"));
            return;
        }
        char pw[PATH_MAX];
        snprintf(pw, sizeof(pw), "%s/etc/passwd", g_root);
        size_t pn = 0;
        char *passwd = slurp(pw, &pn);
        bool known = false;
        size_t ul = strlen(user);
        for (const char *l = passwd; l && *l;) {
            if (!strncmp(l, user, ul) && l[ul] == ':')
                known = true;
            l += strcspn(l, "\n") + (l[strcspn(l, "\n")] ? 1 : 0);
        }
        free(passwd);
        if (!known) {
            reply("err", tr("There is no person called %s"), user);
            return;
        }
        snprintf(path, sizeof(path), "%s" CRON_SPOOL "/%s", g_root, user);
        size_t n = 0;
        char *t = slurp(path, &n);                                      /* (none yet: this one is the first line) */
        static char all[4200];
        if (n + strlen(when) + strlen(cmd) + 4 > 4000) {
            free(t);
            reply("err", tr("That crontab is too long for this program to rewrite: edit it by hand"));
            return;
        }
        size_t at = 0;
        if (t && n) {
            memcpy(all, t, n);
            at = n;
            if (all[at - 1] != '\n')
                all[at++] = '\n';
        }
        free(t);
        at += (size_t)snprintf(all + at, sizeof(all) - at, "%s %s\n", when, cmd);
        char out[600];
        const char *argv[] = { "crontab", "-u", user, "-", NULL };
        done(run_in(argv, out, sizeof(out), all, at), out, "added");
        return;
    }
    char user[40], extra[8];
    int lineno;
    unsigned hash;
    if (sscanf(line, "crontab del %31s %d %x %7s", user, &lineno, &hash, extra) != 3 || !srv_cron_user_ok(user) || lineno < 1) {
        reply("err", tr("Not something this program does"));
        return;
    }
    snprintf(path, sizeof(path), "%s" CRON_SPOOL "/%s", g_root, user);
    size_t n = 0;
    char *t = slurp(path, &n);
    if (!t) {
        reply("err", tr("%s has no crontab"), user);
        return;
    }
    static char keep[4200];
    size_t kn = 0;
    bool found = false;
    int no = 0;
    for (size_t pos = 0; pos < n;) {
        size_t len = 0;
        while (pos + len < n && t[pos + len] != '\n')
            len++;
        size_t used = len + (pos + len < n ? 1 : 0);
        if (++no == lineno) {
            char one[420], probe[480];
            snprintf(one, sizeof(one), "%.*s", (int)(len < 400 ? len : 400), t + pos);
            struct srv_cron c[1];
            snprintf(probe, sizeof(probe), "@@%s\n%s\n", user, one);
            found = srv_cron_hash(t + pos, len) == hash && srv_cron_parse_spool(probe, c, 1) == 1;
        } else {
            if (kn + used + 1 >= sizeof(keep)) {
                free(t);
                reply("err", tr("That crontab is too long for this program to rewrite: edit it by hand"));
                return;
            }
            memcpy(keep + kn, t + pos, len);
            kn += len;
            keep[kn++] = '\n';
        }
        pos += used;
    }
    free(t);
    if (!found) {
        reply("err", tr("That line is not there any more (the crontab changed): look again"));
        return;
    }
    char out[600];
    const char *argv[] = { "crontab", "-u", user, "-", NULL };
    done(run_in(argv, out, sizeof(out), keep, kn), out, "removed");
}

/* `backup run NAME` - starts, in the background, the backup that the file /etc/cron.d/mellagui-backup-NAME describes (the result is a line of its log);
 * `backup del NAME` - takes that file away (the copies it made stay). Both take the fields from the file's first line, check them again, and build the
 * command with srv_backup_command: what is written below that line is never run from here. */
static void backup_cmd(const char *line)
{
    char buf[120], *sv, path[PATH_MAX];
    snprintf(buf, sizeof(buf), "%.110s", line + 7);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    if (!verb || !name || strtok_r(NULL, " ", &sv) || !srv_backup_name_ok(name) || (strcmp(verb, "run") && strcmp(verb, "del"))) {
        reply("err", tr("Not something this program does"));
        return;
    }
    snprintf(path, sizeof(path), "%s" SRV_BACKUP_FILE_FMT, g_root, name);
    size_t n = 0;
    char *text = slurp(path, &n);
    struct srv_backup b;
    bool ok = text && srv_backup_parse(text, n, &b) && !strcmp(b.name, name);
    free(text);
    if (!ok) {
        reply("err", tr("There is no backup called %s (or its file is not one this program made)"), name);
        return;
    }
    if (!strcmp(verb, "del")) {
        if (unlink(path) != 0)
            reply("err", "%s: %s", path, strerror(errno));
        else
            reply("ok", "removed");
        return;
    }
    snprintf(path, sizeof(path), "%s%s", g_root, b.src);
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) {
        reply("err", tr("%s is not a folder (any more)"), b.src);
        return;
    }
    char cmd[1200], wrapped[1300], out[2000];
    srv_backup_command(&b, false, cmd, sizeof(cmd));
    snprintf(wrapped, sizeof(wrapped), "( %s ) >/dev/null 2>&1 &", cmd);
    const char *argv[] = { "sh", "-c", wrapped, NULL };
    done(run(argv, out, sizeof(out)), out, "started");
}

/* `mail list` - Postfix's queue (postqueue -j: reading); `mail flush` - try to send what waits now (postqueue -f); `mail del ID` - take one letter out of the
 * queue for good (postsuper -d ID: the id must be of letters and digits, and it is ONE letter: never "ALL"). */
static void mail_cmd(const char *line)
{
    char buf[200], *sv, out[60000];
    snprintf(buf, sizeof(buf), "%.190s", line + 5);
    char *verb = strtok_r(buf, " ", &sv), *id = strtok_r(NULL, " ", &sv);
    if (verb && !strcmp(verb, "list") && !id) {
        const char *argv[] = { "postqueue", "-j", NULL };
        int rc = run(argv, out, 30000);
        if (rc == 0 || (rc == 1 && strstr(out, "queue is empty")))
            reply_data("ok", rc == 0 ? out : "", rc == 0 ? strlen(out) : 0);
        else
            reply("err", "%.1500s", rc == 127 || rc == -1 ? tr("postqueue is not installed here (Postfix)") : out[0] ? out : tr("postqueue did not answer"));
        return;
    }
    if (verb && !strcmp(verb, "flush") && !id) {
        const char *argv[] = { "postqueue", "-f", NULL };
        done(run(argv, out, sizeof(out)), out, tr("The queue is being sent"));
        return;
    }
    if (verb && !strcmp(verb, "del") && id && !strtok_r(NULL, " ", &sv) && srv_mail_id_ok(id) && strcmp(id, "ALL")) {
        const char *argv[] = { "postsuper", "-d", id, NULL };
        int rc = run(argv, out, sizeof(out));
        if (rc == 0 && strstr(out, "removed"))
            reply("ok", "removed");
        else
            reply("err", "%.1500s", out[0] ? out : tr("That letter is not in the queue"));
        return;
    }
    reply("err", tr("Not something this program does"));
}

static void group_cmd(const char *line)
{
    char buf[1024], *sv, out[2000];
    snprintf(buf, sizeof(buf), "%s", line + 6);
    char *verb = strtok_r(buf, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    char f[7][160];
    if (!verb || !name || !srv_name_ok(name)) {
        reply("err", tr("Not something this program does"));
        return;
    }
    if (!strcmp(verb, "add")) {
        if (db_find("/etc/group", name, f, 4) || db_find("/etc/passwd", name, f, 7)) {
            reply("err", tr("There is a group or a person called %s already"), name);
            return;
        }
        const char *argv[] = { "groupadd", "--", name, NULL };
        done(run(argv, out, sizeof(out)), out, "added");
        return;
    }
    if (!db_find("/etc/group", name, f, 4)) {
        reply("err", tr("There is no group called %s"), name);
        return;
    }
    unsigned long g = strtoul(f[2], NULL, 10);
    bool own = g >= SRV_UID_MIN && g <= SRV_UID_MAX;
    if (!strcmp(verb, "del")) {
        if (!own) {
            reply("err", tr("%s belongs to the system: this program leaves it alone"), name);
            return;
        }
        const char *argv[] = { "groupdel", "--", name, NULL };
        done(run(argv, out, sizeof(out)), out, "deleted");
    } else if (!strcmp(verb, "member")) {
        char *who = strtok_r(NULL, " ", &sv), *on = strtok_r(NULL, " ", &sv);
        bool listed = own;
        for (size_t i = 0; i < sizeof(SRV_GROUPS) / sizeof(SRV_GROUPS[0]); i++)
            listed |= !strcmp(SRV_GROUPS[i], name);
        unsigned pg;
        if (!who || !srv_name_ok(who) || !on || (strcmp(on, "0") && strcmp(on, "1"))) {
            reply("err", tr("Not something this program does"));
            return;
        }
        if (!person(who, &pg))
            return;
        if (!listed) {
            reply("err", tr("%s belongs to the system: this program leaves its members alone"), name);
            return;
        }
        if (pg == g) {
            reply("err", tr("%s's own group: the group stays with the person"), who);
            return;
        }
        char ag[32], am[400];
        if (on[0] == '0' && admin_group(ag, am, sizeof(am)) && !strcmp(ag, name) && member_of(am, who) && (is_self(who) || count_members(am) < 2)) {
            reply("err", is_self(who) ? tr("%s is the one who is logged in: take someone else out of the administrators")
                                      : tr("%s is the last administrator"), who);
            return;
        }
        const char *argv[] = { "gpasswd", on[0] == '1' ? "-a" : "-d", who, name, NULL };
        done(run(argv, out, sizeof(out)), out, on[0] == '1' ? tr("is a member") : tr("is no member"));
    } else {
        reply("err", tr("Not something this program does"));
    }
}

/* ---- Apache: sites and modules on and off ------------------------------------------------------------------------------------- */

static bool apache_name_ok(const char *n)
{
    size_t l = strlen(n);
    if (!l || l > 80 || n[0] == '-' || n[0] == '.')
        return false;
    for (const char *c = n; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_' || *c == '-'))
            return false;
    return !strstr(n, "..");
}

/* apache site|mod enable|disable NAME: a2ensite and friends, then the check (`apache2ctl configtest`) and a reload; when either says no, it is put back. */
static void apache_cmd(const char *line)
{
    char buf[256], *sv, out[3000];
    snprintf(buf, sizeof(buf), "%.255s", line + 7);
    char *kind = strtok_r(buf, " ", &sv), *verb = strtok_r(NULL, " ", &sv), *name = strtok_r(NULL, " ", &sv);
    bool site = kind && !strcmp(kind, "site");
    if (!kind || (!site && strcmp(kind, "mod")) || !verb || (strcmp(verb, "enable") && strcmp(verb, "disable")) || !name || strtok_r(NULL, " ", &sv) ||
        !apache_name_ok(name)) {
        reply("err", tr("Not something this program does"));
        return;
    }
    if (!site && !strncmp(name, "mpm_", 4)) {
        reply("err", tr("The multi-processing module is changed by hand: this program leaves it alone"));
        return;
    }
    char file[PATH_MAX];
    snprintf(file, sizeof(file), "%s/etc/apache2/%s/%s.%s", g_root, site ? "sites-available" : "mods-available", name, site ? "conf" : "load");
    struct stat st;
    if (stat(file, &st) < 0 || !S_ISREG(st.st_mode)) {
        reply("err", tr("There is no %s called %s"), site ? "site" : "module", name);
        return;
    }
    bool on = !strcmp(verb, "enable");
    const char *prog[2] = { site ? "a2dissite" : "a2dismod", site ? "a2ensite" : "a2enmod" };
    const char *argv[] = { prog[on], "-q", name, NULL };
    if (run(argv, out, sizeof(out)) != 0) {
        reply("err", "%s", out[0] ? out : tr("It failed"));
        return;
    }
    char again[1000];
    const char *test[] = { "apache2ctl", "configtest", NULL };
    const char *reload[] = { "systemctl", "try-reload-or-restart", "apache2.service", NULL };
    if (run(test, out, sizeof(out)) != 0 || run(reload, again, sizeof(again)) != 0) {
        const char *back[] = { prog[!on], "-q", name, NULL };
        char tmp[1000];
        run(back, tmp, sizeof(tmp));
        run(reload, tmp, sizeof(tmp));
        reply("err", tr("Apache would not take it, it is as it was:\n%s"), out[0] && strstr(out, "Syntax") ? out : again[0] ? again : out);
        return;
    }
    reply("ok", "done");
}

/* ---- the firewall (ufw) --------------------------------------------------------------------------------------------------- */

/* What the firewall was, as three files: a change that is not confirmed puts them back and loads them (ufw has no undo of its own). */
static void ufw_snapshot(void)
{
    for (int i = 0; i < 3; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s%s", g_root, UFW_PATHS[i]);
        free(g_wait.snap[i]);
        g_wait.snap[i] = slurp(full, &g_wait.snaplen[i]);
    }
}

static void ufw_restore(void)
{
    char out[1000];
    for (int i = 0; i < 3; i++) {
        char full[PATH_MAX];
        snprintf(full, sizeof(full), "%s%s", g_root, UFW_PATHS[i]);
        if (g_wait.snap[i])
            put_file(full, g_wait.snap[i], g_wait.snaplen[i]);
        else
            unlink(full);
    }
    bool was_on = false;
    if (g_wait.snap[2]) {
        g_wait.snap[2][g_wait.snaplen[2]] = 0;                          /* (slurp leaves room for it) */
        was_on = strstr(g_wait.snap[2], "ENABLED=yes") != NULL;
    }
    const char *argv[] = { "ufw", "--force", was_on ? "enable" : "disable", NULL };
    run(argv, out, sizeof(out));
}

/* Runs a firewall change: `guard` makes it wait for the window's word (the old rules come back otherwise). */
static void ufw_change(const char *const *argv, bool guard, const char *ok_text)
{
    char out[3000];
    if (g_wait.on) {
        reply("err", tr("Another change waits to be confirmed first"));
        return;
    }
    if (guard)
        ufw_snapshot();
    int rc = run(argv, out, sizeof(out));
    if (rc != 0) {
        for (int i = 0; i < 3; i++) {
            free(g_wait.snap[i]);
            g_wait.snap[i] = NULL;
        }
        reply("err", "%s", out[0] ? out : tr("ufw failed"));
        return;
    }
    if (!guard) {
        reply("ok", "%s", ok_text);
        return;
    }
    g_wait.on = g_wait.ufw = true;
    snprintf(g_wait.path, sizeof(g_wait.path), tr("the firewall"));
    g_wait.until = lm_mono_ms() + g_guard_s * 1000LL;
    reply("guard", "%d", g_guard_s);
}

static bool ufw_numbered(struct srv_ufw *u, char *out, size_t n)
{
    const char *argv[] = { "ufw", "status", "numbered", NULL };
    if (run(argv, out, n) != 0)
        return false;
    srv_ufw_parse(out, u);
    return true;
}

/* ufw status | enable | disable | add VERB PROTO PORT FROM | del VERB PROTO PORT FROM | rm N TO|ACTION|FROM | default POLICY DIR */
static void ufw_cmd(const char *line)
{
    char buf[512], *sv, out[16384];
    snprintf(buf, sizeof(buf), "%s", line + 4);
    char *sub = strtok_r(buf, " ", &sv);
    if (!sub) {
        reply("err", tr("Not something this program does"));
        return;
    }
    if (!strcmp(sub, "status")) {
        const char *argv[] = { "ufw", "status", "numbered", NULL };
        int rc = run(argv, out, sizeof(out));
        if (rc == 0)
            reply_data("ok", out, strlen(out));
        else
            reply_data("err", out, strlen(out));
    } else if (!strcmp(sub, "enable") || !strcmp(sub, "disable")) {
        const char *argv[] = { "ufw", "--force", sub, NULL };
        ufw_change(argv, !strcmp(sub, "enable"), !strcmp(sub, "enable") ? "on" : "off");
    } else if (!strcmp(sub, "default")) {
        char *pol = strtok_r(NULL, " ", &sv), *dir = strtok_r(NULL, " ", &sv);
        if (!pol || !dir || strtok_r(NULL, " ", &sv) || (strcmp(pol, "allow") && strcmp(pol, "deny") && strcmp(pol, "reject")) ||
            (strcmp(dir, "incoming") && strcmp(dir, "outgoing"))) {
            reply("err", tr("Not something this program does"));
            return;
        }
        const char *argv[] = { "ufw", "default", pol, dir, NULL };
        ufw_change(argv, true, "done");
    } else if (!strcmp(sub, "add") || !strcmp(sub, "del")) {
        char *verb = strtok_r(NULL, " ", &sv), *proto = strtok_r(NULL, " ", &sv), *port = strtok_r(NULL, " ", &sv), *from = strtok_r(NULL, " ", &sv);
        if (!verb || !proto || !port || !from || strtok_r(NULL, " ", &sv) || !srv_ufw_verb_ok(verb) || !srv_ufw_port_ok(port, proto) || !srv_ufw_src_ok(from)) {
            reply("err", tr("That is not a rule this program takes"));
            return;
        }
        bool del = !strcmp(sub, "del");
        const char *argv[16];
        int n = 0;
        argv[n++] = "ufw";
        if (del) {
            argv[n++] = "--force";
            argv[n++] = "delete";
        }
        argv[n++] = verb;
        if (strcmp(proto, "any")) {
            argv[n++] = "proto";
            argv[n++] = proto;
        }
        argv[n++] = "from";
        argv[n++] = !strcmp(from, "any") ? "any" : from;
        argv[n++] = "to";
        argv[n++] = "any";
        argv[n++] = "port";
        argv[n++] = port;
        argv[n] = NULL;
        bool guard = del || (strcmp(verb, "allow") && strcmp(verb, "limit"));      /* (a rule that lets people in cannot lock anyone out) */
        ufw_change(argv, guard, del ? "removed" : "added");
    } else if (!strcmp(sub, "rm")) {
        char *num = strtok_r(NULL, " ", &sv), *expect = sv;
        int want = num ? atoi(num) : 0;
        struct srv_ufw u;
        if (want < 1 || !expect || !*expect) {
            reply("err", tr("Not something this program does"));
            return;
        }
        if (!ufw_numbered(&u, out, sizeof(out))) {
            reply("err", "%s", out);
            return;
        }
        int hit = -1;
        char key[240];
        for (int i = 0; i < u.n; i++) {
            snprintf(key, sizeof(key), "%s|%s|%s", u.r[i].to, u.r[i].action, u.r[i].from);
            if (u.r[i].num == want && !strcmp(key, expect))
                hit = i;
        }
        if (hit < 0) {
            reply("err", tr("The rules changed meanwhile: look at the list again"));
            return;
        }
        int twin = -1;                                                  /* the rule of the other address family, if it is the same one */
        if (!u.r[hit].v6)
            for (int i = hit + 1; i < u.n; i++) {
                char to[72], from[72];
                snprintf(to, sizeof(to), "%s (v6)", u.r[hit].to);
                snprintf(from, sizeof(from), "%s (v6)", u.r[hit].from);
                if (u.r[i].v6 && !strcmp(u.r[i].to, to) && !strcmp(u.r[i].action, u.r[hit].action) && !strcmp(u.r[i].from, from))
                    twin = i;
            }
        if (g_wait.on) {
            reply("err", tr("Another change waits to be confirmed first"));
            return;
        }
        ufw_snapshot();
        char nums[2][12];
        snprintf(nums[0], sizeof(nums[0]), "%d", twin >= 0 ? u.r[twin].num : u.r[hit].num);
        snprintf(nums[1], sizeof(nums[1]), "%d", u.r[hit].num);
        for (int k = 0; k < (twin >= 0 ? 2 : 1); k++) {                 /* the higher number first: the lower one keeps its place */
            const char *argv[] = { "ufw", "--force", "delete", nums[k], NULL };
            if (run(argv, out, sizeof(out)) != 0) {
                ufw_restore();
                for (int i = 0; i < 3; i++) {
                    free(g_wait.snap[i]);
                    g_wait.snap[i] = NULL;
                }
                reply("err", "%s", out[0] ? out : tr("ufw failed"));
                return;
            }
        }
        g_wait.on = g_wait.ufw = true;
        snprintf(g_wait.path, sizeof(g_wait.path), tr("the firewall"));
        g_wait.until = lm_mono_ms() + g_guard_s * 1000LL;
        reply("guard", "%d", g_guard_s);
    } else {
        reply("err", tr("Not something this program does"));
    }
}

/* ---- apt: a job that runs on its own, its output in a log everybody can read ----------------------------------------------------- */

#define APT_LOG "/var/log/mellagui-server-apt.log"

static struct {
    pid_t pid;                          /* the apt-get that runs (0 = none) */
} g_apt;

static void apt_log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void apt_log_line(const char *fmt, ...)
{
    char path[PATH_MAX + 32], line[200];
    snprintf(path, sizeof(path), "%s%s", g_root, APT_LOG);
    int fd = open(path, O_WRONLY | O_APPEND | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n > 0)
        write_all(fd, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
    close(fd);
}

/* The job is over (or is not there any more): its end is written into the log, where the window reads it. */
static void apt_reap(void)
{
    if (g_apt.pid <= 0)
        return;
    int st = 0;
    pid_t r = waitpid(g_apt.pid, &st, WNOHANG);
    if (r == 0)
        return;
    apt_log_line("== exit %d\n", r < 0 ? -1 : WIFEXITED(st) ? WEXITSTATUS(st) : 128 + (WIFSIGNALED(st) ? WTERMSIG(st) : 0));
    g_apt.pid = 0;
}

/* apt update | upgrade | full-upgrade | autoremove. Nothing else of apt is reachable: no package name, no option is taken from the window. The job is its own
 * session: closing the window (or this helper ending) does not stop a half-done upgrade. */
static void apt_cmd(const char *line)
{
    char verb[24], extra[8];
    if (sscanf(line + 4, "%23s %7s", verb, extra) != 1) {
        reply("err", tr("Not something this program does"));
        return;
    }
    static const char *const O = "Dpkg::Options::=--force-confdef", *const N = "Dpkg::Options::=--force-confold";
    const char *argv[12];
    int n = 0;
    argv[n++] = "apt-get";
    if (!strcmp(verb, "update")) {
        argv[n++] = "-q";
        argv[n++] = "update";
    } else if (!strcmp(verb, "upgrade") || !strcmp(verb, "full-upgrade")) {
        argv[n++] = "-y";
        argv[n++] = "-q";
        argv[n++] = "-o";
        argv[n++] = O;
        argv[n++] = "-o";
        argv[n++] = N;
        argv[n++] = !strcmp(verb, "upgrade") ? "upgrade" : "dist-upgrade";
    } else if (!strcmp(verb, "autoremove")) {
        argv[n++] = "-y";
        argv[n++] = "-q";
        argv[n++] = "autoremove";
    } else {
        reply("err", tr("Not something this program does"));
        return;
    }
    argv[n] = NULL;
    apt_reap();
    if (g_apt.pid > 0) {
        reply("err", tr("Another apt job is still running"));
        return;
    }
    char path[PATH_MAX + 32];
    snprintf(path, sizeof(path), "%s%s", g_root, APT_LOG);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0644);
    if (fd < 0) {
        reply("err", tr("The log cannot be written: %s"), strerror(errno));
        return;
    }
    fchmod(fd, 0644);
    pid_t pid = fork();
    if (pid < 0) {
        close(fd);
        reply("err", tr("Cannot start it: %s"), strerror(errno));
        return;
    }
    if (pid == 0) {
        setsid();
        int nul = open("/dev/null", O_RDONLY);
        dup2(nul, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        setenv("LC_ALL", "C", 1);
        setenv("DEBIAN_FRONTEND", "noninteractive", 1);
        setenv("NEEDRESTART_MODE", "a", 1);
        setenv("APT_LISTCHANGES_FRONTEND", "none", 1);
        printf("== start %d %s\n", (int)getpid(), verb);
        fflush(stdout);
        if (g_bin[0]) {
            char p[PATH_MAX];
            snprintf(p, sizeof(p), "%s/%s", g_bin, argv[0]);
            execv(p, (char *const *)argv);
        } else {
            execvp(argv[0], (char *const *)argv);
        }
        printf("apt-get is not there: %s\n", strerror(errno));
        fflush(stdout);
        _exit(127);
    }
    close(fd);
    g_apt.pid = pid;
    reply("ok", "started");
}

/* power restart: the machine restarts (systemctl reboot). Not while an apt job runs: a restart in the middle of an upgrade breaks the packages. */
static void power_cmd(const char *line)
{
    char verb[16], extra[8];
    if (sscanf(line + 6, "%15s %7s", verb, extra) != 1 || strcmp(verb, "restart")) {
        reply("err", tr("Not something this program does"));
        return;
    }
    apt_reap();
    if (g_apt.pid > 0) {
        reply("err", tr("An apt job is still running: restart when it is over"));
        return;
    }
    char out[512];
    const char *const argv[] = { "systemctl", "--no-ask-password", "reboot", NULL };
    int rc = run(argv, out, sizeof(out));
    if (rc == 0)
        reply("ok", tr("The machine is restarting"));
    else
        reply("err", "%s", out[0] ? out : tr("The restart was refused"));
}

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(int argc, char **argv)
{
    /* The language of the window that started this (sudo drops the environment, so it comes as an argument): a short code only. */
    if (argc > 1 && strlen(argv[1]) >= 2 && strlen(argv[1]) < LM_LANG_CODE_MAX && strspn(argv[1], "abcdefghijklmnopqrstuvwxyz") == strlen(argv[1]))
        lm_lang_set(argv[1]);
    if (geteuid() != 0) {
        const char *e;
        if ((e = getenv("MELLAGUI_HELPER_ROOT")))
            g_root = e;
        if ((e = getenv("MELLAGUI_HELPER_BIN")))
            g_bin = e;
        if ((e = getenv("MELLAGUI_HELPER_GUARD")))
            g_guard_s = atoi(e) > 0 ? atoi(e) : SRV_GUARD_S;
        if (!g_root[0]) {
            fprintf(stderr, "mellagui-server-helper: mellagui-server starts this with sudo\n");
            return 1;
        }
    } else {
        setenv("PATH", "/usr/sbin:/usr/bin:/sbin:/bin", 1);
    }
    umask(022);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);                                            /* (a change waiting for its word must outlive a lost terminal) */
    struct sigaction sa = { .sa_handler = on_signal };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    if (!write_all(1, "ready\n", 6))
        return 1;

    static char in[SRV_MAX_FILE + 1024];
    size_t len = 0;
    long long last = lm_mono_ms();
    bool greeted = false, eof = false;
    while (!g_stop) {
        long long now = lm_mono_ms();
        if (g_wait.on && now >= g_wait.until) {
            wait_end(true, "reverted", "not confirmed in time, %s back");
            last = now;
        }
        apt_reap();
        if (eof) {                                                      /* (the window is gone, an apt job is not: it is waited for, and its end written down) */
            if (g_apt.pid <= 0)
                break;
            usleep(300000);
            continue;
        }
        if (!g_wait.on && g_apt.pid <= 0 && now - last > IDLE_MS)
            break;
        struct pollfd p = { 0, POLLIN, 0 };
        if (poll(&p, 1, 500) <= 0)
            continue;
        ssize_t k = read(0, in + len, sizeof(in) - len);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            if (g_apt.pid > 0) {
                eof = true;
                continue;
            }
            break;
        }
        len += (size_t)k;
        last = lm_mono_ms();
        for (;;) {                                                      /* every whole request in the buffer */
            char *nl = memchr(in, '\n', len);
            if (!nl)
                break;
            size_t line = (size_t)(nl - in), used = line + 1;
            char cmd[1024];
            if (line >= sizeof(cmd)) {
                g_stop = 1;
                break;
            }
            memcpy(cmd, in, line);
            cmd[line] = 0;
            if (!greeted) {                                             /* (a sudo that asked nothing leaves the password line to us) */
                greeted = !strcmp(cmd, SRV_HELLO);
                explicit_bzero(cmd, sizeof(cmd));
            } else if (!strncmp(cmd, "write ", 6)) {
                char path[512], hash[80];
                size_t n;
                if (sscanf(cmd + 6, "%511s %79s %zu", path, hash, &n) != 3 || n > SRV_MAX_FILE) {
                    g_stop = 1;                                         /* (the bytes that follow cannot be told from requests) */
                    break;
                }
                if (len < used + n)
                    break;                                              /* not all of it is here yet */
                change(path, hash, in + used, n);
                used += n;
            } else if (!strncmp(cmd, "account ", 8)) {
                size_t n;
                if (!account_len(cmd, &n)) {
                    g_stop = 1;                                         /* (the bytes that follow cannot be told from requests) */
                    break;
                }
                if (len < used + n)
                    break;
                account_cmd(cmd, in + used, n);
                used += n;
            } else if (!strncmp(cmd, "smbuser ", 8)) {
                size_t n;
                if (!smbuser_len(cmd, &n)) {
                    g_stop = 1;                                         /* (the bytes that follow cannot be told from requests) */
                    break;
                }
                if (len < used + n)
                    break;
                smbuser_cmd(cmd, in + used, n);
                used += n;
            } else if (!strncmp(cmd, "disk ", 5)) {
                disk_cmd(cmd);
            } else if (!strncmp(cmd, "ctr ", 4)) {
                ctr_cmd(cmd);
            } else if (!strncmp(cmd, "mail ", 5)) {
                mail_cmd(cmd);
            } else if (!strncmp(cmd, "backup ", 7)) {
                backup_cmd(cmd);
            } else if (!strncmp(cmd, "crontab ", 8)) {
                crontab_cmd(cmd);
            } else if (!strncmp(cmd, "apache ", 7)) {
                apache_cmd(cmd);
            } else if (!strncmp(cmd, "ufw ", 4)) {
                ufw_cmd(cmd);
            } else if (!strncmp(cmd, "apt ", 4)) {
                apt_cmd(cmd);
            } else if (!strncmp(cmd, "power ", 6)) {
                power_cmd(cmd);
            } else if (!strncmp(cmd, "group ", 6)) {
                group_cmd(cmd);
            } else if (!strncmp(cmd, "unit ", 5)) {
                unit_cmd(cmd + 5);
            } else if (!strncmp(cmd, "read ", 5)) {
                read_cmd(cmd + 5);
            } else if (!strncmp(cmd, "previous ", 9)) {
                previous(cmd + 9);
            } else if (!strncmp(cmd, "state ", 6)) {
                state_cmd(cmd + 6);
            } else if (!strncmp(cmd, "remove ", 7)) {
                char path[512], hash[80];
                if (sscanf(cmd + 7, "%511s %79s", path, hash) == 2)
                    change(path, hash, NULL, 0);
                else
                    reply("err", tr("Not something this program does"));
            } else if (!strcmp(cmd, "sshd")) {
                sshd_cmd();
            } else if (!strcmp(cmd, "confirm")) {
                if (g_wait.on)
                    wait_end(false, "ok", "kept");
                else
                    reply("err", "Nothing waits to be confirmed");
            } else if (!strcmp(cmd, "revert")) {
                if (g_wait.on)
                    wait_end(true, "ok", "%s back");
                else
                    reply("err", "Nothing waits to be confirmed");
            } else if (!strcmp(cmd, "quit")) {
                g_stop = 1;
            } else {
                reply("err", tr("Not something this program does"));
            }
            memmove(in, in + used, len - used);
            explicit_bzero(in + len - used, used);
            len -= used;
            if (g_stop)
                break;
        }
        if (len >= sizeof(in))
            break;
    }
    if (g_wait.on)                                                      /* the window is gone: nobody can say it is all right */
        wait_end(true, "reverted", "the window closed before it was confirmed, %s back");
    return 0;
}
