#include "srvnfs.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool srv_nfs_path_ok(const char *p)
{
    size_t l = strlen(p);
    if (p[0] != '/' || l < 2 || l > 200 || p[l - 1] == '/' || strstr(p, "//") || strstr(p, "/../") || strstr(p, "/./") || (l > 3 && !strcmp(p + l - 3, "/..")))
        return false;
    for (const char *c = p; *c; c++)
        if (!(isalnum((unsigned char)*c) || strchr("/._-", *c)))
            return false;
    return true;
}

static bool host_ch(char c)
{
    return isalnum((unsigned char)c) || strchr("._:/*?[]@-", c);
}

/* One client "host" or "host(opts)": the host and the options (without the brackets); false when it is not one. */
static bool split_client(const char *tok, size_t tl, char *host, size_t hn, char *opts, size_t on, bool *has_opts)
{
    const char *par = memchr(tok, '(', tl);
    size_t hl = par ? (size_t)(par - tok) : tl;
    if (!hl || hl >= hn)
        return false;
    for (size_t i = 0; i < hl; i++)
        if (!host_ch(tok[i]))
            return false;
    memcpy(host, tok, hl);
    host[hl] = 0;
    opts[0] = 0;
    *has_opts = par != NULL;
    if (par) {
        if (tok[tl - 1] != ')' || tl - hl < 2)
            return false;
        size_t ol = tl - hl - 2;
        if (ol >= on)
            return false;
        for (size_t i = 0; i < ol; i++) {
            char c = par[1 + i];
            if (!(islower((unsigned char)c) || isdigit((unsigned char)c) || strchr("_=,.-", c)))
                return false;
        }
        memcpy(opts, par + 1, ol);
        opts[ol] = 0;
    }
    return true;
}

bool srv_nfs_who_ok(const char *w)
{
    int n = 0;
    if (strlen(w) > 190)
        return false;
    for (const char *p = w; *p;) {
        while (*p == ' ')
            p++;
        if (!*p)
            break;
        size_t tl = strcspn(p, " ");
        char host[100], opts[100];
        bool has;
        if (++n > 6 || !split_client(p, tl, host, sizeof(host), opts, sizeof(opts), &has))
            return false;
        p += tl;
    }
    return n >= 1;
}

/* Does the comma list hold the word? */
static bool has_word(const char *list, const char *word)
{
    size_t wl = strlen(word);
    for (const char *p = list; *p;) {
        size_t l = strcspn(p, ",");
        if (l == wl && !strncmp(p, word, wl))
            return true;
        p += l + (p[l] ? 1 : 0);
    }
    return false;
}

static void trim_line(const char *s, size_t n, const char **b, const char **e)
{
    *b = s;
    *e = s + n;
    while (*b < *e && (**b == ' ' || **b == '\t'))
        (*b)++;
    while (*e > *b && ((*e)[-1] == ' ' || (*e)[-1] == '\t' || (*e)[-1] == '\r'))
        (*e)--;
}

int srv_nfs_parse(const char *text, size_t n, struct srv_nfs_export *out, int max)
{
    int count = 0, lineno = 0;
    for (size_t i = 0; i < n && count < max;) {
        size_t e = i;
        while (e < n && text[e] != '\n')
            e++;
        lineno++;
        const char *b, *f;
        trim_line(text + i, e - i, &b, &f);
        i = e + 1;
        if (b >= f || *b == '#')
            continue;
        size_t pl = (size_t)strcspn(b, " \t");
        if (b + pl > f)
            pl = (size_t)(f - b);
        struct srv_nfs_export *x = &out[count++];
        memset(x, 0, sizeof(*x));
        snprintf(x->path, sizeof(x->path), "%.*s", (int)(pl < sizeof(x->path) - 1 ? pl : sizeof(x->path) - 1), b);
        x->lineno = lineno;
        int ro = 0, rw = 0;
        size_t k = 0;
        for (const char *p = b + pl; p < f;) {
            while (p < f && (*p == ' ' || *p == '\t'))
                p++;
            if (p >= f)
                break;
            size_t tl = (size_t)strcspn(p, " \t");
            if (p + tl > f)
                tl = (size_t)(f - p);
            if (k && k + 1 < sizeof(x->who))
                x->who[k++] = ' ';
            for (size_t j = 0; j < tl && k + 1 < sizeof(x->who); j++)
                x->who[k++] = p[j];
            char host[100], opts[100];
            bool has;
            char tok[200];
            snprintf(tok, sizeof(tok), "%.*s", (int)(tl < sizeof(tok) - 1 ? tl : sizeof(tok) - 1), p);
            if (split_client(tok, strlen(tok), host, sizeof(host), opts, sizeof(opts), &has) && has_word(opts, "ro") && !has_word(opts, "rw"))
                ro++;
            else
                rw++;
            p += tl;
        }
        x->who[k] = 0;
        x->ro = ro && !rw ? 1 : rw && !ro ? 0 : -1;
        if (!ro && !rw)
            x->ro = -1;
    }
    return count;
}

