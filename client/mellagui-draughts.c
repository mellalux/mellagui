/* mellagui-draughts - draughts (the Estonian "kabe": 64 squares, the rules of Russian draughts) against the computer or a friend.
 *
 * The rules are client/draughts.[ch], the search client/draughtsai.[ch]; this file is the window: the board, the pointer and the keys, the
 * engine in a thread of its own, the cards, the results, the test dump.  Built like mellagui-chess.
 *
 *   mellagui-draughts [--level 0..7] [--black|--white] [--fen FEN] [--size WxH] [--delay MS] | --selftest | --sheet FILE.ppm [SIZE]
 *
 * Level 0 = two players on one screen, 1..7 = the engine (drai_level).  A move: drag the piece, or click it and then the square where it
 * ends; when two captures end on the same square, the squares it lands on are clicked one by one (a capture that goes one way only is
 * finished by itself).  The arrow keys and Enter do the same.  N new game, U / Backspace take a move back, H a hint, F turn the board,
 * L / 0..7 the level, A (--level ai) Claude (Settings > Assistant; a billed request a move, a failed one is asked again only by R), F1 the keys.  The engine thinks in a thread and answers after at least --delay ms, so a move can be seen.
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "draughts.h"
#include "draughtsai.h"
#include "aiconf.h"
#include "askclaude.h"
#include "font.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wlwin.h"
#include "cliutil.h"
#include "../src/lang.h"

#define STAT_H 24
#define LABEL 18                                            /* the room for the file letters and rank numbers */
#define PANEL_W 230
#define DRAG_PX 5
#define HINT_MS 1200
#define HINT_SHOW_MS 12000

/* a wooden board, the same whatever the theme */
#define SQ_LIGHT 0xf0d9b5u
#define SQ_DARK 0xb58863u
#define SQ_LAST 0xcdaa5au
#define SQ_SEL 0x8fb35au
#define SQ_PATH 0xa9bd6eu
#define SQ_HINT 0x6f9fd0u
#define CROWN 0xe8b931u

#define LEVEL_CLAUDE (drai_level_count() + 1)                 /* above the computer's levels: every move is a billed request */

enum prompt { P_NONE, P_NEW, P_OVER, P_HELP };
enum { B_NEW, B_UNDO, B_HINT, B_FLIP, B_LEVEL, B_HELP, B_COUNT };

struct stats {
    int played, won, drawn, lost;
    int level;                                              /* 0 = two players */
    int human;                                              /* DR_WHITE or DR_BLACK */
};

/* The engine's thread: it gets a copy of the position and the keys of the game, and says when it is done. */
struct think {
    pthread_t th;
    bool started;
    int mode;                                               /* 0 = a move to play, 1 = a hint */
    int ticket;
    int done;                                               /* atomic */
    int depth;                                              /* atomic */
    struct dr_pos pos;
    uint64_t *hist;
    int nhist;
    struct drai_limits lim;
    struct drai_result res;
    int64_t t0;
};

struct app {
    struct wlwin win;
    struct dr_game g;
    struct drai *ai;
    int human;                                              /* the side the person plays; -1 = both (two players) */
    int level;
    bool flipped;
    int sel;                                                /* the selected square, -1 none */
    uint8_t part[DR_MAX_PATH];                              /* the squares of a capture clicked so far */
    int npart;
    int kb;                                                 /* the keyboard's square, -1 none */
    struct dr_move legal[DR_MAX_MOVES];
    int nlegal;
    bool pressed, dragging, was_selected;
    int drag_from;
    double px, py, press_x, press_y;
    bool has_pointer;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    struct think tk;
    int ticket;
    struct dr_move hint;
    bool has_hint;
    int64_t hint_ms;
    int delay_ms;
    bool banked;
    struct askclaude *cc;                                   /* the request that runs */
    bool cc_failed;                                         /* not asked again by itself: R */
    int cc_secs;
    int64_t cc_t0;
    char comment[ASKCLAUDE_COMMENT + 1];                    /* what Claude said with its last move */
    char msg[160];
    int64_t msg_ms;
    struct stats st;
    uint32_t settings;
    int64_t last_sound_ms;
    int mtop;                                               /* the move list: its first row shown, -1 = follow the newest */
    int msb_grab;
    uint32_t *spr[2][2];                                    /* [colour][king] at the size of a square (buffer pixels) */
    int sprsz;
    const char *start_fen;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

#define COL_BAR (lm_theme.bar)
#define COL_TEXT (lm_theme.text_soft)
#define COL_DIM (lm_theme.text_dim)
#define COL_ACCENT (lm_theme.accent)

static void say(struct app *a, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(a->msg, sizeof(a->msg), fmt, ap);
    va_end(ap);
    a->msg_ms = now_ms();
    a->win.redraw = true;
}

/* The compositor plays the sounds (write-only setting card-sound); the card game's are borrowed: place = a move, draw = a capture, win / no = the end. */
static void sound(struct app *a, const char *name)
{
    int64_t now = now_ms();
    if (!a->settings || !a->win.c || (now - a->last_sound_ms < 90 && strcmp(name, "win") && strcmp(name, "no")))
        return;
    a->last_sound_ms = now;
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "card-sound" }, { .s = name });
    wlc_flush(a->win.c);
}

/* ---- the file with the results ---- */

static void stats_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/draughts.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/draughts.conf", h && *h ? h : ".");
}

static void stats_load(struct stats *s)
{
    memset(s, 0, sizeof(*s));
    s->level = 3;
    s->human = DR_WHITE;
    char path[PATH_MAX];
    stats_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "played = %d", &v) == 1) s->played = v;
        else if (sscanf(line, "won = %d", &v) == 1) s->won = v;
        else if (sscanf(line, "drawn = %d", &v) == 1) s->drawn = v;
        else if (sscanf(line, "lost = %d", &v) == 1) s->lost = v;
        else if (sscanf(line, "level = %d", &v) == 1) s->level = LM_CLAMP(v, 0, LEVEL_CLAUDE);
        else if (sscanf(line, "side = %d", &v) == 1) s->human = v == 1 ? DR_BLACK : DR_WHITE;
    }
    fclose(f);
}

static void stats_save(const struct stats *s)
{
    char path[PATH_MAX], dir[PATH_MAX];
    stats_path(path, sizeof(path));
    snprintf(dir, sizeof(dir), "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        for (char *p = dir + 1; *p; p++)
            if (*p == '/') {
                *p = 0;
                mkdir(dir, 0700);
                *p = '/';
            }
        mkdir(dir, 0700);
    }
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "played = %d\nwon = %d\ndrawn = %d\nlost = %d\nlevel = %d\nside = %d\n", s->played, s->won, s->drawn, s->lost, s->level,
            s->human == DR_BLACK ? 1 : 0);
    fclose(f);
}

static const char *level_name(int level)
{
    return level == 0 ? tr("Two players") : level == LEVEL_CLAUDE ? tr("Claude") : tr(drai_level_name(level));
}

/* ---- the geometry: the board has 8 x 8 squares, the pieces stand on the dark ones ---- */

struct lay {
    int cs, bx, by;                                         /* a square's edge, the board's top left corner */
    bool panel;
    int px, pw;
};

static void layout(const struct app *a, struct lay *L)
{
    int W = a->win.bw - WLRAIL_W, H = a->win.bh - STAT_H;
    int availh = H - 16 - LABEL, availw = W - 16 - LABEL;
    int cs_panel = LM_MIN(availh / 8, (availw - PANEL_W - 18) / 8), cs_full = LM_MIN(availh / 8, availw / 8);
    L->panel = cs_panel >= 40;
    L->cs = LM_MAX(16, L->panel ? cs_panel : cs_full);
    L->pw = L->panel ? PANEL_W : 0;
    int total = LABEL + 8 * L->cs + (L->panel ? 18 + L->pw : 0);
    int x0 = WLRAIL_W + LM_MAX(0, (W - total) / 2);
    L->bx = x0 + LABEL;
    L->by = LM_MAX(8, (H - LABEL - 8 * L->cs) / 2);
    L->px = L->bx + 8 * L->cs + 18;
}

/* the top left corner of a board cell (file, rank) */
static void cell_xy(const struct lay *L, bool flipped, int f, int r, int *x, int *y)
{
    int col = flipped ? 7 - f : f, row = flipped ? r : 7 - r;
    *x = L->bx + col * L->cs;
    *y = L->by + row * L->cs;
}

static void sq_xy(const struct lay *L, bool flipped, int sq, int *x, int *y)
{
    cell_xy(L, flipped, dr_file(sq), dr_rank(sq), x, y);
}

/* the dark square under a point, -1 for a light one or off the board */
static int sq_at(const struct lay *L, bool flipped, double px, double py)
{
    int col = (int)floor((px - L->bx) / L->cs), row = (int)floor((py - L->by) / L->cs);
    if (px < L->bx || py < L->by || col < 0 || col > 7 || row < 0 || row > 7)
        return -1;
    int f = flipped ? 7 - col : col, r = flipped ? row : 7 - row;
    return dr_square(f, r);
}

/* ---- the game ---- */

static bool human_turn(const struct app *a)
{
    return a->human < 0 || a->g.pos.side == a->human;
}

static enum dr_status status(const struct app *a)
{
    return dr_game_status(&a->g);
}

static void refresh_legal(struct app *a)
{
    a->nlegal = dr_gen(&a->g.pos, a->legal);
}

