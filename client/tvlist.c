#include "tvlist.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "json.h"
#include "../src/lang.h"

#define TV_UA "MellaGUI-TV/1.0"

/* ---- the list ---- */

static char *dup0(const char *s) { return strdup(s ? s : ""); }

static void free_one(struct tv_channel *c)
{
    free(c->name);
    free(c->url);
    free(c->group);
    free(c->logo);
    free(c->ua);
    free(c->ref);
    free(c->note);
    free(c->id);
    free(c->folder);
}

void tvlist_free(struct tv_list *l)
{
    for (int i = 0; i < l->n; i++)
        free_one(&l->v[i]);
    free(l->v);
    l->v = NULL;
    l->n = l->cap = 0;
}

struct tv_channel *tvlist_add(struct tv_list *l, int kind, const char *name, const char *url, const char *group, const char *logo, const char *note)
{
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 64;
        struct tv_channel *v = realloc(l->v, (size_t)cap * sizeof(*v));
        if (!v)
            return NULL;
        l->v = v;
        l->cap = cap;
    }
    struct tv_channel *c = &l->v[l->n];
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->name = dup0(name);
    c->url = dup0(url);
    c->group = dup0(group);
    c->logo = dup0(logo);
    c->ua = dup0(NULL);
    c->ref = dup0(NULL);
    c->note = dup0(note);
    c->id = dup0(NULL);
    c->folder = dup0(NULL);
    if (!c->name || !c->url || !c->group || !c->logo || !c->ua || !c->ref || !c->note || !c->id) {
        free_one(c);
        return NULL;
    }
    l->n++;
    return c;
}

static void set_str(char **dst, const char *s)
{
    char *n = dup0(s);
    if (n) {
        free(*dst);
        *dst = n;
    }
}

void tvlist_copy_one(struct tv_list *l, const struct tv_channel *c)
{
    struct tv_channel *d = tvlist_add(l, c->kind, c->name, c->url, c->group, c->logo, c->note);
    if (!d)
        return;
    set_str(&d->ua, c->ua);
    set_str(&d->ref, c->ref);
    set_str(&d->id, c->id);
    set_str(&d->folder, c->folder);
    d->votes = c->votes;
}

void tvlist_set_folder(struct tv_channel *c, const char *folder)
{
    char name[TV_GROUP];
    snprintf(name, sizeof(name), "%s", folder ? folder : "");
    size_t n = strlen(name);
    if (folder && strlen(folder) >= sizeof(name))           /* (not cut inside a letter) */
        while (n && ((unsigned char)folder[n] & 0xc0) == 0x80)
            name[--n] = 0;
    for (char *p = name; *p; p++)
        if (*p == '\t' || *p == '\n' || *p == '\r')
            *p = ' ';
    set_str(&c->folder, name);
}

int tvlist_groups(const struct tv_list *l, char out[][TV_GROUP], int max)
{
    int n = 0;
    for (int i = 0; i < l->n && n < max; i++) {
        const char *f = l->v[i].folder;
        bool seen = !f[0];
        for (int k = 0; k < n && !seen; k++)
            seen = !strcmp(out[k], f);
        if (!seen)
            snprintf(out[n++], TV_GROUP, "%s", f);
    }
    return n;
}

/* the list in the order of `names`, then what is in none of them as it was */
static void regroup(struct tv_list *l, char names[][TV_GROUP], int n)
{
    if (!n || !l->n)
        return;
    struct tv_channel *v = malloc((size_t)l->cap * sizeof(*v));
    char *done = calloc((size_t)l->n, 1);
    if (!v || !done) {
        free(v);
        free(done);
        return;
    }
    int m = 0;
    for (int g = 0; g <= n; g++)
        for (int i = 0; i < l->n; i++)
            if (!done[i] && (g == n || !strcmp(l->v[i].folder, names[g]))) {
                v[m++] = l->v[i];
                done[i] = 1;
            }
    free(done);
    free(l->v);
    l->v = v;
}

#define MAX_GROUPS 64

void tvlist_group_sort(struct tv_list *l)
{
    char names[MAX_GROUPS][TV_GROUP];
    regroup(l, names, tvlist_groups(l, names, MAX_GROUPS));
}

void tvlist_group_rename(struct tv_list *l, const char *from, const char *to)
{
    char old[TV_GROUP];
    snprintf(old, sizeof(old), "%s", from);                 /* (from may be a channel's own string) */
    for (int i = 0; i < l->n && old[0]; i++)
        if (!strcmp(l->v[i].folder, old))
            tvlist_set_folder(&l->v[i], to);
    tvlist_group_sort(l);
}

void tvlist_group_move(struct tv_list *l, const char *name, int d)
{
    char names[MAX_GROUPS][TV_GROUP], t[TV_GROUP];
    int n = tvlist_groups(l, names, MAX_GROUPS);
    for (int g = 0; g < n; g++)
        if (!strcmp(names[g], name) && g + d >= 0 && g + d < n) {
            memcpy(t, names[g], TV_GROUP);
            memcpy(names[g], names[g + d], TV_GROUP);
            memcpy(names[g + d], t, TV_GROUP);
            regroup(l, names, n);
            return;
        }
}

int tvlist_find_url(const struct tv_list *l, const char *url)
{
    for (int i = 0; i < l->n; i++)
        if (!strcmp(l->v[i].url, url))
            return i;
    return -1;
}

void tvlist_remove(struct tv_list *l, int i)
{
    if (i < 0 || i >= l->n)
        return;
    free_one(&l->v[i]);
    memmove(&l->v[i], &l->v[i + 1], (size_t)(l->n - i - 1) * sizeof(l->v[0]));
    l->n--;
}

/* ---- Estonia ---- */

