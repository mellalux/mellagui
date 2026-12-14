/*
 * mailbook.c - the address book (mailbook.h).
 */
#include "mailbook.h"

#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "mailmsg.h"

#define BOOK_MAX 5000

void mb_free(struct mailbook *b)
{
    free(b->v);
    memset(b, 0, sizeof(*b));
}

/* One character in lower case (ASCII, Latin-1 and the Š Ž of Estonian); returns its bytes. */
static int lower_at(const char *s, uint32_t *cp)
{
    unsigned char c = (unsigned char)*s, d = c ? (unsigned char)s[1] : 0;
    if (c < 0x80) {
        *cp = (uint32_t)tolower(c);
        return 1;
    }
    if ((c & 0xe0) == 0xc0 && (d & 0xc0) == 0x80) {
        uint32_t u = (uint32_t)(c & 0x1f) << 6 | (d & 0x3f);
        if (u >= 0xc0 && u <= 0xde && u != 0xd7)
            u += 32;
        else if (u >= 0x100 && u < 0x180 && !(u & 1))
            u += 1;
        *cp = u;
        return 2;
    }
    *cp = c;
    return 1;
}

static int fold_cmp(const char *a, const char *b, bool prefix)
{
    for (;;) {
        uint32_t x, y;
        if (!*b)
            return prefix ? 0 : *a ? 1 : 0;
        if (!*a)
            return -1;
        a += lower_at(a, &x);
        b += lower_at(b, &y);
        if (x != y)
            return x < y ? -1 : 1;
    }
}

static const char *key_of(const struct mb_entry *e) { return e->name[0] ? e->name : e->addr; }

static int cmp_entry(const void *x, const void *y)
{
    const struct mb_entry *a = x, *b = y;
    int k = fold_cmp(key_of(a), key_of(b), false);
    return k ? k : strcasecmp(a->addr, b->addr);
}

int mb_find(const struct mailbook *b, const char *addr)
{
    for (int i = 0; i < b->n; i++)
        if (!strcasecmp(b->v[i].addr, addr))
            return i;
    return -1;
}

/* A text that can stand in a field: no line ends and no other control characters. */
static void clean(char *out, size_t n, const char *s)
{
    size_t k = 0;
    while (*s == ' ')
        s++;
    for (; *s && k + 1 < n; s++)
        if ((unsigned char)*s >= 0x20 && *s != 0x7f)
            out[k++] = *s;
    while (k && (out[k - 1] == ' ' || ((unsigned char)out[k - 1] & 0xc0) == 0xc0))       /* (not half a character) */
        k--;
    out[k] = 0;
}

int mb_add(struct mailbook *b, const char *name, const char *addr)
{
    struct mb_entry e;
    clean(e.name, sizeof(e.name), name ? name : "");
    clean(e.addr, sizeof(e.addr), addr ? addr : "");
    char *at = strchr(e.addr, '@');
    if (!at || at == e.addr || !at[1] || strpbrk(e.addr, " <>,;\"()") || strchr(at + 1, '@'))
        return -1;
    if (!strcasecmp(e.name, e.addr))
        e.name[0] = 0;
    int i = mb_find(b, e.addr);
    if (i >= 0) {
        if (b->v[i].name[0] || !e.name[0])
            return i;
        snprintf(b->v[i].name, sizeof(b->v[i].name), "%s", e.name);
    } else {
        if (b->n >= BOOK_MAX)
            return -1;
        if (b->n == b->cap) {
            int nc = b->cap ? b->cap * 2 : 32;
            struct mb_entry *nv = realloc(b->v, (size_t)nc * sizeof(*nv));
            if (!nv)
                return -1;
            b->v = nv;
            b->cap = nc;
        }
        b->v[b->n++] = e;
    }
    qsort(b->v, (size_t)b->n, sizeof(*b->v), cmp_entry);
    return mb_find(b, e.addr);
}

void mb_remove(struct mailbook *b, int i)
{
    if (i < 0 || i >= b->n)
        return;
    memmove(&b->v[i], &b->v[i + 1], (size_t)(b->n - i - 1) * sizeof(*b->v));
    b->n--;
}