/* The text with one line replaced by `repl` (without its newline), or taken out when repl is NULL. */
static char *replace_line(const char *text, size_t n, int lineno, const char *repl, size_t *len)
{
    size_t rl = repl ? strlen(repl) : 0;
    char *o = malloc(n + rl + 2);
    if (!o)
        return NULL;
    size_t m = 0;
    int no = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && text[e] != '\n')
            e++;
        size_t next = e < n ? e + 1 : e;
        if (++no == lineno) {
            if (repl) {
                memcpy(o + m, repl, rl);
                m += rl;
                o[m++] = '\n';
            }
        } else {
            memcpy(o + m, text + i, next - i);
            m += next - i;
        }
        i = next;
    }
    o[m] = 0;
    *len = m;
    return o;
}

/* The text of the line `lineno` into out (without the newline); false when there is none. */
static bool get_line(const char *text, size_t n, int lineno, char *out, size_t on)
{
    int no = 0;
    for (size_t i = 0; i < n;) {
        size_t e = i;
        while (e < n && text[e] != '\n')
            e++;
        if (++no == lineno) {
            snprintf(out, on, "%.*s", (int)(e - i < on - 1 ? e - i : on - 1), text + i);
            return true;
        }
        i = e + 1;
    }
    return false;
}

/* One client with the ro / rw of the options set (ro < 0: left as it is, but a client without options gets the defaults). */
static void client_out(const char *tok, size_t tl, int ro, char *out, size_t on)
{
    char host[100], opts[100], list[160] = "";
    bool has;
    if (!split_client(tok, tl, host, sizeof(host), opts, sizeof(opts), &has)) {
        snprintf(out, on, "%.*s", (int)tl, tok);
        return;
    }
    if (ro < 0) {
        snprintf(out, on, "%s(%s)", host, has && opts[0] ? opts : SRV_NFS_DEFAULT_OPTS);
        return;
    }
    size_t k = 0;
    k += (size_t)snprintf(list, sizeof(list), "%s", ro ? "ro" : "rw");
    for (const char *p = opts; *p;) {
        size_t l = strcspn(p, ",");
        if (!((l == 2 && (!strncmp(p, "ro", 2) || !strncmp(p, "rw", 2)))) && k + l + 2 < sizeof(list)) {
            list[k++] = ',';
            memcpy(list + k, p, l);
            k += l;
            list[k] = 0;
        }
        p += l + (p[l] ? 1 : 0);
    }
    snprintf(out, on, "%s(%s)", host, list);
}

/* "PATH CLIENTS" with every client of `clients` (blank separated) put through client_out. */
static void build_line(const char *path, const char *clients, int ro, char *out, size_t on)
{
    size_t k = (size_t)snprintf(out, on, "%s", path);
    for (const char *p = clients; *p && k + 2 < on;) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            break;
        size_t tl = strcspn(p, " \t");
        char c[260];
        client_out(p, tl, ro, c, sizeof(c));
        k += (size_t)snprintf(out + k, on - k, " %s", c);
        p += tl;
    }
}

char *srv_nfs_set_ro(const char *text, size_t n, int lineno, int ro, size_t *len)
{
    char line[600];
    if (!get_line(text, n, lineno, line, sizeof(line)))
        return NULL;
    const char *b, *f;
    trim_line(line, strlen(line), &b, &f);
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%.*s", (int)(f - b), b);
    size_t pl = strcspn(tmp, " \t");
    char path[260], rest[600], out[800];
    snprintf(path, sizeof(path), "%.*s", (int)(pl < sizeof(path) - 1 ? pl : sizeof(path) - 1), tmp);
    snprintf(rest, sizeof(rest), "%s", tmp + pl);
    build_line(path, rest, ro ? 1 : 0, out, sizeof(out));
    return replace_line(text, n, lineno, out, len);
}

char *srv_nfs_set(const char *text, size_t n, int lineno, const char *path, const char *who, size_t *len)
{
    char out[800];
    if (!srv_nfs_path_ok(path) || !srv_nfs_who_ok(who))
        return NULL;
    build_line(path, who, -1, out, sizeof(out));
    return replace_line(text, n, lineno, out, len);
}

char *srv_nfs_add(const char *text, size_t n, const char *path, const char *who, size_t *len)
{
    char line[800];
    if (!srv_nfs_path_ok(path) || !srv_nfs_who_ok(who))
        return NULL;
    build_line(path, who, -1, line, sizeof(line));
    size_t ll = strlen(line);
    char *o = malloc(n + ll + 3);
    if (!o)
        return NULL;
    memcpy(o, text, n);
    size_t m = n;
    if (m && o[m - 1] != '\n')
        o[m++] = '\n';
    memcpy(o + m, line, ll);
    m += ll;
    o[m++] = '\n';
    o[m] = 0;
    *len = m;
    return o;
}

char *srv_nfs_remove(const char *text, size_t n, int lineno, size_t *len)
{
    return replace_line(text, n, lineno, NULL, len);
}
