/*
 * htmlview.c - a mail's HTML as a page (htmlview.h says what is understood).
 *
 * Three steps: parse (a tree; the styles are worked out once, they do not depend on the width), layout (the tree becomes a list of rectangles, words and
 * pictures at page positions), paint (the list into a buffer). Everything that comes from the letter is bounded.
 */
#include "htmlview.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "font.h"
#include "mailface.h"
#include "mailmsg.h"
#include "util.h"
#include "../src/lang.h"

#define HV_HTML_MAX (3u << 20)
#define HV_NODES 40000
#define HV_DEPTH 64
#define HV_RULES 800
#define HV_ITEMS 120000
#define HV_TOKS 60000
#define HV_COLS 40
#define HV_REMOTE 100
#define HV_HEIGHT_MAX 200000
#define BASE_PX 16.0f
#define LINK_RGB 0x1a5fb4u
#define TEXT_RGB 0x1c1c1cu

enum { A_LEFT, A_CENTER, A_RIGHT };
enum { D_INLINE, D_BLOCK, D_INLINE_BLOCK, D_NONE, D_ITEM, D_TABLE, D_ROW, D_CELL, D_GROUP };
enum { V_MIDDLE, V_TOP, V_BOTTOM };
enum { TF_BOLD = 1, TF_ITALIC = 2, TF_UNDER = 4, TF_STRIKE = 8, TF_SERIF = 16, TF_MONO = 32 };
#define FACE(fl) ((fl) & TF_MONO ? MF_MONO : (fl) & TF_SERIF ? MF_SERIF : MF_SANS)

struct len { float v; uint8_t unit; };          /* 0 none, 1 px, 2 percent, 3 auto */

struct style {                                  /* inherited */
    uint32_t color;
    float size;                                 /* px */
    uint8_t flags, align, pre, nowrap, upper, hidden;
    int link;                                   /* the url's index, -1 = none */
    uint32_t hl;                                /* the background behind the words of an inline element */
    uint8_t has_hl;
};

struct boxs {                                   /* not inherited */
    uint8_t display, has_bg, valign, list_none, has_border, auto_l, auto_r;
    uint32_t bg, bcol;
    float pad[4], mar[4], border, radius;       /* top right bottom left */
    struct len width, height, maxw;
};

struct attr { char *n, *v; };

struct node {
    char name[12];                              /* "" = a text node */
    char *text;
    struct attr *at;
    int nat;
    struct node *parent, *first, *last, *next;
    struct style st;
    struct boxs bx;
    bool hasblock;
    int imin, imax;
    unsigned igen;
};

struct compound { char tag[12], id[32], cls[3][32]; int ncls; };
struct rule { struct compound c[4]; int n, spec, order; char *decl; };

enum { IT_RECT, IT_BORDER, IT_TEXT, IT_IMG, IT_PLACE };

struct item {
    uint8_t type, fl;
    float x, y, w, h, size, radius;
    uint32_t rgb;
    int link, off;
    const struct hv_image *img;
};

struct hv_doc {
    struct node **node;
    int nnode, capnode;
    struct node *root;
    struct rule *rule;
    int nrule, caprule;
    char **url;
    int nurl, capurl;
    char **remote;
    int nremote, capremote;
    struct item *it;
    int ni, capi;
    int sel0, sel1;                             /* the marked items, sel1 < sel0: none */
    char *pool;
    size_t npool, cappool;
    int height;
    double f;
    hv_image_fn image;
    void *image_ud;
    unsigned gen;
    float pend;                                 /* the margin below the last block, not yet used */
    int ntok;
};

static void *grow(void *p, int *cap, int need, size_t size)
{
    if (need <= *cap)
        return p;
    int nc = *cap ? *cap : 16;
    while (nc < need)
        nc *= 2;
    void *q = realloc(p, (size_t)nc * size);
    if (q)
        *cap = nc;
    return q;
}

static char *dupn(const char *s, size_t n)
{
    char *o = malloc(n + 1);
    if (o) {
        memcpy(o, s, n);
        o[n] = 0;
    }
    return o;
}

/* ================================================================ text ================================================================ */

/* Entities decoded, CR dropped. */
static char *decode(const char *s, size_t n)
{
    char *o = malloc(n * 2 + 8);
    if (!o)
        return NULL;
    size_t l = 0;
    for (size_t i = 0; i < n;) {
        uint32_t cp = 0;
        size_t used = s[i] == '&' ? mm_entity(s + i, n - i, &cp) : 0;
        if (used) {
            if (cp < 0x80) {
                o[l++] = (char)cp;
            } else if (cp < 0x800) {
                o[l++] = (char)(0xc0 | cp >> 6);
                o[l++] = (char)(0x80 | (cp & 63));
            } else if (cp < 0x10000) {
                o[l++] = (char)(0xe0 | cp >> 12);
                o[l++] = (char)(0x80 | ((cp >> 6) & 63));
                o[l++] = (char)(0x80 | (cp & 63));
            } else {
                o[l++] = (char)(0xf0 | cp >> 18);
                o[l++] = (char)(0x80 | ((cp >> 12) & 63));
                o[l++] = (char)(0x80 | ((cp >> 6) & 63));
                o[l++] = (char)(0x80 | (cp & 63));
            }
            i += used;
            continue;
        }
        if (s[i] != '\r' && s[i])
            o[l++] = s[i];
        i++;
    }
    o[l] = 0;
    return o;
}

/* ================================================================ the tree ================================================================ */

static const char *attr(const struct node *n, const char *name)
{
    for (int i = 0; i < n->nat; i++)
        if (!strcmp(n->at[i].n, name))
            return n->at[i].v;
    return NULL;
}

static bool is(const struct node *n, const char *name) { return !strcmp(n->name, name); }

static bool in_list(const char *name, const char *list)         /* list: " a b c " */
{
    size_t l = strlen(name);
    for (const char *p = list; l && (p = strstr(p, name)); p += l)
        if (p > list && p[-1] == ' ' && p[l] == ' ')
            return true;
    return false;
}

static struct node *new_node(struct hv_doc *d, struct node *parent, const char *name)
{
    if (d->nnode >= HV_NODES)
        return NULL;
    struct node **nn = grow(d->node, &d->capnode, d->nnode + 1, sizeof(*nn));
    if (!nn)
        return NULL;
    d->node = nn;
    struct node *n = calloc(1, sizeof(*n));
    if (!n)
        return NULL;
    d->node[d->nnode++] = n;
    snprintf(n->name, sizeof(n->name), "%s", name);
    n->parent = parent;
    n->st.link = -1;
    if (parent) {
        if (parent->last)
            parent->last->next = n;
        else
            parent->first = n;
        parent->last = n;
    }
    return n;
}

/* Pops open elements named in `what`, not looking past one named in `stop`. */
static void close_open(struct node **stack, int *depth, const char *what, const char *stop)
{
    for (int i = *depth - 1; i > 0; i--) {
        if (in_list(stack[i]->name, what)) {
            *depth = i;
            return;
        }
        if (in_list(stack[i]->name, stop))
            return;
    }
}

static void add_css(struct hv_doc *d, const char *s, size_t n);

static void parse_tree(struct hv_doc *d, const char *s, size_t n)
{
    struct node *stack[HV_DEPTH];
    int depth = 1;
    stack[0] = d->root;
    size_t i = 0;
    while (i < n) {
        if (s[i] != '<' || i + 1 >= n || !(isalpha((unsigned char)s[i + 1]) || s[i + 1] == '/' || s[i + 1] == '!' || s[i + 1] == '?')) {
            size_t j = i + 1;
            while (j < n && s[j] != '<')
                j++;
            struct node *t = new_node(d, stack[depth - 1], "");
            if (t)
                t->text = decode(s + i, j - i);
            i = j;
            continue;
        }
        if (i + 3 < n && !strncmp(s + i, "<!--", 4)) {
            const char *e = NULL;
            for (size_t k = i + 4; k + 2 < n; k++)
                if (s[k] == '-' && s[k + 1] == '-' && s[k + 2] == '>') {
                    e = s + k + 3;
                    break;
                }
            i = e ? (size_t)(e - s) : n;
            continue;
        }
        if (s[i + 1] == '!' || s[i + 1] == '?') {
            while (i < n && s[i] != '>')
                i++;
            i++;
            continue;
        }
        size_t j = i + 1;
        bool closing = s[j] == '/';
        if (closing)
            j++;
        char name[12] = "";
        size_t nl = 0;
        while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '-' || s[j] == ':')) {
            if (nl < sizeof(name) - 1)
                name[nl++] = (char)tolower((unsigned char)s[j]);
            j++;
        }
        struct attr at[24];
        int nat = 0;
        while (j < n && s[j] != '>') {                  /* the attributes */
            while (j < n && (isspace((unsigned char)s[j]) || s[j] == '/'))
                j++;
            if (j >= n || s[j] == '>')
                break;
            size_t as = j;
            while (j < n && s[j] != '=' && s[j] != '>' && s[j] != '/' && !isspace((unsigned char)s[j]))
                j++;
            size_t al = j - as, vs = 0, vl = 0;
            while (j < n && isspace((unsigned char)s[j]))
                j++;
            if (j < n && s[j] == '=') {
                j++;
                while (j < n && isspace((unsigned char)s[j]))
                    j++;
                if (j < n && (s[j] == '"' || s[j] == '\'')) {
                    char q = s[j++];
                    vs = j;
                    while (j < n && s[j] != q)
                        j++;
                    vl = j - vs;
                    if (j < n)
                        j++;
                } else {
                    vs = j;
                    while (j < n && s[j] != '>' && !isspace((unsigned char)s[j]))
                        j++;
                    vl = j - vs;
                }
            }
            if (!al) {
                j++;
                continue;
            }
            if (!closing && nat < 24) {
                at[nat].n = dupn(s + as, al);
                at[nat].v = decode(s + vs, vl);
                if (at[nat].n && at[nat].v) {
                    for (char *c = at[nat].n; *c; c++)
                        *c = (char)tolower((unsigned char)*c);
                    nat++;
                } else {
                    free(at[nat].n);
                    free(at[nat].v);
                }
            }
        }
        i = j < n ? j + 1 : n;
        if (!nl) {
            for (int k = 0; k < nat; k++) {
                free(at[k].n);
                free(at[k].v);
            }
            continue;
        }
        if (closing) {
            if (!strcmp(name, "br")) {
                new_node(d, stack[depth - 1], "br");
                continue;
            }
            bool tabley = in_list(name, " table tr td th tbody thead tfoot ");
            for (int k = depth - 1; k > 0; k--) {
                if (!strcmp(stack[k]->name, name)) {
                    depth = k;
                    break;
                }
                if (is(stack[k], "table") || (!tabley && in_list(stack[k]->name, " td th ")))
                    break;                              /* (a stray end tag does not leave its cell) */
            }
            continue;
        }
        if (in_list(name, " script style title svg xml template select textarea ")) {      /* what is inside is not text of the page */
            size_t k = i, el = strlen(name);
            for (; k + el + 2 <= n; k++)
                if (s[k] == '<' && s[k + 1] == '/' && !strncasecmp(s + k + 2, name, el))
                    break;
            if (k + el + 2 > n)
                k = n;
            if (!strcmp(name, "style"))
                add_css(d, s + i, k - i);
            while (k < n && s[k] != '>')
                k++;
            i = k < n ? k + 1 : n;
            for (int a = 0; a < nat; a++) {
                free(at[a].n);
                free(at[a].v);
            }
            continue;
        }
        if (!strcmp(name, "li"))
            close_open(stack, &depth, " li ", " ul ol table td th ");
        else if (!strcmp(name, "tr"))
            close_open(stack, &depth, " tr ", " table ");
        else if (!strcmp(name, "td") || !strcmp(name, "th"))
            close_open(stack, &depth, " td th ", " table tr ");
        else if (in_list(name, " tbody thead tfoot "))
            close_open(stack, &depth, " tbody thead tfoot ", " table ");
        if (in_list(name, " p div table ul ol h1 h2 h3 h4 h5 h6 blockquote pre hr center li "))
            close_open(stack, &depth, " p ", " table td th div li blockquote ");
        struct node *e = new_node(d, stack[depth - 1], name);
        if (!e) {
            for (int a = 0; a < nat; a++) {
                free(at[a].n);
                free(at[a].v);
            }
            continue;
        }
        if (nat) {
            e->at = malloc((size_t)nat * sizeof(*at));
            if (e->at) {
                memcpy(e->at, at, (size_t)nat * sizeof(*at));
                e->nat = nat;
            } else {
                for (int a = 0; a < nat; a++) {
                    free(at[a].n);
                    free(at[a].v);
                }
            }
        }
        if (!in_list(name, " br img hr meta link input area base col embed source wbr param ") && depth < HV_DEPTH)
            stack[depth++] = e;
    }
}