void tvlist_estonia(struct tv_list *l)
{
    /* the logos: ERR's own icons of its sites, the TV ones from the iptv-org database (checked 2026-12-10) */
#define FAV_ "https://s.err.ee/www/images/favicon/"
    static const char ERR_[] = "https://klara.err.ee/assets/icons/favicon.png", R2_[] = FAV_ "R2Favicon@2x.png";
    static const struct { int kind; const char *name, *url, *note, *logo; } E[] = {
        { TV_TV, "ETV", "https://live.err.ee/live/etv.m3u8", "ERR", "https://i.imgur.com/5URjPgG.png" },
        { TV_TV, "ETV2", "https://live.err.ee/live/etv2.m3u8", "ERR", "https://i.imgur.com/fUjGHDa.png" },
        { TV_TV, "ETV+", "https://live.err.ee/live/etvpluss.m3u8", N_("ERR, in Russian"), "https://upload.wikimedia.org/wikipedia/commons/a/a2/ETV%2B_logo.png" },
        { TV_RADIO, "Vikerraadio", "https://icecast.err.ee/vikerraadiokorge.mp3", "ERR", FAV_ "Vikr_favicon@2x.png" },
        { TV_RADIO, "Raadio 2", "https://icecast.err.ee/raadio2korge.mp3", "ERR", R2_ },
        { TV_RADIO, "Klassikaraadio", "https://icecast.err.ee/klassikaraadiokorge.mp3", "ERR", ERR_ },
        { TV_RADIO, "Raadio 4", "https://icecast.err.ee/raadio4.mp3", N_("ERR, in Russian"), FAV_ "R4_favicon@2x.png" },
        { TV_RADIO, "Raadio Tallinn", "https://icecast.err.ee/raadiotallinn.mp3", N_("ERR, news and music"), FAV_ "R-TLN_Favicon@2x.png" },
        { TV_RADIO, "R2 Eesti", "https://icecast.err.ee/r2eestikorge.mp3", N_("ERR, Estonian music"), R2_ },
        { TV_RADIO, "R2 Rock", "https://icecast.err.ee/r2rock.mp3", "ERR", R2_ },
        { TV_RADIO, "R2 Pop", "https://icecast.err.ee/r2pop.opus", "ERR", R2_ },
        { TV_RADIO, "R2 Chill", "https://icecast.err.ee/r2chill.opus", "ERR", R2_ },
        { TV_RADIO, "R2 Alternatiiv", "https://icecast.err.ee/r2alternatiiv.opus", "ERR", R2_ },
        { TV_RADIO, "KlaRa Klassika", "https://icecast.err.ee/klaraklassika.mp3", "ERR", ERR_ },
        { TV_RADIO, "KlaRa Jazz", "https://icecast.err.ee/klarajazz.mp3", "ERR", ERR_ },
        { TV_RADIO, "KlaRa Nostalgia", "https://icecast.err.ee/klaranostalgia.mp3", "ERR", ERR_ },
    };
#undef FAV_
    for (size_t i = 0; i < sizeof(E) / sizeof(E[0]); i++)
        tvlist_add(l, E[i].kind, E[i].name, E[i].url, "Estonia", E[i].logo, E[i].note);
}

/* ---- M3U ---- */

/* the value of attr="..." in an #EXTINF line */
static void m3u_attr(const char *line, size_t len, const char *attr, char *out, size_t n)
{
    out[0] = 0;
    size_t al = strlen(attr);
    for (const char *p = line; p + al + 2 <= line + len; p++) {
        if ((p == line || p[-1] == ' ') && !strncmp(p, attr, al) && p[al] == '=' && p[al + 1] == '"') {
            const char *v = p + al + 2, *e = memchr(v, '"', (size_t)(line + len - v));
            if (!e)
                return;
            size_t k = (size_t)(e - v) < n - 1 ? (size_t)(e - v) : n - 1;
            memcpy(out, v, k);
            out[k] = 0;
            return;
        }
    }
}

static void trim(char *s)
{
    size_t n = strlen(s), a = 0;
    while (n && isspace((unsigned char)s[n - 1]))
        s[--n] = 0;
    while (s[a] && isspace((unsigned char)s[a]))
        a++;
    memmove(s, s + a, n - a + 1);
}

/* "Name (1080p) [Geo-blocked]" -> name "Name", note "1080p, geo-blocked" */
static void split_name(char *name, char *note, size_t nn)
{
    note[0] = 0;
    for (;;) {
        trim(name);
        size_t n = strlen(name);
        if (!n || (name[n - 1] != ')' && name[n - 1] != ']'))
            break;
        char open = name[n - 1] == ')' ? '(' : '[';
        char *o = strrchr(name, open);
        if (!o || o == name)
            break;
        char part[64];
        size_t k = (size_t)(name + n - 1 - (o + 1));
        if (k >= sizeof(part))
            break;
        memcpy(part, o + 1, k);
        part[k] = 0;
        for (char *c = part; *c; c++)
            *c = (char)(open == '[' ? tolower((unsigned char)*c) : *c);
        char old[160];
        snprintf(old, sizeof(old), "%s", note);
        snprintf(note, nn, "%.60s%s%.90s", part, old[0] ? ", " : "", old);
        *o = 0;
    }
}

/* A table of the addresses already in the list (indices into l->v, -1 = empty), so that a channel that iptv-org lists under several countries is
 * one entry with all of them. */
struct seen {
    int *slot;
    size_t cap;
};

static uint32_t hash_str(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++)
        h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

static int *seen_find(struct seen *t, const struct tv_list *l, const char *url)
{
    for (size_t i = hash_str(url) & (t->cap - 1);; i = (i + 1) & (t->cap - 1))
        if (t->slot[i] < 0 || !strcmp(l->v[t->slot[i]].url, url))
            return &t->slot[i];
}

static bool seen_grow(struct seen *t, const struct tv_list *l)
{
    size_t cap = t->cap ? t->cap * 2 : 1024;
    int *slot = malloc(cap * sizeof(int));
    if (!slot)
        return false;
    for (size_t i = 0; i < cap; i++)
        slot[i] = -1;
    struct seen n = { slot, cap };
    for (int i = 0; i < l->n; i++)
        *seen_find(&n, l, l->v[i].url) = i;
    free(t->slot);
    *t = n;
    return true;
}

