/*
 * mellagui-rooftop - Rooftop Tom: up the ladders of the old town's roofs, over the rolling barrels, to the weathervane.
 *
 * E opens the level editor (roofedit.c): levels of one's own (as many as one likes) in $XDG_CONFIG_HOME/mellagui/rooftop-levels/.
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
#include <dirent.h>
#include <limits.h>
#include <math.h>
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
#include "roofedit.h"
#include "rooflist.h"
#include "hopsound.h"
#include "rooftop.h"
#include "rooflevels.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlsbar.h"
#include "wlwin.h"
#include "../src/lang.h"

#define NLEVELS ((int)(sizeof(ROOF_LEVELS) / sizeof(ROOF_LEVELS[0])))
#define NSPEEDS 7
#define SPEED_DEFAULT 3
static const int STEP_MS[NSPEEDS] = { 320, 260, 200, 170, 140, 120, 100 };     /* a step of Tom at speed 1.. */
#define FRAME_MS 16
#define HUD_H 32                            /* the game's figures, on the picture above the roofs */
#define ED_HUD_H 66                         /* the editor's tools and settings in their place */
#define MAX_SLOTS ROOFLIST_MAX               /* levels of one's own: as many as anybody draws */

enum prompt { P_NONE, P_PAUSE, P_DONE, P_OVER, P_HELP, P_SCORES, P_LEVELS };
enum { B_RESTART, B_PAUSE, B_PREV, B_NEXT, B_TEXT, B_EDIT, B_SCORES, B_LIST, B_UNDO, B_CLEAR, B_MUSIC, B_SOUND, B_HELP, B_COUNT };
enum { K_LEFT, K_RIGHT, K_UP, K_DOWN, K_JUMP };

#define PLAYER_MAX 24                       /* bytes of a player's name, UTF-8 */

struct app {
    struct wlwin win;
    struct roof_level lv;
    struct roof_game g;
    int index;                              /* -1: a level from a file */
    const char *file_text;
    int own[MAX_SLOTS], nown;               /* the slots whose levels are finished: played after the game's own */
    char *own_text;                         /* the one of them being played */
    bool naming;                            /* typing the level's name in the editor */
    const char *text_of_level;              /* the one being played: what an empty slot of the editor starts from */
    int back;                               /* the level to return to from the editor */
    int best, speed;                        /* speed 1..NSPEEDS, - and + */
    bool text, music, sounds, focused;
    bool noted;                             /* this game's score is in the table */
    int top[5];                             /* the best scores, the highest first */
    char top_name[5][PLAYER_MAX];           /* ... and whose they are */
    char player[PLAYER_MAX];                /* the name typed last */
    int entry;                              /* the row whose name is being typed, + 1; 0: none */
    bool entry_old;                         /* it still holds the last name: the first letter typed replaces it */
    struct roof_pilot pilot;               /* where the keys last sent him */
    int64_t next_tick;
    double px, py;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    int ox, oy, cell;
    /* the editor */
    bool editing, testing;                  /* drawing; playing what was drawn */
    struct roofedit ed;
    int slot, tool;                         /* "My level slot + 1", ED_TOOLS[tool] */
    int painting;                           /* 0, or the pointer button that draws: 272 the tool, 273 erases */
    bool dirty;
    char own_drawn[ROOFEDIT_TEXT_MAX];      /* the level being tried */
    char note[160];
    /* the card with the list of one's own levels (L in the editor) */
    struct rooflist_item list[ROOFLIST_MAX];
    int nlist, sel, ltop;
    int ldrag, lgrab;                       /* the row being carried (-1 none); where in the thumb the scroll bar is held (-1 not) */
    bool lmoved, lrename, lsure;            /* the carried row has moved; a name is being typed; Delete was asked once */
    char lname[ROOF_NAME_MAX];
    int lclick;                             /* the row clicked last and when: twice opens */
    int64_t lclick_ms;
};

static const struct { char c; const char *name; } ED_TOOLS[] = {
    { ROOF_TILE, N_("Roof") }, { ROOF_LADDER, N_("Ladder") }, { ROOF_COIN, N_("Fish") }, { ROOF_START, N_("Tom starts here") }, { ROOF_VANE, N_("Weathervane, the way out") },
    { ROOF_HATCH, N_("Attic window: Filips come out") }, { ROOF_DRAIN, N_("Drain: swallows Filips") }, { ROOF_FIRE, N_("Hot chimney pot") }, { ROOF_LOOSE, N_("Loose plank") },
    { ROOF_LINE, N_("Washing line: throws") }, { ROOF_WALL, N_("Wall") },
    { ROOF_BOOST, N_("Speed boost (1.5 times)") }, { ROOF_BOOST2, N_("Speed boost: he runs (2 times)") }, { ROOF_BOOST3, N_("Speed boost: he sprints (2.5 times)") }, { ROOF_BLOCK, N_("Red block") }, { ROOF_BLUE, N_("Blue switch: the red blocks go") }, { ROOF_RED, N_("Red switch: the red blocks come back") }, { ROOF_AIR, N_("Erase (also the right button)") },
};
#define NTOOLS ((int)(sizeof(ED_TOOLS) / sizeof(ED_TOOLS[0])))
#define ED_NAME (NTOOLS + 4)                /* the field with the level's name */

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }

static bool playing(const struct app *a) { return !a->editing && a->prompt == P_NONE && !a->g.over && !a->g.won; }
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

/* the row the score came to, or -1 */
static int score_add(struct app *a, int score, const char *name)
{
    int at = -1;
    for (int i = 0; i < 5 && score > 0; i++) {
        if (score > a->top[i]) {
            memmove(&a->top[i + 1], &a->top[i], (size_t)(4 - i) * sizeof(a->top[0]));
            memmove(&a->top_name[i + 1], &a->top_name[i], (size_t)(4 - i) * sizeof(a->top_name[0]));
            a->top[i] = score;
            snprintf(a->top_name[i], PLAYER_MAX, "%s", name);
            at = i;
            break;
        }
    }
    a->best = a->top[0];
    return at;
}

static void best_load(struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[64];
    int v, end;
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = 0;
        end = 0;
        if (sscanf(line, "best = %d", &v) == 1)
            score_add(a, v, "");            /* (the file of before the table) */
        else if (sscanf(line, "score = %d %n", &v, &end) == 1)
            score_add(a, v, end ? line + end : "");
        else if (!strncmp(line, "player = ", 9))
            snprintf(a->player, PLAYER_MAX, "%.*s", PLAYER_MAX - 1, line + 9);
        else if (sscanf(line, "music = %d", &v) == 1)
            a->music = v != 0;
        else if (sscanf(line, "sounds = %d", &v) == 1)
            a->sounds = v != 0;
        else if (sscanf(line, "speed = %d", &v) == 1)
            a->speed = LM_CLAMP(v, 1, NSPEEDS);
    }
    fclose(f);
}

static void make_dirs(char *path)
{
    for (char *p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
    }
}

static void conf_save(const struct app *a)
{
    char path[PATH_MAX];
    conf_path(path, sizeof(path));
    make_dirs(path);
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "speed = %d\nmusic = %d\nsounds = %d\n", a->speed, a->music, a->sounds);
    for (int i = 0; i < 5 && a->top[i]; i++)
        fprintf(f, "score = %d %s\n", a->top[i], a->top_name[i]);
    if (a->player[0])
        fprintf(f, "player = %s\n", a->player);
    fclose(f);
}

/* a game is over, or given up: its score goes to the table (a level of one's own does not count) */
static int best_note(struct app *a)
{
    if (a->index < 0 || !a->g.score || a->noted)
        return -1;
    a->noted = true;
    int at = score_add(a, a->g.score, a->player);
    conf_save(a);
    return at;
}

/* the name has been typed (or the player went on to something else) */
static void entry_done(struct app *a)
{
    if (!a->entry)
        return;
    snprintf(a->player, PLAYER_MAX, "%s", a->top_name[a->entry - 1]);
    a->entry = 0;
    conf_save(a);
    a->win.redraw = true;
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
        { ROOF_EV_BOUNCE, HS_POWER }, { ROOF_EV_SWITCH, HS_POST }, { ROOF_EV_BOOST, HS_POWER }, { ROOF_EV_CRUMBLE, HS_BOX }, { ROOF_EV_OVER, HS_OVER }, { ROOF_EV_CAUGHT, HS_POST },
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
    hs_set(a->music && !a->g.dead && !a->g.over, a->sounds, a->focused && a->prompt != P_PAUSE && a->prompt != P_HELP && a->prompt != P_SCORES);
}