/* A value of a vCard: the escapes undone. */
static void unescape(char *s)
{
    char *o = s;
    for (const char *p = s; *p; p++)
        if (*p == '\\' && p[1]) {
            p++;
            *o++ = *p == 'n' || *p == 'N' ? ' ' : *p;
        } else {
            *o++ = *p;
        }
    *o = 0;
}

int mb_import(struct mailbook *b, const char *vcard, size_t len)
{
    char *t = malloc(len + 1);
    if (!t)
        return 0;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {                          /* CR goes; a line that starts with a blank goes on from the one before */
        if (vcard[i] == '\r')
            continue;
        if (vcard[i] == '\n' && i + 1 < len && (vcard[i + 1] == ' ' || vcard[i + 1] == '\t')) {
            i++;
            continue;
        }
        t[n++] = vcard[i];
    }
    t[n] = 0;
    char name[400] = "", mail[16][200];
    int nm = 0, added = 0;
    for (char *l = t, *next; l && *l; l = next) {
        next = strchr(l, '\n');
        if (next)
            *next++ = 0;
        char *colon = strchr(l, ':');
        if (!colon)
            continue;
        *colon = 0;
        char *val = colon + 1, *dot = strchr(l, '.'), *semi = strchr(l, ';');
        const char *key = dot && (!semi || dot < semi) ? dot + 1 : l;                   /* ("item1.EMAIL") */
        size_t kn = strcspn(key, ";");
        bool qp = semi && strcasestr(semi, "QUOTED-PRINTABLE");
        if (kn == 5 && !strncasecmp(key, "BEGIN", 5)) {
            name[0] = 0;
            nm = 0;
        } else if (kn == 2 && !strncasecmp(key, "FN", 2)) {
            if (qp) {
                uint8_t *d = malloc(strlen(val) + 5);
                if (d) {
                    size_t dn = mm_qp(val, strlen(val), d, false);
                    d[dn] = 0;
                    snprintf(name, sizeof(name), "%s", (char *)d);
                    free(d);
                }
            } else {
                snprintf(name, sizeof(name), "%s", val);
                unescape(name);
            }
        } else if (kn == 5 && !strncasecmp(key, "EMAIL", 5) && nm < 16) {
            snprintf(mail[nm++], sizeof(mail[0]), "%s", val);
        } else if (kn == 3 && !strncasecmp(key, "END", 3)) {
            for (int i = 0; i < nm; i++) {
                int before = b->n;
                mb_add(b, name, mail[i]);
                added += b->n > before;
            }
            nm = 0;
        }
    }
    free(t);
    return added;
}

bool mb_load(struct mailbook *b, const char *path)
{
    mb_free(b);
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    char *d = NULL;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 4 << 20 && (d = malloc((size_t)st.st_size + 1))) {
        ssize_t r = read(fd, d, (size_t)st.st_size);
        if (r > 0)
            mb_import(b, d, (size_t)r);
    }
    free(d);
    close(fd);
    return true;
}

static void put_value(FILE *f, const char *s)
{
    for (; *s; s++) {
        if (*s == '\\' || *s == ';' || *s == ',')
            fputc('\\', f);
        fputc(*s, f);
    }
}

bool mb_save(const struct mailbook *b, const char *path)
{
    char dir[PATH_MAX], tmp[PATH_MAX + 16];
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = dir + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(dir, 0700);
            *p = '/';
        }
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    for (int i = 0; i < b->n; i++) {
        fputs("BEGIN:VCARD\r\nVERSION:3.0\r\nFN:", f);
        put_value(f, key_of(&b->v[i]));
        fprintf(f, "\r\nEMAIL:%s\r\nEND:VCARD\r\n", b->v[i].addr);
    }
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

int mb_match(const struct mailbook *b, const char *typed, int *out, int max)
{
    int n = 0;
    if (!typed[0])
        return 0;
    for (int i = 0; i < b->n && n < max; i++) {
        bool hit = !fold_cmp(b->v[i].addr, typed, true);
        for (const char *p = b->v[i].name; !hit && *p; p++)
            if (p == b->v[i].name || p[-1] == ' ' || p[-1] == '-')
                hit = !fold_cmp(p, typed, true);
        if (hit)
            out[n++] = i;
    }
    return n;
}

