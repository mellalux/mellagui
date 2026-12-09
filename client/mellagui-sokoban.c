/*
 * mellagui-sokoban - push the crates onto the marked places.
 *
 *   mellagui-sokoban [--level N] [--size WxH]
 *   mellagui-sokoban --selftest                 the rules; every level is solved and its least number of pushes checked
 *
 * Arrows (or W A S D) walk and push; a crate can only be pushed, never pulled, and only one at a time. A click on the floor walks there, a click on a
 * crate beside the keeper pushes it. U / Ctrl+Z / Backspace takes a step back, R starts the level again, N / P the next / previous level, L the list,
 * H shows the next push (or says that the level can no longer be solved), F1 help, Ctrl+Q. The levels are our own (sokolevels.h).
 * Solved levels with their best: $XDG_CONFIG_HOME/mellagui/sokoban.conf; the level being tried and its steps: sokoban.save beside it.
 * $MELLAGUI_SOKOBAN_DUMP=FILE writes the state after every paint for the tests.
 */
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "cardart.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "sokolevels.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"

#define NLEVELS ((int)(sizeof(SOKO_LEVELS) / sizeof(SOKO_LEVELS[0])))

/* ================================================================ the rules (no display needed) ================================================================ */

#define SIDE 16
#define NCELL (SIDE * SIDE)
#define MAX_HIST 4000

enum { C_OUT, C_WALL, C_FLOOR, C_GOAL };

struct level {
    uint8_t cell[NCELL];
    uint8_t box[NCELL];
    int man;
    int w, h;
    char hist[MAX_HIST + 1];                                /* the steps: l r u d, capital = a crate was pushed */
    int nhist, pushes;
};

static const int STEP[4] = { -1, 1, -SIDE, SIDE };           /* left, right, up, down */
static const char DIR_CHAR[] = "lrud";

static bool level_load(struct level *l, int index)
{
    memset(l, 0, sizeof(*l));
    if (index < 0 || index >= NLEVELS)
        return false;
    int x = 0, y = 0, boxes = 0, goals = 0, men = 0;
    for (const char *s = SOKO_LEVELS[index].rows; *s; s++) {
        if (*s == '|') {
            x = 0;
            y++;
            continue;
        }
        if (x >= SIDE || y >= SIDE)
            return false;
        int i = y * SIDE + x;
        l->cell[i] = *s == '#' ? C_WALL : *s == '-' ? C_OUT : *s == '.' || *s == '*' || *s == '+' ? C_GOAL : C_FLOOR;
        l->box[i] = *s == '$' || *s == '*';
        if (*s == '@' || *s == '+') {
            l->man = i;
            men++;
        }
        boxes += l->box[i];
        goals += l->cell[i] == C_GOAL;
        x++;
        l->w = LM_MAX(l->w, x);
        l->h = LM_MAX(l->h, y + 1);
    }
    return men == 1 && boxes == goals && boxes > 0;
}

static bool is_floor(const struct level *l, int i) { return i >= 0 && i < NCELL && l->cell[i] >= C_FLOOR; }

/* one step in direction d: 0 = it cannot, 1 = walked, 2 = pushed a crate */
static int level_step(struct level *l, int d)
{
    int to = l->man + STEP[d];
    if (!is_floor(l, to) || l->nhist >= MAX_HIST)
        return 0;
    int r = 1;
    if (l->box[to]) {
        int beyond = to + STEP[d];
        if (!is_floor(l, beyond) || l->box[beyond])
            return 0;
        l->box[to] = 0;
        l->box[beyond] = 1;
        l->pushes++;
        r = 2;
    }
    l->man = to;
    l->hist[l->nhist++] = r == 2 ? (char)(DIR_CHAR[d] - 32) : DIR_CHAR[d];
    l->hist[l->nhist] = 0;
    return r;
}

static bool level_undo(struct level *l)
{
    if (!l->nhist)
        return false;
    char c = l->hist[--l->nhist];
    l->hist[l->nhist] = 0;
    bool pushed = c < 'a';
    int d = (int)(strchr(DIR_CHAR, pushed ? c + 32 : c) - DIR_CHAR);
    if (pushed) {
        l->box[l->man + STEP[d]] = 0;
        l->box[l->man] = 1;
        l->pushes--;
    }
    l->man -= STEP[d];
    return true;
}

static bool level_solved(const struct level *l)
{
    for (int i = 0; i < NCELL; i++)
        if (l->box[i] && l->cell[i] != C_GOAL)
            return false;
    return true;
}

/* the way on foot from the keeper to `goal` as directions (into path); the number of steps, -1 = no way */
static int level_path(const struct level *l, int goal, uint8_t *path, int max)
{
    if (!is_floor(l, goal) || l->box[goal])
        return -1;
    int from[NCELL], queue[NCELL], head = 0, tail = 0;
    memset(from, -1, sizeof(from));
    from[l->man] = 4;
    queue[tail++] = l->man;
    while (head < tail && from[goal] < 0) {
        int c = queue[head++];
        for (int d = 0; d < 4; d++) {
            int n = c + STEP[d];
            if (is_floor(l, n) && !l->box[n] && from[n] < 0) {
                from[n] = d;
                queue[tail++] = n;
            }
        }
    }
    if (from[goal] < 0)
        return -1;
    int len = 0;
    for (int c = goal; c != l->man; c -= STEP[from[c]])
        len++;
    if (len > max)
        return -1;
    int k = len;
    for (int c = goal; c != l->man; c -= STEP[from[c]])
        path[--k] = (uint8_t)from[c];
    return len;
}

