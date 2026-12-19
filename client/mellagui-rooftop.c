/*
 * mellagui-rooftop - Rooftop Tom: up the ladders of the old town's roofs, over the rolling barrels, to the weathervane.
 *
 *   mellagui-rooftop [--level N] [--file LEVEL.txt] [--size WxH]
 *   mellagui-rooftop --sheet FILE.ppm           every pose of Tom and Filip, to look at
 *   mellagui-rooftop --selftest                   the rules; every level can be finished and every coin got to
 *
 * A direction is given once: Left / Right (A / D) set him walking, Up / Down (W / S) climb; Down on a floor stops him. Space jumps (walking: a long
 * jump), P / Esc pauses, R starts over, T switches between the pictures
 * and plain characters (Tom is p going right, q going left, g standing), - and + change the speed, M music, N sounds, F1 help, Ctrl+Q. The rules are in rooftop.c, our own levels in rooflevels.h (--file: a level of your own in the same characters).
 * Best score and speed: $XDG_CONFIG_HOME/mellagui/rooftop.conf. $MELLAGUI_ROOFTOP_DUMP=FILE writes the state after every paint for the tests.
 */
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "font.h"
#include "keymap.h"
#include "meow.h"
#include "metrics.h"
#include "protocol.h"
#include "roofart.h"
#include "hopsound.h"
#include "rooftop.h"
#include "rooflevels.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"

#define NLEVELS ((int)(sizeof(ROOF_LEVELS) / sizeof(ROOF_LEVELS[0])))
#define NSPEEDS 7
#define SPEED_DEFAULT 3
static const int STEP_MS[NSPEEDS] = { 320, 260, 200, 170, 140, 120, 100 };     /* a step of Tom at speed 1.. */
#define FRAME_MS 16
#define HUD_H 32                            /* the game's figures, on the picture above the roofs */

enum prompt { P_NONE, P_PAUSE, P_DONE, P_OVER, P_HELP };
enum { B_RESTART, B_PAUSE, B_PREV, B_NEXT, B_TEXT, B_HELP, B_COUNT };
enum { K_LEFT, K_RIGHT, K_UP, K_DOWN, K_JUMP };

struct app {
    struct wlwin win;
    struct roof_level lv;
    struct roof_game g;
    int index;                              /* -1: a level from a file */
    const char *file_text;
    int best, speed;                        /* speed 1..NSPEEDS, - and + */
    bool text, music, sounds, focused;
    bool noted;                             /* this game's score is in the table */
    int top[5];                             /* the best scores, the highest first */
    struct roof_pilot pilot;               /* where the keys last sent him */
    int64_t next_tick;
    double px, py;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    int ox, oy, cell;
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static bool playing(const struct app *a) { return a->prompt == P_NONE && !a->g.over && !a->g.won; }
static int tick_ms(const struct app *a) { return STEP_MS[a->speed - 1] / ROOF_STEP; }

/* ---- the best score and the speed ---- */

static void conf_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/rooftop.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/rooftop.conf", h && *h ? h : ".");
}

static void score_add(struct app *a, int score)
{
    for (int i = 0; i < 5 && score > 0; i++) {
        if (score > a->top[i]) {
            memmove(&a->top[i + 1], &a->top[i], (size_t)(4 - i) * sizeof(a->top[0]));
            a->top[i] = score;
            break;
        }
    }
    a->best = a->top[0];
}

static void best_load(struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[64];
    int v;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "best = %d", &v) == 1)
            score_add(a, v);                /* (the file of before the table) */
        else if (sscanf(line, "score = %d", &v) == 1)
            score_add(a, v);
        else if (sscanf(line, "music = %d", &v) == 1)
            a->music = v != 0;
        else if (sscanf(line, "sounds = %d", &v) == 1)
            a->sounds = v != 0;
        else if (sscanf(line, "speed = %d", &v) == 1)
            a->speed = LM_CLAMP(v, 1, NSPEEDS);
    }
    fclose(f);
}

