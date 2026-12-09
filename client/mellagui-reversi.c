/*
 * mellagui-reversi - Reversi for MellaGUI, against the computer, Claude or a person at the same screen.
 *
 *   mellagui-reversi [--level 0..5|ai] [--play black|white] [--size WxH] [--delay MS]
 *   mellagui-reversi --selftest                   the rules, the computer and the request to Claude, without a display
 *
 * Put a disc so that a line of the other colour is caught between it and one of yours: the caught discs turn over. Who has no such move passes;
 * who has more discs at the end wins. Level 0 = two players, 1 .. 5 the computer (reversi.c), ai = Claude (Settings > Assistant; every move is a
 * billed request over the network, askclaude.c; a failed one is never asked again by itself: R). Keys: N new game, L the list of opponents, U /
 * Ctrl+Z takes your move back, H shows a good move, M marks where you may play, arrows and Enter, F1 help, Ctrl+Q.
 * Settings and results: $XDG_CONFIG_HOME/mellagui/reversi.conf; a game that is not finished: reversi.save beside it.
 * $MELLAGUI_REVERSI_DUMP=FILE writes the state after every paint for the tests.
 */
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "askclaude.h"
#include "cardart.h"
#include "font.h"
#include "json.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "reversi.h"
#include "srvai.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"

#define LEVEL_CLAUDE (RV_LEVELS + 1)
#define COMMENT_MAX 200
#define STAT_H 24
#define PANEL_W 220
#define FLIP_MS 600                                         /* one disc turning over */
#define WAVE_MS 90                                          /* the discs farther from the new one start later */

/* ================================================================ what Claude is asked, and what it said ================================================== */

static const char SYSTEM_PROMPT[] =
    "You are playing a game of Reversi (Othello) against a person, in a small desktop program. Choose the strongest move you can from the list of "
    "legal moves: think about corners, the squares next to empty corners, how many moves each side will have afterwards, and which discs can never be "
    "turned back. With the move, write a comment to your opponent: one short, friendly sentence in English (at most 120 characters) about the "
    "position or your idea. Plain text, no emoji.";

static void app_text(char *out, size_t n, size_t *k, const char *fmt, ...)
{
    if (*k >= n)
        return;
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(out + *k, n - *k, fmt, ap);
    va_end(ap);
    *k += r > 0 ? (size_t)r : 0;
}

/* the request's JSON for the side to move; false without a legal move or room */
static bool claude_body(const char *model, const struct rv_pos *p, const uint8_t *moves, int nmoves, char *out, size_t n)
{
    uint64_t legal = rv_moves(p);
    if (!legal)
        return false;
    char user[2048], quser[4096], qsys[1024], qmodel[128], name[3];
    size_t u = 0;
    app_text(user, sizeof(user), &u, "You play %s (%c). It is your move.\nBoard (X = Black, O = White; row 1 is at the top):\n  a b c d e f g h\n",
             p->side == RV_BLACK ? "Black" : "White", p->side == RV_BLACK ? 'X' : 'O');
    for (int r = 0; r < 8; r++) {
        app_text(user, sizeof(user), &u, "%d", r + 1);
        for (int f = 0; f < 8; f++) {
            uint64_t b = 1ull << (r * 8 + f);
            app_text(user, sizeof(user), &u, " %c", p->disc[RV_BLACK] & b ? 'X' : p->disc[RV_WHITE] & b ? 'O' : '.');
        }
        app_text(user, sizeof(user), &u, "\n");
    }
    app_text(user, sizeof(user), &u, "Discs: Black %d, White %d.\nMoves of the game so far (Black began):", rv_count(p, RV_BLACK), rv_count(p, RV_WHITE));
    for (int i = 0; i < nmoves; i++) {
        rv_name(moves[i], name);
        app_text(user, sizeof(user), &u, " %s", name);
    }
    app_text(user, sizeof(user), &u, "%s\nYour legal moves (with the number of discs each turns over):", nmoves ? "" : " none yet");
    for (uint64_t m = legal; m; m &= m - 1) {
        int sq = __builtin_ctzll(m);
        rv_name(sq, name);
        app_text(user, sizeof(user), &u, " %s (%d)", name, __builtin_popcountll(rv_flips(p, sq)));
    }
    app_text(user, sizeof(user), &u, "\n");
    json_quote(user, quser, sizeof(quser));
    json_quote(SYSTEM_PROMPT, qsys, sizeof(qsys));
    json_quote(model, qmodel, sizeof(qmodel));
    size_t k = 0;
    app_text(out, n, &k, "{\"model\":%s,\"max_tokens\":16000,%s", qmodel, askclaude_takes_fallbacks(model) ? "\"fallbacks\":\"default\"," : "");
    app_text(out, n, &k, "\"output_config\":{\"effort\":\"medium\",\"format\":{\"type\":\"json_schema\",\"schema\":{\"type\":\"object\",\"properties\":{"
                         "\"move\":{\"type\":\"string\",\"enum\":[");
    for (uint64_t m = legal; m; m &= m - 1) {
        rv_name(__builtin_ctzll(m), name);
        app_text(out, n, &k, "%s\"%s\"", m == legal ? "" : ",", name);
    }
    app_text(out, n, &k, "]},\"comment\":{\"type\":\"string\"}},\"required\":[\"move\",\"comment\"],\"additionalProperties\":false}}},"
                         "\"system\":%s,\"messages\":[{\"role\":\"user\",\"content\":%s}]}", qsys, quser);
    return k < n;
}

