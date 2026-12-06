#include "srvapt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool srv_apt_name_ok(const char *n)
{
    size_t l = strlen(n);
    if (!l || l > 63 || !((n[0] >= 'a' && n[0] <= 'z') || (n[0] >= '0' && n[0] <= '9')))
        return false;
    for (const char *c = n; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9') || *c == '+' || *c == '-' || *c == '.' || *c == ':'))
            return false;
    return true;
}

static struct srv_pkg *add(struct srv_apt_list *l)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 32;
        struct srv_pkg *p = realloc(l->p, (size_t)cap * sizeof(*p));
        if (!p)
            return NULL;
        l->p = p;
        l->cap = cap;
    }
    memset(&l->p[l->n], 0, sizeof(l->p[0]));
    return &l->p[l->n++];
}

static void copy(char *to, size_t n, const char *s, size_t len)
{
    snprintf(to, n, "%.*s", (int)(len < n - 1 ? len : n - 1), s);
}

bool srv_apt_parse(const char *text, struct srv_apt_list *l)
{
    memset(l, 0, sizeof(*l));
    bool apt = false, in_kept = false;
    for (const char *s = text; *s;) {
        size_t len = strcspn(s, "\n");
        char line[400];
        copy(line, sizeof(line), s, len);
        s += len + (s[len] ? 1 : 0);
        if (!strncmp(line, "Inst ", 5)) {
            apt = true;
            in_kept = false;
            char *name = line + 5, *sp = strchr(name, ' ');
            if (!sp)
                continue;
            *sp = 0;
            if (!srv_apt_name_ok(name))
                continue;
            const char *rest = sp + 1, *from = NULL, *flen_end = NULL;
            if (*rest == '[') {
                from = rest + 1;
                flen_end = strchr(from, ']');
                rest = flen_end ? flen_end + 1 : rest;
            }
            const char *open = strchr(rest, '(');
            if (!from) {                                                /* a package that is new, not an update */
                l->news++;
                continue;
            }
            struct srv_pkg *p = add(l);
            if (!p)
                break;
            copy(p->name, sizeof(p->name), name, strlen(name));
            copy(p->from, sizeof(p->from), from, flen_end ? (size_t)(flen_end - from) : strlen(from));
            if (open) {
                const char *v = open + 1, *e = v + strcspn(v, " )");
                copy(p->to, sizeof(p->to), v, (size_t)(e - v));
                const char *suite = e + (*e == ' ' ? 1 : 0), *se = suite + strcspn(suite, " ,)");
                copy(p->suite, sizeof(p->suite), suite, (size_t)(se - suite));
                p->security = strstr(open, "-security") || strstr(open, "Security");
            }
            if (p->security)
                l->security++;
        } else if (!strncmp(line, "Remv ", 5)) {
            apt = true;
            l->removes++;
        } else if (!strncmp(line, "The following packages have been kept back", 42)) {
            apt = true;
            in_kept = true;
        } else if (in_kept && line[0] == ' ') {
            for (char *w = strtok(line, " "); w; w = strtok(NULL, " ")) {
                if (!srv_apt_name_ok(w))
                    continue;
                char **k = realloc(l->kept, (size_t)(l->nkept + 1) * sizeof(*k));
                if (!k)
                    break;
                l->kept = k;
                l->kept[l->nkept++] = strdup(w);
            }
        } else {
            in_kept = false;
            if (!strncmp(line, "Reading package lists", 21) || !strncmp(line, "Building dependency tree", 24) || strstr(line, "newly installed"))
                apt = true;
        }
    }
    return apt;
}

void srv_apt_free(struct srv_apt_list *l)
{
    for (int i = 0; i < l->nkept; i++)
        free(l->kept[i]);
    free(l->kept);
    free(l->p);
    memset(l, 0, sizeof(*l));
}

void srv_apt_log(const char *text, struct srv_apt_state *st)
{
    memset(st, 0, sizeof(*st));
    st->status = -1;
    bool first = true;
    for (const char *s = text; *s;) {
        size_t len = strcspn(s, "\n");
        char line[300];
        copy(line, sizeof(line), s, len);
        s += len + (s[len] ? 1 : 0);
        int a;
        char v[16];
        if (!strncmp(line, "== start ", 9) && sscanf(line + 9, "%d %15s", &a, v) == 2) {
            st->started = true;
            st->pid = a;
            snprintf(st->verb, sizeof(st->verb), "%s", v);
            st->over = false;
            st->status = -1;
            st->lines = 0;
        } else if (!strncmp(line, "== exit ", 8) && sscanf(line + 8, "%d", &a) == 1) {
            st->over = true;
            st->status = a;
        } else if (st->started) {
            st->lines++;
        }
        first = false;
    }
    (void)first;
}

void srv_apt_tail(const char *text, int max, char *out, size_t n)
{
    out[0] = 0;
    const char *lines[64];
    size_t lens[64];
    int count = 0;
    for (const char *s = text; *s;) {
        size_t len = strcspn(s, "\n");
        if (strncmp(s, "== ", 3) && len) {
            if (count == 64 || count == max) {                          /* (a ring: the oldest goes) */
                memmove(lines, lines + 1, sizeof(lines[0]) * (size_t)(count - 1));
                memmove(lens, lens + 1, sizeof(lens[0]) * (size_t)(count - 1));
                count--;
            }
            lines[count] = s;
            lens[count++] = len;
        }
        s += len + (s[len] ? 1 : 0);
    }
    size_t k = 0;
    for (int i = 0; i < count && k + 2 < n; i++) {
        size_t l = lens[i] < 240 ? lens[i] : 240;
        k += (size_t)snprintf(out + k, n - k, "%.*s\n", (int)l, lines[i]);
    }
}