static void open_prompt(struct app *a, enum prompt p)
{
    a->prompt = p;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

static void slot_path(const struct app *a, int slot, char *out, size_t n);
static void levels_dir(char *out, size_t n);
static char *read_file(const char *path);

/* The game is its own levels and after them the finished ones of one's own (a level whose weathervane or fish cannot be got to is left out) */
static void refresh_own(struct app *a)
{
    a->nown = 0;
    static int slots[ROOFLIST_MAX];
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    for (int i = 0, n = rooflist_slots(dir, slots, ROOFLIST_MAX); i < n; i++) {
        int slot = slots[i];
        char path[PATH_MAX], err[120];
        static struct roof_level lv;
        slot_path(a, slot, path, sizeof(path));
        const char *text = read_file(path);
        if (text && !roof_level_parse(&lv, text, err, sizeof(err)) && roof_reachable(&lv, err, sizeof(err)))
            a->own[a->nown++] = slot;
    }
}

static int levels(const struct app *a) { return NLEVELS + a->nown; }

static const char *level_text(struct app *a, int index)
{
    if (index < 0)
        return a->testing ? a->own_drawn : a->file_text;
    if (index < NLEVELS)
        return ROOF_LEVELS[index].text;
    char path[PATH_MAX];
    slot_path(a, a->own[index - NLEVELS], path, sizeof(path));
    const char *text = read_file(path);
    free(a->own_text);
    a->own_text = strdup(text ? text : "");
    return a->own_text ? a->own_text : "";
}

/* fresh: a new game; else lives and score come along */
static bool go_level(struct app *a, int index, bool fresh)
{
    char err[120];
    if (index >= 0)
        index %= levels(a);
    if (roof_level_parse(&a->lv, level_text(a, index), err, sizeof(err))) {
        fprintf(stderr, "mellagui-rooftop: %s\n", err);
        return false;
    }
    entry_done(a);
    if (fresh && a->g.score)
        best_note(a);
    a->index = index;
    a->text_of_level = level_text(a, index);
    if (index >= 0 || !a->testing)
        a->back = index;
    if (fresh)
        a->noted = index >= NLEVELS;       /* a game begun on a level of one's own is not for the score table */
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
    if (roof_step_next(&a->g)) {               /* Tom steps on this tick */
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
        a->entry = best_note(a) + 1;
        a->entry_old = true;
        open_prompt(a, P_OVER);
    }
}

/* ---- the pictures ---- */

static void geometry(struct app *a)
{
    int hud = a->editing ? ED_HUD_H : HUD_H, aw = a->win.bw - WLRAIL_W - 16, ah = a->win.bh - 16 - hud;
    a->cell = LM_CLAMP(LM_MIN(aw / ROOF_COLS, ah / ROOF_ROWS), 8, 48);
    a->ox = WLRAIL_W + 8 + (aw - a->cell * ROOF_COLS) / 2;
    a->oy = 8 + hud + (ah - a->cell * ROOF_ROWS) / 2;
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
    x = hud_item(w, x, y, tr("Score"), a->g.score);
    x = hud_item(w, x, y, tr("Bonus"), a->g.bonus);
    wlwin_text_sized(w, x, y, tr("Lives"), HUD_SIZE, false, 0x8f9ac8u, 0);
    x += wlwin_text_sized_w(w, tr("Lives"), HUD_SIZE, false) + 7;
    for (int i = 0; i < LM_MAX(0, a->g.lives); i++, x += 18)
        hud_head(w, x, top + (HUD_H - 15) / 2, 0xf0c36au);
    x += 14;
    x = hud_item(w, x, y, tr("Best"), a->best);
    x = hud_item(w, x, y, tr("Speed"), a->speed);
    if (a->g.boost) {                                       /* what is left of the boost */
        int bw = 60 * a->g.boost / ROOF_BOOST_TICKS;
        wlwin_round_fill(w, x, top + HUD_H / 2 - 4, 62, 8, 4, 0x232c55u);
        wlwin_round_fill(w, x + 1, top + HUD_H / 2 - 3, LM_MAX(4, bw), 6, 3, a->g.rate >= 5 ? 0xffa13bu : a->g.rate == 4 ? 0x6fe35bu : 0x5bd6ffu);
        x += 72;
    }
    /* the level's name at the right, when there is room for it */
    char mine[32];
    snprintf(mine, sizeof(mine), a->index >= NLEVELS ? tr("My level %d") : tr("Your level"), a->index >= NLEVELS ? a->own[a->index - NLEVELS] + 1 : 0);
    const char *name = a->index >= 0 && a->index < NLEVELS ? tr(ROOF_LEVELS[a->index].name) : a->lv.name[0] ? a->lv.name : mine;
    int tw = wlwin_text_sized_w(w, name, HUD_SIZE, true);
    if (x + tw <= a->ox + W - 10)
        wlwin_text_sized(w, a->ox + W - 10 - tw, y, name, HUD_SIZE, true, 0xffd43bu, 0);
}

/* ---- the editor ---- */

static void slot_path(const struct app *a, int slot, char *out, size_t n)
{
    (void)a;
    char conf[PATH_MAX];
    conf_path(conf, sizeof(conf));
    char *slash = strrchr(conf, '/');
    if (slash)
        *slash = 0;
    snprintf(out, n, "%.*s/rooftop-levels/level-%d.txt", (int)n - 40, conf, slot + 1);
}

static void levels_dir(char *out, size_t n)
{
    static const struct app none;
    slot_path(&none, 0, out, n);
    char *slash = strrchr(out, '/');
    if (slash)
        *slash = 0;
}

/* where the editor's level is among one's own, in their order; a new one, not saved yet, is after the last */
static int slot_place(const struct app *a, int *slots, int *count)
{
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    *count = rooflist_slots(dir, slots, ROOFLIST_MAX);
    for (int i = 0; i < *count; i++)
        if (slots[i] == a->slot)
            return i;
    return *count;
}

static void slot_save(struct app *a)
{
    if (!a->dirty)
        return;
    char path[PATH_MAX], text[ROOFEDIT_TEXT_MAX];
    slot_path(a, a->slot, path, sizeof(path));
    make_dirs(path);
    roofedit_text(&a->ed, text);
    FILE *f = fopen(path, "w");
    bool ok = f && fputs(text, f) >= 0;
    if (f)
        ok = fclose(f) == 0 && ok;
    if (ok)
        a->dirty = false;
    else
        snprintf(a->note, sizeof(a->note), tr("The level could not be saved"));
}

/* the slot's level; an empty slot begins as a copy of `from` (NULL: a bare floor) */
static void slot_load(struct app *a, const char *from)
{
    char path[PATH_MAX], bad[PATH_MAX + 8], err[120];
    slot_path(a, a->slot, path, sizeof(path));
    a->note[0] = 0;
    a->naming = false;
    a->dirty = false;
    const char *text = read_file(path);
    if (text) {
        if (roofedit_load(&a->ed, text, err, sizeof(err))) {
            snprintf(bad, sizeof(bad), "%s.bad", path);     /* put aside, not written over */
            if (rename(path, bad) == 0)
                snprintf(a->note, sizeof(a->note), tr("That file was not a level: it is kept as level-%d.txt.bad"), a->slot + 1);
        }
    } else if (!from || roofedit_load(&a->ed, from, err, sizeof(err))) {
        roofedit_new(&a->ed);
    }
    a->win.redraw = true;
}

static void editor_open(struct app *a)
{
    entry_done(a);
    const char *from = a->testing ? NULL : a->text_of_level;
    a->editing = true;
    a->painting = 0;
    a->prompt = P_NONE;
    if (!a->testing && a->back >= NLEVELS && a->back - NLEVELS < a->nown)
        a->slot = a->own[a->back - NLEVELS];    /* one's own level being played: that one is opened */
    if (!a->testing)
        slot_load(a, from);
    a->testing = false;
    a->win.redraw = true;
}

static void editor_close(struct app *a)
{
    slot_save(a);
    a->editing = a->testing = a->naming = false;
    a->painting = 0;
    refresh_own(a);
    go_level(a, a->back < levels(a) ? a->back : 0, true);
}

static void editor_try(struct app *a)
{
    char err[120];
    static struct roof_level lv;
    slot_save(a);
    roofedit_text(&a->ed, a->own_drawn);
    if (roof_level_parse(&lv, a->own_drawn, err, sizeof(err))) {
        snprintf(a->note, sizeof(a->note), tr("Not yet: %.100s"), err);
        a->win.redraw = true;
        return;
    }
    a->editing = false;
    a->testing = true;
    go_level(a, -1, true);
}

/* what is missing or out of reach, for the line under the tools */
static const char *editor_verdict(struct app *a)
{
    static struct roof_level lv;
    static char last[ROOFEDIT_TEXT_MAX], said[160];
    char text[ROOFEDIT_TEXT_MAX], err[120];
    roofedit_text(&a->ed, text);
    if (strcmp(text, last) && !a->painting) {               /* the search takes a moment: not while drawing */
        snprintf(last, sizeof(last), "%s", text);
        if (roof_level_parse(&lv, text, err, sizeof(err)))
            snprintf(said, sizeof(said), tr("Put down Tom's place and the weathervane"));
        else if (!roof_reachable(&lv, err, sizeof(err)))
            snprintf(said, sizeof(said), tr("Warning: %s"), err);
        else
            snprintf(said, sizeof(said), tr("Everything can be reached"));
    }
    return said;
}

/* a rectangle of the editor's bar: 0..NTOOLS-1 the tools, then Filips - +, Every - + */
static void ed_rect(const struct app *a, int i, int *x, int *y, int *w, int *h)
{
    int top = a->oy - ED_HUD_H;
    if (i == ED_NAME) {
        *x = a->ox + 326;
        *y = top + 40;
        *w = 166;
        *h = 22;
    } else if (i < NTOOLS) {
        *x = a->ox + 6 + i * 34;
        *y = top + 3;
        *w = *h = 32;
    } else {
        static const int AT[4] = { 62, 108, 204, 250 };
        *x = a->ox + AT[i - NTOOLS];
        *y = top + 40;
        *w = *h = 22;
    }
}

static int ed_at(const struct app *a, double px, double py)
{
    for (int i = 0; i <= ED_NAME; i++) {
        int x, y, w, h;
        ed_rect(a, i, &x, &y, &w, &h);
        if (px >= x && px < x + w && py >= y && py < y + h)
            return i;
    }
    return -1;
}

static void ed_press(struct app *a, int i)
{
    a->naming = false;
    if (i == ED_NAME) {
        roofedit_mark(&a->ed);
        a->naming = true;
    } else if (i < NTOOLS) {
        a->tool = i;
    } else {
        roofedit_mark(&a->ed);
        if (i < NTOOLS + 2)
            a->ed.p.max = LM_CLAMP(a->ed.p.max + (i == NTOOLS ? -1 : 1), 0, ROOF_MAX_BARRELS);
        else
            a->ed.p.every = LM_CLAMP(a->ed.p.every + (i == NTOOLS + 2 ? -2 : 2), 4, 100);
        a->dirty = true;
        slot_save(a);
    }
    a->win.redraw = true;
}

static void paint_editor(struct app *a)
{
    struct wlwin *w = &a->win;
    geometry(a);
    int c = a->cell, W = c * ROOF_COLS, top = a->oy - ED_HUD_H;
    static struct roof_game g;
    memset(&g, 0, sizeof(g));
    memcpy(g.cell, a->ed.p.cell, sizeof(g.cell));
    g.y = g.py = ROOF_ROWS;                                 /* no Tom until he is put down */
    g.face = 1;
    for (int y = 0; y < ROOF_ROWS; y++)
        for (int x = 0; x < ROOF_COLS; x++)
            if (g.cell[y][x] == ROOF_START) {
                g.cell[y][x] = ROOF_AIR;
                g.x = g.px = x;
                g.y = g.py = y;
            }
    struct roofart_view v = { .ox = a->ox, .oy = a->oy, .cell = c, .st = 1, .rt = 1, .still = true };
    roofart_paint(w, &g, &v);
    for (int y = 1; y < ROOF_ROWS; y++)                     /* where the cells are */
        for (int x = 1; x < ROOF_COLS; x++)
            wlwin_fill(w, a->ox + x * c, a->oy + y * c, 1, 1, 0x7a86b8u);
    int hx = (int)floor((a->px - a->ox) / c), hy = (int)floor((a->py - a->oy) / c);
    if (hx >= 0 && hx < ROOF_COLS && hy >= 0 && hy < ROOF_ROWS) {
        int x = a->ox + hx * c, y = a->oy + hy * c;
        wlwin_fill(w, x, y, c, 1, 0xffffffu);
        wlwin_fill(w, x, y + c - 1, c, 1, 0xffffffu);
        wlwin_fill(w, x, y, 1, c, 0xffffffu);
        wlwin_fill(w, x + c - 1, y, 1, c, 0xffffffu);
    }
    wlwin_fill(w, a->ox, top, W, ED_HUD_H, 0x0a1028u);
    if (hx >= 0 && hx < ROOF_COLS && hy >= 0 && hy < ROOF_ROWS) {     /* where the pointer is, counted as the warning counts */
        char where[32];
        snprintf(where, sizeof(where), tr("col %d   row %d"), hx + 1, hy + 1);
        wlwin_text(w, a->ox + 626, top + 3 + (32 - LM_FONT_H) / 2, where, 1, 0xffffffu, LM_MAX(1, W - 630));
    }
    for (int i = 0; i < NTOOLS; i++) {
        int x, y, bw, bh;
        ed_rect(a, i, &x, &y, &bw, &bh);
        wlwin_round_fill(w, x, y, bw, bh, 6, i == a->tool ? lm_theme.accent : 0x232c55u);
        if (ED_TOOLS[i].c == ROOF_AIR) {
            wlrail_line(w, x + 9, y + 9, x + 23, y + 23, 3, 0xff6b6bu);
            wlrail_line(w, x + 23, y + 9, x + 9, y + 23, 3, 0xff6b6bu);
        } else {
            roofart_icon(w, ED_TOOLS[i].c, x + 6, y + 8, 18);
        }
    }
    char num[16], name[48];
    int ty = top + 40 + (22 - LM_FONT_H) / 2;
    wlwin_text(w, a->ox + 8, ty, tr("Filips"), 1, 0x8f9ac8u, 0);
    wlwin_text(w, a->ox + 152, ty, tr("Every"), 1, 0x8f9ac8u, 0);
    for (int i = 0; i < 4; i++) {
        int x, y, bw, bh;
        ed_rect(a, NTOOLS + i, &x, &y, &bw, &bh);
        wlwin_round_fill(w, x, y, bw, bh, 8, 0x232c55u);
        wlwin_text(w, x + (bw - lm_font_text_width(i % 2 ? "+" : "-")) / 2, ty, i % 2 ? "+" : "-", 1, 0xffffffu, 0);
    }
    snprintf(num, sizeof(num), "%d", a->ed.p.max);
    wlwin_text(w, a->ox + 96 - lm_font_text_width(num) / 2, ty, num, 1, 0xffffffu, 0);
    snprintf(num, sizeof(num), "%d", a->ed.p.every);
    wlwin_text(w, a->ox + 238 - lm_font_text_width(num) / 2, ty, num, 1, 0xffffffu, 0);
    static int slots[ROOFLIST_MAX];
    int count, at = slot_place(a, slots, &count);
    snprintf(name, sizeof(name), "%d/%d", at + 1, LM_MAX(at + 1, count));
    wlwin_text(w, a->ox + 286, ty, name, 1, 0x8f9ac8u, 0);
    int fx, fy, fw, fh;
    ed_rect(a, ED_NAME, &fx, &fy, &fw, &fh);
    wlwin_round_fill(w, fx, fy, fw, fh, 8, a->naming ? lm_theme.accent : 0x232c55u);
    if (a->naming) {
        wlwin_round_fill(w, fx + 1, fy + 1, fw - 2, fh - 2, 7, 0x0a1028u);
        int tw = LM_MIN(lm_font_text_width(a->ed.p.name), fw - 16);
        wlwin_fill(w, fx + 8 + tw + 1, fy + 4, 2, fh - 8, 0xffd43bu);
    }
    wlwin_text(w, fx + 8, ty, a->ed.p.name[0] || a->naming ? a->ed.p.name : tr("Name..."), 1, a->ed.p.name[0] ? 0xffd43bu : 0x6d78a8u, fw - 16);
    int tool = ed_at(a, a->px, a->py);
    const char *line = a->note[0] ? a->note : tool >= 0 && tool < NTOOLS ? tr(ED_TOOLS[tool].name) : editor_verdict(a);
    wlwin_text(w, a->ox + 500, ty, line, 1, 0xbfc7e8u, LM_MAX(1, W - 504));
}

static void ed_paint_at(struct app *a)
{
    int x = (int)floor((a->px - a->ox) / a->cell), y = (int)floor((a->py - a->oy) / a->cell);
    if (roofedit_put(&a->ed, x, y, a->painting == 273 ? ROOF_AIR : ED_TOOLS[a->tool].c)) {
        a->dirty = true;
        a->note[0] = 0;
    }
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
    struct roofart_view v = { .ox = a->ox, .oy = a->oy, .cell = c, .st = t < 0 ? 1 : LM_CLAMP((g->since + t) * roof_rate(g) / (double)ROOF_ACC_STEP, 0.0, 1.0),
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

static void ic_play(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 13; i++)                             /* a triangle pointing right */
        wlwin_fill(w, cx - 5 + i, cy - 8 + (i * 8 + 6) / 13, 1, 17 - 2 * ((i * 8 + 6) / 13), c);
}

static void ic_music(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 7, cy + 2, 7, 5, 2, c);
    wlwin_round_fill(w, cx + 2, cy, 7, 5, 2, c);
    wlwin_fill(w, cx - 2, cy - 6, 2, 11, c);
    wlwin_fill(w, cx + 7, cy - 8, 2, 11, c);
    wlrail_line(w, cx - 1, cy - 6, cx + 8, cy - 8, 2, c);
}

static void ic_sound(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 8, cy - 3, 4, 7, c);
    for (int i = 0; i < 6; i++)
        wlwin_fill(w, cx - 4 + i, cy - 3 - i, 1, 7 + 2 * i, c);
    wlrail_line(w, cx + 5, cy - 4, cx + 7, cy, 2, c);
    wlrail_line(w, cx + 7, cy, cx + 5, cy + 4, 2, c);
}