/* one line of text to show: no control characters, cut between two characters */
static void one_line(const char *in, char *out, size_t n)
{
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c < 32 || c == 127)
            c = ' ';
        if (c == ' ' && (k == 0 || out[k - 1] == ' '))
            continue;
        out[k++] = (char)c;
    }
    if (*in) {
        while (k > 0 && ((unsigned char)out[k - 1] & 0xC0) == 0x80)
            k--;
        if (k > 0 && ((unsigned char)out[k - 1] & 0x80))
            k--;
    }
    out[k] = 0;
}

/* reads what curl printed: the square of a legal move of `p` and the comment, else -1 and a short reason */
static int claude_read(const char *out, const struct rv_pos *p, char *comment, size_t cn, char *err, size_t en)
{
    comment[0] = 0;
    struct json *j = json_parse(out);
    const char *stop = j ? json_str(j, "stop_reason", "") : "";
    const char *why = !strcmp(stop, "refusal") ? "Claude declined to answer." : !strcmp(stop, "max_tokens") ? "The answer was cut off." : NULL;
    if (why)
        snprintf(err, en, "%s", why);
    json_free(j);
    if (why)
        return -1;
    char text[SRV_AI_ANSWER_MAX];
    if (!srv_ai_answer(out, text, sizeof(text), err, en))
        return -1;
    struct json *a = json_parse(text);
    int sq = rv_from_name(a ? json_str(a, "move", "") : "");
    if (!rv_flips(p, sq))
        sq = -1;
    if (sq >= 0)
        one_line(json_str(a, "comment", ""), comment, cn);
    json_free(a);
    if (sq < 0)
        snprintf(err, en, "%s", "The answer held no legal move.");
    return sq;
}

/* ================================================================ the window ================================================================ */

enum prompt { P_NONE, P_NEW, P_OVER, P_HELP };
enum { B_NEW, B_LEVEL, B_UNDO, B_HINT, B_MOVES, B_HELP, B_COUNT };

struct stats {
    int won, drawn, lost;
    int level, human, marks;
};

struct app {
    struct wlwin win;
    struct rv_pos pos;
    uint8_t moves[64];                                      /* the squares played: the game is its moves */
    int n;
    int level, human;                                       /* the opponent, and the person's colour (against the computer) */
    bool counted;                                           /* the result is in the statistics */
    int cursor;                                             /* the keyboard's square */
    bool kb;
    int over_sq;                                            /* the square under the pointer, -1 */
    double px, py;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    /* the turning discs */
    uint64_t turning;
    int turn_from;                                          /* the square played */
    int64_t turn_t0, turn_end, frame_ms;
    int64_t move_at;                                        /* when the computer may move (0 = not waiting) */
    int delay_ms;
    int hint_sq;
    int64_t hint_until;
    struct askclaude *cc;
    int64_t cc_t0;
    int cc_secs;
    bool cc_failed;
    char comment[COMMENT_MAX];
    char msg[200];
    int64_t msg_ms;
    struct stats st;
    uint32_t *disc[2], *flip;
    int dsize;
    uint32_t settings;
    int bx, by, cell;                                       /* the board as it was painted */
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

static const char *colour_name(int c) { return c == RV_BLACK ? "Black" : "White"; }

static const char *opponent(int level) { return level == 0 ? "Two players" : level == LEVEL_CLAUDE ? "Claude" : rv_level_name(level); }

static bool human_turn(const struct app *a) { return !rv_over(&a->pos) && (a->level == 0 || a->pos.side == a->human); }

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

static void stats_load(struct stats *s)
{
    *s = (struct stats){ .level = 2, .human = RV_BLACK, .marks = 1 };
    char path[PATH_MAX], line[128];
    conf_path(path, sizeof(path), "reversi.conf");
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        int v;
        if (sscanf(line, "won = %d", &v) == 1) s->won = v;
        else if (sscanf(line, "drawn = %d", &v) == 1) s->drawn = v;
        else if (sscanf(line, "lost = %d", &v) == 1) s->lost = v;
        else if (sscanf(line, "level = %d", &v) == 1) s->level = LM_CLAMP(v, 0, LEVEL_CLAUDE);
        else if (sscanf(line, "human = %d", &v) == 1) s->human = v == 1;
        else if (sscanf(line, "marks = %d", &v) == 1) s->marks = v != 0;
    }
    fclose(f);
}

static void stats_save(const struct stats *s)
{
    FILE *f = conf_write("reversi.conf");
    if (!f)
        return;
    fprintf(f, "won = %d\ndrawn = %d\nlost = %d\nlevel = %d\nhuman = %d\nmarks = %d\n", s->won, s->drawn, s->lost, s->level, s->human, s->marks);
    fclose(f);
}

/* the unfinished game: "reversi 1", the person's colour, the moves; gone when the game ends or a new one begins */
static void save_game(const struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path), "reversi.save");
    if (!a->n || rv_over(&a->pos)) {
        unlink(path);
        return;
    }
    FILE *f = conf_write("reversi.save");
    if (!f)
        return;
    fprintf(f, "reversi 1\n%d ", a->human);
    for (int i = 0; i < a->n; i++) {
        char s[3];
        rv_name(a->moves[i], s);
        fputs(s, f);
    }
    fputc('\n', f);
    fclose(f);
}

static void replay(struct app *a)
{
    rv_start(&a->pos);
    for (int i = 0; i < a->n; i++)
        rv_play(&a->pos, a->moves[i]);
}