static void conf_save(const struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path));
    for (char *p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
    }
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "speed = %d\nmusic = %d\nsounds = %d\n", a->speed, a->music, a->sounds);
    for (int i = 0; i < 5 && a->top[i]; i++)
        fprintf(f, "score = %d\n", a->top[i]);
    fclose(f);
}

/* a game is over, or given up: its score goes to the table (a level of one's own does not count) */
static void best_note(struct app *a)
{
    if (a->index < 0 || !a->g.score || a->noted)
        return;
    a->noted = true;
    score_add(a, a->g.score);
    conf_save(a);
}

static void change_speed(struct app *a, int by)
{
    int speed = LM_CLAMP(a->speed + by, 1, NSPEEDS);
    if (speed == a->speed)
        return;
    a->speed = speed;
    a->next_tick = now_ms() + tick_ms(a);
    a->win.redraw = true;
    conf_save(a);
}

/* ---- the game ---- */

static void halt(struct app *a) { memset(&a->pilot, 0, sizeof(a->pilot)); }

static void noise(struct app *a)
{
    static const struct { int ev, sfx; } SFX[] = {
        { ROOF_EV_JUMP, HS_JUMP }, { ROOF_EV_COIN, HS_FISH }, { ROOF_EV_OVER_BARREL, HS_KICK }, { ROOF_EV_WON, HS_WON },
        { ROOF_EV_BOUNCE, HS_POWER }, { ROOF_EV_CRUMBLE, HS_BOX }, { ROOF_EV_OVER, HS_OVER }, { ROOF_EV_CAUGHT, HS_POST },
    };
    for (size_t i = 0; i < sizeof(SFX) / sizeof(SFX[0]); i++)
        if (a->g.ev & SFX[i].ev)
            hs_play(SFX[i].sfx);
    if ((a->g.ev & ROOF_EV_DIED) && a->sounds)
        lm_growl_play((uint32_t)now_ms());                 /* the scuffle begins: Tom growls ... */
}

/* the music stops while the game is paused or not looked at; the end of a level is still heard */
static void sound_state(struct app *a)
{
    hs_tune(HS_TOM);
    /* no music while Tom is in a scuffle (he has been caught): only the effects, and none once the game is over */
    hs_set(a->music && !a->g.dead && !a->g.over, a->sounds, a->focused && a->prompt != P_PAUSE && a->prompt != P_HELP);
}

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

static const char *level_text(const struct app *a, int index) { return index < 0 ? a->file_text : ROOF_LEVELS[index].text; }

/* fresh: a new game; else lives and score come along */
static bool go_level(struct app *a, int index, bool fresh)
{
    char err[120];
    if (index >= 0)
        index %= NLEVELS;
    if (roof_level_parse(&a->lv, level_text(a, index), err, sizeof(err))) {
        fprintf(stderr, "mellagui-rooftop: %s\n", err);
        return false;
    }
    if (fresh && a->g.score)
        best_note(a);
    a->index = index;
    if (fresh)
        a->noted = false;
    if (fresh)
        roof_start(&a->g, &a->lv, (uint32_t)time(NULL) ^ (uint32_t)getpid() << 16);
    else
        roof_next(&a->g, &a->lv);
    a->prompt = P_NONE;
    halt(a);
    a->next_tick = now_ms() + STEP_MS[a->speed - 1] * 3;
    a->win.redraw = true;
    return true;
}

static void tick(struct app *a)
{
    struct roof_keys k = { 0 };
    if ((a->g.clock + 1) % ROOF_STEP == 0) {               /* Tom steps on this tick */
        if (a->g.dead)
            halt(a);
        else
            k = roof_steer(&a->g, &a->pilot);
    }
    a->g.ev = 0;
    roof_tick(&a->g, &a->lv, k);
    if (a->g.ev & ROOF_EV_CAUGHT)
        halt(a);                                            /* he holds on to the ladder and waits */
    noise(a);
    if (a->sounds && a->g.dead == ROOF_DEAD_TICKS / 2 && (a->g.clock % ROOF_STEP) == 0)
        lm_meow_play((uint32_t)now_ms());                  /* ... and half way through it he cries out */
    if (a->g.won) {
        open_prompt(a, P_DONE);
    } else if (a->g.over) {
        best_note(a);
        open_prompt(a, P_OVER);
    }
}

