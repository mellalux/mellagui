/* srvufw.c - see srvufw.h */
#include "srvufw.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool srv_ufw_verb_ok(const char *v)
{
    return !strcmp(v, "allow") || !strcmp(v, "deny") || !strcmp(v, "limit") || !strcmp(v, "reject");
}

bool srv_ufw_port_ok(const char *port, const char *proto)
{
    bool tcpudp = !strcmp(proto, "tcp") || !strcmp(proto, "udp");
    if (!tcpudp && strcmp(proto, "any"))
        return false;
    const char *colon = strchr(port, ':');
    long a, b = 0;
    char *end;
    if (!*port || !isdigit((unsigned char)*port) || strlen(port) > 11)
        return false;
    a = strtol(port, &end, 10);
    if (colon) {
        if (end != colon || !tcpudp || !isdigit((unsigned char)colon[1]))
            return false;
        b = strtol(colon + 1, &end, 10);
    }
    return !*end && a >= 1 && a <= 65535 && (!colon || (b > a && b <= 65535));
}

bool srv_ufw_src_ok(const char *s)
{
    if (!strcmp(s, "any"))
        return true;
    unsigned o[4];
    int n = 0, bits = 32;
    if (strlen(s) > 18)
        return false;
    if (sscanf(s, "%3u.%3u.%3u.%3u%n", &o[0], &o[1], &o[2], &o[3], &n) != 4)
        return false;
    for (int i = 0; i < 4; i++)
        if (o[i] > 255)
            return false;
    for (const char *c = s; c < s + n; c++)
        if (!isdigit((unsigned char)*c) && *c != '.')
            return false;
    if (s[n] == '/') {
        char *end;
        if (!isdigit((unsigned char)s[n + 1]))
            return false;
        bits = (int)strtol(s + n + 1, &end, 10);
        if (*end || bits < 1 || bits > 32)
            return false;
    } else if (s[n]) {
        return false;
    }
    return true;
}

static void trim(char *s)
{
    size_t l = strlen(s);
    while (l && isspace((unsigned char)s[l - 1]))
        s[--l] = 0;
    size_t k = strspn(s, " ");
    memmove(s, s + k, strlen(s + k) + 1);
}

bool srv_ufw_parse(const char *text, struct srv_ufw *u)
{
    memset(u, 0, sizeof(*u));
    u->active = strstr(text, "Status: active") != NULL;
    for (const char *p = text; *p;) {
        size_t l = strcspn(p, "\n");
        char line[300];
        snprintf(line, sizeof(line), "%.*s", (int)(l < sizeof(line) - 1 ? l : sizeof(line) - 1), p);
        p += l + (p[l] ? 1 : 0);
        if (line[0] != '[' || u->n >= SRV_UFW_MAX)
            continue;
        char *close = strchr(line, ']');
        if (!close)
            continue;
        struct srv_ufw_rule *r = &u->r[u->n];
        memset(r, 0, sizeof(*r));
        r->num = atoi(line + 1);
        char *rest = close + 1;
        char *act = NULL;
        static const char *const words[] = { " ALLOW", " DENY", " REJECT", " LIMIT" };
        for (int i = 0; i < 4; i++) {
            char *f = strstr(rest, words[i]);
            if (f && (!act || f < act))
                act = f;
        }
        if (!act || r->num < 1)
            continue;
        snprintf(r->to, sizeof(r->to), "%.*s", (int)(act - rest < (long)sizeof(r->to) - 1 ? act - rest : (long)sizeof(r->to) - 1), rest);
        char *a = act + 1;
        size_t wl = strcspn(a, " ");
        char *from = a + wl;
        if (!strncmp(from, " IN ", 4) || !strncmp(from, " OUT ", 5) || !strncmp(from, " FWD ", 5)) {
            from++;
            from += strcspn(from, " ");
            wl = (size_t)(from - a);
        }
        snprintf(r->action, sizeof(r->action), "%.*s", (int)(wl < sizeof(r->action) - 1 ? wl : sizeof(r->action) - 1), a);
        snprintf(r->from, sizeof(r->from), "%s", from);
        trim(r->to);
        trim(r->from);
        r->v6 = strstr(r->to, "(v6)") || strstr(r->from, "(v6)");
        u->n++;
    }
    return true;
}