static bool must_take(const struct app *a)
{
    return a->nlegal > 0 && a->legal[0].taken;
}

/* the moves of the selected piece that go the way clicked so far */
static int candidates(const struct app *a, const struct dr_move **out)
{
    int n = 0;
    if (a->sel < 0)
        return 0;
    for (int i = 0; i < a->nlegal; i++) {
        const struct dr_move *m = &a->legal[i];
        if (m->from != a->sel || m->n <= a->npart)
            continue;
        if (memcmp(m->path, a->part, (size_t)a->npart))
            continue;
        out[n++] = m;
    }
    return n;
}

static bool can_move_from(const struct app *a, int sq)
{
    for (int i = 0; i < a->nlegal; i++)
        if (a->legal[i].from == sq)
            return true;
    return false;
}

/* ---- the engine's thread ---- */

static bool thinking(const struct app *a) { return (a->tk.started && a->tk.mode == 0) || a->cc; }

static void claude_stop(struct app *a)
{
    askclaude_free(a->cc);
    a->cc = NULL;
    a->cc_failed = false;
}

/* ---- what Claude is asked ---- */

static const char SYSTEM_PROMPT[] =
    "You are playing draughts against a person, in a small desktop program, by the rules of Russian draughts on 64 squares: men move forward but "
    "capture forward and backward, a king moves and captures along a whole diagonal, capturing is compulsory (any capture may be chosen) and the "
    "side that cannot move loses. Choose the strongest move you can from the list of legal moves, and check what the opponent can capture after it. "
    "With the move, write a comment to your opponent: one short, friendly sentence in English (at most 120 characters) about the position or your "
    "idea. Plain text, no emoji.";

/* the legal moves as text; `names` gets them, returns how many */
static int claude_moves(const struct dr_pos *p, struct dr_move *legal, char names[DR_MAX_MOVES][64])
{
    int n = dr_gen(p, legal);
    for (int i = 0; i < n; i++)
        dr_move_text(&legal[i], names[i], 64);
    return n;
}

static void claude_text(const struct dr_game *g, char *user, size_t size)
{
    size_t u = 0;
    char fen[256];
    dr_fen(&g->pos, fen, sizeof(fen));
    cli_addf(user, size, &u, "You play %s. It is your move.\nPosition: %s\nBoard (w = white man, W = white king, b = black man, B = black king; White moves up):\n"
        "  a b c d e f g h\n", g->pos.side == DR_WHITE ? "White" : "Black", fen);
    for (int r = 7; r >= 0; r--) {
        cli_addf(user, size, &u, "%d", r + 1);
        for (int f = 0; f < 8; f++) {
            int s = dr_square(f, r);
            cli_addf(user, size, &u, " %c", s < 0 ? ' ' : ".wWbB"[dr_at(&g->pos, s)]);
        }
        cli_addf(user, size, &u, "\n");
    }
    cli_addf(user, size, &u, "Moves of the game so far:");
    for (int i = g->n > 80 ? g->n - 80 : 0; i < g->n; i++)
        cli_addf(user, size, &u, " %s", g->ply[i].text);
    cli_addf(user, size, &u, "%s\nThe legal moves you may choose from are in the answer's schema%s.\n", g->n ? "" : " none yet",
        dr_can_capture(&g->pos, g->pos.side) ? " (all of them are captures)" : "");
}

static void claude_failed(struct app *a, const char *why)
{
    a->cc_failed = true;                                    /* never again by itself: every try costs money */
    say(a, tr("%s  (R asks again)"), why);
}

static void claude_ask(struct app *a)
{
    static struct dr_move legal[DR_MAX_MOVES];
    static char names[DR_MAX_MOVES][64], body[32768], user[8192];
    static const char *list[DR_MAX_MOVES];
    char model[96], err[160];
    snprintf(err, sizeof(err), "%s", tr("Cannot ask Claude."));
    int n = claude_moves(&a->g.pos, legal, names);
    for (int i = 0; i < n; i++)
        list[i] = names[i];
    claude_text(&a->g, user, sizeof(user));
    askclaude_model(model, sizeof(model));
    a->cc = askclaude_move_body(model, SYSTEM_PROMPT, user, list, n, body, sizeof(body)) ? askclaude_start(body, model, 180, err, sizeof(err)) : NULL;
    a->cc_t0 = now_ms();
    a->cc_secs = 0;
    a->cc_failed = false;
    a->comment[0] = 0;
    if (!a->cc)
        claude_failed(a, err);
    a->win.redraw = true;
}

static void think_info(const struct drai_result *r, void *ud)
{
    struct think *t = ud;
    __atomic_store_n(&t->depth, r->depth, __ATOMIC_RELAXED);
}

struct think_job {
    struct think *t;
    struct drai *ai;
};

static void *think_thread(void *arg)
{
    struct think_job *j = arg;
    struct think *t = j->t;
    drai_search(j->ai, &t->pos, t->hist, t->nhist, &t->lim, &t->res, think_info, t);
    __atomic_store_n(&t->done, 1, __ATOMIC_RELEASE);
    free(j);
    return NULL;
}

static void think_cancel(struct app *a)
{
    struct think *t = &a->tk;
    claude_stop(a);
    if (!t->started)
        return;
    drai_stop(a->ai);
    pthread_join(t->th, NULL);
    t->started = false;
    free(t->hist);
    t->hist = NULL;
    a->ticket++;
    a->win.redraw = true;
}

static void think_start(struct app *a, int mode)
{
    struct think *t = &a->tk;
    if (t->started)
        return;
    if (mode == 0 && a->level == LEVEL_CLAUDE) {
        claude_ask(a);
        return;
    }
    memset(&t->res, 0, sizeof(t->res));
    t->mode = mode;
    t->ticket = a->ticket;
    t->done = 0;
    t->depth = 0;
    t->pos = a->g.pos;
    t->nhist = a->g.n + 1;
    t->hist = malloc((size_t)t->nhist * sizeof(uint64_t));
    if (!t->hist)
        return;
    memcpy(t->hist, a->g.hist, (size_t)t->nhist * sizeof(uint64_t));
    memset(&t->lim, 0, sizeof(t->lim));
    if (mode == 1) {
        t->lim.time_ms = HINT_MS;
    } else {
        drai_level(a->level, &t->lim);
        if (t->lim.noise == 0)
            t->lim.noise = 4;                               /* so that the strong levels do not play the same game every time */
    }
    t->lim.seed = (uint32_t)(a->g.n * 2654435761u) ^ (uint32_t)a->g.hist[a->g.n] ^ (uint32_t)a->st.played * 40503u;
    struct think_job *j = malloc(sizeof(*j));
    if (!j) {
        free(t->hist);
        t->hist = NULL;
        return;
    }
    j->t = t;
    j->ai = a->ai;
    t->t0 = now_ms();
    if (pthread_create(&t->th, NULL, think_thread, j) != 0) {
        free(j);
        free(t->hist);
        t->hist = NULL;
        return;
    }
    t->started = true;
    a->win.redraw = true;
}

static bool engine_to_move(const struct app *a)
{
    return a->level > 0 && a->human >= 0 && a->g.pos.side != a->human && status(a) == DR_ONGOING && !a->cc && !a->cc_failed;
}

/* ---- moves ---- */

static void deselect(struct app *a)
{
    a->sel = -1;
    a->npart = 0;
    a->pressed = a->dragging = false;
}

static void bank(struct app *a, enum dr_status s)
{
    if (a->banked || a->level == 0 || a->human < 0)
        return;
    a->banked = true;
    a->st.played++;
    if (s == DR_LOST) {
        if (a->g.pos.side == a->human)
            a->st.lost++;
        else
            a->st.won++;
    } else {
        a->st.drawn++;
    }
    stats_save(&a->st);
}

static const char *result_text(const struct app *a, enum dr_status s)
{
    if (s == DR_LOST) {
        bool none = dr_count(&a->g.pos, a->g.pos.side) == 0;
        if (a->human < 0)
            return a->g.pos.side == DR_WHITE ? (none ? tr("Black has taken every white piece - Black wins") : tr("White cannot move - Black wins"))
                                             : (none ? tr("White has taken every black piece - White wins") : tr("Black cannot move - White wins"));
        if (a->g.pos.side == a->human)
            return a->level == LEVEL_CLAUDE ? (none ? tr("Claude has taken all your pieces - Claude wins") : tr("You cannot move - Claude wins"))
                                            : (none ? tr("The computer has taken all your pieces - the computer wins") : tr("You cannot move - the computer wins"));
        return none ? tr("You have taken every piece - you win!") : a->level == LEVEL_CLAUDE ? tr("Claude cannot move - you win!") : tr("The computer cannot move - you win!");
    }
    if (s == DR_DRAW_REPETITION)
        return tr("A draw: the same position for the third time");
    if (s == DR_DRAW_KINGS)
        return tr("A draw: 15 moves each with only kings and nothing taken");
    if (s == DR_DRAW_ODDS)
        return tr("A draw: three kings did not win against one in 15 moves");
    return "";
}

static void finish(struct app *a, enum dr_status s)
{
    think_cancel(a);
    bank(a, s);
    a->prompt = P_OVER;
    a->pc_hover = a->pc_down = -1;
    a->has_hint = false;
    deselect(a);
    bool human_lost = s == DR_LOST && a->g.pos.side == a->human;
    sound(a, s != DR_LOST ? "draw" : (a->human < 0 || !human_lost) ? "win" : "no");
    a->win.redraw = true;
}

