/*
 * mellagui-server-helper - the part of mellagui-server that runs as root. The window starts it with `sudo -S`, it talks over its standard input
 * and output (the protocol is in srvrules.h) and ends when the window closes the pipe, logs out, or has said nothing for a quarter of an hour.
 *
 * It does a fixed list of things only: systemctl enable / disable / restart / reload / start / stop of a named unit, reading, writing and
 * removing the settings files of srvrules.h (and reading their backups), and `sshd -T`. A write keeps the old file in /var/backups/mellagui-server, runs the program that checks the settings and puts the
 * old file back when that says no (or when taking the change into use fails). A change that could lock the machine away (SSH, the network, the
 * firewall) is taken back by this program unless the window confirms it within SRV_GUARD_S seconds - also when the window dies.
 *
 * For the tests, and ONLY when it does not run as root: $MELLAGUI_HELPER_ROOT is put before every file, $MELLAGUI_HELPER_BIN is a folder of
 * stand-ins for the programs, $MELLAGUI_HELPER_GUARD another number of seconds.
 */
#include <dirent.h>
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

#include "srvrules.h"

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
} g_wait;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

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

/* Runs a program, its output (both streams) into out; the exit status, -1 when it could not run or took too long. */
static int run(const char *const *argv, char *out, size_t n)
{
    out[0] = 0;
    int po[2];
    if (pipe2(po, O_CLOEXEC) < 0)
        return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(po[0]);
        close(po[1]);
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        int nul = open("/dev/null", O_RDONLY);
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
    size_t len = 0;
    long long t0 = now_ms();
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
        if (now_ms() - t0 > 60000) {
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

/* The file a name stands for: a link (sites-enabled/x) is followed, and must still lead to an allowed place. False with a reply sent. */
static bool resolve(const char *path, char *real, size_t n, bool *there)
{
    if (!srv_path_ok(path)) {
        reply("err", "%s is not one of the settings files this program may touch", path);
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
            reply("err", "%s leads to %s, which this program may not touch", path, r);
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
        reply("err", "%s: there is no such folder", path);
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
    if (ok && fchmod(fd, had ? st.st_mode & 07777 : 0644) < 0)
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

static void wait_end(bool revert, const char *word, const char *why)
{
    if (!g_wait.on)
        return;
    if (revert) {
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
    g_wait.on = false;
    reply(word, "%s: %s", g_wait.path, why);
}

/* The whole way of a change: compare, keep the old file, write (`data` NULL: remove), check, take into use, wait for the word where it matters. */
static void change(const char *path, const char *basehash, const char *data, size_t n)
{
    if (g_wait.on) {
        reply("err", "Another change waits to be confirmed first");
        return;
    }
    char real[PATH_MAX];
    bool there;
    if (!resolve(path, real, sizeof(real), &there))
        return;
    if (!there && !data) {
        reply("err", "%s was changed by someone else meanwhile: it is not there", path);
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
            reply("err", "%s was changed by someone else meanwhile: nothing was written. Open it again.", path);
            free(old);
            return;
        }
    }
    struct srv_rule r;
    srv_rule(path, &r);
    char kept[PATH_MAX] = "";
    if (there && !backup(path, old, oldlen, kept)) {
        reply("err", "No backup could be made (%s): nothing was written", strerror(errno));
        free(old);
        return;
    }
    if (data ? !put_file(real, data, n) : unlink(real) < 0) {
        reply("err", "%s could not be written: %s", path, strerror(errno));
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
            reply("err", "The check refused it, the old file is back:\n%s", out);
            free(old);
            return;
        }
    }
    if (!apply(&r, out, sizeof(out))) {
        put_back(path, real, old, oldlen);
        unlink(kept);
        reply("err", "It could not be taken into use, the old file is back:\n%s", out);
        free(old);
        return;
    }
    if (r.guard) {
        g_wait.on = true;
        snprintf(g_wait.path, sizeof(g_wait.path), "%s", path);
        g_wait.old = old;
        g_wait.oldlen = oldlen;
        memcpy(g_wait.kept, kept, sizeof(g_wait.kept));
        g_wait.until = now_ms() + g_guard_s * 1000LL;
        reply("guard", "%d", g_guard_s);
        return;
    }
    free(old);
    reply("ok", "%s is %s%s%s", path, data ? "saved" : "removed", r.check[0] ? ", checked" : " (there is no check for it)", r.apply[0][0] ? " and in use" : "");
}

/* The newest backup of a file: what was there before what is there now. */
static void previous(const char *path)
{
    if (!srv_path_ok(path)) {
        reply("err", "%s is not one of the settings files this program may touch", path);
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
        reply("err", "There is no backup of %s", path);
        return;
    }
    char file[PATH_MAX + 320];
    snprintf(file, sizeof(file), "%s/%s", dir, best);
    size_t n = 0;
    char *data = slurp(file, &n);
    if (!data) {
        reply("err", "The backup cannot be read: %s", strerror(errno));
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
            reply("err", "Not something this program does");
            return;
        }
        unit[n] = u;
        want[n++] = w;
    }
    if (!n) {
        reply("err", "Not something this program does");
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
                reply("err", "%s %s: %s", argv[1], unit[i], out[0] ? out : "systemctl failed");
                return;
            }
        }
    reply("ok", "done");
}

static void unit_cmd(char *args)
{
    char *save, *verb = strtok_r(args, " ", &save), *u1 = strtok_r(NULL, " ", &save), *u2 = strtok_r(NULL, " ", &save);
    if (!verb || !u1 || strtok_r(NULL, " ", &save) || !srv_unit_ok(u1) || (u2 && !srv_unit_ok(u2)) ||
        (strcmp(verb, "enable") && strcmp(verb, "disable") && strcmp(verb, "restart") && strcmp(verb, "reload"))) {
        reply("err", "Not something this program does");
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
        reply("err", "%s", out[0] ? out : "systemctl failed");
}

static void read_cmd(const char *path)
{
    char real[PATH_MAX];
    bool there;
    if (!resolve(path, real, sizeof(real), &there))
        return;
    if (!there) {
        reply("err", "%s does not exist", path);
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

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

int main(void)
{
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
    long long last = now_ms();
    bool greeted = false;
    while (!g_stop) {
        long long now = now_ms();
        if (g_wait.on && now >= g_wait.until) {
            wait_end(true, "reverted", "not confirmed in time, the old file is back");
            last = now;
        }
        if (!g_wait.on && now - last > IDLE_MS)
            break;
        struct pollfd p = { 0, POLLIN, 0 };
        if (poll(&p, 1, 500) <= 0)
            continue;
        ssize_t k = read(0, in + len, sizeof(in) - len);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            break;
        len += (size_t)k;
        last = now_ms();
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
                    reply("err", "Not something this program does");
            } else if (!strcmp(cmd, "sshd")) {
                sshd_cmd();
            } else if (!strcmp(cmd, "confirm")) {
                if (g_wait.on)
                    wait_end(false, "ok", "kept");
                else
                    reply("err", "Nothing waits to be confirmed");
            } else if (!strcmp(cmd, "revert")) {
                if (g_wait.on)
                    wait_end(true, "ok", "the old file is back");
                else
                    reply("err", "Nothing waits to be confirmed");
            } else if (!strcmp(cmd, "quit")) {
                g_stop = 1;
            } else {
                reply("err", "Not something this program does");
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
        wait_end(true, "reverted", "the window closed before it was confirmed, the old file is back");
    return 0;
}
