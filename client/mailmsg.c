/*
 * mailmsg.c - one mail message read as text (mailmsg.h says how). Everything here works on bytes with their lengths: nothing assumes a NUL, a boundary, a
 * header or a charset that is there; what cannot be read is shown as ? or left out.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "cptables.h"
#include "mailcp.h"
#include "mailmsg.h"
#include "../src/lang.h"

#define MIN_(a, b) ((a) < (b) ? (a) : (b))
#define MM_DEPTH 12
#define MM_PARTS 400
#define MM_TEXT_MAX (32u << 20)

/* ---- a growing string ---- */

struct sb {
    char *p;
    size_t n, cap;
};

static bool sb_room(struct sb *b, size_t more)
{
    if (b->n + more + 1 <= b->cap)
        return true;
    size_t nc = b->cap ? b->cap : 256;
    while (nc < b->n + more + 1)
        nc *= 2;
    char *np = realloc(b->p, nc);
    if (!np)
        return false;
    b->p = np;
    b->cap = nc;
    return true;
}

static void sb_add(struct sb *b, const char *s, size_t n)
{
    if (n && sb_room(b, n)) {
        memcpy(b->p + b->n, s, n);
        b->n += n;
        b->p[b->n] = 0;
    }
}

static void sb_str(struct sb *b, const char *s) { sb_add(b, s, strlen(s)); }

static void sb_ch(struct sb *b, char c) { sb_add(b, &c, 1); }

static size_t put8(char *o, uint32_t cp)
{
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xc0 | cp >> 6);
        o[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xe0 | cp >> 12);
        o[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        o[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    o[0] = (char)(0xf0 | cp >> 18);
    o[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    o[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    o[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

static void sb_cp(struct sb *b, uint32_t cp)
{
    char t[4];
    sb_add(b, t, put8(t, cp));
}

static char *sb_take(struct sb *b)
{
    if (!b->p) {
        char *e = malloc(1);
        if (e)
            e[0] = 0;
        return e;
    }
    return b->p;
}

static char *dup_n(const char *s, size_t n)
{
    char *r = malloc(n + 1);
    if (!r)
        return NULL;
    memcpy(r, s, n);
    r[n] = 0;
    return r;
}

/* ---- character sets ---- */

struct csname {
    const char *name;
    const uint16_t *tab;                /* NULL: UTF-8 */
};

static const struct csname CS[] = {
    { "utf-8", NULL }, { "utf8", NULL }, { "us-ascii", NULL }, { "ascii", NULL }, { "ansi_x3.4-1968", NULL },
    { "iso-8859-1", k_cp1252 }, { "iso8859-1", k_cp1252 }, { "latin1", k_cp1252 }, { "l1", k_cp1252 }, { "windows-1252", k_cp1252 }, { "cp1252", k_cp1252 },
    { "iso-8859-15", k_iso15 }, { "latin9", k_iso15 }, { "iso-8859-2", k_iso2 }, { "latin2", k_iso2 }, { "iso-8859-4", k_iso4 },
    { "iso-8859-5", k_iso5 }, { "iso-8859-13", k_iso13 }, { "windows-1250", k_cp1250 }, { "cp1250", k_cp1250 }, { "windows-1251", k_cp1251 },
    { "cp1251", k_cp1251 }, { "windows-1253", k_cp1253 }, { "windows-1254", k_cp1254 }, { "iso-8859-9", k_cp1254 }, { "windows-1257", k_cp1257 },
    { "cp1257", k_cp1257 }, { "koi8-r", k_koi8r },
};

static const struct csname *cs_find(const char *name)
{
    if (!name || !*name)
        return &CS[0];
    char t[40];
    size_t n = 0;
    while (name[n] && n < sizeof(t) - 1) {
        t[n] = (char)tolower((unsigned char)name[n]);
        n++;
    }
    t[n] = 0;
    for (size_t i = 0; i < sizeof(CS) / sizeof(CS[0]); i++)
        if (!strcmp(t, CS[i].name))
            return &CS[i];
    return NULL;
}

/* One UTF-8 character at s (n bytes left): its length, 0 when it is not valid. */
static int utf8_len(const unsigned char *s, size_t n)
{
    if (s[0] < 0x80)
        return 1;
    int l = s[0] >= 0xf0 && s[0] < 0xf5 ? 4 : s[0] >= 0xe0 ? 3 : s[0] >= 0xc2 ? 2 : 0;
    if (s[0] >= 0xf5 || !l || (size_t)l > n)
        return 0;
    for (int i = 1; i < l; i++)
        if ((s[i] & 0xc0) != 0x80)
            return 0;
    if (l == 3 && ((s[0] == 0xe0 && s[1] < 0xa0) || (s[0] == 0xed && s[1] >= 0xa0)))
        return 0;
    if (l == 4 && ((s[0] == 0xf0 && s[1] < 0x90) || (s[0] == 0xf4 && s[1] >= 0x90)))
        return 0;
    return l;
}

char *mm_to_utf8(const char *charset, const char *s, size_t n, int *bad)
{
    struct sb b = { 0 };
    const struct csname *cs = cs_find(charset);
    const uint16_t *tab = cs ? cs->tab : k_cp1252;              /* an unknown character set: windows-1252 */
    int nb = 0;
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        if (!tab) {                                             /* UTF-8; a byte that is not, is read as windows-1252 (a mislabelled message) */
            int l = utf8_len((const unsigned char *)s + i, n - i);
            if (l > 0) {
                sb_add(&b, s + i, (size_t)l);
                i += (size_t)l;
                continue;
            }
            uint32_t cp = c >= 0x80 ? k_cp1252[c - 0x80] : c;
            if (cp)
                sb_cp(&b, cp);
            else {
                sb_ch(&b, '?');
                nb++;
            }
            i++;
            continue;
        }
        i++;
        if (c < 0x80) {
            sb_ch(&b, (char)c);
        } else if (tab[c - 0x80]) {
            sb_cp(&b, tab[c - 0x80]);
        } else {
            sb_ch(&b, '?');
            nb++;
        }
    }
    if (bad)
        *bad = nb;
    return sb_take(&b);
}

/* ---- base64, quoted-printable ---- */

size_t mm_base64(const char *s, size_t n, uint8_t *out)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        int v;
        if (c >= 'A' && c <= 'Z')
            v = c - 'A';
        else if (c >= 'a' && c <= 'z')
            v = c - 'a' + 26;
        else if (c >= '0' && c <= '9')
            v = c - '0' + 52;
        else if (c == '+' || c == '-')
            v = 62;
        else if (c == '/' || c == '_')
            v = 63;
        else if (c == '=')
            break;
        else
            continue;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    return o;
}

static int hexv(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

size_t mm_qp(const char *s, size_t n, uint8_t *out, bool header)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '=') {
            if (i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) {
                out[o++] = (uint8_t)(hexv(s[i + 1]) << 4 | hexv(s[i + 2]));
                i += 2;
            } else {
                size_t j = i + 1;                               /* a soft line break: "=" blanks CRLF */
                while (j < n && (s[j] == ' ' || s[j] == '\t'))
                    j++;
                if (j < n && s[j] == '\r')
                    j++;
                if (j < n && s[j] == '\n') {
                    i = j;
                } else if (j >= n) {
                    i = n;                                      /* "=" at the very end */
                } else {
                    out[o++] = '=';                             /* not valid: as it is */
                }
            }
        } else if (header && c == '_') {
            out[o++] = ' ';
        } else {
            out[o++] = c;
        }
    }
    return o;
}

/* ---- headers ---- */

char *mm_header_value(const char *hdr, size_t n, const char *name)
{
    size_t nl = strlen(name);
    size_t i = 0;
    while (i < n) {
        size_t e = i;
        while (e < n && hdr[e] != '\n')
            e++;
        size_t le = e;
        if (le > i && hdr[le - 1] == '\r')
            le--;
        if (le == i)                                            /* the empty line: the headers end */
            break;
        if (le - i > nl && hdr[i + nl] == ':' && !strncasecmp(hdr + i, name, nl)) {
            struct sb b = { 0 };
            size_t p = i + nl + 1;
            for (;;) {
                while (p < le && (hdr[p] == ' ' || hdr[p] == '\t'))
                    p++;
                size_t q = le;
                while (q > p && (hdr[q - 1] == ' ' || hdr[q - 1] == '\t'))
                    q--;
                if (b.n && q > p)
                    sb_ch(&b, ' ');
                sb_add(&b, hdr + p, q - p);
                size_t nx = e < n ? e + 1 : n;                  /* a folded line goes on */
                if (nx < n && (hdr[nx] == ' ' || hdr[nx] == '\t')) {
                    p = nx;
                    e = nx;
                    while (e < n && hdr[e] != '\n')
                        e++;
                    le = e;
                    if (le > p && hdr[le - 1] == '\r')
                        le--;
                    continue;
                }
                break;
            }
            return sb_take(&b);
        }
        i = e < n ? e + 1 : n;
    }
    return NULL;
}

/* "=?cs?B?text?=" at s: the length of the word and its UTF-8 text, 0 when it is not a word. */
static size_t enc_word(const char *s, struct sb *out)
{
    if (s[0] != '=' || s[1] != '?')
        return 0;
    const char *cs = s + 2, *q1 = strchr(cs, '?');
    if (!q1 || q1 == cs || q1 - cs > 39)
        return 0;
    char enc = q1[1];
    if ((enc != 'B' && enc != 'b' && enc != 'Q' && enc != 'q') || q1[2] != '?')
        return 0;
    const char *tx = q1 + 3, *e = tx;
    while (*e && !(e[0] == '?' && e[1] == '=') && *e != ' ' && *e != '\t' && *e != '\n')
        e++;
    if (!(e[0] == '?' && e[1] == '='))
        return 0;
    size_t tl = (size_t)(e - tx);
    uint8_t *raw = malloc(tl + 8);
    if (!raw)
        return 0;
    size_t rl = enc == 'B' || enc == 'b' ? mm_base64(tx, tl, raw) : mm_qp(tx, tl, raw, true);
    char name[40];
    memcpy(name, cs, (size_t)(q1 - cs));
    name[q1 - cs] = 0;
    char *star = strchr(name, '*');                             /* RFC 2231: "utf-8*en" names a language */
    if (star)
        *star = 0;
    char *u = mm_to_utf8(name, (const char *)raw, rl, NULL);
    free(raw);
    if (!u)
        return 0;
    sb_str(out, u);
    free(u);
    return (size_t)(e + 2 - s);
}

char *mm_decode_words(const char *s)
{
    struct sb b = { 0 };
    bool last_word = false;
    size_t i = 0, n = strlen(s);
    while (i < n) {
        if (s[i] == '=' && s[i + 1] == '?') {
            size_t l = enc_word(s + i, &b);
            if (l) {
                i += l;
                last_word = true;
                continue;
            }
        }
        if (last_word && (s[i] == ' ' || s[i] == '\t')) {       /* blanks between two words are not text */
            size_t j = i;
            while (j < n && (s[j] == ' ' || s[j] == '\t'))
                j++;
            if (j + 1 < n && s[j] == '=' && s[j + 1] == '?') {
                struct sb t = { 0 };
                size_t l = enc_word(s + j, &t);
                free(t.p);
                if (l) {
                    i = j;
                    continue;
                }
            }
        }
        size_t j = i;                                           /* a plain run (UTF-8 when it is, else windows-1252) */
        while (j < n && !(s[j] == '=' && s[j + 1] == '?') && !(j > i && last_word && (s[j] == ' ' || s[j] == '\t')))
            j++;
        if (j == i)
            j = i + 1;
        char *u = mm_to_utf8(NULL, s + i, j - i, NULL);
        if (u)
            sb_str(&b, u);
        free(u);
        i = j;
        last_word = false;
    }
    return sb_take(&b);
}

/* ---- dates ---- */

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2;
    int64_t era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

time_t mm_date(const char *s)
{
    static const char *const MON[12] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
    if (!s)
        return 0;
    const char *p = s;
    while (*p == ' ')
        p++;
    for (int k = 0; k < 4 && p[k]; k++)
        if (p[k] == ',') {                                      /* the weekday */
            p += k + 1;
            break;
        }
    while (*p == ' ')
        p++;
    if (!isdigit((unsigned char)*p))
        return 0;
    int day = 0;
    for (; isdigit((unsigned char)*p); p++)
        day = day < 100000 ? day * 10 + (*p - '0') : day;         /* (too long a number stays too large, not wrapped) */
    while (*p == ' ' || *p == '-')
        p++;
    int mon = -1;
    for (int i = 0; i < 12; i++)
        if (!strncasecmp(p, MON[i], 3))
            mon = i;
    if (mon < 0)
        return 0;
    while (isalpha((unsigned char)*p))
        p++;
    while (*p == ' ' || *p == '-')
        p++;
    int year = 0, yl = 0;
    for (; isdigit((unsigned char)*p); p++, yl++)
        year = year < 100000 ? year * 10 + (*p - '0') : year;
    if (yl == 2)
        year += year < 50 ? 2000 : 1900;
    else if (yl == 3)
        year += 1900;
    else if (yl != 4)
        return 0;
    while (*p == ' ')
        p++;
    int hh = 0, mi = 0, ss = 0;
    if (isdigit((unsigned char)*p)) {
        hh = (int)strtol(p, (char **)&p, 10);
        if (*p == ':')
            mi = (int)strtol(p + 1, (char **)&p, 10);
        if (*p == ':')
            ss = (int)strtol(p + 1, (char **)&p, 10);
    }
    while (*p == ' ')
        p++;
    int zone = 0;
    if ((*p == '+' || *p == '-') && isdigit((unsigned char)p[1])) {
        int v = (int)strtol(p + 1, NULL, 10);
        if (v >= 0 && v <= 2400)                            /* (anything else is no zone, and could overflow) */
            zone = (v / 100 * 60 + v % 100) * 60 * (*p == '-' ? -1 : 1);
    } else if (isalpha((unsigned char)*p)) {
        static const struct { const char *n; int h; } Z[] = { { "est", -5 }, { "edt", -4 }, { "cst", -6 }, { "cdt", -5 }, { "mst", -7 }, { "mdt", -6 },
                                                              { "pst", -8 }, { "pdt", -7 } };
        for (size_t i = 0; i < sizeof(Z) / sizeof(Z[0]); i++)
            if (!strncasecmp(p, Z[i].n, 3))
                zone = Z[i].h * 3600;
    }
    if (day < 1 || day > 31 || hh < 0 || hh > 24 || mi < 0 || mi > 59 || ss < 0 || ss > 60 || year < 1970 || year > 2200)
        return 0;
    int64_t t = days_from_civil(year, (unsigned)mon + 1, (unsigned)day) * 86400 + hh * 3600 + mi * 60 + ss - zone;
    return t > 0 ? (time_t)t : 0;
}

/* ---- addresses ---- */

/* The next address of a list: [*p, *p + len), moved past the comma. Quotes, angle brackets and (comments) hide commas. */
static bool next_item(const char **p, const char **item, size_t *len)
{
    const char *s = *p;
    while (*s == ' ' || *s == ',' || *s == ';' || *s == '\t')
        s++;
    if (!*s)
        return false;
    const char *b = s;
    bool q = false;
    int paren = 0, ang = 0;
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            continue;
        }
        if (*s == '"' && !paren)
            q = !q;
        else if (q)
            continue;
        else if (*s == '(')
            paren++;
        else if (*s == ')' && paren)
            paren--;
        else if (paren)
            continue;
        else if (*s == '<')
            ang++;
        else if (*s == '>' && ang)
            ang--;
        else if (*s == ',' && !ang)
            break;
    }
    *item = b;
    *len = (size_t)(s - b);
    *p = s;
    return true;
}

