/*
 * mailedit.c - the writing box with looks (mailedit.h).
 */
#include "mailedit.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>

#include "font.h"
#include "img.h"
#include "jpegenc.h"
#include "keymap.h"
#include "mailface.h"
#include "mailhtml.h"
#include "mailmsg.h"
#include "util.h"
#include "wlclip.h"
#include "wltext.h"
#include "wlwin.h"

#define ME_MAX 200000
#define ME_UNDO 100
#define ME_UNDO_ELEMS (3 << 20)
#define OBJ 0xfffcu
#define BASE_PX 16.0
#define BODY_PX 16
#define HEAD_PX 22
#define PAD 8
#define INDENT 26
#define SHOW_MAX 600
#define PHOTO_SIDE 1600                 /* a larger photo is made this big before it goes */

/* A paragraph's byte: what it is and how it is set. */
#define PK(p) ((p) & 15)
#define PA(p) ((p) >> 4)

/* The looks of what is typed, in one number. */
#define LOOK(st, col, size, face) ((st) | (col) << 8 | (size) << 16 | (face) << 24)
#define LOOK_FACE(l) ((uint8_t)(((l) >> 24) & 3))
#define CELL_LINES 40
#define LOOK_ST(l) ((uint8_t)((l) & 255))
#define LOOK_COL(l) ((uint8_t)(((l) >> 8) & 255))
#define LOOK_SIZE(l) ((uint8_t)(((l) >> 16) & 255))

static const uint32_t PALETTE[ME_NCOLORS] = { 0x1a1a1a, 0xc0392b, 0xd35400, 0x1e8449, 0x2471a3, 0x8e44ad, 0x16808c, 0x7f8c8d };
static const int SIZE_HTML[4] = { 14, 12, 18, 24 };                     /* normal, small, large, huge */
static const int SIZE_ORDER[4] = { 1, 0, 2, 3 };                        /* from small to huge */
static const char *const FAMILY[3] = { "", "Georgia, 'Times New Roman', serif", "'Courier New', monospace" };

uint32_t me_color_rgb(int color) { return color >= 0 && color < ME_NCOLORS ? PALETTE[color] : PALETTE[0]; }

struct me_line {
    int first, len;                     /* elements (without the '\n') */
    int y, h, x0;                       /* physical pixels */
    int number;                         /* of a numbered paragraph's first line, else 0 */
    uint8_t para;
    bool start;                         /* the paragraph's first line */
    double px;                          /* the largest text on it */
};

struct me_snap {
    struct me_elem *v;
    int n, cur, anchor;
    uint8_t last_para;
};

/* ---- a growing string ---- */

struct str {
    char *p;
    size_t n, cap;
    bool bad;
};

static void put(struct str *s, const char *t, size_t n)
{
    if (s->n + n + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 1024;
        while (nc < s->n + n + 1)
            nc *= 2;
        char *np = realloc(s->p, nc);
        if (!np) {
            s->bad = true;
            return;
        }
        s->p = np;
        s->cap = nc;
    }
    memcpy(s->p + s->n, t, n);
    s->n += n;
    s->p[s->n] = 0;
}

static void puts_(struct str *s, const char *t) { put(s, t, strlen(t)); }