static bool play(struct app *a, const struct dr_move *m)
{
    if (a->tk.started && a->tk.mode == 1)
        think_cancel(a);                                    /* a hint for a position that is gone */
    struct dr_move mv = *m;                                 /* (m may point into a->legal, which changes) */
    if (dr_game_play(&a->g, &mv) < 0)
        return false;
    deselect(a);
    a->msg[0] = 0;
    a->mtop = -1;                                           /* the list follows the newest move */
    refresh_legal(a);
    a->has_hint = false;
    enum dr_status s = status(a);
    a->win.redraw = true;
    if (s != DR_ONGOING) {
        finish(a, s);
        return true;
    }
    sound(a, mv.taken ? "draw" : "place");
    if (mv.promote)
        say(a, "%s", tr("A king!"));
    return true;
}

static void new_game(struct app *a, int human)
{
    think_cancel(a);
    dr_game_free(&a->g);
    const char *err = NULL;
    if (dr_game_init(&a->g, a->start_fen, &err) < 0)
        dr_game_init(&a->g, NULL, NULL);
    drai_clear(a->ai);
    a->human = a->level == 0 ? -1 : human;
    if (a->level > 0) {
        a->st.human = human;
        a->flipped = human == DR_BLACK;
    }
    a->banked = false;
    a->prompt = P_NONE;
    a->has_hint = false;
    a->msg[0] = a->comment[0] = 0;
    a->kb = -1;
    a->mtop = -1;
    deselect(a);
    refresh_legal(a);
    stats_save(&a->st);
    a->win.redraw = true;
}

static void set_level(struct app *a, int level)
{
    level = LM_CLAMP(level, 0, LEVEL_CLAUDE);
    if (level == a->level)
        return;
    if (level == LEVEL_CLAUDE && !aiconf_ready()) {
        say(a, tr("To play against Claude, switch the assistant on and give a key in Settings > Assistant"));
        return;
    }
    a->comment[0] = 0;
    a->level = level;
    a->st.level = level;
    stats_save(&a->st);
    think_cancel(a);
    if (level == 0)
        a->human = -1;
    else if (a->human < 0)
        a->human = a->g.pos.side;                           /* from two players to the computer: the person keeps the side to move */
    if (level == 0)
        say(a, tr("Two players"));
    else
        {
        if (level == LEVEL_CLAUDE)
            say(a, tr("Opponent: Claude"));
        else
            say(a, tr("Level %d: %s"), level, level_name(level));
    }
    a->win.redraw = true;
}

static void undo(struct app *a)
{
    think_cancel(a);
    if (a->g.n == 0)
        return;
    int back = 1;
    if (a->level > 0 && a->human >= 0 && a->g.pos.side == a->human && a->g.n >= 2)
        back = 2;                                           /* the computer's answer and the person's move */
    if (a->level > 0 && a->human >= 0 && a->g.pos.side != a->human && status(a) != DR_ONGOING)
        back = 1;                                           /* (the person's move ended the game) */
    for (int i = 0; i < back; i++)
        dr_game_undo(&a->g);
    a->prompt = P_NONE;
    a->banked = false;
    a->has_hint = false;
    a->mtop = -1;
    a->comment[0] = 0;
    deselect(a);
    refresh_legal(a);
    say(a, back == 2 ? tr("Two moves taken back") : tr("One move taken back"));
    sound(a, "place");
    a->win.redraw = true;
}

static void ask_hint(struct app *a)
{
    if (status(a) != DR_ONGOING || a->tk.started || a->prompt != P_NONE)
        return;
    if (!human_turn(a)) {
        say(a, tr("Wait for the computer"));
        return;
    }
    say(a, tr("Looking for a good move ..."));
    think_start(a, 1);
}

static void think_collect(struct app *a, int64_t now)
{
    struct think *t = &a->tk;
    if (!t->started || !__atomic_load_n(&t->done, __ATOMIC_ACQUIRE))
        return;
    if (t->mode == 0 && now - t->t0 < a->delay_ms)
        return;                                             /* a move is shown after a short wait */
    pthread_join(t->th, NULL);
    t->started = false;
    free(t->hist);
    t->hist = NULL;
    if (t->ticket != a->ticket)
        return;
    if (t->mode == 1) {
        a->has_hint = t->res.has;
        a->hint = t->res.best;
        a->hint_ms = now;
        if (a->has_hint) {
            char txt[64];
            dr_move_text(&a->hint, txt, sizeof(txt));
            say(a, tr("Hint: %s"), txt);
        }
        a->win.redraw = true;
        return;
    }
    if (t->res.has && engine_to_move(a))
        play(a, &t->res.best);
}

static void claude_collect(struct app *a)
{
    const char *out;
    if (!a->cc)
        return;
    if (!askclaude_poll(a->cc, &out)) {
        int s = (int)((now_ms() - a->cc_t0) / 1000);
        if (s != a->cc_secs) {
            a->cc_secs = s;
            a->win.redraw = true;
        }
        return;
    }
    static struct dr_move legal[DR_MAX_MOVES];
    static char names[DR_MAX_MOVES][64];
    static const char *list[DR_MAX_MOVES];
    int n = claude_moves(&a->g.pos, legal, names);
    for (int i = 0; i < n; i++)
        list[i] = names[i];
    char comment[ASKCLAUDE_COMMENT + 1], err[160] = "";
    int i = askclaude_move_read(out, list, n, comment, sizeof(comment), err, sizeof(err));
    askclaude_free(a->cc);
    a->cc = NULL;
    if (i < 0) {
        claude_failed(a, err);
        return;
    }
    snprintf(a->comment, sizeof(a->comment), "%s", comment);
    play(a, &legal[i]);
    struct lay L;
    layout(a, &L);
    if (!L.panel && a->comment[0])                          /* no room beside the board: it passes by at the bottom */
        say(a, tr("Claude: %s"), a->comment);
}

/* ---- the person's clicks: from a piece to where it ends ---- */

/* sq was clicked (or a piece dropped there) while a piece is selected: 1 a move was played, 0 the click went on a step of a capture,
 * -1 it is not a square the piece can go to */
static int step_to(struct app *a, int sq)
{
    const struct dr_move *c[DR_MAX_MOVES];
    int n = candidates(a, c);
    int nf = 0, nn = 0, f = -1;
    for (int i = 0; i < n; i++) {
        if (c[i]->to == sq) {
            nf++;
            f = i;
        }
        if (c[i]->path[a->npart] == sq)
            nn++;
    }
    if (nf == 1) {
        play(a, c[f]);
        return 1;
    }
    if (nn == 0) {
        if (nf > 1) {
            say(a, tr("More than one capture ends there: click the squares it lands on, one by one"));
            return 0;
        }
        return -1;
    }
    a->part[a->npart++] = (uint8_t)sq;                      /* a step of the way */
    n = candidates(a, c);
    if (n == 1) {
        play(a, c[0]);                                      /* only one capture goes this way: it is finished by itself */
        return 1;
    }
    a->win.redraw = true;
    return 0;
}

static bool own_piece(const struct app *a, int sq)
{
    return sq >= 0 && can_move_from(a, sq) && human_turn(a) && status(a) == DR_ONGOING && !thinking(a);
}

static void board_press(struct app *a, int sq)
{
    if (thinking(a))
        return;                                             /* the computer's turn */
    if (sq >= 0 && a->sel >= 0 && (sq != a->sel || a->npart > 0)) {
        int r = step_to(a, sq);
        if (r >= 0)
            return;
    }
    if (own_piece(a, sq)) {
        a->was_selected = sq == a->sel;
        if (sq != a->sel)
            a->npart = 0;
        a->sel = sq;
        a->drag_from = sq;
        a->pressed = true;
        a->dragging = false;
        a->press_x = a->px;
        a->press_y = a->py;
        a->kb = -1;
        return;
    }
    if (sq >= 0 && dr_at(&a->g.pos, sq) != DR_EMPTY && human_turn(a) && must_take(a) && status(a) == DR_ONGOING &&
        ((dr_at(&a->g.pos, sq) <= DR_WKING) == (a->g.pos.side == DR_WHITE)))
        say(a, tr("A capture is compulsory: take with a piece that can"));
    deselect(a);
}

static void board_release(struct app *a, int sq)
{
    if (!a->pressed)
        return;
    bool dragging = a->dragging;
    int from = a->drag_from;
    a->pressed = a->dragging = false;
    if (dragging) {
        if (sq >= 0 && sq != from) {
            a->sel = from;
            a->npart = 0;
            if (step_to(a, sq) < 0)
                a->sel = from;
        }
    } else if (a->was_selected && sq == from && a->npart == 0) {
        a->sel = -1;                                        /* a click on the selected piece lets go of it */
    }
}

/* ---- the pieces ---- */

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* A piece seen from above: a round disc with a rim, a groove and light from the top left; a king wears a crown.  Straight ARGB, see-through
 * around it, size x size. */