static void ic_cup(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlwin_round_fill(w, cx - 9, cy - 7, 18, 8, 4, c);      /* the handles */
    wlwin_fill(w, cx - 7, cy - 5, 14, 4, bg);
    wlwin_round_fill(w, cx - 6, cy - 8, 12, 12, 5, c);     /* the bowl */
    wlwin_fill(w, cx - 6, cy - 8, 12, 5, c);
    wlwin_fill(w, cx - 1, cy + 3, 2, 4, c);
    wlwin_fill(w, cx - 5, cy + 6, 10, 3, c);
}

static void ic_list(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = -1; i <= 1; i++) {
        wlwin_fill(w, cx - 8, cy + i * 6 - 1, 3, 3, c);
        wlwin_fill(w, cx - 3, cy + i * 6 - 1, 12, 3, c);
    }
}

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const play_tips[B_COUNT] = { N_("New game  R"), N_("Pause  P"), N_("Previous level"), N_("Next level"), N_("Characters  T"), N_("Level editor  E"), N_("Best players  B"), "", "", "", N_("Music  M"), N_("Sounds  N"), N_("Help  F1") };
    static const char *const ed_tips[B_COUNT] = { "", N_("Try the level  Enter"), N_("Previous level of yours"), N_("Next level of yours"), "", N_("Back to the game  E"), "", N_("Your levels  L"), N_("Undo  Ctrl+Z"), N_("Start afresh"), N_("Music  M"), N_("Sounds  N"), N_("Help  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { wlrail_ic_again, ic_pause, ic_prev, ic_next, NULL, NULL, ic_cup, ic_list, wlrail_ic_undo, wlrail_ic_again, ic_music, ic_sound, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_green, a->editing ? lm_theme.btn_green : lm_theme.btn_amber, lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_purple,
                                     lm_theme.btn_amber, lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_blue, lm_theme.btn_blue, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_green_lit, a->editing ? lm_theme.btn_green_lit : lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_blue_lit, lm_theme.btn_slate_lit,
                                     lm_theme.btn_purple_lit, lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_blue_lit, lm_theme.btn_blue_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++) {
        bool show = a->editing ? i != B_RESTART && i != B_TEXT && i != B_SCORES : i != B_UNDO && i != B_CLEAR && i != B_LIST;
        bool off = (i == B_MUSIC && !a->music) || (i == B_SOUND && !a->sounds);
        L->it[i] = (struct wlrail_item){ .tip = a->editing ? tr(ed_tips[i]) : tr(play_tips[i]), .icon = a->editing && i == B_PAUSE ? ic_play : icons[i],
                                         .text = i == B_HELP ? "?" : i == B_TEXT ? "T" : i == B_EDIT ? "E" : NULL, .base = base[i],
                                         .lite = lite[i], .show = show, .lit = (i == B_TEXT && a->text) || (i == B_EDIT && a->editing), .idle = (i == B_UNDO && !a->ed.n) || off,
                                         .gap = i == B_PREV || i == B_TEXT || i == B_UNDO, .bottom = i == B_HELP || i == B_MUSIC || i == B_SOUND };
    }
}