static int utf8_put(uint32_t cp, char *o)
{
    if (cp < 0x80) {
        o[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        o[0] = (char)(0xc0 | cp >> 6);
        o[1] = (char)(0x80 | (cp & 63));
        return 2;
    }
    if (cp < 0x10000) {
        o[0] = (char)(0xe0 | cp >> 12);
        o[1] = (char)(0x80 | ((cp >> 6) & 63));
        o[2] = (char)(0x80 | (cp & 63));
        return 3;
    }
    o[0] = (char)(0xf0 | cp >> 18);
    o[1] = (char)(0x80 | ((cp >> 12) & 63));
    o[2] = (char)(0x80 | ((cp >> 6) & 63));
    o[3] = (char)(0x80 | (cp & 63));
    return 4;
}

static char *take(struct str *s)
{
    if (s->bad) {
        free(s->p);
        return NULL;
    }
    return s->p ? s->p : strdup("");
}

/* ---- the document ---- */

void me_init(struct mailedit *e)
{
    memset(e, 0, sizeof(*e));
    e->pending = -1;
    e->want_x = -1;
    e->tc_at = -1;
}

static void snaps_free(struct me_snap *s, int *n)
{
    for (int i = 0; i < *n; i++)
        free(s[i].v);
    *n = 0;
}

void me_free(struct mailedit *e)
{
    snaps_free(e->undo, &e->nundo);
    snaps_free(e->redo, &e->nredo);
    free(e->undo);
    free(e->redo);
    for (int i = 0; i < e->nlink; i++)
        free(e->link[i]);
    free(e->link);
    for (int i = 0; i < e->nimg; i++) {
        free(e->img[i].data);
        free(e->img[i].px);
    }
    for (int i = 0; i < e->ntab; i++) {
        free(e->tab[i].cell);
        free(e->tab[i].fmt);
    }
    free(e->tab);
    free(e->v);
    free(e->clip);
    free(e->clip_text);
    free(e->ln);
    free(e->xs);
    free(e->wd);
    free(e->buf);
    me_init(e);
}

static bool room(struct mailedit *e, int more)
{
    if (e->n + more > ME_MAX)
        return false;
    if (e->n + more <= e->cap)
        return true;
    int nc = e->cap ? e->cap : 256;
    while (nc < e->n + more)
        nc *= 2;
    struct me_elem *nv = realloc(e->v, (size_t)nc * sizeof(*nv));
    if (!nv)
        return false;
    e->v = nv;
    e->cap = nc;
    return true;
}

/* The '\n' that ends the paragraph `i` is in, or n. */
static int para_end(const struct mailedit *e, int i)
{
    while (i < e->n && e->v[i].cp != '\n')
        i++;
    return i;
}

static int para_start(const struct mailedit *e, int i)
{
    while (i > 0 && e->v[i - 1].cp != '\n')
        i--;
    return i;
}

static uint8_t para_of(const struct mailedit *e, int i)
{
    int j = para_end(e, i);
    return j < e->n ? e->v[j].para : e->last_para;
}

static void set_para(struct mailedit *e, int i, uint8_t p)
{
    int j = para_end(e, i);
    if (j < e->n)
        e->v[j].para = p;
    else
        e->last_para = p;
}

/* ---- undo ---- */

static struct me_snap snap(const struct mailedit *e)
{
    struct me_snap s = { NULL, e->n, e->cur, e->anchor, e->last_para };
    s.v = malloc((size_t)(e->n ? e->n : 1) * sizeof(*s.v));
    if (s.v && e->n)
        memcpy(s.v, e->v, (size_t)e->n * sizeof(*s.v));
    return s;
}

static void push(struct me_snap **stack, int *n, struct me_snap s)
{
    if (!s.v)
        return;
    if (!*stack) {
        *stack = calloc(ME_UNDO, sizeof(**stack));
        if (!*stack) {
            free(s.v);
            return;
        }
    }
    size_t total = (size_t)s.n;
    for (int i = 0; i < *n; i++)
        total += (size_t)(*stack)[i].n;
    while (*n && (*n == ME_UNDO || total > ME_UNDO_ELEMS)) {
        total -= (size_t)(*stack)[0].n;
        free((*stack)[0].v);
        memmove(*stack, *stack + 1, (size_t)(--*n) * sizeof(**stack));
    }
    (*stack)[(*n)++] = s;
}

/* Before a change. Typing goes into one step until something else happens. */
static void will_change(struct mailedit *e, bool typing)
{
    if (!(typing && e->typing))
        push(&e->undo, &e->nundo, snap(e));
    e->typing = typing;
    snaps_free(e->redo, &e->nredo);
    e->lw = 0;
    e->want_x = -1;
}

static void restore(struct mailedit *e, struct me_snap *from, int *nfrom, struct me_snap **to, int *nto)
{
    if (!*nfrom)
        return;
    struct me_snap s = from[--*nfrom];
    push(to, nto, snap(e));
    e->n = 0;
    if (room(e, s.n)) {
        if (s.n)
            memcpy(e->v, s.v, (size_t)s.n * sizeof(*s.v));
        e->n = s.n;
        e->cur = s.cur;
        e->anchor = s.anchor;
        e->last_para = s.last_para;
    } else {
        e->cur = e->anchor = 0;
    }
    free(s.v);
    e->tc_at = -1;
    e->typing = false;
    e->pending = -1;
    e->lw = 0;
}

void me_undo(struct mailedit *e) { restore(e, e->undo, &e->nundo, &e->redo, &e->nredo); }
void me_redo(struct mailedit *e) { restore(e, e->redo, &e->nredo, &e->undo, &e->nundo); }

/* ---- changing ---- */

static int sel_a(const struct mailedit *e) { return LM_MIN(e->cur, e->anchor); }
static int sel_b(const struct mailedit *e) { return LM_MAX(e->cur, e->anchor); }

static void cut_range(struct mailedit *e, int a, int b)
{
    if (b <= a)
        return;
    uint8_t p = para_of(e, a);
    bool at_start = a == 0 || e->v[a - 1].cp == '\n', lines = false;
    for (int i = a; i < b; i++)
        lines |= e->v[i].cp == '\n';
    memmove(e->v + a, e->v + b, (size_t)(e->n - b) * sizeof(*e->v));
    e->n -= b - a;
    e->cur = e->anchor = a;
    if (lines && !at_start)                                             /* joined: the first part says what the paragraph is */
        set_para(e, a, p);
}

static bool put_elems(struct mailedit *e, const struct me_elem *v, int n)
{
    if (n <= 0 || !room(e, n))
        return false;
    memmove(e->v + e->cur + n, e->v + e->cur, (size_t)(e->n - e->cur) * sizeof(*e->v));
    memcpy(e->v + e->cur, v, (size_t)n * sizeof(*e->v));
    e->n += n;
    e->cur += n;
    e->anchor = e->cur;
    return true;
}

static int look_of(const struct me_elem *el) { return LOOK(el->st, el->col, el->size, el->face & 3); }

int me_style_now(const struct mailedit *e)
{
    if (e->cur != e->anchor) {
        int st = 7, col = -1, size = -1, face = -1;             /* what all of the selection has */
        for (int i = sel_a(e); i < sel_b(e); i++) {
            const struct me_elem *el = &e->v[i];
            if (el->cp == '\n' || el->cp == OBJ)
                continue;
            st &= el->st;
            col = col < 0 || col == el->col ? el->col : 0;
            size = size < 0 || size == el->size ? el->size : 0;
            face = face < 0 || face == el->face ? el->face : 0;
        }
        return LOOK(st, col < 0 ? 0 : col, size < 0 ? 0 : size, face < 0 ? 0 : face);
    }
    if (e->pending >= 0)
        return e->pending;
    if (e->cur > 0 && e->v[e->cur - 1].cp != '\n')
        return look_of(&e->v[e->cur - 1]);
    return e->cur < e->n ? look_of(&e->v[e->cur]) : e->cur > 0 ? look_of(&e->v[e->cur - 1]) : 0;
}

int me_color_now(const struct mailedit *e) { return LOOK_COL(me_style_now(e)); }

/* The link that typing at the caret goes into: only inside one, not after its end. */
static uint16_t link_at_caret(const struct mailedit *e)
{
    return e->cur > 0 && e->cur < e->n && e->v[e->cur - 1].link == e->v[e->cur].link ? e->v[e->cur].link : 0;
}

int me_para_now(const struct mailedit *e) { return PK(para_of(e, sel_a(e))); }
int me_align_now(const struct mailedit *e) { return PA(para_of(e, sel_a(e))); }

const char *me_link_now(const struct mailedit *e)
{
    int i = sel_a(e);
    uint16_t l = 0;
    if (i < e->n && e->v[i].link)
        l = e->v[i].link;
    else if (i > 0)
        l = e->v[i - 1].link;
    return l && l <= e->nlink ? e->link[l - 1] : "";
}

static void new_line(struct mailedit *e)
{
    uint8_t p = para_of(e, e->cur);
    int k = PK(p);
    bool empty = (e->cur == 0 || e->v[e->cur - 1].cp == '\n') && (e->cur == e->n || e->v[e->cur].cp == '\n');
    if (empty && (k == ME_P_BULLET || k == ME_P_NUMBER || k == ME_P_QUOTE)) {   /* Enter on an empty item leaves the list */
        set_para(e, e->cur, (uint8_t)(p & 0xf0));
        return;
    }
    bool at_end = e->cur == e->n || e->v[e->cur].cp == '\n';
    int l = me_style_now(e);
    struct me_elem nl = { '\n', LOOK_ST(l), p, 0, 0, LOOK_COL(l), LOOK_SIZE(l), LOOK_FACE(l), 0 };
    if (put_elems(e, &nl, 1) && at_end && k == ME_P_HEADING)
        set_para(e, e->cur, (uint8_t)(p & 0xf0));
}

/* Plain text at the caret (the selection is gone already). */
static void put_text(struct mailedit *e, const char *s, size_t n, int look, uint16_t link)
{
    for (size_t i = 0; i < n;) {
        int used;
        uint32_t cp = lm_utf8_decode(s + i, (int)(n - i), &used);
        i += used > 0 ? (size_t)used : 1;
        if (cp == '\r' || (cp < 0x20 && cp != '\n' && cp != '\t') || cp == 0x7f || cp == OBJ)
            continue;
        struct me_elem el = { cp, LOOK_ST(look), cp == '\n' ? para_of(e, e->cur) : 0, cp == '\n' ? 0 : link, 0, LOOK_COL(look), LOOK_SIZE(look), LOOK_FACE(look), 0 };
        if (!put_elems(e, &el, 1))
            break;
    }
}

static void will_change(struct mailedit *e, bool typing);

void me_append_text(struct mailedit *e, const char *utf8)
{
    will_change(e, false);
    e->tc_at = -1;
    e->cur = e->anchor = e->n;
    put_text(e, utf8, strlen(utf8), 0, 0);
    e->cur = e->anchor = 0;
    e->top = 0;
}

void me_set_text(struct mailedit *e, const char *utf8)
{
    e->n = e->cur = e->anchor = 0;
    e->tc_at = -1;
    e->last_para = ME_P_TEXT;
    put_text(e, utf8, strlen(utf8), 0, 0);
    e->cur = e->anchor = 0;
    snaps_free(e->undo, &e->nundo);
    snaps_free(e->redo, &e->nredo);
    e->pending = -1;
    e->typing = false;
    e->lw = 0;
    e->top = 0;
}

void me_style(struct mailedit *e, int bit)
{
    if (e->cur == e->anchor) {
        e->pending = me_style_now(e) ^ bit;
        e->typing = false;
        return;
    }
    bool on = !(me_style_now(e) & bit);
    will_change(e, false);
    for (int i = sel_a(e); i < sel_b(e); i++)
        e->v[i].st = (uint8_t)(on ? e->v[i].st | bit : e->v[i].st & ~bit);
}

void me_color(struct mailedit *e, int color)
{
    if (color < 0 || color >= ME_NCOLORS)
        return;
    if (e->cur == e->anchor) {
        int l = me_style_now(e);
        e->pending = LOOK(LOOK_ST(l), color, LOOK_SIZE(l), LOOK_FACE(l));
        e->typing = false;
        return;
    }
    will_change(e, false);
    for (int i = sel_a(e); i < sel_b(e); i++)
        e->v[i].col = (uint8_t)color;
}

/* One step smaller or larger. */
static uint8_t size_step(uint8_t size, int by)
{
    int at = 1;
    for (int i = 0; i < 4; i++)
        if (SIZE_ORDER[i] == size)
            at = i;
    return (uint8_t)SIZE_ORDER[LM_CLAMP(at + by, 0, 3)];
}

void me_text_size(struct mailedit *e, int by)
{
    if (e->cur == e->anchor) {
        int l = me_style_now(e);
        e->pending = LOOK(LOOK_ST(l), LOOK_COL(l), size_step(LOOK_SIZE(l), by), LOOK_FACE(l));
        e->typing = false;
        return;
    }
    will_change(e, false);
    for (int i = sel_a(e); i < sel_b(e); i++)
        e->v[i].size = size_step(e->v[i].size, by);
}

int me_font_now(const struct mailedit *e) { return LOOK_FACE(me_style_now(e)); }

void me_font(struct mailedit *e)
{
    int face = (me_font_now(e) + 1) % 3;
    if (e->cur == e->anchor) {
        int l = me_style_now(e);
        e->pending = LOOK(LOOK_ST(l), LOOK_COL(l), LOOK_SIZE(l), face);
        e->typing = false;
        return;
    }
    will_change(e, false);
    for (int i = sel_a(e); i < sel_b(e); i++)
        e->v[i].face = (uint8_t)face;
}

/* A new state of a table: `from`'s cells laid into rows x cols. 1-based, 0 = no room. */
static int new_table(struct mailedit *e, const struct me_table *from, int rows, int cols, int skip_r, int skip_c, int gap_r, int gap_c)
{
    if (e->ntab >= 60000 || rows < 1 || cols < 1 || rows > ME_ROWS || cols > ME_COLS)
        return 0;
    struct me_table t = { rows, cols, calloc((size_t)(rows * cols), ME_CELL), calloc((size_t)(rows * cols), 1) };
    if (!t.cell || !t.fmt) {
        free(t.cell);
        free(t.fmt);
        return 0;
    }
    for (int r = 0; from && r < from->rows; r++)
        for (int c = 0; c < from->cols; c++) {
            if (r == skip_r || c == skip_c)
                continue;
            int nr = r - (skip_r >= 0 && r > skip_r) + (gap_r >= 0 && r >= gap_r), nc = c - (skip_c >= 0 && c > skip_c) + (gap_c >= 0 && c >= gap_c);
            if (nr < rows && nc < cols) {
                memcpy(t.cell[nr * cols + nc], from->cell[r * from->cols + c], ME_CELL);
                t.fmt[nr * cols + nc] = from->fmt[r * from->cols + c];
            }
        }
    if (e->ntab == e->tabcap) {                                 /* (after the copying: `from` may be in the array) */
        int nc = e->tabcap ? e->tabcap * 2 : 16;
        struct me_table *nt = realloc(e->tab, (size_t)nc * sizeof(*nt));
        if (!nt) {
            free(t.cell);
            free(t.fmt);
            return 0;
        }
        e->tab = nt;
        e->tabcap = nc;
    }
    e->tab[e->ntab] = t;
    return ++e->ntab;
}

bool me_in_table(const struct mailedit *e) { return e->tc_at >= 0 && e->tc_at < e->n && e->v[e->tc_at].cp == OBJ && e->v[e->tc_at].tab; }

void me_leave_table(struct mailedit *e)
{
    if (me_in_table(e))
        e->cur = e->anchor = e->tc_at + 1;
    e->tc_at = -1;
    e->typing = false;
}

static struct me_table *open_table(const struct mailedit *e) { return &e->tab[e->v[e->tc_at].tab - 1]; }

static const uint32_t SHADE[ME_SHADES] = { 0xfff2a8, 0xc8f0c8, 0xbfdcff, 0xffd0d0, 0xe4e4e4 };

uint32_t me_shade_rgb(int shade) { return shade >= 1 && shade <= ME_SHADES ? SHADE[shade - 1] : 0xffffff; }

unsigned me_cell_now(const struct mailedit *e)
{
    return me_in_table(e) ? open_table(e)->fmt[e->tc_r * open_table(e)->cols + e->tc_c] : 0;
}

/* The looks of the open cell change: a new state of the table, so that undo has the old one. */
void me_cell_format(struct mailedit *e, int what)
{
    if (!me_in_table(e))
        return;
    int at = e->tc_at, r = e->tc_r, c = e->tc_c;
    const struct me_table *t = open_table(e);
    int k = new_table(e, t, t->rows, t->cols, -1, -1, -1, -1);
    if (!k)
        return;
    will_change(e, false);
    e->v[at].tab = (uint16_t)k;
    struct me_table *now = open_table(e);
    memcpy(now->cell[r * now->cols + c], e->tc_buf, ME_CELL);
    uint8_t *f = &now->fmt[r * now->cols + c];
    if (what == ME_CELL_BOLD)
        *f ^= ME_CF_BOLD;
    else if (what == ME_CELL_ITALIC)
        *f ^= ME_CF_ITALIC;
    else if (what == ME_CELL_ALIGN)
        *f = (uint8_t)((*f & ~(3 << 2)) | (((ME_CF_ALIGN(*f) + 1) % 3) << 2));
    else
        *f = (uint8_t)((*f & ~(7 << 4)) | (((ME_CF_SHADE(*f) + 1) % (ME_SHADES + 1)) << 4));
    e->typing = false;
    e->lw = 0;
}

static void open_cell(struct mailedit *e, int at, int r, int c)
{
    e->tc_at = at;
    const struct me_table *t = open_table(e);
    e->tc_r = LM_CLAMP(r, 0, t->rows - 1);
    e->tc_c = LM_CLAMP(c, 0, t->cols - 1);
    snprintf(e->tc_buf, sizeof(e->tc_buf), "%s", t->cell[e->tc_r * t->cols + e->tc_c]);
    wltext_end(e->tc_buf);
    e->cur = e->anchor = at;
    e->typing = false;
    e->pending = -1;
    e->lw = 0;
}

void me_table_change(struct mailedit *e, int drows, int dcols)
{
    if (!me_in_table(e))
        return;
    const struct me_table *t = open_table(e);
    int rows = t->rows + drows, cols = t->cols + dcols;
    if (rows < 1 || cols < 1 || rows > ME_ROWS || cols > ME_COLS)
        return;
    int r = e->tc_r, c = e->tc_c;
    int k = new_table(e, t, rows, cols, drows < 0 ? r : -1, dcols < 0 ? c : -1, drows > 0 ? r + 1 : -1, dcols > 0 ? c + 1 : -1);
    if (!k)
        return;
    will_change(e, false);
    e->v[e->tc_at].tab = (uint16_t)k;
    open_cell(e, e->tc_at, r + (drows > 0), c + (dcols > 0));
}

bool me_insert_table(struct mailedit *e)
{
    me_leave_table(e);
    int k = new_table(e, NULL, 3, 2, -1, -1, -1, -1);
    if (!k || !room(e, 3))
        return false;
    will_change(e, false);
    cut_range(e, sel_a(e), sel_b(e));
    if (e->cur > 0 && e->v[e->cur - 1].cp != '\n') {             /* a table stands on a paragraph of its own */
        struct me_elem nl = { '\n', 0, para_of(e, e->cur), 0, 0, 0, 0, 0, 0 };
        put_elems(e, &nl, 1);
    }
    int at = e->cur;
    struct me_elem el = { OBJ, 0, 0, 0, 0, 0, 0, 0, (uint16_t)k };
    put_elems(e, &el, 1);
    struct me_elem nl = { '\n', 0, ME_P_TEXT, 0, 0, 0, 0, 0, 0 };
    put_elems(e, &nl, 1);
    open_cell(e, at, 0, 0);
    return true;
}

/* A key while a cell is open: true = it was the table's. */
static int table_key(struct mailedit *e, struct wlclip *clip, uint32_t ks, uint32_t mods)
{
    const struct me_table *t = open_table(e);
    int at = e->tc_at, r = e->tc_r, c = e->tc_c;
    bool shift = (mods & LM_MOD_SHIFT) != 0;
    if (ks == LM_KS_Escape) {
        me_leave_table(e);
    } else if (ks == LM_KS_Tab || ks == 0xfe20) {
        int k = r * t->cols + c + (shift || ks == 0xfe20 ? -1 : 1);
        if (k >= t->rows * t->cols) {                           /* past the last cell: a new row */
            me_table_change(e, 1, 0);
            if (e->tc_at == at)
                open_cell(e, at, e->tc_r, 0);
            return ME_CHANGED;
        }
        if (k >= 0)
            open_cell(e, at, k / t->cols, k % t->cols);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Down) {
        if (r + 1 < t->rows)
            open_cell(e, at, r + 1, c);
        else
            me_leave_table(e);
    } else if (ks == LM_KS_Up) {
        if (r > 0)
            open_cell(e, at, r - 1, c);
        else
            me_leave_table(e), e->cur = e->anchor = at;
    } else {
        char before[ME_CELL];
        memcpy(before, e->tc_buf, sizeof(before));
        wltext_edit(clip, e->tc_buf, sizeof(e->tc_buf), ks, mods);
        if (!strcmp(before, e->tc_buf))
            return ME_MOVED;
        if (!e->typing) {                                       /* a new state, then typed into until something else happens */
            int k = new_table(e, open_table(e), t->rows, t->cols, -1, -1, -1, -1);
            if (!k) {
                memcpy(e->tc_buf, before, sizeof(before));
                return ME_NONE;
            }
            will_change(e, true);
            e->v[at].tab = (uint16_t)k;
        }
        struct me_table *now = open_table(e);
        memcpy(now->cell[r * now->cols + c], e->tc_buf, ME_CELL);
        e->lw = 0;
        return ME_CHANGED;
    }
    return ME_MOVED;
}

/* The paragraphs of the selection get the kind `kind` (-1: as they are) and the setting `align` (-1: as they are). */
static void set_paras(struct mailedit *e, int kind, int align)
{
    int a = sel_a(e), b = sel_b(e);
    will_change(e, false);
    for (int i = para_start(e, a);;) {
        uint8_t p = para_of(e, i);
        set_para(e, i, (uint8_t)((kind < 0 ? PK(p) : kind) | (align < 0 ? PA(p) : align) << 4));
        int j = para_end(e, i);
        if (j >= e->n || j + 1 > b || (j + 1 == b && b > a))
            break;
        i = j + 1;
    }
}

void me_para(struct mailedit *e, int para) { set_paras(e, PK(para_of(e, sel_a(e))) == para ? ME_P_TEXT : para, -1); }

void me_align(struct mailedit *e) { set_paras(e, -1, (me_align_now(e) + 1) % 3); }

static uint16_t link_number(struct mailedit *e, const char *url)
{
    for (int i = 0; i < e->nlink; i++)
        if (!strcmp(e->link[i], url))
            return (uint16_t)(i + 1);
    if (e->nlink >= 500)
        return 0;
    char **nl = realloc(e->link, (size_t)(e->nlink + 1) * sizeof(*nl));
    if (!nl)
        return 0;
    e->link = nl;
    if (!(e->link[e->nlink] = strdup(url)))
        return 0;
    return (uint16_t)(++e->nlink);
}

bool me_link(struct mailedit *e, const char *url)
{
    while (*url == ' ')
        url++;
    char full[1100];
    size_t n = strlen(url);
    while (n && url[n - 1] == ' ')
        n--;
    if (n >= 1000)
        return false;
    int a = sel_a(e), b = sel_b(e);
    if (a == b) {                                                       /* the caret in a link: the whole of it */
        uint16_t l = a < e->n && e->v[a].link ? e->v[a].link : a > 0 ? e->v[a - 1].link : 0;
        if (l) {
            while (a > 0 && e->v[a - 1].link == l)
                a--;
            while (b < e->n && e->v[b].link == l)
                b++;
        }
    }
    uint16_t id = 0;
    if (n) {
        char t[1000];
        snprintf(t, sizeof(t), "%.*s", (int)n, url);
        size_t sc = strspn(t, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ+-");     /* "file:", "javascript:" ... are not for a letter */
        if (sc && t[sc] == ':' && !(t[sc + 1] >= '0' && t[sc + 1] <= '9') && strncasecmp(t, "http:", 5) && strncasecmp(t, "https:", 6) && strncasecmp(t, "mailto:", 7))
            return false;
        const char *pre = strstr(t, "://") || !strncasecmp(t, "mailto:", 7) ? "" : strchr(t, '@') && !strchr(t, '/') ? "mailto:" : "https://";
        snprintf(full, sizeof(full), "%s%s", pre, t);
        if (strncasecmp(full, "http://", 7) && strncasecmp(full, "https://", 8) && strncasecmp(full, "mailto:", 7))
            return false;
        if (strpbrk(full, " \"<>\n") || !(id = link_number(e, full)))
            return false;
    }
    if (a == b) {
        if (!id)
            return false;
        will_change(e, false);
        e->cur = e->anchor = a;
        put_text(e, url, n, me_style_now(e), id);
        return true;
    }
    will_change(e, false);
    for (int i = a; i < b; i++)
        if (e->v[i].cp != '\n')
            e->v[i].link = id;
    return true;
}

/* ---- pictures ---- */

static const char *image_type(const uint8_t *d, size_t n)
{
    if (n >= 8 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8))
        return "image/png";
    if (n >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff)
        return "image/jpeg";
    if (n >= 4 && !memcmp(d, "GIF8", 4))
        return "image/gif";
    return n >= 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4) ? "image/webp" : NULL;
}

