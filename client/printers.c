#include "printers.h"
#include "util.h"
#include "../src/lang.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

bool pr_name_ok(const char *name)
{
    size_t n = name ? strlen(name) : 0;
    if (n < 1 || n >= PR_NAME_MAX)
        return false;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)name[i]) && name[i] != '-' && name[i] != '_')
            return false;
    return true;
}

void pr_name_from(const char *label, char *out, size_t n)
{
    size_t k = 0;
    bool gap = false;
    for (const char *s = label ? label : ""; *s && k + 1 < n && k + 1 < PR_NAME_MAX; s++) {
        if (isalnum((unsigned char)*s) || *s == '-') {
            if (gap && k)
                out[k++] = '_';
            gap = false;
            if (k + 1 < n)
                out[k++] = *s;
        } else
            gap = true;
    }
    out[k] = 0;
    if (!k)
        snprintf(out, n, tr("Printer"));
}

static struct pr_printer *find(struct pr_printer *p, int n, const char *name, size_t len)
{
    for (int i = 0; i < n; i++)
        if (strlen(p[i].name) == len && !strncmp(p[i].name, name, len))
            return &p[i];
    return NULL;
}

int pr_parse(const char *p, const char *v, const char *d, const char *o, struct pr_printer *out, int max)
{
    int n = 0;
    char line[512];
    for (const char *s = p; s && *s && n < max;) {
        size_t l = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        if (line[0] == '\t' && n > 0 && !out[n - 1].msg[0]) {                  /* the line under a printer: what it says */
            const char *t = line + strspn(line, "\t ");
            if (*t)
                snprintf(out[n - 1].msg, sizeof(out[n - 1].msg), "%.119s", t);
            continue;
        }
        if (strncmp(line, "printer ", 8))
            continue;
        char *name = line + 8, *sp = strchr(name, ' ');
        if (!sp || sp == name || (size_t)(sp - name) >= PR_NAME_MAX)
            continue;
        struct pr_printer *pr = &out[n++];
        memset(pr, 0, sizeof(*pr));
        snprintf(pr->name, sizeof(pr->name), "%.*s", (int)(sp - name), name);
        pr->enabled = !strstr(sp, " disabled since");
        if (!pr->enabled)
            snprintf(pr->state, sizeof(pr->state), "paused");
        else if (!strncmp(sp, " now printing", 13))
            snprintf(pr->state, sizeof(pr->state), "printing");
        else
            snprintf(pr->state, sizeof(pr->state), "idle");
    }
    for (const char *s = v; s && *s;) {                          /* "device for NAME: uri" */
        size_t l = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        if (strncmp(line, "device for ", 11))
            continue;
        char *name = line + 11, *colon = strstr(name, ": ");
        if (!colon)
            continue;
        struct pr_printer *pr = find(out, n, name, (size_t)(colon - name));
        if (pr)
            snprintf(pr->uri, sizeof(pr->uri), "%s", colon + 2);
    }
    const char *dd = d ? strstr(d, "destination: ") : NULL;
    if (dd) {
        dd += 13;
        struct pr_printer *pr = find(out, n, dd, strcspn(dd, "\r\n"));
        if (pr)
            pr->is_default = true;
    }
    for (const char *s = o; s && *s;) {                          /* "NAME-12  user  size  date" */
        size_t l = strcspn(s, "\n"), w = strcspn(s, " \t\n");
        size_t dash = w;
        while (dash > 0 && s[dash - 1] != '-')
            dash--;
        if (dash > 1 && dash < w) {
            struct pr_printer *pr = find(out, n, s, dash - 1);
            if (pr)
                pr->jobs++;
        }
        s += l + (s[l] ? 1 : 0);
    }
    return n;
}

