/* vectext.c - see vectext.h */
#include "vectext.h"

#include <dirent.h>
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "fontread.h"
#include "ttf.h"

#define LINE_HEIGHT 1.2

struct family {
    char name[64];
    char *file[4];                  /* regular, bold, italic, bold italic */
    struct lm_ttf *ft[4];
};

static struct family *g_fam;
static int g_n, g_cap;
static bool g_scanned;

static void add_file(const char *path, const struct font_info *fi)
{
    int slot = (strstr(fi->style, "Bold") ? 1 : 0) + (strstr(fi->style, "Italic") || strstr(fi->style, "Oblique") ? 2 : 0);
    /* only the four plain styles: a "Condensed" or "Light" one would pass for the regular */
    static const char *const plain[] = { "", "Regular", "Book", "Roman", "Normal", "Bold", "Italic", "Oblique", "Bold Italic", "Bold Oblique" };
    size_t k = 0;
    while (k < sizeof(plain) / sizeof(plain[0]) && strcasecmp(fi->style, plain[k]))
        k++;
    if (k == sizeof(plain) / sizeof(plain[0]) || !fi->family[0])
        return;
    int at = 0;
    while (at < g_n && strncasecmp(g_fam[at].name, fi->family, sizeof(g_fam[at].name) - 1))
        at++;
    if (at == g_n) {
        if (g_n == g_cap) {
            struct family *g = g_n < 2000 ? realloc(g_fam, (size_t)(g_cap + 64) * sizeof(*g)) : NULL;
            if (!g)
                return;
            g_fam = g;
            g_cap += 64;
        }
        memset(&g_fam[g_n], 0, sizeof(g_fam[g_n]));
        snprintf(g_fam[g_n].name, sizeof(g_fam[g_n].name), "%.63s", fi->family);
        g_n++;
    }
    if (!g_fam[at].file[slot])
        g_fam[at].file[slot] = strdup(path);
}

/* A font for text has every letter and digit (symbol fonts do not). */
static bool for_text(const char *path)
{
    struct lm_ttf *t = lm_ttf_open(path, NULL);
    bool ok = t != NULL;
    for (const char *c = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"; ok && *c; c++)
        ok = lm_ttf_glyph(t, (unsigned char)*c) != 0;
    lm_ttf_close(t);
    return ok;
}

static void scan(const char *dir, int depth, int *budget)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while (*budget > 0 && (e = readdir(d))) {
        if (e->d_name[0] == '.')
            continue;
        char path[PATH_MAX];
        struct stat st;
        if ((size_t)snprintf(path, sizeof(path), "%s/%s", dir, e->d_name) >= sizeof(path) || stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
            if (depth < 5)
                scan(path, depth + 1, budget);
            continue;
        }
        const char *dot = strrchr(e->d_name, '.');
        if (!dot || strcasecmp(dot, ".ttf") || st.st_size > (24 << 20))
            continue;
        (*budget)--;
        struct font_info fi;
        char err[120];
        if (font_read_names(path, &fi, err, sizeof(err)) == 0) {
            if (!fi.cff && !fi.woff && for_text(path))
                add_file(path, &fi);
            font_free(&fi);
        }
    }
    closedir(d);
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(((const struct family *)a)->name, ((const struct family *)b)->name);
}

int vt_families(void)
{
    if (g_scanned)
        return g_n;
    g_scanned = true;
    const char *env = getenv("MELLAGUI_FONT_DIRS"), *home = getenv("HOME");
    char list[2048];
    if (env && *env)
        snprintf(list, sizeof(list), "%s", env);
    else
        snprintf(list, sizeof(list), "/usr/share/fonts:/usr/local/share/fonts:%s/.local/share/fonts:%s/.fonts", home ? home : "", home ? home : "");
    int budget = 4000;
    for (char *save = NULL, *dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save))
        scan(dir, 0, &budget);
    /* a family needs one face to draw with */
    qsort(g_fam, (size_t)g_n, sizeof(g_fam[0]), by_name);
    return g_n;
}

const char *vt_family(int i) { return i >= 0 && i < vt_families() ? g_fam[i].name : ""; }

int vt_find(const char *name)
{
    for (int i = 0; i < vt_families(); i++)
        if (!strcasecmp(g_fam[i].name, name))
            return i;
    return -1;
}

int vt_default(void)
{
    int i = vt_find("DejaVu Sans");
    return i >= 0 ? i : vt_families() ? 0 : -1;
}

/* The face for a text, and what is still to be slanted by hand. */
static struct lm_ttf *face(const struct vd_text *t, double *slant)
{
    int i = vt_find(t->family);
    if (i < 0)
        i = vt_default();
    if (i < 0)
        return NULL;
    struct family *f = &g_fam[i];
    int want = (t->bold ? 1 : 0) + (t->italic ? 2 : 0);
    const int order[4][4] = { { 0, 1, 2, 3 }, { 1, 0, 3, 2 }, { 2, 0, 3, 1 }, { 3, 1, 2, 0 } };
    for (int k = 0; k < 4; k++) {
        int s = order[want][k];
        if (!f->file[s])
            continue;
        if (!f->ft[s])
            f->ft[s] = lm_ttf_open(f->file[s], NULL);
        if (f->ft[s]) {
            *slant = t->italic && !(s & 2) ? 0.2 : 0;
            return f->ft[s];
        }
    }
    return NULL;
}

static uint32_t next_cp(const char *s, size_t *i)
{
    unsigned char c = (unsigned char)s[(*i)++];
    if (c < 0x80)
        return c;
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
    uint32_t cp = c & (0x3f >> more);
    for (int k = 0; k < more && ((unsigned char)s[*i] & 0xc0) == 0x80; k++)
        cp = cp << 6 | ((unsigned char)s[(*i)++] & 0x3f);
    return more ? cp : '?';
}

