/* mellagui-gomoku - five in a row on a 15 x 15 board, against the computer or a friend.
 *
 * The rules and the computer are client/gomoku.[ch]; this file is the window: the board, the pointer and the keys, the computer in a thread of its own,
 * the cards, the results, the test dump. Built like mellagui-draughts.
 *
 *   mellagui-gomoku [--level 0..6] [--black|--white] [--rule free|exact] [--moves "h8 i9 ..."] [--size WxH] [--delay MS] | --selftest | --sheet FILE.ppm [SIZE]
 *
 * Level 0 = two players on one screen, 1 .. 6 the computer (gmai_level), ai (key A) = Claude (Settings > Assistant; every move is a billed request
 * through askclaude.c, a failed one is asked again only by R). Black moves first. A click on an empty point puts a stone there; the arrow keys
 * move a frame and Enter / Space put one. N new game, U / Backspace take a move back, H a hint, M the stones' numbers, L / 0 .. 6 the level, F1 the keys.
 * The level button's menu also chooses the rule: five or more (freestyle) or exactly five.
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

#include "aiconf.h"
#include "askclaude.h"
#include "font.h"
#include "gomoku.h"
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
#define PANEL_W 230
#define HINT_MS 1200
#define HINT_SHOW_MS 12000
#define WOOD 0xdcb46eu
#define WOOD_EDGE 0x8a6330u
#define GRID 0x4a3520u

#define LEVEL_CLAUDE (gmai_level_count() + 1)                 /* above the computer's levels: every move is a billed request */

enum prompt { P_NONE, P_NEW, P_OVER, P_HELP };
enum { B_NEW, B_UNDO, B_HINT, B_NUMBERS, B_LEVEL, B_HELP, B_COUNT };
#define MENU_FREE (LEVEL_CLAUDE + 1)              /* the level menu's two rule entries after the levels */
#define MENU_EXACT (LEVEL_CLAUDE + 2)

struct stats {
    int played, won, drawn, lost;
    int level;                                          /* 0 = two players */
    int human;                                          /* GM_BLACK or GM_WHITE */
    int rule;
    bool numbers;
};

struct think {
    pthread_t th;
    bool started;
    int mode;                                           /* 0 = a move to play, 1 = a hint */
    int ticket;
    int done, depth;                                    /* atomic */
    struct gm_game g;
    struct gmai_limits lim;
    struct gmai_result res;
    int64_t t0;
};

struct app {
    struct wlwin win;
    struct gm_game g;
    struct gmai *ai;
    int human;                                          /* -1 = both (two players) */
    int level;
    int kb;                                             /* the keyboard's point, -1 none */
    int hover;                                          /* the rail button under the pointer */
    int hpoint;                                         /* the point under the pointer, -1 */
    double px, py;
    bool has_pointer;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    struct think tk;
    int ticket;
    int hint;                                           /* -1 none */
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
    int mtop, msb_grab;                                 /* the move list: its first row (-1 = follow the newest), the held bar */
    uint32_t *spr[3];                                   /* the stones at the size of a point (buffer pixels) */
    int sprsz;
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
    int64_t now = now_ms();
    if (!a->settings || !a->win.c || (now - a->last_sound_ms < 90 && strcmp(name, "win") && strcmp(name, "no")))
        return;
    a->last_sound_ms = now;
    WLC_SEND(a->win.c, a->settings, LM_MELLAGUI_SETTINGS_V1_REQ_SET, { .s = "card-sound" }, { .s = name });
    wlc_flush(a->win.c);
}

static const char *colour_name(int c) { return c == GM_BLACK ? tr("Black") : tr("White"); }
static const char *level_name(int level) { return level == 0 ? tr("Two players") : level == LEVEL_CLAUDE ? tr("Claude") : tr(gmai_level_name(level)); }
static const char *rule_name(int rule) { return rule == GM_EXACT ? tr("exactly five") : tr("five or more"); }

/* ---- the results ---- */

static void stats_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/gomoku.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/gomoku.conf", h && *h ? h : ".");
}

static void stats_load(struct stats *s)
{
    memset(s, 0, sizeof(*s));
    s->level = 3;
    s->human = GM_BLACK;
    char path[PATH_MAX];
    stats_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[128], word[32];
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "played = %d", &v) == 1) s->played = v;
        else if (sscanf(line, "won = %d", &v) == 1) s->won = v;
        else if (sscanf(line, "drawn = %d", &v) == 1) s->drawn = v;
        else if (sscanf(line, "lost = %d", &v) == 1) s->lost = v;
        else if (sscanf(line, "level = %d", &v) == 1) s->level = LM_CLAMP(v, 0, LEVEL_CLAUDE);
        else if (sscanf(line, "side = %31s", word) == 1) s->human = !strcmp(word, "white") ? GM_WHITE : GM_BLACK;
        else if (sscanf(line, "rule = %31s", word) == 1) s->rule = !strcmp(word, "exact") ? GM_EXACT : GM_FREESTYLE;
        else if (sscanf(line, "numbers = %31s", word) == 1) s->numbers = !strcmp(word, "yes");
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
    fprintf(f, "played = %d\nwon = %d\ndrawn = %d\nlost = %d\nlevel = %d\nside = %s\nrule = %s\nnumbers = %s\n", s->played, s->won, s->drawn, s->lost, s->level,
            s->human == GM_WHITE ? "white" : "black", s->rule == GM_EXACT ? "exact" : "free", s->numbers ? "yes" : "no");
    fclose(f);
}

/* ---- the geometry: 15 x 15 points, a wooden margin of one step round them (the letters and numbers are in it) ---- */

struct lay {
    int cs;                                             /* the step between two points */
    int bx, by;                                         /* the point a15 (top left) */
    bool panel;
    int px, pw;
};

static void layout(const struct app *a, struct lay *L)
{
    int W = a->win.bw - WLRAIL_W, H = a->win.bh - STAT_H;
    int cs_panel = LM_MIN((H - 12) / 16, (W - PANEL_W - 30) / 16), cs_full = LM_MIN((H - 12) / 16, (W - 12) / 16);
    L->panel = cs_panel >= 22;
    L->cs = LM_MAX(12, L->panel ? cs_panel : cs_full);
    L->pw = L->panel ? PANEL_W : 0;
    int total = 16 * L->cs + (L->panel ? 18 + L->pw : 0);
    int x0 = WLRAIL_W + LM_MAX(6, (W - total) / 2);
    L->bx = x0 + L->cs;
    L->by = LM_MAX(6, (H - 16 * L->cs) / 2) + L->cs;
    L->px = x0 + 16 * L->cs + 18;
}

static void point_xy(const struct lay *L, int p, int *x, int *y)
{
    *x = L->bx + gm_x(p) * L->cs;
    *y = L->by + (GM_N - 1 - gm_y(p)) * L->cs;
}