/* ---- the solver: breadth first over pushes ---- */

#define SOLVE_MAX_STATES (1u << 21)
#define SOLVE_STUCK (-1)                                    /* no way from here */
#define SOLVE_TOO_BIG (-2)

struct state {
    uint64_t box;                                           /* a bit for each floor cell (at most 64 of them) */
    uint8_t rep;                                            /* the first floor cell the keeper can reach */
    uint8_t first_box, first_dir;                           /* the first push of the way that led here */
    uint16_t depth;
};

struct solver {
    int n;                                                  /* floor cells */
    int next[64][4];                                        /* the floor cell one step on, -1 = none */
    int cell[64];
    struct state *st;
    uint32_t *table;                                        /* hash: state number + 1 */
    uint32_t count, cap;
};

static uint64_t reach(const struct solver *s, uint64_t box, int from)
{
    uint64_t seen = 1ull << from, front = seen;
    while (front) {
        int c = __builtin_ctzll(front);
        front &= front - 1;
        for (int d = 0; d < 4; d++) {
            int n = s->next[c][d];
            if (n >= 0 && !((box | seen) & 1ull << n)) {
                seen |= 1ull << n;
                front |= 1ull << n;
            }
        }
    }
    return seen;
}

/* adds the state when it is new; false = the table is full */
static bool add_state(struct solver *s, struct state v)
{
    uint64_t h = (v.box ^ (uint64_t)v.rep * 0x9e3779b97f4a7c15ull) * 0xff51afd7ed558ccdull;
    uint32_t mask = SOLVE_MAX_STATES * 2 - 1, i = (uint32_t)(h >> 32) & mask;
    while (s->table[i]) {
        const struct state *o = &s->st[s->table[i] - 1];
        if (o->box == v.box && o->rep == v.rep)
            return true;
        i = (i + 1) & mask;
    }
    if (s->count >= SOLVE_MAX_STATES)
        return false;
    if (s->count == s->cap) {
        uint32_t cap = s->cap ? s->cap * 2 : 4096;
        struct state *st = realloc(s->st, (size_t)cap * sizeof(*st));
        if (!st)
            return false;
        s->st = st;
        s->cap = cap;
    }
    s->st[s->count++] = v;
    s->table[i] = s->count;
    return true;
}

/*
 * The least number of pushes that solves the level from where it stands (0 = solved), SOLVE_STUCK or SOLVE_TOO_BIG. With pushes to make,
 * *box_cell and *dir tell the first one: the crate on that cell, that way.
 */
static int level_solve(const struct level *l, int *box_cell, int *dir)
{
    struct solver s = { 0 };
    int index[NCELL];
    for (int i = 0; i < NCELL; i++)
        index[i] = -1;
    for (int i = 0; i < NCELL; i++) {
        if (!is_floor(l, i))
            continue;
        if (s.n >= 64)
            return SOLVE_TOO_BIG;
        index[i] = s.n;
        s.cell[s.n++] = i;
    }
    uint64_t box = 0, goal = 0;
    for (int k = 0; k < s.n; k++) {
        int i = s.cell[k];
        box |= (uint64_t)l->box[i] << k;
        goal |= (uint64_t)(l->cell[i] == C_GOAL) << k;
        for (int d = 0; d < 4; d++)
            s.next[k][d] = is_floor(l, i + STEP[d]) ? index[i + STEP[d]] : -1;
    }
    if (box == goal)
        return 0;
    s.table = calloc(SOLVE_MAX_STATES * 2, sizeof(*s.table));
    int result = SOLVE_TOO_BIG;
    if (!s.table)
        return result;
    add_state(&s, (struct state){ box, (uint8_t)__builtin_ctzll(reach(&s, box, index[l->man])), 0, 0, 0 });
    bool full = false;
    uint32_t head = 0;
    for (; head < s.count && !full; head++) {
        struct state v = s.st[head];
        uint64_t can = reach(&s, v.box, v.rep);
        for (uint64_t m = v.box; m && !full; m &= m - 1) {
            int b = __builtin_ctzll(m);
            for (int d = 0; d < 4; d++) {
                int behind = s.next[b][d ^ 1], ahead = s.next[b][d];        /* d ^ 1 is the opposite way */
                if (behind < 0 || ahead < 0 || !(can & 1ull << behind) || (v.box & 1ull << ahead))
                    continue;
                struct state w = v;
                w.box = (v.box & ~(1ull << b)) | 1ull << ahead;
                w.rep = (uint8_t)__builtin_ctzll(reach(&s, w.box, b));
                w.depth = (uint16_t)(v.depth + 1);
                if (!v.depth) {
                    w.first_box = (uint8_t)b;
                    w.first_dir = (uint8_t)d;
                }
                if (w.box == goal) {
                    if (box_cell)
                        *box_cell = s.cell[w.first_box];
                    if (dir)
                        *dir = w.first_dir;
                    result = w.depth;
                    goto done;
                }
                if (!add_state(&s, w)) {
                    full = true;
                    break;
                }
            }
        }
    }
    if (!full)
        result = SOLVE_STUCK;
done:
    free(s.st);
    free(s.table);
    return result;
}