static bool load_game(struct app *a)
{
    char path[PATH_MAX], line[64], s[160] = "";
    conf_path(path, sizeof(path), "reversi.save");
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    int human = 0;
    bool ok = fgets(line, sizeof(line), f) && !strcmp(line, "reversi 1\n") && fscanf(f, "%d %128s", &human, s) == 2;
    fclose(f);
    if (!ok || strlen(s) % 2)
        return false;
    struct rv_pos p;
    rv_start(&p);
    uint8_t moves[64];
    int n = 0;
    for (const char *c = s; *c; c += 2) {
        char name[3] = { c[0], c[1], 0 };
        int sq = rv_from_name(name);
        if (n >= 60 || sq < 0 || !rv_play(&p, sq))
            return false;
        moves[n++] = (uint8_t)sq;
    }
    if (!n || rv_over(&p))
        return false;
    memcpy(a->moves, moves, sizeof(moves));
    a->n = n;
    a->pos = p;
    a->human = human == 1;
    return true;
}

/* ---- the game ---- */

static void claude_stop(struct app *a)
{
    askclaude_free(a->cc);
    a->cc = NULL;
    a->cc_failed = false;
}

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

/* the computer's turn begins: after the discs have turned and a moment more */
static void schedule(struct app *a)
{
    a->move_at = 0;
    if (!rv_over(&a->pos) && !human_turn(a))
        a->move_at = LM_MAX(now_ms(), a->turn_end) + a->delay_ms;
}

static void finished(struct app *a)
{
    int black = rv_count(&a->pos, RV_BLACK), white = rv_count(&a->pos, RV_WHITE);
    if (a->level && !a->counted) {
        a->counted = true;
        int mine = a->human == RV_BLACK ? black : white, theirs = black + white - mine;
        if (mine > theirs)
            a->st.won++;
        else if (mine < theirs)
            a->st.lost++;
        else
            a->st.drawn++;
        stats_save(&a->st);
    }
    sound(a, "win");
}

static void play(struct app *a, int sq)
{
    int side = a->pos.side;
    uint64_t flips = rv_flips(&a->pos, sq);
    if (!flips || a->n >= 60)
        return;
    rv_play(&a->pos, sq);
    a->moves[a->n++] = (uint8_t)sq;
    a->hint_until = 0;
    a->msg[0] = 0;
    a->turning = lm_metrics.animation_ms > 0 ? flips : 0;
    a->turn_from = sq;
    a->turn_t0 = now_ms();
    a->turn_end = a->turn_t0;
    for (uint64_t m = a->turning; m; m &= m - 1) {
        int s = __builtin_ctzll(m), d = LM_MAX(abs(s % 8 - sq % 8), abs(s / 8 - sq / 8));
        a->turn_end = LM_MAX(a->turn_end, a->turn_t0 + (d - 1) * WAVE_MS + FLIP_MS);
    }
    sound(a, "place");
    if (rv_over(&a->pos))
        finished(a);
    else if (a->pos.side == side)
        say(a, "%s has no move and passes", colour_name(!side));
    save_game(a);
    schedule(a);
    a->win.redraw = true;
}

static void new_game(struct app *a, int human)
{
    claude_stop(a);
    a->human = human;
    a->st.human = human;
    stats_save(&a->st);
    a->n = 0;
    rv_start(&a->pos);
    a->turning = 0;
    a->turn_end = 0;
    a->counted = false;
    a->hint_until = 0;
    a->comment[0] = a->msg[0] = 0;
    a->prompt = P_NONE;
    save_game(a);
    schedule(a);
    a->win.redraw = true;
}

/* back to the position before the person's last move (against the computer: its answers go with it) */
static void do_undo(struct app *a)
{
    struct rv_pos p;
    rv_start(&p);
    int last = -1;
    for (int i = 0; i < a->n; i++) {                        /* who played move i */
        if (a->level == 0 || p.side == a->human)
            last = i;
        rv_play(&p, a->moves[i]);
    }
    if (last < 0) {
        say(a, "Nothing to take back");
        return;
    }
    claude_stop(a);
    a->n = last;
    replay(a);
    a->turning = 0;
    a->turn_end = 0;
    a->prompt = P_NONE;
    a->hint_until = 0;
    a->comment[0] = a->msg[0] = 0;
    save_game(a);
    schedule(a);
    sound(a, "draw");
    a->win.redraw = true;
}

static void do_hint(struct app *a)
{
    if (!human_turn(a))
        return;
    a->hint_sq = rv_best(&a->pos, RV_LEVELS, 1);
    a->hint_until = now_ms() + 3000;
    a->win.redraw = true;
}

static void set_level(struct app *a, int level)
{
    if (level < 0 || level > LEVEL_CLAUDE)
        return;
    if (level == LEVEL_CLAUDE && !aiconf_ready()) {
        say(a, "To play against Claude, switch the assistant on and give a key in Settings > Assistant");
        return;
    }
    claude_stop(a);
    a->level = a->st.level = level;
    a->comment[0] = 0;
    stats_save(&a->st);
    schedule(a);
    say(a, level ? "Opponent: %s" : "Two players", opponent(level));
}

static void claude_failed(struct app *a, const char *why)
{
    a->cc_failed = true;                                    /* never again by itself: every try costs money */
    say(a, "%s  (R asks again)", why);
}

