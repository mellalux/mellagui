/*
 * tvepg.c - the programme guide (see tvepg.h).
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "img.h"
#include "json.h"
#include "tvepg.h"

#define ERR_URL "https://services.err.ee/api/v2/schedule/getSchedule?channel="
#define ERR_RADIO_URL "https://services.err.ee/api/radioSchedule/getTimelineSchedule?day=%d&month=%d&year=%d&channel=%s"
#define XMLTV_URL "https://epgshare01.online/epgshare01/"
#define ERR_FRESH (3 * 3600)
#define X_FRESH (12 * 3600)
#define INDEX_FRESH (7 * 24 * 3600)
#define RETRY_S 600                     /* a failed fetch is tried again after 10 minutes */
#define BEFORE_S (4 * 3600)             /* what is kept of a world guide: from 4 hours ago to 36 hours ahead */
#define AFTER_S (36 * 3600)
#define MAX_GZ (40u << 20)
#define MAX_XML (600u << 20)
#define MAX_DESC 600
#define MAX_FILES 8                     /* guide files of one country */

enum { S_IDLE, S_QUEUED, S_FETCH, S_CONVERT };

struct xchan {
    char *id, *name, *nid, *nname;
    struct tv_sched s;
};

struct src {
    bool err;                           /* ERR's JSON, else a country's XMLTV */
    bool radio;                         /* ERR's radio (a day at a time) */
    char name[48];                      /* "etv" / "epg_ripper_DE1.xml.gz" */
    int state;
    bool has, tried_disk;
    int64_t got_s, failed_s;            /* when its data was fetched; when a fetch failed last */
    int64_t want_s;                     /* when it was asked for last (a country's guide not asked for again soon is not fetched) */
    struct tv_sched sched;              /* ERR */
    struct xchan *ch;                   /* XMLTV */
    int nch;
    pid_t conv;
};

enum { L_NONE, L_ERR, L_X };

struct link {
    char *url;
    uint64_t key;
    int kind, src;                      /* L_ERR: the source */
    char cc[3];                         /* L_X: the country */
    unsigned gen;                       /* L_X: the found channel is good while the guide's gen is this */
    int xs, xc;                         /* L_X: the source and its channel, -1 = not found */
};

struct tvepg {
    char dir[PATH_MAX];
    struct src *s;
    int ns, caps;
    struct link *l;
    int nl, capl;
    int *slot, nslot;
    char *index;                        /* the XMLTV folder's index page */
    int idx_state;
    int64_t idx_got, idx_failed;
    bool idx_tried_disk;
    struct tvfetch small, big;          /* the index and ERR's answers; a country's guide */
    int small_src, big_src;             /* -2 = the index, -1 = nothing */
    unsigned gen;
};

static const char *err_base(void)
{
    const char *u = getenv("MELLAGUI_TV_EPG_ERR");
    return u && *u ? u : ERR_URL;
}

/* the address of a radio's day: $MELLAGUI_TV_EPG_ERR_RADIO is a pattern with one %s (the channel), the date left out */
static void err_radio_url(const char *name, int64_t now, char *out, size_t n)
{
    const char *u = getenv("MELLAGUI_TV_EPG_ERR_RADIO");
    const char *pc = u ? strchr(u, '%') : NULL;
    if (u && *u && pc && pc[1] == 's' && !strchr(pc + 1, '%')) {
        snprintf(out, n, "%.*s%s%s", (int)(pc - u), u, name, pc + 2);
        return;
    }
    time_t t = (time_t)now;
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, n, ERR_RADIO_URL, tm.tm_mday, tm.tm_mon + 1, tm.tm_year + 1900, name);
}

static const char *x_base(void)
{
    const char *u = getenv("MELLAGUI_TV_EPG_XMLTV");
    return u && *u ? u : XMLTV_URL;
}

static uint64_t hash(const char *s)
{
    uint64_t h = 1469598103934665603ull;
    for (; *s; s++)
        h = (h ^ (uint8_t)*s) * 1099511628211ull;
    return h ? h : 1;
}

static int64_t mtime_of(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode) ? (int64_t)st.st_mtime : -1;
}

/* ================================================================ the schedules ================================================================ */

void tvepg_sched_free(struct tv_sched *s)
{
    for (int i = 0; i < s->n; i++) {
        free(s->v[i].title);
        free(s->v[i].desc);
    }
    free(s->v);
    memset(s, 0, sizeof(*s));
}

static bool sched_add(struct tv_sched *s, int64_t start, int64_t stop, const char *title, const char *desc)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 32;
        struct tv_prog *v = realloc(s->v, (size_t)cap * sizeof(*v));
        if (!v)
            return false;
        s->v = v;
        s->cap = cap;
    }
    char *t = strdup(title ? title : ""), *d = strdup(desc ? desc : "");
    if (!t || !d) {
        free(t);
        free(d);
        return false;
    }
    s->v[s->n++] = (struct tv_prog){ .start = start, .stop = stop, .title = t, .desc = d };
    return true;
}

static int by_start(const void *a, const void *b)
{
    const struct tv_prog *x = a, *y = b;
    return x->start < y->start ? -1 : x->start > y->start;
}