/* the point nearest to (px, py), when it is within half a step; -1 otherwise */
static int point_at(const struct lay *L, double px, double py)
{
    int i = (int)floor((px - L->bx) / L->cs + 0.5), j = (int)floor((py - L->by) / L->cs + 0.5);
    if (i < 0 || i >= GM_N || j < 0 || j >= GM_N)
        return -1;
    return gm_at(i, GM_N - 1 - j);
}

/* ---- the game ---- */

static bool over(const struct app *a) { return a->g.winner != 0; }
static bool human_turn(const struct app *a) { return !over(a) && (a->human < 0 || a->g.side == a->human); }
static bool engine_to_move(const struct app *a) { return a->level > 0 && a->human >= 0 && a->g.side != a->human && !over(a) && !a->cc && !a->cc_failed; }

static bool thinking(const struct app *a) { return (a->tk.started && a->tk.mode == 0) || a->cc; }

static void claude_stop(struct app *a)
{
    askclaude_free(a->cc);
    a->cc = NULL;
    a->cc_failed = false;
}

/* ---- what Claude is asked ---- */

static const char SYSTEM_PROMPT[] =
    "You are playing gomoku (five in a row) against a person, in a small desktop program, on a board of 15 x 15 points. Choose the strongest move you "
    "can from the list of legal moves: first win if you can, then block the opponent's five, then look at open fours and threes of both sides. "
    "With the move, write a comment to your opponent: one short, friendly sentence in English (at most 120 characters) about the position or your "
    "idea. Plain text, no emoji.";

/* would a stone of `colour` on the empty point p make five? */
static bool makes_five(const struct gm_game *g, int p, int colour)
{
    struct gm_game t = *g;
    t.side = colour;
    return gm_play(&t, p) == 0 && t.winner == colour;
}

/* the points offered: the empty ones near the stones (the middle of an empty board); `names` gets them, returns how many */
static int claude_moves(const struct gm_game *g, char names[GM_CELLS][4])
{
    int n = 0;
    for (int p = 0; p < GM_CELLS; p++)
        if (!g->winner && !g->b[p] && (g->n ? g->near[p] > 0 : abs(gm_x(p) - 7) <= 1 && abs(gm_y(p) - 7) <= 1))
            gm_name(p, names[n++]);
    return n;
}

static void claude_text(const struct gm_game *g, char *user, size_t size)
{
    size_t u = 0;
    cli_addf(user, size, &u, "You play %s (%c). It is your move. Rule: %s wins.\nBoard (X = Black, O = White; columns a-o from the left, row 1 at the bottom):\n"
        "    a b c d e f g h i j k l m n o\n", g->side == GM_BLACK ? "Black" : "White", g->side == GM_BLACK ? 'X' : 'O', g->rule == GM_EXACT ? "exactly five" : "five or more");
    for (int y = GM_N - 1; y >= 0; y--) {
        cli_addf(user, size, &u, "%2d ", y + 1);
        for (int x = 0; x < GM_N; x++)
            cli_addf(user, size, &u, " %c", ".XO"[g->b[gm_at(x, y)]]);
        cli_addf(user, size, &u, "\n");
    }
    cli_addf(user, size, &u, "Moves of the game so far (Black began):");
    char name[4];
    for (int i = 0; i < g->n; i++) {
        gm_name(g->moves[i], name);
        cli_addf(user, size, &u, " %s", name);
    }
    cli_addf(user, size, &u, "%s\n", g->n ? "" : " none yet");
    for (int k = 0; k < 2; k++) {                           /* what the program can see at once: a five to make, a five to stop */
        int colour = k ? 3 - g->side : g->side;
        cli_addf(user, size, &u, "%s:", k ? "Points where your opponent would make five next" : "Points where you make five now");
        int found = 0;
        for (int p = 0; p < GM_CELLS; p++)
            if (!g->b[p] && g->near[p] && makes_five(g, p, colour)) {
                gm_name(p, name);
                cli_addf(user, size, &u, " %s", name);
                found++;
            }
        cli_addf(user, size, &u, "%s\n", found ? "" : " none");
    }
    cli_addf(user, size, &u, "The legal moves you may choose from are in the answer's schema.\n");
}

static void claude_failed(struct app *a, const char *why)
{
    a->cc_failed = true;                                    /* never again by itself: every try costs money */
    say(a, tr("%s  (R asks again)"), why);
}

