/*
 * feeds.c - news feeds (feeds.h).
 */
#include "feeds.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "mailmsg.h"

#define DOC_MAX (5u << 20)
#define READ_MAX 8000

/* ---- where things are ---- */

static bool where(const char *env, const char *fallback, const char *name, char *out, size_t n)
{
    const char *x = getenv(env), *h = getenv("HOME");
    int k = x && x[0] == '/' ? snprintf(out, n, "%s/mellagui/%s", x, name) : h && h[0] == '/' ? snprintf(out, n, "%s/%s/mellagui/%s", h, fallback, name) : -1;
    return k > 0 && (size_t)k < n;
}

static void make_dirs(const char *path)
{
    char d[PATH_MAX];
    snprintf(d, sizeof(d), "%s", path);
    for (char *p = d + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(d, 0700);
            *p = '/';
        }
}

static void write_whole(const char *path, const char *data, size_t len)
{
    char tmp[PATH_MAX + 16];
    make_dirs(path);
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
        return;
    bool ok = write(fd, data, len) == (ssize_t)len;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp, path) < 0)
        unlink(tmp);
}

static char *read_whole(const char *path, size_t *len)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    struct stat st;
    char *d = NULL;
    if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && (uint64_t)st.st_size <= DOC_MAX && (d = malloc((size_t)st.st_size + 1))) {
        ssize_t r = read(fd, d, (size_t)st.st_size);
        *len = r > 0 ? (size_t)r : 0;
        d[*len] = 0;
    }
    if (fd >= 0)
        close(fd);
    return d;
}

static uint64_t hash(uint64_t h, const char *s)
{
    for (; *s; s++)
        h = (h ^ (unsigned char)*s) * 1099511628211ull;
    return h;
}

static bool cache_path(const char *url, char *out, size_t n)
{
    char name[64];
    snprintf(name, sizeof(name), "feeds/%016llx.xml", (unsigned long long)hash(14695981039346656037ull, url));
    return where("XDG_CACHE_HOME", ".cache", name, out, n);
}

/* ---- the XML, as much of it as a feed needs ---- */

struct elem {
    const char *name;                   /* without the prefix */
    size_t nn;
    const char *full;                   /* with it */
    size_t fn;
    const char *attrs, *attrs_end;
    const char *in, *in_end;            /* what is between the tags */
};

/* Past a comment, CDATA block or "<!...>" / "<?...>" that starts at p; p itself when it is none. */
static const char *skip_special(const char *p, const char *end)
{
    const char *stop = NULL;
    if (end - p >= 4 && !memcmp(p, "<!--", 4))
        stop = "-->";
    else if (end - p >= 9 && !memcmp(p, "<![CDATA[", 9))
        stop = "]]>";
    else if (end - p >= 2 && (p[1] == '!' || p[1] == '?'))
        stop = ">";
    if (!stop)
        return p;
    size_t l = strlen(stop);
    for (const char *s = p + 2; s + l <= end; s++)
        if (!memcmp(s, stop, l))
            return s + l;
    return end;
}

static const char *close_of_tag(const char *p, const char *end)
{
    char q = 0;
    for (; p < end; p++)
        if (q)
            q = *p == q ? 0 : q;
        else if (*p == '"' || *p == '\'')
            q = *p;
        else if (*p == '>')
            return p;
    return NULL;
}

/* The next element inside [*at, end): its children are not looked at. */
static bool next_elem(const char **at, const char *end, struct elem *e)
{
    const char *p = *at;
    while (p < end) {
        if (*p != '<') {
            p++;
            continue;
        }
        const char *s = skip_special(p, end);
        if (s != p) {
            p = s;
            continue;
        }
        const char *n = p + 1;
        if (n >= end || *n == '/') {
            p++;
            continue;
        }
        const char *gt = close_of_tag(n, end);
        if (!gt)
            break;
        const char *ne = n;
        while (ne < gt && !strchr(" \t\r\n/", *ne))
            ne++;
        e->full = n;
        e->fn = (size_t)(ne - n);
        const char *colon = memchr(n, ':', e->fn);
        e->name = colon ? colon + 1 : n;
        e->nn = (size_t)(ne - e->name);
        e->attrs = ne;
        e->attrs_end = gt;
        if (gt[-1] == '/') {                                    /* <x/> */
            e->in = e->in_end = gt;
            *at = gt + 1;
            return true;
        }
        e->in = gt + 1;
        int depth = 1;
        const char *q = gt + 1;
        while (q < end) {
            if (*q != '<') {
                q++;
                continue;
            }
            const char *sk = skip_special(q, end);
            if (sk != q) {
                q = sk;
                continue;
            }
            bool shut = q + 1 < end && q[1] == '/';
            const char *m = q + 1 + shut;
            const char *g = close_of_tag(m, end);
            if (!g)
                break;
            if ((size_t)(end - m) > e->fn && !memcmp(m, e->full, e->fn) && strchr(" \t\r\n/>", m[e->fn])) {
                if (shut && !--depth) {
                    e->in_end = q;
                    *at = g + 1;
                    return true;
                }
                if (!shut && g[-1] != '/')
                    depth++;
            }
            q = g + 1;
        }
        e->in_end = end;                                        /* never closed: the rest is in it */
        *at = end;
        return true;
    }
    *at = end;
    return false;
}