/* sorted, and a programme without an end ends where the next one starts */
static void sched_finish(struct tv_sched *s)
{
    if (s->n > 1)
        qsort(s->v, (size_t)s->n, sizeof(s->v[0]), by_start);
    for (int i = 0; i < s->n; i++)
        if (s->v[i].stop <= s->v[i].start)
            s->v[i].stop = i + 1 < s->n ? s->v[i + 1].start : s->v[i].start + 1800;
}

int tvepg_now(const struct tv_sched *s, int64_t now)
{
    if (!s || !s->n)
        return -1;
    int lo = 0, hi = s->n - 1, best = -1;
    while (lo <= hi) {
        int m = (lo + hi) / 2;
        if (s->v[m].start <= now) {
            best = m;
            lo = m + 1;
        } else {
            hi = m - 1;
        }
    }
    return best >= 0 && now < s->v[best].stop ? best : -1;
}

/* ================================================================ ERR ================================================================ */

static void xml_text(const char *s, const char *e, char *out, size_t n);

/* HTML (a radio's lead is "<p>...</p>") as plain text in one line */
static void html_plain(const char *in, char *out, size_t n)
{
    size_t len = strlen(in) < 8192 ? strlen(in) : 8192, o = 0;
    char *tmp = malloc(len + 1);
    if (!tmp) {
        out[0] = 0;
        return;
    }
    for (size_t i = 0; i < len; i++) {
        if (in[i] == '<') {                                 /* a block's tag is a blank, <b> and the like nothing */
            const char *gt = memchr(in + i, '>', len - i);
            if (gt) {
                const char *t = in + i + 1 + (in[i + 1] == '/');
                static const char *const BLOCK[] = { "p", "br", "div", "li", "ul", "ol", "h1", "h2", "h3", "h4", "tr", "td", "blockquote" };
                for (size_t k = 0; k < sizeof(BLOCK) / sizeof(BLOCK[0]); k++) {
                    size_t bl = strlen(BLOCK[k]);
                    if (!strncasecmp(t, BLOCK[k], bl) && !isalnum((unsigned char)t[bl])) {
                        tmp[o++] = ' ';
                        break;
                    }
                }
                i = (size_t)(gt - in);
                continue;
            }
        }
        if (!strncmp(in + i, "&nbsp;", 6)) {
            tmp[o++] = ' ';
            i += 5;
            continue;
        }
        tmp[o++] = in[i];
    }
    xml_text(tmp, tmp + o, out, n);
    free(tmp);
}

bool tvepg_parse_err(const char *text, struct tv_sched *out)
{
    memset(out, 0, sizeof(*out));
    struct json *root = json_parse(text);
    struct json *data = root && root->type == JSON_ARR ? root : json_get(root, "data");   /* (the radios' answer is the array itself) */
    if (!data || data->type != JSON_ARR) {
        json_free(root);
        return false;
    }
    for (struct json *p = data->child; p; p = p->next) {
        int64_t start = (int64_t)json_num(p, "startTime", 0), stop = (int64_t)json_num(p, "endTime", 0);
        const char *title = json_str(p, "programName", "");
        if (start <= 0 || !title[0])
            continue;
        struct json *cs = json_get(p, "contents");
        struct json *c0 = cs && cs->type == JSON_ARR ? cs->child : NULL;
        char heading[300], lead[MAX_DESC + 1], desc[MAX_DESC + 310], base[300];
        html_plain(json_str(c0, "heading", ""), heading, sizeof(heading));
        html_plain(json_str(p, "lead", "")[0] ? json_str(p, "lead", "") : json_str(c0, "lead", ""), lead, sizeof(lead));
        snprintf(base, sizeof(base), "%s", title);
        size_t bl = strlen(base);
        if (bl && base[bl - 1] == '*')                     /* (ERR's mark of a repeat) */
            base[bl - 1] = 0;
        bool own = heading[0] && strcmp(heading, base) && strcmp(heading, title) && strcmp(heading, lead);   /* the episode's own heading */
        snprintf(desc, sizeof(desc), "%s%s%s", own ? heading : "", own && lead[0] ? " - " : "", lead);
        sched_add(out, start, stop, title, desc);
    }
    json_free(root);
    sched_finish(out);
    return true;
}

const char *tvepg_err_radio_name(const struct tv_channel *c)
{
    static const struct { const char *file, *name; } R[] = {
        { "vikerraadio", "vikerraadio" }, { "raadio2", "raadio2" }, { "klassikaraadio", "klassikaraadio" }, { "raadio4", "raadio4" },
        { "raadiotallinn", "raadiotallinn" },
    };
    const char *p = strstr(c->url, "icecast.err.ee/");
    if (!p)
        return NULL;
    p += 15;
    for (size_t i = 0; i < sizeof(R) / sizeof(R[0]); i++)
        if (!strncmp(p, R[i].file, strlen(R[i].file)))      /* vikerraadio.mp3, vikerraadiokorge.mp3, vikerraadio.opus ... */
            return R[i].name;
    return NULL;
}