int tvlist_parse_m3u(struct tv_list *l, const char *text, int kind)
{
    int added = 0;
    struct seen seen = { 0 };
    if (!seen_grow(&seen, l))
        return 0;
    char name[256] = "", logo[512] = "", group[128] = "", ua[256] = "", ref[512] = "", tid[128] = "";
    bool have = false;
    for (const char *s = text; s && *s;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' '))
            len--;
        if (len > 8 && !strncmp(s, "#EXTINF:", 8)) {
            m3u_attr(s, len, "tvg-logo", logo, sizeof(logo));
            m3u_attr(s, len, "group-title", group, sizeof(group));
            m3u_attr(s, len, "tvg-id", tid, sizeof(tid));
            bool q = false;
            const char *comma = NULL;
            for (const char *p = s + 8; p < s + len; p++) {
                if (*p == '"')
                    q = !q;
                else if (*p == ',' && !q) {
                    comma = p;
                    break;
                }
            }
            size_t k = comma ? (size_t)(s + len - comma - 1) : 0;
            k = k < sizeof(name) - 1 ? k : sizeof(name) - 1;
            memcpy(name, comma ? comma + 1 : "", k);
            name[k] = 0;
            ua[0] = ref[0] = 0;
            have = true;
        } else if (len > 12 && !strncmp(s, "#EXTVLCOPT:", 11)) {
            const char *o = s + 11;
            size_t ol = len - 11;
            if (ol > 16 && !strncmp(o, "http-user-agent=", 16))
                snprintf(ua, sizeof(ua), "%.*s", (int)(ol - 16), o + 16);
            else if (ol > 15 && !strncmp(o, "http-referrer=", 14))
                snprintf(ref, sizeof(ref), "%.*s", (int)(ol - 14), o + 14);
        } else if (len && s[0] != '#') {
            char url[4096];
            size_t k = len < sizeof(url) - 1 ? len : sizeof(url) - 1;
            memcpy(url, s, k);
            url[k] = 0;
            trim(url);
            char note[160] = "";
            if (!have)
                snprintf(name, sizeof(name), "%.255s", url);
            split_name(name, note, sizeof(note));
            if (!strcmp(group, "Undefined"))
                group[0] = 0;
            char groups[sizeof(group)];                     /* "Brazil;Portugal" -> "Brazil, Portugal" */
            size_t o = 0;
            for (const char *c = group; *c && o + 3 < sizeof(groups); c++) {
                groups[o++] = *c == ';' ? ',' : *c;
                if (*c == ';')
                    groups[o++] = ' ';
            }
            groups[o] = 0;
            snprintf(group, sizeof(group), "%s", groups);
            if ((size_t)(l->n + 1) * 2 > seen.cap && !seen_grow(&seen, l))
                break;
            int *slot = url[0] ? seen_find(&seen, l, url) : NULL;
            if (slot && *slot >= 0) {                       /* listed already (under another country): the country is added to it */
                struct tv_channel *o = &l->v[*slot];
                if (group[0] && !strstr(o->group, group) && strlen(o->group) < 120) {
                    char g[300];
                    snprintf(g, sizeof(g), "%s%s%s", o->group, o->group[0] ? ", " : "", group);
                    set_str(&o->group, g);
                }
                have = false;
                name[0] = logo[0] = group[0] = ua[0] = ref[0] = tid[0] = 0;
                s = e ? e + 1 : NULL;
                continue;
            }
            struct tv_channel *c = url[0] ? tvlist_add(l, kind, name[0] ? name : url, url, group, logo, note) : NULL;
            if (c) {
                *slot = l->n - 1;
                set_str(&c->ua, ua);
                set_str(&c->ref, ref);
                set_str(&c->id, tid);
                added++;
            }
            have = false;
            name[0] = logo[0] = group[0] = ua[0] = ref[0] = tid[0] = 0;
        }
        s = e ? e + 1 : NULL;
    }
    free(seen.slot);
    return added;
}

/* ---- radio-browser.info ---- */

int tvlist_parse_radiobrowser(struct tv_list *l, const char *text)
{
    struct json *root = json_parse(text);
    if (!root || root->type != JSON_ARR) {
        json_free(root);
        return 0;
    }
    int added = 0;
    for (struct json *s = root->child; s; s = s->next) {
        const char *url = json_str(s, "url_resolved", "");
        if (!*url)
            url = json_str(s, "url", "");
        if (!*url || tvlist_find_url(l, url) >= 0)
            continue;
        char name[256], group[256], note[64], tags[160];
        snprintf(name, sizeof(name), "%s", json_str(s, "name", ""));
        trim(name);
        if (!name[0])
            continue;
        snprintf(tags, sizeof(tags), "%s", json_str(s, "tags", ""));
        int commas = 0;
        for (char *c = tags; *c; c++)                       /* the first three tags are enough */
            if (*c == ',' && ++commas == 3) {
                *c = 0;
                break;
            }
        const char *country = json_str(s, "country", "");
        if (!strcmp(country, "The United States Of America"))
            country = "United States";
        else if (!strcmp(country, "The United Kingdom Of Great Britain And Northern Ireland"))
            country = "United Kingdom";
        else if (!strcmp(country, "The Russian Federation"))
            country = "Russia";
        char nice[200];                                     /* "pop,rock" -> "pop, rock" */
        size_t o = 0;
        for (const char *c = tags; *c && o + 3 < sizeof(nice); c++) {
            nice[o++] = *c;
            if (*c == ',' && c[1] != ' ')
                nice[o++] = ' ';
        }
        nice[o] = 0;
        snprintf(group, sizeof(group), "%s%s%s", country, *country && nice[0] ? " · " : "", nice);
        int kbps = (int)json_num(s, "bitrate", 0);
        const char *codec = json_str(s, "codec", "");
        if (kbps > 0)
            snprintf(note, sizeof(note), "%s %dk", codec, kbps);
        else
            snprintf(note, sizeof(note), "%s", codec);
        if (!strcmp(note, "UNKNOWN"))
            note[0] = 0;
        struct tv_channel *c = tvlist_add(l, TV_RADIO, name, url, group, json_str(s, "favicon", ""), note);
        if (c) {
            c->votes = (int)json_num(s, "votes", 0);
            added++;
        }
    }
    json_free(root);
    return added;
}

static int by_votes(const void *a, const void *b)
{
    const struct tv_channel *x = a, *y = b;
    if (x->votes != y->votes)
        return x->votes < y->votes ? 1 : -1;
    return x < y ? -1 : x > y;                              /* (stable: the order they came in) */
}

void tvlist_sort_votes(struct tv_list *l)
{
    if (l->n > 1)
        qsort(l->v, (size_t)l->n, sizeof(l->v[0]), by_votes);
}

/* ---- search ---- */

