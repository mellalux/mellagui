/* srvsmb.c - see srvsmb.h */
#include "srvsmb.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "srvrules.h"
#include "../src/lang.h"

struct line {
    const char *s;
    size_t n;                           /* without the newline */
};

/* The key of a line "  Key Name = value", folded (lower case, no blanks); `v` the start of the value. false: not a setting. */
static bool line_key(const struct line *l, char *key, size_t kn, const char **v, size_t *vn)
{
    const char *p = l->s, *e = l->s + l->n;
    while (p < e && (*p == ' ' || *p == '\t'))
        p++;
    if (p >= e || *p == '#' || *p == ';' || *p == '[')
        return false;
    const char *eq = memchr(p, '=', (size_t)(e - p));
    if (!eq)
        return false;
    size_t k = 0;
    for (const char *c = p; c < eq && k + 1 < kn; c++)
        if (*c != ' ' && *c != '\t')
            key[k++] = (char)tolower((unsigned char)*c);
    key[k] = 0;
    const char *b = eq + 1;
    while (b < e && (*b == ' ' || *b == '\t'))
        b++;
    const char *f = e;
    while (f > b && (f[-1] == ' ' || f[-1] == '\t' || f[-1] == '\r'))
        f--;
    *v = b;
    *vn = (size_t)(f - b);
    return true;
}

/* "[name]" -> name (trimmed). false: not a section line. */
static bool line_section(const struct line *l, char *name, size_t nn)
{
    const char *p = l->s, *e = l->s + l->n;
    while (p < e && (*p == ' ' || *p == '\t'))
        p++;
    if (p >= e || *p != '[')
        return false;
    const char *c = memchr(p, ']', (size_t)(e - p));
    if (!c)
        return false;
    p++;
    while (p < c && *p == ' ')
        p++;
    const char *f = c;
    while (f > p && f[-1] == ' ')
        f--;
    snprintf(name, nn, "%.*s", (int)(f - p), p);
    return true;
}

static int split(const char *text, size_t n, struct line **out)
{
    int cnt = 0, cap = 64;
    struct line *l = malloc((size_t)cap * sizeof(*l));
    size_t i = 0;
    while (l && i < n) {
        const char *nl = memchr(text + i, '\n', n - i);
        size_t len = nl ? (size_t)(nl - (text + i)) : n - i;
        if (cnt == cap) {
            cap *= 2;
            struct line *g = realloc(l, (size_t)cap * sizeof(*l));
            if (!g) {
                free(l);
                return -1;
            }
            l = g;
        }
        l[cnt].s = text + i;
        l[cnt].n = len;
        cnt++;
        i += len + (nl ? 1 : 0);
    }
    *out = l;
    return l ? cnt : -1;
}

static bool same_name(const char *a, const char *b)
{
    return !strcasecmp(a, b);
}

static bool special(const char *n)
{
    return same_name(n, "global") || same_name(n, "printers") || same_name(n, "print$");
}

static int boolean(const char *v, size_t n)
{
    char b[8];
    snprintf(b, sizeof(b), "%.*s", (int)(n < 7 ? n : 7), v);
    if (!strcasecmp(b, "yes") || !strcasecmp(b, "true") || !strcmp(b, "1"))
        return 1;
    if (!strcasecmp(b, "no") || !strcasecmp(b, "false") || !strcmp(b, "0"))
        return 0;
    return -1;
}