static bool is_named(const struct elem *e, const char *name) { return e->nn == strlen(name) && !strncasecmp(e->name, name, e->nn); }

static int put_utf8(uint32_t c, char *o)
{
    if (c < 0x80) {
        o[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        o[0] = (char)(0xc0 | c >> 6);
        o[1] = (char)(0x80 | (c & 63));
        return 2;
    }
    if (c < 0x10000) {
        o[0] = (char)(0xe0 | c >> 12);
        o[1] = (char)(0x80 | ((c >> 6) & 63));
        o[2] = (char)(0x80 | (c & 63));
        return 3;
    }
    o[0] = (char)(0xf0 | c >> 18);
    o[1] = (char)(0x80 | ((c >> 12) & 63));
    o[2] = (char)(0x80 | ((c >> 6) & 63));
    o[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* The words of an element: entities read once, CDATA as it stands, markup (Atom's xhtml) kept. malloc'd. */
static char *content(const struct elem *e)
{
    size_t n = (size_t)(e->in_end - e->in);
    char *out = malloc(n + 8);
    if (!out)
        return NULL;
    size_t o = 0;
    for (const char *p = e->in; p < e->in_end;) {
        if (e->in_end - p >= 9 && !memcmp(p, "<![CDATA[", 9)) {
            const char *s = p + 9, *stop = s;
            while (stop + 3 <= e->in_end && memcmp(stop, "]]>", 3))
                stop++;
            if (stop + 3 > e->in_end)
                stop = e->in_end;
            memcpy(out + o, s, (size_t)(stop - s));
            o += (size_t)(stop - s);
            p = stop + 3 <= e->in_end ? stop + 3 : e->in_end;
            continue;
        }
        uint32_t cp;
        size_t used = *p == '&' ? mm_entity(p, (size_t)(e->in_end - p), &cp) : 0;
        if (used && cp) {
            if (o + 8 <= n + 8)
                o += (size_t)put_utf8(cp, out + o);             /* (never longer than the entity) */
            p += used;
        } else {
            out[o++] = *p++;
        }
    }
    while (o && isspace((unsigned char)out[o - 1]))
        o--;
    out[o] = 0;
    size_t lead = strspn(out, " \t\r\n");
    memmove(out, out + lead, o - lead + 1);
    return out;
}

static bool attr_of(const struct elem *e, const char *name, char *out, size_t cap)
{
    size_t nl = strlen(name);
    for (const char *p = e->attrs; p + nl + 2 < e->attrs_end; p++) {
        if (strncasecmp(p, name, nl) || p[nl] != '=' || !(p == e->attrs || isspace((unsigned char)p[-1])) || (p[nl + 1] != '"' && p[nl + 1] != '\''))
            continue;
        const char *v = p + nl + 2, *q = memchr(v, p[nl + 1], (size_t)(e->attrs_end - v));
        if (!q)
            return false;
        struct elem tmp = { .in = v, .in_end = q };
        char *d = content(&tmp);
        snprintf(out, cap, "%s", d ? d : "");
        free(d);
        return true;
    }
    return false;
}

/* "2026-12-14T10:30:00+02:00" (Atom, dc:date) or the RFC 822 form of RSS. */
static time_t feed_date(const char *s)
{
    int y, mo, d, h = 0, mi = 0, se = 0, n = 0;
    if (sscanf(s, "%d-%d-%d%n", &y, &mo, &d, &n) == 3 && y > 1900 && mo >= 1 && mo <= 12) {
        const char *p = s + n;
        int m = 0;
        if ((*p == 'T' || *p == ' ') && sscanf(p + 1, "%d:%d%n", &h, &mi, &m) == 2) {
            p += 1 + m;
            if (*p == ':' && sscanf(p + 1, "%d%n", &se, &m) == 1)
                p += 1 + m;
            while (*p == '.' || isdigit((unsigned char)*p))
                p++;
        }
        struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = se };
        time_t t = timegm(&tm);
        int oh = 0, om = 0;
        if ((*p == '+' || *p == '-') && sscanf(p + 1, "%2d:%2d", &oh, &om) >= 1)
            t -= (*p == '+' ? 1 : -1) * (oh * 3600 + om * 60);
        return t < 0 ? 0 : t;
    }
    return mm_date(s);
}

static void item_free(struct fd_item *it)
{
    free(it->title);
    free(it->link);
    free(it->author);
    free(it->html);
}

static void items_free(struct fd_item *it, int n)
{
    for (int i = 0; i < n; i++)
        item_free(&it[i]);
    free(it);
}

static bool web(const char *u) { return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8); }

static void one_item(const struct fd_feed *f, const struct elem *item, struct fd_item *it)
{
    memset(it, 0, sizeof(*it));
    char *guid = NULL, *brief = NULL, *full = NULL;
    const char *at = item->in;
    struct elem e;
    while (next_elem(&at, item->in_end, &e)) {
        char **into = NULL;
        if (is_named(&e, "title") && !it->title)
            into = &it->title;
        else if ((is_named(&e, "guid") || is_named(&e, "id")) && !guid)
            into = &guid;
        else if ((is_named(&e, "description") || is_named(&e, "summary")) && !brief)
            into = &brief;
        else if ((is_named(&e, "encoded") || is_named(&e, "content")) && !full && e.in_end > e.in)
            into = &full;                                       /* (media:content is empty) */
        else if (is_named(&e, "link")) {
            char href[1000] = "", rel[40] = "alternate";
            attr_of(&e, "rel", rel, sizeof(rel));
            if (attr_of(&e, "href", href, sizeof(href))) {
                if (!it->link && !strcmp(rel, "alternate") && web(href))
                    it->link = strdup(href);
            } else if (!it->link) {
                char *t = content(&e);
                if (t && web(t))
                    it->link = t;
                else
                    free(t);
            }
        } else if ((is_named(&e, "author") || is_named(&e, "creator")) && !it->author) {
            const char *in = e.in;
            struct elem k;
            bool named = false;
            while (!named && next_elem(&in, e.in_end, &k))      /* Atom: <author><name> */
                if (is_named(&k, "name")) {
                    it->author = content(&k);
                    named = true;
                }
            if (!named)
                it->author = content(&e);
        } else if ((is_named(&e, "pubDate") || is_named(&e, "date") || is_named(&e, "published") || is_named(&e, "updated")) && (!it->date || is_named(&e, "published"))) {
            char *t = content(&e);
            time_t d = t ? feed_date(t) : 0;
            if (d)
                it->date = d;
            free(t);
        }
        if (into)
            *into = content(&e);
    }
    it->html = full ? full : brief;
    if (full)
        free(brief);
    char **all[] = { &it->title, &it->link, &it->author, &it->html };
    for (int i = 0; i < 4; i++)
        if (!*all[i])
            *all[i] = strdup("");
    const char *key = guid && *guid ? guid : it->link && *it->link ? it->link : it->title ? it->title : "";
    it->id = hash(hash(14695981039346656037ull, f->url), key);
    free(guid);
}

bool feeds_parse(struct fd_feed *f, const char *data, size_t len)
{
    /* the character set the document names */
    char *conv = NULL, cs[40] = "";
    const char *decl = len > 5 ? memmem(data, len < 200 ? len : 200, "encoding=", 9) : NULL;
    if (decl && (decl[9] == '"' || decl[9] == '\'')) {
        size_t k = 0;
        for (const char *p = decl + 10; p < data + len && *p != decl[9] && k + 1 < sizeof(cs); p++)
            cs[k++] = *p;
        cs[k] = 0;
    }
    if (cs[0] && strcasecmp(cs, "utf-8")) {
        int bad;
        conv = mm_to_utf8(cs, data, len, &bad);
        if (conv) {
            data = conv;
            len = strlen(conv);
        }
    }
    const char *at = data, *end = data + len;
    struct elem root, e;
    struct fd_item *it = calloc(FD_MAX_ITEMS, sizeof(*it));
    int n = 0;
    bool feed = false;
    char title[200] = "";
    while (it && !feed && next_elem(&at, end, &root)) {
        if (!is_named(&root, "rss") && !is_named(&root, "feed") && !is_named(&root, "RDF"))
            continue;
        feed = true;
        const char *in = root.in;
        while (next_elem(&in, root.in_end, &e)) {
            if (is_named(&e, "channel")) {
                const char *c = e.in;
                struct elem k;
                while (next_elem(&c, e.in_end, &k)) {
                    if (is_named(&k, "title") && !title[0]) {
                        char *t = content(&k);
                        snprintf(title, sizeof(title), "%s", t ? t : "");
                        free(t);
                    } else if (is_named(&k, "item") && n < FD_MAX_ITEMS) {
                        one_item(f, &k, &it[n++]);
                    }
                }
            } else if (is_named(&e, "title") && !title[0]) {
                char *t = content(&e);
                snprintf(title, sizeof(title), "%s", t ? t : "");
                free(t);
            } else if ((is_named(&e, "item") || is_named(&e, "entry")) && n < FD_MAX_ITEMS) {
                one_item(f, &e, &it[n++]);
            }
        }
    }
    free(conv);
    if (!feed) {
        free(it);
        return false;
    }
    items_free(f->it, f->n);
    f->it = it;
    f->n = n;
    if (title[0]) {
        for (char *p = title; *p; p++)
            if ((unsigned char)*p < 0x20)
                *p = ' ';
        snprintf(f->title, sizeof(f->title), "%s", title);
    }
    return true;
}

/* ---- the list ---- */

static void list_save(const struct feeds *F)
{
    char path[PATH_MAX], *d = NULL;
    size_t len = 0;
    FILE *m = where("XDG_CONFIG_HOME", ".config", "feeds", path, sizeof(path)) ? open_memstream(&d, &len) : NULL;
    if (!m)
        return;
    for (int i = 0; i < F->n; i++)
        fprintf(m, "%s\t%s\t%s\n", F->f[i].url, F->f[i].title, F->f[i].group);
    if (fclose(m) == 0)
        write_whole(path, d, len);
    free(d);
}

static struct fd_feed *grow(struct feeds *F)
{
    if (F->n >= FD_MAX_FEEDS)
        return NULL;
    struct fd_feed *nf = realloc(F->f, (size_t)(F->n + 1) * sizeof(*nf));
    if (!nf)
        return NULL;
    F->f = nf;
    memset(&nf[F->n], 0, sizeof(*nf));
    nf[F->n].fd = -1;
    return &nf[F->n];
}

void feeds_load(struct feeds *F)
{
    feeds_free(F);
    char path[PATH_MAX];
    size_t len = 0;
    char *d = where("XDG_CONFIG_HOME", ".config", "feeds", path, sizeof(path)) ? read_whole(path, &len) : NULL;
    for (char *l = d, *next; l && *l; l = next) {
        next = strchr(l, '\n');
        if (next)
            *next++ = 0;
        char *tab = strchr(l, '\t'), *grp = NULL;
        if (tab)
            *tab++ = 0;
        if (tab && (grp = strchr(tab, '\t')))
            *grp++ = 0;
        struct fd_feed *f = web(l) && strlen(l) < sizeof(f->url) ? grow(F) : NULL;
        if (!f)
            continue;
        snprintf(f->url, sizeof(f->url), "%s", l);
        snprintf(f->title, sizeof(f->title), "%s", tab ? tab : "");
        snprintf(f->group, sizeof(f->group), "%s", grp ? grp : "");
        F->n++;
        char cp[PATH_MAX];
        size_t cl = 0;
        char *kept = cache_path(f->url, cp, sizeof(cp)) ? read_whole(cp, &cl) : NULL;
        if (kept)
            feeds_parse(f, kept, cl);
        free(kept);
    }
    free(d);
    d = where("XDG_DATA_HOME", ".local/share", "feeds.read", path, sizeof(path)) ? read_whole(path, &len) : NULL;
    for (char *l = d; l && *l;) {
        char *after;
        uint64_t id = strtoull(l, &after, 16);
        if (after == l)
            break;
        if (F->nread == F->readcap) {
            int nc = F->readcap ? F->readcap * 2 : 256;
            uint64_t *nr = realloc(F->read, (size_t)nc * sizeof(*nr));
            if (!nr)
                break;
            F->read = nr;
            F->readcap = nc;
        }
        F->read[F->nread++] = id;
        l = after + strspn(after, "\n");
    }
    free(d);
}

static void stop(struct fd_feed *f)
{
    if (f->pid > 0) {
        kill(f->pid, SIGKILL);
        waitpid(f->pid, NULL, 0);
    }
    if (f->fd >= 0)
        close(f->fd);
    f->pid = 0;
    f->fd = -1;
    free(f->buf);
    f->buf = NULL;
    f->len = f->cap = 0;
}

void feeds_free(struct feeds *F)
{
    for (int i = 0; i < F->n; i++) {
        stop(&F->f[i]);
        items_free(F->f[i].it, F->f[i].n);
    }
    free(F->f);
    free(F->read);
    memset(F, 0, sizeof(*F));
}

void feeds_set_group(struct feeds *F, int i, const char *group)
{
    if (i < 0 || i >= F->n)
        return;
    char *o = F->f[i].group;                                    /* "A / B", "/A//B/" -> "A/B": no empty names, no blanks round a name */
    size_t k = 0;
    bool seg = false;
    for (const char *c = group; *c && k + 1 < sizeof(F->f[i].group); c++) {
        if (*c == '\t' || *c == '\n' || *c == '\r')
            continue;
        if (*c == '/') {
            while (k && o[k - 1] == ' ')
                k--;
            if (seg)
                o[k++] = '/';
            seg = false;
        } else if (seg || *c != ' ') {
            o[k++] = *c;
            seg = true;
        }
    }
    while (k && (o[k - 1] == ' ' || o[k - 1] == '/'))
        k--;
    o[k] = 0;
    list_save(F);
}

/* ---- OPML ---- */

static void opml_text(char *out, size_t n, const char *s, size_t len)
{
    size_t o = 0;
    for (size_t i = 0; i < len && o + 5 < n; i++) {
        if (s[i] != '&') {
            out[o++] = s[i];
            continue;
        }
        size_t e = i + 1;
        while (e < len && e - i < 10 && s[e] != ';')
            e++;
        const char *r = NULL;
        if (e < len && s[e] == ';') {
            size_t l = e - i - 1;
            r = l == 3 && !strncmp(s + i + 1, "amp", 3) ? "&" : l == 2 && !strncmp(s + i + 1, "lt", 2) ? "<" : l == 2 && !strncmp(s + i + 1, "gt", 2) ? ">"
                : l == 4 && !strncmp(s + i + 1, "quot", 4) ? "\"" : l == 4 && !strncmp(s + i + 1, "apos", 4) ? "'" : NULL;
            if (!r && l > 1 && s[i + 1] == '#') {                   /* &#NN; / &#xHH; as UTF-8 */
                unsigned long c = s[i + 2] == 'x' ? strtoul(s + i + 3, NULL, 16) : strtoul(s + i + 2, NULL, 10);
                char u[5] = "";
                if (c >= 0x20 && c < 0x80) u[0] = (char)c;
                else if (c < 0x800) { u[0] = (char)(0xc0 | c >> 6); u[1] = (char)(0x80 | (c & 63)); }
                else if (c < 0x10000) { u[0] = (char)(0xe0 | c >> 12); u[1] = (char)(0x80 | ((c >> 6) & 63)); u[2] = (char)(0x80 | (c & 63)); }
                else if (c < 0x110000) { u[0] = (char)(0xf0 | c >> 18); u[1] = (char)(0x80 | ((c >> 12) & 63)); u[2] = (char)(0x80 | ((c >> 6) & 63)); u[3] = (char)(0x80 | (c & 63)); }
                size_t ul = strlen(u);
                if (ul && o + ul < n) {
                    memcpy(out + o, u, ul);
                    o += ul;
                    i = e;
                    continue;
                }
            }
        }
        if (r) {
            out[o++] = r[0];
            i = e;
        } else {
            out[o++] = '&';
        }
    }
    out[o] = 0;
}

/* The value of attribute `name` in the tag [t, t + len), decoded; false when it is not there. */
static bool opml_attr(const char *t, size_t len, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    for (size_t i = 0; i + nl + 2 < len; i++) {
        if ((i && !isspace((unsigned char)t[i - 1])) || strncasecmp(t + i, name, nl) != 0)
            continue;
        size_t j = i + nl;
        while (j < len && isspace((unsigned char)t[j]))
            j++;
        if (j >= len || t[j] != '=')
            continue;
        j++;
        while (j < len && isspace((unsigned char)t[j]))
            j++;
        if (j >= len || (t[j] != '"' && t[j] != '\''))
            continue;
        char q = t[j++];
        size_t e = j;
        while (e < len && t[e] != q)
            e++;
        opml_text(out, n, t + j, e - j);
        return true;
    }
    return false;
}

int feeds_import_opml(struct feeds *F, const char *path, int *added)
{
    char full[PATH_MAX];
    const char *home = getenv("HOME");
    if (path[0] == '~' && path[1] == '/' && home)
        snprintf(full, sizeof(full), "%s%s", home, path + 1);
    else
        snprintf(full, sizeof(full), "%s", path);
    size_t len = 0;
    char *d = read_whole(full, &len);
    if (!d || len > (4u << 20) || !strcasestr(d, "<opml")) {
        free(d);
        return -1;
    }
    char stack[8][160];
    int depth = 0, found = 0;
    if (added)
        *added = 0;
    for (const char *p = d; (p = strchr(p, '<')) != NULL;) {
        const char *e = p + 1;
        char q = 0;
        while (*e && (q || *e != '>')) {                            /* (a ">" inside quotes does not end the tag) */
            if (q && *e == q)
                q = 0;
            else if (!q && (*e == '"' || *e == '\''))
                q = *e;
            e++;
        }
        if (!*e)
            break;
        size_t tl = (size_t)(e - p);
        if (!strncasecmp(p, "</outline", 8)) {
            if (depth > 0)
                depth--;
        } else if (!strncasecmp(p, "<outline", 8) && (isspace((unsigned char)p[8]) || p[8] == '/' || p[8] == '>')) {
            bool self = e[-1] == '/';
            char url[1000] = "", title[200] = "", alt[200] = "";
            opml_attr(p, tl, "xmlUrl", url, sizeof(url));
            if (!opml_attr(p, tl, "title", title, sizeof(title)))
                opml_attr(p, tl, "text", title, sizeof(title));
            (void)alt;
            if (url[0]) {
                int before = F->n, i = feeds_add(F, url);
                found++;
                if (i >= 0) {
                    if (F->n > before && added)
                        (*added)++;
                    if (!F->f[i].title[0])
                        snprintf(F->f[i].title, sizeof(F->f[i].title), "%s", title);
                    if (!F->f[i].group[0] && depth > 0)
                        snprintf(F->f[i].group, sizeof(F->f[i].group), "%s", stack[depth - 1]);     /* (the whole way: "Outer/Inner") */
                }
            }
            if (!self) {
                if (depth < 8) {
                    if (url[0] || !title[0])
                        snprintf(stack[depth], sizeof(stack[depth]), "%s", depth ? stack[depth - 1] : "");
                    else if (depth && stack[depth - 1][0])
                        snprintf(stack[depth], sizeof(stack[depth]), "%.75s/%.80s", stack[depth - 1], title);
                    else
                        snprintf(stack[depth], sizeof(stack[depth]), "%.80s", title);
                    for (char *c = stack[depth] + (depth && stack[depth - 1][0] ? strlen(stack[depth - 1]) + 1 : 0); *c; c++)
                        if (*c == '/')
                            *c = '-';                                   /* (a "/" inside a name is not a step down) */
                }
                depth = depth + 1 > 8 ? 8 : depth + 1;
            }
        }
        p = e + 1;
    }
    free(d);
    list_save(F);
    return found;
}

int feeds_add(struct feeds *F, const char *url)
{
    char full[1000];
    while (*url == ' ')
        url++;
    if (!strncasecmp(url, "feed://", 7))
        url += 7;
    int k = strstr(url, "://") ? snprintf(full, sizeof(full), "%s", url) : snprintf(full, sizeof(full), "https://%s", url);
    while (k > 0 && k < (int)sizeof(full) && full[k - 1] == ' ')
        full[--k] = 0;
    if (k <= 8 || k >= (int)sizeof(full) || !web(full) || strpbrk(full, " \t\r\n\"<>") || !strchr(strstr(full, "://") + 3, '.'))
        return -1;
    for (int i = 0; i < F->n; i++)
        if (!strcmp(F->f[i].url, full))
            return i;
    struct fd_feed *f = grow(F);
    if (!f)
        return -1;
    snprintf(f->url, sizeof(f->url), "%s", full);
    F->n++;
    list_save(F);
    return F->n - 1;
}

void feeds_remove(struct feeds *F, int i)
{
    if (i < 0 || i >= F->n)
        return;
    char cp[PATH_MAX];
    if (cache_path(F->f[i].url, cp, sizeof(cp)))
        unlink(cp);
    stop(&F->f[i]);
    items_free(F->f[i].it, F->f[i].n);
    memmove(&F->f[i], &F->f[i + 1], (size_t)(F->n - i - 1) * sizeof(*F->f));
    F->n--;
    list_save(F);
}

void feeds_refresh(struct feeds *F, int i)
{
    if (i < 0 || i >= F->n || F->f[i].pid)
        return;
    struct fd_feed *f = &F->f[i];
    int fd[2];
    if (pipe(fd) != 0)
        return;
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 2);
        }
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        const char *curl = getenv("MELLAGUI_MAIL_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-sfLg", "--proto", "=http,https", "--proto-redir", "=http,https", "--max-redirs", "5", "--max-time", "30", "--max-filesize",
               "5242880", "--compressed", "-A", "mellagui-mail", "--", f->url, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    if (pid < 0) {
        close(fd[0]);
        return;
    }
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    f->pid = pid;
    f->fd = fd[0];
    f->len = 0;
}

void feeds_refresh_all(struct feeds *F)
{
    for (int i = 0; i < F->n; i++)
        feeds_refresh(F, i);
}

bool feeds_busy(const struct feeds *F)
{
    for (int i = 0; i < F->n; i++)
        if (F->f[i].pid)
            return true;
    return false;
}

bool feeds_poll(struct feeds *F)
{
    bool changed = false;
    for (int i = 0; i < F->n; i++) {
        struct fd_feed *f = &F->f[i];
        while (f->pid) {
            if (f->len == f->cap) {
                size_t nc = f->cap ? f->cap * 2 : 1 << 16;
                char *nb = nc <= 2 * DOC_MAX ? realloc(f->buf, nc + 1) : NULL;
                if (!nb) {
                    stop(f);
                    f->failed = changed = true;
                    break;
                }
                f->buf = nb;
                f->cap = nc;
            }
            ssize_t r = read(f->fd, f->buf + f->len, f->cap - f->len);
            if (r > 0) {
                f->len += (size_t)r;
                if (f->len <= DOC_MAX)
                    continue;
                stop(f);
                f->failed = changed = true;
                break;
            }
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0 && errno == EAGAIN)
                break;
            int st = 0;
            waitpid(f->pid, &st, 0);
            f->pid = 0;
            f->buf[f->len] = 0;
            uint64_t *old = f->n ? malloc(sizeof(*old) * (size_t)f->n) : NULL;
            int nold = 0;
            for (int k = 0; old && k < f->n; k++)
                old[nold++] = f->it[k].id;
            f->failed = !(r == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 && feeds_parse(f, f->buf, f->len));
            for (int k = 0; !f->failed && nold && k < f->n; k++) {      /* what is new, unless this feed was empty before */
                bool had = false;
                for (int j = 0; j < nold && !had; j++)
                    had = old[j] == f->it[k].id;
                if (!had && !feeds_is_read(F, f->it[k].id))
                    f->fresh++;
            }
            free(old);
            if (!f->failed) {
                char cp[PATH_MAX];
                if (cache_path(f->url, cp, sizeof(cp)))
                    write_whole(cp, f->buf, f->len);
                list_save(F);                                   /* (the title) */
            }
            stop(f);
            changed = true;
        }
    }
    return changed;
}