static void trim_unquote(char *t)
{
    size_t n = strlen(t);
    while (n && (t[n - 1] == ' ' || t[n - 1] == '\t'))
        t[--n] = 0;
    char *s = t;
    while (*s == ' ' || *s == '\t')
        s++;
    n = strlen(s);
    if (n >= 2 && s[0] == '"' && s[n - 1] == '"') {
        s[n - 1] = 0;
        s++;
        char *o = t;
        for (; *s; s++) {
            if (*s == '\\' && s[1])
                s++;
            *o++ = *s;
        }
        *o = 0;
        return;
    }
    memmove(t, s, strlen(s) + 1);
}

static void one_address(const char *it, size_t len, char *name, size_t nn, char *addr, size_t na)
{
    char *t = dup_n(it, len);
    if (!t)
        return;
    char *lt = NULL, *gt = NULL;
    bool q = false;
    for (char *c = t; *c; c++) {
        if (*c == '\\' && c[1]) {
            c++;
            continue;
        }
        if (*c == '"')
            q = !q;
        else if (!q && *c == '<' && !lt)
            lt = c;
        else if (!q && *c == '>' && lt && !gt)
            gt = c;
    }
    char nm[256] = "", ad[256] = "";
    if (lt) {
        snprintf(ad, sizeof(ad), "%.*s", (int)(gt ? gt - lt - 1 : (long)strlen(lt + 1)), lt + 1);
        *lt = 0;
        snprintf(nm, sizeof(nm), "%s", t);
        trim_unquote(nm);
    } else {
        char *op = strchr(t, '('), *cl = op ? strrchr(op, ')') : NULL;
        if (op && cl) {                                         /* a@b (Name) */
            snprintf(nm, sizeof(nm), "%.*s", (int)(cl - op - 1), op + 1);
            *op = 0;
        }
        snprintf(ad, sizeof(ad), "%s", t);
        trim_unquote(ad);
    }
    trim_unquote(ad);
    char *dn = mm_decode_words(nm);
    if (name && nn)
        snprintf(name, nn, "%s", dn ? dn : nm);
    if (addr && na)
        snprintf(addr, na, "%s", ad);
    free(dn);
    free(t);
}

void mm_address(const char *value, char *name, size_t nn, char *addr, size_t na)
{
    if (name && nn)
        name[0] = 0;
    if (addr && na)
        addr[0] = 0;
    if (!value)
        return;
    const char *p = value, *it;
    size_t len;
    while (next_item(&p, &it, &len)) {
        char ad[256];
        one_address(it, len, name, nn, ad, sizeof(ad));
        if (strchr(ad, '@') || !*p) {
            if (addr && na)
                snprintf(addr, na, "%s", ad);
            return;
        }
    }
}

int mm_addresses(const char *value, char (*addr)[256], int max)
{
    int n = 0;
    if (!value)
        return 0;
    const char *p = value, *it;
    size_t len;
    while (n < max && next_item(&p, &it, &len)) {
        char ad[256];
        one_address(it, len, NULL, 0, ad, sizeof(ad));
        if (strchr(ad, '@'))
            snprintf(addr[n++], 256, "%s", ad);
    }
    return n;
}

/* ---- parameters of Content-Type / Content-Disposition ---- */

static int pct_decode(const char *s, size_t n, uint8_t *out)
{
    int o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '%' && i + 2 < n && hexv(s[i + 1]) >= 0 && hexv(s[i + 2]) >= 0) {
            out[o++] = (uint8_t)(hexv(s[i + 1]) << 4 | hexv(s[i + 2]));
            i += 2;
        } else {
            out[o++] = (uint8_t)s[i];
        }
    }
    return o;
}