/* ================================================================ the window ================================================================ */

#define STAT_H 24
#define WALK_MS 110                                         /* between the steps of a walk asked with the mouse */
#define SLIDE_MS 100
#define LIST_COLS 6

enum prompt { P_NONE, P_SOLVED, P_LEVELS, P_HELP };
enum { B_PREV, B_NEXT, B_LIST, B_RESTART, B_UNDO, B_HINT, B_HELP, B_COUNT };
enum { S_WALL, S_FLOOR, S_GOAL, S_BOX, S_DONE, S_MAN, S_COUNT };

struct app {
    struct wlwin win;
    struct level l;
    int index;
    int best_moves[64], best_pushes[64];                    /* of each level, 0 = not solved */
    double px, py;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    uint8_t queue[NCELL];                                   /* the steps still to walk */
    int nqueue, qat;
    int64_t next_step;
    int slide_dir;                                          /* the last step, for the sliding picture: -1 = none */
    bool slide_push;
    int64_t slide_t0, frame_ms;
    int hint_box, hint_dir;
    int64_t hint_until;
    char msg[200];
    int64_t msg_ms;
    uint32_t *sprite[S_COUNT];
    int ssize;
    uint32_t settings;
    int ox, oy, cell;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

static void sound(struct app *a, const char *name)
{
    if (!a->settings || !a->win.c)
        return;
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "card-sound" }, { .s = name });
    wlc_flush(a->win.c);
}

/* ---- the files ---- */

static void conf_path(char *out, size_t n, const char *file)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/%s", x, file);
    else
        snprintf(out, n, "%s/.config/mellagui/%s", h && *h ? h : ".", file);
}

static FILE *conf_write(const char *file)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path), file);
    for (char *p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
    }
    return fopen(path, "w");
}

static void progress_load(struct app *a)
{
    char path[PATH_MAX], line[128];
    conf_path(path, sizeof(path), "sokoban.conf");
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        int n, m, p;
        if (sscanf(line, "level = %d", &n) == 1)
            a->index = LM_CLAMP(n - 1, 0, NLEVELS - 1);
        else if (sscanf(line, "best %d = %d %d", &n, &m, &p) == 3 && n >= 1 && n <= NLEVELS && m > 0) {
            a->best_moves[n - 1] = m;
            a->best_pushes[n - 1] = p;
        }
    }
    fclose(f);
}

static void progress_save(const struct app *a)
{
    FILE *f = conf_write("sokoban.conf");
    if (!f)
        return;
    fprintf(f, "level = %d\n", a->index + 1);
    for (int i = 0; i < NLEVELS; i++)
        if (a->best_moves[i])
            fprintf(f, "best %d = %d %d\n", i + 1, a->best_moves[i], a->best_pushes[i]);
    fclose(f);
}

static void tried_save(const struct app *a)
{
    FILE *f = conf_write("sokoban.save");
    if (!f)
        return;
    fprintf(f, "%d %s\n", a->index + 1, a->l.nhist && !level_solved(&a->l) ? a->l.hist : "-");
    fclose(f);
}

/* the steps of the saved try, when it is of this level (a step that cannot be made ends it) */
static void tried_load(struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path), "sokoban.save");
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    int n = 0;
    static char hist[MAX_HIST + 2];
    if (fscanf(f, "%d %4000s", &n, hist) == 2 && n == a->index + 1) {
        for (const char *c = hist; *c; c++) {
            const char *d = strchr(DIR_CHAR, *c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
            if (!d || !level_step(&a->l, (int)(d - DIR_CHAR)))
                break;
        }
    }
    fclose(f);
}

/* ---- the game ---- */

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

static void calm(struct app *a)
{
    a->nqueue = a->qat = 0;
    a->slide_dir = -1;
    a->hint_until = 0;
}

static void go_level(struct app *a, int index)
{
    a->index = (index + NLEVELS) % NLEVELS;
    level_load(&a->l, a->index);
    calm(a);
    a->msg[0] = 0;
    a->prompt = P_NONE;
    progress_save(a);
    tried_save(a);
    a->win.redraw = true;
}

static bool step(struct app *a, int d)
{
    if (level_solved(&a->l))
        return false;
    int r = level_step(&a->l, d);
    if (!r)
        return false;
    a->hint_until = 0;
    a->slide_dir = lm_metrics.animation_ms > 0 ? d : -1;
    a->slide_push = r == 2;
    a->slide_t0 = now_ms();
    if (r == 2)
        sound(a, "draw");
    if (level_solved(&a->l)) {
        a->nqueue = 0;
        int i = a->index;
        if (!a->best_moves[i] || a->l.nhist < a->best_moves[i]) {
            a->best_moves[i] = a->l.nhist;
            a->best_pushes[i] = a->l.pushes;
        }
        progress_save(a);
        sound(a, "win");
        open_prompt(a, P_SOLVED);
    }
    tried_save(a);
    a->win.redraw = true;
    return true;
}