int mb_add_typed(struct mailbook *b, const char *list)
{
    int added = 0;
    bool quoted = false, angle = false;
    for (const char *p = list, *from = list;; p++) {
        if (*p == '"')
            quoted = !quoted;
        else if (!quoted && *p == '<')
            angle = true;
        else if (!quoted && *p == '>')
            angle = false;
        if (!*p || (!quoted && !angle && (*p == ',' || *p == ';'))) {
            char one[512], name[200], addr[256];
            snprintf(one, sizeof(one), "%.*s", (int)(p - from < 500 ? p - from : 500), from);
            mm_address(one, name, sizeof(name), addr, sizeof(addr));
            int before = b->n;
            mb_add(b, name, addr);
            added += b->n > before;
            from = p + 1;
        }
        if (!*p)
            break;
    }
    return added;
}

void mb_format(const struct mb_entry *e, char *out, size_t n)
{
    if (!e->name[0])
        snprintf(out, n, "%s", e->addr);
    else if (strpbrk(e->name, ",;<>@()\"")) {
        char q[260];
        size_t k = 0;
        for (const char *p = e->name; *p && k + 3 < sizeof(q); p++) {
            if (*p == '"' || *p == '\\')
                q[k++] = '\\';
            q[k++] = *p;
        }
        q[k] = 0;
        snprintf(out, n, "\"%s\" <%s>", q, e->addr);
    } else {
        snprintf(out, n, "%s <%s>", e->name, e->addr);
    }
}

int mb_selftest(void)
{
    int bad = 0;
    struct mailbook b = { 0 };
    mb_add_typed(&b, "\"Tamm, Mari\" <mari@x.ee>, bob@y.ee; Õie Kask <oie@z.ee>, nonsense");
    int hit[4];
    if (b.n != 3 || mb_match(&b, "õ", hit, 4) != 1 || strcmp(b.v[hit[0]].addr, "oie@z.ee") || mb_match(&b, "ÕIE", hit, 4) != 1 || mb_match(&b, "kas", hit, 4) != 1 ||
        mb_match(&b, "mar", hit, 4) != 1 || mb_match(&b, "zz", hit, 4))
        bad = 1;
    char f[300];
    int m = mb_find(&b, "MARI@x.ee");
    if (m < 0)
        bad = 1;
    else {
        mb_format(&b.v[m], f, sizeof(f));
        if (strcmp(f, "\"Tamm, Mari\" <mari@x.ee>"))
            bad = 1;
    }
    static const char CARD[] = "BEGIN:VCARD\r\nVERSION:2.1\r\nFN;ENCODING=QUOTED-PRINTABLE:J=C3=BCri\r\nitem1.EMAIL;TYPE=x:juri@q.ee\r\nEMAIL:bob@y.ee\r\nEND:VCARD\r\n"
                               "BEGIN:VCARD\r\nFN:A\\, B\r\nEMAIL:ab\r\n @q.ee\r\nEND:VCARD\r\n";
    if (mb_import(&b, CARD, sizeof(CARD) - 1) != 2 || mb_find(&b, "ab@q.ee") < 0 || mb_find(&b, "juri@q.ee") < 0 || strcmp(b.v[mb_find(&b, "juri@q.ee")].name, "Jüri") ||
        strcmp(b.v[mb_find(&b, "ab@q.ee")].name, "A, B") || strcmp(b.v[mb_find(&b, "bob@y.ee")].name, "Jüri"))
        bad = 1;
    char path[] = "/tmp/mailbook-XXXXXX";
    int fd = mkstemp(path);
    if (fd >= 0) {
        close(fd);
        struct mailbook r = { 0 };
        if (!mb_save(&b, path) || !mb_load(&r, path) || r.n != b.n || memcmp(&r.v[0], &b.v[0], strlen(b.v[0].name)))
            bad = 1;
        mb_free(&r);
        unlink(path);
    }
    mb_free(&b);
    puts(bad ? "mailbook check failed" : "mailbook selftest ok");
    return bad;
}