/* the help card: keys as caps with what they do, and beside them what there is on the roofs */
struct help_key { const char *cap[2], *what; };
struct help_thing { char c; const char *what; };

static const struct help_key KEYS[] = {
    { { N_("Left"), N_("Right") }, N_("walk: once is enough") }, { { N_("Up"), NULL }, N_("climb up") }, { { N_("Down"), NULL }, N_("climb down, or stop") },
    { { N_("Space"), NULL }, N_("jump; arrows steer in the air") }, { { "P", NULL }, "pause" }, { { "R", NULL }, N_("new game") }, { { "-", "+" }, N_("slower, faster") },
    { { "M", "N" }, N_("music, sounds") }, { { "T", NULL }, N_("plain characters") }, { { "E", NULL }, N_("make levels of your own") },
    { { "B", NULL }, N_("the best players") },
};
static const struct help_thing THINGS[] = {
    { ROOF_VANE, N_("get here before the bonus is gone") }, { 'o', N_("Filip: jump over him") }, { ROOF_HATCH, N_("where Filip comes from") },
    { ROOF_DRAIN, N_("where he goes") }, { ROOF_COIN, N_("fish: points") }, { ROOF_LADDER, N_("a jump into one holds on") }, { ROOF_FIRE, N_("hot: keep off") },
    { ROOF_LOOSE, N_("goes once you leave it") }, { ROOF_LINE, N_("a washing line: throws you") }, { ROOF_BOOST, N_("speed boosts: dots say how fast") }, { ROOF_BLOCK, N_("red block: solid") }, { ROOF_BLUE, N_("blue switch: red blocks go") }, { ROOF_RED, N_("red switch: they come back") },
};
static const struct help_key ED_KEYS[] = {
    { { N_("Click"), NULL }, N_("draw (drag too)") }, { { N_("Right"), "button" }, "erase" }, { { "1", "0" }, N_("the first ten tools") }, { { N_("Ctrl+Z"), NULL }, N_("take back") },
    { { N_("Enter"), NULL }, N_("try the level") }, { { "E", NULL }, N_("back to the drawing, or the game") }, { { "L", NULL }, N_("your levels: name, order, delete") }, { { "M", "N" }, N_("music, sounds") },
};
static const char *const ED_STEPS[] = {
    N_("1.  Draw the roofs and walls."),
    N_("2.  Ladders: from the upper floor's"),
    N_("     roof down to the floor below."),
    N_("3.  Put down Tom and the weathervane."),
    N_("4.  Hatches let Filips out, drains"),
    N_("     take them away."),
    N_("5.  Press Enter and try it."),
    "",
    N_("Finished levels are played after"),
    N_("the game's own, in their order."),
};
#define N_OF(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define HELP_W 620
#define HELP_H 450
#define SCORES_H (5 * (LM_FONT_H + 10) + 106)

static void key_cap(struct wlwin *w, int *x, int y, const char *cap)
{
    int tw = LM_MAX(14, lm_font_text_width(cap)) + 12;
    wlwin_round_fill(w, *x, y, tw, 21, 6, lm_theme.text_dim);
    wlwin_round_fill(w, *x + 1, y + 1, tw - 2, 18, 5, lm_theme.bar);
    wlwin_text(w, *x + (tw - lm_font_text_width(cap)) / 2, y + (19 - LM_FONT_H) / 2 + 1, cap, 1, lm_theme.text_bright, 0);
    *x += tw + 4;
}

static void help_keys(struct wlwin *w, int x, int y, const struct help_key *k, int n, int room)
{
    for (int i = 0; i < n; i++, y += 25) {
        int at = x;
        key_cap(w, &at, y, k[i].cap[0]);
        if (k[i].cap[1])
            key_cap(w, &at, y, k[i].cap[1]);
        int tx = LM_MAX(at + 4, x + 110);
        wlwin_text(w, tx, y + (21 - LM_FONT_H) / 2, tr(k[i].what), 1, lm_theme.text, LM_MAX(1, x + room - tx));
    }
}

static void paint_help(struct app *a, const struct wlcard *c)
{
    struct wlwin *w = &a->win;
    int x = c->x + WLCARD_PAD, half = (c->w - 3 * WLCARD_PAD) / 2, rx = x + half + WLCARD_PAD, y = c->y + 40;
    wlwin_text_bold(w, x, y, a->editing ? tr("Drawing") : tr("Keys"), 1, lm_theme.accent, half);
    wlwin_text_bold(w, rx, y, a->editing ? tr("A level of your own") : tr("On the roofs"), 1, lm_theme.accent, half);
    y += LM_FONT_H + 8;
    wlwin_fill(w, rx - WLCARD_PAD / 2, c->y + 40, 1, c->h - 96, lm_theme.text_dim);
    if (a->editing) {
        help_keys(w, x, y, ED_KEYS, N_OF(ED_KEYS), half);
        for (int i = 0; i < N_OF(ED_STEPS); i++)
            wlwin_text(w, rx, y + 3 + i * 23, tr(ED_STEPS[i]), 1, lm_theme.text, half);
        return;
    }
    help_keys(w, x, y, KEYS, N_OF(KEYS), half);
    for (int i = 0; i < N_OF(THINGS); i++) {
        int ty = y + i * 28;
        wlwin_round_fill(w, rx, ty - 2, 30, 26, 6, 0x5a6796u);
        roofart_icon(w, THINGS[i].c, rx + 6, ty + 3, 18);
        wlwin_text(w, rx + 40, ty + (21 - LM_FONT_H) / 2, tr(THINGS[i].what), 1, lm_theme.text, half - 40);
    }
}

/* the score table on a card: what Game over shows, to be looked at any time */
static void paint_scores(struct app *a, const struct wlcard *c)
{
    struct wlwin *w = &a->win;
    int row = LM_FONT_H + 10, x = c->x + WLCARD_PAD, right = c->x + c->w - WLCARD_PAD, y = c->y + 46;
    for (int i = 0; i < 5; i++, y += row) {
        uint32_t rgb = a->top[i] ? lm_theme.text : lm_theme.text_dim;
        char line[32];
        snprintf(line, sizeof(line), "%d.", i + 1);
        wlwin_text(w, x, y, line, 1, rgb, 0);
        wlwin_text(w, x + 32, y, !a->top[i] ? "- - -" : a->top_name[i][0] ? a->top_name[i] : tr("Tom"), 1, rgb, c->w - 2 * WLCARD_PAD - 130);
        if (a->top[i]) {
            snprintf(line, sizeof(line), "%d", a->top[i]);
            wlwin_text(w, right - wlwin_text_sized_w(w, line, 1.0, false), y, line, 1, rgb, 0);
        }
    }
}

static int card_buttons(const struct app *a, const char **labels, uint32_t *cols)
{
    labels[0] = tr("Close");
    cols[0] = lm_theme.btn_grey;
    if (a->prompt == P_DONE && a->index >= 0) {
        labels[1] = tr("Next level");
    } else if (a->prompt == P_DONE) {
        labels[1] = tr("New game");
    } else {
        return 1;
    }
    cols[1] = lm_theme.btn_green;
    return 2;
}