/* The parameter `key` of a header value ("text/plain; charset=utf-8"), as UTF-8. */
static bool header_param(const char *val, const char *key, char *out, size_t cap)
{
    out[0] = 0;
    size_t kl = strlen(key);
    const char *s = strchr(val, ';');
    char plain[512] = "", ext[512] = "", extcs[40] = "";
    struct { int idx; bool enc; char v[512]; } piece[16];
    int np = 0;
    bool have_plain = false, have_ext = false;
    while (s && *s) {
        s++;
        while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
            s++;
        const char *ns = s;
        while (*s && *s != '=' && *s != ';')
            s++;
        if (*s != '=')
            continue;
        size_t nl = (size_t)(s - ns);
        while (nl && (ns[nl - 1] == ' ' || ns[nl - 1] == '\t'))
            nl--;
        s++;
        char v[512];
        size_t vl = 0;
        if (*s == '"') {
            s++;
            while (*s && *s != '"' && vl < sizeof(v) - 1) {
                if (*s == '\\' && s[1])
                    s++;
                v[vl++] = *s++;
            }
            if (*s == '"')
                s++;
        } else {
            while (*s && *s != ';' && *s != ' ' && vl < sizeof(v) - 1)
                v[vl++] = *s++;
        }
        v[vl] = 0;
        if (nl < kl || strncasecmp(ns, key, kl))
            goto next;
        if (nl == kl) {
            snprintf(plain, sizeof(plain), "%s", v);
            have_plain = true;
        } else if (ns[kl] == '*') {
            const char *r = ns + kl + 1;
            size_t rl = nl - kl - 1;
            if (rl == 0) {                                      /* key*=cs'lang'text */
                const char *a1 = strchr(v, '\''), *a2 = a1 ? strchr(a1 + 1, '\'') : NULL;
                if (a2) {
                    snprintf(extcs, sizeof(extcs), "%.*s", (int)MIN_((size_t)(a1 - v), sizeof(extcs) - 1), v);
                    uint8_t *tmp = malloc(strlen(a2 + 1) + 1);
                    if (tmp) {
                        int l = pct_decode(a2 + 1, strlen(a2 + 1), tmp);
                        char *u = mm_to_utf8(extcs, (const char *)tmp, (size_t)l, NULL);
                        snprintf(ext, sizeof(ext), "%s", u ? u : "");
                        free(u);
                        free(tmp);
                        have_ext = true;
                    }
                }
            } else if (isdigit((unsigned char)r[0]) && np < 16) {   /* key*0=..., key*1*=... */
                piece[np].idx = atoi(r);
                piece[np].enc = r[rl - 1] == '*';
                snprintf(piece[np].v, sizeof(piece[np].v), "%s", v);
                np++;
            }
        }
    next:
        while (*s && *s != ';')
            s++;
    }
    if (np) {
        struct sb b = { 0 };
        char cs[40] = "";
        for (int want = 0; want < 16; want++)
            for (int i = 0; i < np; i++)
                if (piece[i].idx == want) {
                    const char *t = piece[i].v;
                    if (piece[i].enc) {
                        if (want == 0) {
                            const char *a1 = strchr(t, '\''), *a2 = a1 ? strchr(a1 + 1, '\'') : NULL;
                            if (a2) {
                                snprintf(cs, sizeof(cs), "%.*s", (int)MIN_((size_t)(a1 - t), sizeof(cs) - 1), t);
                                t = a2 + 1;
                            }
                        }
                        uint8_t tmp[300];
                        int l = pct_decode(t, strlen(t), tmp);
                        char *u = mm_to_utf8(cs[0] ? cs : NULL, (const char *)tmp, (size_t)l, NULL);
                        if (u)
                            sb_str(&b, u);
                        free(u);
                    } else {
                        sb_str(&b, t);
                    }
                }
        if (b.p) {
            snprintf(ext, sizeof(ext), "%s", b.p);
            have_ext = true;
        }
        free(b.p);
    }
    if (have_ext) {
        snprintf(out, cap, "%s", ext);
        return true;
    }
    if (have_plain) {
        char *d = mm_decode_words(plain);
        snprintf(out, cap, "%s", d ? d : plain);
        free(d);
        return true;
    }
    return false;
}

/* ---- HTML as text ---- */

static const struct { const char *n; uint32_t cp; } ENT[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", ' ' }, { "auml", 0xe4 }, { "ouml", 0xf6 }, { "uuml", 0xfc },
    { "otilde", 0xf5 }, { "Auml", 0xc4 }, { "Ouml", 0xd6 }, { "Uuml", 0xdc }, { "Otilde", 0xd5 }, { "szlig", 0xdf }, { "euro", 0x20ac }, { "copy", 0xa9 },
    { "reg", 0xae }, { "hellip", 0x2026 }, { "mdash", 0x2014 }, { "ndash", 0x2013 }, { "laquo", 0xab }, { "raquo", 0xbb }, { "lsquo", 0x2018 },
    { "rsquo", 0x2019 }, { "ldquo", 0x201c }, { "rdquo", 0x201d }, { "bull", 0x2022 }, { "middot", 0xb7 }, { "scaron", 0x161 }, { "Scaron", 0x160 },
    { "zcaron", 0x17e }, { "Zcaron", 0x17d }, { "eacute", 0xe9 }, { "egrave", 0xe8 }, { "aacute", 0xe1 }, { "deg", 0xb0 }, { "trade", 0x2122 },
    { "times", 0xd7 }, { "divide", 0xf7 }, { "frac12", 0xbd }, { "pound", 0xa3 }, { "yen", 0xa5 }, { "cent", 0xa2 }, { "sect", 0xa7 }, { "para", 0xb6 },
    { "plusmn", 0xb1 }, { "iquest", 0xbf }, { "iexcl", 0xa1 }, { "larr", 0x2190 }, { "rarr", 0x2192 }, { "zwnj", 0x200c }, { "zwj", 0x200d }, { "shy", 0xad },
    { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "thinsp", 0x2009 }, { "iacute", 0xed }, { "oacute", 0xf3 }, { "uacute", 0xfa }, { "ntilde", 0xf1 },
    { "ccedil", 0xe7 }, { "aring", 0xe5 }, { "aelig", 0xe6 }, { "oslash", 0xf8 }, { "sbquo", 0x201a }, { "bdquo", 0x201e },
};

static bool tag_is(const char *t, size_t n, const char *name)
{
    size_t l = strlen(name);
    return n == l && !strncasecmp(t, name, l);
}

size_t mm_entity(const char *s, size_t n, uint32_t *cp)
{
    if (n < 3 || s[0] != '&')
        return 0;
    size_t j = 1;
    while (j < n && j < 10 && (isalnum((unsigned char)s[j]) || s[j] == '#'))
        j++;
    if (j >= n || s[j] != ';')
        return 0;
    uint32_t c = 0;
    if (s[1] == '#') {
        bool hex = s[2] == 'x' || s[2] == 'X';
        for (size_t k = hex ? 3 : 2; k < j; k++) {
            int d = isdigit((unsigned char)s[k]) ? s[k] - '0' : hex && isxdigit((unsigned char)s[k]) ? (tolower((unsigned char)s[k]) - 'a') + 10 : -1;
            if (d < 0 || c > 0x110000)
                return 0;
            c = c * (hex ? 16 : 10) + (uint32_t)d;
        }
    } else {
        for (size_t k = 0; k < sizeof(ENT) / sizeof(ENT[0]); k++)
            if (strlen(ENT[k].n) == j - 1 && !strncmp(s + 1, ENT[k].n, j - 1))
                c = ENT[k].cp == ' ' ? 0xa0 : ENT[k].cp;
    }
    if (!c || c >= 0x110000 || (c >= 0xd800 && c < 0xe000))
        return 0;
    *cp = c;
    return j + 1;
}

char *mm_html_text(const char *html, size_t n)
{
    struct sb b = { 0 };
    bool space = false;                                         /* a blank is owed before the next word */
    size_t i = 0;
    while (i < n) {
        char c = html[i];
        if (c == '<') {
            if (i + 3 < n && !strncmp(html + i, "<!--", 4)) {
                const char *e = NULL;
                for (size_t k = i + 4; k + 2 < n; k++)
                    if (!strncmp(html + k, "-->", 3)) {
                        e = html + k + 3;
                        break;
                    }
                i = e ? (size_t)(e - html) : n;
                continue;
            }
            size_t j = i + 1;
            bool closing = j < n && html[j] == '/';
            if (closing)
                j++;
            size_t ts = j;
            while (j < n && (isalnum((unsigned char)html[j]) || html[j] == '!'))
                j++;
            size_t tl = j - ts;
            while (j < n && html[j] != '>') {                   /* the rest of the tag (quotes may hold a '>') */
                if (html[j] == '"' || html[j] == '\'') {
                    char q = html[j++];
                    while (j < n && html[j] != q)
                        j++;
                }
                if (j < n)
                    j++;
            }
            i = j < n ? j + 1 : n;
            if (!tl)
                continue;
            const char *t = html + ts;
            if (!closing && (tag_is(t, tl, "style") || tag_is(t, tl, "script") || tag_is(t, tl, "head") || tag_is(t, tl, "title"))) {
                char endt[16];
                snprintf(endt, sizeof(endt), "</%.*s", (int)tl, t);
                size_t el = strlen(endt);
                size_t k = i;
                for (; k + el <= n; k++)
                    if (!strncasecmp(html + k, endt, el))
                        break;
                while (k < n && html[k] != '>')
                    k++;
                i = k < n ? k + 1 : n;
                continue;
            }
            bool brk = tag_is(t, tl, "br") || tag_is(t, tl, "hr");
            bool blk = tag_is(t, tl, "p") || tag_is(t, tl, "div") || tag_is(t, tl, "tr") || tag_is(t, tl, "table") || tag_is(t, tl, "blockquote") ||
                       tag_is(t, tl, "li") || tag_is(t, tl, "ul") || tag_is(t, tl, "ol") || (tl == 2 && (t[0] == 'h' || t[0] == 'H') && isdigit((unsigned char)t[1]));
            /* a paragraph that an item begins with stays on the line of its mark */
            bool marked = b.n >= 4 && !memcmp(b.p + b.n - 4, "\xe2\x80\xa2 ", 4);
            if (marked && blk && !closing && !tag_is(t, tl, "li") && !tag_is(t, tl, "ul") && !tag_is(t, tl, "ol")) {
                space = false;
                continue;
            }
            if (brk || blk) {
                if (b.n && b.p[b.n - 1] != '\n')
                    sb_ch(&b, '\n');
                else if (brk && b.n >= 2 && b.p[b.n - 2] != '\n')
                    sb_ch(&b, '\n');
                if (!closing && tag_is(t, tl, "li"))
                    sb_str(&b, "\xe2\x80\xa2 ");
                if (closing && (tag_is(t, tl, "p") || tag_is(t, tl, "h1") || tag_is(t, tl, "h2") || tag_is(t, tl, "h3")) && b.n >= 1 && b.p[b.n - 1] == '\n' &&
                    !(b.n >= 2 && b.p[b.n - 2] == '\n'))
                    sb_ch(&b, '\n');
                space = false;
            } else if (tag_is(t, tl, "td") || tag_is(t, tl, "th")) {
                space = true;
            }
            continue;
        }
        if (c == '&') {
            size_t j = i + 1;
            while (j < n && j - i < 10 && (isalnum((unsigned char)html[j]) || html[j] == '#'))
                j++;
            if (j < n && html[j] == ';') {
                uint32_t cp = 0;
                if (html[i + 1] == '#') {
                    cp = html[i + 2] == 'x' || html[i + 2] == 'X' ? (uint32_t)strtoul(html + i + 3, NULL, 16) : (uint32_t)strtoul(html + i + 2, NULL, 10);
                } else {
                    for (size_t k = 0; k < sizeof(ENT) / sizeof(ENT[0]); k++)
                        if (strlen(ENT[k].n) == j - i - 1 && !strncmp(html + i + 1, ENT[k].n, j - i - 1))
                            cp = ENT[k].cp;
                }
                if (cp && cp < 0x110000 && !(cp >= 0xd800 && cp < 0xe000)) {
                    if (cp == ' ' || cp == 0xa0) {
                        space = true;
                    } else {
                        if (space && b.n && b.p[b.n - 1] != '\n')
                            sb_ch(&b, ' ');
                        space = false;
                        sb_cp(&b, cp);
                    }
                    i = j + 1;
                    continue;
                }
            }
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = true;
            i++;
            continue;
        }
        if (space && b.n && b.p[b.n - 1] != '\n')
            sb_ch(&b, ' ');
        space = false;
        sb_ch(&b, c);
        i++;
    }
    char *r = sb_take(&b);
    size_t o = 0;                                               /* no more than one empty line in a row, none at the ends */
    int nl = 0;
    bool start = true;
    for (size_t k = 0; r[k]; k++) {
        if (r[k] == '\n') {
            nl++;
            if (start || nl > 2)
                continue;
        } else {
            nl = 0;
            start = false;
        }
        r[o++] = r[k];
    }
    while (o && (r[o - 1] == '\n' || r[o - 1] == ' '))
        o--;
    r[o] = 0;
    return r;
}