/* Lower case, the accents of the Latin letters taken off, the Cyrillic ones lowered too: "Õhtu Café" -> "ohtu cafe". */
static void fold(const char *s, char *out, size_t n)
{
    /* U+00C0 .. U+017F: the letter without its accent */
    static const char L1[] = "aaaaaaaceeeeiiiidnooooo*ouuuuyts"         /* C0 .. DF */
                             "aaaaaaaceeeeiiiidnooooo/ouuuuyty"         /* E0 .. FF */
                             "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiijjjkkkllllllllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && o + 3 < n) {
        uint32_t cp;
        int k;
        if (*p < 0x80) {
            cp = *p;
            k = 1;
        } else if ((*p & 0xe0) == 0xc0 && (p[1] & 0xc0) == 0x80) {
            cp = ((uint32_t)(*p & 0x1f) << 6) | (p[1] & 0x3f);
            k = 2;
        } else if ((*p & 0xf0) == 0xe0 && (p[1] & 0xc0) == 0x80 && (p[2] & 0xc0) == 0x80) {
            cp = ((uint32_t)(*p & 0x0f) << 12) | ((uint32_t)(p[1] & 0x3f) << 6) | (p[2] & 0x3f);
            k = 3;
        } else {
            out[o++] = (char)*p++;
            continue;
        }
        if (cp < 0x80) {
            out[o++] = (char)tolower((int)cp);
        } else if (cp >= 0xc0 && cp <= 0x17f && L1[cp - 0xc0] != '*' && L1[cp - 0xc0] != '/') {
            out[o++] = L1[cp - 0xc0];
        } else {
            if (cp >= 0x410 && cp <= 0x42f)
                cp += 0x20;
            else if (cp >= 0x400 && cp <= 0x40f)
                cp += 0x50;
            if (cp < 0x800) {
                out[o++] = (char)(0xc0 | (cp >> 6));
                out[o++] = (char)(0x80 | (cp & 0x3f));
            } else {
                out[o++] = (char)(0xe0 | (cp >> 12));
                out[o++] = (char)(0x80 | ((cp >> 6) & 0x3f));
                out[o++] = (char)(0x80 | (cp & 0x3f));
            }
        }
        p += k;
    }
    out[o] = 0;
}

bool tvlist_match(const struct tv_channel *c, const char *query)
{
    char q[256], hay[1024], tmp[900];
    fold(query, q, sizeof(q));
    snprintf(tmp, sizeof(tmp), "%s\n%s\n%s\n%s", c->name, c->group, c->note, c->folder);
    fold(tmp, hay, sizeof(hay));
    for (char *w = strtok(q, " \t"); w; w = strtok(NULL, " \t"))
        if (!strstr(hay, w))
            return false;
    return true;
}

/* ---- HLS ---- */

static void absolute(const char *base, const char *uri, char *out, size_t n)
{
    if (strstr(uri, "://")) {
        snprintf(out, n, "%s", uri);
        return;
    }
    const char *scheme = strstr(base, "://");
    if (uri[0] == '/' && scheme) {
        const char *host_end = strchr(scheme + 3, '/');
        int hl = host_end ? (int)(host_end - base) : (int)strlen(base);
        snprintf(out, n, "%.*s%s", hl, base, uri);
        return;
    }
    size_t bl = strcspn(base, "?#");
    while (bl && base[bl - 1] != '/')
        bl--;
    snprintf(out, n, "%.*s%s", (int)bl, base, uri);
}

bool tvlist_hls_variant(const char *master, const char *base, bool best, char *out, size_t n)
{
    long pick_bw = -1;
    bool want_uri = false;
    long bw = 0;
    char pick[4096] = "";
    for (const char *s = master; s && *s;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' '))
            len--;
        if (len > 13 && !strncmp(s, "#EXT-X-MEDIA:", 13)) {
            char line[1024];
            snprintf(line, sizeof(line), "%.*s", (int)len, s);
            if (strstr(line, "TYPE=AUDIO") && strstr(line, "URI="))
                return false;                               /* the sound is a rendition of its own: ffmpeg has to put them together */
        } else if (len > 18 && !strncmp(s, "#EXT-X-STREAM-INF:", 18)) {
            char line[1024];
            snprintf(line, sizeof(line), "%.*s", (int)len, s);
            const char *b = strstr(line, "BANDWIDTH=");
            bw = b ? atol(b + 10) : 0;
            want_uri = true;
        } else if (len && s[0] != '#' && want_uri) {
            want_uri = false;
            if (pick_bw < 0 || (best ? bw > pick_bw : bw < pick_bw)) {
                pick_bw = bw;
                snprintf(pick, sizeof(pick), "%.*s", (int)len, s);
            }
        }
        s = e ? e + 1 : NULL;
    }
    if (!pick[0])
        return false;
    absolute(base, pick, out, n);
    return true;
}

bool tvlist_hls_attr(const char *line, const char *key, char *out, size_t n)
{
    size_t kl = strlen(key);
    const char *c = strchr(line, ':');
    for (const char *p = c ? c + 1 : line; p && *p;) {
        while (*p == ' ' || *p == ',')
            p++;
        const char *eq = strchr(p, '=');
        if (!eq)
            break;
        bool match = (size_t)(eq - p) == kl && !strncmp(p, key, kl);
        const char *v = eq + 1, *end;
        if (*v == '"') {
            v++;
            end = strchr(v, '"');
            if (!end)
                end = v + strlen(v);
            p = *end ? end + 1 : end;
        } else {
            end = strchr(v, ',');
            if (!end)
                end = v + strlen(v);
            p = end;
        }
        if (match) {
            snprintf(out, n, "%.*s", (int)(end - v), v);
            return true;
        }
    }
    if (n)
        out[0] = 0;
    return false;
}

/* the language codes of one language: "et" and "est", "ru" and "rus" ... */
static bool same_lang(const char *a, const char *b)
{
    static const char *const pairs[][2] = { { "et", "est" }, { "ru", "rus" }, { "en", "eng" }, { "fi", "fin" }, { "lv", "lav" }, { "lt", "lit" },
                                            { "de", "deu" }, { "de", "ger" }, { "fr", "fra" }, { "fr", "fre" }, { "nl", "nld" }, { "nl", "dut" } };
    if (!a[0] || !b[0])
        return false;
    if (!strcasecmp(a, b))
        return true;
    for (size_t i = 0; i < sizeof(pairs) / sizeof(pairs[0]); i++)
        for (int k = 0; k < 2; k++)
            if (!strcasecmp(a, pairs[i][k]) && !strcasecmp(b, pairs[i][!k]))
                return true;
    const char *da = strchr(a, '-'), *db = strchr(b, '-');  /* "et-EE": the language without its country */
    if (!da && !db)
        return false;
    char a2[8], b2[8];
    snprintf(a2, sizeof(a2), "%.*s", da ? (int)(da - a) : (int)strlen(a), a);
    snprintf(b2, sizeof(b2), "%.*s", db ? (int)(db - b) : (int)strlen(b), b);
    return !strchr(a2, '-') && !strchr(b2, '-') && same_lang(a2, b2);
}