/* `im` made w x h: each pixel the mean of its square of the source. */
static uint32_t *shrunk(const struct lm_image *im, int w, int h)
{
    uint32_t *out = malloc((size_t)w * (size_t)h * 4);
    if (!out)
        return NULL;
    for (int y = 0; y < h; y++) {
        int y0 = (int)((int64_t)y * im->h / h), y1 = LM_MAX(y0 + 1, (int)((int64_t)(y + 1) * im->h / h));
        for (int x = 0; x < w; x++) {
            int x0 = (int)((int64_t)x * im->w / w), x1 = LM_MAX(x0 + 1, (int)((int64_t)(x + 1) * im->w / w));
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int j = y0; j < y1; j++)
                for (int i = x0; i < x1; i++, n++) {
                    uint32_t q = im->px[(size_t)j * (size_t)im->w + (size_t)i];
                    r += (q >> 16) & 255;
                    g += (q >> 8) & 255;
                    b += q & 255;
                }
            out[(size_t)y * (size_t)w + (size_t)x] = 0xff000000u | (r / n) << 16 | (g / n) << 8 | (b / n);
        }
    }
    return out;
}

/* A new row of the table (the data is taken only when it works): 1-based, 0 = not a picture or no room. */
static int add_image(struct mailedit *e, const char *name, uint8_t *data, size_t len, int show)
{
    const char *type = image_type(data, len);
    struct lm_image im = { 0 };
    char err[80];
    if (!type || e->nimg >= ME_MAX_IMG || !mh_decodable(data, len) || lm_img_decode_alpha(data, len, &im, err, sizeof(err)) != 0)
        return 0;
    bool photo = !strcmp(type, "image/jpeg");                   /* (only those are made smaller: they have no see-through parts) */
    if (im.w < 1 || im.h < 1 || (uint64_t)im.w * (uint64_t)im.h > (photo ? 60u << 20 : 12u << 20)) {
        lm_img_free(&im);
        return 0;
    }
    int side = LM_MAX(im.w, im.h);
    uint8_t *mine = data;                                       /* what the table keeps; the caller's is freed when it is another */
    if (photo && side > PHOTO_SIDE) {
        int w = LM_MAX(1, (int)((int64_t)im.w * PHOTO_SIDE / side)), h = LM_MAX(1, (int)((int64_t)im.h * PHOTO_SIDE / side));
        uint32_t *px = shrunk(&im, w, h);
        size_t nl = 0;
        uint8_t *small = px ? lm_jpeg_encode_xrgb(px, w, h, (size_t)w * 4, 86, &nl) : NULL;
        if (small) {
            free(im.px);
            im.px = px;
            im.w = w;
            im.h = h;
            mine = small;
            len = nl;
        } else {
            free(px);
        }
    }
    me_leave_table(e);                                          /* (a picture does not go into a cell) */
    struct me_img *g = &e->img[e->nimg];
    memset(g, 0, sizeof(*g));
    snprintf(g->name, sizeof(g->name), "%s", name && *name ? name : "picture");
    snprintf(g->type, sizeof(g->type), "%s", type);
    static unsigned serial;
    snprintf(g->cid, sizeof(g->cid), "img%u.%x.%lx@mellagui", ++serial, (unsigned)(len * 2654435761u), (unsigned long)time(NULL));
    if (mine != data)
        free(data);
    g->data = mine;
    g->len = len;
    g->px = im.px;
    g->w = im.w;
    g->h = im.h;
    g->show = show > 0 ? LM_MIN(show, 2000) : LM_MIN(im.w, SHOW_MAX);
    return ++e->nimg;
}

bool me_add_image(struct mailedit *e, const char *name, uint8_t *data, size_t len)
{
    if (!room(e, 1))
        return false;
    int k = add_image(e, name, data, len, 0);
    if (!k)
        return false;
    will_change(e, false);
    cut_range(e, sel_a(e), sel_b(e));
    struct me_elem el = { OBJ, 0, 0, link_at_caret(e), (uint16_t)k, 0, 0, 0, 0 };
    put_elems(e, &el, 1);
    return true;
}

bool me_image_selected(const struct mailedit *e) { return sel_b(e) - sel_a(e) == 1 && e->v[sel_a(e)].cp == OBJ && e->v[sel_a(e)].img; }

void me_image_size(struct mailedit *e)
{
    if (!me_image_selected(e))
        return;
    struct me_img *g = &e->img[e->v[sel_a(e)].img - 1];
    int full = LM_MIN(g->w, SHOW_MAX);
    int next = g->show >= full ? LM_MIN(150, full) : g->show < 300 && full > 300 ? 300 : full;
    g->show = next;
    e->lw = 0;
}

int me_used_images(const struct mailedit *e, const struct me_img **out, int max)
{
    bool used[ME_MAX_IMG] = { false };
    int n = 0;
    for (int i = 0; i < e->n; i++) {
        int k = e->v[i].img;
        if (e->v[i].cp == OBJ && k && k <= e->nimg && !used[k - 1]) {
            used[k - 1] = true;
            if (n < max)
                out[n] = &e->img[k - 1];
            n++;
        }
    }
    return n;
}

