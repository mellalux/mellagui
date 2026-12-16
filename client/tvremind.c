/*
 * tvremind.c - programme reminders (see tvremind.h).
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "tvlist.h"
#include "tvremind.h"

#define LEAD_DEFAULT 5

void tvremind_free(struct tv_reminders *r)
{
    free(r->v);
    r->v = NULL;
    r->n = r->cap = 0;
}

static bool add(struct tv_reminders *r, const struct tv_reminder *m)
{
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 16;
        struct tv_reminder *v = realloc(r->v, (size_t)cap * sizeof(*v));
        if (!v)
            return false;
        r->v = v;
        r->cap = cap;
    }
    r->v[r->n++] = *m;
    return true;
}

static void path(char *out, size_t n) { tvconf_path(out, n, "tv-reminders"); }

bool tvremind_load(struct tv_reminders *r)
{
    tvremind_free(r);
    r->lead = LEAD_DEFAULT;
    char p[PATH_MAX];
    path(p, sizeof(p));
    char *text = tvlist_read_file(p, 1 << 20, NULL);
    if (!text)
        return false;
    for (char *s = text; s && *s;) {
        char *e = strchr(s, '\n');
        if (e)
            *e = 0;
        if (!strncmp(s, "lead = ", 7)) {
            int v = atoi(s + 7);
            r->lead = v < 0 ? 0 : v > 120 ? 120 : v;
        } else if (!strncmp(s, "r = ", 4)) {
            char *f[7] = { 0 };
            int k = 0;
            for (char *q = s + 4; k < 7;) {
                f[k++] = q;
                char *t = strchr(q, '\t');
                if (!t)
                    break;
                *t = 0;
                q = t + 1;
            }
            if (k == 7) {
                struct tv_reminder m = { .start = strtoll(f[0], NULL, 10), .stop = strtoll(f[1], NULL, 10), .fired = atoi(f[2]) != 0,
                                         .kind = !strcmp(f[3], "radio") ? TV_RADIO : TV_TV };
                snprintf(m.chan, sizeof(m.chan), "%s", f[4]);
                snprintf(m.url, sizeof(m.url), "%s", f[5]);
                snprintf(m.title, sizeof(m.title), "%s", f[6]);
                if (m.start > 0 && m.stop > m.start && m.url[0])
                    add(r, &m);
            }
        }
        s = e ? e + 1 : NULL;
    }
    free(text);
    return true;
}

static void put(FILE *f, const char *s, bool last)
{
    for (; *s; s++)
        fputc(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s, f);
    fputc(last ? '\n' : '\t', f);
}

bool tvremind_save(const struct tv_reminders *r)
{
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    path(p, sizeof(p));
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", p);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        mkdir(dir, 0755);
    }
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-tv: programme reminders (start, end, fired, kind, channel, address, title; tabs between); lead = minutes before the start\n");
    fprintf(f, "lead = %d\n", r->lead);
    for (int i = 0; i < r->n; i++) {
        const struct tv_reminder *m = &r->v[i];
        fprintf(f, "r = %lld\t%lld\t%d\t%s\t", (long long)m->start, (long long)m->stop, m->fired, m->kind == TV_RADIO ? "radio" : "tv");
        put(f, m->chan, false);
        put(f, m->url, false);
        put(f, m->title, true);
    }
    bool ok = fclose(f) == 0;
    return ok && rename(tmp, p) == 0;
}

int tvremind_find(const struct tv_reminders *r, const char *url, int64_t start)
{
    for (int i = 0; i < r->n; i++)
        if (r->v[i].start == start && !strcmp(r->v[i].url, url))
            return i;
    return -1;
}

void tvremind_remove(struct tv_reminders *r, int i)
{
    if (i < 0 || i >= r->n)
        return;
    memmove(&r->v[i], &r->v[i + 1], (size_t)(r->n - i - 1) * sizeof(r->v[0]));
    r->n--;
}

bool tvremind_toggle(struct tv_reminders *r, int kind, const char *chan, const char *url, int64_t start, int64_t stop, const char *title)
{
    int i = tvremind_find(r, url, start);
    if (i >= 0) {
        tvremind_remove(r, i);
        return false;
    }
    struct tv_reminder m = { .start = start, .stop = stop > start ? stop : start + 1800, .kind = kind };
    snprintf(m.chan, sizeof(m.chan), "%s", chan);
    snprintf(m.url, sizeof(m.url), "%s", url);
    snprintf(m.title, sizeof(m.title), "%s", title);
    return add(r, &m);
}

bool tvremind_prune(struct tv_reminders *r, int64_t now)
{
    int k = 0;
    for (int i = 0; i < r->n; i++)
        if (r->v[i].stop > now)
            r->v[k++] = r->v[i];
    bool gone = k != r->n;
    r->n = k;
    return gone;
}

int tvremind_due(const struct tv_reminders *r, int64_t now)
{
    for (int i = 0; i < r->n; i++)
        if (!r->v[i].fired && now >= r->v[i].start - (int64_t)r->lead * 60 && now < r->v[i].stop)
            return i;
    return -1;
}

int64_t tvremind_next(const struct tv_reminders *r, int64_t now)
{
    int64_t best = 0;
    for (int i = 0; i < r->n; i++) {
        if (r->v[i].fired || r->v[i].stop <= now)
            continue;
        int64_t t = r->v[i].start - (int64_t)r->lead * 60;
        t = t < now ? now : t;
        if (!best || t < best)
            best = t;
    }
    return best;
}

bool tvremind_pending(const struct tv_reminders *r, int64_t now) { return tvremind_next(r, now) != 0; }

void tvremind_text(const struct tv_reminder *m, int64_t now, char *title, size_t tn, char *body, size_t bn)
{
    char at[16];
    time_t t = (time_t)m->start;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(at, sizeof(at), "%H:%M", &tm);
    snprintf(title, tn, "%s at %s", m->chan, at);
    if (now >= m->start) {
        snprintf(body, bn, "%s started at %s.", m->title, at);
    } else {
        int min = (int)((m->start - now + 59) / 60);
        snprintf(body, bn, "%s starts in %d minute%s.", m->title, min, min == 1 ? "" : "s");
    }
}

/* ================================================================ the process without a window ================================================================ */