static void do_undo(struct app *a)
{
    calm(a);
    if (!level_undo(&a->l)) {
        say(a, "Nothing to take back");
        return;
    }
    a->prompt = P_NONE;
    a->msg[0] = 0;
    tried_save(a);
    a->win.redraw = true;
}

static void do_hint(struct app *a)
{
    calm(a);
    int box = 0, dir = 0, n = level_solve(&a->l, &box, &dir);
    if (n > 0) {
        a->hint_box = box;
        a->hint_dir = dir;
        a->hint_until = now_ms() + 4000;
        say(a, "Push the marked crate the way of the arrow (%d pushes to go at best)", n);
    } else if (n == SOLVE_STUCK) {
        say(a, "From here the level can no longer be solved: take steps back (U) or start again (R)");
        sound(a, "no");
    } else if (n == SOLVE_TOO_BIG) {
        say(a, "Too much to look through from here");
    }
}

static void click_cell(struct app *a, int c)
{
    if (c < 0 || level_solved(&a->l))
        return;
    calm(a);
    for (int d = 0; d < 4; d++) {
        if (a->l.man + STEP[d] == c && a->l.box[c]) {
            if (!step(a, d))
                sound(a, "no");
            return;
        }
    }
    int n = level_path(&a->l, c, a->queue, NCELL);
    if (n > 0) {
        a->nqueue = n;
        a->next_step = now_ms();
    }
}

/* ---- the pictures ---- */

static uint32_t *sprite_make(int kind, int size)
{
    uint32_t *img = malloc((size_t)size * (size_t)size * 4);
    if (!img)
        return NULL;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            float x = ((float)i + 0.5f) / (float)size - 0.5f, y = ((float)j + 0.5f) / (float)size - 0.5f, aa = 1.0f / (float)size;
            struct ca_px p = { 0, 0, 0, 0 };
            float all = ca_rbox(x, y, 0, 0, 0.5f, 0.5f, 0);
            if (kind == S_WALL) {                           /* bricks: two courses, the joints shifted */
                ca_lay(&p, all, aa, 0x5a3526u, 1);
                for (int row = 0; row < 3; row++) {
                    float cy = -0.333f + 0.333f * (float)row, shift = row % 2 ? 0.25f : 0.0f;
                    for (int k = -1; k <= 1; k++) {
                        float d = ca_rbox(x, y, (float)k * 0.5f + shift, cy, 0.232f, 0.145f, 0.02f);
                        ca_lay(&p, d, aa, 0xa8553au, 1);
                        if (d < 0 && y < cy - 0.1f)
                            ca_over(&p, 1, 0xc9714fu, 1);
                    }
                }
            } else if (kind == S_FLOOR || kind == S_GOAL) {
                ca_lay(&p, all, aa, 0x3a4150u, 1);
                ca_lay(&p, ca_rbox(x, y, 0, 0, 0.485f, 0.485f, 0.03f), aa, 0x454d5eu, 1);
                if (kind == S_GOAL) {
                    float d = fabsf(x) + fabsf(y) - 0.2f;
                    ca_lay(&p, d, aa, 0xffd43bu, 1);
                    ca_lay(&p, d + 0.085f, aa, 0x454d5eu, 1);
                }
            } else if (kind == S_BOX || kind == S_DONE) {   /* a crate: a frame and two braces */
                uint32_t dark = kind == S_BOX ? 0x7a4a17u : 0x1d6b35u, wood = kind == S_BOX ? 0xc98a3cu : 0x46a85eu, lit = kind == S_BOX ? 0xe0a95au : 0x6fd089u;
                float d = ca_rbox(x, y, 0, 0, 0.43f, 0.43f, 0.07f);
                ca_lay(&p, ca_rbox(x, y, 0.03f, 0.04f, 0.43f, 0.43f, 0.07f), aa * 3, 0x000000u, 0.35f);
                ca_lay(&p, d, aa, dark, 1);
                ca_lay(&p, d + 0.03f, aa, wood, 1);
                float inner = ca_rbox(x, y, 0, 0, 0.3f, 0.3f, 0.02f);
                ca_lay(&p, inner, aa, dark, 1);
                ca_lay(&p, inner + 0.025f, aa, lit, 1);
                if (inner < -0.02f) {
                    ca_lay(&p, ca_seg(x, y, -0.3f, -0.3f, 0.3f, 0.3f) - 0.055f, aa, dark, 1);
                    ca_lay(&p, ca_seg(x, y, -0.3f, -0.3f, 0.3f, 0.3f) - 0.032f, aa, wood, 1);
                }
                for (int k = 0; k < 4; k++)
                    ca_lay(&p, ca_circle(x, y, k % 2 ? 0.36f : -0.36f, k / 2 ? 0.36f : -0.36f, 0.025f), aa, dark, 1);
            } else {                                        /* the keeper, seen from the front */
                ca_lay(&p, ca_circle(x, y * 3.0f, 0, 1.18f, 0.3f), aa * 3, 0x000000u, 0.35f);
                ca_lay(&p, ca_rbox(x, y, -0.11f, 0.33f, 0.07f, 0.1f, 0.04f), aa, 0x23262eu, 1);
                ca_lay(&p, ca_rbox(x, y, 0.11f, 0.33f, 0.07f, 0.1f, 0.04f), aa, 0x23262eu, 1);
                ca_lay(&p, ca_seg(x, y, -0.2f, 0.06f, -0.3f, 0.2f) - 0.055f, aa, 0x2a62b8u, 1);
                ca_lay(&p, ca_seg(x, y, 0.2f, 0.06f, 0.3f, 0.2f) - 0.055f, aa, 0x2a62b8u, 1);
                ca_lay(&p, ca_rbox(x, y, 0, 0.14f, 0.2f, 0.18f, 0.1f), aa, 0x3b7ddcu, 1);
                ca_lay(&p, ca_circle(x, y, 0, -0.14f, 0.19f), aa, 0xf2cfaeu, 1);
                ca_lay(&p, ca_circle(x, y, -0.07f, -0.12f, 0.028f), aa, 0x23262eu, 1);
                ca_lay(&p, ca_circle(x, y, 0.07f, -0.12f, 0.028f), aa, 0x23262eu, 1);
                ca_lay(&p, ca_seg(x, y, -0.05f, -0.035f, 0.05f, -0.035f) - 0.014f, aa, 0x9a4a3au, 1);
                float cap = fmaxf(ca_circle(x, y, 0, -0.2f, 0.2f), y + 0.22f);
                ca_lay(&p, cap, aa, 0xd9480fu, 1);
                ca_lay(&p, ca_rbox(x, y, 0, -0.22f, 0.25f, 0.03f, 0.03f), aa, 0xb53a0au, 1);
            }
            uint32_t al = (uint32_t)(ca_clamp(p.a, 0, 1) * 255 + 0.5f);
            img[j * size + i] = al ? al << 24 | (uint32_t)ca_clamp(p.r / p.a, 0, 255) << 16 | (uint32_t)ca_clamp(p.g / p.a, 0, 255) << 8 |
                                     (uint32_t)ca_clamp(p.b / p.a, 0, 255) : 0;
        }
    }
    return img;
}