/* ---- modified UTF-7 (folder names) ---- */

char *mm_utf7_decode(const char *s)
{
    struct sb b = { 0 };
    for (size_t i = 0; s[i];) {
        if (s[i] != '&') {
            sb_ch(&b, s[i++]);
            continue;
        }
        if (s[i + 1] == '-') {
            sb_ch(&b, '&');
            i += 2;
            continue;
        }
        size_t j = i + 1;
        while (s[j] && s[j] != '-')
            j++;
        size_t l = j - i - 1;
        char *t = dup_n(s + i + 1, l);
        uint8_t *raw = t ? malloc(l + 4) : NULL;
        if (!raw) {
            free(t);
            break;
        }
        for (size_t k = 0; k < l; k++)
            if (t[k] == ',')
                t[k] = '/';
        size_t rl = mm_base64(t, l, raw);
        for (size_t k = 0; k + 1 < rl; k += 2) {
            uint32_t u = (uint32_t)raw[k] << 8 | raw[k + 1];
            if (u >= 0xd800 && u < 0xdc00 && k + 3 < rl) {
                uint32_t lo = (uint32_t)raw[k + 2] << 8 | raw[k + 3];
                if (lo >= 0xdc00 && lo < 0xe000) {
                    u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
                    k += 2;
                }
            }
            sb_cp(&b, u >= 0xd800 && u < 0xe000 ? '?' : u);
        }
        free(raw);
        free(t);
        i = s[j] ? j + 1 : j;
    }
    return sb_take(&b);
}

char *mm_utf7_encode(const char *u)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+,";
    struct sb b = { 0 };
    size_t n = strlen(u);
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)u[i];
        if (c >= 0x20 && c < 0x7f) {
            if (c == '&')
                sb_str(&b, "&-");
            else
                sb_ch(&b, (char)c);
            i++;
            continue;
        }
        uint8_t *u16 = malloc((n - i) * 4 + 4);
        if (!u16)
            break;
        size_t ul = 0;
        while (i < n && !((unsigned char)u[i] >= 0x20 && (unsigned char)u[i] < 0x7f)) {
            int l = utf8_len((const unsigned char *)u + i, n - i);
            uint32_t cp = (unsigned char)u[i];
            if (l == 0) {
                cp = '?';
                l = 1;
            } else if (l == 2) {
                cp = (cp & 0x1f) << 6 | ((unsigned char)u[i + 1] & 0x3f);
            } else if (l == 3) {
                cp = (cp & 0x0f) << 12 | ((unsigned char)u[i + 1] & 0x3f) << 6 | ((unsigned char)u[i + 2] & 0x3f);
            } else if (l == 4) {
                cp = (cp & 0x07) << 18 | ((unsigned char)u[i + 1] & 0x3f) << 12 | ((unsigned char)u[i + 2] & 0x3f) << 6 | ((unsigned char)u[i + 3] & 0x3f);
            }
            i += (size_t)l;
            if (cp >= 0x10000) {
                cp -= 0x10000;
                uint32_t hi = 0xd800 + (cp >> 10), lo = 0xdc00 + (cp & 0x3ff);
                u16[ul++] = (uint8_t)(hi >> 8);
                u16[ul++] = (uint8_t)hi;
                u16[ul++] = (uint8_t)(lo >> 8);
                u16[ul++] = (uint8_t)lo;
            } else {
                u16[ul++] = (uint8_t)(cp >> 8);
                u16[ul++] = (uint8_t)cp;
            }
        }
        sb_ch(&b, '&');
        uint32_t acc = 0;
        int bits = 0;
        for (size_t k = 0; k < ul; k++) {
            acc = acc << 8 | u16[k];
            bits += 8;
            while (bits >= 6) {
                bits -= 6;
                sb_ch(&b, B64[(acc >> bits) & 63]);
            }
        }
        if (bits)
            sb_ch(&b, B64[(acc << (6 - bits)) & 63]);
        sb_ch(&b, '-');
        free(u16);
    }
    return sb_take(&b);
}

/* ---- the MIME tree ---- */

struct walk {
    struct mm_msg *m;
    struct sb text;
    bool plain_seen;
    const char *cid;                    /* the Content-ID of the entity being read */
    bool html_pass;                     /* reading the HTML of an alternative: its text is not wanted, its pictures are */
    int nutf;
};

static void split_entity(const char *p, size_t n, size_t *hl, size_t *bo)
{
    if (n >= 2 && p[0] == '\r' && p[1] == '\n') {               /* no headers at all */
        *hl = 0;
        *bo = 2;
        return;
    }
    if (n >= 1 && p[0] == '\n') {
        *hl = 0;
        *bo = 1;
        return;
    }
    for (size_t i = 0; i < n; i++)
        if (p[i] == '\n' && i + 1 < n) {
            if (p[i + 1] == '\n') {
                *hl = i + 1;
                *bo = i + 2;
                return;
            }
            if (p[i + 1] == '\r' && i + 2 < n && p[i + 2] == '\n') {
                *hl = i + 1;
                *bo = i + 3;
                return;
            }
        }
    *hl = n;
    *bo = n;
}

static void lower_type(const char *ct, char *type, size_t cap)
{
    size_t k = 0;
    while (ct[k] && ct[k] != ';' && ct[k] != ' ' && k < cap - 1) {
        type[k] = (char)tolower((unsigned char)ct[k]);
        k++;
    }
    type[k] = 0;
}

static void add_attachment(struct walk *w, const char *type, const char *name, bool inl, uint8_t *data, size_t len)
{
    if (w->m->npart >= MM_PARTS) {
        free(data);
        return;
    }
    struct mm_part *np = realloc(w->m->part, sizeof(*np) * (size_t)(w->m->npart + 1));
    if (!np) {
        free(data);
        return;
    }
    w->m->part = np;
    struct mm_part *p = &np[w->m->npart++];
    memset(p, 0, sizeof(*p));
    snprintf(p->type, sizeof(p->type), "%s", type);
    snprintf(p->name, sizeof(p->name), "%s", name);
    p->inl = inl;
    if (w->cid) {
        const char *c = w->cid[0] == '<' ? w->cid + 1 : w->cid;
        snprintf(p->cid, sizeof(p->cid), "%.*s", (int)strcspn(c, ">"), c);
    }
    p->data = data;
    p->len = len;
}

/* The content of a leaf entity, its transfer encoding undone. malloc'd, NUL terminated one past *len. */
static uint8_t *decode_body(const char *body, size_t n, const char *cte, size_t *len)
{
    uint8_t *o = malloc(n + 8);
    if (!o) {
        *len = 0;
        return NULL;
    }
    size_t l;
    if (cte && !strncasecmp(cte, "base64", 6))
        l = mm_base64(body, n, o);
    else if (cte && !strncasecmp(cte, "quoted-printable", 16))
        l = mm_qp(body, n, o, false);
    else {
        memcpy(o, body, n);
        l = n;
    }
    o[l] = 0;
    *len = l;
    return o;
}

static void walk_entity(struct walk *w, const char *p, size_t n, int depth);

static void add_text(struct walk *w, char *u, bool html)
{
    if (!u)
        return;
    size_t o = 0;
    for (size_t k = 0; u[k]; k++)                               /* the lines end with LF, a NUL or a bare CR is dropped */
        if (u[k] != '\r' && u[k])
            u[o++] = u[k];
    u[o] = 0;
    while (o && (u[o - 1] == '\n' || u[o - 1] == ' '))
        u[--o] = 0;
    if (o && w->text.n + o < MM_TEXT_MAX) {
        if (w->text.n)
            sb_str(&w->text, "\n\n");
        sb_add(&w->text, u, o);
        if (!html)
            w->plain_seen = true;
    }
    free(u);
}

