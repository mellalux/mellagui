#include "srvcron.h"
#include "../src/lang.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *skip_blank(const char *p)
{
    while (*p == ' ' || *p == '\t')
        p++;
    return p;
}

/* The next word of a line (copied, at most n-1 bytes; the rest of a long one is dropped); the place after it. */
static const char *word(const char *p, char *out, size_t n)
{
    p = skip_blank(p);
    size_t k = 0;
    while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
        if (k + 1 < n)
            out[k++] = *p;
        p++;
    }
    out[k] = 0;
    return p;
}

int srv_cron_user_ok(const char *u)
{
    if (!*u || strlen(u) > 31)
        return 0;
    for (; *u; u++)
        if (!isalnum((unsigned char)*u) && *u != '_' && *u != '.' && *u != '-')
            return 0;
    return 1;
}

int srv_cron_when_ok(const char *w)
{
    if (!w || !*w)
        return 0;
    if (w[0] == '@')
        return !strcmp(w, "@reboot") || !strcmp(w, "@hourly") || !strcmp(w, "@daily") || !strcmp(w, "@weekly") || !strcmp(w, "@monthly") || !strcmp(w, "@yearly");
    int fields = 0, len = 0;
    for (const char *c = w;; c++) {
        if (*c == ' ' || !*c) {
            if (!len)
                return 0;                                               /* (two spaces, or one at an end) */
            fields++;
            len = 0;
            if (!*c)
                break;
        } else if (isdigit((unsigned char)*c) || *c == '*' || *c == '/' || *c == ',' || *c == '-') {
            len++;
        } else {
            return 0;
        }
    }
    return fields == 5;
}

int srv_cron_cmd_ok(const char *c)
{
    size_t n = c ? strlen(c) : 0;
    if (!n || n > 300 || c[0] == '#' || c[0] == ' ' || c[n - 1] == ' ' || c[n - 1] == '\\')
        return 0;
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)c[i] < 0x20 || c[i] == 0x7f)
            return 0;
        if (c[i] == '%' && (i == 0 || c[i - 1] != '\\'))
            return 0;
    }
    return 1;
}

static int hhmm(const char *s, int *h, int *m)
{
    char sep;
    int n = 0;
    if (sscanf(s, "%d%c%d%n", h, &sep, m, &n) != 3 || (sep != ':' && sep != '.') || s[n] || *h < 0 || *h > 23 || *m < 0 || *m > 59)
        return 0;
    return 1;
}

int srv_cron_when_make(const char *text, char *out, size_t n)
{
    char t[120], w1[24], w2[24], w3[24], rest[8];
    snprintf(t, sizeof(t), "%s", text ? text : "");
    for (char *c = t; *c; c++)
        *c = (char)tolower((unsigned char)*c);
    int h, m, k = sscanf(t, "%23s %23s %23s %7s", w1, w2, w3, rest);
    if (k == 1 && (!strcmp(w1, "hourly")))
        snprintf(out, n, "0 * * * *");
    else if (k == 1 && (!strcmp(w1, "reboot") || !strcmp(w1, "@reboot")))
        snprintf(out, n, "@reboot");
    else if (!strcmp(t, "at start-up") || !strcmp(t, "at startup"))
        snprintf(out, n, "@reboot");
    else if (k == 2 && !strcmp(w1, "daily") && hhmm(w2, &h, &m))
        snprintf(out, n, "%d %d * * *", m, h);
    else if (k == 3 && !strcmp(w1, "every") && (!strcmp(w3, "minutes") || !strcmp(w3, "minute")) && sscanf(w2, "%d%7s", &h, rest) == 1 && h >= 1 && h <= 59)
        snprintf(out, n, "*/%d * * * *", h);
    else if (k == 3 && !strcmp(w1, "weekly") && hhmm(w3, &h, &m)) {
        static const char *const FULL[] = { "sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday" };
        int d = -1;
        for (int i = 0; i < 7; i++)
            if (!strcmp(w2, FULL[i]) || (strlen(w2) == 3 && !strncmp(w2, FULL[i], 3)))
                d = i;
        if (d < 0)
            return 0;
        snprintf(out, n, "%d %d * * %d", m, h, d);
    } else if (srv_cron_when_ok(t))
        snprintf(out, n, "%s", t);
    else
        return 0;
    return 1;
}