static void computer_move(struct app *a)
{
    a->move_at = 0;
    if (a->level != LEVEL_CLAUDE) {
        play(a, rv_best(&a->pos, a->level, (uint32_t)now_ms() ^ (uint32_t)getpid()));
        return;
    }
    char model[96], body[12288], err[160] = "Cannot ask Claude.";
    askclaude_model(model, sizeof(model));
    a->cc = claude_body(model, &a->pos, a->moves, a->n, body, sizeof(body)) ? askclaude_start(body, model, 180, err, sizeof(err)) : NULL;
    a->cc_t0 = now_ms();
    a->cc_secs = 0;
    a->cc_failed = false;
    a->comment[0] = 0;
    if (!a->cc)
        claude_failed(a, err);
    a->win.redraw = true;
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
    char comment[COMMENT_MAX], err[160] = "";
    int sq = claude_read(out, &a->pos, comment, sizeof(comment), err, sizeof(err));
    askclaude_free(a->cc);
    a->cc = NULL;
    if (sq < 0) {
        claude_failed(a, err);
        return;
    }
    snprintf(a->comment, sizeof(a->comment), "%s", comment);
    play(a, sq);
}

/* ---- painting ---- */

/* a disc: a lens with a rim and a light at the top left, straight ARGB */
static uint32_t *disc_picture(int size, int colour)
{
    uint32_t *img = malloc((size_t)size * (size_t)size * 4);
    if (!img)
        return NULL;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            float x = ((float)i + 0.5f) / (float)size - 0.5f, y = ((float)j + 0.5f) / (float)size - 0.5f, aa = 1.0f / (float)size;
            struct ca_px p = { 0, 0, 0, 0 };
            ca_lay(&p, ca_circle(x, y, 0.025f, 0.045f, 0.44f), aa * 3, 0x000000u, 0.35f);             /* its shadow on the cloth */
            float d = ca_circle(x, y, 0, 0, 0.44f);
            ca_lay(&p, d, aa, colour == RV_BLACK ? 0x08090cu : 0x9a9789u, 1);
            ca_lay(&p, d + 0.035f, aa, colour == RV_BLACK ? 0x23262eu : 0xeeebdfu, 1);
            float light = ca_clamp(1.0f - hypotf(x + 0.14f, y + 0.16f) / 0.34f, 0, 1);
            if (d + 0.04f < 0)
                ca_over(&p, light, colour == RV_BLACK ? 0x6a7080u : 0xffffffu, 0.9f);
            uint32_t al = (uint32_t)(ca_clamp(p.a, 0, 1) * 255 + 0.5f);
            img[j * size + i] = al ? al << 24 | (uint32_t)ca_clamp(p.r / p.a, 0, 255) << 16 | (uint32_t)ca_clamp(p.g / p.a, 0, 255) << 8 |
                                     (uint32_t)ca_clamp(p.b / p.a, 0, 255) : 0;
        }
    }
    return img;
}

static void pictures(struct app *a, int cell)
{
    int size = cell * wlwin_scale(&a->win);
    if (size == a->dsize)
        return;
    free(a->disc[0]);
    free(a->disc[1]);
    free(a->flip);
    a->disc[0] = disc_picture(size, RV_BLACK);
    a->disc[1] = disc_picture(size, RV_WHITE);
    a->flip = malloc((size_t)size * (size_t)size * 4);
    a->dsize = size;
}

/* a disc whose width is `w` (0 .. 1) of a whole one: one turning over */
static void paint_disc(struct app *a, int x, int y, int cell, int colour, double w)
{
    int s = a->dsize, sc = wlwin_scale(&a->win);
    if (!a->disc[colour] || !a->flip)
        return;
    if (w >= 0.999) {
        wlwin_blit_px_over(&a->win, x, y, a->disc[colour], s, s, s);
        return;
    }
    int dw = LM_MAX(2, (int)(s * w));
    for (int j = 0; j < s; j++)
        for (int i = 0; i < dw; i++)
            a->flip[j * dw + i] = a->disc[colour][j * s + i * s / dw];
    wlwin_blit_px_over(&a->win, x + (cell - dw / sc) / 2, y, a->flip, dw, s, dw);
}

static void ring(struct wlwin *w, int cx, int cy, int r, int thick, uint32_t rgb)
{
    for (int dy = -r; dy <= r; dy++) {
        int out = (int)sqrt((double)(r * r - dy * dy)), in = (int)sqrt((double)LM_MAX((r - thick) * (r - thick) - dy * dy, 0));
        if (abs(dy) >= r - thick)
            wlwin_fill(w, cx - out, cy + dy, 2 * out + 1, 1, rgb);
        else {
            wlwin_fill(w, cx - out, cy + dy, out - in, 1, rgb);
            wlwin_fill(w, cx + in, cy + dy, out - in, 1, rgb);
        }
    }
}

static void geometry(struct app *a)
{
    int aw = a->win.bw - WLRAIL_W - PANEL_W - 24, ah = a->win.bh - STAT_H - 24;
    int cell = LM_CLAMP(LM_MIN((aw - 20) / 8, (ah - 28) / 8), 28, 96);           /* 28: the frame above and below */
    a->cell = cell;
    a->bx = WLRAIL_W + 12 + 18 + LM_MAX(0, (aw - 20 - 8 * cell) / 2);
    a->by = 12 + 18 + LM_MAX(0, (ah - 20 - 8 * cell) / 2);
}