static void pid_path(char *out, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/mellagui-tv-reminders.pid", rt && *rt ? rt : "/tmp");
}

/* the session is there while the compositor's socket is */
static bool session_alive(void)
{
    const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !*wd)
        return false;
    char p[PATH_MAX];
    if (wd[0] == '/')
        snprintf(p, sizeof(p), "%s", wd);
    else
        snprintf(p, sizeof(p), "%s/%s", rt && *rt ? rt : "/tmp", wd);
    struct stat st;
    return stat(p, &st) == 0;
}

static pid_t read_pid(void)
{
    char p[PATH_MAX];
    pid_path(p, sizeof(p));
    char *t = tvlist_read_file(p, 64, NULL);
    pid_t pid = t ? (pid_t)atol(t) : 0;
    free(t);
    return pid;
}

/* mellagui-notify beside this program (it is MellaGUI's own, so the compositor takes its card), else the one on the PATH */
static void notify(const char *title, const char *body)
{
    char self[PATH_MAX], prog[PATH_MAX + 32] = "mellagui-notify";
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n > 0) {
        self[n] = 0;
        char *sl = strrchr(self, '/');
        if (sl) {
            *sl = 0;
            snprintf(prog, sizeof(prog), "%s/mellagui-notify", self);
            if (access(prog, X_OK) != 0)
                snprintf(prog, sizeof(prog), "mellagui-notify");
        }
    }
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
        }
        setenv("MELLAGUI_NOTIFY_FROM", "TV", 1);
        execlp(prog, prog, "-t", "20000", title, body, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static volatile sig_atomic_t g_stop;
static void on_term(int s) { (void)s; g_stop = 1; }

int tvremind_daemon(void)
{
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    signal(SIGCHLD, SIG_DFL);
    char pp[PATH_MAX];
    pid_path(pp, sizeof(pp));
    FILE *f = fopen(pp, "w");
    if (f) {
        fprintf(f, "%ld\n", (long)getpid());
        fclose(f);
    }
    struct tv_reminders r = { 0 };
    while (!g_stop && session_alive() && read_pid() == getpid()) {
        int64_t now = (int64_t)time(NULL);
        tvremind_load(&r);
        bool changed = tvremind_prune(&r, now);
        int i;
        while ((i = tvremind_due(&r, now)) >= 0) {
            char title[200], body[400];
            tvremind_text(&r.v[i], now, title, sizeof(title), body, sizeof(body));
            r.v[i].fired = true;
            changed = true;
            tvremind_save(&r);                              /* (marked first: a crash must not repeat it) */
            notify(title, body);
        }
        if (changed)
            tvremind_save(&r);
        int64_t next = tvremind_next(&r, now);
        tvremind_free(&r);
        if (!next)
            break;
        int64_t wait = next - now;
        sleep((unsigned)(wait < 1 ? 1 : wait > 20 ? 20 : wait));  /* (a short sleep: the session's end and a new window are noticed soon) */
    }
    if (read_pid() == getpid())
        unlink(pp);
    return 0;
}

void tvremind_spawn_daemon(void)
{
    char self[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n <= 0)
        return;
    self[n] = 0;
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0)                                    /* (the grandchild is nobody's child: no zombie, no SIGCHLD to the window) */
            _exit(0);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        for (int fd = 3; fd < 256; fd++)                    /* (the window's Wayland socket and pipes are not its) */
            close(fd);
        execl(self, self, "--reminders", (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* running, not a zombie waiting for its parent */
static bool alive(pid_t pid)
{
    char p[64], st[256];
    snprintf(p, sizeof(p), "/proc/%ld/stat", (long)pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, st, sizeof(st) - 1);
    close(fd);
    if (n <= 0)
        return false;
    st[n] = 0;
    const char *rp = strrchr(st, ')');
    return rp && rp[1] == ' ' && rp[2] != 'Z' && rp[2] != 'X';
}

void tvremind_stop_daemon(void)
{
    pid_t pid = read_pid();
    if (pid <= 0 || pid == getpid())
        return;
    char p[64], cmd[256] = "";
    snprintf(p, sizeof(p), "/proc/%ld/cmdline", (long)pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? read(fd, cmd, sizeof(cmd) - 1) : -1;
    if (fd >= 0)
        close(fd);
    if (n <= 0)
        return;
    cmd[n] = 0;
    for (ssize_t i = 0; i < n; i++)
        if (!cmd[i])
            cmd[i] = ' ';
    if (!strstr(cmd, "mellagui-tv") || !strstr(cmd, "--reminders"))  /* (only our own: the pid may be someone else's by now) */
        return;
    kill(pid, SIGTERM);
    for (int i = 0; i < 50 && alive(pid); i++)              /* (a firing one saves first: wait for it, at most half a second) */
        usleep(10000);
}
