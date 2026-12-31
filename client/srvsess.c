/* srvsess.c - see srvsess.h. */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "srvrules.h"
#include "srvsess.h"
#include "util.h"
#include "../src/lang.h"

#define LOGIN_MS 30000

void srvsess_init(struct srvsess *s, int epfd)
{
    memset(s, 0, sizeof(*s));
    s->epfd = epfd;
    s->in = s->out = s->err = -1;
}

static void reap(struct srvsess *s)
{
    for (int i = 0; i < 4; i++)
        if (s->old[i] > 0 && waitpid(s->old[i], NULL, WNOHANG) != 0)
            s->old[i] = 0;
}

static void shut(int *fd)
{
    if (*fd >= 0)
        close(*fd);                     /* (a closed fd leaves the epoll set by itself) */
    *fd = -1;
}

void srvsess_logout(struct srvsess *s)
{
    shut(&s->in);
    shut(&s->out);
    shut(&s->err);
    reap(s);
    if (s->pid > 0) {
        int i = 0;
        while (i < 3 && s->old[i] > 0)
            i++;
        s->old[i] = s->pid;
        s->pid = 0;
    }
    s->state = SS_OFF;
    s->busy = 0;
    s->len = s->nsaid = 0;
}

static void helper_path(char *out, size_t n)
{
    const char *e = getenv("MELLAGUI_SERVER_HELPER");
    if (e && *e) {
        snprintf(out, n, "%s", e);
        return;
    }
    char self[PATH_MAX];
    ssize_t k = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[k > 0 ? k : 0] = 0;
    char *slash = strrchr(self, '/');
    if (slash)
        *slash = 0;
    snprintf(out, n, "%.*s/mellagui-server-helper", (int)(n > 32 ? n - 32 : 0), slash ? self : "/usr/local/bin");
}

bool srvsess_login(struct srvsess *s, const char *password, char *why, size_t n)
{
    srvsess_logout(s);
    char helper[PATH_MAX];
    helper_path(helper, sizeof(helper));
    if (access(helper, X_OK) != 0) {
        snprintf(why, n, tr("%.200s is not there (make mellagui-server)"), helper);
        return false;
    }
    const char *sudo = getenv("MELLAGUI_SUDO");
    if (!sudo || !*sudo)
        sudo = "sudo";
    int in[2] = { -1, -1 }, out[2] = { -1, -1 }, err[2] = { -1, -1 };
    if (pipe2(in, O_CLOEXEC) < 0 || pipe2(out, O_CLOEXEC) < 0 || pipe2(err, O_CLOEXEC) < 0) {
        snprintf(why, n, "pipe: %s", strerror(errno));
        goto fail;
    }
    char lang[LM_LANG_CODE_MAX];                                       /* (the helper speaks the window's language) */
    snprintf(lang, sizeof(lang), "%s", lm_lang());
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(why, n, "fork: %s", strerror(errno));
        goto fail;
    }
    if (pid == 0) {
        setsid();                       /* (no terminal: sudo reads the pipe, and closing this window's terminal says nothing to it) */
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(err[1], 2);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        setenv("LC_ALL", "C", 1);
        execlp(sudo, sudo, "-S", "-k", "-p", "Password: ", "--", helper, strcmp(lang, "en") ? lang : (char *)NULL, (char *)NULL);
        fprintf(stderr, "sudo cannot be started: %s\n", strerror(errno));
        _exit(127);
    }
    close(in[0]);
    close(out[1]);
    close(err[1]);
    s->pid = pid;
    s->in = in[1];
    s->out = out[0];
    s->err = err[0];
    fcntl(s->out, F_SETFL, O_NONBLOCK);
    fcntl(s->err, F_SETFL, O_NONBLOCK);
    struct epoll_event ev = { .events = EPOLLIN };
    epoll_ctl(s->epfd, EPOLL_CTL_ADD, s->out, &ev);
    epoll_ctl(s->epfd, EPOLL_CTL_ADD, s->err, &ev);
    s->state = SS_AUTH;
    s->t0 = lm_mono_ms();
    if (write(s->in, password, strlen(password)) < 0 || write(s->in, "\n", 1) < 0) {}       /* (nothing more until the helper says it is there) */
    return true;
fail:
    for (int i = 0; i < 2; i++) {
        if (in[i] >= 0)
            close(in[i]);
        if (out[i] >= 0)
            close(out[i]);
        if (err[i] >= 0)
            close(err[i]);
    }
    return false;
}