static uint32_t *piece_picture(int colour, bool king, int size)
{
    uint32_t *px = calloc((size_t)size * (size_t)size, sizeof(uint32_t));
    if (!px)
        return NULL;
    float c = size / 2.0f, R = size * 0.42f, ss = size / 64.0f;
    float base_r = colour == DR_WHITE ? 0.95f : 0.20f, base_g = colour == DR_WHITE ? 0.91f : 0.20f, base_b = colour == DR_WHITE ? 0.82f : 0.24f;
    float edge = colour == DR_WHITE ? 0.42f : 0.05f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float dx = x + 0.5f - c, dy = y + 0.5f - c, d = sqrtf(dx * dx + dy * dy);
            /* the shadow under it, a little down and right */
            float sdx = dx - 2 * ss, sdy = dy - 3 * ss, sd = sqrtf(sdx * sdx + sdy * sdy);
            float sh = clamp01((R + 2 * ss - sd) / (3 * ss)) * 0.35f;
            float cov = clamp01(R - d + 0.5f);
            if (cov <= 0 && sh <= 0)
                continue;
            float r = base_r, g = base_g, b = base_b;
            float light = 0.88f + 0.22f * clamp01(-(dx + dy) / (2 * R) + 0.5f);
            r *= light;
            g *= light;
            b *= light;
            if (d > R - 2.2f * ss) {                            /* the rim */
                r = g = b = edge;
                if (colour == DR_BLACK) {
                    r = 0.55f;
                    g = 0.55f;
                    b = 0.6f;
                }
            } else if (fabsf(d - R * 0.62f) < 1.4f * ss) {      /* the groove */
                r *= 0.78f;
                g *= 0.78f;
                b *= 0.78f;
            }
            if (king) {                                         /* a crown: a band and three points with balls */
                float u = dx / R, v = dy / R;
                bool band = u > -0.42f && u < 0.42f && v > 0.10f && v < 0.30f;
                bool points = false;
                for (int k = -1; k <= 1; k++) {
                    float px0 = k * 0.32f, top = k == 0 ? -0.42f : -0.30f;
                    float t = (v - top) / (0.12f - top);              /* 0 at the tip, 1 at the band */
                    if (t >= 0 && t <= 1 && fabsf(u - px0) < 0.04f + 0.14f * t)
                        points = true;
                    float bx = u - px0, by = v - (top - 0.07f);
                    if (bx * bx + by * by < 0.075f * 0.075f)
                        points = true;
                }
                if (band || points) {
                    r = ((CROWN >> 16) & 255) / 255.0f;
                    g = ((CROWN >> 8) & 255) / 255.0f;
                    b = (CROWN & 255) / 255.0f;
                    float lt = 0.85f + 0.3f * clamp01(-v);
                    r = clamp01(r * lt);
                    g = clamp01(g * lt);
                    b = clamp01(b * lt);
                }
            }
            /* the piece over its shadow */
            float a = cov + sh * (1 - cov);
            if (a <= 0)
                continue;
            float k = cov / a;                                  /* (the shadow is black) */
            uint32_t R8 = (uint32_t)lroundf(clamp01(r * k) * 255), G8 = (uint32_t)lroundf(clamp01(g * k) * 255), B8 = (uint32_t)lroundf(clamp01(b * k) * 255);
            px[(size_t)y * (size_t)size + (size_t)x] = (uint32_t)lroundf(a * 255) << 24 | R8 << 16 | G8 << 8 | B8;
        }
    return px;
}

static void sprites_free(struct app *a)
{
    for (int c = 0; c < 2; c++)
        for (int k = 0; k < 2; k++) {
            free(a->spr[c][k]);
            a->spr[c][k] = NULL;
        }
}

static void draw_piece(struct app *a, int what, int x, int y, int cs)
{
    int sc = wlwin_scale(&a->win), sz = cs * sc;
    int colour = what >= DR_BMAN ? DR_BLACK : DR_WHITE, king = what == DR_WKING || what == DR_BKING;
    if (sz != a->sprsz) {
        sprites_free(a);
        a->sprsz = sz;
    }
    if (!a->spr[colour][king])
        a->spr[colour][king] = piece_picture(colour, king, sz);
    if (a->spr[colour][king])
        wlwin_blit_px_over(&a->win, x, y, a->spr[colour][king], sz, sz, sz);
}

/* ---- painting ---- */

static void paint_board(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    const struct dr_pos *p = &a->g.pos;
    int cs = L->cs;
    const struct dr_move *last = a->g.n > 0 ? &a->g.ply[a->g.n - 1].m : NULL;
    wlwin_fill(w, L->bx - 3, L->by - 3, 8 * cs + 6, 8 * cs + 6, 0x3b2a1au);
    const struct dr_move *cand[DR_MAX_MOVES];
    int ncand = candidates(a, cand);
    for (int r = 0; r < 8; r++)
        for (int f = 0; f < 8; f++) {
            int x, y;
            cell_xy(L, a->flipped, f, r, &x, &y);
            int sq = dr_square(f, r);
            if (sq < 0) {
                wlwin_fill(w, x, y, cs, cs, SQ_LIGHT);
                continue;
            }
            uint32_t c = SQ_DARK;
            bool on_last = last && (sq == last->from || sq == last->to);
            for (int i = 0; last && i < last->n - 1; i++)
                on_last = on_last || last->path[i] == sq;
            bool on_part = false;
            for (int i = 0; i < a->npart; i++)
                on_part = on_part || a->part[i] == sq;
            if (sq == a->sel)
                c = SQ_SEL;
            else if (on_part)
                c = SQ_PATH;
            else if (a->has_hint && (sq == a->hint.from || sq == a->hint.to))
                c = SQ_HINT;
            else if (on_last)
                c = SQ_LAST;
            wlwin_fill(w, x, y, cs, cs, c);
            if (last && (last->taken & dr_bit(sq)) && dr_at(p, sq) == DR_EMPTY) {   /* where the last move took a piece: a small red cross */
                int m = cs / 3, t = LM_MAX(2, cs / 18);
                for (int k = 0; k < cs - 2 * m; k++) {
                    wlwin_fill(w, x + m + k, y + m + k, t, t, 0xc0392bu);
                    wlwin_fill(w, x + cs - m - k - t, y + m + k, t, t, 0xc0392bu);
                }
            }
        }
    /* the coordinates */
    for (int i = 0; i < 8; i++) {
        char t[2] = { 0, 0 };
        int f = a->flipped ? 7 - i : i;
        t[0] = (char)('a' + f);
        wlwin_text(w, L->bx + i * cs + cs / 2 - lm_font_text_width(t) / 2, L->by + 8 * cs + 4, t, 1, COL_DIM, 0);
        int r = a->flipped ? i : 7 - i;
        t[0] = (char)('1' + r);
        wlwin_text(w, L->bx - LABEL + 4, L->by + i * cs + cs / 2 - LM_FONT_H / 2, t, 1, COL_DIM, 0);
    }
    /* the pieces (the one that is carried is drawn last, at the pointer) */
    for (int sq = 0; sq < 32; sq++) {
        int what = dr_at(p, sq);
        if (what == DR_EMPTY || (a->dragging && sq == a->drag_from))
            continue;
        int x, y;
        sq_xy(L, a->flipped, sq, &x, &y);
        draw_piece(a, what, x, y, cs);
    }
    /* where the selected piece can go: a dot where a move ends, a ring on a step of a capture */
    for (int i = 0; i < ncand; i++) {
        int x, y, d = LM_MAX(8, cs / 3);
        sq_xy(L, a->flipped, cand[i]->to, &x, &y);
        wlwin_round_fill(w, x + (cs - d) / 2, y + (cs - d) / 2, d, d, d / 2, cand[i]->taken ? 0xb03a2eu : 0x4a3a28u);
        if (cand[i]->n > a->npart + 1) {
            int s = cand[i]->path[a->npart];
            if (s != cand[i]->to) {
                sq_xy(L, a->flipped, s, &x, &y);
                int o = LM_MAX(10, cs / 2), t = LM_MAX(2, cs / 16);
                wlwin_round_fill(w, x + (cs - o) / 2, y + (cs - o) / 2, o, o, o / 2, 0xb03a2eu);
                wlwin_round_fill(w, x + (cs - o) / 2 + t, y + (cs - o) / 2 + t, o - 2 * t, o - 2 * t, o / 2 - t, SQ_DARK);
            }
        }
    }
    if (a->kb >= 0) {                                       /* the keyboard's square */
        int x, y, t = 3;
        sq_xy(L, a->flipped, a->kb, &x, &y);
        wlwin_fill(w, x, y, cs, t, COL_ACCENT);
        wlwin_fill(w, x, y + cs - t, cs, t, COL_ACCENT);
        wlwin_fill(w, x, y + t, t, cs - 2 * t, COL_ACCENT);
        wlwin_fill(w, x + cs - t, y + t, t, cs - 2 * t, COL_ACCENT);
    }
    if (a->dragging && a->drag_from >= 0 && dr_at(p, a->drag_from) != DR_EMPTY)
        draw_piece(a, dr_at(p, a->drag_from), (int)a->px - cs / 2, (int)a->py - cs / 2, cs);
}

static void side_text(const struct dr_pos *p, int side, char *out, size_t n)
{
    int men = __builtin_popcount(p->man[side]), kings = __builtin_popcount(p->king[side]);
    if (kings)
        {
        int k = snprintf(out, n, trn("%d man, ", "%d men, ", men), men);
        snprintf(out + k, n - (size_t)k, trn("%d king", "%d kings", kings), kings);
    }
    else
        snprintf(out, n, trn("%d man", "%d men", men), men);
}

/* the move list's geometry: rows of two moves */
struct mlist {
    int x, y, w, h, rowh, rows, total, top;
};