/* ---- the pictures ---- */

static void geometry(struct app *a)
{
    int aw = a->win.bw - WLRAIL_W - 16, ah = a->win.bh - 16 - HUD_H;
    a->cell = LM_CLAMP(LM_MIN(aw / ROOF_COLS, ah / ROOF_ROWS), 8, 48);
    a->ox = WLRAIL_W + 8 + (aw - a->cell * ROOF_COLS) / 2;
    a->oy = 8 + HUD_H + (ah - a->cell * ROOF_ROWS) / 2;
}

#define HUD_SIZE 1.15

/* a label and its figure; returns where the next may begin */
static int hud_item(struct wlwin *w, int x, int y, const char *label, int value)
{
    char num[16];
    snprintf(num, sizeof(num), "%d", value);
    wlwin_text_sized(w, x, y, label, HUD_SIZE, false, 0x8f9ac8u, 0);
    x += wlwin_text_sized_w(w, label, HUD_SIZE, false) + 7;
    wlwin_text_sized(w, x, y, num, HUD_SIZE, true, 0xffffffu, 0);
    return x + wlwin_text_sized_w(w, num, HUD_SIZE, true) + 20;
}

/* a life: a cat's head */
static void hud_head(struct wlwin *w, int x, int y, uint32_t c)
{
    for (int k = 0; k < 6; k++) {                       /* the ears */
        wlwin_fill(w, x + 1, y + k, 1 + k, 1, c);
        wlwin_fill(w, x + 13 - k, y + k, 1 + k, 1, c);
    }
    wlwin_round_fill(w, x, y + 3, 15, 12, 6, c);
    wlwin_fill(w, x + 4, y + 7, 2, 3, 0x0a1028u);
    wlwin_fill(w, x + 9, y + 7, 2, 3, 0x0a1028u);
}

static void paint_hud(struct app *a)
{
    struct wlwin *w = &a->win;
    int W = a->cell * ROOF_COLS, x = a->ox + 10, top = a->oy - HUD_H, y = top + (HUD_H - LM_FONT_H) / 2 - 1;
    wlwin_fill(w, a->ox, top, W, HUD_H, 0x0a1028u);       /* the colour the sky begins with: one picture */
    x = hud_item(w, x, y, "Score", a->g.score);
    x = hud_item(w, x, y, "Bonus", a->g.bonus);
    wlwin_text_sized(w, x, y, "Lives", HUD_SIZE, false, 0x8f9ac8u, 0);
    x += wlwin_text_sized_w(w, "Lives", HUD_SIZE, false) + 7;
    for (int i = 0; i < LM_MAX(0, a->g.lives); i++, x += 18)
        hud_head(w, x, top + (HUD_H - 15) / 2, 0xf0c36au);
    x += 14;
    x = hud_item(w, x, y, "Best", a->best);
    x = hud_item(w, x, y, "Speed", a->speed);
    /* the level's name at the right, when there is room for it */
    const char *name = a->index < 0 ? "Your level" : ROOF_LEVELS[a->index].name;
    int tw = wlwin_text_sized_w(w, name, HUD_SIZE, true);
    if (x + tw <= a->ox + W - 10)
        wlwin_text_sized(w, a->ox + W - 10 - tw, y, name, HUD_SIZE, true, 0xffd43bu, 0);
}