static void paint_board(struct app *a)
{
    struct wlwin *w = &a->win;
    geometry(a);
    int c = a->cell, bx = a->bx, by = a->by;
    pictures(a, c);
    wlwin_round_fill(w, bx - 20, by - 20, 8 * c + 40, 8 * c + 40, 12, 0x3d2c1eu);        /* a wooden frame, a green cloth */
    wlwin_fill(w, bx - 2, by - 2, 8 * c + 4, 8 * c + 4, 0x0e3b22u);
    for (int i = 0; i < 8; i++) {
        char s[2] = { (char)('a' + i), 0 }, d[2] = { (char)('1' + i), 0 };
        wlwin_text(w, bx + i * c + c / 2 - 3, by + 8 * c + 3, s, 1, 0xd8c7a8u, 0);
        wlwin_text(w, bx - 14, by + i * c + c / 2 - LM_FONT_H / 2, d, 1, 0xd8c7a8u, 0);
    }
    int64_t now = now_ms();
    uint64_t legal = human_turn(a) && now >= a->turn_end ? rv_moves(&a->pos) : 0;
    for (int sq = 0; sq < 64; sq++) {
        int x = bx + sq % 8 * c, y = by + sq / 8 * c;
        uint64_t bit = 1ull << sq;
        bool hot = sq == a->over_sq && (legal & bit);
        wlwin_fill(w, x + 1, y + 1, c - 2, c - 2, hot ? 0x2f9a5cu : 0x1f7a46u);
        int colour = a->pos.disc[RV_BLACK] & bit ? RV_BLACK : a->pos.disc[RV_WHITE] & bit ? RV_WHITE : -1;
        if (colour >= 0) {
            double width = 1;
            if (a->turning & bit) {
                int d = LM_MAX(abs(sq % 8 - a->turn_from % 8), abs(sq / 8 - a->turn_from / 8));
                double t = (double)(now - a->turn_t0 - (d - 1) * WAVE_MS) / FLIP_MS;
                if (t < 0.5)
                    colour = !colour;                       /* still shows what it was */
                if (t > 0 && t < 1)
                    width = fabs(cos(t * 3.14159265));
            }
            paint_disc(a, x, y, c, colour, width);
            if (a->n && sq == a->moves[a->n - 1])
                wlwin_round_fill(w, x + c / 2 - 3, y + c / 2 - 3, 7, 7, 4, 0xe03131u);
        } else if ((legal & bit) && a->st.marks) {
            wlwin_round_fill(w, x + c / 2 - c / 10, y + c / 2 - c / 10, c / 5, c / 5, c / 10, 0x8fd9a8u);
        }
        if (a->hint_until > now && sq == a->hint_sq)
            ring(w, x + c / 2, y + c / 2, c / 2 - 4, 4, 0xffd43bu);
        if (a->kb && sq == a->cursor) {
            wlwin_fill(w, x, y, c, 3, 0xffffffu);
            wlwin_fill(w, x, y + c - 3, c, 3, 0xffffffu);
            wlwin_fill(w, x, y, 3, c, 0xffffffu);
            wlwin_fill(w, x + c - 3, y, 3, c, 0xffffffu);
        }
    }
}

/* text in lines no wider than `width`; returns the y after it */
static int wrap(struct wlwin *w, int x, int y, int width, const char *s, uint32_t rgb)
{
    char line[COMMENT_MAX + 8] = "";
    while (*s) {
        const char *e = s;
        while (*e && *e != ' ')
            e++;
        char tryl[COMMENT_MAX + 8];
        snprintf(tryl, sizeof(tryl), "%s%s%.*s", line, line[0] ? " " : "", (int)(e - s), s);
        if (line[0] && lm_font_text_width(tryl) > width) {
            wlwin_text(w, x, y, line, 1, rgb, width);
            y += LM_FONT_H + 3;
            snprintf(line, sizeof(line), "%.*s", (int)(e - s), s);
        } else {
            snprintf(line, sizeof(line), "%s", tryl);
        }
        s = *e ? e + 1 : e;
    }
    if (line[0]) {
        wlwin_text(w, x, y, line, 1, rgb, width);
        y += LM_FONT_H + 3;
    }
    return y;
}

static const char *status_text(const struct app *a, char *buf, size_t n)
{
    int black = rv_count(&a->pos, RV_BLACK), white = rv_count(&a->pos, RV_WHITE);
    if (rv_over(&a->pos)) {
        if (black == white)
            return "A draw";
        int winner = black > white ? RV_BLACK : RV_WHITE;
        if (a->level == 0)
            snprintf(buf, n, "%s wins", colour_name(winner));
        else
            snprintf(buf, n, "%s", winner == a->human ? "You win" : a->level == LEVEL_CLAUDE ? "Claude wins" : "The computer wins");
        return buf;
    }
    if (a->cc) {
        snprintf(buf, n, "Claude is thinking ... %d s", a->cc_secs);
        return buf;
    }
    if (a->level == 0) {
        snprintf(buf, n, "%s to move", colour_name(a->pos.side));
        return buf;
    }
    return human_turn(a) ? "Your move" : a->level == LEVEL_CLAUDE ? "Claude's move" : "The computer's move";
}

static void paint_panel(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = w->bw - PANEL_W - 4, y = 14, pw = PANEL_W - 10;
    char buf[96];
    for (int c = 0; c < 2; c++) {
        bool on = !rv_over(&a->pos) && a->pos.side == c;
        wlwin_round_fill(w, x, y, pw, 44, 10, on ? lm_theme.accent : lm_theme.bar);
        wlwin_round_fill(w, x + 8, y + 8, 28, 28, 14, c == RV_BLACK ? 0x14161cu : 0xf1eee2u);
        const char *who = a->level == 0 ? colour_name(c) : c == a->human ? "You" : a->level == LEVEL_CLAUDE ? "Claude" : "Computer";
        wlwin_text(w, x + 46, y + (44 - LM_FONT_H) / 2, who, 1, on ? lm_theme.on_colour : lm_theme.text, pw - 90);
        snprintf(buf, sizeof(buf), "%d", rv_count(&a->pos, c));
        wlwin_text(w, x + pw - 14 - 2 * lm_font_text_width(buf), y + 22 - LM_FONT_H, buf, 2, on ? lm_theme.on_colour : lm_theme.text_bright, 0);
        y += 52;
    }
    y = wrap(w, x + 4, y + 6, pw - 8, status_text(a, buf, sizeof(buf)), lm_theme.text_bright) + 6;
    snprintf(buf, sizeof(buf), "Opponent: %s", opponent(a->level));
    y = wrap(w, x + 4, y, pw - 8, buf, lm_theme.text_dim) + 4;
    if (a->level) {
        snprintf(buf, sizeof(buf), "Won %d  Drawn %d  Lost %d", a->st.won, a->st.drawn, a->st.lost);
        y = wrap(w, x + 4, y, pw - 8, buf, lm_theme.text_dim) + 4;
    }
    if (a->level == LEVEL_CLAUDE && a->comment[0])
        wrap(w, x + 4, y + 10, pw - 8, a->comment, 0xfff3bfu);
}