static void claude_ask(struct app *a)
{
    static char names[GM_CELLS][4];
    static const char *list[GM_CELLS];
    static char body[16384];
    char model[96], user[4096], err[160];
    snprintf(err, sizeof(err), "%s", tr("Cannot ask Claude."));
    int n = claude_moves(&a->g, names);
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

static void think_info(const struct gmai_result *r, void *ud)
{
    struct think *t = ud;
    __atomic_store_n(&t->depth, r->depth, __ATOMIC_RELAXED);
}

struct think_job {
    struct think *t;
    struct gmai *ai;
};

static void *think_thread(void *arg)
{
    struct think_job *j = arg;
    struct think *t = j->t;
    gmai_search(j->ai, &t->g, &t->lim, &t->res, think_info, t);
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
    gmai_stop(a->ai);
    pthread_join(t->th, NULL);
    t->started = false;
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
    t->done = t->depth = 0;
    t->g = a->g;
    if (mode == 1) {
        memset(&t->lim, 0, sizeof(t->lim));
        t->lim.time_ms = HINT_MS;
        t->lim.vcf = true;
    } else {
        gmai_level(a->level, &t->lim);
    }
    t->lim.seed = (uint32_t)a->g.n * 2654435761u ^ (uint32_t)a->st.played * 40503u ^ (uint32_t)time(NULL);
    struct think_job *j = malloc(sizeof(*j));
    if (!j)
        return;
    j->t = t;
    j->ai = a->ai;
    t->t0 = now_ms();
    if (pthread_create(&t->th, NULL, think_thread, j) != 0) {
        free(j);
        return;
    }
    t->started = true;
    a->win.redraw = true;
}

static void bank(struct app *a)
{
    if (a->banked || a->level == 0 || a->human < 0)
        return;
    a->banked = true;
    a->st.played++;
    if (a->g.winner == GM_DRAW)
        a->st.drawn++;
    else if (a->g.winner == a->human)
        a->st.won++;
    else
        a->st.lost++;
    stats_save(&a->st);
}

static const char *result_text(const struct app *a)
{
    static char t[160];
    int w = a->g.winner;
    if (w == GM_DRAW)
        return tr("The board is full: a draw");
    if (a->human < 0)
        snprintf(t, sizeof(t), tr("%s has five in a row and wins"), colour_name(w));
    else if (w == a->human)
        snprintf(t, sizeof(t), tr("Five in a row - you win!"));
    else
        snprintf(t, sizeof(t), tr("%s has five in a row and wins"), a->level == LEVEL_CLAUDE ? tr("Claude") : tr("The computer"));
    return t;
}

static void finish(struct app *a)
{
    think_cancel(a);
    bank(a);
    a->prompt = P_OVER;
    a->pc_hover = a->pc_down = -1;
    a->hint = -1;
    bool lost = a->human >= 0 && a->g.winner != GM_DRAW && a->g.winner != a->human;
    sound(a, a->g.winner == GM_DRAW ? "draw" : lost ? "no" : "win");
}

static bool play(struct app *a, int p)
{
    if (a->tk.started && a->tk.mode == 1)
        think_cancel(a);
    if (gm_play(&a->g, p) < 0)
        return false;
    a->msg[0] = 0;
    a->mtop = -1;
    a->hint = -1;
    a->win.redraw = true;
    if (over(a))
        finish(a);
    else
        sound(a, "place");
    return true;
}

static void new_game(struct app *a, int human, const char *moves)
{
    think_cancel(a);
    gm_init(&a->g, a->st.rule);
    if (moves) {
        char buf[2048];
        snprintf(buf, sizeof(buf), "%s", moves);
        for (char *t = strtok(buf, " ,"); t; t = strtok(NULL, " ,"))
            gm_play(&a->g, gm_parse(t));
    }
    gmai_clear(a->ai);
    a->human = a->level == 0 ? -1 : human;
    if (a->level > 0)
        a->st.human = human;
    a->banked = false;
    a->prompt = P_NONE;
    a->hint = -1;
    a->msg[0] = a->comment[0] = 0;
    a->kb = -1;
    a->mtop = -1;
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
        a->human = a->g.side;
    if (level == 0)
        say(a, tr("Two players"));
    else
        {
        if (level == LEVEL_CLAUDE)
            say(a, tr("Opponent: Claude"));
        else
            say(a, tr("Level %d: %s"), level, level_name(level));
    }
}

static void set_rule(struct app *a, int rule)
{
    if (rule == a->st.rule)
        return;
    a->st.rule = rule;
    stats_save(&a->st);
    if (a->g.n == 0) {
        a->g.rule = rule;
        say(a, tr("The rule: %s"), rule_name(rule));
    } else {
        say(a, tr("The rule from the next game on: %s"), rule_name(rule));
    }
}

static void undo(struct app *a)
{
    think_cancel(a);
    if (a->g.n == 0)
        return;
    int back = 1;
    if (a->level > 0 && a->human >= 0 && a->g.side == a->human && a->g.n >= 2)
        back = 2;                                       /* the computer's answer and the person's stone */
    if (a->level > 0 && a->human >= 0 && a->g.winner && a->g.winner == a->human)
        back = 1;                                       /* (the person's stone ended the game) */
    for (int i = 0; i < back; i++)
        gm_undo(&a->g);
    a->prompt = P_NONE;
    a->banked = false;
    a->hint = -1;
    a->mtop = -1;
    a->comment[0] = 0;
    say(a, back == 2 ? tr("Two moves taken back") : tr("One move taken back"));
    sound(a, "place");
}

static void ask_hint(struct app *a)
{
    if (over(a) || a->tk.started || a->prompt != P_NONE)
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
        return;
    pthread_join(t->th, NULL);
    t->started = false;
    if (t->ticket != a->ticket)
        return;
    if (t->mode == 1) {
        if (t->res.has && t->res.move >= 0) {
            a->hint = t->res.move;
            a->hint_ms = now;
            char nm[4];
            gm_name(a->hint, nm);
            say(a, tr("Hint: %s%s"), nm, t->res.vcf || t->res.score > GMAI_WIN_MAX ? tr(" - it wins") : "");
        }
        a->win.redraw = true;
        return;
    }
    if (t->res.has && engine_to_move(a))
        play(a, t->res.move);
}

static void claude_collect(struct app *a, const struct lay *L)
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
    static char names[GM_CELLS][4];
    static const char *list[GM_CELLS];
    int n = claude_moves(&a->g, names);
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
    play(a, gm_parse(list[i]));
    if (!L->panel && a->comment[0])                         /* no room beside the board: it passes by at the bottom */
        say(a, tr("Claude: %s"), a->comment);
}

static void put_at(struct app *a, int p)
{
    if (p < 0 || a->prompt != P_NONE)
        return;
    if (over(a) || thinking(a))
        return;
    if (!human_turn(a))
        return;
    if (a->g.b[p]) {
        say(a, tr("That point is taken"));
        return;
    }
    play(a, p);
}

/* ---- the stones ---- */

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* A stone as Go stones look: round, lit from the top left, a soft shadow down and right. Straight ARGB, see-through round it. */
static uint32_t *stone_picture(int colour, int size)
{
    uint32_t *px = calloc((size_t)size * (size_t)size, sizeof(uint32_t));
    if (!px)
        return NULL;
    float c = size / 2.0f, R = size * 0.46f, ss = size / 48.0f;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float dx = x + 0.5f - c, dy = y + 0.5f - c, d = sqrtf(dx * dx + dy * dy);
            float sdx = dx - 1.5f * ss, sdy = dy - 2.5f * ss, sd = sqrtf(sdx * sdx + sdy * sdy);
            float sh = clamp01((R + 1.5f * ss - sd) / (3 * ss)) * 0.35f;
            float cov = clamp01(R - d + 0.5f);
            if (cov <= 0 && sh <= 0)
                continue;
            float hx = dx + R * 0.35f, hy = dy + R * 0.4f, hd = sqrtf(hx * hx + hy * hy) / R;   /* the bright spot */
            float r, g, b;
            if (colour == GM_BLACK) {
                float v = 0.10f + 0.10f * clamp01(1 - d / R) + 0.45f * powf(clamp01(1 - hd * 1.6f), 2.0f);
                r = g = v;
                b = v * 1.08f;
            } else {
                float v = 0.80f + 0.16f * clamp01(1 - hd) - 0.12f * clamp01(d / R - 0.75f) * 4;
                r = v;
                g = v * 0.99f;
                b = v * 0.95f;
            }
            float a = cov + sh * (1 - cov);
            if (a <= 0)
                continue;
            float k = cov / a;
            uint32_t R8 = (uint32_t)lroundf(clamp01(r * k) * 255), G8 = (uint32_t)lroundf(clamp01(g * k) * 255), B8 = (uint32_t)lroundf(clamp01(b * k) * 255);
            px[(size_t)y * (size_t)size + (size_t)x] = (uint32_t)lroundf(a * 255) << 24 | R8 << 16 | G8 << 8 | B8;
        }
    return px;
}

static void sprites_free(struct app *a)
{
    for (int c = 0; c < 3; c++) {
        free(a->spr[c]);
        a->spr[c] = NULL;
    }
}