/* ================================================================ CSS ================================================================ */

static bool parse_compound(const char *s, size_t n, struct compound *c)
{
    memset(c, 0, sizeof(*c));
    size_t i = 0;
    while (i < n) {
        char kind = 0;
        if (s[i] == '.' || s[i] == '#')
            kind = s[i++];
        else if (s[i] == '*') {
            i++;
            continue;
        }
        size_t b = i;
        while (i < n && (isalnum((unsigned char)s[i]) || s[i] == '-' || s[i] == '_' || (unsigned char)s[i] >= 0x80))
            i++;
        if (i == b)
            return false;                               /* (a pseudo class, an attribute selector ...) */
        if (kind == '#')
            snprintf(c->id, sizeof(c->id), "%.*s", (int)(i - b), s + b);
        else if (kind == '.') {
            if (c->ncls >= 3)
                return false;
            snprintf(c->cls[c->ncls++], 32, "%.*s", (int)(i - b), s + b);
        } else {
            snprintf(c->tag, sizeof(c->tag), "%.*s", (int)(i - b), s + b);
            for (char *p = c->tag; *p; p++)
                *p = (char)tolower((unsigned char)*p);
        }
    }
    return true;
}

static void add_rule(struct hv_doc *d, const char *sel, size_t n, const char *decl, size_t dl)
{
    struct rule r = { 0 };
    size_t i = 0;
    while (i < n) {
        while (i < n && (isspace((unsigned char)sel[i]) || sel[i] == '>'))
            i++;
        size_t b = i;
        while (i < n && !isspace((unsigned char)sel[i]) && sel[i] != '>')
            i++;
        if (i == b)
            break;
        if (r.n >= 4 || !parse_compound(sel + b, i - b, &r.c[r.n]))
            return;
        r.spec += (r.c[r.n].id[0] ? 100 : 0) + 10 * r.c[r.n].ncls + (r.c[r.n].tag[0] ? 1 : 0);
        r.n++;
    }
    if (!r.n || d->nrule >= HV_RULES)
        return;
    struct rule *nr = grow(d->rule, &d->caprule, d->nrule + 1, sizeof(*nr));
    if (!nr)
        return;
    d->rule = nr;
    r.decl = dupn(decl, LM_MIN(dl, (size_t)2000));
    r.order = d->nrule;
    if (r.decl)
        d->rule[d->nrule++] = r;
}

static void add_css(struct hv_doc *d, const char *src, size_t n)
{
    char *s = malloc(n + 1);
    if (!s)
        return;
    size_t l = 0;
    for (size_t i = 0; i < n; i++) {
        if (src[i] == '/' && i + 1 < n && src[i + 1] == '*') {
            i += 2;
            while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/'))
                i++;
            i++;
            continue;
        }
        if ((src[i] == '<' && i + 3 < n && !strncmp(src + i, "<!--", 4))) {
            i += 3;
            continue;
        }
        s[l++] = src[i];
    }
    s[l] = 0;
    size_t i = 0;
    while (i < l) {
        while (i < l && (isspace((unsigned char)s[i]) || s[i] == '}' || s[i] == '-' || s[i] == '>'))
            i++;
        size_t b = i;
        while (i < l && s[i] != '{' && s[i] != ';')
            i++;
        if (i >= l)
            break;
        if (s[i] == ';') {                              /* @import ... */
            i++;
            continue;
        }
        size_t se = i++;
        int level = 1;
        size_t db = i;
        while (i < l && level) {
            if (s[i] == '{')
                level++;
            else if (s[i] == '}')
                level--;
            i++;
        }
        size_t de = level ? i : i - 1;
        if (s[b] == '@')
            continue;                                   /* @media, @font-face: left out whole */
        for (size_t p = b; p < se;) {
            size_t q = p;
            while (q < se && s[q] != ',')
                q++;
            add_rule(d, s + p, q - p, s + db, de - db);
            p = q + 1;
        }
    }
    free(s);
}

static bool compound_match(const struct compound *c, const struct node *n)
{
    if (c->tag[0] && strcmp(c->tag, n->name))
        return false;
    if (c->id[0]) {
        const char *id = attr(n, "id");
        if (!id || strcmp(id, c->id))
            return false;
    }
    for (int i = 0; i < c->ncls; i++) {
        const char *p = attr(n, "class");
        size_t cl = strlen(c->cls[i]);
        bool found = false;
        while (p && (p = strstr(p, c->cls[i]))) {
            const char *a = attr(n, "class");
            if ((p == a || isspace((unsigned char)p[-1])) && (!p[cl] || isspace((unsigned char)p[cl]))) {
                found = true;
                break;
            }
            p += cl;
        }
        if (!found)
            return false;
    }
    return true;
}

static bool rule_match(const struct rule *r, const struct node *n)
{
    if (!compound_match(&r->c[r->n - 1], n))
        return false;
    const struct node *a = n->parent;
    for (int i = r->n - 2; i >= 0; i--) {
        while (a && !compound_match(&r->c[i], a))
            a = a->parent;
        if (!a)
            return false;
        a = a->parent;
    }
    return true;
}

static bool color_of(const char *v, uint32_t *out)
{
    static const struct { const char *n; uint32_t c; } NAMED[] = {
        { "black", 0x000000 }, { "white", 0xffffff }, { "red", 0xff0000 }, { "green", 0x008000 }, { "blue", 0x0000ff }, { "yellow", 0xffff00 },
        { "gray", 0x808080 }, { "grey", 0x808080 }, { "silver", 0xc0c0c0 }, { "maroon", 0x800000 }, { "navy", 0x000080 }, { "teal", 0x008080 },
        { "olive", 0x808000 }, { "purple", 0x800080 }, { "fuchsia", 0xff00ff }, { "aqua", 0x00ffff }, { "lime", 0x00ff00 }, { "orange", 0xffa500 },
        { "darkgray", 0xa9a9a9 }, { "lightgray", 0xd3d3d3 }, { "lightgrey", 0xd3d3d3 }, { "darkred", 0x8b0000 }, { "darkblue", 0x00008b },
        { "darkgreen", 0x006400 }, { "whitesmoke", 0xf5f5f5 }, { "gainsboro", 0xdcdcdc }, { "dimgray", 0x696969 }, { "pink", 0xffc0cb },
        { "brown", 0xa52a2a }, { "gold", 0xffd700 }, { "beige", 0xf5f5dc }, { "ivory", 0xfffff0 },
    };
    while (isspace((unsigned char)*v))
        v++;
    if (!strncasecmp(v, "rgb", 3)) {
        const char *p = strchr(v, '(');
        if (!p)
            return false;
        float c[4] = { 0, 0, 0, 1 };
        char *end;
        p++;
        for (int i = 0; i < 4 && *p && *p != ')'; i++) {
            c[i] = strtof(p, &end);
            if (end == p)
                break;
            p = end;
            while (*p == ',' || *p == ' ' || *p == '/' || *p == '%')
                p++;
        }
        if (!(c[3] > 0.1f))
            return false;
        uint32_t o = 0;
        for (int i = 0; i < 3; i++)
            o = o << 8 | (uint32_t)LM_CLAMP(c[i], 0.0f, 255.0f);
        *out = o;
        return true;
    }
    bool hash = *v == '#';
    const char *h = v + hash;
    int n = 0;
    while (isxdigit((unsigned char)h[n]))
        n++;
    if ((n == 6 || (hash && (n == 3 || n == 8))) && !isalnum((unsigned char)h[n])) {
        uint32_t x = (uint32_t)strtoul((char[9]){ h[0], h[1], h[2], n > 3 ? h[3] : 0, n > 4 ? h[4] : 0, n > 5 ? h[5] : 0, 0 }, NULL, 16);
        if (n == 3)
            x = ((x >> 8) & 15) * 0x110000 | ((x >> 4) & 15) * 0x1100 | (x & 15) * 0x11;
        *out = x;
        return true;
    }
    for (size_t i = 0; i < sizeof(NAMED) / sizeof(NAMED[0]); i++) {
        size_t l = strlen(NAMED[i].n);
        if (!strncasecmp(v, NAMED[i].n, l) && !isalnum((unsigned char)v[l])) {
            *out = NAMED[i].c;
            return true;
        }
    }
    return false;
}

static struct len len_of(const char *v, float em)
{
    while (isspace((unsigned char)*v))
        v++;
    if (!strncasecmp(v, "auto", 4))
        return (struct len){ 0, 3 };
    char *end;
    float x = strtof(v, &end);
    if (end == v || !(x >= -10000.0f && x <= 10000.0f))
        return (struct len){ 0, 0 };
    if (*end == '%')
        return (struct len){ x, 2 };
    if (!strncasecmp(end, "em", 2) || !strncasecmp(end, "rem", 3))
        x *= *end == 'r' || *end == 'R' ? BASE_PX : em;
    else if (!strncasecmp(end, "pt", 2))
        x *= 4.0f / 3.0f;
    return (struct len){ x, 1 };
}

static float px_of(const char *v, float em)
{
    struct len l = len_of(v, em);
    return l.unit == 1 ? LM_CLAMP(l.v, 0.0f, 200.0f) : 0;
}

static void set_size(struct style *st, float parent, const char *v)
{
    static const struct { const char *n; float px; } KEY[] = { { "xx-small", 10 }, { "x-small", 11 }, { "small", 13 }, { "medium", 16 }, { "large", 18 },
                                                              { "x-large", 24 }, { "xx-large", 32 } };
    for (size_t i = 0; i < sizeof(KEY) / sizeof(KEY[0]); i++)
        if (!strncasecmp(v, KEY[i].n, strlen(KEY[i].n))) {
            st->size = KEY[i].px;
            return;
        }
    if (!strncasecmp(v, "smaller", 7)) {
        st->size = parent * 0.83f;
        return;
    }
    if (!strncasecmp(v, "larger", 6)) {
        st->size = parent * 1.2f;
        return;
    }
    struct len l = len_of(v, parent);
    if (l.unit == 2)
        st->size = parent * l.v / 100.0f;
    else if (l.unit == 1)
        st->size = l.v;
    if (st->size < 1.5f)
        st->size = 1;                                   /* (its own words are not shown; a child may set a size again) */
    else
        st->size = LM_CLAMP(st->size, 9.0f, 48.0f);
}

/* "1px 2px 3px 4px" into top right bottom left. */
static void four(const char *v, float em, float *out, uint8_t *auto_l, uint8_t *auto_r)
{
    float x[4] = { 0 };
    bool au[4] = { false };
    int n = 0;
    while (*v && n < 4) {
        while (isspace((unsigned char)*v))
            v++;
        if (!*v || *v == '!')
            break;
        au[n] = !strncasecmp(v, "auto", 4);
        x[n++] = px_of(v, em);
        while (*v && !isspace((unsigned char)*v))
            v++;
    }
    if (!n)
        return;
    int r = n > 1 ? 1 : 0, b = n > 2 ? 2 : 0, l = n > 3 ? 3 : r;
    out[0] = x[0];
    out[1] = x[r];
    out[2] = x[b];
    out[3] = x[l];
    if (auto_l) {
        *auto_l = au[l];
        *auto_r = au[r];
    }
}