static void ic_new(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg) { wlrail_ic_new(w, cx, cy, c, bg); }

static void ic_level(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int k = 0; k < 3; k++)                             /* three steps */
        wlwin_fill(w, cx - 8 + k * 6, cy + 3 - k * 5, 4, 4 + k * 5, c);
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

static void ic_moves(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++)
            wlwin_round_fill(w, cx - 7 + i * 9, cy - 7 + j * 9, 5, 5, 3, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "New game  N", "Opponent  L", "Take your move back  U", "Show a good move  H", "Mark where you may play  M", "Help  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_new, ic_level, ic_undo, ic_hint, ic_moves, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_blue_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool idle = (i == B_UNDO && !a->n) || (i == B_HINT && !human_turn(a));
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                         .idle = idle, .lit = i == B_MOVES && a->st.marks, .gap = i == B_UNDO, .bottom = i == B_HELP };
    }
}

static const char *const HELP_LINES[] = {
    "Put a disc so that a line of the other colour is caught",
    "between it and one of yours: the caught discs turn over.",
    "A player with no such move passes. More discs at the",
    "end wins. Corners can never be taken back.",
    "L chooses the opponent (Claude needs the assistant in",
    "Settings; each of its moves is a billed request).",
    "U takes your move back, H shows a good move, M marks",
    "where you may play, N a new game.",
};

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    *nb = a->prompt == P_HELP ? 1 : a->prompt == P_NEW && a->level ? 3 : 2;
    c->w = LM_MIN(a->prompt == P_HELP ? 540 : 440, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 250 : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    char buf[96], line[160] = "";
    wlcard_frame(w, &c, c.w, c.h, a->prompt == P_NEW ? "New game" : a->prompt == P_OVER ? status_text(a, buf, sizeof(buf)) : "How to play",
                 lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    const char *labels[3] = { "Cancel", "New game", "" };
    uint32_t cols[3] = { lm_theme.btn_grey, lm_theme.btn_green, lm_theme.btn_blue };
    if (a->prompt == P_NEW) {
        snprintf(line, sizeof(line), "%s", a->level ? "Which colour do you play? Black begins." : "Begin a new game?");
        if (a->level) {
            labels[1] = "White";
            labels[2] = "Black";
        }
    } else if (a->prompt == P_OVER) {
        snprintf(line, sizeof(line), "Black %d, White %d.", rv_count(&a->pos, RV_BLACK), rv_count(&a->pos, RV_WHITE));
        labels[0] = "Close";
    } else {
        labels[0] = "Close";
        cols[0] = lm_theme.btn_blue;
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + (int)i * (LM_FONT_H + 4), HELP_LINES[i], 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    if (line[0])
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    enum prompt p = a->prompt;
    a->prompt = P_NONE;
    a->win.redraw = true;
    if (p == P_HELP || which == 0)
        return;
    if (p == P_NEW)
        new_game(a, a->level ? (which == 1 ? RV_WHITE : RV_BLACK) : a->human);
    else
        open_prompt(a, P_NEW);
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
    fprintf(f, "state turn=%d human=%d level=%d n=%d black=%d white=%d over=%d prompt=%d asking=%d failed=%d turning=%d won=%d drawn=%d lost=%d\n", a->pos.side,
            a->human, a->level, a->n, rv_count(&a->pos, 0), rv_count(&a->pos, 1), rv_over(&a->pos), (int)a->prompt, a->cc != NULL, a->cc_failed,
            now_ms() < a->turn_end, a->st.won, a->st.drawn, a->st.lost);
    uint64_t legal = human_turn(a) ? rv_moves(&a->pos) : 0;
    for (int sq = 0; sq < 64; sq++) {
        char s[3];
        rv_name(sq, s);
        fprintf(f, "square %s %d %d %d %d %d\n", s, a->bx + sq % 8 * a->cell, a->by + sq / 8 * a->cell, a->cell, a->cell, (legal >> sq & 1) != 0);
    }
    fprintf(f, "comment %s\n", a->comment);
    if (a->prompt != P_NONE) {
        struct wlcard c;
        int nb;
        card_rect(a, &c, &nb);
        for (int k = 0; k < nb; k++) {
            int x, y, bw, bh;
            wlcard_button_rect(&c, k, nb, &x, &y, &bw, &bh);
            fprintf(f, "cbtn %d %d %d %d %d\n", k, x, y, bw, bh);
        }
    }
    if (fclose(f) == 0)
        rename(tmp, g_dump);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, lm_theme.background);
    paint_board(a);
    paint_panel(a);
    int y = w->bh - STAT_H;
    wlwin_fill(w, 0, y, w->bw, STAT_H, lm_theme.bar);
    if (a->msg[0])
        wlwin_text(w, WLRAIL_W + 12, y + (STAT_H - LM_FONT_H) / 2, a->msg, 1, 0xfff3bfu, w->bw - WLRAIL_W - 24);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- input ---- */

static void level_menu(struct app *a)
{
    char t[400];
    size_t k = 0;
    for (int l = 0; l <= LEVEL_CLAUDE; l++) {
        const char *mark = l == a->level ? "  \xe2\x80\xa2" : "";
        if (l == 0)
            app_text(t, sizeof(t), &k, "Two players%s", mark);
        else if (l == LEVEL_CLAUDE)
            app_text(t, sizeof(t), &k, "\n%s%s", aiconf_ready() ? "Claude (AI)" : "~Claude (AI) - see Settings > Assistant", mark);
        else
            app_text(t, sizeof(t), &k, "\n%d   %s%s", l, rv_level_name(l), mark);
    }
    if (!wlwin_menu(&a->win, t))
        set_level(a, (a->level + 1) % (aiconf_ready() ? LEVEL_CLAUDE + 1 : LEVEL_CLAUDE));
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    wlrail_release(&a->ran);
    if (index >= 0)
        set_level(a, index);
    w->redraw = true;
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_NEW: open_prompt(a, P_NEW); break;
    case B_LEVEL: level_menu(a); break;
    case B_UNDO: do_undo(a); break;
    case B_HINT: do_hint(a); break;
    case B_MOVES:
        a->st.marks = !a->st.marks;
        stats_save(&a->st);
        break;
    case B_HELP: open_prompt(a, P_HELP); break;
    default: break;
    }
    a->win.redraw = true;
}

static void try_square(struct app *a, int sq)
{
    if (!human_turn(a) || sq < 0)
        return;
    if (!rv_flips(&a->pos, sq)) {
        say(a, "Nothing is caught there");
        sound(a, "no");
        return;
    }
    play(a, sq);
}

static int square_at(const struct app *a, double x, double y)
{
    if (!a->cell || x < a->bx || y < a->by || x >= a->bx + 8 * a->cell || y >= a->by + 8 * a->cell)
        return -1;
    return (int)((y - a->by) / a->cell) * 8 + (int)((x - a->bx) / a->cell);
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
        a->hover = a->over_sq = -1;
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
                if (k >= 0)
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
        int hover = wlrail_at(&L, a->px, a->py), sq = square_at(a, a->px, a->py);
        if (hover != a->hover || sq != a->over_sq) {
            a->hover = hover;
            a->over_sq = sq;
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
        } else {
            a->kb = false;
            try_square(a, square_at(a, a->px, a->py));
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
            card_accept(a, a->prompt == P_NEW && a->level ? 2 : 1);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'z')
            do_undo(a);
        else if (c == 'q')
            w->running = false;
        return;
    }
    int dx = ks == LM_KS_Left ? -1 : ks == LM_KS_Right ? 1 : 0, dy = ks == LM_KS_Up ? -1 : ks == LM_KS_Down ? 1 : 0;
    if (dx || dy) {
        if (a->kb)
            a->cursor = LM_CLAMP(a->cursor / 8 + dy, 0, 7) * 8 + LM_CLAMP(a->cursor % 8 + dx, 0, 7);
        a->kb = true;
    } else if ((ks == LM_KS_Return || ks == LM_KS_KP_Enter || c == ' ') && a->kb) {
        try_square(a, a->cursor);
    } else if (ks == LM_KS_F1) {
        press_button(a, B_HELP);
    } else if (c == 'n') {
        press_button(a, B_NEW);
    } else if (c == 'l') {
        press_button(a, B_LEVEL);
    } else if (c == 'u') {
        press_button(a, B_UNDO);
    } else if (c == 'h') {
        press_button(a, B_HINT);
    } else if (c == 'm') {
        press_button(a, B_MOVES);
    } else if (c == 'r' && a->cc_failed) {
        a->msg[0] = 0;
        computer_move(a);
    }
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t version)
{
    struct app *a = w->data;
    (void)version;
    if (!strcmp(iface, "mellagui_settings_v1"))
        a->settings = wlc_bind(w->c, w->registry, name, &lm_mellagui_settings_v1_interface, 1, NULL, a);
}

