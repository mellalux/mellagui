#include "srvcron.h"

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
                snprintf(file, sizeof(file), "crontab of %s", user);
                k += parse(sec, (size_t)(l - sec), file, user, out + k, max - k);
            }
            snprintf(user, sizeof(user), "%.*s", (int)(n - 2 < 31 ? n - 2 : 31), l + 2);
            sec = srv_cron_user_ok(user) ? l + n + (l[n] ? 1 : 0) : NULL;
        }
        l += n + (l[n] ? 1 : 0);
    }
    if (sec && k < max) {
        char file[100];
        snprintf(file, sizeof(file), "crontab of %s", user);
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
    static const char *const DAYS[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday" };
    if (!strcmp(when, "@reboot")) {
        snprintf(out, n, "at start-up");
        return;
    }
    if (!strcmp(when, "@hourly")) {
        snprintf(out, n, "every hour");
        return;
    }
    if (!strcmp(when, "@daily") || !strcmp(when, "@midnight")) {
        snprintf(out, n, "every day at 00:00");
        return;
    }
    if (!strcmp(when, "@weekly")) {
        snprintf(out, n, "every Sunday at 00:00");
        return;
    }
    if (!strcmp(when, "@monthly")) {
        snprintf(out, n, "on the 1st of every month at 00:00");
        return;
    }
    if (!strcmp(when, "@yearly") || !strcmp(when, "@annually")) {
        snprintf(out, n, "every year on 1 January at 00:00");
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
            snprintf(out, n, "every minute");
            return;
        }
        if (!strncmp(f[0], "*/", 2) && is_num(f[0] + 2) && !strcmp(f[1], "*")) {
            snprintf(out, n, "every %s minutes", f[0] + 2);
            return;
        }
        if (m >= 0 && m < 60 && !strcmp(f[1], "*")) {
            snprintf(out, n, "every hour at :%02d", m);
            return;
        }
        if (m >= 0 && m < 60 && !strncmp(f[1], "*/", 2) && is_num(f[1] + 2)) {
            snprintf(out, n, "every %s hours at :%02d", f[1] + 2, m);
            return;
        }
        if (m >= 0 && m < 60 && h >= 0 && h < 24) {
            snprintf(out, n, "every day at %02d:%02d", h, m);
            return;
        }
    }
    if (rest_star && m >= 0 && m < 60 && h >= 0 && h < 24 && is_num(f[4]) && atoi(f[4]) <= 7) {
        snprintf(out, n, "every %s at %02d:%02d", DAYS[atoi(f[4])], h, m);
        return;
    }
    if (m >= 0 && m < 60 && h >= 0 && h < 24 && is_num(f[2]) && !strcmp(f[3], "*") && !strcmp(f[4], "*")) {
        snprintf(out, n, "on day %s of every month at %02d:%02d", f[2], h, m);
        return;
    }
    snprintf(out, n, "%s", when);
}