/* a stone centred on (cx, cy), `cs` across; ghost = a lighter one where the pointer is */
static void draw_stone(struct app *a, int colour, int cx, int cy, int cs, bool ghost)
{
    int sc = wlwin_scale(&a->win), sz = cs * sc;
    if (sz != a->sprsz) {
        sprites_free(a);
        a->sprsz = sz;
    }
    if (!a->spr[colour])
        a->spr[colour] = stone_picture(colour, sz);
    uint32_t *src = a->spr[colour];
    if (!src)
        return;
    if (ghost) {
        static uint32_t *tmp;
        static int tmpsz;
        if (tmpsz != sz) {
            free(tmp);
            tmp = malloc((size_t)sz * (size_t)sz * sizeof(uint32_t));
            tmpsz = tmp ? sz : 0;
        }
        if (!tmp)
            return;
        for (int i = 0; i < sz * sz; i++)
            tmp[i] = ((src[i] >> 24) * 2 / 5) << 24 | (src[i] & 0xffffff);
        src = tmp;
    }
    wlwin_blit_px_over(&a->win, cx - cs / 2, cy - cs / 2, src, sz, sz, sz);
}

/* ---- painting ---- */

static void ring(struct wlwin *w, int cx, int cy, int r, uint32_t rgb)
{
    wlwin_round_fill(w, cx - r, cy - r, 2 * r, 2 * r, r, rgb);
}

static void paint_board(struct app *a, const struct lay *L)
{
    struct wlwin *w = &a->win;
    int cs = L->cs, x0 = L->bx - cs, y0 = L->by - cs, side = 16 * cs;
    wlwin_round_fill(w, x0 - 3, y0 - 3, side + 6, side + 6, 10, WOOD_EDGE);
    wlwin_round_fill(w, x0, y0, side, side, 8, WOOD);
    for (int i = 0; i < GM_N; i++) {                    /* the lines */
        wlwin_fill(w, L->bx, L->by + i * cs, 14 * cs + 1, 1, GRID);
        wlwin_fill(w, L->bx + i * cs, L->by, 1, 14 * cs + 1, GRID);
    }
    wlwin_fill(w, L->bx - 1, L->by - 1, 14 * cs + 3, 2, GRID);
    wlwin_fill(w, L->bx - 1, L->by + 14 * cs, 14 * cs + 3, 2, GRID);
    wlwin_fill(w, L->bx - 1, L->by - 1, 2, 14 * cs + 3, GRID);
    wlwin_fill(w, L->bx + 14 * cs, L->by - 1, 2, 14 * cs + 3, GRID);
    static const int STAR[5][2] = { { 3, 3 }, { 11, 3 }, { 7, 7 }, { 3, 11 }, { 11, 11 } };
    for (int k = 0; k < 5; k++) {
        int x, y, r = LM_MAX(2, cs / 9);
        point_xy(L, gm_at(STAR[k][0], STAR[k][1]), &x, &y);
        ring(w, x, y, r, GRID);
    }
    for (int i = 0; i < GM_N; i++) {                    /* the letters and numbers in the margin */
        char t[4] = { (char)('a' + i), 0 };
        wlwin_text(w, L->bx + i * cs - lm_font_text_width(t) / 2, L->by + 14 * cs + cs / 2 - LM_FONT_H / 2 + 2, t, 1, WOOD_EDGE, 0);
        snprintf(t, sizeof(t), "%d", GM_N - i);
        wlwin_text(w, L->bx - cs / 2 - lm_font_text_width(t) / 2 - 2, L->by + i * cs - LM_FONT_H / 2, t, 1, WOOD_EDGE, 0);
    }
    /* the stones */
    for (int i = 0; i < a->g.n; i++) {
        int p = a->g.moves[i], x, y;
        point_xy(L, p, &x, &y);
        draw_stone(a, a->g.b[p], x, y, cs, false);
        if (a->st.numbers && cs >= 20) {
            char t[12];
            snprintf(t, sizeof(t), "%d", i + 1);
            uint32_t c = a->g.b[p] == GM_BLACK ? 0xf0f0f0u : 0x202020u;
            if (i == a->g.n - 1)
                c = 0xe0392bu;
            wlwin_text(w, x - lm_font_text_width(t) / 2, y - LM_FONT_H / 2, t, 1, c, 0);
        }
    }
    if (a->g.n && !a->st.numbers) {                     /* the last stone: a red dot */
        int x, y, r = LM_MAX(3, cs / 7);
        point_xy(L, a->g.moves[a->g.n - 1], &x, &y);
        ring(w, x, y, r, 0xe0392bu);
    }
    if (a->g.winner == GM_BLACK || a->g.winner == GM_WHITE) {   /* the row of five: a line through it */
        int x1, y1, x2, y2;
        point_xy(L, a->g.win_from, &x1, &y1);
        point_xy(L, a->g.win_to, &x2, &y2);
        wlrail_line(w, x1, y1, x2, y2, LM_MAX(3, cs / 8), 0xe0392bu);
    }
    if (a->hint >= 0) {                                 /* the hint: a blue ring */
        int x, y, r = cs * 2 / 5, t = LM_MAX(2, cs / 12);
        point_xy(L, a->hint, &x, &y);
        ring(w, x, y, r, 0x2f7fd6u);
        ring(w, x, y, r - t, WOOD);
        int x0 = gm_x(a->hint) ? x - r : x, x1 = gm_x(a->hint) < GM_N - 1 ? x + r : x;       /* the lines through the point again */
        int y0 = gm_y(a->hint) < GM_N - 1 ? y - r : y, y1 = gm_y(a->hint) ? y + r : y;
        wlwin_fill(w, x0, y, x1 - x0 + 1, 1, GRID);
        wlwin_fill(w, x, y0, 1, y1 - y0 + 1, GRID);
    }
    if (a->hpoint >= 0 && !a->g.b[a->hpoint] && human_turn(a) && a->prompt == P_NONE && !thinking(a)) {
        int x, y;
        point_xy(L, a->hpoint, &x, &y);
        draw_stone(a, a->g.side, x, y, cs, true);
    }
    if (a->kb >= 0) {                                   /* the keyboard's point */
        int x, y, h = cs / 2, t = 2;
        point_xy(L, a->kb, &x, &y);
        uint32_t c = lm_theme.accent;
        wlwin_fill(w, x - h, y - h, 2 * h, t, c);
        wlwin_fill(w, x - h, y + h - t, 2 * h, t, c);
        wlwin_fill(w, x - h, y - h, t, 2 * h, c);
        wlwin_fill(w, x + h - t, y - h, t, 2 * h, c);
    }
}

struct mlist {
    int x, y, w, h, rowh, rows, total, top;
};

static void move_list(const struct app *a, const struct lay *L, struct mlist *m)
{
    m->x = L->px;
    m->w = L->pw;
    m->y = L->by - L->cs + 2 * LM_FONT_H + 16;
    int bottom = L->by + 15 * L->cs - (2 * LM_FONT_H + 16);
    m->h = bottom - m->y;
    m->rowh = LM_FONT_H + 4;
    int foot = a->tk.started || a->cc ? m->rowh + 4 : a->comment[0] ? 4 * m->rowh + 4 : 0;    /* "Thinking", or what Claude said */
    m->rows = LM_MAX(1, (m->h - 16 - foot) / m->rowh);
    m->total = (a->g.n + 1) / 2;
    int maxtop = LM_MAX(0, m->total - m->rows);
    m->top = a->mtop < 0 ? maxtop : LM_MIN(a->mtop, maxtop);
}