static void border_of(struct boxs *b, const char *v, float em)
{
    if (!strncasecmp(v, "none", 4) || !strncasecmp(v, "0", 1)) {
        b->has_border = 0;
        b->border = 0;
        return;
    }
    float w = 1;
    uint32_t c = 0x808080;
    for (const char *p = v; *p;) {
        while (isspace((unsigned char)*p))
            p++;
        if (isdigit((unsigned char)*p))
            w = px_of(p, em);
        else
            color_of(p, &c);
        while (*p && !isspace((unsigned char)*p)) {
            if (*p == '(')                              /* rgb(1, 2, 3) */
                while (*p && *p != ')')
                    p++;
            if (*p)
                p++;
        }
    }
    b->border = LM_MIN(w, 12.0f);
    b->bcol = c;
    b->has_border = w > 0;
}

static void apply(struct node *n, float parent_size, const char *p, const char *v)
{
    struct style *st = &n->st;
    struct boxs *bx = &n->bx;
    float em = st->size;
    uint32_t c;
    if (!strcmp(p, "color")) {
        if (color_of(v, &c))
            st->color = c;
    } else if (!strcmp(p, "background-color") || !strcmp(p, "background")) {
        const char *s = v;
        while (*s) {                                    /* (the shorthand: the first word that is a colour) */
            if (color_of(s, &c)) {
                bx->bg = c;
                bx->has_bg = 1;
                break;
            }
            if (!strncasecmp(s, "url(", 4))
                while (*s && *s != ')')
                    s++;
            while (*s && !isspace((unsigned char)*s))
                s++;
            while (isspace((unsigned char)*s))
                s++;
        }
    } else if (!strcmp(p, "font-size")) {
        set_size(st, parent_size, v);
    } else if (!strcmp(p, "font-weight")) {
        if (!strncasecmp(v, "bold", 4) || atoi(v) >= 600)
            st->flags |= TF_BOLD;
        else if (!strncasecmp(v, "normal", 6) || (atoi(v) > 0 && atoi(v) < 600))
            st->flags &= (uint8_t)~TF_BOLD;
    } else if (!strcmp(p, "font-family")) {
        int face = mf_family(v);
        st->flags = (uint8_t)((st->flags & ~(TF_SERIF | TF_MONO)) | (face == MF_SERIF ? TF_SERIF : face == MF_MONO ? TF_MONO : 0));
    } else if (!strcmp(p, "font-style")) {
        st->flags = !strncasecmp(v, "italic", 6) ? st->flags | TF_ITALIC : st->flags & (uint8_t)~TF_ITALIC;
    } else if (!strcmp(p, "text-decoration") || !strcmp(p, "text-decoration-line")) {
        if (!strncasecmp(v, "none", 4))
            st->flags &= (uint8_t)~(TF_UNDER | TF_STRIKE);
        if (strstr(v, "underline"))
            st->flags |= TF_UNDER;
        if (strstr(v, "line-through"))
            st->flags |= TF_STRIKE;
    } else if (!strcmp(p, "text-align")) {
        st->align = !strncasecmp(v, "center", 6) ? A_CENTER : !strncasecmp(v, "right", 5) ? A_RIGHT : A_LEFT;
    } else if (!strcmp(p, "text-transform")) {
        st->upper = !strncasecmp(v, "uppercase", 9);
    } else if (!strcmp(p, "white-space")) {
        st->pre = !strncasecmp(v, "pre", 3);
        st->nowrap = !strncasecmp(v, "nowrap", 6);
    } else if (!strcmp(p, "display")) {
        bx->display = !strncasecmp(v, "none", 4) ? D_NONE : !strncasecmp(v, "inline-block", 12) || !strncasecmp(v, "inline-table", 12) ? D_INLINE_BLOCK
                      : !strncasecmp(v, "inline", 6) ? D_INLINE : !strncasecmp(v, "block", 5) && (bx->display == D_INLINE || bx->display == D_INLINE_BLOCK) ? D_BLOCK : bx->display;
    } else if (!strcmp(p, "visibility")) {
        if (!strncasecmp(v, "hidden", 6))
            st->hidden = 1;
    } else if (!strcmp(p, "max-height")) {
        if (len_of(v, em).unit == 1 && len_of(v, em).v < 1)
            st->hidden = 1;
    } else if (!strcmp(p, "width")) {
        bx->width = len_of(v, em);
    } else if (!strcmp(p, "height")) {
        bx->height = len_of(v, em);
    } else if (!strcmp(p, "max-width")) {
        bx->maxw = len_of(v, em);
    } else if (!strcmp(p, "padding")) {
        four(v, em, bx->pad, NULL, NULL);
    } else if (!strcmp(p, "margin")) {
        four(v, em, bx->mar, &bx->auto_l, &bx->auto_r);
    } else if (!strncmp(p, "padding-", 8) || !strncmp(p, "margin-", 7)) {
        bool pad = p[0] == 'p';
        const char *side = p + (pad ? 8 : 7);
        int k = !strcmp(side, "top") ? 0 : !strcmp(side, "right") ? 1 : !strcmp(side, "bottom") ? 2 : !strcmp(side, "left") ? 3 : -1;
        if (k >= 0) {
            (pad ? bx->pad : bx->mar)[k] = px_of(v, em);
            if (!pad && k == 3)
                bx->auto_l = !strncasecmp(v, "auto", 4);
            if (!pad && k == 1)
                bx->auto_r = !strncasecmp(v, "auto", 4);
        }
    } else if (!strcmp(p, "border") || !strcmp(p, "border-top") || !strcmp(p, "border-bottom") || !strcmp(p, "border-left")) {
        if (!p[6])
            border_of(bx, v, em);
    } else if (!strcmp(p, "border-radius")) {
        bx->radius = px_of(v, em);
    } else if (!strcmp(p, "vertical-align")) {
        bx->valign = !strncasecmp(v, "top", 3) ? V_TOP : !strncasecmp(v, "bottom", 6) ? V_BOTTOM : V_MIDDLE;
    } else if (!strcmp(p, "list-style") || !strcmp(p, "list-style-type")) {
        bx->list_none = strstr(v, "none") != NULL;
    }
}

/* The declarations of one rule or style="": the plain ones (important = false) or those marked !important. */
static void declare(struct node *n, float parent_size, const char *s, bool important)
{
    while (*s) {
        while (isspace((unsigned char)*s) || *s == ';')
            s++;
        char p[32], v[256];
        size_t pl = 0, vl = 0;
        while (*s && *s != ':' && *s != ';') {
            if (pl < sizeof(p) - 1 && !isspace((unsigned char)*s))
                p[pl++] = (char)tolower((unsigned char)*s);
            s++;
        }
        p[pl] = 0;
        if (*s != ':')
            continue;
        s++;
        while (isspace((unsigned char)*s))
            s++;
        int paren = 0;
        char q = 0;
        for (; *s && (q || paren || *s != ';'); s++) {
            if (q)
                q = *s == q ? 0 : q;
            else if (*s == '"' || *s == '\'')
                q = *s;
            else if (*s == '(')
                paren++;
            else if (*s == ')' && paren)
                paren--;
            if (vl < sizeof(v) - 1)
                v[vl++] = *s;
        }
        v[vl] = 0;
        char *bang = strchr(v, '!');
        bool imp = bang && strcasestr(bang, "important");
        if (bang)
            *bang = 0;
        if (imp == important && pl)
            apply(n, parent_size, p, v);
    }
}

static int url_add(struct hv_doc *d, const char *u)
{
    char **nu = grow(d->url, &d->capurl, d->nurl + 1, sizeof(*nu));
    if (!nu)
        return -1;
    d->url = nu;
    d->url[d->nurl] = strdup(u);
    return d->url[d->nurl] ? d->nurl++ : -1;
}

static bool remote_url(const char *u) { return !strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8); }

static bool tracking(const struct node *n)
{
    struct len w = n->bx.width, h = n->bx.height;
    return (w.unit == 1 && w.v <= 2) || (h.unit == 1 && h.v <= 2);
}

/* The style of a node from its parent's, its tag, its attributes, the rules and style="". */
static void compute(struct hv_doc *d, struct node *n)
{
    struct node *up = n->parent;
    float ps = up ? up->st.size : BASE_PX;
    if (up)
        n->st = up->st;
    else
        n->st = (struct style){ .color = TEXT_RGB, .size = BASE_PX, .link = -1 };
    struct boxs *bx = &n->bx;
    bx->display = D_INLINE;
    bx->valign = V_MIDDLE;
    if (!n->name[0])
        return;
    struct style *st = &n->st;
    if (in_list(n->name, " html body div p h1 h2 h3 h4 h5 h6 ul ol blockquote pre hr center form header footer section article nav address dl dt dd figure "
                         "figcaption main aside fieldset caption "))
        bx->display = D_BLOCK;
    else if (is(n, "li"))
        bx->display = D_ITEM;
    else if (is(n, "table"))
        bx->display = D_TABLE;
    else if (is(n, "tr"))
        bx->display = D_ROW;
    else if (is(n, "td") || is(n, "th"))
        bx->display = D_CELL;
    else if (in_list(n->name, " tbody thead tfoot "))
        bx->display = D_GROUP;
    else if (in_list(n->name, " head meta link base "))
        bx->display = D_NONE;
    if (is(n, "body"))
        for (int i = 0; i < 4; i++)
            bx->mar[i] = 8;
    else if (is(n, "p"))
        bx->mar[0] = bx->mar[2] = 12;
    else if (n->name[0] == 'h' && n->name[1] >= '1' && n->name[1] <= '6' && !n->name[2]) {
        static const float S[] = { 30, 23, 19, 16, 14, 13 };
        st->size = S[n->name[1] - '1'];
        st->flags |= TF_BOLD;
        bx->mar[0] = bx->mar[2] = 14;
    } else if (is(n, "ul") || is(n, "ol")) {
        bx->pad[3] = 28;
        bx->mar[0] = bx->mar[2] = up && (is(up, "li") || is(up, "ul") || is(up, "ol")) ? 0 : 10;
    } else if (is(n, "blockquote")) {
        bx->mar[0] = bx->mar[2] = 8;
        bx->pad[3] = 12;
    } else if (is(n, "pre")) {
        st->pre = 1;
        st->flags |= TF_MONO;
        bx->mar[0] = bx->mar[2] = 10;
    } else if (is(n, "dd")) {
        bx->pad[3] = 24;
    } else if (is(n, "hr")) {
        bx->mar[0] = bx->mar[2] = 8;
    }
    if (is(n, "b") || is(n, "strong") || is(n, "th"))
        st->flags |= TF_BOLD;
    else if (is(n, "i") || is(n, "em") || is(n, "cite") || is(n, "var"))
        st->flags |= TF_ITALIC;
    else if (is(n, "u") || is(n, "ins"))
        st->flags |= TF_UNDER;
    else if (is(n, "s") || is(n, "strike") || is(n, "del"))
        st->flags |= TF_STRIKE;
    else if (is(n, "small") || is(n, "sub") || is(n, "sup"))
        st->size = LM_MAX(9.0f, ps * 0.83f);
    else if (is(n, "big"))
        st->size = LM_MIN(48.0f, ps * 1.2f);
    else if (is(n, "center"))
        st->align = A_CENTER;
    else if (is(n, "th"))
        st->align = A_CENTER;
    if (is(n, "table")) {                               /* a table starts its text afresh, as browsers do */
        st->align = A_LEFT;
    }
    const char *v;
    if (is(n, "a") && (v = attr(n, "href"))) {
        while (isspace((unsigned char)*v))
            v++;
        if (remote_url(v) || !strncasecmp(v, "mailto:", 7)) {
            st->link = url_add(d, v);
            st->color = LINK_RGB;
            st->flags |= TF_UNDER;
        }
    }
    if ((v = attr(n, "bgcolor")) && color_of(v, &bx->bg))
        bx->has_bg = 1;
    if (is(n, "code") || is(n, "tt") || is(n, "kbd") || is(n, "samp"))
        st->flags |= TF_MONO;
    if (is(n, "font")) {
        uint32_t c;
        if ((v = attr(n, "face"))) {
            int face = mf_family(v);
            st->flags = (uint8_t)((st->flags & ~(TF_SERIF | TF_MONO)) | (face == MF_SERIF ? TF_SERIF : face == MF_MONO ? TF_MONO : 0));
        }
        if ((v = attr(n, "color")) && color_of(v, &c))
            st->color = c;
        if ((v = attr(n, "size"))) {
            static const float S[] = { 10, 13, 16, 18, 24, 32, 42 };
            int k = atoi(v);
            if (*v == '+' || *v == '-')
                k += 3;
            st->size = S[LM_CLAMP(k, 1, 7) - 1];
        }
    }
    if ((v = attr(n, "align"))) {
        if (is(n, "table")) {
            if (!strcasecmp(v, "center"))
                bx->auto_l = bx->auto_r = 1;
            else if (!strcasecmp(v, "right"))
                bx->auto_l = 1;
        } else if (!is(n, "img")) {
            st->align = !strcasecmp(v, "center") || !strcasecmp(v, "middle") ? A_CENTER : !strcasecmp(v, "right") ? A_RIGHT : A_LEFT;
        }
    }
    if ((v = attr(n, "valign")))
        bx->valign = !strcasecmp(v, "top") ? V_TOP : !strcasecmp(v, "bottom") ? V_BOTTOM : V_MIDDLE;
    else if (up && is(up, "tr"))
        bx->valign = up->bx.valign;
    if ((v = attr(n, "width")))
        bx->width = len_of(v, st->size);
    if ((v = attr(n, "height")))
        bx->height = len_of(v, st->size);
    if (is(n, "table") && (v = attr(n, "border")) && atoi(v) > 0) {
        bx->has_border = 1;
        bx->border = (float)LM_MIN(atoi(v), 8);
        bx->bcol = 0xb0b0b0;
    }
    if (attr(n, "nowrap"))
        st->nowrap = 1;
    if (attr(n, "hidden"))
        bx->display = D_NONE;

    int nm = 0, match[64];
    for (int i = 0; i < d->nrule && nm < 64; i++)
        if (rule_match(&d->rule[i], n))
            match[nm++] = i;
    for (int i = 1; i < nm; i++) {                      /* by strength, then the order in the file */
        int k = match[i], j = i;
        while (j > 0 && d->rule[match[j - 1]].spec > d->rule[k].spec) {
            match[j] = match[j - 1];
            j--;
        }
        match[j] = k;
    }
    const char *inl = attr(n, "style");
    for (int imp = 0; imp < 2; imp++) {
        for (int i = 0; i < nm; i++)
            declare(n, ps, d->rule[match[i]].decl, imp);
        if (inl)
            declare(n, ps, inl, imp);
    }
    if (bx->display == D_INLINE && bx->has_bg) {
        st->hl = bx->bg;
        st->has_hl = 1;
    }
    if (is(n, "img") && (v = attr(n, "src")) && remote_url(v) && !tracking(n) && bx->display != D_NONE && !st->hidden && d->nremote < HV_REMOTE) {
        for (int i = 0; i < d->nremote; i++)
            if (!strcmp(d->remote[i], v))
                return;
        char **nr = grow(d->remote, &d->capremote, d->nremote + 1, sizeof(*nr));
        if (nr) {
            d->remote = nr;
            if ((d->remote[d->nremote] = strdup(v)))
                d->nremote++;
        }
    }
}