/* ---- the test without a display ---- */

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    struct rv_pos p;
    rv_start(&p);
    static const uint64_t perft[9] = { 1, 4, 12, 56, 244, 1396, 8200, 55092, 390216 };
    for (int d = 1; d <= 8; d++)
        CHECK(rv_perft(&p, d) == perft[d], "perft %d = %llu", d, (unsigned long long)rv_perft(&p, d));
    CHECK(rv_from_name("d3") == 19 && rv_flips(&p, 19) == 1ull << 27 && !rv_flips(&p, 0) && rv_from_name("i1") < 0 && rv_from_name("a9") < 0, "the first move");
    CHECK(rv_play(&p, 19) && p.side == RV_WHITE && rv_count(&p, RV_BLACK) == 4 && rv_count(&p, RV_WHITE) == 1 && !rv_play(&p, 19), "after d3");
    /* a pass: white has nothing to catch, black moves again */
    p = (struct rv_pos){ { 1ull << 0 | 1ull << 16, 1ull << 1 | 1ull << 17 }, RV_BLACK };
    CHECK(rv_play(&p, 2) && p.side == RV_BLACK && !rv_over(&p), "white passes");
    int strong = 0;
    for (uint32_t seed = 1; seed <= 6; seed++) {            /* every move of the computer is legal, and a stronger level beats a weaker */
        rv_start(&p);
        int hi = (int)(seed % 2);
        while (!rv_over(&p)) {
            int sq = rv_best(&p, p.side == hi ? 4 : 1, seed + (uint32_t)rv_count(&p, 0));
            CHECK(rv_play(&p, sq), "game %u: the computer's move %d", seed, sq);
            if (bad)
                return 1;
        }
        strong += rv_count(&p, hi) > rv_count(&p, !hi);
    }
    CHECK(strong >= 5, "the strong level won %d of 6 against the beginner", strong);
    uint32_t x = 12345;                                     /* games of any moves, lost positions among them: every level still has a move */
    for (int g = 0; g < 60 && !bad; g++) {
        rv_start(&p);
        while (!rv_over(&p)) {
            int empty = 64 - rv_count(&p, 0) - rv_count(&p, 1);
            for (int level = 3; level <= RV_LEVELS && empty <= 8; level++)
                CHECK(rv_flips(&p, rv_best(&p, level, x)), "game %d, %d empty: level %d has no move", g, empty, level);
            uint64_t m = rv_moves(&p);
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            for (int skip = (int)(x % (uint32_t)__builtin_popcountll(m)); skip > 0; skip--)
                m &= m - 1;
            rv_play(&p, __builtin_ctzll(m));
            if (bad)
                break;
        }
    }
    rv_start(&p);
    char body[12288], comment[COMMENT_MAX], err[160];
    uint8_t none[1] = { 0 };
    CHECK(claude_body("claude-sonnet-5-5", &p, none, 0, body, sizeof(body)) && strstr(body, "\"enum\":[\"d3\",\"c4\",\"f5\",\"e6\"]") &&
          strstr(body, "\"fallbacks\":\"default\""), "the request");
    struct json *j = json_parse(body);
    CHECK(j != NULL, "the request is not JSON");
    json_free(j);
    CHECK(claude_read("{\"stop_reason\":\"end_turn\",\"content\":[{\"type\":\"text\",\"text\":\"{\\\"move\\\":\\\"d3\\\",\\\"comment\\\":\\\"Hello\\\"}\"}]}",
                      &p, comment, sizeof(comment), err, sizeof(err)) == 19 && !strcmp(comment, "Hello"), "the answer");
    CHECK(claude_read("{\"content\":[{\"type\":\"text\",\"text\":\"{\\\"move\\\":\\\"a1\\\",\\\"comment\\\":\\\"\\\"}\"}]}", &p, comment, sizeof(comment), err,
                      sizeof(err)) < 0, "an illegal move");
    CHECK(claude_read("{\"stop_reason\":\"refusal\",\"content\":[]}", &p, comment, sizeof(comment), err, sizeof(err)) < 0, "a refusal");
    printf("mellagui-reversi selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                               /* (a program that ignores it hands that on: curl could not be waited for) */
    int win_w = 960, win_h = 660, level = -1, human = -1, delay = 600;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--level") && v) {
            level = !strcmp(v, "ai") ? LEVEL_CLAUDE : LM_CLAMP(atoi(v), 0, RV_LEVELS);
            i++;
        } else if (!strcmp(argv[i], "--play") && v && (!strcmp(v, "black") || !strcmp(v, "white"))) {
            human = !strcmp(v, "white");
            i++;
        } else if (!strcmp(argv[i], "--delay") && v) {
            delay = LM_CLAMP(atoi(v), 0, 10000);
            i++;
        } else if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-reversi [--level 0..5|ai] [--play black|white] [--size WxH] [--delay MS] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_REVERSI_DUMP");
    static struct app a;
    stats_load(&a.st);
    a.level = level >= 0 ? level : a.st.level;
    a.delay_ms = delay;
    a.hover = a.over_sq = -1;
    a.pc_hover = a.pc_down = -1;
    a.cursor = 19;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event };
    if (wlwin_connect(&a.win, "mellagui-reversi", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Reversi", "mellagui.reversi", win_w, win_h, 700, 480) < 0)
        return 1;
    a.human = human >= 0 ? human : a.st.human;
    rv_start(&a.pos);
    if (human < 0 && load_game(&a))
        say(&a, "Your last game goes on (N starts a new one)");
    schedule(&a);
    if (a.level == LEVEL_CLAUDE && a.move_at) {             /* a request costs money: opening the window does not make one by itself */
        a.move_at = 0;
        a.cc_failed = true;
        say(&a, "It is Claude's move: press R to ask for it");
    }
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        int64_t now = now_ms();
        int64_t wake[4] = { a.turn_end ? now + 16 : 0, a.move_at, a.hint_until, a.cc ? now + 100 : 0 };
        for (int k = 0; k < 4; k++) {
            if (!wake[k])
                continue;
            int left = (int)LM_MAX(1, wake[k] - now);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        if (!wlwin_step(&a.win, timeout))
            break;
        now = now_ms();
        if (a.turn_end) {                                   /* a picture a frame while discs turn, and one when they are done */
            if (now >= a.turn_end) {
                a.turn_end = 0;
                a.turning = 0;
                a.win.redraw = true;
                if (rv_over(&a.pos) && a.n)
                    open_prompt(&a, P_OVER);
            } else if (now - a.frame_ms >= 15) {
                a.frame_ms = now;
                a.win.redraw = true;
            }
        }
        if (a.move_at && now >= a.move_at && a.prompt == P_NONE)
            computer_move(&a);
        else if (a.move_at && now >= a.move_at)
            a.move_at = now + 200;                          /* a card is open: the computer waits */
        claude_collect(&a);
        if (a.hint_until && now >= a.hint_until) {
            a.hint_until = 0;
            a.win.redraw = true;
        }
    }
    claude_stop(&a);
    free(a.disc[0]);
    free(a.disc[1]);
    free(a.flip);
    wlwin_destroy(&a.win);
    return 0;
}