size_t me_bytes(const struct mailedit *e)
{
    const struct me_img *g[ME_MAX_IMG];
    size_t t = 0;
    for (int i = 0, n = me_used_images(e, g, ME_MAX_IMG); i < n; i++)
        t += g[i]->len;
    return t;
}

/* ---- layout ---- */

/* The size a character is drawn at (a title has one size). */
static double em_px(uint8_t para, uint8_t size) { return PK(para) == ME_P_HEADING ? HEAD_PX : (double)SIZE_HTML[size & 3] * BODY_PX / SIZE_HTML[0]; }

static int advance(uint32_t cp, uint8_t para, uint8_t st, uint8_t size, uint8_t face, int s)
{
    if (cp == '\n')
        return 0;
    struct lm_font_glyph g;
    double sc = em_px(para, size) / BASE_PX * s;
    mf_glyph(face, cp == '\t' || cp == 0xa0 ? ' ' : cp, sc, (st & ME_BOLD) || PK(para) == ME_P_HEADING, &g);
    return cp == '\t' ? 4 * g.advance : g.advance;
}

/* The words of a cell broken to `width`: the byte each line starts at; returns the number of lines (at least 1). */
static int cell_wrap(const char *t, int s, int width, int *start)
{
    int n = 1, x = 0, brk = -1, i = 0, len = (int)strlen(t);
    start[0] = 0;
    while (i < len) {
        int used;
        uint32_t cp = lm_utf8_decode(t + i, len - i, &used);
        used = used > 0 ? used : 1;
        int w = advance(cp, ME_P_TEXT, 0, 0, 0, s);
        if (x + w > width && cp != ' ' && i > start[n - 1] && n < CELL_LINES) {
            start[n] = brk > start[n - 1] ? brk : i;
            i = start[n++];
            x = 0;
            continue;
        }
        x += w;
        i += used;
        if (cp == ' ')
            brk = i;
    }
    return n;
}

static int cell_line_h(int s) { return (int)ceil(BODY_PX * 1.4 * s); }

static int row_height(const struct me_table *t, int r, int s, int colw)
{
    int most = 1, start[CELL_LINES];
    for (int c = 0; c < t->cols; c++)
        most = LM_MAX(most, cell_wrap(t->cell[r * t->cols + c], s, colw - 12 * s, start));
    return most * cell_line_h(s) + 6 * s;
}

/* The room a picture or a table takes. */
static void object_size(const struct mailedit *e, const struct me_elem *el, int s, int avail, int *w, int *h)
{
    if (el->tab) {
        const struct me_table *t = &e->tab[el->tab - 1];
        int colw = avail / t->cols;
        *w = colw * t->cols;
        *h = 0;
        for (int r = 0; r < t->rows; r++)
            *h += row_height(t, r, s, colw);
        return;
    }
    const struct me_img *g = &e->img[el->img - 1];
    int wd = LM_MIN(g->show * s, avail);
    wd = LM_MAX(wd, 1);
    *w = wd;
    *h = LM_MAX(1, (int)((int64_t)g->h * wd / g->w));
}

static bool add_line(struct mailedit *e, struct me_line l)
{
    if (e->nln == e->lcap) {
        int nc = e->lcap ? e->lcap * 2 : 128;
        struct me_line *nl = realloc(e->ln, (size_t)nc * sizeof(*nl));
        if (!nl)
            return false;
        e->ln = nl;
        e->lcap = nc;
    }
    e->ln[e->nln++] = l;
    return true;
}

void me_layout(struct mailedit *e, int width, int scale)
{
    if (e->lw == width && e->ls == scale)
        return;
    bool was = lm_font_ui_cells_get();
    lm_font_ui_cells(false);
    e->lw = width;
    e->ls = scale;
    e->nln = 0;
    if (e->n + 1 > e->xcap) {
        int nc = e->n + 1 + 256;
        int *x = realloc(e->xs, (size_t)nc * sizeof(*x)), *w = x ? realloc(e->wd, (size_t)nc * sizeof(*w)) : NULL;
        if (x)
            e->xs = x;
        if (w)
            e->wd = w;
        if (!x || !w) {
            e->lw = 0;
            lm_font_ui_cells(was);
            return;
        }
        e->xcap = nc;
    }
    int s = scale, y = PAD * s, number = 0, i = 0;
    for (;;) {
        int end = para_end(e, i);
        uint8_t p = end < e->n ? e->v[end].para : e->last_para;
        int kind = PK(p), align = PA(p);
        number = kind == ME_P_NUMBER ? number + 1 : 0;
        int x0 = (PAD + (kind == ME_P_BULLET || kind == ME_P_NUMBER ? INDENT : kind == ME_P_QUOTE ? 14 : 0)) * s;
        int right = width * s - PAD * s;
        int avail = LM_MAX(right - x0, 20 * s);
        int first = i;
        bool start = true;
        do {
            int x = x0, k = first, brk = -1, high = 0;
            while (k < end) {
                int w, h = 0;
                if (e->v[k].cp == OBJ)
                    object_size(e, &e->v[k], s, avail, &w, &h);
                else
                    w = advance(e->v[k].cp, p, e->v[k].st, e->v[k].size, e->v[k].face, s);
                bool blank = e->v[k].cp == ' ' || e->v[k].cp == '\t';
                if (x + w > right && !blank && k > first) {
                    if (brk > first)
                        k = brk;
                    break;
                }
                e->xs[k] = x;
                e->wd[k] = w;
                x += w;
                k++;
                if (blank || e->v[k - 1].cp == OBJ || (k < end && e->v[k].cp == OBJ))
                    brk = k;
            }
            for (int j = first; j < k; j++)
                if (e->v[j].cp == OBJ) {
                    int w, h;
                    object_size(e, &e->v[j], s, avail, &w, &h);
                    high = LM_MAX(high, h);
                }
            double px = em_px(p, k < e->n ? e->v[k].size : first > 0 ? e->v[first - 1].size : 0);     /* an empty line: of its end */
            for (int j = first; j < k; j++)
                px = j == first ? em_px(p, e->v[j].size) : LM_MAX(px, em_px(p, e->v[j].size));
            int textline = (int)ceil(px * 1.5 * s);
            int lh = high ? LM_MAX(textline, high + 6 * s) : textline;
            int shift = 0;
            if (align) {                                        /* centred or to the right: the blanks at the end do not count */
                int last = k;
                while (last > first && (e->v[last - 1].cp == ' ' || e->v[last - 1].cp == '\t'))
                    last--;
                int used = last > first ? e->xs[last - 1] + e->wd[last - 1] : x0;
                shift = LM_MAX(0, right - used) / (align == 1 ? 2 : 1);
                for (int j = first; j < k; j++)
                    e->xs[j] += shift;
            }
            add_line(e, (struct me_line){ first, k - first, y, lh, x0 + shift, start ? number : 0, p, start, px });
            y += lh;
            if (k == end) {
                e->xs[end] = k > first ? e->xs[k - 1] + e->wd[k - 1] : x0 + shift;
                e->wd[end] = 0;
            }
            first = k;
            start = false;
        } while (first < end);
        if (end >= e->n)
            break;
        i = end + 1;
    }
    lm_font_ui_cells(was);
}

static void lay_again(struct mailedit *e) { me_layout(e, e->lw ? e->lw : e->ls ? e->ls : 600, e->ls ? e->ls : 1); }

/* Keys need the lines after a change, before the next picture: the width of the last one. */
static void ensure(struct mailedit *e, int width)
{
    if (!e->lw && width)
        me_layout(e, width, e->ls ? e->ls : 1);
    else if (!e->lw)
        lay_again(e);
}

static int line_at(const struct mailedit *e, int pos)
{
    int li = 0;
    while (li + 1 < e->nln && e->ln[li + 1].first <= pos)
        li++;
    return li;
}

static int caret_x(const struct mailedit *e, int li, int pos)
{
    const struct me_line *l = &e->ln[li];
    if (!l->len)
        return l->x0;
    if (pos >= l->first + l->len)
        return e->xs[l->first + l->len - 1] + e->wd[l->first + l->len - 1];
    return e->xs[pos];
}

/* The position of line `li` nearest to x. */
static int pos_at(const struct mailedit *e, int li, int x)
{
    const struct me_line *l = &e->ln[li];
    int end = l->first + l->len;
    bool wrapped = li + 1 < e->nln && e->ln[li + 1].first == end;
    for (int i = l->first; i < end; i++)
        if (x < e->xs[i] + e->wd[i] / 2)
            return i;
    return wrapped && end > l->first ? end - 1 : end;
}

int me_height(struct mailedit *e)
{
    if (!e->nln || !e->ls)
        return 0;
    return (e->ln[e->nln - 1].y + e->ln[e->nln - 1].h) / e->ls + PAD;
}

void me_scroll(struct mailedit *e, int pixels) { e->top = LM_MAX(0, LM_MIN(e->top + pixels, me_height(e) - e->vh)); }

static void show_caret(struct mailedit *e, int width)
{
    ensure(e, width);
    if (!e->nln || !e->vh)
        return;
    const struct me_line *l = &e->ln[line_at(e, e->cur)];
    int top = l->y / e->ls, bottom = (l->y + l->h) / e->ls;
    if (top < e->top || bottom - top > e->vh)
        e->top = LM_MAX(0, top - PAD);
    else if (bottom > e->top + e->vh)
        e->top = bottom - e->vh + PAD;
    me_scroll(e, 0);
}

/* ---- keys and the pointer ---- */