static void paint_world(struct app *a, double t)
{
    struct wlwin *w = &a->win;
    geometry(a);
    int c = a->cell, W = c * ROOF_COLS, H = c * ROOF_ROWS;
    const struct roof_game *g = &a->g;
    if (a->text) {
        wlwin_fill(w, a->ox, a->oy, W, H, 0x001400u);
        for (int y = 0; y < ROOF_ROWS; y++) {
            for (int x = 0; x < ROOF_COLS; x++) {
                char ch = g->cell[y][x];
                for (int i = 0; i < ROOF_MAX_BARRELS; i++)
                    if (g->barrel[i].used && g->barrel[i].x == x && g->barrel[i].y == y)
                        ch = 'o';
                if (g->x == x && g->y == y)
                    ch = g->dead ? '*' : !g->jump && g->x == g->px && g->y == g->py ? 'g' : g->face > 0 ? 'p' : 'q';   /* as Ladder drew its lad */
                if (ch == ROOF_AIR)
                    continue;
                char s[2] = { ch, 0 };
                double size = (double)c / LM_FONT_H;
                wlwin_text_sized(w, a->ox + x * c + (c - wlwin_text_sized_w(w, s, size, true)) / 2, a->oy + y * c, s, size, true, 0x4cff6au, 0);
            }
        }
        return;
    }
    /* how far the last step and the last roll have got: t is the part of the tick that has passed, below 0 with nothing moving */
    struct roofart_view v = { .ox = a->ox, .oy = a->oy, .cell = c, .st = t < 0 ? 1 : (g->clock % ROOF_STEP + t) / ROOF_STEP,
                              .rt = t < 0 ? 1 : (g->clock % ROOF_ROLL + t) / ROOF_ROLL, .time = (double)(now_ms() % 600000) / 1000.0, .still = t < 0 };
    roofart_paint(w, g, &v);
}

static void ic_pause(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 5, cy - 6, 4, 13, c);
    wlwin_fill(w, cx + 2, cy - 6, 4, 13, c);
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

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "New game  R", "Pause  P", "Previous level", "Next level", "Characters  T", "Help  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { wlrail_ic_again, ic_pause, ic_prev, ic_next, NULL, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_blue_lit, lm_theme.btn_slate_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : i == B_TEXT ? "@" : NULL, .base = base[i], .lite = lite[i],
                                         .show = true, .lit = i == B_TEXT && a->text, .gap = i == B_PREV || i == B_TEXT, .bottom = i == B_HELP };
    }
}

static const char *const HELP_LINES[] = {
    "Climb to the weathervane before the bonus runs out.",
    "Arrows or W A S D: give a direction once and he goes.",
    "Down stops him on a floor. Space jumps (walking: far).",
    "Jump over the barrels, or wait on a ladder.",
    "Coins are points. Hot chimney pots burn, loose tiles",
    "go once you leave them, washing lines throw you.",
    "P pauses, R starts a new game, T shows characters.",
    "- and + make the game slower or faster.",
    "M music on and off, N sounds.",
};

static int card_buttons(const struct app *a, const char **labels, uint32_t *cols)
{
    labels[0] = a->prompt == P_PAUSE ? "Continue" : "Close";
    cols[0] = lm_theme.btn_grey;
    if (a->prompt == P_DONE && a->index >= 0) {
        labels[1] = "Next level";
    } else if (a->prompt == P_OVER || a->prompt == P_DONE) {
        labels[1] = "New game";
    } else {
        return 1;
    }
    cols[1] = lm_theme.btn_green;
    return 2;
}