/* ---- what was read ---- */

bool feeds_is_read(const struct feeds *F, uint64_t id)
{
    for (int i = F->nread - 1; i >= 0; i--)
        if (F->read[i] == id)
            return true;
    return false;
}

void feeds_set_read(struct feeds *F, uint64_t id, bool read)
{
    if (feeds_is_read(F, id) == read)
        return;
    if (!read) {
        int k = 0;
        for (int i = 0; i < F->nread; i++)
            if (F->read[i] != id)
                F->read[k++] = F->read[i];
        F->nread = k;
    } else {
        if (F->nread >= READ_MAX) {
            memmove(F->read, F->read + 1000, (size_t)(F->nread - 1000) * sizeof(*F->read));
            F->nread -= 1000;
        }
        if (F->nread == F->readcap) {
            int nc = F->readcap ? F->readcap * 2 : 256;
            uint64_t *nr = realloc(F->read, (size_t)nc * sizeof(*nr));
            if (!nr)
                return;
            F->read = nr;
            F->readcap = nc;
        }
        F->read[F->nread++] = id;
    }
    char path[PATH_MAX], *d = NULL;
    size_t len = 0;
    FILE *m = where("XDG_DATA_HOME", ".local/share", "feeds.read", path, sizeof(path)) ? open_memstream(&d, &len) : NULL;
    if (!m)
        return;
    for (int i = 0; i < F->nread; i++)
        fprintf(m, "%016llx\n", (unsigned long long)F->read[i]);
    if (fclose(m) == 0)
        write_whole(path, d, len);
    free(d);
}