/* The width of the line that starts at `from`, up to `to` or its end. */
static double line_width(struct lm_ttf *f, const char *s, size_t from, size_t to, double k)
{
    double w = 0;
    for (size_t i = from; i < to && s[i] && s[i] != '\n';)
        w += lm_ttf_advance(f, lm_ttf_glyph(f, next_cp(s, &i))) * k;
    return w;
}

static double line_start(struct lm_ttf *f, const struct vd_text *t, size_t from, double k)
{
    return t->align ? -line_width(f, t->s, from, SIZE_MAX, k) * (t->align == 1 ? 0.5 : 1) : 0;
}

struct pen {
    struct vd_obj *o;
    struct vd_sub *sub;
    double x, y, k, slant;              /* the letter's origin, pixels per font unit */
    bool failed;
};

static struct vd_pt place(const struct pen *p, double x, double y)
{
    return (struct vd_pt){ p->x + (x + y * p->slant) * p->k, p->y - y * p->k };
}

static void end_contour(struct pen *p)
{
    struct vd_sub *s = p->sub;
    if (s && s->n > 1) {                /* the last node on top of the first is the same node */
        struct vd_node *a = &s->node[0], *b = &s->node[s->n - 1];
        if (hypot(a->p.x - b->p.x, a->p.y - b->p.y) < 1e-6) {
            a->in = b->in;
            s->n--;
        }
    }
    p->sub = NULL;
}

static void to_move(void *arg, double x, double y)
{
    struct pen *p = arg;
    end_contour(p);
    struct vd_pt at = place(p, x, y);
    p->sub = vd_sub_add(p->o);
    if (!p->sub || !vd_node_add(p->sub, at.x, at.y))
        p->failed = true;
    else
        p->sub->closed = true;
}

static void to_line(void *arg, double x, double y)
{
    struct pen *p = arg;
    struct vd_pt at = place(p, x, y);
    if (p->sub && !vd_node_add(p->sub, at.x, at.y))
        p->failed = true;
}

static void to_quad(void *arg, double cx, double cy, double x, double y)
{
    struct pen *p = arg;
    if (!p->sub || !p->sub->n)
        return;
    struct vd_pt c = place(p, cx, cy), at = place(p, x, y), from = p->sub->node[p->sub->n - 1].p;
    p->sub->node[p->sub->n - 1].out = (struct vd_pt){ from.x + (c.x - from.x) * 2 / 3, from.y + (c.y - from.y) * 2 / 3 };
    if (!vd_node_add(p->sub, at.x, at.y)) {
        p->failed = true;
        return;
    }
    p->sub->node[p->sub->n - 1].in = (struct vd_pt){ at.x + (c.x - at.x) * 2 / 3, at.y + (c.y - at.y) * 2 / 3 };
}

bool vt_build(struct vd_obj *o)
{
    const struct vd_text *t = o->text;
    double slant = 0;
    struct lm_ttf *f = t ? face(t, &slant) : NULL;
    if (!f)
        return false;
    vd_clear_path(o);
    struct pen p = { .o = o, .k = t->size / lm_ttf_units(f), .slant = slant };
    const struct lm_ttf_path to = { to_move, to_line, to_quad, &p };
    size_t i = 0;
    for (int line = 0; !p.failed; line++) {
        p.x = line_start(f, t, i, p.k);
        p.y = line * t->size * LINE_HEIGHT;
        while (t->s[i] && t->s[i] != '\n' && !p.failed) {
            int g = lm_ttf_glyph(f, next_cp(t->s, &i));
            lm_ttf_outline(f, g, &to);
            end_contour(&p);
            p.x += lm_ttf_advance(f, g) * p.k;
        }
        if (!t->s[i])
            break;
        i++;
    }
    struct vd_text *keep = o->text;
    o->text = NULL;                     /* (the outlines go to the page; `m` stays as it is) */
    vd_transform(o, keep->m);
    o->text = keep;
    return !p.failed;
}

static struct vd_pt apply(const struct vd_mat *m, double x, double y)
{
    return (struct vd_pt){ m->a * x + m->c * y + m->e, m->b * x + m->d * y + m->f };
}

bool vt_caret(const struct vd_text *t, size_t at, struct vd_pt *top, struct vd_pt *bottom)
{
    double slant;
    struct lm_ttf *f = face(t, &slant);
    if (!f)
        return false;
    double k = t->size / lm_ttf_units(f);
    size_t from = 0;
    int line = 0;
    for (size_t i = 0; i < at && t->s[i]; i++)
        if (t->s[i] == '\n') {
            from = i + 1;
            line++;
        }
    double x = line_start(f, t, from, k) + line_width(f, t->s, from, at, k), y = line * t->size * LINE_HEIGHT;
    *top = apply(&t->m, x, y - lm_ttf_ascent(f) * k);
    *bottom = apply(&t->m, x, y - lm_ttf_descent(f) * k);
    return true;
}

size_t vt_index_at(const struct vd_text *t, double x, double y)
{
    double best = 1e300;
    size_t found = 0;
    for (size_t i = 0;; next_cp(t->s, &i)) {
        struct vd_pt a, b;
        if (!vt_caret(t, i, &a, &b))
            break;
        double dx = x - (a.x + b.x) / 2, dy = y - (a.y + b.y) / 2;
        double d = dx * dx + 4 * dy * dy;               /* the line first */
        if (d < best) {
            best = d;
            found = i;
        }
        if (!t->s[i])
            break;
    }
    return found;
}