const char *tvepg_err_name(const struct tv_channel *c)
{
    static const char *const N[] = { "etv", "etv2", "etvpluss" };
    const char *p = strstr(c->url, ".err.ee/live/");        /* sb.err.ee (the old address), live.err.ee (the one with subtitles) */
    if (p) {
        p += 13;
        for (size_t i = 0; i < sizeof(N) / sizeof(N[0]); i++) {
            size_t k = strlen(N[i]);
            if (!strncmp(p, N[i], k) && p[k] == '.')
                return N[i];
        }
    }
    static const char *const ID[] = { "ETV.ee", "ETV2.ee", "ETVPlus.ee" };
    for (size_t i = 0; i < sizeof(ID) / sizeof(ID[0]); i++) {
        size_t k = strlen(ID[i]);
        if (!strncasecmp(c->id, ID[i], k) && (c->id[k] == 0 || c->id[k] == '@'))
            return N[i];
    }
    return NULL;
}

/* ================================================================ XMLTV ================================================================ */

int64_t tvepg_xmltv_time(const char *s)
{
    int f[6] = { 0 };
    static const int len[6] = { 4, 2, 2, 2, 2, 2 };
    for (int i = 0; i < 6; i++)
        for (int k = 0; k < len[i]; k++, s++) {
            if (!isdigit((unsigned char)*s))
                return -1;
            f[i] = f[i] * 10 + (*s - '0');
        }
    struct tm tm = { .tm_year = f[0] - 1900, .tm_mon = f[1] - 1, .tm_mday = f[2], .tm_hour = f[3], .tm_min = f[4], .tm_sec = f[5] };
    int64_t t = (int64_t)timegm(&tm);
    while (*s == ' ')
        s++;
    if ((*s == '+' || *s == '-') && isdigit((unsigned char)s[1]) && isdigit((unsigned char)s[2]) && isdigit((unsigned char)s[3]) && isdigit((unsigned char)s[4])) {
        int off = ((s[1] - '0') * 10 + (s[2] - '0')) * 3600 + ((s[3] - '0') * 10 + (s[4] - '0')) * 60;
        t -= *s == '+' ? off : -off;
    }
    return t;
}

static void put_utf8(char *out, size_t *o, size_t n, unsigned cp)
{
    char b[4];
    int k;
    if (cp < 0x80) {
        b[0] = (char)cp;
        k = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xc0 | cp >> 6);
        b[1] = (char)(0x80 | (cp & 63));
        k = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xe0 | cp >> 12);
        b[1] = (char)(0x80 | ((cp >> 6) & 63));
        b[2] = (char)(0x80 | (cp & 63));
        k = 3;
    } else if (cp < 0x110000) {
        b[0] = (char)(0xf0 | cp >> 18);
        b[1] = (char)(0x80 | ((cp >> 12) & 63));
        b[2] = (char)(0x80 | ((cp >> 6) & 63));
        b[3] = (char)(0x80 | (cp & 63));
        k = 4;
    } else {
        return;
    }
    if (*o + (size_t)k < n) {
        memcpy(out + *o, b, (size_t)k);
        *o += (size_t)k;
    }
}

/* text between tags: entities decoded, white space made single blanks, at most n - 1 bytes (whole characters) */
static void xml_text(const char *s, const char *e, char *out, size_t n)
{
    size_t o = 0;
    bool blank = true;
    if (e - s > 9 && !strncmp(s, "<![CDATA[", 9)) {
        s += 9;
        const char *ce = strstr(s, "]]>");
        if (ce && ce < e)
            e = ce;
    }
    while (s < e && o + 1 < n) {
        unsigned char c = (unsigned char)*s;
        if (c == '&') {
            const char *semi = memchr(s, ';', (size_t)(e - s) < 12 ? (size_t)(e - s) : 12);
            unsigned cp = 0;
            if (semi) {
                size_t k = (size_t)(semi - s);
                if (k == 4 && !strncmp(s, "&amp", 4)) cp = '&';
                else if (k == 3 && !strncmp(s, "&lt", 3)) cp = '<';
                else if (k == 3 && !strncmp(s, "&gt", 3)) cp = '>';
                else if (k == 5 && !strncmp(s, "&quot", 5)) cp = '"';
                else if (k == 5 && !strncmp(s, "&apos", 5)) cp = '\'';
                else if (k > 2 && s[1] == '#')
                    cp = (unsigned)(s[2] == 'x' || s[2] == 'X' ? strtoul(s + 3, NULL, 16) : strtoul(s + 2, NULL, 10));
            }
            if (cp) {
                put_utf8(out, &o, n, cp == '\t' || cp == '\n' || cp == '\r' ? ' ' : cp);
                blank = cp == ' ';
                s = semi + 1;
                continue;
            }
        }
        if (c == '\\' && s + 1 < e && (s[1] == 'n' || s[1] == 'r' || s[1] == 't')) {     /* "\n" written out (some guides have them) */
            c = ' ';
            s++;
        }
        if (c == '\t' || c == '\n' || c == '\r' || c == ' ') {
            if (!blank)
                out[o++] = ' ';
            blank = true;
        } else {
            out[o++] = (char)c;
            blank = false;
        }
        s++;
    }
    if (s < e) {                                            /* cut: a character cut in two at the end goes */
        size_t k = o;
        while (k && ((unsigned char)out[k - 1] & 0xc0) == 0x80)
            k--;
        if (k && (unsigned char)out[k - 1] >= 0xc0) {
            unsigned char lead = (unsigned char)out[k - 1];
            size_t need = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : 2;
            if (o - (k - 1) < need)
                o = k - 1;
        }
    }
    while (o && out[o - 1] == ' ')
        o--;
    out[o] = 0;
}