int pr_parse_found(const char *text, struct pr_found *out, int max)
{
    int n = 0;
    char line[512];
    for (const char *s = text; s && *s && n < max;) {
        size_t l = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        char *sp = strchr(line, ' ');                           /* "network dnssd://HP%20Laser._ipp._tcp.local/?uuid=..." */
        if (!sp)
            continue;
        *sp = 0;
        char *uri = sp + 1;
        uri += strspn(uri, " ");
        char *end = strpbrk(uri, " \t\r");
        if (end)
            *end = 0;
        bool ok = (!strcmp(line, "network") && (!strncmp(uri, "dnssd://", 8) || !strncmp(uri, "ipp://", 6) || !strncmp(uri, "ipps://", 7))) ||
                  (!strcmp(line, "direct") && !strncmp(uri, "usb://", 6));
        if (!ok || strlen(uri) >= sizeof(out[0].uri))
            continue;
        bool dup = false;
        for (int i = 0; i < n; i++)
            dup |= !strcmp(out[i].uri, uri);
        if (dup)
            continue;
        snprintf(out[n].uri, sizeof(out[n].uri), "%s", uri);
        /* the label: the text between "://" and the next "/" or "._" or "?", with %XX decoded */
        const char *b = strstr(uri, "://") + 3;
        size_t k = 0;
        for (; *b && *b != '/' && *b != '?' && strncmp(b, "._", 2) && k + 1 < sizeof(out[n].label); b++) {
            if (*b == '%' && isxdigit((unsigned char)b[1]) && isxdigit((unsigned char)b[2])) {
                char hex[3] = { b[1], b[2], 0 };
                out[n].label[k++] = (char)strtol(hex, NULL, 16);
                b += 2;
            } else
                out[n].label[k++] = *b;
        }
        out[n].label[k] = 0;
        n++;
    }
    return n;
}

bool pr_available(void)
{
    const char *path = getenv("PATH");
    char buf[1024];
    for (const char *s = path ? path : "/usr/bin:/bin"; *s;) {
        size_t l = strcspn(s, ":");
        snprintf(buf, sizeof(buf), "%.*s/lpstat", (int)l, s);
        if (access(buf, X_OK) == 0)
            return true;
        s += l + (s[l] ? 1 : 0);
    }
    return false;
}

int pr_run(const char *const *argv, char *out, size_t n, int secs)
{
    int fd[2];
    if (out && n)
        out[0] = 0;
    if (pipe(fd) < 0)
        return -1;
    void (*old_chld)(int) = signal(SIGCHLD, SIG_DFL);      /* (a program that ignores SIGCHLD gets no exit status from waitpid) */
    pid_t pid = fork();
    if (pid < 0) {
        signal(SIGCHLD, old_chld);
        close(fd[0]);
        close(fd[1]);
        return -1;
    }
    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        dup2(fd[1], 1);
        dup2(fd[1], 2);
        close(fd[0]);
        close(fd[1]);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0)
            dup2(nul, 0);
        setenv("LC_ALL", "C", 1);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fd[1]);
    size_t len = 0;
    long end = lm_mono_ms() + secs * 1000L;
    bool timeout = false;
    for (;;) {
        long left = end - lm_mono_ms();
        if (left <= 0) {
            timeout = true;
            break;
        }
        struct pollfd p = { fd[0], POLLIN, 0 };
        int r = poll(&p, 1, (int)left);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0)
            continue;
        char tmp[1024];
        ssize_t k = read(fd[0], tmp, sizeof(tmp));
        if (k <= 0)
            break;
        if (out && n && len + 1 < n) {
            size_t c = (size_t)k < n - 1 - len ? (size_t)k : n - 1 - len;
            memcpy(out + len, tmp, c);
            len += c;
            out[len] = 0;
        }
    }
    close(fd[0]);
    if (timeout)
        kill(pid, SIGKILL);
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;
    signal(SIGCHLD, old_chld);
    if (timeout)
        return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int pr_parse_jobs(const char *o, const char *only, struct pr_job *out, int max)
{
    int n = 0;
    char line[512];
    for (const char *s = o; s && *s && n < max;) {
        size_t l = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        _Static_assert(sizeof(out[0].id) == 76, "the width in the format below");
        char id[sizeof(out[0].id)], user[32], size[16], when[48] = "";
        int pos = 0;
        if (sscanf(line, "%75s %31s %15s %n", id, user, size, &pos) < 3)
            continue;
        char *dash = strrchr(id, '-');
        if (!dash || dash == id || !isdigit((unsigned char)dash[1]))
            continue;
        if (only && (strlen(only) != (size_t)(dash - id) || strncmp(id, only, (size_t)(dash - id))))
            continue;
        if (pos > 0)
            snprintf(when, sizeof(when), "%s", line + pos);
        struct pr_job *j = &out[n++];
        snprintf(j->id, sizeof(j->id), "%s", id);
        snprintf(j->user, sizeof(j->user), "%s", user);
        snprintf(j->size, sizeof(j->size), "%s", size);
        snprintf(j->when, sizeof(j->when), "%s", when);
    }
    return n;
}