unsigned srv_cron_hash(const char *line, size_t len)
{
    unsigned h = 2166136261u;                                           /* FNV-1a, of the first 399 bytes (what the parser keeps of a line) */
    for (size_t i = 0; i < len && i < 399 && line[i] != '\n'; i++)
        h = (h ^ (unsigned char)line[i]) * 16777619u;
    return h;
}

/* fixed: the person of a crontab of one's own (no column for the user); NULL: the system's, whose lines name the person */
static int parse(const char *text, size_t n, const char *file, const char *fixed, struct srv_cron *out, int max)
{
    int k = 0, lineno = 0;
    for (const char *l = text; l < text + n && k < max;) {
        size_t len = strcspn(l, "\n");
        if ((size_t)(l - text) + len > n)
            len = n - (size_t)(l - text);
        char line[400];
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), l);
        l += len + 1;
        lineno++;
        unsigned hash = srv_cron_hash(line, strlen(line));              /* (before the end of the command is trimmed in place) */
        const char *p = skip_blank(line);
        if (!*p || *p == '#' || *p == '\r')
            continue;
        char w[64], when[64] = "", user[32];
        const char *q = word(p, w, sizeof(w));
        if (strchr(w, '=') || !w[0])                                    /* MAILTO=root, PATH=... */
            continue;
        if (w[0] == '@') {
            snprintf(when, sizeof(when), "%s", w);
        } else {
            size_t at = 0;
            snprintf(when, sizeof(when), "%s", w);
            at = strlen(when);
            for (int f = 1; f < 5; f++) {
                q = word(q, w, sizeof(w));
                if (!w[0] || at + strlen(w) + 2 >= sizeof(when)) {
                    when[0] = 0;
                    break;
                }
                at += (size_t)snprintf(when + at, sizeof(when) - at, " %s", w);
            }
            if (!when[0])
                continue;
        }
        if (fixed) {
            snprintf(user, sizeof(user), "%s", fixed);
        } else {
            q = word(q, user, sizeof(user));
            if (!srv_cron_user_ok(user))
                continue;
        }
        q = skip_blank(q);
        char *cmd = (char *)q;
        size_t cl = strlen(cmd);
        while (cl && (cmd[cl - 1] == ' ' || cmd[cl - 1] == '\t' || cmd[cl - 1] == '\r'))
            cmd[--cl] = 0;
        if (!*cmd)
            continue;
        struct srv_cron *c = &out[k++];
        memset(c, 0, sizeof(*c));
        snprintf(c->file, sizeof(c->file), "%s", file);
        c->lineno = lineno;
        snprintf(c->when, sizeof(c->when), "%s", when);
        snprintf(c->user, sizeof(c->user), "%s", user);
        snprintf(c->cmd, sizeof(c->cmd), "%s", cmd);
        c->hash = hash;
    }
    return k;
}

int srv_cron_parse(const char *text, size_t n, const char *file, struct srv_cron *out, int max)
{
    return parse(text, n, file, NULL, out, max);
}