int srv_smb_parse(const char *text, size_t n, struct srv_smb_share *out, int max)
{
    struct line *ls;
    int nl = split(text, n, &ls), cnt = 0;
    if (nl < 0)
        return 0;
    struct srv_smb_share *cur = NULL;
    for (int i = 0; i < nl; i++) {
        char name[64], key[64];
        const char *v;
        size_t vn;
        if (line_section(&ls[i], name, sizeof(name))) {
            cur = NULL;
            if (!special(name) && cnt < max) {
                cur = &out[cnt++];
                memset(cur, 0, sizeof(*cur));
                snprintf(cur->name, sizeof(cur->name), "%.47s", name);
                cur->ro = cur->guest = cur->browse = -1;
            }
        } else if (cur && line_key(&ls[i], key, sizeof(key), &v, &vn)) {
            if (!strcmp(key, "path"))
                snprintf(cur->path, sizeof(cur->path), "%.*s", (int)vn, v);
            else if (!strcmp(key, "comment"))
                snprintf(cur->comment, sizeof(cur->comment), "%.*s", (int)vn, v);
            else if (!strcmp(key, "validusers"))
                snprintf(cur->users, sizeof(cur->users), "%.*s", (int)vn, v);
            else if (!strcmp(key, "readonly"))
                cur->ro = boolean(v, vn);
            else if (!strcmp(key, "writable") || !strcmp(key, "writeable") || !strcmp(key, "writeok")) {
                int b = boolean(v, vn);
                cur->ro = b < 0 ? -1 : !b;
            } else if (!strcmp(key, "guestok") || !strcmp(key, "public"))
                cur->guest = boolean(v, vn);
            else if (!strcmp(key, "browseable") || !strcmp(key, "browsable"))
                cur->browse = boolean(v, vn);
        }
    }
    free(ls);
    return cnt;
}

/* The folded names a key goes by. */
static bool key_is(const char *folded, const char *want)
{
    if (!strcmp(want, "readonly"))
        return !strcmp(folded, "readonly") || !strcmp(folded, "writable") || !strcmp(folded, "writeable") || !strcmp(folded, "writeok");
    if (!strcmp(want, "guestok"))
        return !strcmp(folded, "guestok") || !strcmp(folded, "public");
    if (!strcmp(want, "browseable"))
        return !strcmp(folded, "browseable") || !strcmp(folded, "browsable");
    return !strcmp(folded, want);
}

static void fold(const char *key, char *out, size_t n)
{
    size_t k = 0;
    for (; *key && k + 1 < n; key++)
        if (*key != ' ')
            out[k++] = (char)tolower((unsigned char)*key);
    out[k] = 0;
}

/* The lines but [from, to). */
static char *cut(struct line *ls, int nl, int from, int to, size_t *len)
{
    size_t cap = 1;
    for (int i = 0; i < nl; i++)
        cap += ls[i].n + 1;
    char *o = malloc(cap);
    if (!o)
        return NULL;
    size_t k = 0;
    for (int i = 0; i < nl; i++) {
        if (i >= from && i < to)
            continue;
        memcpy(o + k, ls[i].s, ls[i].n);
        k += ls[i].n;
        o[k++] = '\n';
    }
    o[k] = 0;
    *len = k;
    return o;
}

char *srv_smb_set(const char *text, size_t n, const char *share, const char *key, const char *value, size_t *len)
{
    struct line *ls;
    int nl = split(text, n, &ls), from = -1, first = -1, last_key = -1;
    if (nl < 0)
        return NULL;
    char want[64];
    fold(key, want, sizeof(want));
    char *removed = calloc((size_t)nl + 1, 1);
    for (int i = 0; i < nl && removed; i++) {
        char name[64], k[64];
        const char *v;
        size_t vn;
        if (line_section(&ls[i], name, sizeof(name))) {
            if (from >= 0)
                break;
            if (same_name(name, share))
                from = i;
        } else if (from >= 0 && line_key(&ls[i], k, sizeof(k), &v, &vn)) {
            last_key = i;
            if (key_is(k, want)) {
                if (first < 0)
                    first = i;
                else
                    removed[i] = 1;
            }
        }
    }
    if (from < 0 || !removed) {
        free(ls);
        free(removed);
        return NULL;
    }
    char newline[400];
    snprintf(newline, sizeof(newline), "    %s = %s\n", key, value ? value : "");
    size_t cap = n + sizeof(newline) + 8, k = 0;
    char *o = malloc(cap);
    if (!o) {
        free(ls);
        free(removed);
        return NULL;
    }
    int at = first >= 0 ? first : last_key >= 0 ? last_key : from;
    for (int i = 0; i < nl; i++) {
        bool drop = removed[i] || (i == first && !value);
        if (i == first && value) {
            const char *p = ls[i].s;                                    /* (the same indent as the line had) */
            size_t ind = 0;
            while (ind < ls[i].n && (p[ind] == ' ' || p[ind] == '\t'))
                ind++;
            memcpy(o + k, p, ind);
            k += ind;
            k += (size_t)snprintf(o + k, cap - k, "%s = %s\n", key, value);
            continue;
        }
        if (!drop) {
            memcpy(o + k, ls[i].s, ls[i].n);
            k += ls[i].n;
            o[k++] = '\n';
        }
        if (i == at && first < 0 && value)
            k += (size_t)snprintf(o + k, cap - k, "%s", newline);
    }
    o[k] = 0;
    *len = k;
    free(ls);
    free(removed);
    return o;
}