static void move_sbar(const struct mlist *m, struct wlsbar *sb)
{
    *sb = (struct wlsbar){ m->x + m->w - wlsbar_w() - 2, m->y + 6, wlsbar_w(), m->rows * m->rowh, m->total, m->rows, m->top };
}

static void paint_panel(struct app *a, const struct lay *L)
{
    if (!L->panel)
        return;
    struct wlwin *w = &a->win;
    int x = L->px, pw = L->pw;
    for (int k = 0; k < 2; k++) {
        int side = k == 0 ? GM_BLACK : GM_WHITE;
        char who[64], cnt[48];
        if (a->human < 0)
            snprintf(who, sizeof(who), "%s", colour_name(side));
        else if (side == a->human)
            snprintf(who, sizeof(who), tr("%s  (you)"), colour_name(side));
        else
            snprintf(who, sizeof(who), "%s  (%s)", colour_name(side), level_name(a->level));
        int stones = (a->g.n + (side == GM_BLACK ? 1 : 0)) / 2;
        {
            int k = snprintf(cnt, sizeof(cnt), trn("%d stone", "%d stones", stones), stones);
            snprintf(cnt + k, sizeof(cnt) - (size_t)k, "%s", side == GM_BLACK ? tr(", moves first") : "");
        }
        int y = k == 0 ? L->by - L->cs : L->by + 15 * L->cs - 2 * LM_FONT_H - 6;
        wlwin_round_fill(w, x - 1, y, 16, 16, 8, lm_theme.text_dim);
        wlwin_round_fill(w, x, y + 1, 14, 14, 7, side == GM_WHITE ? 0xf0eee8u : 0x202024u);
        wlwin_text_bold(w, x + 20, y, who, 1, a->g.side == side && !over(a) ? lm_theme.accent : lm_theme.text_bright, pw - 20);
        wlwin_text(w, x + 20, y + LM_FONT_H + 4, cnt, 1, lm_theme.text_dim, pw - 20);
    }
    struct mlist m;
    move_list(a, L, &m);
    wlwin_round_fill(w, x, m.y, pw, m.h, 10, lm_theme.bar);
    struct wlsbar sb;
    move_sbar(&m, &sb);
    int tw = pw - 24 - (wlsbar_on(&sb) ? wlsbar_w() : 0);
    for (int r = m.top; r < m.total && r < m.top + m.rows; r++) {
        char line[64], b1[4], w1[4] = "";
        gm_name(a->g.moves[2 * r], b1);
        if (2 * r + 1 < a->g.n)
            gm_name(a->g.moves[2 * r + 1], w1);
        snprintf(line, sizeof(line), "%3d.  %-4s  %s", r + 1, b1, w1);
        wlwin_text(w, x + 12, m.y + 8 + (r - m.top) * m.rowh, line, 1, r == m.total - 1 ? lm_theme.text_bright : lm_theme.text_soft, tw);
    }
    if (!a->g.n) {
        char t[80];
        snprintf(t, sizeof(t), tr("Rule: %s"), rule_name(a->g.rule));
        wlwin_text(w, x + 12, m.y + 8, t, 1, lm_theme.text_dim, tw);
    }
    wlsbar_paint(w, &sb, a->msb_grab >= 0 || (a->has_pointer && wlsbar_has(&sb, a->px, a->py)));
    if (a->tk.started) {
        char t[64];
        snprintf(t, sizeof(t), a->tk.mode ? tr("Looking... depth %d") : tr("Thinking... depth %d"), __atomic_load_n(&a->tk.depth, __ATOMIC_RELAXED));
        wlwin_text_bold(w, x + 12, m.y + m.h - LM_FONT_H - 8, t, 1, lm_theme.accent, pw - 20);
    } else if (a->cc) {
        char t[64];
        snprintf(t, sizeof(t), tr("Claude is thinking... %d s"), a->cc_secs);
        wlwin_text_bold(w, x + 12, m.y + m.h - LM_FONT_H - 8, t, 1, lm_theme.accent, pw - 20);
    } else if (a->comment[0]) {
        char lines[4][ASKCLAUDE_COMMENT + 1];
        int n = askclaude_wrap(a->comment, pw - 24, lm_font_text_width, lines, 4);
        for (int i = 0; i < n; i++)
            wlwin_text(w, x + 12, m.y + m.h - 8 - (n - i) * m.rowh, lines[i], 1, lm_theme.accent, pw - 20);
    }
}

static void paint_status(struct app *a)
{
    struct wlwin *w = &a->win;
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    char line[200];
    if (over(a))
        snprintf(line, sizeof(line), "%s", result_text(a));
    else if (a->cc)
        snprintf(line, sizeof(line), tr("Claude is thinking ... %d s"), a->cc_secs);
    else if (a->tk.started && a->tk.mode == 0)
        snprintf(line, sizeof(line), tr("The computer is thinking ..."));
    else if (a->human < 0)
        snprintf(line, sizeof(line), tr("%s to move"), colour_name(a->g.side));
    else
        snprintf(line, sizeof(line), "%s", human_turn(a) ? tr("Your move") : a->level == LEVEL_CLAUDE ? tr("Claude's move") : tr("The computer's move"));
    bool msg = a->msg[0] && now_ms() - a->msg_ms < 6000;
    if (msg)
        wlwin_text_bold(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, a->msg, 1, lm_theme.text_bright, w->bw - WLRAIL_W - 24);
    else
        wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, line, 1, lm_theme.text_soft, w->bw - WLRAIL_W - 24);
    char right[160];
    snprintf(right, sizeof(right), tr("%s, %s   Won %d  Drawn %d  Lost %d"), level_name(a->level), rule_name(a->st.rule), a->st.won, a->st.drawn, a->st.lost);
    int rw = lm_font_text_width(right);
    if (!msg && w->bw - WLRAIL_W - 24 > rw + lm_font_text_width(line) + 20)
        wlwin_text(w, w->bw - rw - 12, y + (STAT_H - LM_FONT_H) / 2, right, 1, lm_theme.text_dim, rw);
}

/* ---- the rail ---- */