static void sprites_free(struct app *a)
{
    for (int i = 0; i < S_COUNT; i++) {
        free(a->sprite[i]);
        a->sprite[i] = NULL;
    }
}

static void put_sprite(struct app *a, int kind, int x, int y)
{
    if (!a->sprite[kind])
        a->sprite[kind] = sprite_make(kind, a->ssize);
    if (a->sprite[kind])
        wlwin_blit_px_over(&a->win, x, y, a->sprite[kind], a->ssize, a->ssize, a->ssize);
}

static void geometry(struct app *a)
{
    int aw = a->win.bw - WLRAIL_W - 24, ah = a->win.bh - STAT_H - 24 - 24;
    a->cell = LM_CLAMP(LM_MIN(aw / LM_MAX(1, a->l.w), ah / LM_MAX(1, a->l.h)), 20, 80);
    a->ox = WLRAIL_W + 12 + (aw - a->cell * a->l.w) / 2;
    a->oy = 12 + (ah - a->cell * a->l.h) / 2;
}

static void arrow(struct wlwin *w, int cx, int cy, int d, int len)
{
    int dx = d == 0 ? -1 : d == 1 ? 1 : 0, dy = d == 2 ? -1 : d == 3 ? 1 : 0;
    int ex = cx + dx * len, ey = cy + dy * len, side = len / 2;
    wlrail_line(w, cx, cy, ex, ey, 5, 0xffffffu);
    wlrail_line(w, ex, ey, ex - dx * side + dy * side, ey - dy * side + dx * side, 5, 0xffffffu);
    wlrail_line(w, ex, ey, ex - dx * side - dy * side, ey - dy * side - dx * side, 5, 0xffffffu);
}

static void paint_room(struct app *a)
{
    struct wlwin *w = &a->win;
    geometry(a);
    int c = a->cell, size = c * wlwin_scale(w);
    if (size != a->ssize) {
        sprites_free(a);
        a->ssize = size;
    }
    int64_t now = now_ms();
    double slide = 0;                                       /* how much of the last step is still to be shown */
    if (a->slide_dir >= 0 && now - a->slide_t0 < SLIDE_MS)
        slide = 1.0 - (double)(now - a->slide_t0) / SLIDE_MS;
    for (int y = 0; y < a->l.h; y++) {
        for (int x = 0; x < a->l.w; x++) {
            int i = y * SIDE + x;
            if (a->l.cell[i] != C_OUT)
                put_sprite(a, a->l.cell[i] == C_WALL ? S_WALL : a->l.cell[i] == C_GOAL ? S_GOAL : S_FLOOR, a->ox + x * c, a->oy + y * c);
        }
    }
    int sdx = a->slide_dir == 0 ? -1 : a->slide_dir == 1 ? 1 : 0, sdy = a->slide_dir == 2 ? -1 : a->slide_dir == 3 ? 1 : 0;
    int offx = (int)(-sdx * slide * c), offy = (int)(-sdy * slide * c);
    for (int i = 0; i < NCELL; i++) {
        if (!a->l.box[i])
            continue;
        bool moving = a->slide_push && a->slide_dir >= 0 && i == a->l.man + STEP[a->slide_dir];
        put_sprite(a, a->l.cell[i] == C_GOAL ? S_DONE : S_BOX, a->ox + i % SIDE * c + (moving ? offx : 0), a->oy + i / SIDE * c + (moving ? offy : 0));
    }
    put_sprite(a, S_MAN, a->ox + a->l.man % SIDE * c + offx, a->oy + a->l.man / SIDE * c + offy);
    if (a->hint_until > now)
        arrow(w, a->ox + a->hint_box % SIDE * c + c / 2, a->oy + a->hint_box / SIDE * c + c / 2, a->hint_dir, c * 2 / 3);
}