/* the picture of the master (best or lightest) and the sounds of its group; want >= 0: that one of them, else lang's / the default / the first */
static bool hls_cut(const char *master, const char *base, bool best, const char *lang, int want, char *out, size_t n, struct tv_sound *list, int *nlist)
{
    struct { char group[64], lang[16], name[64], uri[1024]; bool def; } aud[16];
    int na = 0;
    long pick_bw = -1, bw = 0;
    bool want_uri = false;
    char pick[1024] = "", pick_inf[1024] = "", inf[1024] = "", pick_group[64] = "";
    for (const char *s = master; s && *s;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' '))
            len--;
        char line[1024];
        snprintf(line, sizeof(line), "%.*s", (int)len, s);
        char v[1024];
        if (!strncmp(line, "#EXT-X-MEDIA:", 13) && tvlist_hls_attr(line, "TYPE", v, sizeof(v)) && !strcmp(v, "AUDIO") && na < 16 &&
            tvlist_hls_attr(line, "URI", aud[na].uri, sizeof(aud[na].uri))) {
            if (!tvlist_hls_attr(line, "GROUP-ID", aud[na].group, sizeof(aud[na].group)))
                aud[na].group[0] = 0;
            if (!tvlist_hls_attr(line, "LANGUAGE", aud[na].lang, sizeof(aud[na].lang)))
                aud[na].lang[0] = 0;
            if (!tvlist_hls_attr(line, "NAME", aud[na].name, sizeof(aud[na].name)))
                aud[na].name[0] = 0;
            aud[na].def = tvlist_hls_attr(line, "DEFAULT", v, sizeof(v)) && !strcmp(v, "YES");
            na++;
        } else if (!strncmp(line, "#EXT-X-STREAM-INF:", 18)) {
            bw = tvlist_hls_attr(line, "BANDWIDTH", v, sizeof(v)) ? atol(v) : 0;
            snprintf(inf, sizeof(inf), "%s", line);
            want_uri = true;
        } else if (len && line[0] != '#' && want_uri) {
            want_uri = false;
            if (pick_bw < 0 || (best ? bw > pick_bw : bw < pick_bw)) {
                pick_bw = bw;
                snprintf(pick, sizeof(pick), "%s", line);
                snprintf(pick_inf, sizeof(pick_inf), "%s", inf);
                if (!tvlist_hls_attr(inf, "AUDIO", pick_group, sizeof(pick_group)))
                    pick_group[0] = 0;
            }
        }
        s = e ? e + 1 : NULL;
    }
    if (nlist) {                                            /* (only the list asked for) */
        int m = 0;
        for (int i = 0; i < na && m < *nlist; i++)
            if (!pick_group[0] || !strcmp(aud[i].group, pick_group)) {
                snprintf(list[m].lang, sizeof(list[m].lang), "%s", aud[i].lang);
                snprintf(list[m].name, sizeof(list[m].name), "%s", aud[i].name);
                list[m++].def = aud[i].def;
            }
        *nlist = pick[0] ? m : 0;
        return m > 0;
    }
    if (!na || !pick[0])
        return false;
    int k = -1;
    for (int i = 0, m = 0; i < na && want >= 0 && k < 0; i++)   /* the one chosen by its place */
        if (!pick_group[0] || !strcmp(aud[i].group, pick_group)) {
            if (m == want)
                k = i;
            m++;
        }
    for (int pass = 0; pass < 3 && k < 0; pass++)          /* the language asked for, the default, the first - of the picture's group */
        for (int i = 0; i < na && k < 0; i++)
            if ((!pick_group[0] || !strcmp(aud[i].group, pick_group)) &&
                (pass == 0 ? lang && same_lang(aud[i].lang, lang) : pass == 1 ? aud[i].def : true))
                k = i;
    if (k < 0)
        return false;
    char vu[4096], au[4096], res[64] = "", codecs[256] = "";
    absolute(base, pick, vu, sizeof(vu));
    absolute(base, aud[k].uri, au, sizeof(au));
    tvlist_hls_attr(pick_inf, "RESOLUTION", res, sizeof(res));
    tvlist_hls_attr(pick_inf, "CODECS", codecs, sizeof(codecs));
    int w = snprintf(out, n,
                     "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",LANGUAGE=\"%s\",NAME=\"sound\",DEFAULT=YES,AUTOSELECT=YES,URI=\"%s\"\n"
                     "#EXT-X-STREAM-INF:BANDWIDTH=%ld%s%s%s%s%s,AUDIO=\"a\"\n%s\n",
                     aud[k].lang[0] ? aud[k].lang : "und", au, pick_bw > 0 ? pick_bw : 1, res[0] ? ",RESOLUTION=" : "", res, codecs[0] ? ",CODECS=\"" : "",
                     codecs, codecs[0] ? "\"" : "", vu);
    return w > 0 && (size_t)w < n;
}

bool tvlist_hls_cut(const char *master, const char *base, bool best, const char *lang, char *out, size_t n)
{
    return hls_cut(master, base, best, lang, -1, out, n, NULL, NULL);
}

bool tvlist_hls_cut_k(const char *master, const char *base, bool best, int k, char *out, size_t n)
{
    return hls_cut(master, base, best, NULL, k, out, n, NULL, NULL);
}

int tvlist_hls_sounds(const char *master, bool best, struct tv_sound *out, int max)
{
    int n = max;
    char none[4];
    return hls_cut(master, "", best, NULL, -1, none, sizeof(none), out, &n) ? n : 0;
}

int tvlist_sound_pick(const struct tv_sound *v, int n, const char *lang)
{
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++)
            if (pass == 0 ? lang && lang[0] && same_lang(v[i].lang, lang) : v[i].def)
                return i;
    return n > 0 ? 0 : -1;
}

int tvlist_hls_subs(const char *master, const char *base, struct tv_subtrack *out, int max)
{
    int k = 0;
    for (const char *s = master; s && *s && k < max;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' '))
            len--;
        char line[1024], v[1024];
        snprintf(line, sizeof(line), "%.*s", (int)len, s);
        if (!strncmp(line, "#EXT-X-MEDIA:", 13) && tvlist_hls_attr(line, "TYPE", v, sizeof(v)) && !strcmp(v, "SUBTITLES") &&
            tvlist_hls_attr(line, "URI", v, sizeof(v))) {
            absolute(base, v, out[k].uri, sizeof(out[k].uri));
            tvlist_hls_attr(line, "LANGUAGE", out[k].lang, sizeof(out[k].lang));
            tvlist_hls_attr(line, "NAME", out[k].name, sizeof(out[k].name));
            k++;
        }
        s = e ? e + 1 : NULL;
    }
    return k;
}