static bool word_cp(uint32_t c) { return c > 127 ? c != 0xa0 && c != OBJ : (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c == '_'; }

static int word_left(const struct mailedit *e, int i)
{
    while (i > 0 && !word_cp(e->v[i - 1].cp))
        i--;
    while (i > 0 && word_cp(e->v[i - 1].cp))
        i--;
    return i;
}

static int word_right(const struct mailedit *e, int i)
{
    while (i < e->n && !word_cp(e->v[i].cp))
        i++;
    while (i < e->n && word_cp(e->v[i].cp))
        i++;
    return i;
}

static void copy_selection(struct mailedit *e, struct wlclip *clip)
{
    int a = sel_a(e), b = sel_b(e);
    if (a == b)
        return;
    struct str t = { 0 };
    for (int i = a; i < b; i++) {
        char u[4];
        if (e->v[i].cp == OBJ) {
            puts_(&t, "[");
            puts_(&t, e->v[i].tab ? "table" : e->img[e->v[i].img - 1].name);
            puts_(&t, "]");
        } else {
            put(&t, u, (size_t)utf8_put(e->v[i].cp, u));
        }
    }
    char *s = take(&t);
    struct me_elem *v = malloc((size_t)(b - a) * sizeof(*v));
    if (!s || !v) {
        free(s);
        free(v);
        return;
    }
    memcpy(v, e->v + a, (size_t)(b - a) * sizeof(*v));
    free(e->clip);
    free(e->clip_text);
    e->clip = v;
    e->nclip = b - a;
    e->clip_text = s;
    e->typing = false;                  /* (a table that was copied is not typed into in place) */
    if (clip)
        wlclip_copy(clip, s);
}

static int paste(struct mailedit *e, struct wlclip *clip)
{
    size_t n = 0;
    static const char *const pics[] = { "image/png", "image/jpeg" };
    for (int k = 0; clip && k < 2; k++)
        if (wlclip_has_mime(clip, pics[k])) {                           /* a screenshot, a picture from a browser */
            uint8_t *d = wlclip_paste_mime(clip, pics[k], 10u << 20, &n);
            if (d && me_add_image(e, k ? "picture.jpg" : "picture.png", d, n))
                return ME_CHANGED;
            free(d);
        }
    char *p = clip ? wlclip_paste(clip, &n) : NULL;
    const char *text = p ? p : clip ? NULL : e->clip_text;
    if (!text) {
        free(p);
        return ME_NONE;
    }
    will_change(e, false);
    cut_range(e, sel_a(e), sel_b(e));
    if (e->clip_text && !strcmp(text, e->clip_text))                   /* our own copy: with its looks */
        put_elems(e, e->clip, e->nclip);
    else
        put_text(e, text, p ? n : strlen(text), me_style_now(e), link_at_caret(e));
    free(p);
    return ME_CHANGED;
}

int me_key(struct mailedit *e, struct wlclip *clip, uint32_t ks, uint32_t mods)
{
    bool ctrl = (mods & LM_MOD_CTRL) != 0, shift = (mods & LM_MOD_SHIFT) != 0, moved = false, vertical = false;
    int res = ME_NONE, width = e->lw;
    ensure(e, width);
    if (!e->nln)
        return ME_NONE;
    if (me_in_table(e) && !(ctrl && (ks == 'z' || ks == 'Z' || ks == 'y' || ks == 'Y'))) {
        res = table_key(e, clip, ks, mods);                     /* the open cell takes the keys; undo stays the letter's */
        show_caret(e, width);
        return res;
    }
    int a = sel_a(e), b = sel_b(e), li = line_at(e, e->cur);
    if (ctrl && (ks == 'a' || ks == 'A')) {
        e->anchor = 0;
        e->cur = e->n;
        res = ME_MOVED;
    } else if (ctrl && (ks == 'c' || ks == 'C')) {
        copy_selection(e, clip);
        res = ME_MOVED;
    } else if (ctrl && (ks == 'x' || ks == 'X')) {
        if (a != b) {
            copy_selection(e, clip);
            will_change(e, false);
            cut_range(e, a, b);
            res = ME_CHANGED;
        }
    } else if (ctrl && (ks == 'v' || ks == 'V')) {
        res = paste(e, clip);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        will_change(e, false);
        cut_range(e, a, b);
        new_line(e);
        res = ME_CHANGED;
    } else if (ks == LM_KS_BackSpace || ks == LM_KS_Delete) {
        bool back = ks == LM_KS_BackSpace;
        if (a == b && back && (a == 0 || e->v[a - 1].cp == '\n') && PK(para_of(e, a)) != ME_P_TEXT) {
            will_change(e, false);                                      /* at the start of an item: the sign goes first */
            set_para(e, a, (uint8_t)(para_of(e, a) & 0xf0));
            res = ME_CHANGED;
        } else {
            if (a == b) {
                if (back)
                    a = ctrl ? word_left(e, a) : LM_MAX(0, a - 1);
                else
                    b = ctrl ? word_right(e, b) : LM_MIN(e->n, b + 1);
            }
            if (a != b) {
                will_change(e, false);
                cut_range(e, a, b);
                res = ME_CHANGED;
            }
        }
    } else if (ks == LM_KS_Left || ks == LM_KS_Right) {
        bool left = ks == LM_KS_Left;
        if (a != b && !shift && !ctrl)
            e->cur = left ? a : b;
        else if (ctrl)
            e->cur = left ? word_left(e, e->cur) : word_right(e, e->cur);
        else
            e->cur = LM_CLAMP(e->cur + (left ? -1 : 1), 0, e->n);
        moved = true;
    } else if (ks == LM_KS_Home) {
        e->cur = ctrl ? 0 : e->ln[li].first;
        moved = true;
    } else if (ks == LM_KS_End) {
        e->cur = ctrl ? e->n : pos_at(e, li, 1 << 29);
        moved = true;
    } else if (ks == LM_KS_Up || ks == LM_KS_Down || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down) {
        int page = e->vh && e->ls ? LM_MAX(1, e->vh / (BODY_PX * 3 / 2) - 1) : 10;
        int to = li + (ks == LM_KS_Up ? -1 : ks == LM_KS_Down ? 1 : ks == LM_KS_Page_Up ? -page : page);
        if (e->want_x < 0)
            e->want_x = caret_x(e, li, e->cur);
        if (to < 0)
            e->cur = 0;
        else if (to >= e->nln)
            e->cur = e->n;
        else
            e->cur = pos_at(e, to, e->want_x);
        moved = vertical = true;
    } else if (!ctrl && ks >= 0x20 && ks != 0x7f && !(ks >= 0xff00 && ks < 0xffff) && !(ks >= 0xfe00 && ks < 0xff00)) {
        char u[8];
        int l = lm_keysym_to_utf8(ks, u);
        if (l > 0) {
            int look = me_style_now(e);
            will_change(e, ks != ' ' && a == b);                        /* (a word at a time) */
            cut_range(e, a, b);
            put_text(e, u, (size_t)l, look, link_at_caret(e));
            res = ME_CHANGED;
        }
    }
    if (moved) {
        if (!shift)
            e->anchor = e->cur;
        e->pending = -1;
        e->typing = false;
        if (!vertical)
            e->want_x = -1;
        res = ME_MOVED;
    }
    if (res != ME_NONE)
        show_caret(e, width);
    return res;
}

static int pos_of_point(struct mailedit *e, int x, int y, int *line)
{
    int px = x * e->ls, py = (y + e->top) * e->ls, li = 0;
    while (li + 1 < e->nln && py >= e->ln[li + 1].y)
        li++;
    if (line)
        *line = li;
    return pos_at(e, li, px);
}

void me_click(struct mailedit *e, int x, int y, bool shift, int clicks)
{
    ensure(e, 0);
    if (!e->nln)
        return;
    int li, pos = pos_of_point(e, x, y, &li);
    const struct me_line *l = &e->ln[li];
    e->typing = false;
    e->pending = -1;
    e->want_x = -1;
    e->tc_at = -1;
    for (int i = l->first; i < l->first + l->len && !shift; i++)        /* on a picture it is selected, in a table the cell opens */
        if (e->v[i].cp == OBJ && x * e->ls >= e->xs[i] && x * e->ls < e->xs[i] + e->wd[i]) {
            if (e->v[i].tab) {
                const struct me_table *t = &e->tab[e->v[i].tab - 1];
                int colw = e->wd[i] / t->cols, c = (x * e->ls - e->xs[i]) / LM_MAX(colw, 1), r = 0;
                int w_, h_;
                object_size(e, &e->v[i], e->ls, e->wd[i], &w_, &h_);
                int top = l->y + l->h - 3 * e->ls - h_, py = (y + e->top) * e->ls;
                while (r + 1 < t->rows && py >= top + row_height(t, r, e->ls, colw))
                    top += row_height(t, r++, e->ls, colw);
                open_cell(e, i, r, c);
                return;
            }
            e->anchor = i;
            e->cur = i + 1;
            return;
        }
    e->cur = pos;
    if (!shift)
        e->anchor = pos;
    if (clicks == 2) {
        int a = pos, b = pos;
        while (a > 0 && word_cp(e->v[a - 1].cp))
            a--;
        while (b < e->n && word_cp(e->v[b].cp))
            b++;
        e->anchor = a;
        e->cur = b;
    } else if (clicks >= 3) {
        e->anchor = para_start(e, pos);
        e->cur = para_end(e, pos);
    }
}

void me_drag(struct mailedit *e, int x, int y)
{
    ensure(e, 0);
    if (!e->nln || me_in_table(e))
        return;
    if (y < 0)
        me_scroll(e, -12);
    else if (y > e->vh)
        me_scroll(e, 12);
    e->cur = pos_of_point(e, x, y, NULL);
}

/* ---- painting ---- */

struct canvas {
    uint32_t *px;
    int w, h;
};

static void fill(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t rgb)
{
    for (int y = LM_MAX(y0, 0); y < y1 && y < c->h; y++)
        for (int x = LM_MAX(x0, 0); x < x1 && x < c->w; x++)
            c->px[(size_t)y * (size_t)c->w + (size_t)x] = rgb;
}

static uint32_t mix(uint32_t d, uint32_t s, int a)
{
    uint32_t r = ((((s >> 16) & 255) * (uint32_t)a) + (((d >> 16) & 255) * (uint32_t)(255 - a))) / 255;
    uint32_t g = ((((s >> 8) & 255) * (uint32_t)a) + (((d >> 8) & 255) * (uint32_t)(255 - a))) / 255;
    uint32_t b = (((s & 255) * (uint32_t)a) + ((d & 255) * (uint32_t)(255 - a))) / 255;
    return r << 16 | g << 8 | b;
}

static void glyph(struct canvas *c, int x, int y, uint32_t cp, double sc, int face, bool bold, bool italic, uint32_t rgb)
{
    struct lm_font_glyph g;
    mf_glyph(face, cp == 0xa0 ? ' ' : cp, sc, bold, &g);
    for (int r = 0; r < g.h; r++) {
        int py = y + r;
        if (py < 0 || py >= c->h)
            continue;
        double lean = italic ? (g.h * 0.75 - r) * 0.2 : 0;
        int step = (int)floor(lean), frac = (int)((lean - step) * 256);
        int gx = x - g.left + step;
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        const uint8_t *src = g.px + (size_t)r * (size_t)g.w;
        for (int k = LM_MAX(0, -gx); k <= g.w && gx + k < c->w; k++) {
            int a = (k < g.w ? src[k] * (256 - frac) : 0) + (k > 0 ? src[k - 1] * frac : 0);
            if (a >> 8)
                row[gx + k] = mix(row[gx + k], rgb, a >> 8);
        }
    }
}

static void table(struct mailedit *e, struct canvas *c, int x, int y, int i, int w, int s, bool focus, bool selected)
{
    const struct me_table *t = &e->tab[e->v[i].tab - 1];
    int colw = w / t->cols, lh = cell_line_h(s);
    double sc = BODY_PX / BASE_PX * s;
    int gh = (int)lround(LM_FONT_H * sc), ry = y;
    for (int r = 0; r < t->rows; r++) {
        int rh = row_height(t, r, s, colw);
        for (int k = 0; k < t->cols; k++) {
            bool open = e->tc_at == i && e->tc_r == r && e->tc_c == k;
            const char *text = open ? e->tc_buf : t->cell[r * t->cols + k];
            int cx = x + k * colw;
            unsigned cf = t->fmt[r * t->cols + k];
            if (open || selected)
                fill(c, cx, ry, cx + colw, ry + rh, open ? 0xeaf2ff : 0xb5d3ff);
            else if (ME_CF_SHADE(cf))
                fill(c, cx, ry, cx + colw, ry + rh, me_shade_rgb(ME_CF_SHADE(cf)));
            fill(c, cx, ry, cx + colw + s, ry + s, 0xa8b0c0);
            fill(c, cx, ry + rh, cx + colw + s, ry + rh + s, 0xa8b0c0);
            fill(c, cx, ry, cx + s, ry + rh, 0xa8b0c0);
            fill(c, cx + colw, ry, cx + colw + s, ry + rh, 0xa8b0c0);
            int start[CELL_LINES], n = cell_wrap(text, s, colw - 12 * s, start), len = (int)strlen(text);
            size_t caret = open && focus ? wltext_cursor(e->tc_buf) : (size_t)-1;
            for (int ln = 0; ln < n; ln++) {
                int from = start[ln], to = ln + 1 < n ? start[ln + 1] : len;
                int px = cx + 6 * s, ty = ry + 3 * s + ln * lh + (lh - gh) / 2;
                uint8_t cst = (cf & ME_CF_BOLD) ? ME_BOLD : 0;
                if (ME_CF_ALIGN(cf)) {                          /* centred or to the right: the line's width first */
                    int lw = 0;
                    for (int b = from; b < to;) {
                        int used;
                        uint32_t cp = lm_utf8_decode(text + b, len - b, &used);
                        b += used > 0 ? used : 1;
                        lw += advance(cp, ME_P_TEXT, cst, 0, 0, s);
                    }
                    int room = colw - 12 * s - lw;
                    px += room > 0 ? (ME_CF_ALIGN(cf) == 1 ? room / 2 : room) : 0;
                }
                for (int b = from;;) {
                    if (caret == (size_t)b && (b < to || ln == n - 1))
                        fill(c, px, ty - s, px + 2 * s, ty + gh + s, 0x2f7df0);
                    if (b >= to)
                        break;
                    int used;
                    uint32_t cp = lm_utf8_decode(text + b, len - b, &used);
                    b += used > 0 ? used : 1;
                    if (cp != ' ')
                        glyph(c, px, ty, cp, sc, 0, (cf & ME_CF_BOLD) != 0, (cf & ME_CF_ITALIC) != 0, 0x1a1a1a);
                    px += advance(cp, ME_P_TEXT, cst, 0, 0, s);
                }
            }
        }
        ry += rh;
    }
}

static void picture(struct canvas *c, int x, int y, int w, int h, const struct me_img *g)
{
    for (int py = LM_MAX(0, y); py < y + h && py < c->h; py++) {
        uint32_t *row = c->px + (size_t)py * (size_t)c->w;
        for (int px = LM_MAX(0, x); px < x + w && px < c->w; px++) {
            unsigned r = 0, gr = 0, b = 0, a = 0;
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    int sx = (int)(((int64_t)(px - x) * 2 + i) * g->w / (2 * w)), sy = (int)(((int64_t)(py - y) * 2 + j) * g->h / (2 * h));
                    uint32_t q = g->px[(size_t)LM_MIN(sy, g->h - 1) * (size_t)g->w + (size_t)LM_MIN(sx, g->w - 1)];
                    unsigned qa = q >> 24;
                    a += qa;
                    r += ((q >> 16) & 255) * qa;
                    gr += ((q >> 8) & 255) * qa;
                    b += (q & 255) * qa;
                }
            if (a)
                row[px] = mix(row[px], (r / a) << 16 | (gr / a) << 8 | (b / a), (int)(a / 4));
        }
    }
}