static bool has_words(const char *line, const char *filter)
{
    char word[64];
    for (const char *f = filter ? filter : ""; *f;) {
        f += strspn(f, " \t");
        size_t l = strcspn(f, " \t");
        if (!l)
            break;
        snprintf(word, sizeof(word), "%.*s", (int)(l < sizeof(word) - 1 ? l : sizeof(word) - 1), f);
        f += l;
        if (!strcasestr(line, word))
            return false;
    }
    return true;
}

int pr_parse_drivers(const char *text, const char *filter, struct pr_driver *out, int max, int *total)
{
    int n = 0, all = 0;
    char line[640];
    for (const char *s = text; s && *s;) {
        size_t l = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), s);
        s += l + (s[l] ? 1 : 0);
        char *sp = strchr(line, ' ');
        if (!sp || sp == line || !has_words(line, filter))
            continue;
        all++;
        if (n < max) {
            *sp = 0;
            snprintf(out[n].model, sizeof(out[n].model), "%.159s", line);
            snprintf(out[n].text, sizeof(out[n].text), "%s", sp + 1 + strspn(sp + 1, " "));
            n++;
        }
    }
    if (total)
        *total = all;
    return n;
}

bool pr_addr_uri(const char *text, char *out, size_t n)
{
    char t[200];
    while (text && (*text == ' ' || *text == '\t'))
        text++;
    snprintf(t, sizeof(t), "%s", text ? text : "");
    size_t l = strlen(t);
    while (l && (t[l - 1] == ' ' || t[l - 1] == '\t' || t[l - 1] == '\n'))
        t[--l] = 0;
    if (!l || l > 190)
        return false;
    const char *sc = strstr(t, "://");
    if (sc) {
        size_t k = (size_t)(sc - t);
        static const char *const ok[] = { "ipp", "ipps", "socket", "lpd" };
        bool good = false;
        for (size_t i = 0; i < sizeof(ok) / sizeof(ok[0]); i++)
            good |= strlen(ok[i]) == k && !strncasecmp(t, ok[i], k);
        if (!good || !sc[3])
            return false;
        for (const char *s = sc + 3; *s; s++)
            if (!isalnum((unsigned char)*s) && !strchr(".-:_/%?=&@[]", *s))
                return false;
        snprintf(out, n, "%s", t);
        return true;
    }
    for (const char *s = t; *s; s++)
        if (!isalnum((unsigned char)*s) && !strchr(".-:_[]", *s))
            return false;
    return (size_t)snprintf(out, n, "ipp://%s/ipp/print", t) < n;
}

void pr_parse_alerts(const char *l, struct pr_printer *p, int n)
{
    int cur = -1;
    char line[512];
    for (const char *s = l; s && *s;) {
        size_t len = strcspn(s, "\n");
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), s);
        s += len + (s[len] ? 1 : 0);
        if (!strncmp(line, "printer ", 8)) {
            cur = -1;
            for (int i = 0; i < n; i++)
                if (!strncmp(line + 8, p[i].name, strlen(p[i].name)) && line[8 + strlen(p[i].name)] == ' ')
                    cur = i;
        } else if (cur >= 0 && !strncmp(line, "\tAlerts: ", 9)) {
            const char *a = line + 9;
            if (strcmp(a, "none"))
                snprintf(p[cur].alerts, sizeof(p[cur].alerts), "%.63s", a);
        }
    }
}

void pr_alerts_text(const char *alerts, char *out, size_t n)
{
    static const struct { const char *k, *t; } map[] = {
        { "other-error", N_("the printer reports an error") }, { "media-empty", N_("out of paper") }, { "media-jam", N_("paper jam") },
        { "marker-supply-low", N_("ink is low") }, { "marker-supply-empty", N_("out of ink") }, { "toner-low", N_("toner is low") },
        { "toner-empty", N_("out of toner") }, { "cover-open", N_("a cover is open") }, { "offline", N_("the printer is offline") },
        { "cups-pki-expired", N_("the printer's certificate has expired") }, { "connecting-to-device", N_("connecting to the printer") },
    };
    size_t k = 0;
    if (n)
        out[0] = 0;
    for (const char *s = alerts; s && *s && k + 2 < n;) {
        size_t l = strcspn(s, ", ");
        for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
            if (strlen(map[i].k) <= l && !strncmp(s, map[i].k, strlen(map[i].k))) {
                k += (size_t)snprintf(out + k, n - k, "%s%s", k ? ", " : "", tr(map[i].t));
                break;
            }
        s += l + strspn(s + l, ", ");
    }
}