static bool blocky(const struct node *n)
{
    int k = n->bx.display;
    return k == D_BLOCK || k == D_ITEM || k == D_TABLE || k == D_ROW || k == D_CELL || k == D_GROUP || (n->hasblock && k != D_INLINE_BLOCK && k != D_NONE);
}

struct hv_doc *hv_parse(const char *html, size_t n)
{
    struct hv_doc *d = calloc(1, sizeof(*d));
    if (!d)
        return NULL;
    d->sel1 = -1;
    d->root = new_node(d, NULL, "html");
    if (!d->root) {
        free(d->node);
        free(d);
        return NULL;
    }
    parse_tree(d, html, LM_MIN(n, (size_t)HV_HTML_MAX));
    for (int i = 0; i < d->nnode; i++)                  /* parents come before their children */
        compute(d, d->node[i]);
    for (int i = d->nnode - 1; i > 0; i--)
        if (blocky(d->node[i]))
            d->node[i]->parent->hasblock = true;
    d->f = 1;
    return d;
}

void hv_free(struct hv_doc *d)
{
    if (!d)
        return;
    for (int i = 0; i < d->nnode; i++) {
        struct node *n = d->node[i];
        for (int k = 0; k < n->nat; k++) {
            free(n->at[k].n);
            free(n->at[k].v);
        }
        free(n->at);
        free(n->text);
        free(n);
    }
    free(d->node);
    for (int i = 0; i < d->nrule; i++)
        free(d->rule[i].decl);
    free(d->rule);
    for (int i = 0; i < d->nurl; i++)
        free(d->url[i]);
    free(d->url);
    for (int i = 0; i < d->nremote; i++)
        free(d->remote[i]);
    free(d->remote);
    free(d->it);
    free(d->pool);
    free(d);
}

int hv_height(const struct hv_doc *d) { return d->height; }
int hv_nremote(const struct hv_doc *d) { return d->nremote; }
const char *hv_remote(const struct hv_doc *d, int i) { return i >= 0 && i < d->nremote ? d->remote[i] : ""; }

/* ================================================================ layout ================================================================ */

static struct item *add(struct hv_doc *d, int type, float x, float y, float w, float h, uint32_t rgb, int link)
{
    static struct item sink;
    struct item *ni = d->ni < HV_ITEMS ? grow(d->it, &d->capi, d->ni + 1, sizeof(*ni)) : NULL;
    if (!ni) {
        memset(&sink, 0, sizeof(sink));
        return &sink;
    }
    d->it = ni;
    struct item *it = &d->it[d->ni++];
    *it = (struct item){ .type = (uint8_t)type, .x = x, .y = y, .w = w, .h = h, .rgb = rgb, .link = link, .off = -1 };
    return it;
}

static int pool_add(struct hv_doc *d, const char *s, size_t n)
{
    /* (`s` may lie in the pool itself, which the growing moves) */
    ptrdiff_t own = d->pool && (uintptr_t)s >= (uintptr_t)d->pool && (uintptr_t)s < (uintptr_t)d->pool + d->npool ? s - d->pool : -1;
    if (d->npool + n + 1 > d->cappool) {
        size_t nc = d->cappool ? d->cappool : 4096;
        while (nc < d->npool + n + 1)
            nc *= 2;
        char *p = nc < (8u << 20) ? realloc(d->pool, nc) : NULL;
        if (!p)
            return -1;
        d->pool = p;
        d->cappool = nc;
    }
    if (own >= 0)
        s = d->pool + own;
    int at = (int)d->npool;
    memcpy(d->pool + d->npool, s, n);
    d->pool[d->npool + n] = 0;
    d->npool += n + 1;
    return at;
}

/* The characters that take no room: a newsletter's invisible filler. */
static bool blank_cp(uint32_t cp) { return (cp >= 0x200b && cp <= 0x200f) || cp == 0xfeff || cp == 0xad || cp == 0x34f || cp == 0x2060; }

static int advance(const struct hv_doc *d, uint32_t cp, float size, int fl)
{
    if (blank_cp(cp))
        return 0;
    struct lm_font_glyph g;
    mf_glyph(FACE(fl), cp == 0xa0 ? ' ' : cp, (double)size / BASE_PX * d->f, fl & TF_BOLD, &g);
    return g.advance;
}

static float text_w(const struct hv_doc *d, const char *s, size_t n, float size, int fl)
{
    int cum = 0;
    for (size_t i = 0; i < n;) {
        int used;
        uint32_t cp = lm_utf8_decode(s + i, (int)(n - i), &used);
        i += used > 0 ? (size_t)used : 1;
        cum += advance(d, cp, size, fl);
    }
    return (float)(cum / d->f);
}

static float line_of(float size) { return ceilf(size * 1.35f); }

/* The size a picture takes in a column `avail` wide. */
static const struct hv_image *img_size(struct hv_doc *d, const struct node *n, float avail, float *w, float *h)
{
    const char *src = attr(n, "src");
    const struct hv_image *im = src && d->image ? d->image(d->image_ud, src) : NULL;
    if (im && (im->w < 1 || im->h < 1 || !im->px))
        im = NULL;
    struct len aw = n->bx.width, ah = n->bx.height;
    float iw = im ? (float)im->w : 0, ih = im ? (float)im->h : 0;
    *w = aw.unit == 1 ? aw.v : aw.unit == 2 ? avail * aw.v / 100.0f : 0;
    *h = ah.unit == 1 ? ah.v : 0;
    if (*w <= 0 && *h <= 0) {
        *w = iw;
        *h = ih;
    } else if (*w <= 0) {
        *w = ih > 0 ? iw * *h / ih : *h;
    } else if (*h <= 0 || (im && aw.unit == 2)) {
        *h = iw > 0 ? ih * *w / iw : *h;
    }
    if (n->bx.maxw.unit == 1 && *w > n->bx.maxw.v && n->bx.maxw.v > 0) {
        *h = *h * n->bx.maxw.v / *w;
        *w = n->bx.maxw.v;
    }
    if (!im) {                                          /* a box in its place, so that the page does not jump much */
        const char *alt = attr(n, "alt");
        if (*w <= 0)
            *w = alt && *alt ? text_w(d, alt, strlen(alt), 13, 0) + 12 : 24;
        if (*h <= 0)
            *h = 24;
    }
    if (avail > 0 && *w > avail) {
        *h = *h * avail / *w;
        *w = avail;
    }
    *w = LM_CLAMP(*w, 0.0f, 4000.0f);
    *h = LM_CLAMP(*h, 0.0f, 8000.0f);
    return im;
}

enum { TK_WORD, TK_BR, TK_IMG, TK_BOX };

struct tok {
    uint8_t kind, space;
    int off, len;                               /* a word in the pool */
    float w, h;
    struct node *n;                             /* IMG / BOX: the element; WORD: the element whose style it has */
};

struct toks {
    struct tok *t;
    int n, cap;
    bool space;                                 /* a blank is owed before the next one */
};

static struct tok *tpush(struct hv_doc *d, struct toks *T, int kind, struct node *n)
{
    static struct tok sink;
    struct tok *nt = d->ntok < HV_TOKS ? grow(T->t, &T->cap, T->n + 1, sizeof(*nt)) : NULL;
    if (!nt) {
        memset(&sink, 0, sizeof(sink));
        return &sink;
    }
    T->t = nt;
    d->ntok++;
    struct tok *k = &T->t[T->n++];
    *k = (struct tok){ .kind = (uint8_t)kind, .space = T->space, .off = -1, .n = n };
    T->space = false;
    return k;
}

static void push_word(struct hv_doc *d, struct toks *T, struct node *owner, const char *s, size_t n)
{
    size_t i = 0;                               /* a word of fillers only is no word */
    while (i < n) {
        int used;
        uint32_t cp = lm_utf8_decode(s + i, (int)(n - i), &used);
        if (!blank_cp(cp) && cp != 0xa0)
            break;
        i += used > 0 ? (size_t)used : 1;
    }
    if (i >= n && !memchr(s, (char)0xa0, n))
        return;
    int off = pool_add(d, s, n);
    if (off < 0)
        return;
    if (owner->st.upper)
        for (char *p = d->pool + off; *p; p++)
            *p = (char)toupper((unsigned char)*p);
    struct tok *k = tpush(d, T, TK_WORD, owner);
    k->off = off;
    k->len = (int)n;
    k->w = text_w(d, d->pool + off, n, owner->st.size, owner->st.flags);
    k->h = line_of(owner->st.size);
}