static int solved_count(const struct app *a)
{
    int n = 0;
    for (int i = 0; i < NLEVELS; i++)
        n += a->best_moves[i] > 0;
    return n;
}

static void ic_prev(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx + 3, cy - 6, cx - 3, cy, 3, c);
    wlrail_line(w, cx - 3, cy, cx + 3, cy + 6, 3, c);
}

static void ic_next(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlrail_line(w, cx - 3, cy - 6, cx + 3, cy, 3, c);
    wlrail_line(w, cx + 3, cy, cx - 3, cy + 6, 3, c);
}

static void ic_list(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++)
            wlwin_fill(w, cx - 7 + i * 6, cy - 7 + j * 6, 4, 4, c);
}

static void ic_restart(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;                                               /* an arrow round in a circle */
    static const int8_t at[7][2] = { { 3, -5 }, { 6, 0 }, { 3, 5 }, { -3, 5 }, { -6, 0 }, { -4, -4 }, { 0, -6 } };
    for (int i = 0; i + 1 < 7; i++)
        wlrail_line(w, cx + at[i][0], cy + at[i][1], cx + at[i + 1][0], cy + at[i + 1][1], 2, c);
    wlrail_line(w, cx + 1, cy - 6, cx - 3, cy - 9, 2, c);
    wlrail_line(w, cx + 1, cy - 6, cx - 3, cy - 2, 2, c);
}

static void ic_undo(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 4, cy - 5, 9, 2, c);
    wlrail_line(w, cx + 5, cy - 4, cx + 7, cy + 1, 2, c);
    wlrail_line(w, cx + 7, cy + 1, cx + 3, cy + 5, 2, c);
    wlrail_line(w, cx - 4, cy - 4, cx - 1, cy - 8, 2, c);
    wlrail_line(w, cx - 4, cy - 4, cx - 1, cy, 2, c);
}

static void ic_hint(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 5, cy - 8, 10, 10, 5, c);
    wlwin_fill(w, cx - 3, cy + 2, 6, 2, c);
    wlwin_fill(w, cx - 2, cy + 5, 4, 2, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "Previous level  P", "Next level  N", "Levels  L", "Start again  R", "Take a step back  U", "Show the next push  H", "Help  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_prev, ic_next, ic_list, ic_restart, ic_undo, ic_hint, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_purple, lm_theme.btn_green, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue_lit, lm_theme.btn_blue_lit, lm_theme.btn_purple_lit, lm_theme.btn_green_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO || i == B_RESTART) && !a->l.nhist;
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = idle, .gap = i == B_RESTART, .bottom = i == B_HELP };
    }
}

static const char *const HELP_LINES[] = {
    "Push every crate onto a marked place (the yellow diamonds).",
    "A crate can be pushed, never pulled, and one at a time.",
    "Arrows or W A S D walk and push. A click on the floor",
    "walks there; a click on a crate beside you pushes it.",
    "U takes a step back, R starts the level again.",
    "H shows the next push, or says that it is too late.",
    "N and P change the level, L shows them all.",
};