int feeds_unread(const struct feeds *F, int i)
{
    int n = 0;
    for (int k = 0; i >= 0 && i < F->n && k < F->f[i].n; k++)
        n += !feeds_is_read(F, F->f[i].it[k].id);
    return n;
}

int feeds_selftest(void)
{
    static const char RSS[] = "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><rss version=\"2.0\"><channel><title>Uudised \xf5</title>"
                              "<item><title>A &amp; B</title><link>http://x.example/1</link><pubDate>Mon, 14 Dec 2026 10:00:00 +0200</pubDate>"
                              "<description>&lt;p&gt;short&lt;/p&gt;</description><content:encoded><![CDATA[<p>long </item> text</p>]]></content:encoded>"
                              "<dc:creator>Mari</dc:creator></item><item><title>Two</title><guid>g2</guid></item></channel></rss>";
    static const char ATOM[] = "<feed xmlns=\"http://www.w3.org/2005/Atom\"><title>At</title><entry><title type=\"text\">E</title><link rel=\"self\" href=\"http://x/s\"/>"
                               "<link href=\"https://x.example/e?a=1&amp;b=2\"/><updated>2026-12-14T08:00:00Z</updated><author><name>Bo</name></author>"
                               "<content type=\"xhtml\"><div><p>x</p><div>y</div></div></content></entry></feed>";
    int bad = 0;
    struct fd_feed f = { .url = "http://x.example/feed", .fd = -1 };
    if (!feeds_parse(&f, RSS, sizeof(RSS) - 1) || f.n != 2 || strcmp(f.title, "Uudised \xc3\xb5") || strcmp(f.it[0].title, "A & B") || strcmp(f.it[0].link, "http://x.example/1") ||
        strcmp(f.it[0].html, "<p>long </item> text</p>") || strcmp(f.it[0].author, "Mari") || f.it[0].date != 1797235200 || f.it[0].id == f.it[1].id)
        bad = 1;
    if (!feeds_parse(&f, ATOM, sizeof(ATOM) - 1) || f.n != 1 || strcmp(f.title, "At") || strcmp(f.it[0].link, "https://x.example/e?a=1&b=2") || strcmp(f.it[0].author, "Bo") ||
        strcmp(f.it[0].html, "<div><p>x</p><div>y</div></div>") || f.it[0].date != 1797235200)
        bad = 2;
    if (feeds_parse(&f, "<html><body>no</body></html>", 28) || f.n != 1)
        bad = 3;
    unsigned seed = 3;
    static const char SET[] = "<>/=\"'!?-[]CDATA& ;abitemrsfedchanl";
    char junk[300];
    for (int round = 0; round < 3000; round++) {
        for (size_t i = 0; i < sizeof(junk) - 1; i++) {
            seed = seed * 1103515245u + 12345u;
            junk[i] = SET[(seed >> 8) % (sizeof(SET) - 1)];
        }
        junk[sizeof(junk) - 1] = 0;
        memcpy(junk, "<rss><channel><item>", 20);
        feeds_parse(&f, junk, strlen(junk));
    }
    items_free(f.it, f.n);
    if (bad)
        printf("feeds check failed: %d\n", bad);
    else
        puts("feeds selftest ok");
    return bad != 0;
}