bool srvsess_send(struct srvsess *s, int tag, const void *data, size_t n, const char *fmt, ...)
{
    if (s->state != SS_ON || s->busy)
        return false;
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    if (k < 0 || k >= (int)sizeof(line) - 1)
        return false;
    line[k++] = '\n';
    const char *part[2] = { line, data };
    size_t size[2] = { (size_t)k, n };
    for (int i = 0; i < 2; i++)
        for (size_t off = 0; off < size[i];) {          /* (the helper reads all the time: this does not wait for long) */
            ssize_t w = write(s->in, part[i] + off, size[i] - off);
            if (w < 0 && errno == EINTR)
                continue;
            if (w <= 0)
                return false;
            off += (size_t)w;
        }
    s->busy = tag;
    return true;
}

/* Reads what is there into the buffer; false at the end of the pipe. */
static bool take(int fd, char **buf, size_t *len, size_t *cap)
{
    for (;;) {
        if (*len + 4097 > *cap) {
            size_t nc = *cap ? *cap * 2 : 8192;
            if (nc > 4u << 20)
                return false;
            char *nb = realloc(*buf, nc);
            if (!nb)
                return false;
            *buf = nb;
            *cap = nc;
        }
        ssize_t k = read(fd, *buf + *len, 4096);
        if (k > 0) {
            *len += (size_t)k;
            continue;
        }
        if (k < 0 && errno == EINTR)
            continue;
        return k < 0 && errno == EAGAIN;
    }
}

static void login_failed(struct srvsess *s, const char *why, srv_event_fn event, void *user)
{
    char copy[300];
    snprintf(copy, sizeof(copy), "%s", why);
    if (s->pid > 0)
        kill(s->pid, SIGTERM);
    srvsess_logout(s);
    event(user, SE_LOGIN_FAILED, 0, "", copy, strlen(copy));
}

void srvsess_poll(struct srvsess *s, srv_event_fn event, void *user)
{
    reap(s);
    if (s->state == SS_OFF)
        return;
    bool err_open = true;
    if (s->err >= 0) {
        for (;;) {
            char tmp[512];
            ssize_t k = read(s->err, tmp, sizeof(tmp));
            if (k > 0) {
                size_t room = sizeof(s->said) - 1 - s->nsaid, t = (size_t)k < room ? (size_t)k : room;
                memcpy(s->said + s->nsaid, tmp, t);
                s->nsaid += t;
                s->said[s->nsaid] = 0;
                continue;
            }
            if (k == 0) {
                err_open = false;
                shut(&s->err);
            }
            break;
        }
    }
    bool open = s->out >= 0 && take(s->out, &s->buf, &s->len, &s->cap);
    if (s->state == SS_AUTH) {
        if (s->len >= 6 && !memcmp(s->buf, "ready\n", 6)) {
            memmove(s->buf, s->buf + 6, s->len -= 6);
            s->state = SS_ON;
            if (write(s->in, SRV_HELLO "\n", strlen(SRV_HELLO) + 1) < 0) {}
            event(user, SE_LOGIN, 0, "", "", 0);
        } else if (s->nsaid && (strstr(s->said, "try again") || strstr(s->said, "ncorrect") || strstr(s->said, "uthentication failed"))) {
            login_failed(s, tr("Wrong password"), event, user);
            return;
        } else if (!open) {
            char why[300];
            const char *t = s->said;
            if (!strncmp(t, "Password: ", 10))
                t += 10;
            snprintf(why, sizeof(why), "%.*s", (int)strcspn(t, "\n"), t);
            login_failed(s, why[0] ? why : err_open ? tr("sudo gave no answer") : tr("sudo refused"), event, user);
            return;
        } else if (lm_mono_ms() - s->t0 > LOGIN_MS) {
            login_failed(s, tr("sudo gave no answer"), event, user);
            return;
        } else {
            return;
        }
    }
    while (s->state == SS_ON) {         /* every whole reply */
        char *nl = s->len ? memchr(s->buf, '\n', s->len) : NULL;
        if (!nl)
            break;
        char head[64], word[16];
        size_t line = (size_t)(nl - s->buf), n = 0;
        snprintf(head, sizeof(head), "%.*s", (int)(line < 63 ? line : 63), s->buf);
        if (sscanf(head, "%15s %zu", word, &n) != 2 || n > 2u << 20) {
            srvsess_logout(s);
            event(user, SE_CLOSED, 0, "", "", 0);
            return;
        }
        if (s->len < line + 1 + n)
            break;
        char *text = malloc(n + 1);
        if (!text)
            break;
        memcpy(text, s->buf + line + 1, n);
        text[n] = 0;
        memmove(s->buf, s->buf + line + 1 + n, s->len -= line + 1 + n);
        if (!strcmp(word, "reverted")) {
            event(user, SE_REVERTED, 0, word, text, n);
        } else {
            int tag = s->busy;
            s->busy = 0;
            event(user, SE_REPLY, tag, word, text, n);
        }
        free(text);
    }
    if (!open && s->state == SS_ON) {
        srvsess_logout(s);
        event(user, SE_CLOSED, 0, "", "", 0);
    }
}