char *srv_smb_add(const char *text, size_t n, const struct srv_smb_share *s, size_t *len)
{
    char sec[1024];
    int k = snprintf(sec, sizeof(sec), "[%s]\n", s->name);
    if (s->comment[0])
        k += snprintf(sec + k, sizeof(sec) - (size_t)k, "    comment = %s\n", s->comment);
    k += snprintf(sec + k, sizeof(sec) - (size_t)k, "    path = %s\n    read only = %s\n    guest ok = %s\n    browseable = yes\n", s->path, s->ro == 0 ? "no" : "yes",
                  s->guest == 1 ? "yes" : "no");
    if (s->users[0])
        k += snprintf(sec + k, sizeof(sec) - (size_t)k, "    valid users = %s\n", s->users);
    char *o = malloc(n + (size_t)k + 4);
    if (!o)
        return NULL;
    memcpy(o, text, n);
    size_t m = n;
    if (m && o[m - 1] != '\n')
        o[m++] = '\n';
    if (m)
        o[m++] = '\n';
    memcpy(o + m, sec, (size_t)k);
    m += (size_t)k;
    o[m] = 0;
    *len = m;
    return o;
}

char *srv_smb_remove(const char *text, size_t n, const char *share, size_t *len)
{
    struct line *ls;
    int nl = split(text, n, &ls), from = -1, to = nl;
    if (nl < 0)
        return NULL;
    for (int i = 0; i < nl; i++) {
        char name[64];
        if (line_section(&ls[i], name, sizeof(name))) {
            if (from >= 0) {
                to = i;
                break;
            }
            if (same_name(name, share))
                from = i;
        }
    }
    if (from < 0) {
        free(ls);
        return NULL;
    }
    while (from > 0 && ls[from - 1].n == 0)                             /* (the blank line above goes with it) */
        from--;
    char *o = cut(ls, nl, from, to, len);
    free(ls);
    return o;
}

bool srv_smb_name_ok(const char *n)
{
    size_t l = strlen(n);
    if (!l || l > 40 || special(n) || same_name(n, "homes"))
        return false;
    for (const char *c = n; *c; c++)
        if (!isalnum((unsigned char)*c) && !strchr("._-", *c))
            return false;
    return true;
}

bool srv_smb_path_ok(const char *p)
{
    size_t l = strlen(p);
    if (l < 2 || l > 200 || p[0] != '/' || strstr(p, ".."))
        return false;
    for (const char *c = p; *c; c++)
        if (!isalnum((unsigned char)*c) && !strchr("/._-", *c))
            return false;
    return true;
}

bool srv_smb_comment_ok(const char *c)
{
    if (strlen(c) > 80)
        return false;
    for (; *c; c++)
        if ((unsigned char)*c < ' ' || *c == ';' || *c == '#' || *c == '[' || *c == ']' || *c == '=')
            return false;
    return true;
}

bool srv_smb_users_ok(const char *u)
{
    if (strlen(u) > 150)
        return false;
    char buf[160];
    snprintf(buf, sizeof(buf), "%s", u);
    char *sv;
    for (char *w = strtok_r(buf, " ", &sv); w; w = strtok_r(NULL, " ", &sv))
        if (!srv_name_ok(w[0] == '@' ? w + 1 : w))
            return false;
    return true;
}