bool tvlist_same_lang(const char *a, const char *b) { return same_lang(a, b); }

bool tvlist_err_old_url(const char *url, char *out, size_t n)
{
    static const char *const ch[] = { "etv.m3u8", "etv2.m3u8", "etvpluss.m3u8" };
    const char *now = "https://live.err.ee/live/";
    if (strncmp(url, now, strlen(now)))
        return false;
    for (size_t i = 0; i < sizeof(ch) / sizeof(ch[0]); i++)
        if (!strcmp(url + strlen(now), ch[i])) {
            snprintf(out, n, "https://sb.err.ee/live/%s", ch[i]);
            return true;
        }
    return false;
}

bool tvlist_err_new_url(char *url, size_t n)
{
    static const char *const ch[] = { "etv.m3u8", "etv2.m3u8", "etvpluss.m3u8" };
    const char *old = "https://sb.err.ee/live/";
    if (strncmp(url, old, strlen(old)))
        return false;
    for (size_t i = 0; i < sizeof(ch) / sizeof(ch[0]); i++)
        if (!strcmp(url + strlen(old), ch[i])) {
            snprintf(url, n, "https://live.err.ee/live/%s", ch[i]);
            return true;
        }
    return false;
}

void tvlist_absolute(const char *base, const char *uri, char *out, size_t n) { absolute(base, uri, out, n); }

void tvlist_urlencode(const char *s, char *out, size_t n)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && o + 4 < n; p++) {
        if (isalnum(*p) || *p == '-' || *p == '_' || *p == '.' || *p == '~') {
            out[o++] = (char)*p;
        } else {
            out[o++] = '%';
            out[o++] = hex[*p >> 4];
            out[o++] = hex[*p & 15];
        }
    }
    out[o] = 0;
}

/* ---- channels that did not play ---- */

static uint64_t url_key(const char *url)
{
    uint64_t h = 1469598103934665603ull;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++)
        h = (h ^ *p) * 1099511628211ull;
    return h;
}

void tvbroken_free(struct tv_broken *b)
{
    free(b->v);
    b->v = NULL;
    b->n = b->cap = 0;
}

static int broken_find(const struct tv_broken *b, uint64_t key)
{
    for (int i = 0; i < b->n; i++)
        if (b->v[i].key == key)
            return i;
    return -1;
}

static bool broken_add(struct tv_broken *b, uint64_t key, int times, int64_t last)
{
    if (b->n == b->cap) {
        int cap = b->cap ? b->cap * 2 : 64;
        struct tv_broken_one *v = realloc(b->v, (size_t)cap * sizeof(*v));
        if (!v)
            return false;
        b->v = v;
        b->cap = cap;
    }
    b->v[b->n++] = (struct tv_broken_one){ key, times, last };
    return true;
}

bool tvbroken_load(struct tv_broken *b, const char *path)
{
    tvbroken_free(b);
    char p[PATH_MAX];
    if (path)
        snprintf(p, sizeof(p), "%s", path);
    else
        tvcache_path(p, sizeof(p), "broken");
    char *text = tvlist_read_file(p, 8 << 20, NULL);
    if (!text)
        return false;
    for (char *s = text; s && *s;) {
        char *e = strchr(s, '\n');
        if (e)
            *e = 0;
        unsigned long long key;
        int times;
        long long last;
        if (s[0] != '#' && sscanf(s, "%llx\t%d\t%lld", &key, &times, &last) == 3 && times > 0 && last > 0 && broken_find(b, key) < 0)
            broken_add(b, key, times, last);
        s = e ? e + 1 : NULL;
    }
    free(text);
    return true;
}

bool tvbroken_save(const struct tv_broken *b, const char *path)
{
    char p[PATH_MAX], tmp[PATH_MAX + 8];
    if (path)
        snprintf(p, sizeof(p), "%s", path);
    else
        tvcache_path(p, sizeof(p), "broken");
    snprintf(tmp, sizeof(tmp), "%s.new", p);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-tv: channels that did not play (a hash of the address, times, last Unix time)\n");
    int64_t old = (int64_t)time(NULL) - (int64_t)TVBROKEN_DAYS * 86400;
    for (int i = 0; i < b->n; i++)
        if (b->v[i].last > old)
            fprintf(f, "%016llx\t%d\t%lld\n", (unsigned long long)b->v[i].key, b->v[i].times, (long long)b->v[i].last);
    bool ok = fclose(f) == 0;
    return ok && rename(tmp, p) == 0;
}

bool tvbroken_failed(struct tv_broken *b, const char *url, int64_t now)
{
    uint64_t key = url_key(url);
    int i = broken_find(b, key);
    if (i >= 0) {
        bool fresh = now - b->v[i].last >= (int64_t)TVBROKEN_DAYS * 86400;
        b->v[i].times++;
        b->v[i].last = now;
        return fresh;
    }
    broken_add(b, key, 1, now);
    return true;
}

bool tvbroken_played(struct tv_broken *b, const char *url)
{
    int i = broken_find(b, url_key(url));
    if (i < 0)
        return false;
    b->v[i] = b->v[--b->n];
    return true;
}

int64_t tvbroken_when(const struct tv_broken *b, const char *url, int64_t now)
{
    int i = b->n ? broken_find(b, url_key(url)) : -1;
    return i >= 0 && now - b->v[i].last < (int64_t)TVBROKEN_DAYS * 86400 ? b->v[i].last : 0;
}

int tvbroken_count(const struct tv_broken *b, int64_t now)
{
    int n = 0;
    for (int i = 0; i < b->n; i++)
        n += now - b->v[i].last < (int64_t)TVBROKEN_DAYS * 86400;
    return n;
}

/* ---- files ---- */

static void make_dirs(char *path)
{
    for (char *p = path + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
}

void tvconf_path(char *out, size_t n, const char *file)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/%s", x, file);
    else
        snprintf(out, n, "%s/.config/mellagui/%s", h && *h ? h : ".", file);
}

void tvcache_path(char *out, size_t n, const char *file)
{
    const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/tv/%s", x, file);
    else
        snprintf(out, n, "%s/.cache/mellagui/tv/%s", h && *h ? h : ".", file);
    make_dirs(out);
}

char *tvlist_read_file(const char *path, size_t max, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 65536, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        if (n == cap) {
            if (cap >= max)
                break;
            cap *= 2;
            char *nb = realloc(buf, cap + 1);
            if (!nb) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = nb;
        }
        size_t k = fread(buf + n, 1, cap - n, f);
        if (!k)
            break;
        n += k;
    }
    fclose(f);
    if (buf) {
        buf[n] = 0;
        if (len)
            *len = n;
    }
    return buf;
}