static void walk_multipart(struct walk *w, const char *body, size_t n, const char *boundary, bool alternative, int depth)
{
    size_t bl = strlen(boundary);
    if (!bl)
        return;
    struct { const char *p; size_t n; } part[200];
    int np = 0;
    const char *start = NULL;
    size_t i = 0;
    while (i < n) {                                             /* every line that is a delimiter */
        size_t e = i;
        while (e < n && body[e] != '\n')
            e++;
        if (e - i >= bl + 2 && body[i] == '-' && body[i + 1] == '-' && !strncmp(body + i + 2, boundary, bl)) {
            bool last = e - i >= bl + 4 && body[i + 2 + bl] == '-' && body[i + 3 + bl] == '-';
            if (start && np < 200) {
                size_t pe = i;
                if (pe > 0 && body[pe - 1] == '\n')
                    pe--;
                if (pe > 0 && body[pe - 1] == '\r')
                    pe--;
                part[np].p = start;
                part[np].n = pe > (size_t)(start - body) ? pe - (size_t)(start - body) : 0;
                np++;
            }
            if (last) {
                start = NULL;
                break;
            }
            start = body + (e < n ? e + 1 : n);
        }
        i = e < n ? e + 1 : n;
    }
    if (start && np < 200) {                                    /* no closing delimiter: the rest is the last part */
        part[np].p = start;
        part[np].n = n - (size_t)(start - body);
        np++;
    }
    if (alternative && np > 0) {
        int pick = -1;
        for (int k = 0; k < np && pick < 0; k++) {
            size_t hl, bo;
            split_entity(part[k].p, part[k].n, &hl, &bo);
            char *ct = mm_header_value(part[k].p, hl, "Content-Type");
            char type[64];
            lower_type(ct ? ct : "text/plain", type, sizeof(type));
            if (!strcmp(type, "text/plain"))
                pick = k;
            free(ct);
        }
        /* an invitation is one of the alternatives, and is kept beside whichever is read */
        bool cal[sizeof(part) / sizeof(part[0])];
        int rich = -1;
        for (int k = 0; k < np; k++) {
            size_t hl, bo;
            split_entity(part[k].p, part[k].n, &hl, &bo);
            char *ct = mm_header_value(part[k].p, hl, "Content-Type");
            cal[k] = ct && !strncasecmp(ct, "text/calendar", 13);
            free(ct);
            if (!cal[k])
                rich = k;
        }
        int read = pick >= 0 ? pick : rich >= 0 ? rich : np - 1;
        walk_entity(w, part[read].p, part[read].n, depth + 1);
        if (pick >= 0 && rich >= 0 && pick != rich && !w->m->html) {    /* the plain part is the text; the page is the richest of the others */
            w->html_pass = true;
            walk_entity(w, part[rich].p, part[rich].n, depth + 1);
            w->html_pass = false;
        }
        for (int k = 0; k < np; k++)
            if (cal[k] && k != read)
                walk_entity(w, part[k].p, part[k].n, depth + 1);
        return;
    }
    for (int k = 0; k < np; k++)
        walk_entity(w, part[k].p, part[k].n, depth + 1);
}

static void walk_entity(struct walk *w, const char *p, size_t n, int depth)
{
    if (depth > MM_DEPTH)
        return;
    size_t hl, bo;
    split_entity(p, n, &hl, &bo);
    const char *body = p + bo;
    size_t bn = n - bo;
    char *ct = mm_header_value(p, hl, "Content-Type");
    char *cte = mm_header_value(p, hl, "Content-Transfer-Encoding");
    char *cd = mm_header_value(p, hl, "Content-Disposition");
    char type[64];
    lower_type(ct ? ct : "text/plain", type, sizeof(type));
    bool attach = cd && !strncasecmp(cd, "attachment", 10);
    bool inl = cd && !strncasecmp(cd, "inline", 6);
    char name[200] = "";
    if (!(cd && header_param(cd, "filename", name, sizeof(name))) && ct)
        header_param(ct, "name", name, sizeof(name));

    if (!strncmp(type, "multipart/", 10)) {
        char bd[200];
        if (ct && header_param(ct, "boundary", bd, sizeof(bd)))
            walk_multipart(w, body, bn, bd, !strcmp(type, "multipart/alternative"), depth);
    } else if ((!strcmp(type, "text/plain") || !strcmp(type, "text/html")) && !attach) {
        size_t l;
        uint8_t *raw = decode_body(body, bn, cte, &l);
        if (raw) {
            char cs[40] = "";
            if (ct)
                header_param(ct, "charset", cs, sizeof(cs));
            int bad = 0;
            char *u = mm_to_utf8(cs[0] ? cs : NULL, (const char *)raw, l, &bad);
            w->nutf += bad;
            free(raw);
            if (u && !strcmp(type, "text/html")) {
                if (!w->m->html && *u)
                    w->m->html = strdup(u);             /* (the first one is the letter's page) */
                char *t = mm_html_text(u, strlen(u));
                free(u);
                u = t;
            }
            if (w->html_pass)
                free(u);                                /* (the plain part was read already) */
            else
                add_text(w, u, !strcmp(type, "text/html"));
        }
    } else {
        size_t l;
        uint8_t *raw;
        char *id = mm_header_value(p, hl, "Content-ID");
        w->cid = id;
        if (!strcmp(type, "message/rfc822")) {
            raw = decode_body(body, bn, cte, &l);
            if (!name[0])
                snprintf(name, sizeof(name), "message.eml");
        } else {
            raw = decode_body(body, bn, cte, &l);
        }
        if (!name[0] && !strcmp(type, "text/calendar"))
            snprintf(name, sizeof(name), "invite.ics");
        if (raw)
            add_attachment(w, type, name, inl, raw, l);
        w->cid = NULL;
        free(id);
    }
    free(ct);
    free(cte);
    free(cd);
}

int mm_parse(const char *raw, size_t n, struct mm_msg *m)
{
    memset(m, 0, sizeof(*m));
    struct walk w = { .m = m };
    size_t hl, bo;
    split_entity(raw, n, &hl, &bo);
    m->from = mm_header_value(raw, hl, "From");
    m->to = mm_header_value(raw, hl, "To");
    m->cc = mm_header_value(raw, hl, "Cc");
    m->bcc = mm_header_value(raw, hl, "Bcc");
    m->reply_to = mm_header_value(raw, hl, "Reply-To");
    m->msgid = mm_header_value(raw, hl, "Message-ID");
    m->irt = mm_header_value(raw, hl, "In-Reply-To");
    m->refs = mm_header_value(raw, hl, "References");
    m->date_text = mm_header_value(raw, hl, "Date");
    m->date = mm_date(m->date_text);
    char *sj = mm_header_value(raw, hl, "Subject");
    if (sj) {
        m->subject = mm_decode_words(sj);
        free(sj);
    }
    walk_entity(&w, raw, n, 0);
    m->html_only = w.text.n && !w.plain_seen;
    for (int i = 0; m->html && i < m->npart; i++) {             /* the pictures that the page shows are no attachments */
        struct mm_part *q = &m->part[i];
        if (!q->cid[0] || strncmp(q->type, "image/", 6))
            continue;
        char ref[220];
        snprintf(ref, sizeof(ref), "cid:%s", q->cid);
        q->embedded = strstr(m->html, ref) != NULL;
    }
    m->nutf = w.nutf;
    m->text = sb_take(&w.text);
    return 0;
}

void mm_free(struct mm_msg *m)
{
    free(m->from);
    free(m->to);
    free(m->cc);
    free(m->bcc);
    free(m->subject);
    free(m->date_text);
    free(m->msgid);
    free(m->reply_to);
    free(m->irt);
    free(m->refs);
    free(m->text);
    free(m->html);
    for (int i = 0; i < m->npart; i++)
        free(m->part[i].data);
    free(m->part);
    memset(m, 0, sizeof(*m));
}


/* ---- writing a message ---- */

static bool ascii_only(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s >= 0x80 || (unsigned char)*s < 0x20)
            return false;
    return true;
}

static void b64_out(struct sb *b, const uint8_t *s, size_t n)
{
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)s[i] << 16 | (i + 1 < n ? (uint32_t)s[i + 1] << 8 : 0) | (i + 2 < n ? s[i + 2] : 0);
        sb_ch(b, T[v >> 18]);
        sb_ch(b, T[(v >> 12) & 63]);
        sb_ch(b, i + 1 < n ? T[(v >> 6) & 63] : '=');
        sb_ch(b, i + 2 < n ? T[v & 63] : '=');
    }
}

/* Words of at most 45 bytes (60 characters of base64: "=?UTF-8?B?" and "?=" make 72), cut between characters, joined by a folded blank. */
char *mm_encode_words(const char *u)
{
    if (ascii_only(u))
        return strdup(u);
    struct sb b = { 0 };
    size_t n = strlen(u), i = 0;
    while (i < n) {
        size_t e = i;
        while (e < n) {
            int l = utf8_len((const unsigned char *)u + e, n - e);
            if (l <= 0)
                l = 1;
            if (e + (size_t)l - i > 45)
                break;
            e += (size_t)l;
        }
        if (e == i)
            e = i + 1;
        if (b.n)
            sb_str(&b, "\r\n ");
        sb_str(&b, "=?UTF-8?B?");
        b64_out(&b, (const uint8_t *)u + i, e - i);
        sb_str(&b, "?=");
        i = e;
    }
    return sb_take(&b);
}