static void ic_undo(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - 7 + i, cy - i, 1, 2 * i + 1, c);
    wlwin_fill(w, cx - 3, cy - 1, 10, 3, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    const char *tips[B_COUNT] = { N_("New game  N"), N_("Take a move back  U"), N_("A hint  H"), N_("The stones' numbers  M"), N_("Level and rule  (L steps, 0 .. 6, A Claude)"), N_("Keys  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { NULL, ic_undo, NULL, NULL, NULL, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_teal, lm_theme.btn_slate, lm_theme.btn_purple, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_amber_lit, lm_theme.btn_teal_lit, lm_theme.btn_slate_lit, lm_theme.btn_purple_lit,
                                     lm_theme.btn_rose_lit };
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
        bool idle = (i == B_UNDO && a->g.n == 0) || (i == B_HINT && !human_turn(a));
        L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i],
                                         .text = i == B_NEW ? "N" : i == B_HINT ? "H" : i == B_NUMBERS ? "#" : i == B_LEVEL ? lv : i == B_HELP ? "?" : NULL,
                                         .base = base[i], .lite = lite[i], .show = true, .idle = idle, .lit = i == B_NUMBERS && a->st.numbers,
                                         .gap = i == B_NUMBERS || i == B_LEVEL, .bottom = i == B_HELP };
    }
}

/* the level button's menu: Two players, the levels, then the two rules; an entry's place is what it is */
static bool level_menu(struct app *a)
{
    char t[600] = "";
    size_t n = 0;
    for (int l = 0; l <= gmai_level_count() && n < sizeof(t); l++) {
        const char *mark = l == a->level ? "  \xe2\x80\xa2" : "";
        int k = l == 0 ? snprintf(t + n, sizeof(t) - n, tr("Two players%s"), mark) : snprintf(t + n, sizeof(t) - n, "\n%d   %s%s", l, level_name(l), mark);
        n += k > 0 ? (size_t)k : 0;
    }
    if (n < sizeof(t)) {                                    /* its place is LEVEL_CLAUDE; dim without a key */
        int k = snprintf(t + n, sizeof(t) - n, "\n%s%s", aiconf_ready() ? tr("Claude (AI)") : tr("~Claude (AI) - see Settings > Assistant"),
                         a->level == LEVEL_CLAUDE ? "  \xe2\x80\xa2" : "");
        n += k > 0 ? (size_t)k : 0;
    }
    if (n < sizeof(t)) {
        int k = snprintf(t + n, sizeof(t) - n, tr("\nRule: five or more%s\nRule: exactly five%s"), a->st.rule == GM_FREESTYLE ? "  \xe2\x80\xa2" : "",
                         a->st.rule == GM_EXACT ? "  \xe2\x80\xa2" : "");
        n += k > 0 ? (size_t)k : 0;
    }
    return wlwin_menu(&a->win, t);
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    wlrail_release(&a->ran);
    if (index == MENU_FREE)
        set_rule(a, GM_FREESTYLE);
    else if (index == MENU_EXACT)
        set_rule(a, GM_EXACT);
    else if (index >= 0)
        set_level(a, index);
    w->redraw = true;
}

/* ---- the cards ---- */

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    switch (a->prompt) {
    case P_NEW: *nb = 3; c->h = 150; c->w = 460; break;
    case P_OVER: *nb = 2; c->h = 150; c->w = 480; break;
    default: *nb = 1; c->h = 395; c->w = 600; break;
    }
    c->w = LM_MIN(c->w, a->win.bw - 16);
    c->h = LM_MIN(c->h, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static const char *const HELP_LINES[] = {
    N_("Gomoku: five in a row on a board of 15 x 15 points."),
    N_("Black and White put a stone on an empty point in turn; Black starts. The"),
    N_("stones stay where they are. Five of your own in a row - along a line, a"),
    N_("column or a diagonal - wins; a full board is a draw. By the rule \"exactly"),
    N_("five\" a row of six or more does not win (the level button chooses it)."),
    "",
    N_("Click a point to put a stone there. The arrow keys move a frame, Enter or"),
    N_("Space puts a stone, Esc lets go of the hint. N new game, U or Backspace"),
    N_("take a move back, H a hint, M the stones' numbers, L steps the level,"),
    N_("0 is two players and 1 .. 6 the computer. A is Claude (Settings >"),
    N_("Assistant): each of its moves is a billed request; R asks again."),
};

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    const char *title = a->prompt == P_NEW ? tr("New game") : a->prompt == P_OVER ? tr("Game over") : tr("Gomoku");
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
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
        snprintf(line2, sizeof(line2), tr("Black moves first. The rule: %s."), rule_name(a->st.rule));
        labels[1] = tr("As White");
        labels[2] = tr("As Black");
        cols[1] = lm_theme.btn_slate;
        cols[2] = lm_theme.btn_green;
    } else if (a->prompt == P_OVER) {
        snprintf(line, sizeof(line), "%s.", result_text(a));
        snprintf(line2, sizeof(line2), tr("%d stones. Played %d, won %d, drawn %d, lost %d."), a->g.n, a->st.played, a->st.won, a->st.drawn, a->st.lost);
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
    if (a->prompt == P_HELP || which == 0) {
        a->prompt = P_NONE;
        return;
    }
    if (a->prompt == P_NEW) {
        new_game(a, which == 1 ? GM_WHITE : GM_BLACK, NULL);
        return;
    }
    new_game(a, a->human < 0 ? GM_BLACK : a->human, NULL);
}