/* ---- differences ------------------------------------------------------------------------------------------------------------ */

struct lines {
    const char **p;
    int *l;
    int n;
};

static struct lines split(const char *s, size_t n)
{
    struct lines r = { 0 };
    int count = 0;
    for (size_t i = 0; i < n; i++)
        count += s[i] == '\n';
    count += n && s[n - 1] != '\n';
    r.p = malloc((size_t)(count ? count : 1) * sizeof(*r.p));
    r.l = malloc((size_t)(count ? count : 1) * sizeof(*r.l));
    if (!r.p || !r.l)
        return r;
    for (size_t i = 0; i < n;) {
        const char *e = memchr(s + i, '\n', n - i);
        size_t len = e ? (size_t)(e - (s + i)) : n - i;
        r.p[r.n] = s + i;
        r.l[r.n++] = (int)len;
        i += len + 1;
    }
    return r;
}

static bool same(const struct lines *a, int i, const struct lines *b, int j)
{
    return a->l[i] == b->l[j] && !memcmp(a->p[i], b->p[j], (size_t)a->l[i]);
}

struct srv_dline *srv_diff(const char *a, size_t na, const char *b, size_t nb, int context, int *count)
{
    *count = 0;
    if (na == nb && (!na || !memcmp(a, b, na)))
        return NULL;
    struct lines A = split(a, na), B = split(b, nb);
    struct srv_dline *all = malloc((size_t)(A.n + B.n + 1) * sizeof(*all)), *res = NULL;
    if (!all || !A.p || !B.p || !A.l || !B.l)
        goto out;
    int head = 0, tail = 0;
    while (head < A.n && head < B.n && same(&A, head, &B, head))
        head++;
    while (tail < A.n - head && tail < B.n - head && same(&A, A.n - 1 - tail, &B, B.n - 1 - tail))
        tail++;
    int m = A.n - head - tail, k = B.n - head - tail, n = 0;
    for (int i = 0; i < head; i++)
        all[n++] = (struct srv_dline){ ' ', B.p[i], B.l[i], i + 1 };
    uint16_t *t = NULL;                 /* the longest common run of lines of the middle, when that table is of a sane size */
    if (m && k && m < 4000 && k < 4000 && (long long)(m + 1) * (k + 1) <= 4000000)
        t = calloc((size_t)(m + 1) * (size_t)(k + 1), sizeof(*t));
#define T(i, j) t[(size_t)(i) * (size_t)(k + 1) + (size_t)(j)]
    if (t)
        for (int i = m - 1; i >= 0; i--)
            for (int j = k - 1; j >= 0; j--)
                T(i, j) = same(&A, head + i, &B, head + j) ? (uint16_t)(T(i + 1, j + 1) + 1) : T(i + 1, j) > T(i, j + 1) ? T(i + 1, j) : T(i, j + 1);
    for (int i = 0, j = 0; i < m || j < k;) {
        if (t && i < m && j < k && same(&A, head + i, &B, head + j)) {
            all[n++] = (struct srv_dline){ ' ', B.p[head + j], B.l[head + j], head + j + 1 };
            i++;
            j++;
        } else if (i < m && (j >= k || !t || T(i + 1, j) >= T(i, j + 1))) {
            all[n++] = (struct srv_dline){ '-', A.p[head + i], A.l[head + i], head + i + 1 };
            i++;
        } else {
            all[n++] = (struct srv_dline){ '+', B.p[head + j], B.l[head + j], head + j + 1 };
            j++;
        }
    }
#undef T
    free(t);
    for (int i = 0; i < tail; i++)
        all[n++] = (struct srv_dline){ ' ', B.p[B.n - tail + i], B.l[B.n - tail + i], B.n - tail + i + 1 };
    res = malloc((size_t)(2 * n + 1) * sizeof(*res));
    if (!res)
        goto out;
    int r = 0, left = 0, near = -1000000;
    bool any = false;
    for (int i = 0; i < n; i++) {
        bool show = all[i].tag != ' ';
        if (!show) {
            show = i - near <= context;
            for (int j = i + 1; !show && j <= i + context && j < n; j++)
                show = all[j].tag != ' ';
        } else {
            near = i;
            any = true;
        }
        if (!show) {
            left++;
            continue;
        }
        if (left)
            res[r++] = (struct srv_dline){ '@', "", 0, left };
        left = 0;
        res[r++] = all[i];
    }
    if (!any && r == 0)
        res[r++] = (struct srv_dline){ '@', "", 0, 0 };         /* (they differ in the last newline only) */
    *count = r;
out:
    free(all);
    free(A.p);
    free(A.l);
    free(B.p);
    free(B.l);
    return res;
}