char *mm_format_addresses(const char *typed)
{
    struct sb b = { 0 };
    const char *p = typed ? typed : "", *it;
    size_t len;
    while (next_item(&p, &it, &len)) {
        char name[256], addr[256];
        one_address(it, len, name, sizeof(name), addr, sizeof(addr));
        if (!addr[0])
            continue;
        if (b.n)
            sb_str(&b, ",\r\n ");
        if (!name[0] || !strcmp(name, addr)) {
            sb_str(&b, addr);
            continue;
        }
        char *w = NULL;
        if (!ascii_only(name)) {
            w = mm_encode_words(name);
        } else {                                                /* a quoted string when it holds a special */
            bool special = strpbrk(name, "()<>[]:;@\\,.\"") != NULL;
            struct sb q = { 0 };
            if (special)
                sb_ch(&q, '"');
            for (char *c = name; *c; c++) {
                if (special && (*c == '"' || *c == '\\'))
                    sb_ch(&q, '\\');
                sb_ch(&q, *c);
            }
            if (special)
                sb_ch(&q, '"');
            w = sb_take(&q);
        }
        sb_str(&b, w ? w : name);
        free(w);
        sb_str(&b, " <");
        sb_str(&b, addr);
        sb_ch(&b, '>');
    }
    return sb_take(&b);
}

/* "Name: value", an ASCII value folded at blanks to stay under 78 columns; a value that is already folded (words) is left as it is. */
static void header_line(struct sb *o, const char *name, const char *value)
{
    if (!value || !*value)
        return;
    size_t col = strlen(name) + 2;
    sb_str(o, name);
    sb_str(o, ": ");
    if (strchr(value, '\n')) {
        sb_str(o, value);
        sb_str(o, "\r\n");
        return;
    }
    const char *p = value;
    while (*p) {
        const char *e = p;
        while (*e && *e != ' ')
            e++;
        size_t wl = (size_t)(e - p);
        if (col + wl > 76 && col > strlen(name) + 2) {
            sb_str(o, "\r\n ");
            col = 1;
        }
        sb_add(o, p, wl);
        col += wl;
        if (*e == ' ') {
            sb_ch(o, ' ');
            col++;
            e++;
        }
        p = e;
    }
    sb_str(o, "\r\n");
}

static void qp_body(struct sb *o, const char *s)
{
    size_t col = 0;
    for (size_t i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '\r')
            continue;
        if (c == '\n') {
            sb_str(o, "\r\n");
            col = 0;
            continue;
        }
        bool eol = s[i + 1] == '\n' || s[i + 1] == '\r' || !s[i + 1];
        bool enc = c == '=' || c >= 0x7f || (c < 0x20 && c != '\t') || ((c == ' ' || c == '\t') && eol);
        size_t w = enc ? 3 : 1;
        if (col + w > 75) {                                     /* a soft break: "=" at the end of a line of at most 76 */
            sb_str(o, "=\r\n");
            col = 0;
        }
        if (enc) {
            static const char H[] = "0123456789ABCDEF";
            sb_ch(o, '=');
            sb_ch(o, H[c >> 4]);
            sb_ch(o, H[c & 15]);
        } else {
            sb_ch(o, (char)c);
        }
        col += w;
    }
}

char *mm_edit_addresses(const char *value)
{
    struct sb b = { 0 };
    const char *p = value ? value : "", *it;
    size_t len;
    while (next_item(&p, &it, &len)) {
        char name[256] = "", addr[256] = "";
        one_address(it, len, name, sizeof(name), addr, sizeof(addr));
        if (!addr[0])
            continue;
        if (b.n)
            sb_str(&b, ", ");
        if (!name[0] || !strcmp(name, addr)) {
            sb_str(&b, addr);
            continue;
        }
        bool special = strpbrk(name, "()<>[]:;@\\,\"") != NULL;
        if (special)
            sb_ch(&b, '"');
        for (const char *c = name; *c; c++) {
            if (special && (*c == '"' || *c == '\\'))
                sb_ch(&b, '\\');
            sb_ch(&b, *c);
        }
        if (special)
            sb_ch(&b, '"');
        sb_str(&b, " <");
        sb_str(&b, addr);
        sb_ch(&b, '>');
    }
    return sb_take(&b);
}

const char *mm_type_for(const char *name)
{
    static const char *const T[][2] = {
        { "txt", "text/plain" }, { "md", "text/markdown" }, { "csv", "text/csv" }, { "htm", "text/html" }, { "html", "text/html" },
        { "pdf", "application/pdf" }, { "png", "image/png" }, { "jpg", "image/jpeg" }, { "jpeg", "image/jpeg" }, { "gif", "image/gif" },
        { "webp", "image/webp" }, { "svg", "image/svg+xml" }, { "mp3", "audio/mpeg" }, { "ogg", "audio/ogg" }, { "wav", "audio/wav" },
        { "mp4", "video/mp4" }, { "webm", "video/webm" }, { "zip", "application/zip" }, { "gz", "application/gzip" },
        { "7z", "application/x-7z-compressed" }, { "json", "application/json" }, { "xml", "application/xml" }, { "ics", "text/calendar" },
        { "vcf", "text/vcard" }, { "doc", "application/msword" }, { "xls", "application/vnd.ms-excel" },
        { "odt", "application/vnd.oasis.opendocument.text" }, { "ods", "application/vnd.oasis.opendocument.spreadsheet" },
        { "docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
        { "xlsx", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet" },
    };
    const char *dot = name ? strrchr(name, '.') : NULL;
    for (size_t k = 0; dot && k < sizeof(T) / sizeof(T[0]); k++)
        if (!strcasecmp(dot + 1, T[k][0]))
            return T[k][1];
    return "application/octet-stream";
}

static void base64_body(struct sb *b, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i += 57) {                      /* 76 characters a line */
        b64_out(b, data + i, len - i < 57 ? len - i : 57);
        sb_str(b, "\r\n");
    }
}

/* A text entity of its own: the headers and the body, 7bit or quoted-printable. */
static void text_entity(struct sb *b, const char *subtype, const char *body)
{
    bool ascii = true;
    size_t line = 0;
    for (const char *c = body; *c; c++) {
        line = *c == '\n' ? 0 : line + 1;
        if ((unsigned char)*c >= 0x80 || *c == '=' || line > 900)
            ascii = false;
    }
    sb_str(b, "Content-Type: text/");
    sb_str(b, subtype);
    sb_str(b, "; charset=utf-8\r\n");
    sb_str(b, ascii ? "Content-Transfer-Encoding: 7bit\r\n\r\n" : "Content-Transfer-Encoding: quoted-printable\r\n\r\n");
    if (ascii) {
        for (const char *c = body; *c; c++) {
            if (*c == '\r')
                continue;
            if (*c == '\n')
                sb_str(b, "\r\n");
            else
                sb_ch(b, *c);
        }
        sb_str(b, "\r\n");
    } else {
        qp_body(b, body);
        sb_str(b, "\r\n");
    }
}

static void multipart_open(struct sb *b, const char *subtype, char *bound, size_t n)
{
    static unsigned serial;
    snprintf(bound, n, "=_mellagui_%llx_%x_%x_%u", (unsigned long long)time(NULL), (unsigned)getpid(), (unsigned)rand(), ++serial);
    sb_str(b, "Content-Type: multipart/");
    sb_str(b, subtype);
    sb_str(b, ";\r\n boundary=\"");
    sb_str(b, bound);
    sb_str(b, "\"\r\n\r\n");
}

static void part_start(struct sb *b, const char *bound)
{
    sb_str(b, "--");
    sb_str(b, bound);
    sb_str(b, "\r\n");
}

static void multipart_close(struct sb *b, const char *bound)
{
    sb_str(b, "--");
    sb_str(b, bound);
    sb_str(b, "--\r\n");
}

/* A type that may be written back into a header: "a/b" of plain characters. A multipart or a message is sent as plain bytes. */
static const char *safe_type(const char *t)
{
    if (t && !strcmp(t, MM_REPLY_TYPE))                         /* (the one type with parameters: an answer to an invitation) */
        return t;
    const char *sl = t ? strchr(t, '/') : NULL;
    if (!sl || sl == t || !sl[1] || strchr(sl + 1, '/') || !strncasecmp(t, "multipart/", 10) || !strncasecmp(t, "message/", 8))
        return "application/octet-stream";
    for (const char *c = t; *c; c++)
        if (!isalnum((unsigned char)*c) && !strchr("/+-._", *c))
            return "application/octet-stream";
    return t;
}

/* The file name: filename="x" when it is short plain ASCII, else RFC 2231 (filename*0*=UTF-8''...; pieces cut between characters). */
static void disposition(struct sb *b, const char *name)
{
    sb_str(b, "Content-Disposition: attachment;\r\n");
    if (ascii_only(name) && strlen(name) <= 60) {
        sb_str(b, " filename=\"");
        for (const char *c = name; *c; c++) {
            if (*c == '"' || *c == '\\')
                sb_ch(b, '\\');
            sb_ch(b, *c);
        }
        sb_str(b, "\"\r\n");
        return;
    }
    static const char H[] = "0123456789ABCDEF";
    size_t n = strlen(name), i = 0;
    for (int k = 0; i < n; k++) {
        char tmp[40];
        snprintf(tmp, sizeof(tmp), " filename*%d*=%s", k, k ? "" : "UTF-8''");
        sb_str(b, tmp);
        size_t col = 0;
        while (i < n) {
            int l = utf8_len((const unsigned char *)name + i, n - i);
            if (l <= 0)
                l = 1;
            if (col && col + 3 * (size_t)l > 54)
                break;
            for (int j = 0; j < l; j++, i++) {
                unsigned char c = (unsigned char)name[i];
                if (isalnum(c) || c == '.' || c == '-' || c == '_') {
                    sb_ch(b, (char)c);
                    col++;
                } else {
                    sb_ch(b, '%');
                    sb_ch(b, H[c >> 4]);
                    sb_ch(b, H[c & 15]);
                    col += 3;
                }
            }
        }
        sb_str(b, i < n ? ";\r\n" : "\r\n");
    }
}

static void attachment_out(struct sb *b, const struct mm_att *a)
{
    sb_str(b, "Content-Type: ");
    sb_str(b, safe_type(a->type));
    sb_str(b, "\r\nContent-Transfer-Encoding: base64\r\n");
    disposition(b, a->name && *a->name ? a->name : "attachment");
    sb_str(b, "\r\n");
    base64_body(b, a->data, a->len);
}

char *mm_build(const struct mm_out *o, size_t *len)
{
    if (!o->from_addr || !strchr(o->from_addr, '@'))
        return NULL;
    struct sb b = { 0 };
    char tmp[200];
    time_t t = o->date ? o->date : time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(tmp, sizeof(tmp), "%a, %d %b %Y %H:%M:%S %z", &tm);
    header_line(&b, "Date", tmp);
    char *fa = NULL;
    {
        char line[600];
        snprintf(line, sizeof(line), o->from_name && *o->from_name ? "%s <%s>" : "%s%s", o->from_name && *o->from_name ? o->from_name : o->from_addr,
                 o->from_name && *o->from_name ? o->from_addr : "");
        fa = mm_format_addresses(line);
    }
    header_line(&b, "From", fa);
    free(fa);
    char *to = mm_format_addresses(o->to), *cc = mm_format_addresses(o->cc);
    header_line(&b, "To", to);
    header_line(&b, "Cc", cc);
    if (o->bcc && o->bcc[0]) {
        char *bc = mm_format_addresses(o->bcc);
        header_line(&b, "Bcc", bc);
        free(bc);
    }
    free(to);
    free(cc);
    char *sj = mm_encode_words(o->subject ? o->subject : "");
    header_line(&b, "Subject", sj && *sj ? sj : "");
    if (!sj || !*sj)
        sb_str(&b, "Subject: \r\n");
    free(sj);
    const char *at = strrchr(o->from_addr, '@');
    uint32_t r = (uint32_t)rand() ^ (uint32_t)getpid() << 8;
    snprintf(tmp, sizeof(tmp), "<%llx.%x.%x@%s>", (unsigned long long)t, (unsigned)getpid(), r, at ? at + 1 : "localhost");
    header_line(&b, "Message-ID", tmp);
    header_line(&b, "In-Reply-To", o->in_reply_to);
    header_line(&b, "References", o->references);
    sb_str(&b, "MIME-Version: 1.0\r\n");
    char bound[80] = "";
    if (o->natt > 0) {                                          /* ("=_" never comes out of base64 or quoted-printable) */
        multipart_open(&b, "mixed", bound, sizeof(bound));
        part_start(&b, bound);
    }
    if (!o->html) {
        text_entity(&b, "plain", o->body ? o->body : "");
    } else {                                                    /* the words twice: plain, and with their looks */
        char alt[80], rel[80] = "";
        multipart_open(&b, "alternative", alt, sizeof(alt));
        part_start(&b, alt);
        text_entity(&b, "plain", o->body ? o->body : "");
        part_start(&b, alt);
        if (o->ninl > 0) {
            multipart_open(&b, "related", rel, sizeof(rel));
            part_start(&b, rel);
        }
        text_entity(&b, "html", o->html);
        for (int i = 0; i < o->ninl; i++) {
            part_start(&b, rel);
            sb_str(&b, "Content-Type: ");
            sb_str(&b, safe_type(o->inl[i].type));
            sb_str(&b, "\r\nContent-Transfer-Encoding: base64\r\nContent-ID: <");
            sb_str(&b, o->inl[i].cid);
            sb_str(&b, ">\r\nContent-Disposition: inline\r\n\r\n");
            base64_body(&b, o->inl[i].data, o->inl[i].len);
        }
        if (o->ninl > 0)
            multipart_close(&b, rel);
        multipart_close(&b, alt);
    }
    for (int i = 0; i < o->natt; i++) {
        sb_str(&b, "--");
        sb_str(&b, bound);
        sb_str(&b, "\r\n");
        attachment_out(&b, &o->att[i]);
    }
    if (o->natt > 0)
        multipart_close(&b, bound);
    char *out = sb_take(&b);
    if (len)
        *len = strlen(out);
    return out;
}

char *mm_prefix_subject(const char *subject, const char *prefix)
{
    size_t pl = strlen(prefix);
    const char *s = subject ? subject : "";
    while (*s == ' ')
        s++;
    if (!strncasecmp(s, prefix, pl) && s[pl] == ':')
        return strdup(s);
    size_t n = strlen(s) + pl + 3;
    char *o = malloc(n);
    if (o)
        snprintf(o, n, "%s: %s", prefix, s);
    return o;
}

char *mm_quote_reply(const char *who, time_t date, const char *text)
{
    struct sb b = { 0 };
    char d[100] = "";
    if (date) {
        struct tm tm;
        localtime_r(&date, &tm);
        strftime(d, sizeof(d), "%a %d %b %Y, %H:%M", &tm);
    }
    sb_str(&b, "\n\nOn ");
    sb_str(&b, d[0] ? d : tr("an earlier day"));
    sb_str(&b, ", ");
    sb_str(&b, who && *who ? who : "you");
    sb_str(&b, " wrote:\n");
    const char *p = text ? text : "";
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        sb_str(&b, l ? "> " : ">");
        sb_add(&b, p, l);
        sb_ch(&b, '\n');
        p += l + (e ? 1 : 0);
    }
    return sb_take(&b);
}