/* ---- paint and the dump ---- */

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof(tmp), "%.*s.new", PATH_MAX - 8, g_dump);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    char kb[4] = "-", hint[4] = "-", last[4] = "-", hov[4] = "-", wf[4] = "-", wt[4] = "-";
    if (a->kb >= 0)
        gm_name(a->kb, kb);
    if (a->hint >= 0)
        gm_name(a->hint, hint);
    if (a->g.n)
        gm_name(a->g.moves[a->g.n - 1], last);
    if (a->hpoint >= 0)
        gm_name(a->hpoint, hov);
    if (a->g.win_from >= 0) {
        gm_name(a->g.win_from, wf);
        gm_name(a->g.win_to, wt);
    }
    static const char *const WIN[4] = { "ongoing", "black", "white", "draw" };
    fprintf(f, "state turn=%c human=%c level=%d rule=%s numbers=%d stones=%d status=%s win=%s-%s prompt=%d thinking=%d hint=%s last=%s hover=%s kb=%s "
               "played=%d won=%d drawn=%d lost=%d depth=%d asking=%d failed=%d\n",
            a->g.side == GM_BLACK ? 'b' : 'w', a->human < 0 ? '-' : a->human == GM_BLACK ? 'b' : 'w', a->level, a->g.rule == GM_EXACT ? "exact" : "free",
            a->st.numbers, a->g.n, WIN[a->g.winner], wf, wt, (int)a->prompt, thinking(a), hint, last, hov, kb, a->st.played, a->st.won,
            a->st.drawn, a->st.lost, a->tk.depth, a->cc != NULL, a->cc_failed);
    if (a->comment[0])
        fprintf(f, "comment %s\n", a->comment);
    struct lay L;
    layout(a, &L);
    fprintf(f, "lay cs=%d bx=%d by=%d panel=%d\n", L.cs, L.bx, L.by, L.panel);
    for (int y = GM_N - 1; y >= 0; y--) {
        char row[GM_N + 1];
        for (int x = 0; x < GM_N; x++)
            row[x] = ".bw"[a->g.b[gm_at(x, y)]];
        row[GM_N] = 0;
        fprintf(f, "row %d %s\n", y + 1, row);
    }
    for (int i = 0; i < a->g.n; i++) {
        char nm[4];
        gm_name(a->g.moves[i], nm);
        fprintf(f, "move %d %s\n", i + 1, nm);
    }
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
    static const char *const names[B_COUNT] = { N_("New"), N_("Undo"), N_("Hint"), N_("Numbers"), N_("Level"), N_("Help") };
    for (int i = 0; i < R.n; i++)
        if (ys[i] >= 0)
            fprintf(f, "btn %s x=%d y=%d w=%d h=%d idle=%d\n", names[i], R.x + (WLRAIL_W - WLRAIL_D) / 2, ys[i], WLRAIL_D, WLRAIL_D, R.it[i].idle);
    if (a->msg[0])
        fprintf(f, "msg %s\n", a->msg);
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
    wlrail_paint(w, &R, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- input ---- */

static void step_level(struct app *a) { set_level(a, a->level >= (aiconf_ready() ? LEVEL_CLAUDE : gmai_level_count()) ? 0 : a->level + 1); }

static void toggle_numbers(struct app *a)
{
    a->st.numbers = !a->st.numbers;
    stats_save(&a->st);
    a->win.redraw = true;
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NEW:
        a->prompt = P_NEW;
        a->pc_hover = a->pc_down = -1;
        break;
    case B_UNDO: undo(a); break;
    case B_HINT: ask_hint(a); break;
    case B_NUMBERS: toggle_numbers(a); break;
    case B_LEVEL:
        if (!level_menu(a))
            step_level(a);
        break;
    case B_HELP:
        a->prompt = P_HELP;
        a->pc_hover = a->pc_down = -1;
        break;
    default: break;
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
        int t = LM_CLAMP(m.top + (lm_fixed_to_double(args[2].f) > 0 ? 3 : -3), 0, maxtop);
        a->mtop = t >= maxtop ? -1 : t;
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
        break;
    case LM_WL_POINTER_EVT_LEAVE:
        a->has_pointer = false;
        a->hover = a->hpoint = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        a->has_pointer = true;
        break;
    default: break;
    }
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail R;
    rails(a, &R);
    struct lay L;
    layout(a, &L);
    if (list_pointer(a, op, args, &L)) {
        w->redraw = true;
        return;
    }
    if (op == LM_WL_POINTER_EVT_MOTION || op == LM_WL_POINTER_EVT_ENTER) {
        a->hover = wlrail_at(&R, a->px, a->py);
        int hp = point_at(&L, a->px, a->py);
        if (hp != a->hpoint) {
            a->hpoint = hp;
            w->redraw = true;
        }
        w->redraw = true;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u, state = args[3].u;
    if (state != 1) {
        wlrail_release(&a->ran);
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
    if (button == 272) {
        a->kb = -1;
        put_at(a, point_at(&L, a->px, a->py));
    } else if (button == 273) {
        a->hint = -1;
    }
    w->redraw = true;
}

static void move_kb(struct app *a, int dx, int dy)
{
    if (a->kb < 0) {
        a->kb = a->g.n ? a->g.moves[a->g.n - 1] : gm_at(GM_N / 2, GM_N / 2);
        return;
    }
    int x = LM_CLAMP(gm_x(a->kb) + dx, 0, GM_N - 1), y = LM_CLAMP(gm_y(a->kb) + dy, 0, GM_N - 1);
    a->kb = gm_at(x, y);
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
                card_accept(a, 1);
            else if (c == 'b')
                card_accept(a, 2);
            else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
                card_accept(a, a->human == GM_WHITE ? 1 : 2);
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
    if (ks == LM_KS_F1) { press_button(a, B_HELP); return; }
    if (c == 'n') { press_button(a, B_NEW); return; }
    if (c == 'u' || ks == LM_KS_BackSpace) { undo(a); return; }
    if (c == 'h') { ask_hint(a); return; }
    if (c == 'm') { toggle_numbers(a); return; }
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
        if (c - '0' <= gmai_level_count())
            set_level(a, c - '0');
        return;
    }
    if (ks == LM_KS_Left) { move_kb(a, -1, 0); return; }
    if (ks == LM_KS_Right) { move_kb(a, 1, 0); return; }
    if (ks == LM_KS_Up) { move_kb(a, 0, 1); return; }
    if (ks == LM_KS_Down) { move_kb(a, 0, -1); return; }
    if (ks == LM_KS_Escape) {
        a->hint = -1;
        a->kb = -1;
        return;
    }
    if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter || c == ' ') && a->kb >= 0)
        put_at(a, a->kb);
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

/* ---- the stones on the wood, to look at ---- */