/* The inline content of `n` (itself included) as words, pictures and boxes. */
static void collect(struct hv_doc *d, struct node *n, struct toks *T)
{
    if (!n->name[0]) {
        struct node *o = n->parent;
        const char *s = n->text ? n->text : "";
        if (o->st.hidden || o->st.size < 2)
            return;
        if (o->st.pre) {
            while (*s) {
                const char *e = strchr(s, '\n');
                size_t l = e ? (size_t)(e - s) : strlen(s);
                if (l)
                    push_word(d, T, o, s, l);
                if (!e)
                    break;
                tpush(d, T, TK_BR, o);
                s = e + 1;
            }
            return;
        }
        while (*s) {
            if (isspace((unsigned char)*s)) {
                T->space = true;
                s++;
                continue;
            }
            const char *e = s;
            while (*e && !isspace((unsigned char)*e))
                e++;
            push_word(d, T, o, s, (size_t)(e - s));
            s = e;
        }
        return;
    }
    if (n->bx.display == D_NONE)
        return;
    if (is(n, "br")) {
        tpush(d, T, TK_BR, n);
        T->space = false;
        return;
    }
    if (n->st.hidden && !n->first)
        return;
    if (is(n, "img")) {
        if (!tracking(n))
            tpush(d, T, TK_IMG, n);
        return;
    }
    if (n->bx.display == D_INLINE_BLOCK) {
        if (!n->st.hidden)
            tpush(d, T, TK_BOX, n);
        return;
    }
    for (struct node *c = n->first; c; c = c->next)
        collect(d, c, T);
}

/* ---- the widths a node wants: the narrowest it can be, and as wide as it would be unbroken ---- */

static void intrinsic(struct hv_doc *d, struct node *n, int *mn, int *mx);
static void table_columns(struct hv_doc *d, struct node *t, int *cmin, int *cmax, float *cpx, float *cpct, int *ncols);

static float extra_w(const struct node *n) { return n->bx.mar[1] + n->bx.mar[3] + n->bx.pad[1] + n->bx.pad[3] + 2 * n->bx.border; }

struct run { float line, mn, mx; };

static void run_end(struct run *r)
{
    r->mx = LM_MAX(r->mx, r->line);
    r->line = 0;
}

static void run_add(struct hv_doc *d, struct run *r, struct node *n)
{
    if (!n->name[0]) {
        struct toks T = { 0 };
        int ntok = d->ntok;
        size_t npool = d->npool;                        /* (measuring leaves nothing behind) */
        collect(d, n, &T);
        float sp = text_w(d, " ", 1, n->parent->st.size, n->parent->st.flags);
        for (int i = 0; i < T.n; i++) {
            if (T.t[i].kind == TK_BR) {
                run_end(r);
                continue;
            }
            r->line += T.t[i].w + (T.t[i].space ? sp : 0);
            r->mn = LM_MAX(r->mn, n->parent->st.nowrap ? r->line : T.t[i].w);
        }
        free(T.t);
        d->ntok = ntok;
        d->npool = npool;
        if (T.space)
            r->line += sp;
        return;
    }
    if (n->bx.display == D_NONE || n->st.hidden)
        return;
    if (is(n, "br")) {
        run_end(r);
        return;
    }
    if (is(n, "img")) {
        float w, h;
        if (tracking(n))
            return;
        img_size(d, n, 0, &w, &h);
        r->line += w;
        if (n->bx.width.unit != 2)
            r->mn = LM_MAX(r->mn, LM_MIN(w, 240.0f));
        return;
    }
    if (blocky(n) || n->bx.display == D_INLINE_BLOCK) {
        int a, b;
        intrinsic(d, n, &a, &b);
        r->mn = LM_MAX(r->mn, (float)a);
        if (n->bx.display == D_INLINE_BLOCK) {
            r->line += (float)b;
        } else {
            run_end(r);
            r->mx = LM_MAX(r->mx, (float)b);
        }
        return;
    }
    for (struct node *c = n->first; c; c = c->next)
        run_add(d, r, c);
}

static void intrinsic(struct hv_doc *d, struct node *n, int *mn, int *mx)
{
    if (n->igen == d->gen) {
        *mn = n->imin;
        *mx = n->imax;
        return;
    }
    float a = 0, b = 0;
    if (n->bx.display == D_TABLE) {
        int cmin[HV_COLS], cmax[HV_COLS], nc;
        float cpx[HV_COLS], cpct[HV_COLS];
        table_columns(d, n, cmin, cmax, cpx, cpct, &nc);
        for (int i = 0; i < nc; i++) {
            a += (float)cmin[i];
            b += (float)cmax[i];
        }
    } else {
        struct run r = { 0 };
        for (struct node *c = n->first; c; c = c->next)
            run_add(d, &r, c);
        run_end(&r);
        a = r.mn;
        b = r.mx;
    }
    float ex = extra_w(n);
    a += ex;
    b += ex;
    if (n->bx.width.unit == 1 && n->bx.display != D_CELL) {
        float w = n->bx.width.v + n->bx.mar[1] + n->bx.mar[3];
        b = LM_MAX(a, w);
    }
    n->imin = (int)ceilf(LM_MIN(a, 20000.0f));
    n->imax = (int)ceilf(LM_MIN(LM_MAX(a, b), 20000.0f));
    n->igen = d->gen;
    *mn = n->imin;
    *mx = n->imax;
}

static float block(struct hv_doc *d, struct node *n, float x, float avail, float y, int align, int depth);
static float children(struct hv_doc *d, struct node *n, float x, float w, float y, int depth);

static void shift(struct hv_doc *d, int i0, int i1, float dx, float dy)
{
    for (int i = i0; i < i1 && i < d->ni; i++) {
        d->it[i].x += dx;
        d->it[i].y += dy;
    }
}

/* Lines of words, pictures and boxes, in a column of width w. */
static float flow(struct hv_doc *d, struct toks *T, struct node *cont, float x, float w, float y, int depth)
{
    struct placed { int i0, i1; float h; } *pl = NULL;
    int npl = 0, cap = 0;
    float cx = 0, lh = 0;
    int align = cont->st.align, prev_link = -1;
    for (int i = 0; i <= T->n && y < HV_HEIGHT_MAX; i++) {
        struct tok *k = i < T->n ? &T->t[i] : NULL;
        float kw = 0, kh = 0, sp = 0;
        const struct hv_image *im = NULL;
        if (k && k->kind == TK_WORD) {
            kw = k->w;
            kh = k->h;
        } else if (k && k->kind == TK_IMG) {
            im = img_size(d, k->n, w, &kw, &kh);
        } else if (k && k->kind == TK_BOX) {
            int mn, mx;
            intrinsic(d, k->n, &mn, &mx);
            float want = k->n->bx.width.unit == 2 ? w * k->n->bx.width.v / 100.0f : (float)mx;
            kw = LM_CLAMP(want, 1.0f, w);
        }
        if (k && k->space && cx > 0)
            sp = text_w(d, " ", 1, k->n->st.size, k->n->st.flags);
        bool brk = !k || k->kind == TK_BR;
        bool wrap = k && !brk && cx > 0 && cx + sp + kw > w + 0.5f && !k->n->st.nowrap;
        if (brk || wrap) {                                      /* the line is finished */
            if (npl) {
                float dx = align == A_CENTER ? (w - cx) / 2 : align == A_RIGHT ? w - cx : 0;
                dx = LM_MAX(0.0f, floorf(dx));
                for (int p = 0; p < npl; p++)
                    shift(d, pl[p].i0, pl[p].i1, dx, lh - pl[p].h);
                y += lh;
            } else if (k && k->kind == TK_BR) {
                y += line_of(k->n->st.size);
            }
            npl = 0;
            cx = 0;
            lh = 0;
            sp = 0;
            prev_link = -1;
            if (brk)
                continue;
        }
        int off = k->off, len = k->len;                  /* (of a word) */
        if (k->kind == TK_WORD && kw > w + 0.5f && !k->n->st.nowrap) {   /* a word wider than the column is cut */
            size_t fit = 0;
            float used = 0;
            while (fit < (size_t)len) {
                int u;
                uint32_t cp = lm_utf8_decode(d->pool + off + fit, len - (int)fit, &u);
                float a = (float)(advance(d, cp, k->n->st.size, k->n->st.flags) / d->f);
                if (fit && used + a > w)
                    break;
                used += a;
                fit += u > 0 ? (size_t)u : 1;
            }
            if (fit < (size_t)len) {
                int head = pool_add(d, d->pool + off, fit), tail = pool_add(d, d->pool + off + fit, (size_t)len - fit);
                if (head >= 0 && tail >= 0) {
                    k->off = tail;
                    k->len = len - (int)fit;
                    k->w = kw - used;
                    k->space = 0;
                    off = head;
                    len = (int)fit;
                    kw = used;
                    i--;                                        /* the rest is the next one */
                }
            }
        }
        struct placed *np = grow(pl, &cap, npl + 1, sizeof(*pl));
        if (!np)
            break;
        pl = np;
        int i0 = d->ni;
        float px = x + cx + sp;
        const struct style *st = &k->n->st;
        if (k->kind == TK_WORD) {
            float gap = sp > 0 && st->link >= 0 && st->link == prev_link ? sp : 0;
            if (st->has_hl)
                add(d, IT_RECT, px - (sp > 0 && prev_link == st->link ? sp : 2), y, kw + (sp > 0 && prev_link == st->link ? sp + 2 : 4), kh, st->hl, st->link);
            if (gap > 0 && (st->flags & TF_UNDER))
                add(d, IT_RECT, px - gap, y + kh - ceilf((kh - st->size) / 2), gap, 1, st->color, st->link);
            struct item *it = add(d, IT_TEXT, px, y, kw, kh, st->color, st->link);
            it->fl = st->flags;
            it->size = st->size;
            it->off = off;
        } else if (k->kind == TK_IMG) {
            struct item *it = add(d, im ? IT_IMG : IT_PLACE, px, y, kw, kh, 0x9a9a9a, st->link);
            it->img = im;
            const char *t = attr(k->n, im ? "src" : "alt");
            if (t)
                it->off = pool_add(d, t, LM_MIN(strlen(t), (size_t)200));
        } else {
            float save = d->pend;
            d->pend = 0;
            float bottom = block(d, k->n, px, kw, y, A_LEFT, depth + 1);
            kh = bottom + d->pend - y;
            d->pend = save;
        }
        pl[npl++] = (struct placed){ i0, d->ni, kh };
        lh = LM_MAX(lh, kh);
        cx += sp + kw;
        prev_link = st->link;
    }
    free(pl);
    return y;
}

/* A box of its own: laid out as a block (a hidden one with nothing in it is skipped: it is not one). */
static bool own_box(const struct node *c)
{
    return c->name[0] && c->bx.display != D_NONE && blocky(c) && !(c->st.hidden && !c->first);
}

static float children(struct hv_doc *d, struct node *n, float x, float w, float y, int depth)
{
    struct node *c = n->first;
    while (c && y < HV_HEIGHT_MAX) {
        if (own_box(c)) {
            y = block(d, c, x, w, y, n->st.align, depth + 1);
            c = c->next;
            continue;
        }
        struct toks T = { 0 };
        for (; c && !own_box(c); c = c->next)                   /* (the very test of the branch above: a hidden empty block is passed by, not waited on for ever) */
            collect(d, c, &T);
        if (T.n) {
            y += d->pend;
            d->pend = 0;
            y = flow(d, &T, n, x, w, y, depth);
        }
        free(T.t);
    }
    return y;
}

/* ---- tables ---- */

struct cell { struct node *n; int row, col, span; };

struct grid {
    struct cell *c;
    int n, cap, ncols, nrows;
    struct node **row;
    int caprow;
};