/* attr="value" inside a tag [s, e) */
static bool xml_attr(const char *s, const char *e, const char *name, char *out, size_t n)
{
    size_t k = strlen(name);
    for (const char *p = s; p + k + 2 < e; p++) {
        if ((p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n') && !strncmp(p, name, k) && p[k] == '=' && (p[k + 1] == '"' || p[k + 1] == '\'')) {
            char q = p[k + 1];
            const char *v = p + k + 2, *ve = memchr(v, q, (size_t)(e - v));
            if (!ve)
                return false;
            xml_text(v, ve, out, n);
            return true;
        }
    }
    return false;
}

/* the text of the first <tag ...>text</tag> inside [s, e) */
static bool xml_child(const char *s, const char *e, const char *tag, char *out, size_t n)
{
    size_t k = strlen(tag);
    for (const char *p = s; p && p < e; p = memchr(p + 1, '<', (size_t)(e - p - 1))) {
        if (!strncmp(p + 1, tag, k) && (p[k + 1] == '>' || p[k + 1] == ' ')) {
            const char *gt = memchr(p, '>', (size_t)(e - p));
            if (!gt)
                return false;
            if (gt[-1] == '/') {
                out[0] = 0;
                return true;
            }
            char close[40];
            snprintf(close, sizeof(close), "</%s>", tag);
            const char *ce = memmem(gt + 1, (size_t)(e - gt - 1), close, strlen(close));
            xml_text(gt + 1, ce ? ce : e, out, n);
            return true;
        }
    }
    out[0] = 0;
    return false;
}

static void put_plain(FILE *f, const char *s)
{
    for (; *s; s++)
        fputc(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s, f);
}

long tvepg_xmltv_compact(const char *xml, size_t len, FILE *out, int64_t from, int64_t to)
{
    const char *p = xml, *end = xml + len;
    if (!memmem(xml, len < 4096 ? len : 4096, "<tv", 3))
        return -1;
    long progs = 0;
    while (p < end && (p = memchr(p, '<', (size_t)(end - p))) != NULL) {
        if (end - p > 9 && !strncmp(p, "<channel", 8) && (p[8] == ' ' || p[8] == '\t' || p[8] == '\n')) {
            const char *gt = memchr(p, '>', (size_t)(end - p));
            if (!gt)
                break;
            char id[256], name[256] = "";
            bool ok = xml_attr(p + 8, gt, "id", id, sizeof(id)) && id[0];
            const char *ce = gt[-1] == '/' ? gt : memmem(gt, (size_t)(end - gt), "</channel>", 10);
            if (!ce)
                ce = end;
            if (ok) {
                xml_child(gt, ce, "display-name", name, sizeof(name));
                fputs("C\t", out);
                put_plain(out, id);
                fputc('\t', out);
                put_plain(out, name);
                fputc('\n', out);
            }
            p = ce;
        } else if (end - p > 11 && !strncmp(p, "<programme", 10) && (p[10] == ' ' || p[10] == '\t' || p[10] == '\n')) {
            const char *gt = memchr(p, '>', (size_t)(end - p));
            if (!gt)
                break;
            const char *pe = gt[-1] == '/' ? gt : memmem(gt, (size_t)(end - gt), "</programme>", 12);
            if (!pe)
                pe = end;
            char a[64], ch[256];
            int64_t start = xml_attr(p + 10, gt, "start", a, sizeof(a)) ? tvepg_xmltv_time(a) : -1;
            int64_t stop = xml_attr(p + 10, gt, "stop", a, sizeof(a)) ? tvepg_xmltv_time(a) : -1;
            if (start > 0 && xml_attr(p + 10, gt, "channel", ch, sizeof(ch)) && ch[0] && (stop > from || (stop <= 0 && start > from - 6 * 3600)) && start < to) {
                char title[300], desc[MAX_DESC + 1];
                xml_child(gt, pe, "title", title, sizeof(title));
                xml_child(gt, pe, "desc", desc, sizeof(desc));
                if (title[0]) {
                    fputs("P\t", out);
                    put_plain(out, ch);
                    fprintf(out, "\t%lld\t%lld\t", (long long)start, (long long)(stop > 0 ? stop : 0));
                    put_plain(out, title);
                    fputc('\t', out);
                    put_plain(out, desc);
                    fputc('\n', out);
                    progs++;
                }
            }
            p = pe;
        } else {
            p++;
        }
    }
    return progs;
}

char *tvepg_gunzip(const uint8_t *g, size_t len, size_t max, size_t *outlen)
{
    if (len < 18 || g[0] != 0x1f || g[1] != 0x8b || g[2] != 8)
        return NULL;
    int flg = g[3];
    size_t at = 10;
    if (flg & 4) {
        if (at + 2 > len)
            return NULL;
        at += 2 + (size_t)(g[at] | g[at + 1] << 8);
    }
    for (int bit = 8; bit <= 16; bit <<= 1)
        if (flg & bit) {
            while (at < len && g[at])
                at++;
            at++;
        }
    if (flg & 2)
        at += 2;
    if (at + 8 > len)
        return NULL;
    size_t isize = (size_t)g[len - 4] | (size_t)g[len - 3] << 8 | (size_t)g[len - 2] << 16 | (size_t)g[len - 1] << 24;
    if (isize > max)
        return NULL;
    char *out = malloc(isize + 1);
    if (!out)
        return NULL;
    if (lm_inflate_raw(g + at, len - at - 8, (uint8_t *)out, isize) != 0) {
        free(out);
        return NULL;
    }
    out[isize] = 0;
    if (outlen)
        *outlen = isize;
    return out;
}

int tvepg_index_files(const char *html, const char *cc, char names[][48], int n)
{
    int k = 0;
    for (const char *p = html; k < n && (p = strstr(p, "epg_ripper_")) != NULL; p++) {
        const char *q = p + 11;
        if (!isupper((unsigned char)q[0]) || !isupper((unsigned char)q[1]) || !isdigit((unsigned char)q[2]))
            continue;
        if (tolower((unsigned char)q[0]) != cc[0] || tolower((unsigned char)q[1]) != cc[1])
            continue;
        const char *d = q + 2;
        while (isdigit((unsigned char)*d))
            d++;
        if (strncmp(d, ".xml.gz", 7) || d - p > 30)
            continue;
        char name[48];
        snprintf(name, sizeof(name), "%.*s.xml.gz", (int)(d - p), p);
        bool dup = false;
        for (int i = 0; i < k; i++)
            dup |= !strcmp(names[i], name);
        if (!dup)
            snprintf(names[k++], 48, "%s", name);
    }
    return k;
}

bool tvepg_country(const char *id, char cc[3])
{
    const char *at = strchr(id, '@'), *e = at ? at : id + strlen(id);
    const char *dot = NULL;
    for (const char *p = id; p < e; p++)
        if (*p == '.')
            dot = p;
    if (!dot || e - dot != 3 || !isalpha((unsigned char)dot[1]) || !isalpha((unsigned char)dot[2]))
        return false;
    cc[0] = (char)tolower((unsigned char)dot[1]);
    cc[1] = (char)tolower((unsigned char)dot[2]);
    cc[2] = 0;
    return true;
}

void tvepg_norm(const char *s, char *out, size_t n)
{
    size_t o = 0;
    for (; *s && o + 1 < n; s++)
        if (isalnum((unsigned char)*s))
            out[o++] = (char)tolower((unsigned char)*s);
    out[o] = 0;
}

/* ================================================================ the cache ================================================================ */

struct tvepg *tvepg_new(void)
{
    struct tvepg *e = calloc(1, sizeof(*e));
    if (!e)
        return NULL;
    tvcache_path(e->dir, sizeof(e->dir), "epg/x");
    char *sl = strrchr(e->dir, '/');
    if (sl)
        *sl = 0;
    e->small_src = e->big_src = -1;
    return e;
}

static void src_drop(struct src *s)
{
    tvepg_sched_free(&s->sched);
    for (int i = 0; i < s->nch; i++) {
        free(s->ch[i].id);
        free(s->ch[i].name);
        free(s->ch[i].nid);
        free(s->ch[i].nname);
        tvepg_sched_free(&s->ch[i].s);
    }
    free(s->ch);
    s->ch = NULL;
    s->nch = 0;
    s->has = false;
}

static void stop_conv(struct src *s)
{
    if (s->conv > 0) {
        kill(s->conv, SIGKILL);
        waitpid(s->conv, NULL, 0);
        s->conv = 0;
    }
}

void tvepg_free(struct tvepg *e)
{
    if (!e)
        return;
    tvfetch_cancel(&e->small);
    tvfetch_cancel(&e->big);
    for (int i = 0; i < e->ns; i++) {
        stop_conv(&e->s[i]);
        src_drop(&e->s[i]);
    }
    for (int i = 0; i < e->nl; i++)
        free(e->l[i].url);
    free(e->s);
    free(e->l);
    free(e->slot);
    free(e->index);
    free(e);
}

static void path_of(const struct tvepg *e, const struct src *s, char *out, size_t n, bool compact)
{
    if (s->err)
        snprintf(out, n, "%s/err-%s%s.json", e->dir, s->radio ? "radio-" : "", s->name);
    else
        snprintf(out, n, "%s/%s%s", e->dir, s->name, compact ? ".txt" : "");
}

static int src_find(struct tvepg *e, bool err, bool radio, const char *name)
{
    for (int i = 0; i < e->ns; i++)
        if (e->s[i].err == err && e->s[i].radio == radio && !strcmp(e->s[i].name, name))
            return i;
    if (e->ns == e->caps) {
        int cap = e->caps ? e->caps * 2 : 16;
        struct src *v = realloc(e->s, (size_t)cap * sizeof(*v));
        if (!v)
            return -1;
        e->s = v;
        e->caps = cap;
    }
    struct src *s = &e->s[e->ns];
    memset(s, 0, sizeof(*s));
    s->err = err;
    s->radio = radio;
    snprintf(s->name, sizeof(s->name), "%s", name);
    return e->ns++;
}

static bool load_err(struct tvepg *e, struct src *s)
{
    char path[PATH_MAX + 64];
    path_of(e, s, path, sizeof(path), false);
    char *text = tvlist_read_file(path, 8 << 20, NULL);
    struct tv_sched sc;
    bool ok = text && tvepg_parse_err(text, &sc);
    free(text);
    if (!ok)
        return false;
    src_drop(s);
    s->sched = sc;
    s->has = true;
    s->got_s = mtime_of(path);
    return true;
}

static bool load_x(struct tvepg *e, struct src *s)
{
    char path[PATH_MAX + 64];
    path_of(e, s, path, sizeof(path), true);
    char *text = tvlist_read_file(path, 64 << 20, NULL);
    if (!text)
        return false;
    src_drop(s);
    int cap = 0, last = -1;
    for (char *line = text; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = 0;
        char *f[6] = { 0 };
        int k = 0;
        for (char *p = line; k < 6;) {
            f[k++] = p;
            char *t = strchr(p, '\t');
            if (!t)
                break;
            *t = 0;
            p = t + 1;
        }
        if (line[0] == 'C' && k >= 3) {
            if (s->nch == cap) {
                int nc = cap ? cap * 2 : 64;
                struct xchan *v = realloc(s->ch, (size_t)nc * sizeof(*v));
                if (!v)
                    break;
                s->ch = v;
                cap = nc;
            }
            char nid[256], nname[256];
            tvepg_norm(f[1], nid, sizeof(nid));
            tvepg_norm(f[2], nname, sizeof(nname));
            s->ch[s->nch] = (struct xchan){ .id = strdup(f[1]), .name = strdup(f[2]), .nid = strdup(nid), .nname = strdup(nname) };
            if (s->ch[s->nch].id && s->ch[s->nch].name && s->ch[s->nch].nid && s->ch[s->nch].nname)
                s->nch++;
        } else if (line[0] == 'P' && k >= 5) {
            int c = last >= 0 && last < s->nch && !strcmp(s->ch[last].id, f[1]) ? last : -1;
            for (int i = 0; c < 0 && i < s->nch; i++)
                if (!strcmp(s->ch[i].id, f[1]))
                    c = i;
            if (c >= 0) {
                sched_add(&s->ch[c].s, strtoll(f[2], NULL, 10), strtoll(f[3], NULL, 10), f[4], k > 5 ? f[5] : "");
                last = c;
            }
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text);
    for (int i = 0; i < s->nch; i++)
        sched_finish(&s->ch[i].s);
    s->has = true;
    s->got_s = mtime_of(path);
    return true;
}

static void disk_load(struct tvepg *e, struct src *s)
{
    if (s->tried_disk)
        return;
    s->tried_disk = true;
    if (s->err)
        load_err(e, s);
    else
        load_x(e, s);
}

static bool stale(const struct src *s, int64_t now)
{
    if (!s->has)
        return true;
    if (s->radio) {                                         /* a day's schedule: the next day is fetched after midnight */
        time_t a = (time_t)s->got_s, b = (time_t)now;
        struct tm ta, tb;
        localtime_r(&a, &ta);
        localtime_r(&b, &tb);
        return ta.tm_yday != tb.tm_yday || ta.tm_year != tb.tm_year || now - s->got_s > ERR_FRESH;
    }
    if (s->err) {
        int64_t last = s->sched.n ? s->sched.v[s->sched.n - 1].stop : 0;
        return now - s->got_s > ERR_FRESH || (last < now + 2 * 3600 && now - s->got_s > 1200);
    }
    return now - s->got_s > X_FRESH;
}

static void want(struct tvepg *e, struct src *s, int64_t now, bool fetch)
{
    disk_load(e, s);
    if (fetch)
        s->want_s = now;
    if (fetch && s->state == S_IDLE && stale(s, now) && (!s->failed_s || now - s->failed_s >= RETRY_S))
        s->state = S_QUEUED;
}

static bool index_ready(struct tvepg *e, int64_t now, bool fetch)
{
    char path[PATH_MAX + 16];
    snprintf(path, sizeof(path), "%s/index.html", e->dir);
    if (!e->index && !e->idx_tried_disk) {
        e->idx_tried_disk = true;
        e->index = tvlist_read_file(path, 4 << 20, NULL);
        e->idx_got = e->index ? mtime_of(path) : 0;
    }
    if (fetch && e->idx_state == S_IDLE && (!e->index || now - e->idx_got > INDEX_FRESH) && (!e->idx_failed || now - e->idx_failed >= RETRY_S))
        e->idx_state = S_QUEUED;
    return e->index != NULL;
}

static struct link *link_of(struct tvepg *e, const struct tv_channel *c)
{
    uint64_t key = hash(c->url);
    if (e->nslot)
        for (int i = (int)(key & (uint64_t)(e->nslot - 1));; i = (i + 1) & (e->nslot - 1)) {
            int k = e->slot[i] - 1;
            if (k < 0)
                break;
            if (e->l[k].key == key && !strcmp(e->l[k].url, c->url))
                return &e->l[k];
        }
    if (e->nl == e->capl) {
        int cap = e->capl ? e->capl * 2 : 64;
        struct link *v = realloc(e->l, (size_t)cap * sizeof(*v));
        if (!v)
            return NULL;
        e->l = v;
        e->capl = cap;
    }
    if ((e->nl + 1) * 2 > e->nslot) {
        int ns = e->nslot ? e->nslot * 2 : 128;
        int *sl = calloc((size_t)ns, sizeof(int));
        if (!sl)
            return NULL;
        free(e->slot);
        e->slot = sl;
        e->nslot = ns;
        for (int k = 0; k < e->nl; k++) {
            int i = (int)(e->l[k].key & (uint64_t)(ns - 1));
            while (e->slot[i])
                i = (i + 1) & (ns - 1);
            e->slot[i] = k + 1;
        }
    }
    char *u = strdup(c->url);
    if (!u)
        return NULL;
    struct link *l = &e->l[e->nl];
    *l = (struct link){ .url = u, .key = key, .kind = L_NONE, .src = -1, .xs = -1, .xc = -1, .gen = ~0u };
    const char *en = c->kind == TV_RADIO ? tvepg_err_radio_name(c) : tvepg_err_name(c);
    if (en) {
        l->kind = L_ERR;
        l->src = src_find(e, true, c->kind == TV_RADIO, en);
        if (l->src < 0)
            l->kind = L_NONE;
    } else if (c->kind == TV_TV && c->id[0] && tvepg_country(c->id, l->cc)) {
        l->kind = L_X;
    }
    int i = (int)(key & (uint64_t)(e->nslot - 1));
    while (e->slot[i])
        i = (i + 1) & (e->nslot - 1);
    e->slot[i] = e->nl + 1;
    e->nl++;
    return l;
}

/* the channel in its country's guides: by id, by the id without dots and case, by name */
static void resolve(struct tvepg *e, struct link *l, const struct tv_channel *c, const int *srcs, int n)
{
    l->xs = l->xc = -1;
    char base[256], nid[256], nname[256], nname_cc[264];
    snprintf(base, sizeof(base), "%s", c->id);
    char *at = strchr(base, '@');
    if (at)
        *at = 0;
    tvepg_norm(base, nid, sizeof(nid));
    tvepg_norm(c->name, nname, sizeof(nname));
    snprintf(nname_cc, sizeof(nname_cc), "%s%s", nname, l->cc);
    for (int pass = 0; pass < 3 && l->xs < 0; pass++)
        for (int k = 0; k < n && l->xs < 0; k++) {
            const struct src *s = &e->s[srcs[k]];
            for (int i = 0; i < s->nch; i++) {
                const struct xchan *x = &s->ch[i];
                bool hit = pass == 0 ? !strcasecmp(x->id, base)
                         : pass == 1 ? nid[0] && (!strcmp(x->nid, nid) || !strcmp(x->nid, nname_cc))
                                     : nname[0] && !strcmp(x->nname, nname);
                if (hit && x->s.n) {
                    l->xs = srcs[k];
                    l->xc = i;
                    break;
                }
            }
        }
}

const struct tv_sched *tvepg_get(struct tvepg *e, const struct tv_channel *c, int64_t now, bool fetch, enum tvepg_state *state)
{
    *state = TVEPG_NONE;
    if (!e || !c)
        return NULL;
    struct link *l = link_of(e, c);
    if (!l || l->kind == L_NONE)
        return NULL;
    if (l->kind == L_ERR) {
        struct src *s = &e->s[l->src];
        want(e, s, now, fetch);
        if (s->has) {
            *state = TVEPG_READY;
            return &s->sched;
        }
        *state = s->state != S_IDLE ? TVEPG_LOADING : s->failed_s ? TVEPG_FAILED : TVEPG_NONE;
        return NULL;
    }
    if (!index_ready(e, now, fetch)) {
        *state = e->idx_state != S_IDLE ? TVEPG_LOADING : e->idx_failed ? TVEPG_FAILED : TVEPG_NONE;
        return NULL;
    }
    char names[MAX_FILES][48];
    int nf = tvepg_index_files(e->index, l->cc, names, MAX_FILES), srcs[MAX_FILES], n = 0;
    bool busy = false, failed = false;
    for (int i = 0; i < nf; i++) {
        int k = src_find(e, false, false, names[i]);
        if (k < 0)
            continue;
        want(e, &e->s[k], now, fetch);
        busy |= e->s[k].state != S_IDLE;
        failed |= !e->s[k].has && e->s[k].failed_s;
        if (e->s[k].has)
            srcs[n++] = k;
    }
    if (l->gen != e->gen) {
        resolve(e, l, c, srcs, n);
        l->gen = e->gen;
    }
    if (l->xs >= 0 && e->s[l->xs].has && l->xc < e->s[l->xs].nch) {
        *state = TVEPG_READY;
        return &e->s[l->xs].ch[l->xc].s;
    }
    *state = busy ? TVEPG_LOADING : failed ? TVEPG_FAILED : TVEPG_NONE;
    return NULL;
}

/* the child that unpacks and reads a country's guide: only the hours around now are written */
static void convert(const char *gz, const char *txt, int64_t now)
{
    size_t len = 0;
    char *g = tvlist_read_file(gz, MAX_GZ, &len);
    if (!g)
        _exit(1);
    size_t xl = 0;
    char *xml = tvepg_gunzip((const uint8_t *)g, len, MAX_XML, &xl);
    free(g);
    if (!xml)
        _exit(1);
    char tmp[PATH_MAX + 80];
    snprintf(tmp, sizeof(tmp), "%s.part", txt);
    FILE *f = fopen(tmp, "w");
    if (!f)
        _exit(1);
    long n = tvepg_xmltv_compact(xml, xl, f, now - BEFORE_S, now + AFTER_S);
    if (fclose(f) != 0 || n < 0 || rename(tmp, txt) != 0) {
        unlink(tmp);
        _exit(1);
    }
    _exit(0);
}

static void start_conv(struct tvepg *e, struct src *s, int64_t now)
{
    char gz[PATH_MAX + 64], txt[PATH_MAX + 64];
    path_of(e, s, gz, sizeof(gz), false);
    path_of(e, s, txt, sizeof(txt), true);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        if (nice(10) < 0) {
            /* (it runs at the normal priority then) */
        }
        convert(gz, txt, now);
    }
    if (pid < 0) {
        s->state = S_IDLE;
        s->failed_s = now;
        unlink(gz);
        return;
    }
    s->conv = pid;
    s->state = S_CONVERT;
}

bool tvepg_poll(struct tvepg *e, int64_t now)
{
    if (!e)
        return false;
    bool changed = false;
    if (e->small_src != -1) {
        int r = tvfetch_poll(&e->small);
        if (r) {
            if (e->small_src == -2) {
                e->idx_state = S_IDLE;
                if (r > 0) {
                    char path[PATH_MAX + 16];
                    snprintf(path, sizeof(path), "%s/index.html", e->dir);
                    char *t = tvlist_read_file(path, 4 << 20, NULL);
                    if (t) {
                        free(e->index);
                        e->index = t;
                        e->idx_got = now;
                    }
                } else {
                    e->idx_failed = now;
                }
            } else {
                struct src *s = &e->s[e->small_src];
                s->state = S_IDLE;
                if (r < 0 || !load_err(e, s))
                    s->failed_s = now;
            }
            e->small_src = -1;
            changed = true;
        }
    }
    if (e->big_src >= 0) {
        int r = tvfetch_poll(&e->big);
        if (r) {
            struct src *s = &e->s[e->big_src];
            e->big_src = -1;
            if (r > 0) {
                start_conv(e, s, now);
            } else {
                s->state = S_IDLE;
                s->failed_s = now;
                changed = true;
            }
        }
    }
    for (int i = 0; i < e->ns; i++) {
        struct src *s = &e->s[i];
        if (s->conv <= 0)
            continue;
        int status;
        pid_t r = waitpid(s->conv, &status, WNOHANG);
        if (r == 0)
            continue;
        s->conv = 0;
        s->state = S_IDLE;
        char gz[PATH_MAX + 64];
        path_of(e, s, gz, sizeof(gz), false);
        unlink(gz);
        if (!(r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && load_x(e, s)))
            s->failed_s = now;
        changed = true;
    }
    if (e->small_src == -1) {
        if (e->idx_state == S_QUEUED) {
            char path[PATH_MAX + 16];
            snprintf(path, sizeof(path), "%s/index.html", e->dir);
            if (tvfetch_start(&e->small, x_base(), path, 30)) {
                e->idx_state = S_FETCH;
                e->small_src = -2;
            } else {
                e->idx_state = S_IDLE;
                e->idx_failed = now;
                changed = true;
            }
        } else {
            for (int i = 0; i < e->ns; i++) {
                struct src *s = &e->s[i];
                if (!s->err || s->state != S_QUEUED)
                    continue;
                char url[600], path[PATH_MAX + 64];
                if (s->radio)
                    err_radio_url(s->name, now, url, sizeof(url));
                else
                    snprintf(url, sizeof(url), "%s%s", err_base(), s->name);
                path_of(e, s, path, sizeof(path), false);
                if (tvfetch_start(&e->small, url, path, 20)) {
                    s->state = S_FETCH;
                    e->small_src = i;
                } else {
                    s->state = S_IDLE;
                    s->failed_s = now;
                    changed = true;
                }
                break;
            }
        }
    }
    bool converting = false;
    for (int i = 0; i < e->ns; i++)
        converting |= e->s[i].conv > 0;
    if (e->big_src == -1 && !converting) {
        for (int i = 0; i < e->ns; i++) {
            struct src *s = &e->s[i];
            if (s->err || s->state != S_QUEUED)
                continue;
            if (now - s->want_s > 3) {                      /* the guide moved on to another channel meanwhile (typing a search) */
                s->state = S_IDLE;
                continue;
            }
            char url[1200], path[PATH_MAX + 64];
            const char *b = x_base();
            snprintf(url, sizeof(url), "%s%s%s", b, b[0] && b[strlen(b) - 1] == '/' ? "" : "/", s->name);
            path_of(e, s, path, sizeof(path), false);
            if (tvfetch_start(&e->big, url, path, 120)) {
                s->state = S_FETCH;
                e->big_src = i;
            } else {
                s->state = S_IDLE;
                s->failed_s = now;
                changed = true;
            }
            break;
        }
    }
    if (changed)
        e->gen++;
    return changed;
}

bool tvepg_busy(const struct tvepg *e)
{
    if (!e)
        return false;
    if (e->idx_state != S_IDLE || e->small_src != -1 || e->big_src != -1)
        return true;
    for (int i = 0; i < e->ns; i++)
        if (e->s[i].state != S_IDLE)
            return true;
    return false;
}

unsigned tvepg_gen(const struct tvepg *e) { return e ? e->gen : 0; }