static void card_rect(const struct app *a, struct wlcard *c)
{
    c->w = LM_MIN(a->prompt == P_HELP ? HELP_W : 360, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? HELP_H : a->prompt == P_SCORES ? SCORES_H : 130, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

/* "paused" and "game over" are written on the picture itself; the other questions are cards */
static bool on_picture(const struct app *a) { return a->prompt == P_PAUSE || a->prompt == P_OVER; }

static void centred(struct app *a, int y, const char *text, double size, bool bold, uint32_t rgb)
{
    struct wlwin *w = &a->win;
    int x = a->ox + (a->cell * ROOF_COLS - wlwin_text_sized_w(w, text, size, bold)) / 2;
    wlwin_text_sized(w, x + 2, y + 2, text, size, bold, 0x05081au, 0);
    wlwin_text_sized(w, x, y, text, size, bold, rgb, 0);
}

static void text_at(struct app *a, int x, int y, const char *text, double size, bool bold, uint32_t rgb, int max_w)
{
    wlwin_text_sized(&a->win, x, y, text, size, bold, rgb, max_w);
}

/* the end of a game: a box on the picture with the score table, where the player writes their name */
static void paint_over(struct app *a)
{
    struct wlwin *w = &a->win;
    int W = a->cell * ROOF_COLS, H = a->cell * ROOF_ROWS, row = LM_FONT_H + 10;
    int bw = LM_MIN(430, W - 20), bh = LM_FONT_H * 6 + 5 * row + 62;
    int x = a->ox + (W - bw) / 2, y = a->oy + LM_MAX(0, (H - bh) / 2);
    char line[80];
    wlwin_shade(w, a->ox, a->oy, W, H, 0x05081au, 110);
    wlwin_round_fill(w, x - 3, y - 3, bw + 6, bh + 6, 18, 0xffd43bu);
    wlwin_round_fill(w, x, y, bw, bh, 15, 0x0f1638u);
    centred(a, y + 10, tr("GAME OVER"), 2.4, true, 0xff6b6bu);
    int ty = y + 14 + LM_FONT_H * 12 / 5;
    snprintf(line, sizeof(line), tr("Your score %d"), a->g.score);
    centred(a, ty, line, 1.3, true, 0xffffffu);
    ty += LM_FONT_H * 2 + 2;
    wlwin_fill(w, x + 24, ty - 8, bw - 48, 1, 0x39457cu);
    for (int i = 0; i < 5; i++, ty += row) {
        bool mine = a->entry == i + 1;
        uint32_t rgb = mine ? 0xffd43bu : a->top[i] ? 0xdfe5ffu : 0x5a6498u;
        if (mine)
            wlwin_round_fill(w, x + 18, ty - 4, bw - 36, row - 2, 8, 0x283266u);
        snprintf(line, sizeof(line), "%d.", i + 1);
        text_at(a, x + 30, ty, line, 1.0, mine, rgb, 0);
        const char *name = !a->top[i] ? "- - -" : a->top_name[i][0] || mine ? a->top_name[i] : tr("Tom");
        text_at(a, x + 62, ty, name, 1.0, mine, rgb, bw - 160);
        if (mine) {
            int cx = x + 62 + LM_MIN(wlwin_text_sized_w(w, name, 1.0, true), bw - 160);
            wlwin_fill(w, cx + 2, ty, 2, LM_FONT_H, 0xffffffu);
        }
        if (a->top[i]) {
            snprintf(line, sizeof(line), "%d", a->top[i]);
            text_at(a, x + bw - 30 - wlwin_text_sized_w(w, line, 1.0, mine), ty, line, 1.0, mine, rgb, 0);
        }
    }
    centred(a, ty + 10, a->entry ? tr("Type your name, then Enter") : tr("Enter or click: new game"), 1.0, false, 0xbfc7e8u);
}

static void paint_banner(struct app *a)
{
    if (a->editing)
        return;
    if (a->prompt == P_PAUSE) {
        int y = a->oy + a->cell * ROOF_ROWS / 3;
        wlwin_shade(&a->win, a->ox, a->oy, a->cell * ROOF_COLS, a->cell * ROOF_ROWS, 0x05081au, 120);
        centred(a, y, tr("PAUSED"), 3.0, true, 0xffd43bu);
        centred(a, y + LM_FONT_H * 3 + 16, tr("P or click: continue"), 1.2, false, 0xbfc7e8u);
    } else if (a->g.over) {
        paint_over(a);
    }
}

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    card_rect(a, &c);
    const char *title = a->editing ? tr("Making a level") : a->prompt == P_DONE ? tr("Level done!") : a->prompt == P_SCORES ? tr("Best players") : tr("How to play");
    wlcard_frame(w, &c, c.w, c.h, title, lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (a->prompt == P_HELP) {
        paint_help(a, &c);
    } else if (a->prompt == P_SCORES) {
        paint_scores(a, &c);
    } else {
        char line[80];
        snprintf(line, sizeof(line), tr("Score %d   Best %d"), a->g.score, a->best);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    const char *labels[2];
    uint32_t cols[2];
    int nb = card_buttons(a, labels, cols);
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

/* ---- the list of one's own levels ---- */

#define THUMB 8                             /* pixels to a cell in the small picture */
#define LIST_ROW (ROOF_ROWS * THUMB + 14)
enum { L_NEW, L_RENAME, L_COPY, L_DELETE, L_UP, L_DOWN, L_NAME, L_DATE, L_CLOSE, L_OPEN, L_COUNT };

struct list_at {
    struct wlcard c;
    struct wlsbar bar;
    int x, y, w, rows;                      /* the rows: where, how wide, how many show */
};

static void list_layout(struct app *a, struct list_at *g)
{
    g->c.w = LM_MIN(660, a->win.bw - 16);
    g->c.h = LM_MIN(720, a->win.bh - 16);
    wlcard_center(&a->win, &g->c);
    g->x = g->c.x + WLCARD_PAD;
    g->y = g->c.y + 42;
    g->rows = LM_MAX(1, (g->c.h - 42 - 2 * (WLCARD_BTN_H + 8) - WLCARD_PAD) / LIST_ROW);
    g->w = g->c.w - 2 * WLCARD_PAD;
    g->c.h = 42 + g->rows * LIST_ROW + 2 * (WLCARD_BTN_H + 8) + WLCARD_PAD;     /* no empty strip under the rows */
    wlcard_center(&a->win, &g->c);
    g->x = g->c.x + WLCARD_PAD;
    g->y = g->c.y + 42;
    a->ltop = LM_CLAMP(a->ltop, 0, LM_MAX(0, a->nlist - g->rows));
    g->bar = (struct wlsbar){ g->x + g->w - wlsbar_w(), g->y, wlsbar_w(), g->rows * LIST_ROW, a->nlist, g->rows, a->ltop };
    if (wlsbar_on(&g->bar))
        g->w -= wlsbar_w() + 4;
}

static void list_btn_rect(const struct list_at *g, int i, int *x, int *y, int *w, int *h)
{
    *h = WLCARD_BTN_H;
    *w = i <= L_DOWN ? (g->c.w - 2 * WLCARD_PAD - 5 * 8) / 6 : WLCARD_BTN_W;
    *y = g->c.y + g->c.h - WLCARD_PAD - WLCARD_BTN_H - (i <= L_DOWN ? WLCARD_BTN_H + 8 : 0);
    if (i <= L_DOWN)
        *x = g->c.x + WLCARD_PAD + i * (*w + 8);
    else if (i <= L_DATE)
        *x = g->c.x + WLCARD_PAD + (i - L_NAME) * (*w + 40 + 8), *w += 40;
    else
        *x = g->c.x + g->c.w - WLCARD_PAD - (L_COUNT - i) * WLCARD_BTN_W - (L_OPEN - i) * 8;
}

static bool list_btn_live(const struct app *a, int i)
{
    if (i == L_NEW || i == L_CLOSE)
        return true;
    if (!a->nlist)
        return false;
    return (i != L_UP || a->sel > 0) && (i != L_DOWN || a->sel < a->nlist - 1);
}

static void list_show_sel(struct app *a)
{
    struct list_at g;
    list_layout(a, &g);
    if (a->sel < a->ltop)
        a->ltop = a->sel;
    else if (a->sel >= a->ltop + g.rows)
        a->ltop = a->sel - g.rows + 1;
}

/* read the list again and choose the level in `slot` */
static void list_read(struct app *a, int slot)
{
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    a->nlist = rooflist_load(dir, a->list, ROOFLIST_MAX);
    a->sel = LM_CLAMP(a->sel, 0, LM_MAX(0, a->nlist - 1));
    for (int i = 0; i < a->nlist; i++)
        if (a->list[i].slot == slot)
            a->sel = i;
    list_show_sel(a);
    a->win.redraw = true;
}

static void list_open_card(struct app *a)
{
    slot_save(a);
    a->naming = false;
    a->lrename = a->lsure = false;
    a->ldrag = a->lgrab = a->lclick = -1;
    a->sel = a->ltop = 0;
    open_prompt(a, P_LEVELS);
    list_read(a, a->slot);
}

/* back to the drawing, of the level in `slot` (-1: the one that was there, or the first when it is gone) */
static void list_close(struct app *a, int slot)
{
    a->prompt = P_NONE;
    a->lrename = false;
    bool there = false;
    for (int i = 0; i < a->nlist; i++)
        there |= a->list[i].slot == a->slot;
    if (slot >= 0)
        a->slot = slot;
    else if (!there && a->nlist)
        a->slot = a->list[0].slot;
    slot_load(a, NULL);
}

static void list_order_saved(struct app *a)
{
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    rooflist_save_order(dir, a->list, a->nlist);
}

static void list_move(struct app *a, int to)
{
    if (to < 0 || to >= a->nlist || to == a->sel)
        return;
    rooflist_move(a->list, a->nlist, a->sel, to);
    a->sel = to;
    list_order_saved(a);
    list_show_sel(a);
}

static void list_do(struct app *a, int what)
{
    if (!list_btn_live(a, what))
        return;
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    struct rooflist_item *it = a->nlist ? &a->list[a->sel] : NULL;
    bool sure = a->lsure;
    a->lsure = a->lrename = false;
    a->win.redraw = true;
    switch (what) {
    case L_NEW: {
        int slot = rooflist_free_slot(dir);
        if (slot < 0)
            break;
        a->slot = slot;
        roofedit_new(&a->ed);
        a->dirty = true;
        slot_save(a);
        list_read(a, -1);
        list_close(a, slot);
        break;
    }
    case L_RENAME:
        a->lrename = true;
        snprintf(a->lname, sizeof(a->lname), "%s", it->name);
        break;
    case L_COPY: {
        int slot = rooflist_free_slot(dir), after = a->sel + 1;
        if (rooflist_copy(dir, it->slot, slot))
            break;
        char name[ROOF_NAME_MAX];
        if (it->name[0] && strlen(it->name) + 6 < sizeof(name)) {
            snprintf(name, sizeof(name), "%.*s copy", ROOF_NAME_MAX - 6, it->name);
            rooflist_rename(dir, slot, name);
        }
        list_read(a, slot);
        rooflist_move(a->list, a->nlist, a->sel, LM_MIN(after, a->nlist - 1));
        a->sel = LM_MIN(after, a->nlist - 1);
        list_order_saved(a);
        list_show_sel(a);
        break;
    }
    case L_DELETE:
        if (!sure) {
            a->lsure = true;
            break;
        }
        if (!rooflist_delete(dir, it->slot)) {
            list_read(a, -1);
            list_order_saved(a);
        }
        break;
    case L_UP: list_move(a, a->sel - 1); break;
    case L_DOWN: list_move(a, a->sel + 1); break;
    case L_NAME:
    case L_DATE: {
        int slot = it->slot;
        rooflist_sort(a->list, a->nlist, what == L_DATE);
        list_order_saved(a);
        list_read(a, slot);
        break;
    }
    case L_CLOSE: list_close(a, -1); break;
    case L_OPEN: list_close(a, it->slot); break;
    }
}

static void list_renamed(struct app *a, bool keep)
{
    a->lrename = false;
    a->win.redraw = true;
    if (!keep || !a->nlist)
        return;
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    int slot = a->list[a->sel].slot;
    rooflist_rename(dir, slot, a->lname);
    list_read(a, slot);
}

/* the level seen from far, in the game's own shapes so that a fish is a fish and a ladder a ladder */
static void list_thumb(struct wlwin *w, const struct rooflist_item *it, int x, int y)
{
    wlwin_fill(w, x - 1, y - 1, ROOF_COLS * THUMB + 2, ROOF_ROWS * THUMB + 2, 0x4a5688u);        /* a rim */
    wlwin_fill(w, x, y, ROOF_COLS * THUMB, ROOF_ROWS * THUMB, 0x0a1028u);
    for (int solid = 1; solid >= 0; solid--)                /* the roofs first, what is on them over them */
        for (int j = ROOF_ROWS - 1; j >= 0; j--)
            for (int i = 0; i < ROOF_COLS; i++) {
                char c = it->cell[j][i];
                if (c != ROOF_AIR && (c == ROOF_TILE || c == ROOF_WALL || c == ROOF_LOOSE) == solid)
                    roofart_icon(w, c, x + i * THUMB, y + j * THUMB, THUMB);
            }
}

static void paint_levels(struct app *a)
{
    struct wlwin *w = &a->win;
    struct list_at g;
    list_layout(a, &g);
    wlcard_frame(w, &g.c, g.c.w, g.c.h, tr("Your levels"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    if (!a->nlist)
        wlwin_text(w, g.x, g.y + 12, tr("No levels yet: New makes one."), 1, lm_theme.text_dim, g.w);
    for (int k = 0; k < g.rows && a->ltop + k < a->nlist; k++) {
        int i = a->ltop + k, y = g.y + k * LIST_ROW;
        const struct rooflist_item *it = &a->list[i];
        bool sel = i == a->sel;
        if (sel)
            wlwin_round_fill(w, g.x, y + 1, g.w, LIST_ROW - 2, 10, 0x2c3a75u);
        list_thumb(w, it, g.x + 8, y + 7);
        int tx = g.x + 8 + ROOF_COLS * THUMB + 16, ty = y + LIST_ROW / 2 - LM_FONT_H - 4, tw = g.w - (tx - g.x) - 8;
        uint32_t ink = sel ? 0xffffffu : lm_theme.text;
        char line[ROOF_NAME_MAX + 24];
        if (sel && a->lrename) {
            wlwin_round_fill(w, tx - 4, ty - 3, tw, LM_FONT_H + 6, 6, 0x0a1028u);
            wlwin_text(w, tx, ty, a->lname, 1, 0xffd43bu, tw - 12);
            wlwin_fill(w, tx + LM_MIN(wlwin_text_sized_w(w, a->lname, 1.0, false), tw - 14) + 1, ty, 2, LM_FONT_H, 0xffffffu);
        } else {
            if (it->name[0])
                snprintf(line, sizeof(line), "%d.  %s", i + 1, it->name);
            else
                snprintf(line, sizeof(line), tr("%d.  (no name, level-%d)"), i + 1, it->slot + 1);
            wlwin_text(w, tx, ty, line, 1, ink, tw);
        }
        wlwin_text(w, tx, ty + LM_FONT_H + 8, it->ready ? tr("ready") : it->why, 1, it->ready ? 0x51cf66u : 0xffa94du, tw);
    }
    wlsbar_paint(w, &g.bar, a->lgrab >= 0);
    static const char *const LABEL[L_COUNT] = { N_("New"), N_("Rename"), N_("Copy"), N_("Delete"), N_("Up"), N_("Down"), N_("Sort by name"), N_("Sort by date"), N_("Close"), N_("Open") };
    for (int i = 0; i < L_COUNT; i++) {
        int x, y, bw, bh;
        list_btn_rect(&g, i, &x, &y, &bw, &bh);
        uint32_t col = !list_btn_live(a, i) ? 0x3a4260u : i == L_OPEN || i == L_NEW ? lm_theme.btn_green : i == L_DELETE ? lm_theme.btn_rose :
                       i == L_CLOSE ? lm_theme.btn_grey : lm_theme.btn_blue;
        wlcard_drop(w, x, y, bw, bh, col, a->pc_hover == i, a->pc_down == i, i == L_DELETE && a->lsure ? tr("Sure?") : LABEL[i], lm_theme.on_colour);
    }
}

static void list_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct list_at g;
    list_layout(a, &g);
    struct wlwin *w = &a->win;
    w->redraw = true;
    if (op == LM_WL_POINTER_EVT_AXIS) {
        if (args[1].u == 0)
            a->ltop = LM_CLAMP(a->ltop + (args[2].f > 0 ? 1 : -1), 0, LM_MAX(0, a->nlist - g.rows));
        return;
    }
    int b = -1;
    for (int i = 0; i < L_COUNT; i++) {
        int x, y, bw, bh;
        list_btn_rect(&g, i, &x, &y, &bw, &bh);
        if (a->px >= x && a->px < x + bw && a->py >= y && a->py < y + bh)
            b = i;
    }
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->lgrab >= 0) {
            a->ltop = wlsbar_drag(&g.bar, a->py, a->lgrab);
        } else if (a->ldrag >= 0 && a->nlist) {                 /* the row goes with the pointer */
            int k = (int)floor((a->py - g.y) / LIST_ROW), to = LM_CLAMP(a->ltop + k, 0, a->nlist - 1);
            if (to != a->sel) {
                rooflist_move(a->list, a->nlist, a->sel, to);
                a->sel = to;
                a->lmoved = true;
                list_show_sel(a);
            }
        } else if (!wlcard_drag_motion(w, &g.c, a->px, a->py)) {
            a->pc_hover = b;
        }
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON || args[2].u != 272)
        return;
    if (args[3].u != 1) {
        wlcard_drag_release(w);
        a->lgrab = -1;
        if (a->ldrag >= 0 && a->lmoved)
            list_order_saved(a);
        a->ldrag = -1;
        int down = a->pc_down;
        a->pc_down = -1;
        if (down >= 0 && down == b)
            list_do(a, b);
        return;
    }
    if (b >= 0) {
        a->pc_down = b;
        return;
    }
    int top = a->ltop, hit = wlsbar_press(&g.bar, a->px, a->py, &top, &a->lgrab);
    if (hit) {
        a->ltop = top;
        if (hit == 2)
            a->lgrab = -1;
        return;
    }
    if (wlcard_drag_press(w, &g.c, a->px, a->py))
        return;
    int k = a->py >= g.y ? (int)((a->py - g.y) / LIST_ROW) : -1;
    if (a->px >= g.x && a->px < g.x + g.w && k >= 0 && k < g.rows && a->ltop + k < a->nlist) {
        int i = a->ltop + k;
        if (a->lrename && i != a->sel)
            list_renamed(a, true);
        bool twice = a->lclick == i && now_ms() - a->lclick_ms <= lm_metrics.double_click_ms;
        a->sel = a->ldrag = i;
        a->lmoved = a->lsure = false;
        a->lclick = i;
        a->lclick_ms = now_ms();
        if (twice && !a->lrename) {
            a->ldrag = -1;
            list_do(a, L_OPEN);
        }
        return;
    }
    if (!wlcard_has(&g.c, (int)a->px, (int)a->py))
        list_do(a, L_CLOSE);
}

static void list_key(struct app *a, uint32_t ks, char c, const char *txt, int tl)
{
    bool ctrl = a->win.mods & LM_MOD_CTRL;
    a->win.redraw = true;
    if (a->lrename) {
        size_t n = strlen(a->lname);
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            list_renamed(a, true);
        } else if (ks == LM_KS_Escape) {
            list_renamed(a, false);
        } else if (ks == LM_KS_BackSpace) {
            while (n && ((unsigned char)a->lname[--n] & 0xc0) == 0x80)
                ;
            a->lname[n] = 0;
        } else if (tl > 0 && (unsigned char)txt[0] >= 0x20 && txt[0] != 0x7f && !ctrl && n + (size_t)tl < ROOF_NAME_MAX) {
            memcpy(a->lname + n, txt, (size_t)tl);
            a->lname[n + (size_t)tl] = 0;
        }
        return;
    }
    if (ks != LM_KS_Delete)
        a->lsure = false;
    if (ks == LM_KS_Escape || c == 'l') {
        list_do(a, L_CLOSE);
    } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
        list_do(a, L_OPEN);
    } else if (ks == LM_KS_Up || ks == LM_KS_Down) {
        int to = LM_CLAMP(a->sel + (ks == LM_KS_Up ? -1 : 1), 0, LM_MAX(0, a->nlist - 1));
        if (ctrl) {
            list_move(a, to);
        } else {
            a->sel = to;
            list_show_sel(a);
        }
    } else if (ks == LM_KS_F1 + 1) {                        /* F2 */
        list_do(a, L_RENAME);
    } else if (ks == LM_KS_Delete) {
        list_do(a, L_DELETE);
    } else if (c == 'n') {
        list_do(a, L_NEW);
    } else if (c == 'd') {
        list_do(a, L_COPY);
    } else if (c == 'q' && ctrl) {
        a->win.running = false;
    }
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
    fprintf(f, "grid %d %d %d\n", a->ox, a->oy, a->cell);
    if (a->editing)
        for (int i = 0; i <= ED_NAME; i++) {
            int x, y, bw, bh;
            ed_rect(a, i, &x, &y, &bw, &bh);
            fprintf(f, "lev %d %d %d %d %d\n", i, x, y, bw, bh);
        }
    fprintf(f, "state edit=%d tool=%d slot=%d level=%d x=%d y=%d lives=%d score=%d won=%d over=%d prompt=%d text=%d barrels=%d speed=%d entry=%d\n", a->editing, a->tool, a->slot + 1, a->index + 1, a->g.x, a->g.y, a->g.lives, a->g.score,
            a->g.won, a->g.over, (int)a->prompt, a->text, barrels, a->speed, a->entry);
    if (a->prompt == P_LEVELS) {
        struct list_at g;
        list_layout(a, &g);
        for (int i = 0; i < a->nlist; i++)
            fprintf(f, "own%d %d %d %d %d\n", i, a->list[i].slot + 1, a->list[i].ready, a->sel == i, a->ltop);
        fprintf(f, "rows %d %d %d %d\n", g.x, g.y, g.w, LIST_ROW);
        for (int i = 0; i < L_COUNT; i++) {
            int x, y, bw, bh;
            list_btn_rect(&g, i, &x, &y, &bw, &bh);
            fprintf(f, "lbtn %d %d %d %d %d\n", i, x, y, bw, bh);
        }
    } else if (a->prompt != P_NONE && !on_picture(a)) {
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
    if (a->editing)
        paint_editor(a);
    else
        paint_world(a, t);
    if (!a->editing)
        paint_hud(a);
    struct wlrail L;
    rails(a, &L);
    wlrail_paint(w, &L, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    paint_banner(a);
    if (a->prompt == P_LEVELS)
        paint_levels(a);
    else if (a->prompt != P_NONE && !on_picture(a))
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

static void toggle_sound(struct app *a, int i)
{
    if (i == B_MUSIC)
        a->music = !a->music;
    else
        a->sounds = !a->sounds;
    conf_save(a);
    a->win.redraw = true;
}

static void press_button(struct app *a, int i)
{
    if (i == B_MUSIC || i == B_SOUND) {
        toggle_sound(a, i);
        return;
    }
    if (a->editing) {
        switch (i) {
        case B_PAUSE: editor_try(a); break;
        case B_PREV:
        case B_NEXT: {
            slot_save(a);
            static int slots[ROOFLIST_MAX];
            int count, at = slot_place(a, slots, &count), n = LM_MIN(count + 1, MAX_SLOTS);     /* one new, empty one after the last */
            char dir[PATH_MAX];
            levels_dir(dir, sizeof(dir));
            at = (at + (i == B_NEXT ? 1 : n - 1)) % n;
            int fresh = at < count ? slots[at] : rooflist_free_slot(dir);
            if (fresh >= 0)
                a->slot = fresh;
            slot_load(a, NULL);
            break;
        }
        case B_EDIT: editor_close(a); break;
        case B_LIST: list_open_card(a); break;
        case B_UNDO:
            if (roofedit_undo(&a->ed)) {
                a->dirty = true;
                slot_save(a);
            }
            break;
        case B_CLEAR:
            roofedit_mark(&a->ed);
            {
                static struct roofedit fresh;
                roofedit_new(&fresh);
                a->ed.p = fresh.p;
            }
            a->dirty = true;
            slot_save(a);
            break;
        case B_HELP: open_prompt(a, P_HELP); break;
        default: break;
        }
        a->win.redraw = true;
        return;
    }
    switch (i) {
    case B_EDIT: editor_open(a); break;
    case B_RESTART: go_level(a, a->index, true); break;
    case B_PAUSE:
        if (a->prompt == P_PAUSE)
            resume(a);
        else if (playing(a))
            open_prompt(a, P_PAUSE);
        break;
    case B_PREV: if (a->index >= 0) go_level(a, a->index + levels(a) - 1, true); break;
    case B_NEXT: if (a->index >= 0) go_level(a, a->index + 1, true); break;
    case B_TEXT: a->text = !a->text; break;
    case B_HELP: open_prompt(a, P_HELP); break;
    case B_SCORES:
        entry_done(a);                                      /* a name being typed is taken as it stands */
        open_prompt(a, P_SCORES);
        break;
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
    if (a->prompt == P_LEVELS) {
        list_pointer(a, op, args);
        return;
    }
    if (on_picture(a) && op == LM_WL_POINTER_EVT_BUTTON && args[2].u == 272 && args[3].u == 1 && a->px >= a->ox && a->py >= a->oy) {
        if (a->entry)                                       /* a click on the picture; the buttons at the side work as ever */
            entry_done(a);
        else
            card_accept(a, a->prompt == P_OVER ? 1 : 0);
        w->redraw = true;
        return;
    }
    if (a->prompt != P_NONE && !on_picture(a)) {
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
    if (a->editing) {                                       /* drawing: a stroke is one step of undo, saved when it ends */
        if (op == LM_WL_POINTER_EVT_MOTION) {
            if (a->painting)
                ed_paint_at(a);
            w->redraw = true;
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u != 1 && a->painting && args[2].u == (uint32_t)a->painting) {
            a->painting = 0;
            slot_save(a);
            w->redraw = true;
        } else if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 1 && (args[2].u == 272 || args[2].u == 273) && wlrail_at(&L, a->px, a->py) < 0) {
            int i = ed_at(a, a->px, a->py);
            if (i >= 0 && args[2].u == 272) {
                ed_press(a, i);
            } else if (i < 0 && a->px >= a->ox && a->py >= a->oy) {
                roofedit_mark(&a->ed);
                a->naming = false;
                a->painting = (int)args[2].u;
                ed_paint_at(a);
            }
            w->redraw = true;
            return;
        }
    }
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
    if (a->prompt == P_LEVELS) {
        list_key(a, ks, c, txt, tl);
        return;
    }
    if (a->naming && a->editing && a->prompt == P_NONE) {
        char *name = a->ed.p.name;
        size_t n = strlen(name);
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Escape) {
            a->naming = false;
        } else if (ks == LM_KS_BackSpace) {
            while (n && ((unsigned char)name[--n] & 0xc0) == 0x80)      /* the whole letter, not a byte of it */
                ;
            name[n] = 0;
        } else if (tl > 0 && (unsigned char)txt[0] >= 0x20 && txt[0] != 0x7f && !(w->mods & LM_MOD_CTRL) && n + (size_t)tl < ROOF_NAME_MAX) {
            memcpy(name + n, txt, (size_t)tl);
            name[n + (size_t)tl] = 0;
        }
        a->dirty = true;
        slot_save(a);
        return;
    }
    if (a->entry && a->prompt == P_OVER) {
        char *name = a->top_name[a->entry - 1];
        size_t n = strlen(name);
        if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || ks == LM_KS_Escape) {
            entry_done(a);
        } else if (ks == LM_KS_BackSpace) {
            while (n && ((unsigned char)name[--n] & 0xc0) == 0x80)      /* the whole letter, not a byte of it */
                ;
            name[n] = 0;
            a->entry_old = false;
        } else if (tl > 0 && (unsigned char)txt[0] >= 0x20 && txt[0] != 0x7f && !(w->mods & LM_MOD_CTRL)) {
            if (a->entry_old)
                n = 0;
            a->entry_old = false;
            if (n + (size_t)tl < PLAYER_MAX) {
                memcpy(name + n, txt, (size_t)tl);
                name[n + (size_t)tl] = 0;
            }
        }
        return;
    }
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape || (c == 'p' && a->prompt == P_PAUSE) || (c == 'b' && a->prompt == P_SCORES))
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
        toggle_sound(a, c == 'm' ? B_MUSIC : B_SOUND);
        return;
    }
    if (a->editing) {
        if (w->mods & LM_MOD_CTRL) {
            if (c == 'z')
                press_button(a, B_UNDO);
            else if (c == 'q')
                w->running = false;
        } else if (c >= '0' && c <= '9') {
            a->tool = c == '0' ? 9 : c - '1';
        } else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter) {
            editor_try(a);
        } else if (c == 'l') {
            list_open_card(a);
        } else if (c == 'e' || ks == LM_KS_Escape) {
            editor_close(a);
        } else if (ks == LM_KS_F1) {
            press_button(a, B_HELP);
        }
        return;
    }
    if (c == 'e' && !(w->mods & LM_MOD_CTRL)) {
        editor_open(a);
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
    } else if (c == 'b') {
        press_button(a, B_SCORES);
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
    static struct roofedit ed;
    static char text[ROOFEDIT_TEXT_MAX], again[ROOFEDIT_TEXT_MAX];
    roofedit_new(&ed);
    roofedit_text(&ed, text);
    CHECK(!roof_level_parse(&lv, text, err, sizeof(err)) && roof_reachable(&lv, err, sizeof(err)), "a fresh page plays: %s", err);
    roofedit_mark(&ed);
    CHECK(roofedit_put(&ed, 5, 5, ROOF_START) && !roofedit_put(&ed, 5, 5, ROOF_TILE), "Tom's place moves and is not drawn over");
    CHECK(ed.p.cell[ROOF_ROWS - 2][2] == ROOF_AIR, "there is one of it");
    for (int i = 0; i < ROOF_MAX_HATCHES; i++)
        CHECK(roofedit_put(&ed, i, 0, ROOF_HATCH), "hatch %d", i);
    CHECK(!roofedit_put(&ed, 9, 0, ROOF_HATCH), "a hatch too many");
    CHECK(roofedit_undo(&ed), "undo");
    roofedit_text(&ed, again);
    CHECK(!strcmp(text, again), "undo gives the page back");
    for (int i = 0; i < NLEVELS; i++) {
        CHECK(!roofedit_load(&ed, ROOF_LEVELS[i].text, err, sizeof(err)), "level %d into the editor: %s", i + 1, err);
        roofedit_text(&ed, text);
        static struct roof_level back;
        CHECK(!roof_level_parse(&back, text, err, sizeof(err)) && !roof_level_parse(&lv, ROOF_LEVELS[i].text, err, sizeof(err)) && !memcmp(&back, &lv, sizeof(lv)),
              "level %d comes out of the editor as it went in", i + 1);
    }
    {
        static const char FLAT[] = "..........\n..........\n....S...&.\n==========\n";
        static struct roof_game jg;
        CHECK(!roof_level_parse(&lv, FLAT, err, sizeof(err)), "%s", err);
        roof_start(&jg, &lv, 1);
        int x0 = jg.x;
        roof_move(&jg, (struct roof_keys){ .jump = true });
        CHECK(jg.x == x0 && jg.jump, "a jump straight up");
        roof_move(&jg, (struct roof_keys){ .left = true });
        CHECK(jg.x == x0 - 1 && jg.face == -1, "left in the air goes left (%d, %d)", jg.x, x0);
        roof_move(&jg, (struct roof_keys){ .right = true });
        CHECK(jg.x == x0 && jg.face == 1, "and right turns him back");
    }
    CHECK(roofedit_load(&ed, "nonsense\n", err, sizeof(err)) < 0, "nonsense is refused");
    /* a floor just under the top of the picture: a jump from it must not leave the picture (the search once wrote outside its table) */
    {
        static char top[ROOF_ROWS * (ROOF_COLS + 1) + 1];
        int n = 0;
        for (int y = 0; y < ROOF_ROWS; y++)
            n += snprintf(top + n, sizeof(top) - (size_t)n, "%s\n", y == 1 ? "S.............................&" : y == 2 ? "================================" : "");
        CHECK(!roof_level_parse(&lv, top, err, sizeof(err)) && roof_reachable(&lv, err, sizeof(err)), "a floor at the top: %s", err);
        roof_start(&g, &lv, 1);
        for (int i = 0; i < 6; i++) {
            roof_move(&g, (struct roof_keys){ .right = true, .jump = !i });
            CHECK(g.y >= 0, "a jump left the picture");
        }
    }
    {   /* the list of one's own levels: order, names, copies, deleting */
        char dir[] = "/tmp/mellagui-rooflist-XXXXXX", path[PATH_MAX];
        static struct rooflist_item it[8];
        CHECK(mkdtemp(dir), "a folder for the list");
        for (int i = 0; i < 3; i++) {
            snprintf(path, sizeof(path), "%s/level-%d.txt", dir, i + 1);
            FILE *f = fopen(path, "w");
            fprintf(f, "@name %s\n%s", i == 0 ? "beta" : i == 1 ? "no vane" : "Alpha", i == 1 ? "..S..\n=====\n" : "..S.&\n=====\n");
            fclose(f);
        }
        int n = rooflist_load(dir, it, 8);
        CHECK(n == 3 && it[0].slot == 0 && it[0].ready && !it[1].ready, "three levels, the second not finished (%d)", n);
        rooflist_sort(it, n, false);
        CHECK(it[0].slot == 2 && it[1].slot == 0 && it[2].slot == 1, "by name, the unfinished last");
        rooflist_move(it, n, 2, 0);
        rooflist_save_order(dir, it, n);
        CHECK(rooflist_load(dir, it, 8) == 3 && it[0].slot == 1 && it[1].slot == 2 && it[2].slot == 0, "the order is kept");
        CHECK(rooflist_free_slot(dir) == 3 && !rooflist_copy(dir, 0, 3) && !rooflist_rename(dir, 3, "gamma"), "a copy and its name");
        n = rooflist_load(dir, it, 8);
        CHECK(n == 4 && it[3].slot == 3 && !strcmp(it[3].name, "gamma") && it[3].ready, "the copy follows");
        CHECK(!rooflist_delete(dir, 3) && rooflist_load(dir, it, 8) == 3, "deleted");
        static const char *const made[] = { "level-1.txt", "level-2.txt", "level-3.txt", "level-4.txt.deleted", "order" };
        for (int i = 0; i < 5; i++) {
            snprintf(path, sizeof(path), "%s/%s", dir, made[i]);
            unlink(path);
        }
        rmdir(dir);
    }
    for (int i = 0; i < NLEVELS; i++) {                     /* a level with switches needs them: without them something is out of reach */
        static char bare[2048];
        snprintf(bare, sizeof(bare), "%s", ROOF_LEVELS[i].text);
        bool has = false;
        for (char *p = bare; *p; p++)
            if (*p == ROOF_BLUE || *p == ROOF_RED) {
                *p = ROOF_AIR;
                has = true;
            }
        CHECK(!has || (!roof_level_parse(&lv, bare, err, sizeof(err)) && !roof_reachable(&lv, err, sizeof(err))), "level %d does not need its switches", i + 1);
    }
    {   /* the switches: blue takes the red blocks away, red brings them back, however Tom gets into the cell */
        CHECK(!roof_level_parse(&lv, "..S.U.R.B.&\n==========\n", err, sizeof(err)), "a level with switches: %s", err);
        roof_start(&g, &lv, 1);
        CHECK(!g.off && g.cell[18][8] == ROOF_BLOCK, "the red block is there to begin with");
        g.x = 7;
        g.y = 18;
        roof_move(&g, (struct roof_keys){ .right = true });
        CHECK(g.x == 7, "and it stops him");
        g.x = 3;
        g.y = 18;
        roof_move(&g, (struct roof_keys){ .right = true });
        CHECK(g.x == 4 && g.off && (g.ev & ROOF_EV_SWITCH), "walking onto the blue switch takes the blocks away");
        g.ev = 0;
        roof_move(&g, (struct roof_keys){ .right = true });
        roof_move(&g, (struct roof_keys){ .right = true });
        CHECK(g.x == 6 && !g.off, "the red switch brings them back");
        g.x = 4;
        g.y = 15;                                           /* a fall into the blue plate */
        g.off = false;
        for (int i = 0; i < 4 && !g.off; i++)
            roof_move(&g, (struct roof_keys){ 0 });
        CHECK(g.off, "falling into the blue plate presses it");
        CHECK(roof_reachable(&lv, err, sizeof(err)), "a level with switches can be searched: %s", err);
    }
    {   /* a speed boost: more steps in the same ticks, none of the bonus eaten faster, gone when he is caught */
        CHECK(!roof_level_parse(&lv, "S.F.........&\n=============\n", err, sizeof(err)), "a level with a boost: %s", err);
        static struct roof_game fast;
        roof_start(&fast, &lv, 1);
        fast.x = 1;
        for (int i = 0; i < 3; i++)
            roof_tick(&fast, &lv, (struct roof_keys){ .right = true });
        CHECK(fast.boost > 0 && (fast.ev & ROOF_EV_BOOST) && fast.cell[18][2] == ROOF_AIR, "the boost is picked up");
        int x0 = fast.x, b0 = fast.bonus;
        for (int i = 0; i < 30; i++)
            roof_tick(&fast, &lv, (struct roof_keys){ .right = true });
        int slow_steps = 30 / ROOF_STEP;
        CHECK(fast.x - x0 > slow_steps || fast.won, "he steps faster with a boost (%d, a normal one %d)", fast.x - x0, slow_steps);
        {   /* the three rates: each steps more in the same ticks than the one before */
            int steps[3];
            static const char *const LEVEL = "S..............................&\n================================\n";
            for (int t = 0; t < 3; t++) {
                CHECK(!roof_level_parse(&lv, LEVEL, err, sizeof(err)), "boost level %d: %s", t, err);
                roof_start(&fast, &lv, 1);
                fast.boost = ROOF_BOOST_TICKS;
                fast.rate = 3 + t;
                int x1 = fast.x;
                for (int i = 0; i < 30; i++)
                    roof_tick(&fast, &lv, (struct roof_keys){ .right = true });
                steps[t] = fast.x - x1;
            }
            CHECK(steps[0] >= 14 && steps[1] >= 19 && steps[2] >= 24 && steps[0] < steps[1] && steps[1] < steps[2], "the rates: %d %d %d steps in 30 ticks", steps[0], steps[1], steps[2]);
        }
        CHECK(b0 - fast.bonus <= 10 * (30 / (ROOF_STEP * ROOF_BONUS_TICKS) + 1), "the bonus goes by the clock");
    }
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
            level = LM_MAX(1, atoi(v));
            i++;
        } else if (!strcmp(argv[i], "--file") && v) {
            const char *read = read_file(v);
            if (!read || !(a.file_text = strdup(read))) {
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
    refresh_own(&a);
    if (!go_level(&a, a.file_text ? -1 : LM_MIN(level, levels(&a)) - 1, true))
        return 1;
    wlrail_init(&a.ran);
    hs_open();
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-rooftop", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Rooftop Tom"), "mellagui.rooftop", win_w, win_h, 640, 460) < 0)
        return 1;
    const char *over = getenv("MELLAGUI_ROOFTOP_OVER");     /* for the tests: a game that has just ended with this score */
    if (over && g_dump) {
        a.g.over = true;
        a.g.score = atoi(over);
        a.entry = best_note(&a) + 1;
        a.entry_old = true;
        open_prompt(&a, P_OVER);
    }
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
    if (a.editing)
        slot_save(&a);
    entry_done(&a);
    best_note(&a);
    hs_close();
    roofart_free();
    wlwin_destroy(&a.win);
    return 0;
}