static void card_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(a->prompt == P_HELP ? 520 : 360, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 275 : a->prompt == P_OVER ? 240 : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c);
    const char *title = a->prompt == P_PAUSE ? "Paused" : a->prompt == P_DONE ? "Level done!" : a->prompt == P_OVER ? "Game over" : "How to play";
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (a->prompt == P_HELP) {
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 40 + (int)i * (LM_FONT_H + 4), HELP_LINES[i], 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    } else if (a->prompt != P_PAUSE) {
        char line[80];
        snprintf(line, sizeof(line), "Score %d   Best %d", a->g.score, a->best);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
        for (int i = 0; a->prompt == P_OVER && i < 5 && a->top[i]; i++) {
            snprintf(line, sizeof(line), "%d.   %d", i + 1, a->top[i]);
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 72 + i * (LM_FONT_H + 3), line, 1, a->top[i] == a->g.score ? lm_theme.accent : lm_theme.text_dim,
                       c.w - 2 * WLCARD_PAD);
        }
    }
    const char *labels[2];
    uint32_t cols[2];
    int nb = card_buttons(a, labels, cols);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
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
    int barrels = 0;
    for (int i = 0; i < ROOF_MAX_BARRELS; i++)
        barrels += a->g.barrel[i].used;
    fprintf(f, "state level=%d x=%d y=%d lives=%d score=%d won=%d over=%d prompt=%d text=%d barrels=%d speed=%d\n", a->index + 1, a->g.x, a->g.y, a->g.lives, a->g.score,
            a->g.won, a->g.over, (int)a->prompt, a->text, barrels, a->speed);
    if (a->prompt != P_NONE) {
        struct wlcard c;
        const char *labels[2];
        uint32_t cols[2];
        int nb = card_buttons(a, labels, cols);
        card_rect(a, &c);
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
    double t = -1;
    if (playing(a) && lm_metrics.animation_ms > 0)
        t = LM_CLAMP(1.0 - (double)(a->next_tick - now_ms()) / tick_ms(a), 0.0, 1.0);
    paint_world(a, t);
    paint_hud(a);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- input ---- */

static void resume(struct app *a)
{
    a->prompt = P_NONE;
    a->next_tick = now_ms() + tick_ms(a);
    a->win.redraw = true;
}

static void card_accept(struct app *a, int which)
{
    enum prompt p = a->prompt;
    resume(a);
    if (which != 1) {
        if (p == P_DONE || p == P_OVER)
            a->prompt = P_NONE;                             /* the finished picture stays; R starts again */
        return;
    }
    if (p == P_DONE && a->index >= 0)
        go_level(a, a->index + 1, false);
    else
        go_level(a, a->index < 0 ? -1 : 0, true);
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_RESTART: go_level(a, a->index, true); break;
    case B_PAUSE:
        if (playing(a))
            open_prompt(a, P_PAUSE);
        break;
    case B_PREV: if (a->index >= 0) go_level(a, a->index + NLEVELS - 1, true); break;
    case B_NEXT: if (a->index >= 0) go_level(a, a->index + 1, true); break;
    case B_TEXT: a->text = !a->text; break;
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
        const char *labels[2];
        uint32_t cols[2];
        int nb = card_buttons(a, labels, cols);
        card_rect(a, &c);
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
                    card_accept(a, 0);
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
            press_button(a, bi);
        }
    }
    w->redraw = true;
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_KEYBOARD_EVT_ENTER) {
        a->focused = true;
        return;
    }
    if (op == LM_WL_KEYBOARD_EVT_LEAVE) {                   /* do not let him walk on without his player */
        a->focused = false;
        if (playing(a))
            open_prompt(a, P_PAUSE);
        return;
    }
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    uint32_t code = args[2].u;
    uint32_t ks = lm_keymap_keysym(code, w->mods);
    char txt[8];
    int tl = lm_keysym_to_utf8(ks, txt);
    char c = tl == 1 ? (char)(txt[0] >= 'A' && txt[0] <= 'Z' ? txt[0] + 32 : txt[0]) : 0;
    int key = ks == LM_KS_Left || c == 'a' ? K_LEFT : ks == LM_KS_Right || c == 'd' ? K_RIGHT : ks == LM_KS_Up || c == 'w' ? K_UP :
              ks == LM_KS_Down || c == 's' ? K_DOWN : c == ' ' ? K_JUMP : -1;
    if (args[3].u == 0)
        return;
    w->redraw = true;
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape || (c == 'p' && a->prompt == P_PAUSE))
            card_accept(a, 0);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_accept(a, a->prompt == P_DONE || a->prompt == P_OVER ? 1 : 0);
        else if (c == 'r')
            go_level(a, a->index, true);
        return;
    }
    if (!(w->mods & LM_MOD_CTRL) && (c == '-' || c == '+' || c == '=')) {
        change_speed(a, c == '-' ? -1 : 1);                 /* also behind a card */
        return;
    }
    if (!(w->mods & LM_MOD_CTRL) && (c == 'm' || c == 'n')) {
        if (c == 'm')
            a->music = !a->music;
        else
            a->sounds = !a->sounds;
        conf_save(a);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (c == 'q')
            w->running = false;
        return;
    }
    if (key >= 0) {
        roof_order(&a->pilot, (struct roof_keys){ .left = key == K_LEFT, .right = key == K_RIGHT, .up = key == K_UP, .down = key == K_DOWN,
                                                     .jump = key == K_JUMP });
    } else if (c == 'p' || ks == LM_KS_Escape) {
        press_button(a, B_PAUSE);
    } else if (c == 'r') {
        press_button(a, B_RESTART);
    } else if (c == 't') {
        press_button(a, B_TEXT);
    } else if (ks == LM_KS_F1) {
        press_button(a, B_HELP);
    }
}