void me_paint(struct mailedit *e, struct wlwin *w, int x, int y, int bw, int bh, bool focus)
{
    if (bw < 20 || bh < 10)
        return;
    int s = wlwin_scale(w), pw = bw * s, ph = bh * s;
    size_t need = (size_t)pw * (size_t)ph * 4;
    if (need > e->bufcap) {
        uint32_t *nb = realloc(e->buf, need);
        if (!nb)
            return;
        e->buf = nb;
        e->bufcap = need;
    }
    me_layout(e, bw, s);
    e->vh = bh;
    me_scroll(e, 0);
    bool was = lm_font_ui_cells_get();
    lm_font_ui_cells(false);
    struct canvas c = { e->buf, pw, ph };
    fill(&c, 0, 0, pw, ph, 0xffffff);
    int a = sel_a(e), b = sel_b(e), cli = e->nln ? line_at(e, e->cur) : 0;
    for (int li = 0; li < e->nln; li++) {
        const struct me_line *l = &e->ln[li];
        int ly = l->y - e->top * s;
        if (ly + l->h < 0 || ly >= ph)
            continue;
        double sc = l->px / BASE_PX * s;
        int textline = (int)ceil(l->px * 1.5 * s), gh = (int)lround(LM_FONT_H * sc);
        int ty = ly + l->h - textline + (textline - gh) / 2;
        int base = ty + (int)lround(gh * 0.78);                         /* the sizes of a line stand on one line */
        int kind = PK(l->para);
        if (kind == ME_P_QUOTE)
            fill(&c, PAD * s, ly, (PAD + 3) * s, ly + l->h, 0xb8c0d0);
        if (l->start && kind == ME_P_BULLET)
            fill(&c, l->x0 - 14 * s, ty + gh / 2 - 2 * s, l->x0 - 9 * s, ty + gh / 2 + 3 * s, 0x202020);
        if (l->start && kind == ME_P_NUMBER) {
            char num[16];
            snprintf(num, sizeof(num), "%d.", l->number);
            int nx = l->x0 - 6 * s;
            for (int k = (int)strlen(num) - 1; k >= 0; k--) {
                nx -= advance((uint32_t)num[k], l->para, 0, 0, 0, s);
                glyph(&c, nx, base - (int)lround(LM_FONT_H * em_px(l->para, 0) / BASE_PX * s * 0.78), (uint32_t)num[k], em_px(l->para, 0) / BASE_PX * s, 0, false, false, 0x202020);
            }
        }
        for (int i = l->first; i < l->first + l->len; i++) {
            const struct me_elem *el = &e->v[i];
            int ex = e->xs[i], ew = e->wd[i];
            if (i >= a && i < b && el->cp != OBJ)
                fill(&c, ex, ly, ex + ew, ly + l->h, 0xb5d3ff);
            uint32_t rgb = el->link && !el->col ? 0x1a5fb4 : me_color_rgb(el->col);
            double esc = em_px(l->para, el->size) / BASE_PX * s;
            int egh = (int)lround(LM_FONT_H * esc), ey = base - (int)lround(egh * 0.78);
            if (el->cp == OBJ) {
                int iw, ih;
                object_size(e, el, s, LM_MAX(pw - PAD * s - l->x0, 20 * s), &iw, &ih);
                int iy = ly + l->h - 3 * s - ih;
                if (el->tab)
                    table(e, &c, ex, iy, i, iw, s, focus, i >= a && i < b);
                else
                    picture(&c, ex, iy, iw, ih, &e->img[el->img - 1]);
                if (i >= a && i < b && !el->tab) {                      /* a selected picture: a frame */
                    fill(&c, ex, iy, ex + iw, iy + 2 * s, 0x2f7df0);
                    fill(&c, ex, iy + ih - 2 * s, ex + iw, iy + ih, 0x2f7df0);
                    fill(&c, ex, iy, ex + 2 * s, iy + ih, 0x2f7df0);
                    fill(&c, ex + iw - 2 * s, iy, ex + iw, iy + ih, 0x2f7df0);
                }
            } else if (el->cp != ' ' && el->cp != '\t') {
                glyph(&c, ex, ey, el->cp, esc, el->face, (el->st & ME_BOLD) || kind == ME_P_HEADING, el->st & ME_ITALIC, rgb);
            }
            if ((el->st & ME_UNDERLINE) || el->link)
                fill(&c, ex, ey + egh - s, ex + ew, ey + egh, rgb);
        }
        if (a != b && l->first + l->len >= a && l->first + l->len < b && l->first + l->len < e->n && e->v[l->first + l->len].cp == '\n') {
            int ex = caret_x(e, li, l->first + l->len);                 /* the line's end is in the selection too */
            fill(&c, ex, ly, ex + 5 * s, ly + l->h, 0xb5d3ff);
        }
        if (focus && li == cli && !me_image_selected(e) && !me_in_table(e)) {
            int cx = caret_x(e, li, e->cur);
            cx = LM_MIN(cx, pw - 2 * s);
            fill(&c, cx, ty - s, cx + 2 * s, ty + gh + s, 0x2f7df0);
        }
    }
    lm_font_ui_cells(was);
    wlwin_blit_px(w, x, y, e->buf, pw, ph, pw, x, y, bw, bh);
}

/* ---- what is sent ---- */

bool me_formatted(const struct mailedit *e)
{
    if (e->last_para != ME_P_TEXT)
        return true;
    for (int i = 0; i < e->n; i++) {
        const struct me_elem *el = &e->v[i];
        if (el->cp == OBJ || el->link || (el->cp != '\n' && (el->st || el->col || el->size || el->face)) || (el->cp == '\n' && el->para != ME_P_TEXT))
            return true;
    }
    return false;
}

char *me_text(const struct mailedit *e, bool marked)
{
    struct str t = { 0 };
    int i = 0, number = 0;
    for (;;) {
        int end = para_end(e, i);
        uint8_t p = PK(end < e->n ? e->v[end].para : e->last_para);
        number = p == ME_P_NUMBER ? number + 1 : 0;
        if (marked && p == ME_P_BULLET)
            puts_(&t, "- ");
        else if (marked && p == ME_P_QUOTE)
            puts_(&t, "> ");
        else if (marked && p == ME_P_NUMBER) {
            char num[24];
            snprintf(num, sizeof(num), "%d. ", number);
            puts_(&t, num);
        }
        size_t from = t.n;
        for (int k = i; k < end; k++) {
            char u[4];
            const struct me_elem *el = &e->v[k];
            if (k == i || el->link != e->v[k - 1].link)
                from = t.n;
            if (el->cp == OBJ && el->tab) {
                const struct me_table *tb = &e->tab[el->tab - 1];
                for (int r = 0; marked && r < tb->rows; r++) {
                    if (r)
                        puts_(&t, "\n");
                    for (int c = 0; c < tb->cols; c++) {
                        if (c)
                            puts_(&t, " | ");
                        puts_(&t, tb->cell[r * tb->cols + c]);
                    }
                }
                if (!marked)
                    puts_(&t, "[table]");
            } else if (el->cp == OBJ) {
                puts_(&t, "[");
                puts_(&t, marked ? e->img[el->img - 1].name : "img");
                puts_(&t, "]");
            } else {
                put(&t, u, (size_t)utf8_put(el->cp, u));
            }
            if (marked && el->link && (k + 1 == end || e->v[k + 1].link != el->link)) {    /* the address, unless the words are it */
                const char *url = e->link[el->link - 1], *bare = strstr(url, "://") ? strstr(url, "://") + 3 : !strncasecmp(url, "mailto:", 7) ? url + 7 : url;
                size_t wl = t.n - from;
                if (t.p && !(wl == strlen(url) && !memcmp(t.p + from, url, wl)) && !(wl == strlen(bare) && !memcmp(t.p + from, bare, wl))) {
                    puts_(&t, " <");
                    puts_(&t, url);
                    puts_(&t, ">");
                }
            }
        }
        if (end >= e->n)
            break;
        puts_(&t, "\n");
        i = end + 1;
    }
    return take(&t);
}