static void grid_rows(struct grid *g, struct node *t, int *occ, int depth)
{
    for (struct node *r = t->first; r && g->nrows < 1000; r = r->next) {
        if (!r->name[0] || r->bx.display == D_NONE)
            continue;
        if (r->bx.display == D_GROUP && depth < 2) {
            grid_rows(g, r, occ, depth + 1);
            continue;
        }
        bool isrow = r->bx.display == D_ROW;
        if (!isrow && r->bx.display != D_CELL)
            continue;
        struct node **nr = grow(g->row, &g->caprow, g->nrows + 1, sizeof(*nr));
        if (!nr)
            return;
        g->row = nr;
        g->row[g->nrows] = isrow ? r : NULL;
        int col = 0;
        for (struct node *c = isrow ? r->first : r; c; c = c->next) {
            if (!c->name[0] || c->bx.display != D_CELL || c->st.hidden)
                continue;
            while (col < HV_COLS && occ[col] > g->nrows)
                col++;
            if (col >= HV_COLS)
                break;
            const char *v = attr(c, "colspan");
            int span = v ? LM_CLAMP(atoi(v), 1, HV_COLS - col) : 1;
            v = attr(c, "rowspan");
            int rs = v ? LM_CLAMP(atoi(v), 1, 100) : 1;
            struct cell *nc = grow(g->c, &g->cap, g->n + 1, sizeof(*nc));
            if (!nc)
                return;
            g->c = nc;
            g->c[g->n++] = (struct cell){ c, g->nrows, col, span };
            for (int k = col; k < col + span; k++)
                occ[k] = g->nrows + rs;
            col += span;
            g->ncols = LM_MAX(g->ncols, col);
            if (!isrow)
                break;
        }
        g->nrows++;
    }
}

static void grid_make(struct node *t, struct grid *g)
{
    int occ[HV_COLS] = { 0 };
    memset(g, 0, sizeof(*g));
    grid_rows(g, t, occ, 0);
}

static void cell_padding(struct node *t, struct node *c)
{
    const char *v = attr(t, "cellpadding");
    float p = v ? LM_CLAMP((float)atoi(v), 0.0f, 40.0f) : 1;
    bool own = c->bx.pad[0] || c->bx.pad[1] || c->bx.pad[2] || c->bx.pad[3] || (attr(c, "style") && strcasestr(attr(c, "style"), "padding"));
    if (!own)
        for (int i = 0; i < 4; i++)
            c->bx.pad[i] = p;
}

static float cell_spacing(const struct node *t)
{
    const char *v = attr(t, "cellspacing");
    const char *st = attr(t, "style");
    if (v)
        return LM_CLAMP((float)atoi(v), 0.0f, 20.0f);
    return st && strcasestr(st, "collapse") ? 0 : 2;
}

static void table_columns(struct hv_doc *d, struct node *t, int *cmin, int *cmax, float *cpx, float *cpct, int *ncols)
{
    struct grid g;
    grid_make(t, &g);
    *ncols = g.ncols;
    for (int i = 0; i < g.ncols; i++) {
        cmin[i] = cmax[i] = 0;
        cpx[i] = cpct[i] = 0;
    }
    float sp = cell_spacing(t);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < g.n; i++) {
            struct cell *c = &g.c[i];
            if ((c->span > 1) != (pass == 1))
                continue;
            cell_padding(t, c->n);
            int mn, mx;
            intrinsic(d, c->n, &mn, &mx);
            mn += (int)sp;
            mx += (int)sp;
            struct len w = c->n->bx.width;
            if (c->span == 1) {
                if (w.unit == 1)
                    cpx[c->col] = LM_MAX(cpx[c->col], w.v);
                else if (w.unit == 2)
                    cpct[c->col] = LM_MAX(cpct[c->col], w.v);
                cmin[c->col] = LM_MAX(cmin[c->col], mn);
                cmax[c->col] = LM_MAX(cmax[c->col], LM_MAX(mx, w.unit == 1 ? (int)w.v : 0));
            } else {                                    /* a wide cell: what is missing is shared among its columns */
                int a = 0, b = 0;
                for (int k = c->col; k < c->col + c->span; k++) {
                    a += cmin[k];
                    b += cmax[k];
                }
                for (int k = c->col; k < c->col + c->span; k++) {
                    if (mn > a)
                        cmin[k] += (mn - a) / c->span;
                    if (mx > b)
                        cmax[k] += (mx - b) / c->span;
                    cmax[k] = LM_MAX(cmax[k], cmin[k]);
                }
            }
        }
    free(g.c);
    free(g.row);
}

static float table(struct hv_doc *d, struct node *t, float x, float avail, float y, int align, int depth)
{
    int cmin[HV_COLS], cmax[HV_COLS], nc;
    float cpx[HV_COLS], cpct[HV_COLS], cw[HV_COLS];
    table_columns(d, t, cmin, cmax, cpx, cpct, &nc);
    struct boxs *bx = &t->bx;
    float sp = cell_spacing(t);
    float room = LM_MAX(16.0f, avail - bx->mar[1] - bx->mar[3]);
    float edge = bx->pad[1] + bx->pad[3] + 2 * bx->border;
    float summin = 0, summax = 0;
    for (int i = 0; i < nc; i++) {
        summin += (float)cmin[i];
        summax += (float)cmax[i];
    }
    float tw = bx->width.unit == 1 ? bx->width.v : bx->width.unit == 2 ? room * bx->width.v / 100.0f : summax + edge + sp;
    if (bx->maxw.unit == 1 && bx->maxw.v > 0)
        tw = LM_MIN(tw, bx->maxw.v);
    tw = LM_MIN(tw, room);
    tw = LM_MAX(tw, LM_MIN(summin + edge + sp, room));
    float inner = LM_MAX(16.0f, tw - edge - sp);
    if (summin >= inner) {
        for (int i = 0; i < nc; i++)
            cw[i] = (float)cmin[i] * inner / LM_MAX(1.0f, summin);
    } else {
        float used = 0;
        for (int i = 0; i < nc; i++) {                  /* the narrowest, then the ones that say their width */
            float want = cpct[i] > 0 ? inner * cpct[i] / 100.0f : cpx[i] > 0 ? cpx[i] + sp : (float)cmin[i];
            cw[i] = LM_MAX((float)cmin[i], want);
            used += cw[i];
        }
        if (used > inner) {                             /* too much was asked: shrink what is above its narrowest */
            float over = used - inner, give = used - summin;
            for (int i = 0; i < nc; i++)
                cw[i] -= (cw[i] - (float)cmin[i]) * over / LM_MAX(1.0f, give);
        } else {
            float left = inner - used, grow_sum = 0;
            for (int i = 0; i < nc; i++)
                if (cpct[i] <= 0 && cpx[i] <= 0)
                    grow_sum += LM_MAX(0.0f, (float)cmax[i] - cw[i]);
            float first = LM_MIN(left, grow_sum);
            for (int i = 0; i < nc; i++)
                if (cpct[i] <= 0 && cpx[i] <= 0 && grow_sum > 0)
                    cw[i] += first * LM_MAX(0.0f, (float)cmax[i] - cw[i]) / grow_sum;
            left -= first;
            if (left > 0.5f) {
                int autos = 0;
                for (int i = 0; i < nc; i++)
                    autos += cpct[i] <= 0 && cpx[i] <= 0;
                for (int i = 0; i < nc; i++)
                    if (!autos || (cpct[i] <= 0 && cpx[i] <= 0))
                        cw[i] += left / (float)(autos ? autos : nc);
            }
        }
    }
    float tx = x + bx->mar[3];
    bool centre = (bx->auto_l && bx->auto_r) || (align == A_CENTER && !bx->auto_l);
    if (centre)
        tx += LM_MAX(0.0f, floorf((room - tw) / 2));
    else if (bx->auto_l || align == A_RIGHT)
        tx += LM_MAX(0.0f, room - tw);
    y += LM_MAX(d->pend, bx->mar[0]);
    d->pend = 0;
    float top = y;
    int bgi = bx->has_bg ? d->ni : -1;
    if (bx->has_bg)
        add(d, IT_RECT, tx, top, tw, 0, bx->bg, t->st.link)->radius = bx->radius;
    int bdi = bx->has_border ? d->ni : -1;
    if (bx->has_border) {
        struct item *it = add(d, IT_BORDER, tx, top, tw, 0, bx->bcol, -1);
        it->size = bx->border;
        it->radius = bx->radius;
    }
    for (struct node *c = t->first; c; c = c->next)     /* a caption goes above */
        if (is(c, "caption") && c->bx.display != D_NONE)
            y = block(d, c, tx, tw, y, A_CENTER, depth + 1);
    y += bx->border + bx->pad[0];
    struct grid g;
    grid_make(t, &g);
    float colx[HV_COLS + 1];
    colx[0] = tx + bx->border + bx->pad[3] + sp / 2;
    for (int i = 0; i < nc; i++)
        colx[i + 1] = colx[i] + cw[i];
    struct done { int i0, i1, bg, bd; float h; int valign; } done[HV_COLS];
    int ci = 0;
    for (int r = 0; r < g.nrows && y < HV_HEIGHT_MAX; r++) {
        struct node *row = g.row[r];
        if (row && (row->st.hidden || row->bx.display == D_NONE)) {
            while (ci < g.n && g.c[ci].row == r)
                ci++;
            continue;
        }
        y += sp / 2;
        int rbg = -1;
        if (row && row->bx.has_bg) {
            rbg = d->ni;
            add(d, IT_RECT, colx[0], y, colx[nc] - colx[0], 0, row->bx.bg, -1);
        }
        int nd = 0;
        float rh = 0;
        for (; ci < g.n && g.c[ci].row == r && nd < HV_COLS; ci++) {
            struct cell *c = &g.c[ci];
            struct node *n = c->n;
            float left = colx[c->col] + sp / 2, w = LM_MAX(4.0f, colx[LM_MIN(c->col + c->span, nc)] - colx[c->col] - sp);
            struct done *o = &done[nd++];
            o->valign = n->bx.valign;
            o->bg = o->bd = -1;
            if (n->bx.has_bg) {
                o->bg = d->ni;
                add(d, IT_RECT, left, y, w, 0, n->bx.bg, n->st.link)->radius = n->bx.radius;
            }
            float bw = n->bx.has_border ? n->bx.border : (bx->has_border ? 1 : 0);
            if (bw > 0) {
                o->bd = d->ni;
                struct item *it = add(d, IT_BORDER, left, y, w, 0, n->bx.has_border ? n->bx.bcol : bx->bcol, -1);
                it->size = bw;
                it->radius = n->bx.radius;
            }
            o->i0 = d->ni;
            d->pend = 0;
            float cy = y + n->bx.pad[0] + n->bx.border;
            float iw = LM_MAX(1.0f, w - n->bx.pad[1] - n->bx.pad[3] - 2 * n->bx.border);
            float end = children(d, n, left + n->bx.pad[3] + n->bx.border, iw, cy, depth + 1) + d->pend;
            d->pend = 0;
            o->i1 = d->ni;
            o->h = end + n->bx.pad[2] + n->bx.border - y;
            if (n->bx.height.unit == 1)
                rh = LM_MAX(rh, LM_MIN(n->bx.height.v, 2000.0f));
            rh = LM_MAX(rh, o->h);
        }
        if (row && row->bx.height.unit == 1)
            rh = LM_MAX(rh, LM_MIN(row->bx.height.v, 2000.0f));
        for (int i = 0; i < nd; i++) {
            float dy = done[i].valign == V_TOP ? 0 : done[i].valign == V_BOTTOM ? rh - done[i].h : floorf((rh - done[i].h) / 2);
            if (dy > 0)
                shift(d, done[i].i0, done[i].i1, 0, dy);
            if (done[i].bg >= 0 && done[i].bg < d->ni)
                d->it[done[i].bg].h = rh;
            if (done[i].bd >= 0 && done[i].bd < d->ni)
                d->it[done[i].bd].h = rh;
        }
        if (rbg >= 0 && rbg < d->ni)
            d->it[rbg].h = rh;
        y += rh + sp / 2;
    }
    free(g.c);
    free(g.row);
    y += bx->pad[2] + bx->border;
    if (bx->height.unit == 1)
        y = LM_MAX(y, top + LM_MIN(bx->height.v, 2000.0f));
    if (bgi >= 0 && bgi < d->ni)
        d->it[bgi].h = y - top;
    if (bdi >= 0 && bdi < d->ni)
        d->it[bdi].h = y - top;
    d->pend = bx->mar[2];
    return y;
}