/* a field of a favourite's line: no tabs, no line breaks */
static void put_field(FILE *f, const char *s, bool last)
{
    for (; *s; s++)
        fputc(*s == '\t' || *s == '\n' || *s == '\r' ? ' ' : *s, f);
    fputc(last ? '\n' : '\t', f);
}

static void put_channel(FILE *f, const char *key, const struct tv_channel *ch)
{
    fprintf(f, "%s = %s\t", key, ch->kind == TV_RADIO ? "radio" : "tv");
    put_field(f, ch->name, false);
    put_field(f, ch->url, false);
    put_field(f, ch->group, false);
    put_field(f, ch->logo, false);
    put_field(f, ch->ua, false);
    put_field(f, ch->ref, false);
    put_field(f, ch->note, false);
    put_field(f, ch->id, false);
    put_field(f, ch->folder, true);
}

/* "kind<TAB>name<TAB>url..." of a "fav = " or "now = " line into l (not twice the same address) */
static void get_channel(struct tv_list *l, char *v)
{
    char *f[10] = { 0 };
    int k = 0;
    char *p = v;
    while (k < 10) {
        f[k++] = p;
        char *t = strchr(p, '\t');
        if (!t)
            break;
        *t = 0;
        p = t + 1;
    }
    if (k >= 3 && f[2][0] && tvlist_find_url(l, f[2]) < 0) {
        struct tv_channel *ch = tvlist_add(l, !strcmp(f[0], "radio") ? TV_RADIO : TV_TV, f[1], f[2], k > 3 ? f[3] : "", k > 4 ? f[4] : "", k > 7 ? f[7] : "");
        if (ch) {
            set_str(&ch->ua, k > 5 ? f[5] : "");
            set_str(&ch->ref, k > 6 ? f[6] : "");
            set_str(&ch->id, k > 8 ? f[8] : "");
            set_str(&ch->folder, k > 9 ? f[9] : "");
        }
    }
}

bool tvconf_save(const struct tv_conf *c, const struct tv_list *fav, const struct tv_list *now)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    tvconf_path(path, sizeof(path), "tv.conf");
    make_dirs(path);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-tv: the settings and the favourites (one a line: kind, name, address, group, logo, user agent, referer, note, guide id; tabs between)\n");
    fprintf(f, "volume = %d\nquality = %s\ntab = %d\nlast = %s\nresume = %s\nsubtitles = %s\nbroken = %s\n", c->volume, c->high ? "high" : "low", c->tab,
            c->last, c->resume ? "yes" : "no", c->subs[0] ? c->subs : "off", c->show_broken ? "show" : "hide");
    if (now && now->n)
        put_channel(f, "now", &now->v[0]);
    for (int i = 0; i < c->nsound; i++)
        fprintf(f, "sound = %s\t%s\n", c->sound[i].lang, c->sound[i].url);
    for (int i = 0; fav && i < fav->n; i++)
        put_channel(f, "fav", &fav->v[i]);
    fprintf(f, "panel = %d\nlist = %s\n", c->panel, c->panel_hidden ? "hidden" : "shown");
    for (int i = 0; i < c->nclosed; i++)
        fprintf(f, "closed = %s\n", c->closed[i]);
    bool ok = fclose(f) == 0;
    return ok && rename(tmp, path) == 0;
}

const char *tvconf_sound(const struct tv_conf *c, const char *url)
{
    for (int i = 0; i < c->nsound; i++)
        if (!strcmp(c->sound[i].url, url))
            return c->sound[i].lang;
    return "";
}

void tvconf_set_sound(struct tv_conf *c, const char *url, const char *lang)
{
    for (int i = 0; i < c->nsound; i++)
        if (!strcmp(c->sound[i].url, url)) {
            memmove(&c->sound[i], &c->sound[i + 1], (size_t)(c->nsound - i - 1) * sizeof(c->sound[0]));
            c->nsound--;
            break;
        }
    if (!lang[0] || strlen(lang) >= sizeof(c->sound[0].lang) || strlen(url) >= sizeof(c->sound[0].url) || strchr(url, '\t') || strchr(url, '\n'))
        return;
    if (c->nsound == 64) {                                  /* (the oldest goes) */
        memmove(&c->sound[0], &c->sound[1], 63 * sizeof(c->sound[0]));
        c->nsound--;
    }
    snprintf(c->sound[c->nsound].lang, sizeof(c->sound[0].lang), "%s", lang);
    snprintf(c->sound[c->nsound].url, sizeof(c->sound[0].url), "%s", url);
    c->nsound++;
}

bool tvconf_load(struct tv_conf *c, struct tv_list *fav, struct tv_list *now)
{
    c->volume = 100;
    c->high = true;
    c->last[0] = 0;
    c->tab = 0;
    c->subs[0] = 0;
    c->show_broken = false;
    c->resume = false;
    c->nsound = 0;
    c->panel = 0;
    c->panel_hidden = false;
    c->nclosed = 0;
    char path[PATH_MAX];
    tvconf_path(path, sizeof(path), "tv.conf");
    char *text = tvlist_read_file(path, 4 << 20, NULL);
    if (!text)
        return false;
    bool told = false;
    for (char *s = text; s && *s;) {
        char *e = strchr(s, '\n');
        if (e)
            *e = 0;
        char *eq = strstr(s, " = ");
        if (s[0] != '#' && eq) {
            *eq = 0;
            const char *v = eq + 3;
            if (!strcmp(s, "volume"))
                c->volume = atoi(v) < 0 ? 0 : atoi(v) > 150 ? 150 : atoi(v);
            else if (!strcmp(s, "quality"))
                c->high = strcmp(v, "low") != 0;
            else if (!strcmp(s, "tab"))
                c->tab = atoi(v);
            else if (!strcmp(s, "last"))
                snprintf(c->last, sizeof(c->last), "%s", v);
            else if (!strcmp(s, "broken"))
                c->show_broken = !strcmp(v, "show");
            else if (!strcmp(s, "subtitles"))
                snprintf(c->subs, sizeof(c->subs), "%s", strcmp(v, "off") && strlen(v) < 8 && !strchr(v, ' ') ? v : "");
            else if (!strcmp(s, "resume")) {
                c->resume = !strcmp(v, "yes");
                told = true;
            }
            else if (!strcmp(s, "panel"))
                c->panel = atoi(v) < 0 || atoi(v) > 10000 ? 0 : atoi(v);
            else if (!strcmp(s, "list"))
                c->panel_hidden = !strcmp(v, "hidden");
            else if (!strcmp(s, "closed") && c->nclosed < 32)
                snprintf(c->closed[c->nclosed++], TV_GROUP, "%s", v);
            else if (!strcmp(s, "sound")) {
                const char *t = strchr(v, '\t');
                if (t && t > v && t - v < 8 && t[1] && !strchr(t + 1, '\t'))
                    tvconf_set_sound(c, t + 1, "");             /* (once each: the last line wins) */
                if (t && t > v && t - v < 8 && t[1] && !strchr(t + 1, '\t') && c->nsound < 64 && strlen(t + 1) < sizeof(c->sound[0].url)) {
                    snprintf(c->sound[c->nsound].lang, sizeof(c->sound[0].lang), "%.*s", (int)(t - v), v);
                    snprintf(c->sound[c->nsound].url, sizeof(c->sound[0].url), "%s", t + 1);
                    c->nsound++;
                }
            } else if (!strcmp(s, "fav") && fav)
                get_channel(fav, (char *)v);
            else if (!strcmp(s, "now") && now && !now->n)
                get_channel(now, (char *)v);
        }
        s = e ? e + 1 : NULL;
    }
    free(text);
    if (!told)                                              /* (a file of before "resume": what played last plays again) */
        c->resume = c->last[0] != 0;
    return true;
}