/* the card's frame and, for the list of levels, the place of its k-th button */
static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    *nb = a->prompt == P_SOLVED ? 2 : 1;
    int rows = (NLEVELS + LIST_COLS - 1) / LIST_COLS;
    c->w = LM_MIN(a->prompt == P_HELP ? 540 : 440, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 235 : a->prompt == P_LEVELS ? 40 + rows * 34 + 50 : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void list_rect(const struct wlcard *c, int k, int *x, int *y, int *w, int *h)
{
    *w = (c->w - 2 * WLCARD_PAD - (LIST_COLS - 1) * 6) / LIST_COLS;
    *h = 28;
    *x = c->x + WLCARD_PAD + k % LIST_COLS * (*w + 6);
    *y = c->y + 40 + k / LIST_COLS * 34;
}

static int list_at(const struct wlcard *c, double px, double py)
{
    for (int k = 0; k < NLEVELS; k++) {
        int x, y, w, h;
        list_rect(c, k, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h)
            return k;
    }
    return -1;
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    char title[64], line[160] = "", line2[120] = "";
    snprintf(title, sizeof(title), "%s", a->prompt == P_SOLVED ? "Level solved!" : a->prompt == P_LEVELS ? "Levels" : "How to play");
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    const char *labels[2] = { "Close", "Next level" };
    uint32_t cols[2] = { lm_theme.btn_grey, lm_theme.btn_green };
    if (a->prompt == P_SOLVED) {
        snprintf(line, sizeof(line), "%d steps, %d pushes.", a->l.nhist, a->l.pushes);
        snprintf(line2, sizeof(line2), "It can be done with %d pushes.", SOKO_LEVELS[a->index].pushes);
    } else if (a->prompt == P_LEVELS) {
        for (int k = 0; k < NLEVELS; k++) {
            int x, y, bw, bh;
            char num[8];
            list_rect(&c, k, &x, &y, &bw, &bh);
            wlwin_round_fill(w, x, y, bw, bh, 9, k == a->index ? lm_theme.accent : a->best_moves[k] ? lm_theme.btn_green : lm_theme.btn_grey);
            snprintf(num, sizeof(num), "%d", k + 1);
            wlwin_text(w, x + (bw - lm_font_text_width(num)) / 2, y + (bh - LM_FONT_H) / 2, num, 1, lm_theme.on_colour, 0);
        }
    } else {
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + (int)i * (LM_FONT_H + 4), HELP_LINES[i], 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    if (line[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    if (line2[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line2, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    enum prompt p = a->prompt;
    a->prompt = P_NONE;
    a->win.redraw = true;
    if (p == P_SOLVED && which == 1)
        go_level(a, a->index + 1);
}

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "state level=%d moves=%d pushes=%d solved=%d nsolved=%d prompt=%d man=%d walking=%d\n", a->index + 1, a->l.nhist, a->l.pushes, level_solved(&a->l),
            solved_count(a), (int)a->prompt, a->l.man, a->qat < a->nqueue);
    fprintf(f, "grid %d %d %d %d %d\n", a->ox, a->oy, a->cell, a->l.w, a->l.h);
    fprintf(f, "hist %s\n", a->l.hist);
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        for (int k = 0; k < nb; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, nb, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
        for (int k = 0; a->prompt == P_LEVELS && k < NLEVELS; k++) {
            int x, y, bw, bh;
            list_rect(&c, k, &x, &y, &bw, &bh);
            fprintf(f, "lev %d %d %d %d %d\n", k + 1, x, y, bw, bh);
        }
    }
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    paint_room(a);
    int y = w->bh - STAT_H;
    if (a->msg[0])
        wlwin_text(w, WLRAIL_W + 12, y - 20, a->msg, 1, 0xfff3bfu, w->bw - WLRAIL_W - 24);
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[200], best[64] = "";
    if (a->best_moves[a->index])
        snprintf(best, sizeof(best), "   Your best %d steps, %d pushes", a->best_moves[a->index], a->best_pushes[a->index]);
    snprintf(line, sizeof(line), "Level %d of %d   Steps %d   Pushes %d (least %d)   Solved %d%s", a->index + 1, NLEVELS, a->l.nhist, a->l.pushes,
             SOKO_LEVELS[a->index].pushes, solved_count(a), best);
    wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, lm_theme.text_soft, w->bw - WLRAIL_W - 24);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- input ---- */

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_PREV: go_level(a, a->index - 1); break;
    case B_NEXT: go_level(a, a->index + 1); break;
    case B_LIST: open_prompt(a, P_LEVELS); break;
    case B_RESTART: go_level(a, a->index); break;
    case B_UNDO: do_undo(a); break;
    case B_HINT: do_hint(a); break;
    case B_HELP: open_prompt(a, P_HELP); break;
    default: break;
    }
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_POINTER_EVT_ENTER) {
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        return;
    }
    if (op == LM_WL_POINTER_EVT_LEAVE) {
        a->hover = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
    }
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        int k = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
        if (op == LM_WL_POINTER_EVT_MOTION) {
            if (!wlcard_drag_motion(&a->win, &c, a->px, a->py) && k != a->pc_hover) {
                a->pc_hover = k;
                w->redraw = true;
            }
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
            if (args[3].u == 1) {
                int lv = a->prompt == P_LEVELS ? list_at(&c, a->px, a->py) : -1;
                if (lv >= 0)
                    go_level(a, lv);
                else if (k >= 0)
                    a->pc_down = k;
                else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py))
                    a->prompt = P_NONE;
            } else {
                wlcard_drag_release(&a->win);
                int down = a->pc_down;
                a->pc_down = -1;
                if (down >= 0 && down == k)
                    card_accept(a, k);
            }
            w->redraw = true;
        }
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        int hover = wlrail_at(&L, a->px, a->py);
        if (hover != a->hover) {
            a->hover = hover;
            w->redraw = true;
        }
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    if (args[3].u != 1) {
        wlrail_release(&a->ran);
    } else if (args[2].u == 272) {
        int bi = wlrail_at(&L, a->px, a->py);
        if (bi >= 0) {
            wlrail_press(&a->ran, bi, now_ms());
            if (!L.it[bi].idle)
                press_button(a, bi);
        } else if (a->cell && a->px >= a->ox && a->py >= a->oy && a->px < a->ox + a->l.w * a->cell && a->py < a->oy + a->l.h * a->cell) {
            click_cell(a, (int)((a->py - a->oy) / a->cell) * SIDE + (int)((a->px - a->ox) / a->cell));
        }
    }
    w->redraw = true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape)
            card_accept(a, 0);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_accept(a, a->prompt == P_SOLVED ? 1 : 0);
        else if (c == 'u' && a->prompt == P_SOLVED)
            do_undo(a);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'z')
            do_undo(a);
        else if (c == 'q')
            w->running = false;
        return;
    }
    int d = ks == LM_KS_Left || c == 'a' ? 0 : ks == LM_KS_Right || c == 'd' ? 1 : ks == LM_KS_Up || c == 'w' ? 2 : ks == LM_KS_Down || c == 's' ? 3 : -1;
    if (d >= 0) {
        calm(a);
        step(a, d);
    } else if (c == 'u' || ks == LM_KS_BackSpace) {
        do_undo(a);
    } else if (c == 'r') {
        press_button(a, B_RESTART);
    } else if (c == 'n') {
        press_button(a, B_NEXT);
    } else if (c == 'p') {
        press_button(a, B_PREV);
    } else if (c == 'l') {
        press_button(a, B_LIST);
    } else if (c == 'h') {
        press_button(a, B_HINT);
    } else if (ks == LM_KS_F1) {
        press_button(a, B_HELP);
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    (void)version;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    static struct level l, first;
    for (int i = 0; i < NLEVELS && bad < 5; i++) {          /* every level is solved by following the solver push by push */
        CHECK(level_load(&l, i), "level %d cannot be read", i + 1);
        first = l;
        int floor = 0;
        for (int c = 0; c < NCELL; c++) {
            floor += is_floor(&l, c);
            if (is_floor(&l, c))
                CHECK(c % SIDE > 0 && c % SIDE < SIDE - 1 && c >= SIDE && l.cell[c - 1] != C_OUT && l.cell[c + 1] != C_OUT && l.cell[c - SIDE] != C_OUT &&
                      l.cell[c + SIDE] != C_OUT, "level %d: a floor without a wall beside it", i + 1);
        }
        CHECK(floor <= 64 && !level_solved(&l), "level %d: %d floor cells, or solved at the start", i + 1, floor);
        int box = 0, dir = 0, n = level_solve(&l, &box, &dir);
        CHECK(n == SOKO_LEVELS[i].pushes, "level %d: %d pushes, %d stated", i + 1, n, SOKO_LEVELS[i].pushes);
        for (int left = n; left > 0; left--) {
            CHECK(level_solve(&l, &box, &dir) == left, "level %d: %d pushes to go", i + 1, left);
            uint8_t path[NCELL];
            int stand = box - STEP[dir], len = stand == l.man ? 0 : level_path(&l, stand, path, NCELL);
            CHECK(len >= 0, "level %d: the keeper cannot get behind the crate", i + 1);
            for (int k = 0; k < len; k++)
                level_step(&l, path[k]);
            CHECK(level_step(&l, dir) == 2, "level %d: the push of the solver cannot be made", i + 1);
            if (bad)
                break;
        }
        CHECK(level_solved(&l) && l.pushes == n, "level %d is not solved at the end", i + 1);
        while (level_undo(&l))
            ;
        CHECK(l.man == first.man && !memcmp(l.box, first.box, sizeof(l.box)) && !l.pushes, "level %d: undo does not lead back", i + 1);
    }
    memset(&l, 0, sizeof(l));                               /* a crate in a corner that is not its place: no way */
    for (int x = 1; x <= 4; x++)
        l.cell[SIDE + x] = x == 4 ? C_GOAL : C_FLOOR;
    l.box[SIDE + 1] = 1;
    l.man = SIDE + 2;
    CHECK(level_solve(&l, NULL, NULL) == SOLVE_STUCK, "a stuck crate");
    printf("mellagui-sokoban selftest %s (%d levels)\n", bad ? "FAILED" : "ok", NLEVELS);
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 860, win_h = 660, level = 0;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--level") && v) {
            level = LM_CLAMP(atoi(v), 1, NLEVELS);
            i++;
        } else if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-sokoban [--level N] [--size WxH] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_SOKOBAN_DUMP");
    static struct app a;
    a.hover = -1;
    a.pc_hover = a.pc_down = -1;
    a.slide_dir = -1;
    progress_load(&a);
    if (level) {
        a.index = level - 1;
        progress_save(&a);
    }
    level_load(&a.l, a.index);
    tried_load(&a);
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-sokoban", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Sokoban", "mellagui.sokoban", win_w, win_h, 560, 460) < 0)
        return 1;
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int64_t now = now_ms();
        int64_t wake[3] = { a.slide_dir >= 0 ? now + 16 : 0, a.qat < a.nqueue ? a.next_step : 0, a.hint_until };
        for (int k = 0; k < 3; k++) {
            if (!wake[k])
                continue;
            int left = (int)LM_MAX(1, wake[k] - now);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        if (!wlwin_step(&a.win, timeout))
            break;
        now = now_ms();
        if (a.qat < a.nqueue && now >= a.next_step && a.prompt == P_NONE) {
            a.next_step = now + WALK_MS;
            if (!step(&a, a.queue[a.qat++]))
                a.nqueue = a.qat = 0;
        }
        if (a.slide_dir >= 0 && (now - a.frame_ms >= 15 || now - a.slide_t0 >= SLIDE_MS)) {
            a.frame_ms = now;
            if (now - a.slide_t0 >= SLIDE_MS)
                a.slide_dir = -1;
            a.win.redraw = true;
        }
        if (a.hint_until && now >= a.hint_until) {
            a.hint_until = 0;
            a.msg[0] = 0;
            a.win.redraw = true;
        }
    }
    sprites_free(&a);
    wlwin_destroy(&a.win);
    return 0;
}