static int write_sheet(const char *path, int size)
{
    size = LM_CLAMP(size, 16, 400);
    int W = 2 * size, H = size;
    uint8_t *img = malloc((size_t)W * (size_t)H * 3);
    if (!img)
        return 1;
    for (int k = 0; k < 2; k++) {
        uint32_t *px = stone_picture(k + 1, size);
        for (int y = 0; y < size; y++)
            for (int x = 0; x < size; x++) {
                uint32_t p = px ? px[y * size + x] : 0;
                float al = (p >> 24) / 255.0f;
                uint8_t *o = img + ((size_t)y * (size_t)W + (size_t)(k * size + x)) * 3;
                for (int ch = 0; ch < 3; ch++) {
                    int sh = 16 - 8 * ch;
                    o[ch] = (uint8_t)lroundf(((p >> sh) & 255) * al + ((WOOD >> sh) & 255) * (1 - al));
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
    static struct app a;
    a.win.bw = 1000;
    a.win.bh = 700;
    struct lay L;
    layout(&a, &L);
    for (int p = 0; p < GM_CELLS; p++) {
        int x, y;
        point_xy(&L, p, &x, &y);
        ST(point_at(&L, x, y) == p && point_at(&L, x + L.cs * 0.4, y - L.cs * 0.4) == p, "point %d does not go round", p);
    }
    int x, y;
    point_xy(&L, gm_parse("a1"), &x, &y);
    int x2, y2;
    point_xy(&L, gm_parse("o15"), &x2, &y2);
    ST(x < x2 && y > y2, "a1 is bottom left, o15 top right");
    ST(point_at(&L, L.bx - L.cs, L.by) < 0, "off the board");
    uint32_t *b = stone_picture(GM_BLACK, 48), *w = stone_picture(GM_WHITE, 48);
    int body = 0;
    for (int i = 0; i < 48 * 48; i++)
        body += (b[i] >> 24) > 200;
    ST(body > 1100 && body < 1800, "a stone of %d pixels", body);
    ST((b[0] >> 24) == 0 && ((w[24 * 48 + 24] >> 8) & 255) > ((b[24 * 48 + 24] >> 8) & 255) + 120, "see-through corners, white is lighter");
    free(b);
    free(w);
    /* the computer plays through the window's thread */
    gm_init(&a.g, GM_FREESTYLE);
    a.ai = gmai_new();
    a.level = 1;
    a.human = GM_WHITE;
    a.delay_ms = 0;
    a.hint = a.kb = -1;
    for (int i = 0; i < 6 && !over(&a); i++) {
        if (engine_to_move(&a)) {
            think_start(&a, 0);
            while (a.tk.started) {
                usleep(2000);
                think_collect(&a, now_ms());
            }
        } else {
            int p = 0;
            while (a.g.b[p])
                p++;
            play(&a, p);
        }
    }
    ST(a.g.n == 6 && a.g.b[gm_parse("h8")] == GM_BLACK, "six stones through the thread, the first in the middle (%d)", a.g.n);
    /* the request to Claude and its answer */
    gm_init(&a.g, GM_FREESTYLE);
    static char names[GM_CELLS][4], user[4096], req[16384];
    static const char *list[GM_CELLS];
    ST(claude_moves(&a.g, names) == 9, "the first move: the nine points in the middle");
    static const char *const game[] = { "h8", "a1", "i8", "a2", "j8", "a3", "k8" };
    for (int i = 0; i < 7; i++)
        gm_play(&a.g, gm_parse(game[i]));
    int n = claude_moves(&a.g, names);
    for (int i = 0; i < n; i++)
        list[i] = names[i];
    claude_text(&a.g, user, sizeof(user));
    ST(strstr(user, "opponent would make five next: g8 l8"), "the fives to stop: %s", user);
    ST(askclaude_move_body("claude-sonnet-5-5", SYSTEM_PROMPT, user, list, n, req, sizeof(req)) && strstr(req, "\"g8\""), "the request");
    char comment[ASKCLAUDE_COMMENT + 1], err[160];
    int i = askclaude_move_read("{\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"{\\\"move\\\":\\\"g8\\\",\\\"comment\\\":\\\"No five\\\"}\"}]}",
                                list, n, comment, sizeof(comment), err, sizeof(err));
    ST(i >= 0 && !strcmp(list[i], "g8") && !strcmp(comment, "No five"), "the answer");
    ST(askclaude_move_read("{\"content\":[{\"type\":\"text\",\"text\":\"{\\\"move\\\":\\\"h8\\\",\\\"comment\\\":\\\"\\\"}\"}]}", list, n, comment, sizeof(comment),
                           err, sizeof(err)) < 0, "a taken point");
    gmai_free(a.ai);
    if (!bad)
        printf("mellagui-gomoku selftest ok\n");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    int level = -1, win_w = 1000, win_h = 720, delay = 300, side_arg = -1, rule = -1;
    const char *moves = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && i + 1 < argc) {
            const char *path = argv[++i];
            return write_sheet(path, i + 1 < argc ? atoi(argv[++i]) : 120);
        }
        if (!strcmp(argv[i], "--level") && i + 1 < argc) {
            const char *v = argv[++i];
            level = !strcmp(v, "ai") ? LEVEL_CLAUDE : atoi(v);
            if (level < 0 || level > LEVEL_CLAUDE) {
                fprintf(stderr, "mellagui-gomoku: --level wants 0 (two players) to %d, or ai (Claude)\n", gmai_level_count());
                return 2;
            }
        } else if (!strcmp(argv[i], "--black")) {
            side_arg = GM_BLACK;
        } else if (!strcmp(argv[i], "--white")) {
            side_arg = GM_WHITE;
        } else if (!strcmp(argv[i], "--rule") && i + 1 < argc) {
            const char *v = argv[++i];
            rule = !strcmp(v, "exact") ? GM_EXACT : !strcmp(v, "free") ? GM_FREESTYLE : -2;
            if (rule == -2) {
                fprintf(stderr, "mellagui-gomoku: --rule free|exact\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--moves") && i + 1 < argc) {
            moves = argv[++i];
        } else if (!strcmp(argv[i], "--delay") && i + 1 < argc) {
            delay = atoi(argv[++i]);                    /* (LM_CLAMP reads its argument more than once) */
            delay = LM_CLAMP(delay, 0, 5000);
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 300 || win_h < 300) {
                fprintf(stderr, "mellagui-gomoku: --size wants a size like 1000x720\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: mellagui-gomoku [--level 0..%d|ai] [--black|--white] [--rule free|exact] [--moves \"h8 i9 ...\"] [--size WxH] [--delay MS] | "
                            "--selftest | --sheet FILE.ppm [SIZE]\n", gmai_level_count());
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_GOMOKU_DUMP");
    static struct app a;
    stats_load(&a.st);
    if (level >= 0)
        a.st.level = level;
    if (rule >= 0)
        a.st.rule = rule;
    a.level = a.st.level;
    a.delay_ms = delay;
    a.hover = a.hpoint = -1;
    a.kb = a.hint = -1;
    a.pc_hover = a.pc_down = -1;
    a.msb_grab = -1;
    a.mtop = -1;
    a.ai = gmai_new();
    if (!a.ai)
        return 1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event,
                                          .close = close_event };
    if (wlwin_connect(&a.win, "mellagui-gomoku", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Gomoku"), "mellagui.gomoku", win_w, win_h, 480, 420) < 0)
        return 1;
    new_game(&a, side_arg >= 0 ? side_arg : a.st.human, moves);
    if (a.level == LEVEL_CLAUDE && engine_to_move(&a)) {    /* a request costs money: opening the window does not make one by itself */
        a.cc_failed = true;
        say(&a, "It is Claude's move: press R to ask for it");
    }
    int shown_depth = -1;
    while (a.win.running) {
        struct wlrail R;
        rails(&a, &R);
        int timeout = wlrail_loop(&a.win, &a.ran, &R, a.hover, -1);
        if (engine_to_move(&a) && !a.tk.started && a.prompt == P_NONE)
            think_start(&a, 0);
        if (a.tk.started && (timeout < 0 || timeout > 25))
            timeout = 25;
        if (a.cc && (timeout < 0 || timeout > 100))
            timeout = 100;
        if (a.msg[0] && (timeout < 0 || timeout > 500))
            timeout = 500;
        if (!wlwin_step(&a.win, timeout))
            break;
        int64_t now = now_ms();
        think_collect(&a, now);
        struct lay lay;
        layout(&a, &lay);
        claude_collect(&a, &lay);
        if (a.tk.started) {
            int d = __atomic_load_n(&a.tk.depth, __ATOMIC_RELAXED);
            if (d != shown_depth) {
                shown_depth = d;
                a.win.redraw = true;
            }
        }
        if (a.hint >= 0 && now - a.hint_ms > HINT_SHOW_MS) {
            a.hint = -1;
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
    gmai_free(a.ai);
    wlwin_destroy(&a.win);
    return 0;
}