static void move_list(const struct app *a, const struct lay *L, struct mlist *m)
{
    int y0 = L->by, h = 8 * L->cs;
    m->x = L->px;
    m->w = L->pw;
    m->y = y0 + 2 * LM_FONT_H + 14;
    m->h = h - 2 * (2 * LM_FONT_H + 14);
    m->rowh = LM_FONT_H + 4;
    int foot = a->tk.started || a->cc ? m->rowh + 4 : a->comment[0] ? 4 * m->rowh + 4 : 0;    /* "Thinking", or what Claude said */
    m->rows = LM_MAX(1, (m->h - 16 - foot) / m->rowh);
    m->total = (a->g.n + (a->g.start.side == DR_BLACK ? 1 : 0) + 1) / 2;
    int maxtop = LM_MAX(0, m->total - m->rows);
    m->top = a->mtop < 0 ? maxtop : LM_MIN(a->mtop, maxtop);
}

static void move_sbar(const struct mlist *m, struct wlsbar *sb)
{
    *sb = (struct wlsbar){ m->x + m->w - wlsbar_w() - 2, m->y + 6, wlsbar_w(), m->rows * m->rowh, m->total, m->rows, m->top };
}

static void format_moves(const struct app *a, int row, char *out, size_t n)
{
    int skip = a->g.start.side == DR_BLACK ? 1 : 0;
    int i0 = row * 2 - skip, i1 = i0 + 1;
    char w1[64] = "", b1[64] = "";
    if (i0 >= 0 && i0 < a->g.n)
        snprintf(w1, sizeof(w1), "%s", a->g.ply[i0].text);
    else if (i0 < 0)
        snprintf(w1, sizeof(w1), "...");
    if (i1 >= 0 && i1 < a->g.n)
        snprintf(b1, sizeof(b1), "%s", a->g.ply[i1].text);
    snprintf(out, n, "%d. %s  %s", row + 1, w1, b1);
}

static void paint_panel(struct app *a, const struct lay *L)
{
    if (!L->panel)
        return;
    struct wlwin *w = &a->win;
    int x = L->px, pw = L->pw, y0 = L->by, h = 8 * L->cs;
    int top_side = a->flipped ? DR_WHITE : DR_BLACK;
    for (int k = 0; k < 2; k++) {
        int side = k == 0 ? top_side : top_side ^ 1;
        char who[64], cnt[48];
        if (a->human < 0)
            snprintf(who, sizeof(who), "%s", side == DR_WHITE ? tr("White") : tr("Black"));
        else if (side == a->human)
            snprintf(who, sizeof(who), tr("%s  (you)"), side == DR_WHITE ? tr("White") : tr("Black"));
        else
            snprintf(who, sizeof(who), "%s  (%s)", side == DR_WHITE ? tr("White") : tr("Black"), level_name(a->level));
        side_text(&a->g.pos, side, cnt, sizeof(cnt));
        int y = k == 0 ? y0 : y0 + h - 2 * LM_FONT_H - 6;
        wlwin_round_fill(w, x, y + 1, 14, 14, 7, side == DR_WHITE ? 0xf3e8d0u : 0x34343cu);
        wlwin_text_bold(w, x + 20, y, who, 1, a->g.pos.side == side && status(a) == DR_ONGOING ? COL_ACCENT : lm_theme.text_bright, pw - 20);
        wlwin_text(w, x + 20, y + LM_FONT_H + 4, cnt, 1, COL_DIM, pw - 20);
    }
    struct mlist m;
    move_list(a, L, &m);
    wlwin_round_fill(w, x, m.y, pw, m.h, 10, COL_BAR);
    struct wlsbar sb;
    move_sbar(&m, &sb);
    int tw = pw - 24 - (wlsbar_on(&sb) ? wlsbar_w() : 0);
    for (int r = m.top; r < m.total && r < m.top + m.rows; r++) {
        char line[160];
        format_moves(a, r, line, sizeof(line));
        bool newest = r == m.total - 1;
        wlwin_text(w, x + 12, m.y + 8 + (r - m.top) * m.rowh, line, 1, newest ? lm_theme.text_bright : COL_TEXT, tw);
    }
    if (a->g.n == 0)
        wlwin_text(w, x + 12, m.y + 8, tr("The moves will be here"), 1, COL_DIM, tw);
    wlsbar_paint(w, &sb, a->msb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    if (a->tk.started) {
        char t[64];
        int d = __atomic_load_n(&a->tk.depth, __ATOMIC_RELAXED);
        snprintf(t, sizeof(t), a->tk.mode ? tr("Looking... depth %d") : tr("Thinking... depth %d"), d);
        wlwin_text_bold(w, x + 12, m.y + m.h - LM_FONT_H - 8, t, 1, COL_ACCENT, pw - 20);
    } else if (a->cc) {
        char t[64];
        snprintf(t, sizeof(t), tr("Claude is thinking... %d s"), a->cc_secs);
        wlwin_text_bold(w, x + 12, m.y + m.h - LM_FONT_H - 8, t, 1, COL_ACCENT, pw - 20);
    } else if (a->comment[0]) {
        char lines[4][ASKCLAUDE_COMMENT + 1];
        int n = askclaude_wrap(a->comment, pw - 24, lm_font_text_width, lines, 4);
        for (int i = 0; i < n; i++)
            wlwin_text(w, x + 12, m.y + m.h - 8 - (n - i) * m.rowh, lines[i], 1, COL_ACCENT, pw - 20);
    }
}

static void paint_status(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, COL_BAR);
    char line[200];
    enum dr_status s = status(a);
    const char *take = must_take(a) ? tr(" - a capture is compulsory") : "";
    if (s != DR_ONGOING)
        snprintf(line, sizeof(line), "%s", result_text(a, s));
    else if (a->cc)
        snprintf(line, sizeof(line), tr("Claude is thinking ... %d s"), a->cc_secs);
    else if (a->tk.started && a->tk.mode == 0)
        snprintf(line, sizeof(line), tr("The computer is thinking ..."));
    else if (a->human < 0)
        snprintf(line, sizeof(line), tr("%s to move%s"), a->g.pos.side == DR_WHITE ? tr("White") : tr("Black"), take);
    else
        snprintf(line, sizeof(line), "%s%s", human_turn(a) ? tr("Your move") : a->level == LEVEL_CLAUDE ? tr("Claude's move") : tr("The computer's move"), human_turn(a) ? take : "");
    bool msg = a->msg[0] && now_ms() - a->msg_ms < 6000;
    if (msg)
        wlwin_text_bold(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, a->msg, 1, lm_theme.text_bright, w->bw - WLRAIL_W - 24);
    else
        wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, COL_TEXT, w->bw - WLRAIL_W - 24);
    char right[120];
    snprintf(right, sizeof(right), a->level == LEVEL_CLAUDE ? tr("%s   Won %d  Drawn %d  Lost %d") : tr("Level %s   Won %d  Drawn %d  Lost %d"), level_name(a->level), a->st.won, a->st.drawn, a->st.lost);
    int rw = lm_font_text_width(right);
    if (!msg && w->bw - WLRAIL_W - 24 > rw + lm_font_text_width(line) + 20)
        wlwin_text(w, w->bw - rw - 12, y + (STAT_H - LM_FONT_H) / 2, right, 1, COL_DIM, rw);
}

/* ---- the rail ---- */

static void ic_undo(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 5; i++)                                 /* an arrow head pointing left */
        wlwin_fill(w, cx - 7 + i, cy - i, 1, 2 * i + 1, c);
    wlwin_fill(w, cx - 3, cy - 1, 10, 3, c);
}

static void ic_flip(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 4; i++) {                               /* two arrows, one up and one down */
        wlwin_fill(w, cx - 4 - i, cy - 7 + i, 2 * i + 1, 1, c);
        wlwin_fill(w, cx + 4 - i, cy + 7 - i, 2 * i + 1, 1, c);
    }
    wlwin_fill(w, cx - 5, cy - 3, 3, 10, c);
    wlwin_fill(w, cx + 3, cy - 7, 3, 10, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    const char *tips[B_COUNT] = { N_("New game  N"), N_("Take a move back  U"), N_("A hint  H"), N_("Turn the board  F"), N_("Level  (L steps, 0 .. 7, A Claude)"), N_("Keys  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { NULL, ic_undo, NULL, ic_flip, NULL, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_teal, lm_theme.btn_slate, lm_theme.btn_purple, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_amber_lit, lm_theme.btn_teal_lit, lm_theme.btn_slate_lit, lm_theme.btn_purple_lit, lm_theme.btn_rose_lit };
    static char lv[4];
    if (a->level == 0)
        snprintf(lv, sizeof(lv), "2P");
    else if (a->level == LEVEL_CLAUDE)
        snprintf(lv, sizeof(lv), "AI");
    else
        snprintf(lv, sizeof(lv), "%d", a->level);
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO && a->g.n == 0) || (i == B_HINT && (status(a) != DR_ONGOING || !human_turn(a)));
        L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i], .text = i == B_NEW ? "N" : i == B_HINT ? "H" : i == B_LEVEL ? lv : i == B_HELP ? "?" : NULL,
                                         .base = base[i], .lite = lite[i], .show = true, .idle = idle, .lit = i == B_FLIP && a->flipped,
                                         .gap = i == B_FLIP || i == B_LEVEL, .bottom = i == B_HELP };
    }
}

static void press_button(struct app *a, int i);