int mm_reply_all(const struct mm_msg *m, const char *me, char (*addr)[256], int max)
{
    int n = 0;
    char first[256] = "", nm[200];
    mm_address(m->reply_to && *m->reply_to ? m->reply_to : m->from, nm, sizeof(nm), first, sizeof(first));
    if (first[0] && n < max)
        snprintf(addr[n++], 256, "%s", first);
    const char *lists[2] = { m->to, m->cc };
    for (int k = 0; k < 2; k++) {
        char tmpl[32][256];
        int c = mm_addresses(lists[k], tmpl, 32);
        for (int i = 0; i < c && n < max; i++) {
            if (me && !strcasecmp(tmpl[i], me))
                continue;
            bool dup = false;
            for (int j = 0; j < n; j++)
                if (!strcasecmp(addr[j], tmpl[i]))
                    dup = true;
            if (!dup)
                snprintf(addr[n++], 256, "%.255s", tmpl[i]);
        }
    }
    return n;
}

/* ---- checks ---- */

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "mailmsg selftest: line %d: %s\n", __LINE__, #c); \
            bad++; \
        } \
    } while (0)

int mm_selftest(void)
{
    int bad = 0;
    uint8_t buf[256];
    CHECK(mm_base64("SGVsbG8sIHdvcmxkIQ==", 20, buf) == 13 && !memcmp(buf, "Hello, world!", 13));
    CHECK(mm_qp("J=C3=A4rv=\r\nel", 14, buf, false) == 7 && !memcmp(buf, "J\xc3\xa4rvel", 7));
    CHECK(mm_qp("a_b=3Dc", 7, buf, true) == 5 && !memcmp(buf, "a b=c", 5));

    char *s = mm_decode_words("=?UTF-8?B?SsOkcnZl?= =?utf-8?Q?_sees?= and =?ISO-8859-1?Q?K=E4=E4rid?= x");
    CHECK(s && !strcmp(s, "J\xc3\xa4rve sees and K\xc3\xa4\xc3\xa4rid x"));
    free(s);
    s = mm_decode_words("=?utf-8?B?w5w=?= =?utf-8?B?w5w=?=");
    CHECK(s && !strcmp(s, "\xc3\x9c\xc3\x9c"));
    free(s);
    s = mm_decode_words("plain =?nonsense text");
    CHECK(s && !strcmp(s, "plain =?nonsense text"));
    free(s);

    CHECK(mm_date("Tue, 1 Jul 2003 10:52:37 +0200") == 1057049557);
    CHECK(mm_date("1 Jul 2003 08:52 GMT") == 1057049520);
    CHECK(mm_date("17-Jul-1996 02:44:25 -0700") == 837596665);
    CHECK(mm_date("garbage") == 0 && mm_date(NULL) == 0);
    CHECK(mm_date("999999999999 Jul 2003 08:52 GMT") == 0 && mm_date("1 Jul 999999999999 08:52 GMT") == 0);    /* numbers that do not fit an int */
    CHECK(mm_date("1 Jul 2003 08:-2000000000 GMT") == 0 && mm_date("1 Jul 2003 08:52 +999999999") == 1057049520);

    char nm[100], ad[100];
    mm_address("\"Hans M\xc3\xbc" "ller, Jr.\" <hans@example.com>, b@c.d", nm, sizeof(nm), ad, sizeof(ad));
    CHECK(!strcmp(nm, "Hans M\xc3\xbcller, Jr.") && !strcmp(ad, "hans@example.com"));
    mm_address("=?utf-8?Q?J=C3=A4rve?= <j@x.ee>", nm, sizeof(nm), ad, sizeof(ad));
    CHECK(!strcmp(nm, "J\xc3\xa4rve") && !strcmp(ad, "j@x.ee"));
    mm_address("a@b.c (Anne)", nm, sizeof(nm), ad, sizeof(ad));
    CHECK(!strcmp(nm, "Anne") && !strcmp(ad, "a@b.c"));
    mm_address("bare@host.org", nm, sizeof(nm), ad, sizeof(ad));
    CHECK(!nm[0] && !strcmp(ad, "bare@host.org"));
    char list[4][256];
    CHECK(mm_addresses("A <a@x>, \"B, b\" <b@y>, undisclosed:;, c@z", list, 4) == 3 && !strcmp(list[1], "b@y") && !strcmp(list[2], "c@z"));

    static const char HH[] = "<html><head><style>p{}</style></head><body><p>Hello&nbsp;<b>there</b> &amp; &#228;&auml;</p><ul><li>one</li><li>two</li></ul>a<br>b</body>";
    s = mm_html_text(HH, sizeof(HH) - 1);
    CHECK(s && !strcmp(s, "Hello there & \xc3\xa4\xc3\xa4\n\n\xe2\x80\xa2 one\n\xe2\x80\xa2 two\na\nb"));
    free(s);

    static const char LI[] = "<ul><li>\n<p>one</p></li><li><div>two</div></li></ul>";
    s = mm_html_text(LI, sizeof(LI) - 1);
    CHECK(s && strstr(s, "\xe2\x80\xa2 one\n") && strstr(s, "\xe2\x80\xa2 two"));
    free(s);

    s = mm_utf7_encode("R\xc3\xa4mps & Co");
    CHECK(s && !strcmp(s, "R&AOQ-mps &- Co"));
    char *d = s ? mm_utf7_decode(s) : NULL;
    CHECK(d && !strcmp(d, "R\xc3\xa4mps & Co"));
    free(s);
    free(d);
    s = mm_utf7_encode("\xe2\x82\xac\xf0\x9f\x98\x80");
    d = s ? mm_utf7_decode(s) : NULL;
    CHECK(d && !strcmp(d, "\xe2\x82\xac\xf0\x9f\x98\x80"));
    free(s);
    free(d);

    s = mm_to_utf8("windows-1257", "k\xe4\xe4rid \xf5\xf6", 9, NULL);
    CHECK(s && !strcmp(s, "k\xc3\xa4\xc3\xa4rid \xc3\xb5\xc3\xb6"));
    free(s);
    s = mm_to_utf8("koi8-r", "\xd0\xd2\xc9\xd7\xc5\xd4", 6, NULL);
    CHECK(s && !strcmp(s, "\xd0\xbf\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82"));
    free(s);
    s = mm_to_utf8("utf-8", "ok \xe4 b\xc3\xa4", 8, NULL);                 /* a stray latin-1 byte in "UTF-8" */
    CHECK(s && !strcmp(s, "ok \xc3\xa4 b\xc3\xa4"));
    free(s);

    static const char MP[] =
        "From: =?utf-8?Q?J=C3=A4rve?= <j@x.ee>\r\nSubject: =?utf-8?B?VMOkbmF2YQ==?= kiri\r\nDate: Tue, 1 Jul 2003 10:52:37 +0200\r\n"
        "Content-Type: multipart/mixed; boundary=\"XX\"\r\n\r\npreamble\r\n--XX\r\nContent-Type: multipart/alternative; boundary=YY\r\n\r\n"
        "--YY\r\nContent-Type: text/plain; charset=windows-1257\r\nContent-Transfer-Encoding: quoted-printable\r\n\r\nK=E4=E4rid\r\n--YY\r\n"
        "Content-Type: text/html; charset=utf-8\r\n\r\n<p>Html</p>\r\n--YY--\r\n--XX\r\nContent-Type: image/png; name=\"pic.png\"\r\n"
        "Content-Transfer-Encoding: base64\r\nContent-Disposition: attachment; filename*=UTF-8''k%C3%A4.png\r\n\r\niVBORw0K\r\n--XX--\r\n";
    struct mm_msg m;
    mm_parse(MP, sizeof(MP) - 1, &m);
    CHECK(m.subject && !strcmp(m.subject, "T\xc3\xa4nava kiri"));
    CHECK(m.date == 1057049557);
    CHECK(!strcmp(m.text, "K\xc3\xa4\xc3\xa4rid") && !m.html_only);
    CHECK(m.npart == 1 && !strcmp(m.part[0].type, "image/png") && !strcmp(m.part[0].name, "k\xc3\xa4.png") && m.part[0].len == 6);
    mm_free(&m);

    static const char HT[] = "Subject: x\n\nContent-Type: text/html\n";
    mm_parse(HT, sizeof(HT) - 1, &m);                           /* a body that only looks like a header */
    CHECK(m.text && m.npart == 0);
    mm_free(&m);
    static const char H2[] = "Subject: x\nContent-Type: text/html; charset=utf-8\n\n<div>Tere</div><div>maailm</div>";
    mm_parse(H2, sizeof(H2) - 1, &m);
    CHECK(!strcmp(m.text, "Tere\nmaailm") && m.html_only);
    mm_free(&m);


    {                                                           /* attachments go out and come back the same, their names too */
        static uint8_t bin[1000];
        for (size_t i = 0; i < sizeof(bin); i++)
            bin[i] = (uint8_t)(i * 7);
        const struct mm_att at[2] = { { "a \"b\".bin", "multipart/x", bin, sizeof(bin) },
                                      { "\xc3\xbc" "levaade \xc3\xb5ppeaasta kohta, v\xc3\xa4ga pikk nimi \xc5\xa1\xc5\xbe.pdf", "application/pdf", bin, 3 } };
        struct mm_out o = { .from_addr = "me@x.y", .to = "a@b.c", .subject = "s", .body = "tere \xc3\xb5\n", .att = at, .natt = 2, .in_reply_to = "<1@x>" };
        size_t l = 0;
        char *mb = mm_build(&o, &l);
        CHECK(mb != NULL);
        if (mb) {
            mm_parse(mb, l, &m);
            CHECK(!strcmp(m.text, "tere \xc3\xb5") && m.npart == 2 && m.irt && !strcmp(m.irt, "<1@x>"));
            if (m.npart == 2) {
                CHECK(!strcmp(m.part[0].name, at[0].name) && m.part[0].len == sizeof(bin) && !memcmp(m.part[0].data, bin, sizeof(bin)));
                CHECK(!strcmp(m.part[0].type, "application/octet-stream"));
                CHECK(!strcmp(m.part[1].name, at[1].name) && m.part[1].len == 3 && !strcmp(m.part[1].type, "application/pdf"));
            }
            mm_free(&m);
            free(mb);
        }
        char *e = mm_edit_addresses("=?UTF-8?B?VGFtbSwgSsO8cmk=?= <j@x.y>, plain@x.y, \"A B\" <a@x.y>");
        CHECK(e && !strcmp(e, "\"Tamm, J\xc3\xbcri\" <j@x.y>, plain@x.y, A B <a@x.y>"));
        free(e);
        CHECK(!strcmp(mm_type_for("x.PNG"), "image/png") && !strcmp(mm_type_for("noext"), "application/octet-stream"));
    }

    /* writing: what is built is read back to the same */
    {
        struct mm_out o = { .from_name = "J\xc3\xb5" "e K\xc3\xa4rner", .from_addr = "joe@example.ee", .to = "\"Bob, the Builder\" <bob@x.org>, anne@y.net",
                            .cc = "M\xc3\xbcller <m@z.de>", .subject = "T\xc3\xa4nane k\xc3\xb5ne: see on v\xc3\xa4ga pikk teema, mis peab minema mitmele reale ja kodeeringu s\xc3\xb5nadeks",
                            .body = "Tere!\n.punkt algul\nk\xc3\xb5ik =korras= \n\n\xc3\xa4\xc3\xb5", .in_reply_to = "<a@b>", .references = "<a@b>", .date = 1057049557 };
        size_t l;
        char *mb = mm_build(&o, &l);
        CHECK(mb && l == strlen(mb));
        struct mm_msg m;
        if (mb)
            mm_parse(mb, l, &m);
        else
            memset(&m, 0, sizeof(m));
        CHECK(m.subject && !strcmp(m.subject, o.subject));
        CHECK(!strcmp(m.text, "Tere!\n.punkt algul\nk\xc3\xb5ik =korras= \n\n\xc3\xa4\xc3\xb5"));
        char nm[100], ad[100];
        mm_address(m.from, nm, sizeof(nm), ad, sizeof(ad));
        CHECK(!strcmp(nm, "J\xc3\xb5" "e K\xc3\xa4rner") && !strcmp(ad, "joe@example.ee"));
        char list[4][256];
        CHECK(mm_addresses(m.to, list, 4) == 2 && !strcmp(list[0], "bob@x.org") && !strcmp(list[1], "anne@y.net"));
        mm_address(m.to, nm, sizeof(nm), ad, sizeof(ad));
        CHECK(!strcmp(nm, "Bob, the Builder"));
        mm_address(m.cc, nm, sizeof(nm), ad, sizeof(ad));
        CHECK(!strcmp(nm, "M\xc3\xbcller") && !strcmp(ad, "m@z.de"));
        CHECK(m.msgid && strstr(m.msgid, "@example.ee>") && m.date == 1057049557);
        for (const char *p = mb ? mb : ""; *p; p++)                      /* every line short, every byte ASCII, every line end CRLF */
            CHECK((unsigned char)*p < 0x80 && (*p != '\n' || p[-1] == '\r'));
        size_t ll = 0;
        for (const char *p = mb ? mb : ""; *p; p++) {
            ll = *p == '\n' ? 0 : ll + 1;
            CHECK(ll <= 998);
        }
        mm_free(&m);
        free(mb);
    }
    {
        char *a = mm_prefix_subject("Re: hello", "Re"), *b = mm_prefix_subject("hello", "Re"), *c = mm_prefix_subject("RE:hello", "Re");
        CHECK(!strcmp(a, "Re: hello") && !strcmp(b, "Re: hello") && !strcmp(c, "RE:hello"));
        free(a);
        free(b);
        free(c);
        char *q = mm_quote_reply("Anne", 1057049557, "one\n\ntwo\n");
        CHECK(q && strstr(q, "Anne wrote:\n> one\n>\n> two\n"));
        free(q);
        static const char RM[] = "From: A <a@x>\nReply-To: r@x\nTo: me@x, B <b@x>, a@x\nCc: c@x, B <b@x>\n\nhi";
        struct mm_msg m;
        mm_parse(RM, sizeof(RM) - 1, &m);
        char ad[8][256];
        int n = mm_reply_all(&m, "me@x", ad, 8);
        CHECK(n == 4 && !strcmp(ad[0], "r@x") && !strcmp(ad[1], "b@x") && !strcmp(ad[2], "a@x") && !strcmp(ad[3], "c@x"));
        mm_free(&m);
    }
    for (int k = 0; k < 400; k++) {                             /* damaged messages: nothing may crash */
        char t[sizeof(MP)];
        memcpy(t, MP, sizeof(MP));
        t[(k * 37) % (sizeof(MP) - 1)] ^= (char)(1 << (k % 8));
        mm_parse(t, (size_t)((k * 11) % (sizeof(MP) - 1)), &m);
        mm_free(&m);
    }
    printf("mailmsg selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