static void escaped(struct str *t, const char *s)
{
    for (; *s; s++) {
        if (*s == '&')
            puts_(t, "&amp;");
        else if (*s == '<')
            puts_(t, "&lt;");
        else if (*s == '>')
            puts_(t, "&gt;");
        else if (*s == '"')
            puts_(t, "&quot;");
        else
            put(t, s, 1);
    }
}

static void inline_html(const struct mailedit *e, struct str *t, int a, int end)
{
    static const char *const open[3] = { "<b>", "<i>", "<u>" }, *const shut[3] = { "</b>", "</i>", "</u>" };
    if (a == end) {
        puts_(t, "<br>");
        return;
    }
    for (int i = a; i < end;) {
        int j = i;
        while (j < end && e->v[j].st == e->v[i].st && e->v[j].link == e->v[i].link && e->v[j].col == e->v[i].col && e->v[j].size == e->v[i].size && e->v[j].face == e->v[i].face)
            j++;
        if (e->v[i].link) {
            puts_(t, "<a href=\"");
            escaped(t, e->link[e->v[i].link - 1]);
            puts_(t, "\">");
        }
        int col = e->v[i].col < ME_NCOLORS ? e->v[i].col : 0, size = e->v[i].size & 3;
        int face = e->v[i].face < 3 ? e->v[i].face : 0;
        if (col || size || face) {
            char sp[80];
            puts_(t, "<span style=\"");
            if (col) {
                snprintf(sp, sizeof(sp), "color: #%06x;", PALETTE[col]);
                puts_(t, sp);
            }
            if (size) {
                snprintf(sp, sizeof(sp), "%sfont-size: %dpx;", col ? " " : "", SIZE_HTML[size]);
                puts_(t, sp);
            }
            if (face) {
                puts_(t, col || size ? " font-family: " : "font-family: ");
                puts_(t, FAMILY[face]);
                puts_(t, ";");
            }
            puts_(t, "\">");
        }
        for (int k = 0; k < 3; k++)
            if (e->v[i].st & (1 << k))
                puts_(t, open[k]);
        for (int k = i; k < j; k++) {
            uint32_t cp = e->v[k].cp;
            char u[8] = { 0 };
            if (cp == OBJ && e->v[k].tab) {
                const struct me_table *tb = &e->tab[e->v[k].tab - 1];
                puts_(t, "<table border=\"1\" cellpadding=\"6\" cellspacing=\"0\" width=\"100%\" style=\"border-collapse: collapse\">");
                for (int r = 0; r < tb->rows; r++) {
                    puts_(t, "<tr>");
                    for (int c = 0; c < tb->cols; c++) {
                        unsigned cf = tb->fmt[r * tb->cols + c];
                        puts_(t, "<td style=\"border: 1px solid #a8b0c0");
                        if (ME_CF_SHADE(cf)) {
                            char bg[40];
                            snprintf(bg, sizeof(bg), "; background-color: #%06x", me_shade_rgb(ME_CF_SHADE(cf)));
                            puts_(t, bg);
                        }
                        if (ME_CF_ALIGN(cf))
                            puts_(t, ME_CF_ALIGN(cf) == 1 ? "; text-align: center" : "; text-align: right");
                        if (cf & ME_CF_BOLD)
                            puts_(t, "; font-weight: bold");
                        if (cf & ME_CF_ITALIC)
                            puts_(t, "; font-style: italic");
                        puts_(t, "\" valign=\"top\">");
                        if (tb->cell[r * tb->cols + c][0])
                            escaped(t, tb->cell[r * tb->cols + c]);
                        else
                            puts_(t, "&nbsp;");
                        puts_(t, "</td>");
                    }
                    puts_(t, "</tr>");
                }
                puts_(t, "</table>");
            } else if (cp == OBJ) {
                const struct me_img *g = &e->img[e->v[k].img - 1];
                puts_(t, "<img src=\"cid:");
                escaped(t, g->cid);
                char w[40];
                snprintf(w, sizeof(w), "\" width=\"%d\" alt=\"", g->show);
                puts_(t, w);
                escaped(t, g->name);
                puts_(t, "\">");
            } else if (cp == '\t') {
                puts_(t, "&nbsp;&nbsp;&nbsp;&nbsp;");
            } else if (cp == ' ' && (k == a || k + 1 == end || e->v[k - 1].cp == ' ')) {
                puts_(t, "&nbsp;");                                     /* (HTML would swallow it) */
            } else {
                u[utf8_put(cp, u)] = 0;
                escaped(t, u);
            }
        }
        for (int k = 2; k >= 0; k--)
            if (e->v[i].st & (1 << k))
                puts_(t, shut[k]);
        if (col || size || face)
            puts_(t, "</span>");
        if (e->v[i].link)
            puts_(t, "</a>");
        i = j;
    }
}

char *me_html(const struct mailedit *e)
{
    struct str t = { 0 };
    puts_(&t, "<!DOCTYPE html>\n<html><head><meta http-equiv=\"Content-Type\" content=\"text/html; charset=utf-8\"><meta name=\"generator\" content=\"" ME_GENERATOR "\"></head>\n"
              "<body style=\"font-family: Arial, sans-serif; font-size: 14px\">\n");
    static const char *const wrap_open[5] = { "", "", "<ul>\n", "<ol>\n", "<blockquote style=\"margin: 0 0 0 4px; padding-left: 10px; border-left: 3px solid #b8c0d0\">\n" };
    static const char *const wrap_shut[5] = { "", "", "</ul>\n", "</ol>\n", "</blockquote>\n" };
    static const char *const tag[5] = { "div", "h2", "li", "li", "div" };
    int i = 0;
    uint8_t in = ME_P_TEXT;
    for (;;) {
        int end = para_end(e, i);
        uint8_t whole = end < e->n ? e->v[end].para : e->last_para;
        uint8_t p = PK(whole), align = PA(whole);
        if (p > ME_P_QUOTE)
            p = ME_P_TEXT;
        if (p != in) {
            puts_(&t, wrap_shut[in]);
            puts_(&t, wrap_open[p]);
            in = p;
        }
        puts_(&t, "<");
        puts_(&t, tag[p]);
        if (align == 1 || align == 2)
            puts_(&t, align == 1 ? " style=\"text-align: center\"" : " style=\"text-align: right\"");
        puts_(&t, ">");
        inline_html(e, &t, i, end);
        puts_(&t, "</");
        puts_(&t, tag[p]);
        puts_(&t, ">\n");
        if (end >= e->n)
            break;
        i = end + 1;
    }
    puts_(&t, wrap_shut[in]);
    puts_(&t, "</body></html>\n");
    return take(&t);
}

/* ---- a draft read back ---- */

/* The value of attribute `name` in a tag's text (our own tags: always quoted). */
static bool tag_attr(const char *tag, const char *end, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name), o = 0;
    for (const char *p = tag; p + nl + 2 < end; p++)
        if (p[0] == ' ' && !strncasecmp(p + 1, name, nl) && p[nl + 1] == '=' && p[nl + 2] == '"') {
            for (p += nl + 3; p < end && *p != '"';) {
                uint32_t cp;
                size_t used = *p == '&' ? mm_entity(p, (size_t)(end - p), &cp) : 0;
                char u[4];
                int l = 1;
                if (used) {
                    l = utf8_put(cp, u);
                    p += used;
                } else {
                    u[0] = *p++;
                }
                if (o + (size_t)l < n) {
                    memcpy(out + o, u, (size_t)l);
                    o += (size_t)l;
                }
            }
            out[o] = 0;
            return true;
        }
    out[0] = 0;
    return false;
}