/* The level button's list, drawn by the compositor at the pointer: an entry's place is its level (0 two players, 1 .. 7). */
static bool level_menu(struct app *a)
{
    char t[400] = "";
    size_t n = 0;
    for (int l = 0; l <= drai_level_count() && n < sizeof(t); l++) {
        const char *mark = l == a->level ? "  \xe2\x80\xa2" : "";
        int k = l == 0 ? snprintf(t + n, sizeof(t) - n, tr("Two players%s"), mark) : snprintf(t + n, sizeof(t) - n, "\n%d   %s%s", l, level_name(l), mark);
        n += k > 0 ? (size_t)k : 0;
    }
    if (n < sizeof(t))                                      /* its place is LEVEL_CLAUDE; dim without a key */
        snprintf(t + n, sizeof(t) - n, "\n%s%s", aiconf_ready() ? tr("Claude (AI)") : tr("~Claude (AI) - see Settings > Assistant"),
                 a->level == LEVEL_CLAUDE ? "  \xe2\x80\xa2" : "");
    return wlwin_menu(&a->win, t);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    wlrail_release(&a->ran);
    if (index >= 0)
        set_level(a, index);
    w->redraw = true;
}

/* ---- the cards ---- */

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    switch (a->prompt) {
    case P_NEW: *nb = 3; c->h = 150; c->w = 440; break;
    case P_OVER: *nb = 2; c->h = 150; c->w = 480; break;
    default: *nb = 1; c->h = 410; c->w = 600; break;
    }
    c->w = LM_MIN(c->w, a->win.bw - 16);
    c->h = LM_MIN(c->h, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static const char *const HELP_LINES[] = {
    N_("Draughts as Estonia plays it (kabe: the rules of Russian draughts)."),
    N_("Men move one square diagonally forward and take forward and backward;"),
    N_("a man that reaches the far side becomes a king, which moves and takes"),
    N_("from afar.  Taking is compulsory, but you may choose which capture;"),
    N_("a capture goes on while it can.  The pieces taken leave the board when"),
    N_("the move is over.  You lose when you have no move left."),
    N_("Draws: the same position three times, or 15 moves each of kings only."),
    "",
    N_("Drag a piece, or click it and then the square where it ends.  When two"),
    N_("captures end on one square, click the squares it lands on one by one."),
    N_("The arrow keys move a frame; Enter or Space acts on its square, Esc lets go."),
    N_("N new game, U or Backspace take a move back, H a hint, F turn the board,"),
    N_("L steps the level, 0 is two players and 1 .. 7 the computer."),
    N_("A is Claude (Settings > Assistant): a billed request a move, R asks again."),
};

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    const char *title = a->prompt == P_NEW ? tr("New game") : a->prompt == P_OVER ? tr("Game over") : tr("Draughts");
    wlcard_frame(w, &c, c.w, c.h, title, COL_ACCENT, lm_theme.background, lm_theme.text_bright);
    char line[160] = "", line2[160] = "";
    const char *labels[3] = { N_("Cancel"), "OK", "" };
    uint32_t cols[3] = { lm_theme.btn_grey, lm_theme.btn_blue, lm_theme.btn_blue };
    if (a->prompt == P_NEW) {
        if (a->level == 0)
            snprintf(line, sizeof(line), tr("Start a new game for two players?"));
        else if (a->level == LEVEL_CLAUDE)
            snprintf(line, sizeof(line), tr("Start a new game against Claude?"));
        else
            snprintf(line, sizeof(line), tr("Start a new game against level %d (%s)?"), a->level, level_name(a->level));
        snprintf(line2, sizeof(line2), tr("White moves first.  The side you play is chosen with the button."));
        labels[1] = tr("As Black");
        labels[2] = tr("As White");
        cols[1] = lm_theme.btn_slate;
        cols[2] = lm_theme.btn_green;
    } else if (a->prompt == P_OVER) {
        snprintf(line, sizeof(line), "%s.", result_text(a, status(a)));
        snprintf(line2, sizeof(line2), tr("%d moves.  Played %d, won %d, drawn %d, lost %d."), (a->g.n + 1) / 2, a->st.played, a->st.won, a->st.drawn, a->st.lost);
        labels[0] = tr("Close");
        labels[1] = tr("Play again");
        cols[1] = lm_theme.btn_green;
    } else {
        labels[0] = tr("Close");
        cols[0] = lm_theme.btn_blue;
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 44 + (int)i * (LM_FONT_H + 6), tr(HELP_LINES[i]), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    if (line[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    if (line2[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line2, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    if (a->prompt == P_HELP) {
        a->prompt = P_NONE;
        return;
    }
    if (a->prompt == P_NEW) {
        if (which == 0) {
            a->prompt = P_NONE;
            return;
        }
        new_game(a, which == 1 ? DR_BLACK : DR_WHITE);
        return;
    }
    if (which == 0) {
        a->prompt = P_NONE;
        return;
    }
    new_game(a, a->human < 0 ? DR_WHITE : a->human);
}

/* ---- paint and the dump ---- */

static const char *status_word(enum dr_status s)
{
    switch (s) {
    case DR_ONGOING: return "ongoing";
    case DR_LOST: return "lost";
    case DR_DRAW_REPETITION: return "repetition";
    case DR_DRAW_KINGS: return "kings";
    case DR_DRAW_ODDS: return "odds";
    }
    return "?";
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
    char fen[200], sel[3] = "-", kb[3] = "-", hint[64] = "-", last[64] = "-", part[80] = "-";
    dr_fen(&a->g.pos, fen, sizeof(fen));
    if (a->sel >= 0)
        dr_square_name(a->sel, sel);
    if (a->kb >= 0)
        dr_square_name(a->kb, kb);
    if (a->has_hint)
        dr_move_text(&a->hint, hint, sizeof(hint));
    if (a->g.n > 0)
        snprintf(last, sizeof(last), "%s", a->g.ply[a->g.n - 1].text);
    if (a->npart) {
        size_t at = 0;
        for (int i = 0; i < a->npart; i++) {
            char nm[3];
            dr_square_name(a->part[i], nm);
            int k = snprintf(part + at, sizeof(part) - at, "%s%s", i ? ":" : "", nm);
            at += k > 0 ? (size_t)k : 0;
        }
    }
    fprintf(f, "state turn=%c human=%c level=%d flipped=%d sel=%s part=%s kb=%s thinking=%d plies=%d status=%s prompt=%d dragging=%d hint=%s last=%s "
               "played=%d won=%d drawn=%d lost=%d depth=%d capture=%d asking=%d failed=%d\n",
            a->g.pos.side == DR_WHITE ? 'w' : 'b', a->human < 0 ? '-' : a->human == DR_WHITE ? 'w' : 'b', a->level, a->flipped, sel, part, kb,
            thinking(a), a->g.n, status_word(status(a)), (int)a->prompt, a->dragging, hint, last, a->st.played, a->st.won,
            a->st.drawn, a->st.lost, a->tk.depth, must_take(a), a->cc != NULL, a->cc_failed);
    if (a->comment[0])
        fprintf(f, "comment %s\n", a->comment);
    fprintf(f, "fen %s\n", fen);
    struct lay L;
    layout(a, &L);
    fprintf(f, "lay cs=%d bx=%d by=%d panel=%d\n", L.cs, L.bx, L.by, L.panel);
    for (int r = 7; r >= 0; r--) {
        char row[9];
        for (int fl = 0; fl < 8; fl++) {
            int sq = dr_square(fl, r);
            row[fl] = sq < 0 ? ' ' : ".wWbB"[dr_at(&a->g.pos, sq)];
        }
        row[8] = 0;
        fprintf(f, "rank %d %s\n", r + 1, row);
    }
    fprintf(f, "legal");
    for (int i = 0; i < a->nlegal; i++) {
        char t[64];
        dr_move_text(&a->legal[i], t, sizeof(t));
        fprintf(f, " %s", t);
    }
    fprintf(f, "\n");
    for (int i = 0; i < a->g.n; i++)
        fprintf(f, "move %d %s\n", i + 1, a->g.ply[i].text);
    if (L.panel) {
        struct mlist m;
        move_list(a, &L, &m);
        struct wlsbar sb;
        move_sbar(&m, &sb);
        fprintf(f, "sbar moves %d %d %d %d %d %d %d\n", sb.n, sb.vis, sb.top, sb.x + sb.w / 2, sb.y, sb.h, wlsbar_on(&sb));
    }
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        for (int k = 0; k < nb; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, nb, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
        fprintf(f, "card %d %d %d %d\n", c.x, c.y, c.w, c.h);
    }
    struct wlrail R;
    rails(a, &R);
    int ys[WLRAIL_MAX];
    wlrail_layout(&R, ys);
    static const char *const names[B_COUNT] = { N_("New"), N_("Undo"), N_("Hint"), N_("Flip"), N_("Level"), N_("Help") };
    for (int i = 0; i < R.n; i++)
        if (ys[i] >= 0)
            fprintf(f, "btn %s x=%d y=%d w=%d h=%d idle=%d\n", names[i], R.x + (WLRAIL_W - WLRAIL_D) / 2, ys[i], WLRAIL_D, WLRAIL_D, R.it[i].idle);
    fclose(f);
    rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    struct lay L;
    layout(a, &L);
    paint_board(a, &L);
    paint_panel(a, &L);
    paint_status(a);
    struct wlrail R;
    rails(a, &R);
    wlrail_paint(w, &R, &a->ran, a->hover, now_ms(), COL_BAR, COL_BAR, COL_ACCENT, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- what the buttons, the pointer and the keys do ---- */

static void step_level(struct app *a)
{
    set_level(a, a->level >= (aiconf_ready() ? LEVEL_CLAUDE : drai_level_count()) ? 0 : a->level + 1);
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NEW:
        a->prompt = P_NEW;
        a->pc_hover = a->pc_down = -1;
        break;
    case B_UNDO:
        undo(a);
        break;
    case B_HINT:
        ask_hint(a);
        break;
    case B_FLIP:
        a->flipped = !a->flipped;
        break;
    case B_LEVEL:
        if (!level_menu(a))
            step_level(a);                                  /* (without the compositor's menus) */
        break;
    case B_HELP:
        a->prompt = P_HELP;
        a->pc_hover = a->pc_down = -1;
        break;
    default:
        break;
    }
    a->win.redraw = true;
}

static void card_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(&a->win, &c, a->px, a->py))
            return;
        a->pc_hover = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
        a->win.redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    int k = wlcard_button_at(&c, nb, (int)a->px, (int)a->py);
    if (args[3].u == 1) {
        if (k >= 0)
            a->pc_down = k;
        else if (wlcard_drag_press(&a->win, &c, a->px, a->py))
            ;
        else if (!wlcard_has(&c, (int)a->px, (int)a->py) && a->prompt != P_OVER)
            a->prompt = P_NONE;
    } else {
        wlcard_drag_release(&a->win);
        if (a->pc_down >= 0 && a->pc_down == k)
            card_accept(a, k);
        a->pc_down = -1;
    }
    a->win.redraw = true;
}

/* the move list's scroll bar and wheel; true when the event was its */
static bool list_pointer(struct app *a, uint32_t op, const union lm_arg *args, const struct lay *L)
{
    if (!L->panel)
        return false;
    struct mlist m;
    move_list(a, L, &m);
    struct wlsbar sb;
    move_sbar(&m, &sb);
    int maxtop = LM_MAX(0, m.total - m.rows);
    if (op == LM_WL_POINTER_EVT_MOTION && a->msb_grab >= 0) {
        int t = wlsbar_drag(&sb, a->py, a->msb_grab);
        a->mtop = t >= maxtop ? -1 : t;
        return true;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u != 0 || a->px < m.x || a->px >= m.x + m.w || a->py < m.y || a->py >= m.y + m.h)
            return false;
        int t = m.top + (lm_fixed_to_double(args[2].f) > 0 ? 3 : -3);
        t = LM_CLAMP(t, 0, maxtop);
        a->mtop = t >= maxtop ? -1 : t;
        a->win.redraw = true;
        return true;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1) {
        bool held = a->msb_grab >= 0;
        a->msb_grab = -1;
        return held;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272) {
        int top = m.top;
        int r = wlsbar_press(&sb, a->px, a->py, &top, &a->msb_grab);
        if (r == 2)
            a->mtop = top >= maxtop ? -1 : top;
        return r != 0;
    }
    return false;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        a->has_pointer = true;
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_LEAVE:
        a->has_pointer = false;
        a->hover = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        a->has_pointer = true;
        break;
    default:
        break;
    }
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail R;
    rails(a, &R);
    struct lay Ly;
    layout(a, &Ly);
    if (list_pointer(a, op, args, &Ly)) {
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->hover = wlrail_at(&R, a->px, a->py);
        if (a->pressed && !a->dragging && hypot(a->px - a->press_x, a->py - a->press_y) > DRAG_PX)
            a->dragging = true;
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u, state = args[3].u;
    if (state != 1) {
        wlrail_release(&a->ran);
        if (button == 272)
            board_release(a, sq_at(&Ly, a->flipped, a->px, a->py));
        w->redraw = true;
        return;
    }
    int bi = wlrail_at(&R, a->px, a->py);
    if (button == 272 && bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        if (!R.it[bi].idle)
            press_button(a, bi);
        return;
    }
    if (button == 272)
        board_press(a, sq_at(&Ly, a->flipped, a->px, a->py));
    else if (button == 273) {
        deselect(a);
        a->has_hint = false;
    }
    w->redraw = true;
}

/* the keyboard's frame goes over the dark squares only: a step left or right goes diagonally up as well when needed */
static void move_kb(struct app *a, int df, int dr)
{
    if (a->kb < 0) {
        a->kb = dr_square_parse(a->human == DR_BLACK ? "d6" : "c3");
        return;
    }
    if (a->flipped) {
        df = -df;
        dr = -dr;
    }
    int f = dr_file(a->kb), r = dr_rank(a->kb);
    int nf = f + df, nr = r + dr;
    if (dr_square(nf, nr) < 0) {                            /* a light square: one more step the same way */
        if (df)
            nf += df;
        else
            nr += dr;
    }
    if (dr_square(nf, nr) >= 0)
        a->kb = dr_square(nf, nr);
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op != LM_WL_KEYBOARD_EVT_KEY || args[3].u == 0)
        return;
    uint32_t ks = lm_keymap_keysym(args[2].u, w->mods);
    bool ctrl = (w->mods & LM_MOD_CTRL) != 0;
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape) {
            a->prompt = P_NONE;
        } else if (a->prompt == P_NEW) {
            if (c == 'w')
                card_accept(a, 2);
            else if (c == 'b')
                card_accept(a, 1);
            else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
                card_accept(a, a->human == DR_BLACK ? 1 : 2);
            else if (c == 'n')
                a->prompt = P_NONE;
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || c == 'n') {
            card_accept(a, a->prompt == P_HELP ? 0 : 1);
        }
        return;
    }
    if (ctrl) {
        if (c == 'q')
            w->running = false;
        else if (c == 'n')
            press_button(a, B_NEW);
        else if (c == 'z')
            undo(a);
        return;
    }
    if (ks == LM_KS_F1) {
        press_button(a, B_HELP);
        return;
    }
    if (c == 'n') { press_button(a, B_NEW); return; }
    if (c == 'u' || ks == LM_KS_BackSpace) { undo(a); return; }
    if (c == 'h') { ask_hint(a); return; }
    if (c == 'f') { a->flipped = !a->flipped; return; }
    if (c == 'l') { step_level(a); return; }
    if (c == 'a') { set_level(a, LEVEL_CLAUDE); return; }
    if (c == 'r') {                                         /* ask (again): a failed request, or a game just opened */
        if (a->level == LEVEL_CLAUDE && a->cc_failed) {
            a->cc_failed = false;
            a->msg[0] = 0;
        }
        return;
    }
    if (c >= '0' && c <= '9') {
        if (c - '0' <= drai_level_count())
            set_level(a, c - '0');
        return;
    }
    if (ks == LM_KS_Left) { move_kb(a, -1, 0); return; }
    if (ks == LM_KS_Right) { move_kb(a, 1, 0); return; }
    if (ks == LM_KS_Up) { move_kb(a, 0, 1); return; }
    if (ks == LM_KS_Down) { move_kb(a, 0, -1); return; }
    if (ks == LM_KS_Escape) {
        deselect(a);
        a->has_hint = false;
        return;
    }
    if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter || c == ' ') && a->kb >= 0) {
        if (thinking(a))
            return;
        if (a->sel >= 0 && a->kb == a->sel && a->npart == 0) {
            deselect(a);
            return;
        }
        if (a->sel >= 0 && step_to(a, a->kb) >= 0)
            return;
        if (own_piece(a, a->kb)) {
            a->sel = a->kb;
            a->npart = 0;
        } else {
            deselect(a);
        }
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    (void)version;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

static bool close_event(struct wlwin *w)
{
    (void)w;
    return true;
}

/* ---- the pieces on a board, to look at ---- */

static int write_sheet(const char *path, int size)
{
    size = LM_CLAMP(size, 24, 400);
    int W = 4 * size, H = size;
    uint8_t *img = malloc((size_t)W * (size_t)H * 3);
    if (!img)
        return 1;
    for (int k = 0; k < 4; k++) {
        uint32_t *px = piece_picture(k / 2, k & 1, size);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                uint32_t bg = SQ_DARK, p = px ? px[y * size + x] : 0;
                float al = (p >> 24) / 255.0f;
                uint8_t *o = img + ((size_t)y * (size_t)W + (size_t)(k * size + x)) * 3;
                for (int ch = 0; ch < 3; ch++) {
                    int sh = 16 - 8 * ch;
                    o[ch] = (uint8_t)lroundf(((p >> sh) & 255) * al + ((bg >> sh) & 255) * (1 - al));
                }
            }
        free(px);
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(img);
        return 1;
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    fwrite(img, 3, (size_t)W * (size_t)H, f);
    fclose(f);
    free(img);
    return 0;
}

/* ---- the selftest ---- */

static int selftest(void)
{
    int bad = 0;
#define ST(cond, ...)                                                                                                                        \
    do {                                                                                                                                     \
        if (!(cond)) {                                                                                                                       \
            bad++;                                                                                                                           \
            fprintf(stderr, "selftest: " __VA_ARGS__);                                                                                       \
            fprintf(stderr, "\n");                                                                                                           \
        }                                                                                                                                    \
    } while (0)
    /* the squares both ways round */
    static struct app a;
    a.win.bw = 900;
    a.win.bh = 680;
    struct lay L;
    layout(&a, &L);
    for (int fl = 0; fl < 2; fl++)
        for (int s = 0; s < 32; s++) {
            int x, y;
            sq_xy(&L, fl, s, &x, &y);
            ST(sq_at(&L, fl, x + L.cs / 2, y + L.cs / 2) == s, "square %d (flipped %d) does not go round", s, fl);
        }
    ST(sq_at(&L, false, L.bx + L.cs / 2, L.by + 7 * L.cs + L.cs / 2) == dr_square_parse("a1"), "a1 is bottom left");
    ST(sq_at(&L, false, L.bx + L.cs + L.cs / 2, L.by + 7 * L.cs + L.cs / 2) < 0, "b1 is a light square");
    /* the pieces: a body, see-through corners, white lighter than black, a king differs from a man */
    uint32_t *pic[4];
    for (int k = 0; k < 4; k++)
        pic[k] = piece_picture(k / 2, k & 1, 64);
    for (int k = 0; k < 4; k++) {
        int body = 0;
        for (int i = 0; i < 64 * 64; i++)
            body += (pic[k][i] >> 24) > 200;
        ST(body > 1600 && body < 3000, "piece %d has a body of %d pixels", k, body);
        ST((pic[k][0] >> 24) == 0, "piece %d has a see-through corner", k);
    }
    uint32_t wc = pic[0][32 * 64 + 20], bc = pic[2][32 * 64 + 20];
    ST(((wc >> 8) & 255) > ((bc >> 8) & 255) + 100, "a white man is lighter than a black one");
    int diff = 0;
    for (int i = 0; i < 64 * 64; i++)
        diff += pic[0][i] != pic[1][i];
    ST(diff > 200, "a king looks different from a man (%d pixels)", diff);
    for (int k = 0; k < 4; k++)
        free(pic[k]);
    /* the clicks: a selected man, the square it goes to */
    dr_game_init(&a.g, NULL, NULL);
    a.ai = drai_new(4);
    a.human = -1;
    a.level = 0;
    a.sel = -1;
    refresh_legal(&a);
    a.sel = dr_square_parse("c3");
    ST(step_to(&a, dr_square_parse("d4")) == 1 && a.g.n == 1, "c3 then d4 plays c3-d4");
    /* two captures to one square: the first click asks for the way, a step settles it */
    dr_game_free(&a.g);
    dr_game_init(&a.g, "W:WKa1:Bb6,g3,g5,b2", NULL);
    refresh_legal(&a);
    a.sel = dr_square_parse("a1");
    a.npart = 0;
    ST(step_to(&a, dr_square_parse("a7")) == 0 && a.g.n == 0, "a7 alone is not enough");
    ST(step_to(&a, dr_square_parse("f6")) == 1 && a.g.n == 1 && dr_count(&a.g.pos, DR_BLACK) == 0, "the way through f6 finishes the capture of four");
    /* a capture that goes only one way is finished by its first step */
    dr_game_free(&a.g);
    dr_game_init(&a.g, "W:Wa1:Bb2,d4,d6", NULL);
    refresh_legal(&a);
    a.sel = dr_square_parse("a1");
    a.npart = 0;
    ST(step_to(&a, dr_square_parse("c3")) == 1 && dr_count(&a.g.pos, DR_BLACK) == 0, "a1, c3 finishes a1:c3:e5:c7");
    /* the engine plays legal moves through the window's own thread */
    dr_game_free(&a.g);
    dr_game_init(&a.g, NULL, NULL);
    a.level = 1;
    a.human = DR_BLACK;
    a.delay_ms = 0;
    refresh_legal(&a);
    for (int i = 0; i < 6 && status(&a) == DR_ONGOING; i++) {
        if (engine_to_move(&a)) {
            think_start(&a, 0);
            while (a.tk.started) {
                usleep(2000);
                think_collect(&a, now_ms());
            }
        } else {
            play(&a, &a.legal[0]);
        }
    }
    ST(a.g.n == 6, "six moves through the thread (%d)", a.g.n);
    dr_game_free(&a.g);
    /* the request to Claude and its answer */
    {
        const char *e = NULL;
        struct dr_game g;
        dr_game_init(&g, NULL, &e);
        static struct dr_move legal[DR_MAX_MOVES];
        static char names[DR_MAX_MOVES][64], user[8192], body[32768];
        static const char *list[DR_MAX_MOVES];
        int n = claude_moves(&g.pos, legal, names);
        for (int i = 0; i < n; i++)
            list[i] = names[i];
        claude_text(&g, user, sizeof(user));
        ST(n == 7 && strstr(user, "You play White") && askclaude_move_body("claude-sonnet-5-5", SYSTEM_PROMPT, user, list, n, body, sizeof(body)) &&
           strstr(body, "\"c3-d4\""), "the request");
        char comment[ASKCLAUDE_COMMENT + 1], err[160];
        int i = askclaude_move_read("{\"content\":[{\"type\":\"text\",\"text\":\"{\\\"move\\\":\\\"c3-d4\\\",\\\"comment\\\":\\\"Hello\\\"}\"}]}", list, n,
                                    comment, sizeof(comment), err, sizeof(err));
        ST(i >= 0 && !strcmp(list[i], "c3-d4") && !strcmp(comment, "Hello"), "the answer");
        ST(askclaude_move_read("{\"stop_reason\":\"refusal\",\"content\":[]}", list, n, comment, sizeof(comment), err, sizeof(err)) < 0, "a refusal");
        dr_game_free(&g);
    }
    drai_free(a.ai);
    if (!bad)
        printf("mellagui-draughts selftest ok\n");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    int level = -1, win_w = 900, win_h = 680, delay = 350, side_arg = -1;
    const char *fen = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && i + 1 < argc) {
            const char *path = argv[++i];
            int size = i + 1 < argc ? atoi(argv[++i]) : 120;
            return write_sheet(path, size);
        }
        if (!strcmp(argv[i], "--level") && i + 1 < argc) {
            const char *v = argv[++i];
            level = !strcmp(v, "ai") ? LEVEL_CLAUDE : atoi(v);
            if (level < 0 || level > LEVEL_CLAUDE) {
                fprintf(stderr, "mellagui-draughts: --level wants 0 (two players) to %d, or ai (Claude)\n", drai_level_count());
                return 2;
            }
        } else if (!strcmp(argv[i], "--black")) {
            side_arg = DR_BLACK;
        } else if (!strcmp(argv[i], "--white")) {
            side_arg = DR_WHITE;
        } else if (!strcmp(argv[i], "--fen") && i + 1 < argc) {
            fen = argv[++i];
            struct dr_pos probe;
            const char *err = NULL;
            if (dr_set_fen(&probe, fen, &err) < 0) {
                fprintf(stderr, "mellagui-draughts: bad position: %s\n", err);
                return 2;
            }
        } else if (!strcmp(argv[i], "--delay") && i + 1 < argc) {
            delay = atoi(argv[++i]);
            delay = LM_CLAMP(delay, 0, 5000);
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 300 || win_h < 300) {
                fprintf(stderr, "mellagui-draughts: --size wants a size like 900x680\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: mellagui-draughts [--level 0..%d|ai] [--black|--white] [--fen FEN] [--size WxH] [--delay MS] | --selftest | --sheet FILE.ppm [SIZE]\n",
                    drai_level_count());
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_DRAUGHTS_DUMP");
    static struct app a;
    stats_load(&a.st);
    if (level >= 0)
        a.st.level = level;
    a.level = a.st.level;
    a.delay_ms = delay;
    a.start_fen = fen;
    a.hover = -1;
    a.sel = a.kb = -1;
    a.pc_hover = a.pc_down = -1;
    a.msb_grab = -1;
    a.mtop = -1;
    a.ai = drai_new(32);
    if (!a.ai)
        return 1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event, .close = close_event };
    if (wlwin_connect(&a.win, "mellagui-draughts", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Draughts"), "mellagui.draughts", win_w, win_h, 460, 380) < 0)
        return 1;
    new_game(&a, side_arg >= 0 ? side_arg : a.st.human);
    if (a.level == LEVEL_CLAUDE && engine_to_move(&a)) {    /* a request costs money: opening the window does not make one by itself */
        a.cc_failed = true;
        say(&a, "It is Claude's move: press R to ask for it");
    }
    while (a.win.running) {
        struct wlrail R;
        rails(&a, &R);
        int timeout = wlrail_loop(&a.win, &a.ran, &R, a.hover, -1);
        if (engine_to_move(&a) && !a.tk.started && a.prompt == P_NONE)
            think_start(&a, 0);
        if (a.tk.started && (timeout < 0 || timeout > 25))
            timeout = 25;                                               /* look at the thread often while it works */
        if (a.cc && (timeout < 0 || timeout > 100))
            timeout = 100;
        if (a.msg[0] && (timeout < 0 || timeout > 500))
            timeout = 500;
        if (!wlwin_step(&a.win, timeout))
            break;
        int64_t now = now_ms();
        think_collect(&a, now);
        claude_collect(&a);
        if (a.tk.started) {
            static int shown_depth = -1;
            int d = __atomic_load_n(&a.tk.depth, __ATOMIC_RELAXED);
            if (d != shown_depth) {
                shown_depth = d;
                a.win.redraw = true;
            }
        }
        if (a.has_hint && now - a.hint_ms > HINT_SHOW_MS) {
            a.has_hint = false;
            a.win.redraw = true;
        }
        if (a.msg[0] && now - a.msg_ms >= 6000) {
            a.msg[0] = 0;
            a.win.redraw = true;
        }
    }
    think_cancel(&a);
    stats_save(&a.st);
    sprites_free(&a);
    dr_game_free(&a.g);
    drai_free(a.ai);
    wlwin_destroy(&a.win);
    return 0;
}