/* One block element in a column; returns where the next one starts (its bottom margin waits in d->pend). */
static float block(struct hv_doc *d, struct node *n, float x, float avail, float y, int align, int depth)
{
    if (depth > HV_DEPTH * 2 || n->bx.display == D_NONE || y >= HV_HEIGHT_MAX)
        return y;
    if (n->st.hidden && n->bx.display != D_TABLE)
        return y;
    if (n->bx.display == D_TABLE)
        return n->st.hidden ? y : table(d, n, x, avail, y, align, depth);
    struct boxs *bx = &n->bx;
    float ml = LM_MIN(bx->mar[3], avail / 4), mr = LM_MIN(bx->mar[1], avail / 4);
    float room = LM_MAX(8.0f, avail - ml - mr), bw = room;
    if (bx->display != D_CELL) {
        if (bx->width.unit == 1 && bx->width.v > 0)
            bw = LM_MIN(room, bx->width.v);
        else if (bx->width.unit == 2 && bx->width.v > 0)
            bw = LM_MIN(room, room * bx->width.v / 100.0f);
        if (bx->maxw.unit == 1 && bx->maxw.v > 0)
            bw = LM_MIN(bw, bx->maxw.v);
    }
    float left = x + ml;
    if (bw < room) {
        if ((bx->auto_l && bx->auto_r) || (align == A_CENTER && !bx->auto_l))
            left += floorf((room - bw) / 2);
        else if (bx->auto_l || align == A_RIGHT)
            left += room - bw;
    }
    y += LM_MAX(d->pend, bx->mar[0]);
    d->pend = 0;
    float top = y;
    int bgi = bx->has_bg ? d->ni : -1;
    if (bx->has_bg)
        add(d, IT_RECT, left, top, bw, 0, bx->bg, n->st.link)->radius = bx->radius;
    int bdi = bx->has_border ? d->ni : -1;
    if (bx->has_border) {
        struct item *it = add(d, IT_BORDER, left, top, bw, 0, bx->bcol, -1);
        it->size = bx->border;
        it->radius = bx->radius;
    }
    float b = bx->border, pl = LM_MIN(bx->pad[3], bw / 4), pr = LM_MIN(bx->pad[1], bw / 4);
    float ix = left + b + pl, iw = LM_MAX(1.0f, bw - 2 * b - pl - pr);
    y += b + bx->pad[0];
    if (is(n, "hr")) {
        add(d, IT_RECT, left, y, bw, 1, 0xc8c8c8, -1);
        y += 1;
    } else if (is(n, "img")) {
        struct toks T = { 0 };
        collect(d, n, &T);
        y = flow(d, &T, n->parent, ix, iw, y, depth);
        free(T.t);
    } else {
        int mark = -1;
        if (bx->display == D_ITEM && !bx->list_none && n->parent) {
            char t[16] = "\xe2\x80\xa2";
            if (is(n->parent, "ol")) {
                int k = 1;
                for (const struct node *s = n->parent->first; s && s != n; s = s->next)
                    k += s->bx.display == D_ITEM;
                snprintf(t, sizeof(t), "%d.", k);
            }
            float tw = text_w(d, t, strlen(t), n->st.size, n->st.flags);
            mark = d->ni;
            struct item *it = add(d, IT_TEXT, ix - tw - 8, y, tw, line_of(n->st.size), n->st.color, -1);
            it->size = n->st.size;
            it->off = pool_add(d, t, strlen(t));
        }
        float before = y;
        y = children(d, n, ix, iw, y, depth);
        if (mark >= 0 && y <= before)
            y = before + line_of(n->st.size);
        /* the mark stands by the item's first line: a paragraph in the item has a margin of its own above it */
        for (int i = mark + 1; mark >= 0 && i < d->ni; i++)
            if (d->it[i].type == IT_TEXT) {
                d->it[mark].y = d->it[i].y + d->it[i].h - d->it[mark].h;
                break;
            }
    }
    if (bx->pad[2] > 0 || b > 0) {
        y += d->pend + bx->pad[2] + b;
        d->pend = 0;
    }
    if (bx->height.unit == 1 && bx->display != D_CELL && bx->height.v > 0)
        y = LM_MAX(y, top + LM_MIN(bx->height.v, 2000.0f));
    if (bgi >= 0 && bgi < d->ni)
        d->it[bgi].h = y - top;
    if (bdi >= 0 && bdi < d->ni)
        d->it[bdi].h = y - top;
    if (is(n, "blockquote") && !bx->has_border)
        add(d, IT_RECT, left, top, 3, y - top, 0xc0c8d8, -1);
    d->pend = LM_MAX(d->pend, bx->mar[2]);
    return y;
}

void hv_layout(struct hv_doc *d, int width, double scale, hv_image_fn image, void *ud)
{
    bool was = lm_font_ui_cells_get();
    lm_font_ui_cells(false);
    d->ni = 0;
    d->sel0 = 0;
    d->sel1 = -1;
    d->npool = 0;
    d->ntok = 0;
    d->pend = 0;
    d->f = scale > 0.25 ? scale : 1;
    d->image = image;
    d->image_ud = ud;
    d->gen++;
    float y = block(d, d->root, 0, (float)LM_MAX(40, width), 0, A_LEFT, 0) + d->pend;
    d->height = (int)ceilf(LM_MIN(y, (float)HV_HEIGHT_MAX));
    lm_font_ui_cells(was);
}

/* ================================================================ painting ================================================================ */

struct canvas { uint32_t *px; int w, h; };

static void fill(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t rgb)
{
    x0 = LM_MAX(x0, 0);
    y0 = LM_MAX(y0, 0);
    x1 = LM_MIN(x1, c->w);
    y1 = LM_MIN(y1, c->h);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            c->px[(size_t)y * (size_t)c->w + (size_t)x] = 0xff000000u | rgb;
}

/* A rectangle with round corners of radius r (not smoothed). */
static void round_rect(struct canvas *c, int x0, int y0, int x1, int y1, int r, uint32_t rgb)
{
    r = LM_MIN(r, LM_MIN((x1 - x0) / 2, (y1 - y0) / 2));
    if (r <= 1) {
        fill(c, x0, y0, x1, y1, rgb);
        return;
    }
    fill(c, x0, y0 + r, x1, y1 - r, rgb);
    for (int i = 0; i < r; i++) {
        double dy = r - i - 0.5;
        int in = r - (int)lround(sqrt((double)r * r - dy * dy));
        fill(c, x0 + in, y0 + i, x1 - in, y0 + i + 1, rgb);
        fill(c, x0 + in, y1 - 1 - i, x1 - in, y1 - i, rgb);
    }
}

static uint32_t mix(uint32_t under, uint32_t over, int a)
{
    uint32_t r = ((under >> 16 & 255) * (uint32_t)(255 - a) + (over >> 16 & 255) * (uint32_t)a) / 255;
    uint32_t g = ((under >> 8 & 255) * (uint32_t)(255 - a) + (over >> 8 & 255) * (uint32_t)a) / 255;
    uint32_t b = ((under & 255) * (uint32_t)(255 - a) + (over & 255) * (uint32_t)a) / 255;
    return 0xff000000u | r << 16 | g << 8 | b;
}

static void draw_text(const struct hv_doc *d, struct canvas *c, int x, int y, const char *s, float size, int fl, uint32_t rgb)
{
    double sc = (double)size / BASE_PX * d->f;
    size_t n = strlen(s);
    int pen = x;
    for (size_t i = 0; i < n;) {
        int used;
        uint32_t cp = lm_utf8_decode(s + i, (int)(n - i), &used);
        i += used > 0 ? (size_t)used : 1;
        if (blank_cp(cp))
            continue;
        struct lm_font_glyph g;
        mf_glyph(FACE(fl), cp == 0xa0 ? ' ' : cp, sc, fl & TF_BOLD, &g);
        for (int r = 0; r < g.h; r++) {
            int py = y + r;
            if (py < 0 || py >= c->h)
                continue;
            double lean = fl & TF_ITALIC ? (g.h * 0.75 - r) * 0.2 : 0;        /* no italic face: the letters lean, smoothly */
            int step = (int)floor(lean), frac = (int)((lean - step) * 256);
            int gx = pen - g.left + step;
            uint32_t *row = c->px + (size_t)py * (size_t)c->w;
            const uint8_t *src = g.px + (size_t)r * (size_t)g.w;
            for (int k = LM_MAX(0, -gx); k <= g.w && gx + k < c->w; k++) {
                int a = (k < g.w ? src[k] * (256 - frac) : 0) + (k > 0 ? src[k - 1] * frac : 0);
                if (a >> 8)
                    row[gx + k] = mix(row[gx + k], rgb, a >> 8);
            }
        }
        pen += g.advance;
    }
}

/* The picture into a box, each pixel the mean of up to 3 x 3 of its source. */
static void draw_image(struct canvas *c, int x, int y, int w, int h, const struct hv_image *im)
{
    if (w < 1 || h < 1)
        return;
    for (int py = LM_MAX(0, y); py < y + h && py < c->h; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = LM_MAX(0, x); px < x + w && px < c->w; px++) {
            unsigned r = 0, g = 0, b = 0, a = 0, n = 0;
            int nx = LM_CLAMP(im->w / w, 1, 3), ny = LM_CLAMP(im->h / h, 1, 3);
            for (int j = 0; j < ny; j++)
                for (int i = 0; i < nx; i++) {
                    int sx = (int)(((px - x) + (i + 0.5) / nx) * im->w / w), sy = (int)(((py - y) + (j + 0.5) / ny) * im->h / h);
                    uint32_t p = im->px[(size_t)LM_CLAMP(sy, 0, im->h - 1) * (size_t)im->w + (size_t)LM_CLAMP(sx, 0, im->w - 1)];
                    unsigned pa = p >> 24;
                    r += (p >> 16 & 255) * pa;
                    g += (p >> 8 & 255) * pa;
                    b += (p & 255) * pa;
                    a += pa;
                    n++;
                }
            if (a)
                row[px] = mix(row[px], (r / a) << 16 | (g / a) << 8 | (b / a), (int)(a / n));
        }
    }
}

void hv_paint(const struct hv_doc *d, uint32_t *px, int pw, int ph, int scroll)
{
    bool was = lm_font_ui_cells_get();
    lm_font_ui_cells(false);
    struct canvas c = { px, pw, ph };
    fill(&c, 0, 0, pw, ph, 0xffffff);
    double f = d->f;
    int sy = (int)lround(scroll * f);
    for (int i = 0; i < d->ni; i++) {
        const struct item *it = &d->it[i];
        int x0 = (int)lround(it->x * f), y0 = (int)lround(it->y * f) - sy, x1 = (int)lround((it->x + it->w) * f), y1 = (int)lround((it->y + it->h) * f) - sy;
        if (y1 <= 0 || y0 >= ph)
            continue;
        switch (it->type) {
        case IT_RECT:
            round_rect(&c, x0, y0, x1, y1, (int)lround(it->radius * f), it->rgb);
            break;
        case IT_BORDER: {
            int b = LM_MAX(1, (int)lround(it->size * f));
            fill(&c, x0, y0, x1, y0 + b, it->rgb);
            fill(&c, x0, y1 - b, x1, y1, it->rgb);
            fill(&c, x0, y0, x0 + b, y1, it->rgb);
            fill(&c, x1 - b, y0, x1, y1, it->rgb);
            break;
        }
        case IT_TEXT: {
            if (it->off < 0)
                break;
            int glyph = (int)lround(LM_FONT_H * (double)it->size / BASE_PX * f);
            int ty = y0 + (y1 - y0 - glyph) / 2;
            if (i >= d->sel0 && i <= d->sel1) {                 /* marked: up to the next word of the line, so the space is marked too */
                const struct item *nx = i < d->sel1 && i + 1 < d->ni ? &d->it[i + 1] : NULL;
                int to = x1;
                if (nx && nx->type == IT_TEXT && nx->y < it->y + it->h && nx->x >= it->x + it->w && nx->x - (it->x + it->w) < it->h)
                    to = (int)lround(nx->x * f);
                fill(&c, x0, y0, to, y1, 0xaed0ff);
            }
            draw_text(d, &c, x0, ty, d->pool + it->off, it->size, it->fl, it->rgb);
            int th = LM_MAX(1, (int)lround(f));
            if (it->fl & TF_UNDER)
                fill(&c, x0, ty + glyph - th, x1, ty + glyph, it->rgb);
            if (it->fl & TF_STRIKE)
                fill(&c, x0, ty + glyph / 2, x1, ty + glyph / 2 + th, it->rgb);
            break;
        }
        case IT_IMG:
            if (it->img)
                draw_image(&c, x0, y0, x1 - x0, y1 - y0, it->img);
            break;
        case IT_PLACE:
            if (x1 - x0 < 4 || y1 - y0 < 4)
                break;
            fill(&c, x0, y0, x1, y1, 0xf0f0f0);
            fill(&c, x0, y0, x1, y0 + 1, 0xc0c0c0);
            fill(&c, x0, y1 - 1, x1, y1, 0xc0c0c0);
            fill(&c, x0, y0, x0 + 1, y1, 0xc0c0c0);
            fill(&c, x1 - 1, y0, x1, y1, 0xc0c0c0);
            if (it->off >= 0 && d->pool[it->off] && text_w(d, d->pool + it->off, strlen(d->pool + it->off), 13, 0) + 8 <= it->w && it->h >= 18)
                draw_text(d, &c, x0 + (int)lround(5 * f), y0 + (int)lround(3 * f), d->pool + it->off, 13, 0, 0x707070);
            break;
        }
    }
    lm_font_ui_cells(was);
}