bool me_set_html(struct mailedit *e, const char *html, const uint8_t *(*get)(void *ud, const char *cid, size_t *len), void *ud)
{
    me_set_text(e, "");
    const char *p = strstr(html, "<body"), *stop = html + strlen(html);
    if (!p || !strstr(html, "content=\"" ME_GENERATOR "\""))
        return false;
    int ul = 0, ol = 0, quote = 0, st = 0;
    uint16_t link = 0;
    uint8_t col = 0, size = 0, face = 0;
    char (*cells)[ME_CELL] = NULL;                              /* of the table being read */
    uint8_t *cfmt = NULL;                                       /* ... and their looks */
    int tr = 0, tc = 0, ncols = 0;
    bool in_cell = false;
    size_t clen = 0;
    bool in_block = false, first = true, whole = true;
    uint8_t para = ME_P_TEXT;
    while (p < stop) {
        if (*p == '<') {
            const char *end = memchr(p, '>', (size_t)(stop - p));
            if (!end)
                break;
            bool shut = p[1] == '/';
            const char *name = p + 1 + shut;
            size_t nl = strcspn(name, " />\n");
#define IS(t) (nl == sizeof(t) - 1 && !strncasecmp(name, t, nl))
            if (IS("table")) {
                if (!shut && !cells) {
                    cells = calloc(ME_ROWS * ME_COLS, ME_CELL);
                    cfmt = calloc(ME_ROWS * ME_COLS, 1);
                    tr = tc = ncols = 0;
                } else if (shut && cells) {
                    int k = tr && ncols ? new_table(e, NULL, tr, ncols, -1, -1, -1, -1) : 0;
                    for (int r = 0; k && r < tr; r++)
                        for (int c = 0; c < ncols; c++)
                        {
                            memcpy(e->tab[k - 1].cell[r * ncols + c], cells[r * ME_COLS + c], ME_CELL);
                            e->tab[k - 1].fmt[r * ncols + c] = cfmt ? cfmt[r * ME_COLS + c] : 0;
                        }
                    if (k) {
                        struct me_elem el = { OBJ, 0, 0, 0, 0, 0, 0, 0, (uint16_t)k };
                        put_elems(e, &el, 1);
                    }
                    free(cells);
                    free(cfmt);
                    cells = NULL;
                    cfmt = NULL;
                }
            } else if (cells) {
                if (IS("tr")) {
                    tc = 0;
                    if (shut && tr < ME_ROWS)
                        tr++;
                } else if (IS("td")) {
                    in_cell = !shut;
                    clen = 0;
                    if (!shut && cfmt && tr < ME_ROWS && tc < ME_COLS) {     /* its looks, as this editor wrote them */
                        char tag[400];
                        snprintf(tag, sizeof(tag), "%.*s", (int)LM_MIN((size_t)(end - p), sizeof(tag) - 1), p);
                        uint8_t f = 0;
                        if (strstr(tag, "font-weight: bold"))
                            f |= ME_CF_BOLD;
                        if (strstr(tag, "font-style: italic"))
                            f |= ME_CF_ITALIC;
                        if (strstr(tag, "text-align: center"))
                            f |= 1 << 2;
                        else if (strstr(tag, "text-align: right"))
                            f |= 2 << 2;
                        const char *bg = strstr(tag, "background-color: #");
                        for (int q = 1; bg && q <= ME_SHADES; q++) {
                            char want[8];
                            snprintf(want, sizeof(want), "%06x", me_shade_rgb(q));
                            if (!strncasecmp(bg + 19, want, 6))
                                f |= (uint8_t)(q << 4);
                        }
                        cfmt[tr * ME_COLS + tc] = f;
                    }
                    if (shut && tc < ME_COLS) {
                        tc++;                                   /* (not inside LM_MAX, which names it twice) */
                        ncols = LM_MAX(ncols, tc);
                    }
                }
            } else if (IS("ul"))
                ul += shut ? -1 : 1;
            else if (IS("ol"))
                ol += shut ? -1 : 1;
            else if (IS("blockquote"))
                quote += shut ? -1 : 1;
            else if (IS("div") || IS("h2") || IS("li")) {
                if (!shut) {
                    if (!first) {                                       /* the paragraph before is closed by a '\n' */
                        struct me_elem nl_ = { '\n', 0, para, 0, 0, 0, 0, 0, 0 };
                        put_elems(e, &nl_, 1);
                    }
                    para = IS("h2") ? ME_P_HEADING : IS("li") ? (ol > 0 ? ME_P_NUMBER : ME_P_BULLET) : quote > 0 ? ME_P_QUOTE : ME_P_TEXT;
                    char style[80];
                    if (tag_attr(p, end, "style", style, sizeof(style)))
                        para |= (uint8_t)((strstr(style, "text-align: center") ? 1 : strstr(style, "text-align: right") ? 2 : 0) << 4);
                    first = false;
                }
                in_block = !shut;
            } else if (IS("span")) {
                col = size = face = 0;
                char style[160];
                if (!shut && tag_attr(p, end, "style", style, sizeof(style))) {
                    const char *ff = strstr(style, "font-family: ");
                    if (ff)
                        face = (uint8_t)mf_family(ff + 13);
                    const char *c = strstr(style, "color: #"), *f = strstr(style, "font-size: ");
                    uint32_t rgb = c ? (uint32_t)strtoul(c + 8, NULL, 16) : 0;
                    for (int k = 1; c && k < ME_NCOLORS; k++)
                        if (PALETTE[k] == rgb)
                            col = (uint8_t)k;
                    for (int k = 1; f && k < 4; k++)
                        if (SIZE_HTML[k] == atoi(f + 11))
                            size = (uint8_t)k;
                }
            } else if (IS("b"))
                st = shut ? st & ~ME_BOLD : st | ME_BOLD;
            else if (IS("i"))
                st = shut ? st & ~ME_ITALIC : st | ME_ITALIC;
            else if (IS("u"))
                st = shut ? st & ~ME_UNDERLINE : st | ME_UNDERLINE;
            else if (IS("a")) {
                char url[1100];
                link = !shut && tag_attr(p, end, "href", url, sizeof(url)) && url[0] ? link_number(e, url) : 0;
            } else if (IS("img") && in_block) {
                char src[300], name_[200], wd[16];
                tag_attr(p, end, "src", src, sizeof(src));
                tag_attr(p, end, "alt", name_, sizeof(name_));
                tag_attr(p, end, "width", wd, sizeof(wd));
                size_t len = 0;
                const uint8_t *d = !strncmp(src, "cid:", 4) && get ? get(ud, src + 4, &len) : NULL;
                uint8_t *copy = d ? malloc(len + 1) : NULL;
                int k = 0;
                if (copy) {
                    memcpy(copy, d, len);
                    k = add_image(e, name_, copy, len, atoi(wd));
                    if (!k)
                        free(copy);
                }
                if (k) {
                    struct me_elem el = { OBJ, (uint8_t)st, 0, link, (uint16_t)k, 0, 0, 0, 0 };
                    put_elems(e, &el, 1);
                } else {
                    whole = false;
                }
            }
#undef IS
            p = end + 1;
            continue;
        }
        uint32_t cp;
        size_t used = *p == '&' ? mm_entity(p, (size_t)(stop - p), &cp) : 0;
        if (used) {
            p += used;
        } else {
            int u;
            cp = lm_utf8_decode(p, (int)LM_MIN(stop - p, 4), &u);
            p += u > 0 ? u : 1;
        }
        if (cells) {
            if (in_cell && cp >= 0x20 && cp != 0xa0 && tr < ME_ROWS && tc < ME_COLS && clen + 5 < ME_CELL) {
                clen += (size_t)utf8_put(cp, cells[tr * ME_COLS + tc] + clen);
                cells[tr * ME_COLS + tc][clen] = 0;
            }
        } else if (in_block && cp >= 0x20) {
            struct me_elem el = { cp == 0xa0 ? ' ' : cp, (uint8_t)st, 0, link, 0, col, size, face, 0 };
            put_elems(e, &el, 1);
        }
    }
    free(cells);
    free(cfmt);
    e->last_para = para;
    e->cur = e->anchor = 0;
    e->lw = 0;
    return whole;
}

/* ---- checks ---- */

static int bad(const char *what)
{
    printf("mailedit check failed: %s\n", what);
    return 1;
}

static void type(struct mailedit *e, const char *s)
{
    for (; *s; s++)
        me_key(e, NULL, *s == '\n' ? LM_KS_Return : (uint32_t)(unsigned char)*s, 0);
}

int me_selftest(void)
{
    int f = 0;
    struct mailedit e;
    me_init(&e);
    me_set_text(&e, "");
    me_layout(&e, 400, 1);
    type(&e, "Hi ");
    me_style(&e, ME_BOLD);
    type(&e, "all");
    me_style(&e, ME_BOLD);
    type(&e, " <3  \n");
    me_para(&e, ME_P_BULLET);
    type(&e, "one\ntwo\n\nbye");
    char *t = me_text(&e, false), *m = me_text(&e, true), *h = me_html(&e);
    if (!t || strcmp(t, "Hi all <3  \none\ntwo\nbye"))
        f += bad("typed text");
    if (!m || strcmp(m, "Hi all <3  \n- one\n- two\nbye"))
        f += bad("marked text");
    if (!h || !strstr(h, "<div>Hi <b>all</b> &lt;3 &nbsp;</div>") || !strstr(h, "<ul>\n<li>one</li>\n<li>two</li>\n</ul>\n<div>bye</div>"))
        f += bad("html");
    struct mailedit r;
    me_init(&r);
    if (!h || !me_set_html(&r, h, NULL, NULL))
        f += bad("read back");
    char *h2 = me_html(&r);
    if (!h2 || strcmp(h2, h))
        f += bad("round trip");
    free(t);
    free(m);
    free(h2);
    free(h);
    me_free(&r);
    /* colour, size and setting go into the HTML and come back */
    me_set_text(&e, "red title\nplain");
    me_layout(&e, 400, 1);
    e.anchor = 0;
    e.cur = 3;
    me_color(&e, 1);
    me_text_size(&e, 1);
    me_align(&e);
    h = me_html(&e);
    if (!h || !strstr(h, "<div style=\"text-align: center\"><span style=\"color: #c0392b; font-size: 18px;\">red</span> title</div>\n<div>plain</div>"))
        f += bad("colour, size, setting");
    me_init(&r);
    if (!h || !me_set_html(&r, h, NULL, NULL))
        f += bad("read back the looks");
    h2 = me_html(&r);
    if (!h2 || !h || strcmp(h2, h))
        f += bad("round trip of the looks");
    free(h2);
    free(h);
    me_free(&r);
    /* a selection gets bold and a link; undo takes them back */
    me_set_text(&e, "see the shop today");
    me_layout(&e, 400, 1);
    e.anchor = 8;
    e.cur = 12;
    me_style(&e, ME_ITALIC);
    if (!me_link(&e, "shop.example"))
        f += bad("link");
    m = me_text(&e, true);
    if (!m || strcmp(m, "see the shop <https://shop.example> today"))
        f += bad("link text");
    free(m);
    me_undo(&e);
    me_undo(&e);
    if (me_formatted(&e))
        f += bad("undo");
    me_redo(&e);
    if (!me_formatted(&e))
        f += bad("redo");
    if (me_link(&e, "javascript:alert(1)"))
        f += bad("a script as a link");
    /* a table: typed into, a row more, read back */
    me_set_text(&e, "");
    me_layout(&e, 400, 1);
    if (!me_insert_table(&e))
        f += bad("table");
    type(&e, "a");
    me_key(&e, NULL, LM_KS_Tab, 0);
    type(&e, "b<c");
    me_table_change(&e, 1, 0);
    h = me_html(&e);
    m = me_text(&e, true);
    if (!m || strcmp(m, "a | b<c\n | \n | \n | \n"))
        f += bad("table text");
    me_init(&r);
    if (!h || !strstr(h, ">b&lt;c</td>") || !me_set_html(&r, h, NULL, NULL))
        f += bad("table html");
    h2 = me_html(&r);
    if (!h2 || !h || strcmp(h2, h))
        f += bad("table round trip");
    free(h2);
    free(h);
    free(m);
    me_free(&r);
    me_undo(&e);
    if (e.tab[e.v[0].tab - 1].rows != 3)
        f += bad("undo in a table");
    me_font(&e);
    /* random keys do not break it */
    me_set_text(&e, "a\nb");
    me_layout(&e, 120, 1);
    static const uint32_t keys[] = { 'a', ' ', 'W', LM_KS_Return, LM_KS_BackSpace, LM_KS_Delete, LM_KS_Left, LM_KS_Right, LM_KS_Up, LM_KS_Down, LM_KS_Home, LM_KS_End };
    unsigned seed = 7;
    for (int i = 0; i < 4000; i++) {
        seed = seed * 1103515245u + 12345u;
        unsigned k = (seed >> 8) % 24;
        if (k < 12)
            me_key(&e, NULL, keys[k], (seed >> 20) % 5 == 0 ? LM_MOD_SHIFT : (seed >> 20) % 7 == 0 ? LM_MOD_CTRL : 0);
        else if (k == 12)
            me_style(&e, 1 << ((seed >> 4) % 3));
        else if (k == 13)
            me_para(&e, (int)((seed >> 5) % 5));
        else if (k == 14)
            me_undo(&e);
        else if (k == 15)
            me_redo(&e);
        else if (k == 16)
            me_click(&e, (int)((seed >> 3) % 130), (int)((seed >> 12) % 200), k & 1, (int)(seed % 3) + 1);
        else if (k == 17)
            me_key(&e, NULL, (seed & 1) ? 'c' : 'x', LM_MOD_CTRL);
        else if (k == 18)
            me_key(&e, NULL, 'v', LM_MOD_CTRL);
        else if (k == 19 && (seed & 4))
            me_color(&e, (int)((seed >> 7) % ME_NCOLORS)), me_align(&e);
        else if (k == 20)
            me_text_size(&e, (seed & 8) ? 1 : -1);
        else if (k == 21)
            me_insert_table(&e);
        else if (k == 22)
            me_table_change(&e, (int)((seed >> 9) % 3) - 1, (int)((seed >> 11) % 3) - 1);
        else
            me_font(&e), me_key(&e, NULL, LM_KS_Tab, 0);
        if (e.cur < 0 || e.cur > e.n || e.anchor < 0 || e.anchor > e.n) {
            f += bad("caret out of the text");
            break;
        }
    }
    me_free(&e);
    /* a large photo is made smaller as it comes in */
    me_init(&e);
    uint32_t *big = calloc(2400 * 1200, 4);
    size_t jl = 0;
    uint8_t *jpg = big ? lm_jpeg_encode_xrgb(big, 2400, 1200, 2400 * 4, 80, &jl) : NULL;
    free(big);
    if (!jpg || !me_add_image(&e, "photo.jpg", jpg, jl))
        f += bad("a photo");
    else if (e.img[0].w != PHOTO_SIDE || e.img[0].h != PHOTO_SIDE / 2 || e.img[0].show != SHOW_MAX)
        f += bad("the photo's size");
    me_free(&e);
    if (!f)
        printf("mailedit selftest ok\n");
    return f;
}