/* The list as an OPML file (the groups are outlines with the feeds inside); malloc'd, NULL when out of memory. */
static void opml_esc(FILE *m, const char *t)
{
    for (; *t; t++) {
        switch (*t) {
        case '&': fputs("&amp;", m); break;
        case '<': fputs("&lt;", m); break;
        case '>': fputs("&gt;", m); break;
        case '"': fputs("&quot;", m); break;
        case '\n': case '\r': case '\t': fputc(' ', m); break;
        default: fputc(*t, m);
        }
    }
}

/* Is the folder `g` the folder `p` or one inside it? ("" = the top: every folder) */
static bool opml_in(const char *g, const char *p)
{
    size_t n = strlen(p);
    return !n ? g[0] != 0 : !strncmp(g, p, n) && (g[n] == 0 || g[n] == '/');
}

/* The feeds of the folder `p`, then every folder inside it (its first feed decides the order), each as an outline with its own inside. */
static void opml_level(FILE *m, const struct feeds *F, const char *p, int depth)
{
    char ind[40];
    snprintf(ind, sizeof(ind), "%*s", depth > 8 ? 16 : depth * 2, "");
    for (int j = 0; j < F->n && j < FD_MAX_FEEDS; j++) {
        if (strcmp(F->f[j].group, p))
            continue;
        fputs(ind, m);
        fputs("<outline type=\"rss\" text=\"", m);
        opml_esc(m, F->f[j].title[0] ? F->f[j].title : F->f[j].url);
        fputs("\" title=\"", m);
        opml_esc(m, F->f[j].title[0] ? F->f[j].title : F->f[j].url);
        fputs("\" xmlUrl=\"", m);
        opml_esc(m, F->f[j].url);
        fputs("\"/>\n", m);
    }
    size_t pl = strlen(p);
    for (int i = 0; i < F->n && i < FD_MAX_FEEDS; i++) {
        const char *g = F->f[i].group;
        if (!opml_in(g, p) || !strcmp(g, p))
            continue;
        const char *rest = g + (pl ? pl + 1 : 0);
        size_t sl = strcspn(rest, "/");
        char child[160], name[100];
        snprintf(child, sizeof(child), "%.*s%s%.*s", (int)pl, p, pl ? "/" : "", (int)sl, rest);
        snprintf(name, sizeof(name), "%.*s", (int)sl, rest);
        bool seen = false;
        for (int j = 0; j < i && !seen; j++)
            seen = opml_in(F->f[j].group, child);
        if (seen)
            continue;
        fputs(ind, m);
        fputs("<outline text=\"", m);
        opml_esc(m, name);
        fputs("\">\n", m);
        opml_level(m, F, child, depth + 1);
        fputs(ind, m);
        fputs("</outline>\n", m);
    }
}

char *feeds_export_opml(const struct feeds *F, size_t *len)
{
    char *out = NULL;
    size_t n = 0;
    FILE *m = open_memstream(&out, &n);
    if (!m)
        return NULL;
    fputs("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<opml version=\"2.0\">\n<head><title>MellaGUI feeds</title></head>\n<body>\n", m);
    opml_level(m, F, "", 0);
    fputs("</body>\n</opml>\n", m);
    fclose(m);
    if (len)
        *len = n;
    return out;
}