int srv_cron_parse_spool(const char *text, struct srv_cron *out, int max)
{
    int k = 0;
    const char *sec = NULL;
    char user[40] = "";
    for (const char *l = text; text && *l;) {
        size_t n = strcspn(l, "\n");
        if (n >= 3 && l[0] == '@' && l[1] == '@') {
            if (sec && k < max) {
                char file[100];
                snprintf(file, sizeof(file), tr("crontab of %s"), user);
                k += parse(sec, (size_t)(l - sec), file, user, out + k, max - k);
            }
            snprintf(user, sizeof(user), "%.*s", (int)(n - 2 < 31 ? n - 2 : 31), l + 2);
            sec = srv_cron_user_ok(user) ? l + n + (l[n] ? 1 : 0) : NULL;
        }
        l += n + (l[n] ? 1 : 0);
    }
    if (sec && k < max) {
        char file[100];
        snprintf(file, sizeof(file), tr("crontab of %s"), user);
        k += parse(sec, strlen(sec), file, user, out + k, max - k);
    }
    return k;
}

static int is_num(const char *s)
{
    if (!*s)
        return 0;
    for (; *s; s++)
        if (!isdigit((unsigned char)*s))
            return 0;
    return 1;
}

void srv_cron_describe(const char *when, char *out, size_t n)
{
    static const char *const DAYS[] = { N_("Sunday"), N_("Monday"), N_("Tuesday"), N_("Wednesday"), N_("Thursday"), N_("Friday"), N_("Saturday"), N_("Sunday") };
    if (!strcmp(when, "@reboot")) {
        snprintf(out, n, tr("at start-up"));
        return;
    }
    if (!strcmp(when, "@hourly")) {
        snprintf(out, n, tr("every hour"));
        return;
    }
    if (!strcmp(when, "@daily") || !strcmp(when, "@midnight")) {
        snprintf(out, n, tr("every day at 00:00"));
        return;
    }
    if (!strcmp(when, "@weekly")) {
        snprintf(out, n, tr("every Sunday at 00:00"));
        return;
    }
    if (!strcmp(when, "@monthly")) {
        snprintf(out, n, tr("on the 1st of every month at 00:00"));
        return;
    }
    if (!strcmp(when, "@yearly") || !strcmp(when, "@annually")) {
        snprintf(out, n, tr("every year on 1 January at 00:00"));
        return;
    }
    char f[5][24];
    if (sscanf(when, "%23s %23s %23s %23s %23s", f[0], f[1], f[2], f[3], f[4]) != 5) {
        snprintf(out, n, "%s", when);
        return;
    }
    int rest_star = !strcmp(f[2], "*") && !strcmp(f[3], "*");
    int m = is_num(f[0]) ? atoi(f[0]) : -1, h = is_num(f[1]) ? atoi(f[1]) : -1;
    if (rest_star && !strcmp(f[4], "*")) {
        if (!strcmp(f[0], "*") && !strcmp(f[1], "*")) {
            snprintf(out, n, tr("every minute"));
            return;
        }
        if (!strncmp(f[0], "*/", 2) && is_num(f[0] + 2) && !strcmp(f[1], "*")) {
            snprintf(out, n, tr("every %s minutes"), f[0] + 2);
            return;
        }
        if (m >= 0 && m < 60 && !strcmp(f[1], "*")) {
            snprintf(out, n, tr("every hour at :%02d"), m);
            return;
        }
        if (m >= 0 && m < 60 && !strncmp(f[1], "*/", 2) && is_num(f[1] + 2)) {
            snprintf(out, n, tr("every %s hours at :%02d"), f[1] + 2, m);
            return;
        }
        if (m >= 0 && m < 60 && h >= 0 && h < 24) {
            snprintf(out, n, tr("every day at %02d:%02d"), h, m);
            return;
        }
    }
    if (rest_star && m >= 0 && m < 60 && h >= 0 && h < 24 && is_num(f[4]) && atoi(f[4]) <= 7) {
        snprintf(out, n, tr("every %s at %02d:%02d"), tr(DAYS[atoi(f[4])]), h, m);
        return;
    }
    if (m >= 0 && m < 60 && h >= 0 && h < 24 && is_num(f[2]) && !strcmp(f[3], "*") && !strcmp(f[4], "*")) {
        snprintf(out, n, tr("on day %s of every month at %02d:%02d"), f[2], h, m);
        return;
    }
    snprintf(out, n, "%s", when);
}