/* ---- the self test ---- */

static void walk(struct roof_game *g, const struct roof_level *lv, struct roof_keys k)
{
    for (int i = 0; i < ROOF_STEP; i++)
        roof_tick(g, lv, k);
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    static struct roof_level lv;
    static struct roof_game g;
    char err[120] = "";
    for (int i = 0; i < NLEVELS; i++) {
        CHECK(!roof_level_parse(&lv, ROOF_LEVELS[i].text, err, sizeof(err)), "level %d: %s", i + 1, err);
        CHECK(roof_reachable(&lv, err, sizeof(err)), "level %d: %s", i + 1, err);
    }
    CHECK(!roof_level_parse(&lv, "S..&\n====\n", err, sizeof(err)), "a small level: %s", err);
    roof_start(&g, &lv, 1);
    for (int i = 0; i < 3; i++)
        walk(&g, &lv, (struct roof_keys){ .right = true });
    CHECK(g.won && g.score == ROOF_BONUS, "walking to the vane (won %d, score %d)", g.won, g.score);
    CHECK(!roof_level_parse(&lv, "S.........&\n===....====\n", err, sizeof(err)), "a gap: %s", err);
    CHECK(roof_reachable(&lv, err, sizeof(err)), "a gap of four is jumped: %s", err);
    CHECK(!roof_level_parse(&lv, "S..............&\n==.........=====\n", err, sizeof(err)) && !roof_reachable(&lv, err, sizeof(err)), "a gap of nine is not");
    CHECK(!roof_level_parse(&lv, "@barrels 0\n...&\n==H=\nS.H.\n====\n", err, sizeof(err)), "a ladder: %s", err);
    roof_start(&g, &lv, 1);
    struct roof_pilot pilot = { 0 };
    roof_start(&g, &lv, 1);
    roof_order(&pilot, (struct roof_keys){ .right = true });
    roof_order(&pilot, (struct roof_keys){ .up = true });         /* asked before he is at the ladder */
    for (int i = 0; i < 12 && !g.won; i++) {
        walk(&g, &lv, roof_steer(&g, &pilot));
        if (g.y == 16 && !pilot.walk)
            roof_order(&pilot, (struct roof_keys){ .right = true });
    }
    CHECK(g.won, "one order each: along, up the ladder, to the vane (at %d,%d)", g.x, g.y);
    pilot = (struct roof_pilot){ .walk = 1 };
    roof_start(&g, &lv, 1);
    roof_order(&pilot, (struct roof_keys){ .down = true });
    walk(&g, &lv, roof_steer(&g, &pilot));
    CHECK(g.x == 0 && !pilot.walk, "down on a floor stops him");
    CHECK(!roof_level_parse(&lv, "@barrels 0\n...&\n==H=\n..H.\nS.H.\n====\n", err, sizeof(err)), "a ladder to jump at: %s", err);
    roof_start(&g, &lv, 1);
    walk(&g, &lv, (struct roof_keys){ .right = true, .jump = true });
    g.ev = 0;
    walk(&g, &lv, (struct roof_keys){ .right = true });
    CHECK((g.ev & ROOF_EV_CAUGHT) && !g.jump && g.x == 2 && g.y == 16, "a jump into a ladder ends on it (at %d,%d)", g.x, g.y);
    walk(&g, &lv, (struct roof_keys){ 0 });
    CHECK(g.x == 2 && g.y == 16, "and he stays there");
    static const char WAY[] = "rruur";
    for (const char *s = WAY; *s; s++)
        walk(&g, &lv, (struct roof_keys){ .right = *s == 'r', .up = *s == 'u' });
    CHECK(g.won, "up the ladder to the vane (at %d,%d)", g.x, g.y);
    CHECK(!roof_level_parse(&lv, "@barrels 0\nS^.&\n====\n", err, sizeof(err)), "a pot: %s", err);
    roof_start(&g, &lv, 1);
    walk(&g, &lv, (struct roof_keys){ .right = true });
    CHECK(g.dead && g.lives == ROOF_LIVES - 1, "a hot pot costs a life");
    CHECK(g.px == g.x && g.py == g.y, "and he stands still in the scuffle");
    for (int i = 0; i < ROOF_DEAD_TICKS; i++)
        walk(&g, &lv, (struct roof_keys){ 0 });
    CHECK(!g.dead && g.x == 0, "and puts him back at the start");
    CHECK(roof_level_parse(&lv, "S..\n===\n", err, sizeof(err)) < 0, "a level without a vane is refused");
    CHECK(!hs_check(), "the tunes: %s", hs_check());
    printf("mellagui-rooftop selftest %s (%d levels)\n", bad ? "FAILED" : "ok", NLEVELS);
    return bad ? 1 : 0;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return NULL;
    static char buf[4096];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    buf[n] = 0;
    bool all = feof(f);
    fclose(f);
    return all ? buf : NULL;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    int win_w = 900, win_h = 640, level = 1;
    static struct app a;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--sheet") && v)
            return roofart_sheet(v) ? 1 : 0;
        if (!strcmp(argv[i], "--level") && v) {
            level = LM_CLAMP(atoi(v), 1, NLEVELS);
            i++;
        } else if (!strcmp(argv[i], "--file") && v) {
            if (!(a.file_text = read_file(v))) {
                fprintf(stderr, "mellagui-rooftop: cannot read %s\n", v);
                return 1;
            }
            i++;
        } else if (!strcmp(argv[i], "--size") && v && sscanf(v, "%dx%d", &win_w, &win_h) == 2 && win_w >= 300 && win_h >= 300) {
            i++;
        } else {
            fprintf(stderr, "usage: mellagui-rooftop [--level N] [--file LEVEL.txt] [--size WxH] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_ROOFTOP_DUMP");
    a.hover = -1;
    a.speed = SPEED_DEFAULT;
    a.music = a.sounds = true;
    a.pc_hover = a.pc_down = -1;
    best_load(&a);
    if (!go_level(&a, a.file_text ? -1 : level - 1, true))
        return 1;
    wlrail_init(&a.ran);
    hs_open();
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-rooftop", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Rooftop Tom", "mellagui.rooftop", win_w, win_h, 640, 460) < 0)
        return 1;
    int64_t frame = 0;
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        if (playing(&a)) {
            int left = (int)LM_CLAMP(frame + FRAME_MS - now_ms(), 1, FRAME_MS);
            if (timeout < 0 || timeout > left)
                timeout = left;
        }
        sound_state(&a);
        if (!wlwin_step(&a.win, timeout))
            break;
        sound_state(&a);
        if (!playing(&a))
            continue;
        int64_t now = now_ms();
        if (now >= a.next_tick) {
            a.next_tick = now - a.next_tick > 3 * tick_ms(&a) ? now + tick_ms(&a) : a.next_tick + tick_ms(&a);
            tick(&a);
            a.win.redraw = true;
        }
        if (now - frame >= FRAME_MS) {
            frame = now;
            a.win.redraw = true;
        }
    }
    best_note(&a);
    hs_close();
    roofart_free();
    wlwin_destroy(&a.win);
    return 0;
}