/* ---- fetching ---- */

static bool spawn_curl(struct tvfetch *f, const char *url, const char *out, int max_seconds, bool icy)
{
    tvfetch_cancel(f);
    f->icy = icy;
    snprintf(f->out, sizeof(f->out), "%s", out);
    snprintf(f->tmp, sizeof(f->tmp), "%s.part", out);
    char secs[16], hdr[4200];
    snprintf(secs, sizeof(secs), "%d", max_seconds);
    snprintf(hdr, sizeof(hdr), "%s.hdr", out);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0)
        return false;
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
        const char *curl = getenv("MELLAGUI_TV_CURL");
        if (!curl || !*curl)
            curl = "curl";
        if (icy)
            execlp(curl, curl, "-s", "-f", "-L", "--max-time", secs, "-A", TV_UA, "-H", "Icy-MetaData: 1", "-D", hdr, "-o", f->tmp, "--", url, (char *)NULL);
        else
            execlp(curl, curl, "-s", "-f", "-L", "--compressed", "--max-time", secs, "-A", TV_UA, "-o", f->tmp, "--", url, (char *)NULL);
        _exit(127);
    }
    f->pid = pid;
    return true;
}

bool tvfetch_start(struct tvfetch *f, const char *url, const char *out, int max_seconds) { return spawn_curl(f, url, out, max_seconds, false); }
bool tvfetch_icy_start(struct tvfetch *f, const char *url, const char *out) { return spawn_curl(f, url, out, 4, true); }

static bool valid_utf8(const unsigned char *s)
{
    while (*s) {
        int k = *s < 0x80 ? 0 : (*s & 0xe0) == 0xc0 ? 1 : (*s & 0xf0) == 0xe0 ? 2 : (*s & 0xf8) == 0xf0 ? 3 : -1;
        if (k < 0)
            return false;
        s++;
        for (int i = 0; i < k; i++, s++)
            if ((*s & 0xc0) != 0x80)
                return false;
    }
    return true;
}

bool tvlist_icy_title(const char *headers_path, const char *body_path, char *title, size_t n)
{
    title[0] = 0;
    char *h = tvlist_read_file(headers_path, 1 << 16, NULL);
    if (!h)
        return false;
    long metaint = 0;
    for (char *p = h; (p = strchr(p, '\n')) != NULL;) {    /* the last one counts (after redirects) */
        p++;
        if (!strncasecmp(p, "icy-metaint:", 12))
            metaint = atol(p + 12);
    }
    if (!strncasecmp(h, "icy-metaint:", 12))
        metaint = atol(h + 12);
    free(h);
    if (metaint <= 0 || metaint > 1 << 20)
        return false;
    size_t len = 0;
    char *b = tvlist_read_file(body_path, 8u << 20, &len);
    if (!b)
        return false;
    bool found = false;
    for (size_t at = (size_t)metaint; at < len && !found; at += (size_t)metaint) {
        size_t ml = (size_t)(unsigned char)b[at] * 16;
        if (at + 1 + ml > len)
            break;
        char meta[4097];
        memcpy(meta, b + at + 1, ml);
        meta[ml] = 0;
        at += 1 + ml;
        const char *t = strstr(meta, "StreamTitle='");
        if (!t)
            continue;
        t += 13;
        const char *e = strstr(t, "';");
        size_t k = e ? (size_t)(e - t) : strlen(t);
        char raw[1024];
        k = k < sizeof(raw) - 1 ? k : sizeof(raw) - 1;
        memcpy(raw, t, k);
        raw[k] = 0;
        if (valid_utf8((const unsigned char *)raw)) {
            snprintf(title, n, "%s", raw);
        } else {                                            /* Latin-1 */
            size_t o = 0;
            for (const unsigned char *c = (const unsigned char *)raw; *c && o + 3 < n; c++) {
                if (*c < 0x80) {
                    title[o++] = (char)*c;
                } else {
                    title[o++] = (char)(0xc0 | (*c >> 6));
                    title[o++] = (char)(0x80 | (*c & 0x3f));
                }
            }
            title[o] = 0;
        }
        trim(title);
        found = title[0] != 0;
    }
    free(b);
    return found;
}

int tvfetch_poll(struct tvfetch *f)
{
    if (!f->pid)
        return -1;
    int status;
    pid_t r = waitpid(f->pid, &status, WNOHANG);
    if (r == 0)
        return 0;
    f->pid = 0;
    bool ok = r > 0 && WIFEXITED(status) && (WEXITSTATUS(status) == 0 || (f->icy && WEXITSTATUS(status) == 28));     /* (28: the time ran out: the radio goes on for ever) */
    if (ok && rename(f->tmp, f->out) == 0)
        return 1;
    unlink(f->tmp);
    return -1;
}

void tvfetch_cancel(struct tvfetch *f)
{
    if (!f->pid)
        return;
    kill(-f->pid, SIGKILL);
    kill(f->pid, SIGKILL);
    waitpid(f->pid, NULL, 0);
    f->pid = 0;
    unlink(f->tmp);
}