const char *hv_link_at(const struct hv_doc *d, int x, int y)
{
    for (int i = d->ni - 1; i >= 0; i--) {
        const struct item *it = &d->it[i];
        if (x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h) {
            if (it->link >= 0 && it->link < d->nurl)
                return d->url[it->link];
        }
    }
    return NULL;
}

const struct hv_image *hv_image_at(const struct hv_doc *d, int x, int y)
{
    for (int i = d->ni - 1; i >= 0; i--) {
        const struct item *it = &d->it[i];
        if (it->type == IT_IMG && it->img && x >= it->x && x < it->x + it->w && y >= it->y && y < it->y + it->h)
            return it->img;
    }
    return NULL;
}

int hv_text_at(const struct hv_doc *d, int x, int y)
{
    int best = -1;
    float score = 0;
    for (int i = 0; i < d->ni; i++) {
        const struct item *it = &d->it[i];
        if (it->type != IT_TEXT || it->off < 0)
            continue;
        float dx = x < it->x ? it->x - x : x > it->x + it->w ? x - (it->x + it->w) : 0;
        float dy = y < it->y ? it->y - y : y >= it->y + it->h ? y - (it->y + it->h) + 1 : 0;
        float sc = dy * 10000 + dx;                             /* (the line first, then along it) */
        if (best < 0 || sc < score) {
            best = i;
            score = sc;
        }
    }
    return best;
}

char *hv_flat(const struct hv_doc *d, int **item)
{
    size_t cap = 1;
    for (int i = 0; i < d->ni; i++)
        if (d->it[i].type == IT_TEXT && d->it[i].off >= 0)
            cap += strlen(d->pool + d->it[i].off) + 1;
    char *out = malloc(cap);
    int *of = malloc(cap * sizeof(*of));
    size_t n = 0;
    const struct item *was = NULL;
    for (int i = 0; out && of && i < d->ni; i++) {
        const struct item *it = &d->it[i];
        if (it->type != IT_TEXT || it->off < 0)
            continue;
        if (was) {
            bool same = it->y < was->y + was->h - 2 && it->y + it->h > was->y + 2 && it->x >= was->x;
            if (!same || it->x - (was->x + was->w) > 1) {
                of[n] = i;
                out[n++] = ' ';
            }
        }
        for (const char *p = d->pool + it->off; *p; p++) {
            of[n] = i;
            out[n++] = *p;
        }
        was = it;
    }
    if (!out || !of || !n) {
        free(out);
        free(of);
        return NULL;
    }
    out[n] = 0;
    *item = of;
    return out;
}

bool hv_item_span(const struct hv_doc *d, int i, int *y, int *h)
{
    if (i < 0 || i >= d->ni)
        return false;
    *y = (int)d->it[i].y;
    *h = (int)d->it[i].h;
    return true;
}

void hv_select(struct hv_doc *d, int a, int b)
{
    if (b < 0 || a < 0) {
        d->sel0 = 0;
        d->sel1 = -1;
        return;
    }
    d->sel0 = a < b ? a : b;
    d->sel1 = a < b ? b : a;
}

char *hv_selection(const struct hv_doc *d)
{
    char *out = NULL;
    size_t n = 0;
    FILE *f = d->sel1 >= d->sel0 ? open_memstream(&out, &n) : NULL;
    if (!f)
        return NULL;
    const struct item *was = NULL;
    for (int i = d->sel0; i <= d->sel1 && i < d->ni; i++) {
        const struct item *it = &d->it[i];
        if (it->type != IT_TEXT || it->off < 0)
            continue;
        if (was) {
            bool same = it->y < was->y + was->h - 2 && it->y + it->h > was->y + 2 && it->x >= was->x;
            if (!same)
                fputs(it->y - (was->y + was->h) > was->h * 0.6f ? "\n\n" : "\n", f);
            else if (it->x - (was->x + was->w) > 1)
                fputc(' ', f);
        }
        fputs(d->pool + it->off, f);
        was = it;
    }
    if (fclose(f) != 0 || !n) {
        free(out);
        return NULL;
    }
    return out;
}

void hv_dump(const struct hv_doc *d, FILE *f, int max)
{
    int n = 0, last = -2;
    for (int i = 0; i < d->ni && n < max; i++) {
        const struct item *it = &d->it[i];
        const char *s = it->off >= 0 ? d->pool + it->off : "";
        if (it->type == IT_TEXT || it->type == IT_IMG || it->type == IT_PLACE) {
            fprintf(f, "%s %d %d %d %d |%s|\n", it->type == IT_TEXT ? "hword" : it->type == IT_IMG ? "himg" : "hbox", (int)it->x, (int)it->y, (int)it->w, (int)it->h, s);
            n++;
        }
        if (it->link >= 0 && it->link < d->nurl && it->link != last) {
            last = it->link;
            fprintf(f, "hlink %d %d %d %d %s\n", (int)it->x, (int)it->y, (int)it->w, (int)it->h, d->url[it->link]);
        }
    }
}

/* ================================================================ checks ================================================================ */

static const struct item *find_word(const struct hv_doc *d, const char *w)
{
    for (int i = 0; i < d->ni; i++)
        if (d->it[i].type == IT_TEXT && d->it[i].off >= 0 && !strcmp(d->pool + d->it[i].off, w))
            return &d->it[i];
    return NULL;
}

int hv_selftest(void)
{
    int bad = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            printf("htmlview: check failed, line %d: %s\n", __LINE__, #c);      \
            bad = 1;                                                            \
        }                                                                       \
    } while (0)
    static const char PAGE[] =
        "<!DOCTYPE html><html><head><title>no</title><style>/*x*/ .red{color:#f00} @media (max-width:5px){p{display:none}} #big{font-size:32px}</style></head><body>"
        "<div style='display:none'>secret</div><h1>Head</h1><p class=\"x red\">alpha &amp; <b>beta</b> <a href=\"https://e.example/a?b=1&amp;c=2\">link</a></p>"
        "<p id=big>huge</p><script>var no = '<p>';</script>"
        "<table width=600 cellpadding=0 cellspacing=0><tr><td width=50% bgcolor=#00ff00>left</td><td valign=top>right</td></tr></table>"
        "<ol><li>one<li>two</ol><img src=\"https://e.example/p.png\" width=40 height=20 alt=pic><img src=\"https://t.example/dot\" width=1 height=1>"
        "<img src=\"cid:x@y\"><ul><li>\n<p>para</p></li></ul>";
    struct hv_doc *d = hv_parse(PAGE, sizeof(PAGE) - 1);
    CHECK(d != NULL);
    if (d) {
        hv_layout(d, 400, 1.0, NULL, NULL);
        CHECK(hv_height(d) > 100);
        CHECK(!find_word(d, "secret") && !find_word(d, "no") && !find_word(d, "var"));
        CHECK(find_word(d, "Head") && find_word(d, "&") && find_word(d, "beta"));
        const struct item *a = find_word(d, "alpha"), *h = find_word(d, "huge"), *l = find_word(d, "left"), *r = find_word(d, "right"), *ln = find_word(d, "link");
        CHECK(a && a->rgb == 0xff0000);
        CHECK(h && h->size == 32);
        CHECK(l && r && r->x > l->x + 150);             /* two columns, the table no wider than the page */
        CHECK(l && r && r->x + r->w <= 400);
        CHECK(ln && ln->link >= 0 && !strcmp(hv_link_at(d, (int)ln->x + 1, (int)ln->y + 2), "https://e.example/a?b=1&c=2"));
        CHECK(find_word(d, "1.") && find_word(d, "2."));
        const struct item *para = find_word(d, "para"), *dot = NULL;
        for (int i = 0; i < d->ni; i++)
            if (d->it[i].type == IT_TEXT && !strcmp(d->pool + d->it[i].off, "\xe2\x80\xa2"))
                dot = &d->it[i];
        CHECK(para && dot && dot->y + dot->h == para->y + para->h);      /* the mark is on the paragraph's line */
        CHECK(hv_nremote(d) == 1 && !strcmp(hv_remote(d, 0), "https://e.example/p.png"));
        uint32_t *px = malloc(400 * 300 * 4);
        if (px) {
            hv_paint(d, px, 400, 300, 0);
            CHECK(px[0] == 0xffffffffu);
            hv_paint(d, px, 400, 300, hv_height(d) - 10);
            free(px);
        }
        int first = hv_text_at(d, 0, 0);                /* marking: all of it, then nothing */
        CHECK(first >= 0);
        hv_select(d, d->ni - 1, 0);
        char *all = hv_selection(d);
        CHECK(all && strstr(all, "Head") && strchr(all, '\n'));
        free(all);
        hv_select(d, 0, -1);
        CHECK(!hv_selection(d));
        hv_layout(d, 60, 2.0, NULL, NULL);              /* a narrow column: everything is still inside, or cut */
        CHECK(hv_height(d) > 100);
        hv_free(d);
    }
    /* damaged copies must not crash */
    unsigned seed = 7;
    for (int round = 0; round < 600; round++) {
        size_t n = sizeof(PAGE) - 1;
        char *m = malloc(n * 2);
        if (!m)
            break;
        memcpy(m, PAGE, n);
        for (int k = 0; k < 1 + round % 12; k++) {
            seed = seed * 1103515245u + 12345u;
            size_t at = (seed >> 8) % n;
            static const char J[] = "<>\"'=/&;{}:. \xc3\xff\0#!-";
            if (round % 3 == 0 && n * 2 > n + 40) {
                size_t from = (seed >> 4) % (sizeof(PAGE) - 41);
                memmove(m + at + 40, m + at, n - at);
                memcpy(m + at, PAGE + from, 40);
                n += 40;
                if (n >= sizeof(PAGE) * 2 - 90)
                    break;
            } else {
                m[at] = J[(seed >> 16) % (sizeof(J) - 1)];
            }
        }
        if (round % 7 == 0)
            n = (seed >> 3) % n;
        struct hv_doc *x = hv_parse(m, n);
        if (x) {
            uint32_t px[64 * 64];
            hv_layout(x, round % 2 ? 300 : 41, round % 5 ? 1.0 : 1.5, NULL, NULL);
            hv_paint(x, px, 64, 64, round % 90);
            hv_link_at(x, 10, 10);
            hv_free(x);
        }
        free(m);
    }
#undef CHECK
    printf("htmlview selftest %s\n", bad ? "FAILED" : "ok");
    return bad;
}
