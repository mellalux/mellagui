/*
 * mellagui-hop - Nine Lives, a side-on platform game with Tom the cat.
 *
 *   mellagui-hop [--level 1-1 .. 4-3] [--size WxH]            play (from the map, or straight into the level named)
 *   mellagui-hop --file LEVEL.txt                       play a level of your own; R reads the file again
 *   mellagui-hop --print-level [1..12]                   a built-in level as text, to start one's own from
 *   mellagui-hop --selftest                             the rules without a display, and a solver that walks the built-in level to its end
 *   mellagui-hop --shot FILE.ppm [X [LEVEL [POWER]]]                    one picture of the game with Tom at X game pixels, without a display
 *
 * Fish are points (fifty give a lost life back), a cardboard box hit from below has one, a mouse is jumped on and bites from the side. Tom has nine lives.
 *
 * Four worlds of three levels (the garden, the roofs of Tallinn, an aquarium, the cellar), a boss in every third. It opens on a map: a level is open once the one before it has been finished, and the best time and score of each are kept in
 * $XDG_CONFIG_HOME/mellagui/hop.conf together with the two sound switches. Music and sounds are hopsound.c (M and N switch them).
 *
 * Keys: Left / Right (or A / D) walk, Shift runs, Space (or Up / W) jumps - higher the longer it is held, P / Esc pauses, R starts over, F1 the keys,
 * Ctrl+Q quits. The keys are read by their place on the keyboard, so the layout and Shift do not matter.
 *
 * The rules are in hop.c. Here: the picture (drawn at the game's own resolution, 240 lines, and enlarged by a whole number so the pixels stay square),
 * the keys, the camera and the window, which looks like the other games'.
 *
 * $MELLAGUI_HOP_DUMP=FILE writes the state after every paint, for the tests.
 */
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "hop.h"
#include "hoplevel.h"
#include "hopsound.h"
#include "hopedit.h"
#include "wlclip.h"
#include "wlpicker.h"
#include "wlsbar.h"
#include "wltext.h"
#include "keymap.h"
#include "metrics.h"
#include "protocol.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"
#include "wlc.h"
#include "wlcard.h"
#include "wlrail.h"
#include "wlwin.h"
#include "../src/lang.h"

#define VIEW_H (HOP_ROWS * HOP_TILE)
#define VIEW_MAX_W 432
#define STAT_H 24

/* ================================================================ the picture (game pixels) ================================================================ */

struct canvas {
    uint32_t *px;
    int w, h;
};

static void box(struct canvas *c, int x, int y, int w, int h, uint32_t rgb)
{
    int x1 = LM_MIN(x + w, c->w), y1 = LM_MIN(y + h, c->h);
    for (int j = LM_MAX(y, 0); j < y1; j++)
        for (int i = LM_MAX(x, 0); i < x1; i++)
            c->px[j * c->w + i] = 0xff000000u | rgb;
}

static void disc(struct canvas *c, int cx, int cy, int r, uint32_t rgb)
{
    for (int y = -r; y <= r; y++) {
        int half = (int)sqrt((double)(r * r - y * y));
        box(c, cx - half, cy + y, 2 * half + 1, 1, rgb);
    }
}

/* Tom stands up on his hind legs, facing right: the top of him is the same in every pose, the legs under it change. `d` is the darker fur of the leg that is
 * further away, `r` is fur until he has the yarn, then a red scarf. */
static const char *const TOM_TOP[14] = {
    "....o.....o.....",
    "...oyo...oyo....",
    "...oypooopyo....",
    "...oyyyyyyyo....",
    "...oyyeyyeyo....",
    "...oyyeyyeyo....",
    "...oywwpwwyo....",
    "....oywwwyo.....",
    "oo...ooooo......",
    "oyo.oyrrryo.....",
    ".oyooywwwyyo....",
    "..oyyywwwyoyo...",
    "...ooywwwyowo...",
    "....oywwwyo.....",
};
/* the head from the side, for when he is on his way: the nose leads */
static const char *const TOM_SIDE[8] = {
    "......o...o.....",
    ".....oyo.oyo....",
    ".....oypoypo....",
    ".....oyyyyyyo...",
    ".....oyyyyeyyo..",
    ".....oyyyyeyywo.",
    ".....oyyyywwwwpo",
    "......oyywwwwoo.",
};
static const char *const BIG_SIDE[12] = {
    ".......o.....o......",
    "......oyo...oyo.....",
    "......oypo..oypo....",
    "......oyppoooyppo...",
    "......oyyyyyyyyyyo..",
    "......oyyyyyyyyyyo..",
    "......oyyyyyyyeyyyo.",
    "......oyyyyyyyeyyyo.",
    "......oyyyyyyyyywwwo",
    "......oyyyyywwwwwwwp",
    ".......oyyywwwwwwoo.",
    "........ooooooooo...",
};
enum { LEGS_STAND, LEGS_STRIDE_A, LEGS_LIFT_A, LEGS_STRIDE_B, LEGS_LIFT_B, LEGS_JUMP, LEGS_FALL, LEGS_N };
static const char *const TOM_LEGS[LEGS_N][4] = {
    [LEGS_STAND] =    { "....oyo.oyo.....", "....oyo.oyo.....", "....oyo.oyo.....", "....owwoowwo...." },
    [LEGS_STRIDE_A] = { "....odooyo......", "...odo..oyo.....", "..odo....oyo....", ".owwo....owwo..." },
    [LEGS_LIFT_A] =   { "....oyoyo.......", "....oyoyowo.....", "....oyo.........", "....owwo........" },
    [LEGS_STRIDE_B] = { "....oyoodo......", "...oyo..odo.....", "..oyo....odo....", ".owwo....owwo..." },
    [LEGS_LIFT_B] =   { "....ododo.......", "....ododowo.....", "....odo.........", "....owwo........" },
    [LEGS_JUMP] =     { "....oyooyo......", "...oyo..oyowo...", "..owo....oo.....", "................" },
    [LEGS_FALL] =     { "....oyo.oyo.....", "...oyo...oyo....", "...owo...owo....", "................" },
};
static const char *const BIG_TOP[21] = {
    ".....o........o.....",
    "....oyo......oyo....",
    "....oypo....opyo....",
    "....oyppooooppyo....",
    "....oyyyyyyyyyyo....",
    "....oyyyyyyyyyyo....",
    "....oyyeyyyyeyyo....",
    "....oyyeyyyyeyyo....",
    "....oyyyyyyyyyyo....",
    "....oywwwppwwwyo....",
    ".....oywwwwwwyo.....",
    "......oooooooo......",
    ".....orrrrrrrro.....",
    "oo...oyrrrrrryo.....",
    "oyo.oyywwwwwwyyo....",
    "odo.oyowwwwwwoyo....",
    "oyo.oyowwwwwwoyo....",
    ".oyooyowwwwwwoyo....",
    "..oyyowowwwwwowo....",
    "...ooooywwwwyooo....",
    ".....oyyyyyyyyo.....",
};
static const char *const BIG_LEGS[LEGS_N][6] = {
    [LEGS_STAND] =    { "......oyo..oyo......", "......oyo..oyo......", "......oyo..oyo......", "......oyo..oyo......", "......oyo..oyo......", "......owwo.owwo....." },
    [LEGS_STRIDE_A] = { "......odooooyo......", ".....odo....oyo.....", "....odo......oyo....", "...odo........oyo...", "..odo..........oyo..", ".owwo..........owwo." },
    [LEGS_LIFT_A] =   { "......oyoooyo.......", "......oyo..oyo......", "......oyo...oyo.....", "......oyo..owwo.....", "......oyo...........", "......owwo.........." },
    [LEGS_STRIDE_B] = { "......oyooooodo.....", ".....oyo....odo.....", "....oyo......odo....", "...oyo........odo...", "..oyo..........odo..", ".owwo..........owwo." },
    [LEGS_LIFT_B] =   { "......odoooodo......", "......odo..odo......", "......odo...odo.....", "......odo..owwo.....", "......odo...........", "......owwo.........." },
    [LEGS_JUMP] =     { "......oyooooyo......", ".....oyo....oyo.....", "....owwo.....oyo....", "..............owwo..", "....................", "...................." },
    [LEGS_FALL] =     { "......oyo..oyo......", ".....oyo....oyo.....", "....oyo......oyo....", "....owwo.....owwo...", "....................", "...................." },
};

static uint32_t tom_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x4a3526;
    case 'y': return 0xf2d889;
    case 'd': return 0xd3a654;
    case 'w': return 0xfff8e0;
    case 'e': return 0x2f7d3a;
    case 'p': return 0xe88a8a;
    default: return 0;
    }
}

/* a picture from a table of characters; `flip_x` / `flip_y` mirror it */
static void sprite(struct canvas *c, int ox, int oy, const char *const *rows, int w, int h, bool flip_x, bool flip_y, uint32_t (*colour)(char))
{
    for (int r = 0; r < h; r++)
        for (int i = 0; i < w && rows[r][i]; i++)
            if (rows[r][i] != '.')
                box(c, ox + (flip_x ? w - 1 - i : i), oy + (flip_y ? h - 1 - r : r), 1, 1, colour(rows[r][i]));
}

/* the other small enemies, facing left, two pictures each */
static const char *const GULL[2][9] = {
    { "......oo........",
      ".....owwo.......",
      "..ooowwwwo......",
      ".owwwwggggo.....",
      "yyewwwggggggo...",
      "..owwwwggggggoo.",
      "...owwwwwwwwwwwo",
      "....ooooooooooo.",
      "......y..y......" },
    { "................",
      "..ooo...........",
      ".owwwooooo......",
      "owewwwwwwwwo....",
      "yywwwggggggwoo..",
      "..owggggggggwwwo",
      "...oggggggggooo.",
      "....oggggooo....",
      ".....oooo......." },
};
static const char *const ANGRY[2][9] = {
    { "................",
      ".....ooooo......",
      "...oorrrrroo...o",
      "..orkrrrrrrro.or",
      ".orerrrrrrrrrorr",
      "owwrrrrrrrrrrrrr",
      ".owwllllllllorro",
      "..oolllllloo..oo",
      "....oooooo......" },
    { "................",
      ".....ooooo......",
      "...oorrrrroo....",
      "..orkrrrrrrro..o",
      ".orerrrrrrrrroor",
      "orrrrrrrrrrrrrrr",
      ".orrllllllllorro",
      "..oolllllloo...o",
      "....oooooo......" },
};
static const char *const DUST[2][9] = {
    { "...o..oo..o.....",
      "..oaooaaooao....",
      ".oaaaaaaaaaaao..",
      "oaaeaaaeaaaaaao.",
      ".aaeaaaeaaaaaa..",
      "oaaaaaaaaaaaaao.",
      ".oaaammmaaaaao..",
      "..oaaaaaaaaao...",
      "...oo.oo.ooo...." },
    { "....o.oo.o......",
      "...oaoaaoao.....",
      "..oaaaaaaaaao...",
      ".oaeaaaeaaaaao..",
      "oaaeaaaeaaaaaao.",
      ".aaaaaaaaaaaaa..",
      "oaaammmaaaaaaao.",
      ".oaaaaaaaaaaao..",
      "..ooo.oo.ooo...." },
};

static uint32_t enemy_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x2b2b33;
    case 'w': return 0xfbfbf6;
    case 'g': return 0xaab4c2;
    case 'y': return 0xf2a51e;
    case 'e': return 0x101010;
    case 'r': return 0xe0533a;
    case 'k': return 0x5a1710;
    case 'l': return 0xf7b39c;
    case 'a': return 0xb9aea4;
    case 'm': return 0x6b4a44;
    default: return 0;
    }
}

static void draw_tom(struct canvas *c, const struct hop_game *g, int cam, int64_t t)
{
    if (g->safe && g->safe / 8 & 1)                         /* he blinks while nothing can hurt him */
        return;
    int legs = LEGS_STAND;
    if (!g->ground)
        legs = g->vy < 0 ? LEGS_JUMP : LEGS_FALL;
    else if (fabs(g->vx) > 8) {
        static const int cycle[4] = { LEGS_STRIDE_A, LEGS_LIFT_A, LEGS_STRIDE_B, LEGS_LIFT_B };
        legs = cycle[(int)(g->walked / (g->big ? 9 : 7)) & 3];
    }
    bool upside = false;
    int sw = g->big ? 20 : 16, sh = g->big ? 27 : 18, top = g->big ? 21 : 14;
    int ox = (int)lround(g->x) + hop_w(g) / 2 - (g->big ? 10 : 7) - cam, oy = (int)lround(g->y) + hop_h(g) - sh;
    if (g->face < 0)
        ox -= g->big ? -1 : 1;
    if (g->dead) {                                          /* a bite: up he goes and down again, on his back */
        if (!g->hurt)
            return;
        double u = (HOP_HZ * 6 / 5 - g->dead) / (double)HOP_HZ;
        oy += (int)lround(-210 * u + 520 * u * u);
        legs = LEGS_FALL;
        upside = true;
    }
    bool blink = legs == LEGS_STAND && fabs(g->vx) <= 8 && t % 3400 > 3250;
    bool side = !g->dead && (!g->ground || fabs(g->vx) > 8);
    int head = g->big ? 12 : 8;
    int eyes = g->big ? 7 : 5;                              /* the lower row of the eyes */
    for (int r = 0; r < sh; r++) {
        const char *s = side && r < head ? (g->big ? BIG_SIDE[r] : TOM_SIDE[r]) : r < top ? (g->big ? BIG_TOP[r] : TOM_TOP[r]) : (g->big ? BIG_LEGS[legs][r - top] : TOM_LEGS[legs][r - top]);
        int dy = upside ? sh - 1 - r : r;
        for (int i = 0; i < sw && s[i]; i++) {
            char ch = s[i];
            if (ch == '.')
                continue;
            if (blink && ch == 'e')
                ch = r == eyes ? 'o' : 'y';
            uint32_t rgb = ch == 'r' ? (g->power == HOP_YARN ? 0xe2483d : 0xf2d889) : tom_colour(ch);
            box(c, ox + (g->face < 0 ? sw - 1 - i : i), oy + dy, 1, 1, rgb);
        }
    }
    if (g->skid) {                                          /* dust under his feet as he brakes */
        int fx = ox + (g->face < 0 ? 0 : sw);
        box(c, fx, oy + sh - 3, 2, 2, 0xe8dcc0);
        box(c, fx + g->face * 4, oy + sh - 6, 2, 2, 0xe8dcc0);
    }
}

static const char *const FISH[7] = {
    "....oooo....",
    "o..obbbbbo..",
    "oo.obbbbbeo.",
    "obobbbbbbbbo",
    "oo.olllllllo",
    "o..olllllo..",
    "....oooo....",
};

static uint32_t fish_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x1d3f63;
    case 'b': return 0x4fa3e3;
    case 'l': return 0xbfe6ff;
    case 'e': return 0x101010;
    default: return 0;
    }
}

/* a mouse, facing left, in two steps */
static const char *const MOUSE[2][9] = {
    { "....ooo.........",
      "...oppoo........",
      "...opgggooo.....",
      "..oggggggggo....",
      ".oegggggggggo..t",
      "pggggggggggggo.t",
      ".ollllllllllgott",
      "..ooooooooooott.",
      "...p...p..p....." },
    { "....ooo.........",
      "...oppoo........",
      "...opgggooo....t",
      "..oggggggggo...t",
      ".oegggggggggo..t",
      "pggggggggggggo.t",
      ".ollllllllllgott",
      "..oooooooooooo..",
      ".....p..p...p..." },
};

static uint32_t mouse_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x34343c;
    case 'g': return 0x9a9aa6;
    case 'l': return 0xc9c9d2;
    case 'p': return 0xf0909c;
    case 't': return 0xd87a86;
    case 'e': return 0xc01818;
    default: return 0;
    }
}

/* the King is a rat: the mouse twice as big and browner */
static uint32_t rat_colour(char ch)
{
    switch (ch) {
    case 'g': return 0x8a7466;
    case 'l': return 0xb5a090;
    default: return mouse_colour(ch);
    }
}

/* Filip the map turtle: looking out, and all inside his shell */
static const char *const FILIP[2][10] = {
    { "....oooooo......",
      "...osyssyso.....",
      "..ossysyssso.ooo",
      ".osyssssysssoggo",
      ".osssyysssssogeo",
      "oyssssssyssyoggo",
      "ooooooooooooooo.",
      ".olllllllllloo..",
      "..ogo....ogo....",
      "..ooo....ooo...." },
    { "....oooooooo....",
      "...osyssssyso...",
      "..ossysssyssso..",
      ".osyssyysssysso.",
      ".osssyssyssssso.",
      "oyssssssssyssyso",
      "oooooooooooooooo",
      ".olllllllllllo..",
      "..ooooooooooo...",
      "................" },
};

static uint32_t filip_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x1f2a14;
    case 's': return 0x5d7a2e;
    case 'y': return 0xd9c95a;
    case 'l': return 0xe8dfa0;
    case 'g': return 0x8fae4c;
    case 'e': return 0x000000;
    default: return 0;
    }
}

/* what comes out of the boxes: the cat coin, the yarn, a life */
static const char *const COIN[12] = {
    ".oo......oo.",
    ".oyo....oyo.",
    ".oyyooooyyo.",
    "oyyyyyyyyyyo",
    "oywyyyyyyyyo",
    "oyyoyyyyoyyo",
    "oyyoyyyyoyyo",
    "oyyyyyyyyyyo",
    "oyyyyooyyyyo",
    ".oyyyyyyyyo.",
    "..oyyyyyyo..",
    "...oooooo...",
};

static const char *const YARN[12] = {
    "............",
    "...oooooo...",
    "..orrprrro..",
    ".orrprrrrro.",
    "orrprrrpprro",
    "orprrrprrrro",
    "oprrrprrrrpo",
    "orrrprrrrpro",
    "orrprrrrprro",
    ".orrrrrprro.",
    "..orrrprro.o",
    "...ooooooooo",
};

static uint32_t item_colour(char ch)
{
    switch (ch) {
    case 'o': return 0x4a3526;
    case 'y': return 0xffc928;
    case 'w': return 0xfff6b8;
    case 'r': return 0xe2483d;
    case 'p': return 0xff9a8f;
    default: return 0;
    }
}

/* the head alone, for the row of lives */
static const char *const HEAD[9] = {
    ".o.....o.",
    "oyo...oyo",
    "oypooopyo",
    "oyyyyyyyo",
    "oyeyyyeyo",
    "oyeyyyeyo",
    "oywwpwwyo",
    ".oywwwyo.",
    "..ooooo..",
};

static uint32_t lost_colour(char ch)
{
    return ch == 'o' ? 0x3d5a78 : 0x7894b0;
}

/* digits of 3 x 5 for the numbers in the picture */
static void number(struct canvas *c, int x, int y, int n)
{
    static const uint16_t digit[10] = { 075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111, 075757, 075717 };
    char txt[16];
    int len = snprintf(txt, sizeof(txt), "%d", n);
    for (int k = 0; k < len; k++)
        for (int pass = 0; pass < 2; pass++)
            for (int r = 0; r < 5; r++)
                for (int i = 0; i < 3; i++)
                    if (digit[txt[k] - '0'] >> ((4 - r) * 3 + 2 - i) & 1)
                        box(c, x + k * 8 + i * 2 + 1 - pass, y + r * 2 + 1 - pass, 2, 2, pass ? 0xffffff : 0x1d3550);
}

static void draw_hud(struct canvas *c, const struct hop_game *g)
{
    for (int i = 0; i < HOP_LIVES; i++)
        sprite(c, 5 + i * 11, 5, HEAD, 9, 9, false, false, i < g->lives ? tom_colour : lost_colour);
    sprite(c, 5, 19, FISH, 12, 7, false, false, fish_colour);
    number(c, 21, 17, g->fish);
    int digits = 1;
    for (int v = g->score; v >= 10; v /= 10)
        digits++;
    number(c, c->w - 6 - digits * 8, 6, g->score);
    if (g->boss.state == HOP_B_AWAKE) {                     /* how much the King still takes */
        int x = c->w / 2 - 50;
        box(c, x - 1, 31, 102, 8, 0x1d1420);
        box(c, x, 32, 100 * g->boss.hp / hop_kings[g->boss.kind].hp, 6, 0xe2483d);
    }
}

static void draw_mice(struct canvas *c, const struct hop_game *g, int cam)
{
    for (int i = 0; i < g->nmice; i++) {
        const struct hop_mouse *m = &g->mouse[i];
        int x = (int)lroundf(m->x) - cam - 2, y = (int)lroundf(m->y);
        if (x < -20 || x > c->w + 4 || m->state == HOP_M_GONE)
            continue;
        if (m->state == HOP_M_FLAT) {
            box(c, x, y + 6, 16, 3, 0x34343c);
            box(c, x + 1, y + 6, 14, 2, 0x9a9aa6);
            continue;
        }
        bool down = m->state == HOP_M_KNOCKED;
        int frame = m->state != HOP_M_WALK ? 0 : m->kind == HOP_E_MOUSE ? (int)fabsf(m->x / 5) & 1 : (int)(m->age / (m->kind == HOP_E_GULL ? 22 : 34)) & 1;
        const char *const *rows = m->kind == HOP_E_GULL ? GULL[frame] : m->kind == HOP_E_FISH ? ANGRY[frame] : m->kind == HOP_E_DUST ? DUST[frame] : MOUSE[frame];
        sprite(c, x, y, rows, 16, 9, m->dir > 0, down, m->kind == HOP_E_MOUSE ? mouse_colour : enemy_colour);
    }
}

static void draw_boss(struct canvas *c, const struct hop_boss *b, int cam, int64_t t)
{
    if (!(b->state == HOP_B_ASLEEP || b->state == HOP_B_AWAKE || (b->state == HOP_B_DOWN && b->y < HOP_ROWS * HOP_TILE)) || (b->inv / 7 & 1))
        return;
    int ox = (int)lroundf(b->x) - cam, oy = (int)lroundf(b->y);
    bool down = b->state == HOP_B_DOWN, right = b->dir > 0;
    int frame = b->state == HOP_B_AWAKE ? b->t / 24 & 1 : 0;
    switch (b->kind) {
    case HOP_K_RAT:
    case HOP_K_GULL: {
        bool rat = b->kind == HOP_K_RAT;
        const char *const *rows = rat ? MOUSE[frame] : GULL[frame];
        ox -= rat ? 2 : 0;
        oy -= 2;
        for (int r = 0; r < 9; r++)
            for (int i = 0; i < 16; i++)
                if (rows[r][i] != '.')
                    box(c, ox + (right ? 15 - i : i) * 2, oy + (down ? 8 - r : r) * 2, 2, 2, rat ? rat_colour(rows[r][i]) : enemy_colour(rows[r][i]));
        if (!down) {                                        /* the crown */
            int cx = ox + (right ? 17 : 4), cy = oy - (rat ? 7 : frame ? 4 : 8);
            box(c, cx - 1, cy, 13, 8, 0x4a3526);
            box(c, cx, cy + 5, 11, 2, 0xffc928);
            for (int k = 0; k < 3; k++)
                box(c, cx + k * 4, cy + 1, 3, 4, 0xffc928);
            box(c, cx + 5, cy + 5, 1, 1, 0xe2483d);
        }
        break;
    }
    case HOP_K_PIKE:
        for (int x = 0; x < 44; x++) {                      /* a long green body that thins to a forked tail */
            int fx = right ? 43 - x : x;                    /* fx 0 is the snout */
            double half = fx < 12 ? 2.5 + fx * 0.4 : fx < 34 ? 7.3 - (fx - 12) * 0.2 : 3.0 + (fx - 34) * 0.55;
            int hh = (int)lround(half), mid = oy + 7 + (fx > 30 ? (int)lround(1.5 * sin(t / 130.0 + fx / 6.0)) : 0);
            box(c, ox + x, mid - hh - 1, 1, 2 * hh + 3, 0x1c2b12);
            box(c, ox + x, mid - hh, 1, hh, down ? 0xd9d7a2 : 0x55792b);
            box(c, ox + x, mid, 1, hh + 1, down ? 0x55792b : 0xd9d7a2);
            if (fx > 12 && fx < 32 && fx % 6 < 2)
                box(c, ox + x, mid - hh + 1, 1, hh, 0x9fbf4f);
            if (fx < 13 && fx % 3 == 1)
                box(c, ox + x, mid + 1, 1, 2, 0xffffff);
        }
        box(c, ox + (right ? 31 : 10), oy + 3, 3, 3, 0xffd21e);
        box(c, ox + (right ? 32 : 11), oy + 4, 1, 1, 0x000000);
        break;
    default: {                                              /* the Big Vacuum */
        bool sucking = b->state == HOP_B_AWAKE && b->t % 480 >= 300;
        box(c, ox, oy, 34, 24, 0x23232b);
        box(c, ox + 1, oy + 1, 32, 22, 0xc23a32);
        box(c, ox + 1, oy + 1, 32, 4, 0xe8746b);
        box(c, ox + 1, oy + 17, 32, 6, 0x8c241f);
        disc(c, ox + 8, oy + 22, 5, 0x23232b);
        disc(c, ox + 26, oy + 22, 5, 0x23232b);
        disc(c, ox + 8, oy + 22, 2, 0x9aa0a8);
        disc(c, ox + 26, oy + 22, 2, 0x9aa0a8);
        int face = right ? 17 : 3;
        box(c, ox + face, oy + 6, 5, 5, down ? 0x555560 : sucking ? 0xffe84a : 0xfbfbf6);
        box(c, ox + face + 9, oy + 6, 5, 5, down ? 0x555560 : sucking ? 0xffe84a : 0xfbfbf6);
        box(c, ox + face + 2, oy + 8, 2, 2, 0x000000);
        box(c, ox + face + 11, oy + 8, 2, 2, 0x000000);
        int nx = right ? ox + 33 : ox - 9;                  /* the nozzle */
        box(c, nx, oy + 12, 10, 10, 0x23232b);
        box(c, nx + 1, oy + 13, 8, 8, 0x5d6673);
        if (sucking)
            for (int k = 0; k < 9; k++) {
                int d = 140 - (int)((t / 3 + k * 37) % 140);
                box(c, nx + (right ? d : -d), oy + 2 + (k * 29) % 24, 5, 1, 0xe9e2d4);
            }
        break;
    }
    }
}

static void draw_things(struct canvas *c, const struct hop_game *g, int cam, int64_t t)
{
    for (int i = 0; i < HOP_MAX_ITEMS; i++) {
        const struct hop_item *it = &g->item[i];
        int x = (int)lroundf(it->x) - cam, y = (int)lroundf(it->y);
        if (it->kind == HOP_BOX_LIFE)
            sprite(c, x + 1, y + 1, HEAD, 9, 9, false, false, tom_colour);
        else if (it->kind)
            sprite(c, x, y, it->kind == HOP_BOX_COIN ? COIN : YARN, 12, 12, false, false, item_colour);
    }
    for (int i = 0; i < HOP_MAX_BALLS; i++)
        if (g->ball[i].t) {
            int x = (int)lroundf(g->ball[i].x) - cam + 3, y = (int)lroundf(g->ball[i].y) + 3;
            disc(c, x, y, 4, 0x4a3526);
            disc(c, x, y, 3, 0xe2483d);
            box(c, x - 1 + (int)(t / 70 & 1) * 2, y - 2, 1, 4, 0xff9a8f);
        }
    draw_boss(c, &g->boss, cam, t);
    for (int i = 0; i < g->nfilips; i++) {
        const struct hop_filip *f = &g->filip[i];
        if (f->state != HOP_F_GONE)
            sprite(c, (int)lroundf(f->x) - cam, (int)lroundf(f->y), FILIP[f->state != HOP_F_REST], 16, 10, f->state == HOP_F_SLIDE && f->vx < 0, false, filip_colour);
    }
}

static uint32_t hash2(int x, int y)
{
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
    h = (h ^ h >> 13) * 1274126177u;
    return h ^ h >> 16;
}

struct light {
    uint32_t sky0, sky1, orb, orb_rim, cloud, tower, roof, hill, fence, rail;
};

static const struct light LIGHTS[3] = {
    { 0x6fb4ee, 0xc4e6f4, 0xffe066, 0xfff3b0, 0xffffff, 0x9fb6cf, 0xc99a97, 0x86c98a, 0xd2a772, 0xb98d5c },      /* day */
    { 0x6b5aa6, 0xf6b08a, 0xff8a4c, 0xffc08a, 0xffd9cf, 0x8a7ba3, 0xa86f7e, 0x6f9a6e, 0xb98a68, 0x9a6e52 },      /* evening */
    { 0x0b1030, 0x2b3564, 0xe8ecf6, 0x8f9ab8, 0x46527e, 0x343f6b, 0x4f3f5e, 0x2c4a48, 0x6e6372, 0x554c5c },      /* night */
};

static void draw_tower(struct canvas *c, const struct light *li, int x, int base, int w, int h)
{
    box(c, x, base - h, w, h, li->tower);
    for (int i = 0; i < w * 3 / 4; i++)                     /* the pointed roof */
        box(c, x - 2 + i * (w + 4) / (w * 3 / 2), base - h - i - 1, w + 4 - 2 * (i * (w + 4) / (w * 3 / 2)), 1, li->roof);
}

static void draw_back(struct canvas *c, const struct light *li, bool garden, int cam, int64_t t)
{
    for (int y = 0; y < c->h; y++) {
        uint32_t rgb = 0;
        for (int sh = 0; sh < 24; sh += 8) {
            int a = (int)(li->sky0 >> sh & 255), b = (int)(li->sky1 >> sh & 255);
            rgb |= (uint32_t)(a + (b - a) * y / c->h) << sh;
        }
        box(c, 0, y, c->w, 1, rgb);
    }
    if (li == &LIGHTS[2])
        for (int i = 0; i < 70; i++) {
            uint32_t h = hash2(i, 99);
            if ((h + (uint32_t)(t / 600)) % 7)
                box(c, (int)(h % (uint32_t)c->w), (int)(h >> 12) % 140, 1, 1, 0xcfd8f4);
        }
    disc(c, c->w - 60, 38, 17, li->orb_rim);
    disc(c, c->w - 60, 38, 13, li->orb);
    int drift = cam / 6 + (int)(t / 400);
    for (int i = drift / 120 - 1; i <= (drift + c->w) / 120 + 1; i++) {          /* clouds */
        uint32_t h = hash2(i, 7);
        int x = i * 120 + (int)(h % 60) - drift, y = 22 + (int)(h >> 8) % 60;
        disc(c, x, y, 10, li->cloud);
        disc(c, x + 14, y - 5, 13, li->cloud);
        disc(c, x + 30, y, 9, li->cloud);
        box(c, x, y, 31, 10, li->cloud);
    }
    int far = cam / 5;                                      /* the old town far away */
    for (int i = far / 150 - 1; i <= (far + c->w) / 150 + 1; i++) {
        uint32_t h = hash2(i, 3);
        int x = i * 150 + (int)(h % 70) - far;
        draw_tower(c, li, x, 190, 14, 62 + (int)(h >> 8) % 40);
        draw_tower(c, li, x + 34, 190, 20, 40 + (int)(h >> 16) % 24);
    }
    if (!garden) {                                          /* from a roof: other roofs, a long way down */
        int near = cam / 2;
        for (int i = near / 46 - 1; i <= (near + c->w) / 46 + 1; i++) {
            uint32_t h = hash2(i, 21);
            int x = i * 46 - near, top = 186 + (int)(h % 26);
            box(c, x, top, 44, c->h - top, li->hill);
            for (int r = 0; r < 16; r++)
                box(c, x + 22 - r * 3 / 2, top - 16 + r, r * 3 + 1, 1, li->roof);
            box(c, x + 30, top - 20, 6, 14, li->fence);
            if (h & 0x100)
                box(c, x + 10, top + 10, 6, 8, li == &LIGHTS[0] ? li->tower : 0xffd66b);
        }
        return;
    }
    int hills = cam / 3;
    for (int x = 0; x < c->w; x++) {
        double u = x + hills;
        int y = (int)(172 + 16 * sin(u / 61) + 9 * sin(u / 23 + 1));
        box(c, x, y, 1, c->h - y, li->hill);
    }
    int fence = cam / 2;
    box(c, 0, 186, c->w, 3, li->rail);
    box(c, 0, 199, c->w, 3, li->rail);
    for (int i = fence / 14 - 1; i <= (fence + c->w) / 14 + 1; i++) {
        int x = i * 14 - fence;
        box(c, x, 182, 8, c->h - 182, li->fence);
        box(c, x + 2, 179, 4, 3, li->fence);
        box(c, x + 6, 182, 2, c->h - 182, li->rail);
    }
    for (int y = 13 * HOP_TILE; y < c->h; y++)              /* below the ground line it is dark: a gap in the ground is a pit */
        box(c, 0, y, c->w, 1, y < 13 * HOP_TILE + 8 ? 0x4a3326 : 0x241812);
}

enum { W_GARDEN, W_ROOFS, W_AQUARIUM, W_CELLAR, WORLDS };
static const char *const WORLD_NAMES[WORLDS] = { N_("Garden"), N_("Roofs"), N_("Aquarium"), N_("Cellar") };

static void draw_scene(struct canvas *c, int world, int variant, int cam, int64_t t)
{
    if (world == W_GARDEN || world == W_ROOFS) {
        draw_back(c, &LIGHTS[variant % 3], world == W_GARDEN, cam, t);
    } else if (world == W_AQUARIUM) {
        static const uint32_t top[3] = { 0x3aa7c9, 0x2a7fb5, 0x1d4f8c };
        for (int y = 0; y < c->h; y++) {
            uint32_t rgb = 0;
            for (int sh = 0; sh < 24; sh += 8) {
                int a = (int)(top[variant % 3] >> sh & 255);
                rgb |= (uint32_t)(a - a * y / (c->h * 3 / 2)) << sh;
            }
            box(c, 0, y, c->w, 1, rgb);
        }
        int far = cam / 3;                                  /* water plants that sway */
        for (int i = far / 38 - 1; i <= (far + c->w) / 38 + 1; i++) {
            uint32_t h = hash2(i, 31);
            int x = i * 38 + (int)(h % 20) - far, tall = 50 + (int)(h >> 8) % 90;
            for (int k = 0; k < tall; k++)
                box(c, x + (int)lround(k / 14.0 * sin(t / 700.0 + i + k / 22.0)), 212 - k, 4, 1, h & 1 ? 0x2f8f5b : 0x3fae6a);
        }
        for (int i = 0; i < 28; i++) {                      /* bubbles on their way up */
            uint32_t h = hash2(i, 57);
            int y = c->h - (int)((t / (28 + h % 30) + (h >> 8)) % (uint32_t)(c->h + 12));
            int x = (int)((h >> 4) % (uint32_t)(c->w + 40)) - 20 + (int)lround(3 * sin(t / 400.0 + i));
            disc(c, x, y, 1 + (int)(h >> 20) % 2, 0xd8f3fb);
        }
    } else {
        box(c, 0, 0, c->w, c->h, 0x2a2228);                 /* old bricks in the dark */
        int far = cam / 3;
        for (int r = 0; r < 30; r++)
            for (int i = far / 24 - 1; i <= (far + c->w) / 24 + 1; i++)
                box(c, i * 24 + (r & 1) * 12 - far, r * 8, 22, 6, hash2(i, r) % 7 ? 0x43323a : 0x513a3d);
        int near = cam / 2;
        box(c, 0, 26, c->w, 7, 0x5d6b6e);                   /* a pipe along the ceiling, and lamps on it */
        box(c, 0, 26, c->w, 2, 0x8fa0a3);
        for (int i = near / 130 - 1; i <= (near + c->w) / 130 + 1; i++) {
            int x = i * 130 + 40 - near;
            box(c, x - 2, 22, 5, 15, 0x46504f);
            box(c, x, 37, 1, 22, 0x111111);
            disc(c, x, 64, 16, 0x5b4a35);
            disc(c, x, 64, 10, 0x8a6c38);
            disc(c, x, 64, 5, (t / 120 + i) % 23 ? 0xffe38a : 0xb99b52);
        }
        for (int y = 13 * HOP_TILE; y < c->h; y++)
            box(c, 0, y, c->w, 1, y < 13 * HOP_TILE + 8 ? 0x1b1418 : 0x0b0809);
    }
}

static void draw_tile(struct canvas *c, const struct hop_game *g, const struct hop_level *lv, int world, int tx, int ty, int x, int64_t t)
{
    int y0 = ty * HOP_TILE;
    switch (lv->cell[ty][tx]) {
    case HOP_SPIKE:
        if (world == W_AQUARIUM) {
            for (int k = 0; k < 9; k++) {
                double a = M_PI * k / 8;
                for (int r = 4; r < 9; r++)
                    box(c, x + 8 + (int)lround(cos(a) * r), y0 + 15 - (int)lround(sin(a) * r), 1, 1, 0x1a0f24);
            }
            disc(c, x + 8, y0 + 13, 5, 0x4b2a68);
            box(c, x + 6, y0 + 10, 2, 2, 0xb590d8);
        } else if (world == W_CELLAR) {                     /* a mousetrap, set */
            box(c, x + 1, y0 + 12, 14, 4, 0xc9a06a);
            box(c, x + 1, y0 + 15, 14, 1, 0x7a5a32);
            box(c, x + 2, y0 + 7, 12, 2, 0xaab4c2);
            box(c, x + 2, y0 + 7, 2, 6, 0xaab4c2);
            box(c, x + 12, y0 + 7, 2, 6, 0xaab4c2);
            box(c, x + 6, y0 + 9, 5, 3, 0xffd23a);
        } else {
            for (int k = 0; k < 3; k++)
                for (int r = 0; r < 9; r++)
                    box(c, x + k * 5 + 2 - r / 4, y0 + 7 + r, 1 + r / 2, 1, 0xc3cbd6);
        }
        break;
    case HOP_FISH:
        if (!hop_used(g, tx, ty))
            sprite(c, x + 2, y0 + 4 + (int)lround(2 * sin(t / 280.0 + tx * 0.9)), FISH, 12, 7, false, false, fish_colour);
        break;
    case HOP_POST: {
        bool mine = g->post_tx >= tx;
        int base = y0 + 16;
        box(c, x + 7, base - 34, 2, 34, 0x8a5a2e);
        box(c, x + 9, base - (mine ? 33 : 20), 14, 10, mine ? 0x3fae4a : 0xaab2bd);
        box(c, x + 13, base - (mine ? 30 : 17), 6, 4, 0xfff8e0);
        break;
    }
    case HOP_BOX: case HOP_BOX_COIN: case HOP_BOX_YARN: case HOP_BOX_LIFE: {
        bool open = hop_used(g, tx, ty);
        if (open && g->bump_tx == tx && g->bump_ty == ty && g->bump_t < 66) {      /* it jumps, and a fish that was in it flies out */
            if (g->bump_t < 24)
                y0 -= (int)lround(6 * sin(g->bump_t / 24.0 * 3.14159));
            double u = g->bump_t / 66.0;
            if (lv->cell[ty][tx] == HOP_BOX)
                sprite(c, x + 2, ty * HOP_TILE - 10 - (int)lround(34 * sin(u * 2.2)), FISH, 12, 7, false, false, fish_colour);
        }
        box(c, x, y0, 16, 16, 0x5b3d1d);
        box(c, x + 1, y0 + 1, 14, 14, open ? 0x8d6a40 : 0xd9a35f);
        if (open) {
            box(c, x + 3, y0 + 3, 10, 10, 0x6e4f2b);
        } else {
            box(c, x + 6, y0 + 1, 4, 14, 0xeccb8f);                                 /* the tape */
            box(c, x + 6, y0 + 8, 4, 4, 0x7a5228);                                  /* and a paw on it */
            box(c, x + 4, y0 + 5, 2, 2, 0x7a5228);
            box(c, x + 7, y0 + 4, 2, 2, 0x7a5228);
            box(c, x + 10, y0 + 5, 2, 2, 0x7a5228);
        }
        break;
    }
    case HOP_GROUND: {
        bool surface = ty == 0 || lv->cell[ty - 1][tx] != HOP_GROUND;
        if (world == W_ROOFS) {
            box(c, x, y0, 16, 16, 0xd8c7a3);
            if (surface) {
                box(c, x, y0, 16, 16, 0x8e3425);
                for (int r = 0; r < 4; r++)
                    for (int i = 0; i < 4; i++)
                        box(c, x + i * 4, y0 + r * 4, 3, 3, r ? 0xc4553a : 0xe27d5e);
            } else if (tx % 3 == 1) {
                box(c, x + 4, y0 + 3, 8, 10, 0x6b5a48);
                box(c, x + 5, y0 + 4, 6, 8, hash2(tx, ty) & 1 ? 0xffd66b : 0x9fc4d8);
            }
            break;
        }
        if (world == W_AQUARIUM || world == W_CELLAR) {
            bool sand = world == W_AQUARIUM;
            box(c, x, y0, 16, 16, sand ? 0xe0c583 : 0x6d6a6e);
            for (int i = 0; i < 6; i++) {
                uint32_t h = hash2(tx * 7 + i, ty);
                box(c, x + (int)(h % 14), y0 + (int)(h >> 8) % 14, 2, 2, sand ? (i & 1 ? 0xc3a35d : 0xf3e2ad) : (i & 1 ? 0x545156 : 0x8b888d));
            }
            if (surface)
                box(c, x, y0, 16, 2, sand ? 0xf7eabb : 0xa3a0a5);
            break;
        }
        box(c, x, y0, 16, 16, 0xa86b3c);
        for (int i = 0; i < 6; i++) {
            uint32_t h = hash2(tx * 7 + i, ty);
            box(c, x + (int)(h % 14), y0 + (int)(h >> 8) % 14, 2, 2, i & 1 ? 0x8a5330 : 0xc2895a);
        }
        if (surface) {
            box(c, x, y0, 16, 4, 0x4fae3f);
            box(c, x, y0, 16, 1, 0x7fd45f);
            for (int i = 0; i < 16; i += 4)
                box(c, x + i, y0 + 4, 2, 1 + (int)(hash2(tx * 16 + i, 9) % 3), 0x4fae3f);
            uint32_t h = hash2(tx, 42);
            if (h % 5 == 0) {                               /* a flower */
                int fx = x + 3 + (int)(h >> 8) % 9;
                box(c, fx, y0 - 5, 1, 5, 0x2f8a2a);
                box(c, fx - 1, y0 - 8, 3, 3, h & 0x10000 ? 0xff6f91 : 0xffffff);
                box(c, fx, y0 - 7, 1, 1, 0xffc400);
            }
        }
        break;
    }
    case HOP_BRICK:
        box(c, x, y0, 16, 16, 0x6e2b1e);
        for (int r = 0; r < 4; r++)
            for (int i = -1; i < 2; i++) {
                int bx = i * 8 + (r & 1 ? 4 : 0), a = LM_MAX(bx, 0), b = LM_MIN(bx + 7, 16);
                if (b > a) {
                    box(c, x + a, y0 + r * 4, b - a, 3, 0xc4553a);
                    box(c, x + a, y0 + r * 4, b - a, 1, 0xe27d5e);
                }
            }
        break;
    case HOP_STONE:
        box(c, x, y0, 16, 16, 0x5d6673);
        box(c, x, y0, 15, 15, 0xc3cbd6);
        box(c, x + 2, y0 + 2, 13, 13, 0x97a1b0);
        break;
    case HOP_PLANK:
        box(c, x, y0, 16, 6, 0x5a3b1e);
        box(c, x, y0, 16, 5, 0xc08a4a);
        box(c, x, y0, 16, 1, 0xe2b474);
        box(c, x + 3, y0 + 2, 1, 1, 0x5a3b1e);
        box(c, x + 12, y0 + 2, 1, 1, 0x5a3b1e);
        break;
    case HOP_FINISH:
        break;
    }
}

static void draw_finish(struct canvas *c, const struct hop_game *g, const struct hop_level *lv, int cam, int64_t t)
{
    if (lv->finish < 0)
        return;
    int ty = 0;
    while (ty < HOP_ROWS && lv->cell[ty][lv->finish] != HOP_FINISH)
        ty++;
    int x = lv->finish * HOP_TILE - cam, base = (ty + 1) * HOP_TILE;
    double up = g->won ? LM_MIN(g->won_t / 120.0, 1.0) : 0;            /* the flag waits low and goes up the pole when he gets there */
    int low = (int)lround(78 * (1 - up * up * (3 - 2 * up)));
    box(c, x + 7, base - 118, 2, 118, 0xe8edf2);
    disc(c, x + 8, base - 120, 3, 0xffd23a);
    for (int i = 0; i < 30; i++) {                          /* a flag that waves, with a fish on it */
        int wy = (int)lround(2.2 * sin(i / 5.0 - t / 190.0) * i / 30.0);
        box(c, x + 9 + i, base - 115 + low + wy, 1, 20, 0xe2483d);
        if (i >= 7 && i <= 19) {
            int half = (int)lround(5 * sin((i - 7) / 12.0 * 3.14159));
            box(c, x + 9 + i, base - 105 + low + wy - half, 1, 2 * half + 1, 0xfff3b0);
        }
        if (i >= 20 && i <= 24)
            box(c, x + 9 + i, base - 105 + low + wy - (i - 19), 1, 2 * (i - 19) + 1, 0xfff3b0);
        if (i == 11)
            box(c, x + 9 + i, base - 106 + low + wy, 1, 2, 0x333333);
    }
}

/* `level` is the number of a built-in one (which says the world and the time of day), -1 for a file */
static void draw_game(struct canvas *c, const struct hop_game *g, const struct hop_level *lv, int level, int cam, int64_t t)
{
    int world = level < 0 ? (lv->world >= 0 ? lv->world : lv->water ? W_AQUARIUM : W_GARDEN) : level / 3 % WORLDS;
    draw_scene(c, world, level < 0 ? 0 : level % 3, cam, t);
    for (int tx = LM_MAX(0, cam / HOP_TILE - 1); tx <= (cam + c->w) / HOP_TILE && tx < lv->cols; tx++)
        for (int ty = 0; ty < HOP_ROWS; ty++)
            draw_tile(c, g, lv, world, tx, ty, tx * HOP_TILE - cam, t);
    draw_finish(c, g, lv, cam, t);
    draw_mice(c, g, cam);
    draw_things(c, g, cam, t);
    if (!g->over)
        draw_tom(c, g, cam, t);
    draw_hud(c, g);
}

/* ---- the map ---- */

/* a world is a page of the map, its three levels the places on it */
static void map_node(int i, int vw, int *x, int *y)
{
    static const int ys[3] = { 176, 126, 162 };
    *x = vw * (2 * (i % 3) + 1) / 6;
    *y = ys[i % 3];
}

/* `at` is where Tom is along the path: 0 = the first level, 1.5 = half way from the second to the third; the page is that of `pick` */
static void draw_map(struct canvas *c, double at, int pick, int face, int unlocked, const int *best, int64_t t)
{
    int first = pick / 3 * 3;
    draw_scene(c, pick / 3, 0, 0, t);
    if (pick / 3 == W_GARDEN)
        box(c, 0, 206, c->w, c->h - 206, 0x4fae3f);
    for (int i = first; i < first + 2; i++) {
        int x0, y0, x1, y1;
        map_node(i, c->w, &x0, &y0);
        map_node(i + 1, c->w, &x1, &y1);
        for (int k = 1; k < 12; k++)
            disc(c, x0 + (x1 - x0) * k / 12, y0 + (y1 - y0) * k / 12, 2, i + 1 < unlocked ? 0xfff3b0 : 0x6d8a6e);
    }
    for (int i = first; i < first + 3; i++) {
        int x, y;
        map_node(i, c->w, &x, &y);
        disc(c, x, y + 3, 17, 0x1d2b33);
        disc(c, x, y, 17, 0x3d2c1c);
        disc(c, x, y, 15, i >= unlocked ? 0x9aa0a8 : best[i] ? 0x3fae4a : 0xffc928);
        if (i >= unlocked) {                                /* a padlock */
            box(c, x - 4, y - 8, 9, 9, 0x4a4f58);
            box(c, x - 2, y - 6, 5, 7, 0x9aa0a8);
            box(c, x - 6, y - 1, 13, 10, 0x4a4f58);
        } else {
            number(c, x - 3, y - 5, i % 3 + 1);
        }
        if (i % 3 == 2) {                                   /* a boss lives here */
            box(c, x - 7, y - 30, 15, 10, 0x4a3526);
            box(c, x - 6, y - 23, 13, 2, 0xffc928);
            for (int k = 0; k < 3; k++)
                box(c, x - 6 + k * 5, y - 29, 3, 6, 0xffc928);
        }
    }
    double on = LM_CLAMP(at - first, 0, 2);
    int a = (int)on, b = LM_MIN(a + 1, 2), x0, y0, x1, y1;
    double u = on - a;
    map_node(a, c->w, &x0, &y0);
    map_node(b, c->w, &x1, &y1);
    static struct hop_game tom;
    memset(&tom, 0, sizeof(tom));
    bool still = u < 0.01 || u > 0.99;
    tom.ground = true;
    tom.face = face;
    tom.vx = still ? 0 : 60;
    tom.walked = at * 130;
    tom.x = x0 + (x1 - x0) * u - HOP_W / 2.0;
    tom.y = y0 + (y1 - y0) * u - 16 - HOP_H;
    draw_tom(c, &tom, 0, t);
}

static int cam_clamp(double cam, const struct hop_level *lv, int vw)
{
    return (int)lround(LM_CLAMP(cam, 0, LM_MAX(0, lv->cols * HOP_TILE - vw)));
}

/* ================================================================ the window ================================================================ */

enum prompt { P_NONE, P_WON, P_OVER, P_HELP, P_LEAVE, P_OPEN, P_SAVEAS, P_DISCARD };
enum { B_MAP, B_RESTART, B_PAUSE, B_EDIT, B_MUSIC, B_SOUND, B_HELP, B_COUNT };
enum { E_BACK, E_NEW, E_OPEN, E_SAVE, E_SAVEAS, E_UNDO, E_PLAY, E_CHECK, E_HELP, E_COUNT };
enum { K_LEFT, K_A, K_RIGHT, K_D, K_SPACE, K_UP, K_W, K_LSHIFT, K_RSHIFT, K_X, K_F, K_COUNT };
static const uint32_t k_code[K_COUNT] = { 105, 30, 106, 32, 57, 103, 17, 42, 54, 45, 33 };       /* evdev: where the key is */

/* what is kept from one evening to the next */
struct records {
    int unlocked;                   /* how many of the levels are open */
    int music, sounds;
    int steps[HOP_NLEVELS];         /* the best time of each in steps, 0 = not finished yet */
    int score[HOP_NLEVELS];         /* the most points made in it */
};

static void records_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/hop.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/hop.conf", h && *h ? h : ".");
}

static void records_load(struct records *r)
{
    *r = (struct records){ .unlocked = 1, .music = 1, .sounds = 1 };
    char path[PATH_MAX], line[128], key[32];
    records_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        int v, i;
        if (sscanf(line, "%31s = %d", key, &v) != 2 || v < 0)
            continue;
        if (!strcmp(key, "unlocked"))
            r->unlocked = LM_CLAMP(v, 1, HOP_NLEVELS);
        else if (!strcmp(key, "music"))
            r->music = v != 0;
        else if (!strcmp(key, "sounds"))
            r->sounds = v != 0;
        else if (sscanf(key, "steps%d", &i) == 1 && i >= 1 && i <= HOP_NLEVELS)
            r->steps[i - 1] = v;
        else if (sscanf(key, "score%d", &i) == 1 && i >= 1 && i <= HOP_NLEVELS)
            r->score[i - 1] = v;
    }
    fclose(f);
    for (int i = 0; i < HOP_NLEVELS; i++)               /* a level finished before there was a next one opens it now */
        if (r->steps[i])
            r->unlocked = LM_MAX(r->unlocked, LM_MIN(i + 2, HOP_NLEVELS));
}

static void records_save(const struct records *r)
{
    char path[PATH_MAX], dir[PATH_MAX];
    records_path(path, sizeof(path));
    snprintf(dir, sizeof(dir), "%s", path);
    for (char *p = dir + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(dir, 0700);
            *p = '/';
        }
    FILE *f = fopen(path, "w");
    if (!f)
        return;
    fprintf(f, "unlocked = %d\nmusic = %d\nsounds = %d\n", r->unlocked, r->music, r->sounds);
    for (int i = 0; i < HOP_NLEVELS; i++)
        fprintf(f, "steps%d = %d\nscore%d = %d\n", i + 1, r->steps[i], i + 1, r->score[i]);
    fclose(f);
}

/* A level was finished in `steps` with `score` points made in it; true when either is a new best. */
static bool records_won(struct records *r, int level, int steps, int score)
{
    bool best = false;
    if (!r->steps[level] || steps < r->steps[level]) {
        best = r->steps[level] != 0;
        r->steps[level] = steps;
    }
    if (score > r->score[level]) {
        best = best || r->score[level] != 0;
        r->score[level] = score;
    }
    r->unlocked = LM_MAX(r->unlocked, LM_MIN(level + 2, HOP_NLEVELS));
    return best;
}

struct app {
    struct wlwin win;
    bool map, focused, record;      /* the map is up; the window has the keyboard; the level just finished beat a record */
    int pick;                       /* the place on the map that is chosen, */
    double map_at;                  /* and where Tom is on his way there */
    struct records rec;
    struct hop_level lv;
    struct hop_game g;
    const char *file;
    int level;                      /* which of the garden's levels */
    struct hop_game entry;          /* the game as this level began: what R goes back to */
    bool down[K_COUNT];
    bool fire_tap;
    bool jump_tap;                  /* a jump key went down since the last step: a tap shorter than a frame still counts */
    double cam, owed;               /* the camera's left edge; seconds not yet stepped */
    int64_t last_ms;
    bool paused, ended;             /* ended: the card for the flag or the last life has been shown */
    double px, py;
    int hover;
    struct wlrail_anim ran;
    enum prompt prompt;
    int pc_hover, pc_down;
    char msg[200];
    uint32_t *low, *big;            /* the picture in game pixels, and enlarged */
    size_t low_n, big_n;
    bool edit, test;                /* the drawing board is up; the level on it is being tried */
    bool ed_loaded, ed_dirty, stroke_hit;
    struct hopedit ed;
    char ed_path[PATH_MAX];         /* the file it was opened from or saved to, "" = none */
    int ed_cam, tool, stroke;       /* stroke: 1 drawing, 2 erasing */
    int hx, hy;                     /* the cell under the pointer, hx -1 = none */
    int bar_grab, after;
    pid_t check;                    /* the child that tries the level */
    int check_fd;
    struct wlpicker pk;
    struct wlclip clip;
    char field[PATH_MAX], cmsg[200];
};

static bool custom(const struct app *a) { return a->file || a->test; }
static void to_editor(struct app *a);
static void draft_save(struct app *a);
static void check_poll(struct app *a);

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }
static bool running(const struct app *a) { return !a->paused && a->prompt == P_NONE && !a->map && !a->edit; }

struct lay {
    int k, vw;                      /* physical pixels to a game pixel; the view's width in game pixels */
    int x, y;                       /* where it is drawn, logical */
};

static void layout(const struct app *a, struct lay *L)
{
    int s = wlwin_scale(&a->win);
    int aw = a->win.bw - WLRAIL_W, ah = a->win.bh - STAT_H;
    L->k = LM_MAX(1, LM_MIN(ah * s / VIEW_H, aw * s / 256));
    L->vw = LM_MAX(64, LM_MIN(LM_MIN(aw * s / L->k, VIEW_MAX_W), a->lv.cols * HOP_TILE));
    L->x = WLRAIL_W + (aw - L->vw * L->k / s) / 2;
    L->y = (ah - VIEW_H * L->k / s) / 2;
}

static void keys_release(struct app *a)
{
    memset(a->down, 0, sizeof(a->down));
    a->jump_tap = a->fire_tap = false;
}

static int read_level(struct hop_level *lv, const char *file, int level, char *err, int errn)
{
    if (!file)
        return hop_level_parse(lv, HOP_LEVELS[level], err, errn);
    FILE *f = fopen(file, "r");
    if (!f) {
        snprintf(err, (size_t)errn, "%s", strerror(errno));
        return -1;
    }
    static char text[HOP_ROWS * (HOP_MAX_COLS + 2) + 2];
    size_t n = fread(text, 1, sizeof(text) - 1, f);
    fclose(f);
    if (n == sizeof(text) - 1) {
        snprintf(err, (size_t)errn, tr("the file is too big for a level"));
        return -1;
    }
    text[n] = 0;
    return hop_level_parse(lv, text, err, errn);
}

enum start { START_NEW, START_AGAIN, START_NEXT };

/* A new game, the same level again as it was entered, or on to the next one. */
static void begin(struct app *a, enum start how)
{
    a->msg[0] = 0;
    if (a->test) {
        hop_reset(&a->g, &a->lv);
    } else if (a->file) {                                   /* a level that is being made: what was saved is what is played */
        static struct hop_level fresh;
        char err[160];
        if (read_level(&fresh, a->file, 0, err, sizeof(err)) == 0)
            a->lv = fresh;
        else
            snprintf(a->msg, sizeof(a->msg), "%.180s", err);
        hop_reset(&a->g, &a->lv);
    } else {
        char err[160];
        if (how == START_NEXT)
            a->level++;
        if (read_level(&a->lv, NULL, a->level, err, sizeof(err)) < 0)
            abort();
        if (how == START_NEXT)
            hop_next(&a->g, &a->lv);
        else if (how == START_AGAIN)
            a->g = a->entry;
        else
            hop_reset(&a->g, &a->lv);
    }
    a->entry = a->g;
    a->cam = 0;
    a->owed = 0;
    a->paused = a->ended = a->map = a->record = false;
    a->prompt = P_NONE;
    keys_release(a);
    a->win.redraw = true;
}

static void to_map(struct app *a)
{
    a->map = true;
    a->paused = a->edit = a->test = false;
    a->prompt = P_NONE;
    a->pick = LM_MIN(a->level, a->rec.unlocked - 1);
    a->map_at = a->pick;
    a->msg[0] = 0;
    keys_release(a);
    a->win.redraw = true;
}

static void play_level(struct app *a, int level)
{
    if (level < 0 || level >= a->rec.unlocked)
        return;
    a->level = level;
    begin(a, START_NEW);
}

/* What happened in the rules since the last picture, as sounds and records. */
static void events(struct app *a, int ev, int stomps_before)
{
    static const struct { int ev, sfx; } k[] = {
        { HOP_EV_JUMP, HS_JUMP }, { HOP_EV_FISH, HS_FISH }, { HOP_EV_BOX, HS_BOX }, { HOP_EV_STOMP, HS_STOMP },
        { HOP_EV_HURT, HS_HURT }, { HOP_EV_FELL, HS_FELL }, { HOP_EV_POWER, HS_POWER }, { HOP_EV_SHRINK, HS_SHRINK },
        { HOP_EV_POST, HS_POST }, { HOP_EV_KICK, HS_KICK }, { HOP_EV_THROW, HS_THROW }, { HOP_EV_BOSS, HS_KING },
        { HOP_EV_LIFE, HS_LIFE }, { HOP_EV_WON, HS_WON }, { HOP_EV_OVER, HS_OVER },
    };
    for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
        if (ev & k[i].ev)
            hs_play(k[i].sfx);
    if (a->g.stomps > stomps_before && !(ev & (HOP_EV_STOMP | HOP_EV_BOX)))         /* a mouse taken by Filip or by the yarn */
        hs_play(HS_STOMP);
    if ((ev & HOP_EV_WON) && !custom(a)) {
        a->record = records_won(&a->rec, a->level, (int)a->g.steps, a->g.score - a->entry.score);
        records_save(&a->rec);
    }
}

static int tune_now(const struct app *a)
{
    if (a->map)
        return HS_MAP;
    if (a->edit)
        return HS_QUIET;
    if (a->g.won || a->g.over)
        return HS_QUIET;
    if (a->g.boss.state == HOP_B_AWAKE)
        return HS_BOSS;
    static const int later[] = { HS_ROOFS, HS_WATER_TUNE, HS_CELLAR };
    if (custom(a)) {
        int w = a->lv.world >= 0 ? a->lv.world : a->lv.water ? W_AQUARIUM : W_GARDEN;
        return w ? later[w - 1] : HS_DAY;
    }
    return a->level < 3 ? HS_DAY + a->level : later[a->level / 3 - 1];
}

static void advance(struct app *a, int64_t now)
{
    double dt = (double)LM_CLAMP(now - a->last_ms, 0, 50) / 1000.0;
    a->last_ms = now;
    hs_tune(tune_now(a));
    hs_set(a->rec.music, a->rec.sounds, a->focused && !a->paused);
    check_poll(a);
    if (a->map) {
        if ((int)(a->map_at + 0.5) / 3 != a->pick / 3)      /* another page: he is there */
            a->map_at = a->pick;
        double way = a->pick - a->map_at, by = dt * 1.6;
        a->map_at = fabs(way) <= by ? a->pick : a->map_at + (way < 0 ? -by : by);
        a->win.redraw = true;
        return;
    }
    if (!running(a))
        return;
    int stomps = a->g.stomps;
    a->owed += dt;
    while (a->owed >= 1.0 / HOP_HZ) {
        a->owed -= 1.0 / HOP_HZ;
        struct hop_keys k = {
            .left = a->down[K_LEFT] || a->down[K_A],
            .right = a->down[K_RIGHT] || a->down[K_D],
            .run = a->down[K_LSHIFT] || a->down[K_RSHIFT],
            .jump = a->down[K_SPACE] || a->down[K_UP] || a->down[K_W] || a->jump_tap,
            .fire = a->down[K_X] || a->down[K_F] || a->fire_tap,
        };
        a->jump_tap = a->fire_tap = false;
        hop_step(&a->g, &a->lv, k);
    }
    if (a->g.ev & HOP_EV_BACK)
        a->cam = 0;
    events(a, a->g.ev, stomps);
    a->g.ev = 0;
    if (!a->ended && (a->g.over || a->g.won_t >= HOP_HZ * 8 / 5)) {
        a->ended = true;
        a->prompt = a->g.over ? P_OVER : P_WON;
        a->pc_hover = a->pc_down = -1;
        keys_release(a);
    }
    if (!a->g.dead) {
        struct lay L;
        layout(a, &L);
        double want = a->g.x + hop_w(&a->g) / 2.0 - L.vw * 0.42 + a->g.vx * 0.22;          /* a little ahead of him, the way he goes */
        a->cam += (want - a->cam) * (1 - exp(-dt * 5.5));
        a->cam = LM_CLAMP(a->cam, 0, LM_MAX(0, a->lv.cols * HOP_TILE - L.vw));
    }
    a->win.redraw = true;
}

static void rails(const struct app *a, struct wlrail *L);

static void ic_restart(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    wlrail_ic_new(w, cx, cy, c, bg);
}

static void ic_pause(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 5, cy - 6, 4, 12, c);
    wlwin_fill(w, cx + 2, cy - 6, 4, 12, c);
}

static void ic_map(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_round_fill(w, cx - 7, cy + 1, 6, 6, 3, c);
    wlwin_round_fill(w, cx - 3, cy - 7, 6, 6, 3, c);
    wlwin_round_fill(w, cx + 2, cy + 1, 6, 6, 3, c);
}

static void ic_music(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 2, cy - 7, 8, 3, c);
    wlwin_fill(w, cx - 2, cy - 7, 2, 11, c);
    wlwin_fill(w, cx + 4, cy - 7, 2, 11, c);
    wlwin_round_fill(w, cx - 6, cy + 1, 6, 6, 3, c);
    wlwin_round_fill(w, cx, cy + 1, 6, 6, 3, c);
}

static void ic_sound(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    wlwin_fill(w, cx - 7, cy - 3, 4, 6, c);
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - 3 + i, cy - 3 - i, 1, 6 + 2 * i, c);
    wlwin_fill(w, cx + 4, cy - 3, 2, 6, c);
    wlwin_fill(w, cx + 7, cy - 6, 2, 12, c);
}

static void ic_edit(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 10; i++)
        wlwin_fill(w, cx - 4 + i, cy + 2 - i, 4, 3, c);
    wlwin_fill(w, cx - 7, cy + 4, 3, 3, c);
}

static void ic_play(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 12; i++)
        wlwin_fill(w, cx - 5 + i, cy - 7 + (i + 1) / 2, 1, 14 - (i + 1) / 2 * 2, c);
}

static void ic_check(struct wlwin *w, int cx, int cy, uint32_t c, uint32_t bg)
{
    (void)bg;
    for (int i = 0; i < 5; i++)
        wlwin_fill(w, cx - 7 + i, cy - 1 + i, 3, 4, c);
    for (int i = 0; i < 10; i++)
        wlwin_fill(w, cx - 2 + i, cy + 3 - i, 3, 4, c);
}

static void rails(const struct app *a, struct wlrail *L)
{
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    if (a->edit) {
        static const char *const tips[E_COUNT] = { N_("Map  Esc"), N_("New  Ctrl+N"), N_("Open  Ctrl+O"), N_("Save  Ctrl+S"), N_("Save as  Ctrl+Shift+S"), N_("Undo  Ctrl+Z"), N_("Try the level  Enter"), N_("Can it be finished?"), N_("Help  F1") };
        static void (*const icons[E_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_map, wlrail_ic_new, wlrail_ic_open, wlrail_ic_save, wlrail_ic_saveas, wlrail_ic_undo, ic_play, ic_check, NULL };
        const uint32_t base[E_COUNT] = { lm_theme.btn_blue, lm_theme.btn_slate, lm_theme.btn_amber, lm_theme.btn_teal, lm_theme.btn_olive, lm_theme.btn_slate, lm_theme.btn_green, lm_theme.btn_purple, lm_theme.btn_rose };
        const uint32_t lite[E_COUNT] = { lm_theme.btn_blue, lm_theme.btn_slate_lit, lm_theme.btn_amber_lit, lm_theme.btn_teal_lit, lm_theme.btn_olive_lit, lm_theme.btn_slate_lit, lm_theme.btn_green_lit, lm_theme.btn_purple_lit, lm_theme.btn_rose_lit };
        L->n = E_COUNT;
        for (int i = 0; i < E_COUNT; i++)
            L->it[i] = (struct wlrail_item){ .tip = tr(tips[i]), .icon = icons[i], .text = i == E_HELP ? "?" : NULL, .base = base[i], .lite = lite[i], .show = true,
                                             .idle = i == E_UNDO && !a->ed.n, .lit = i == E_CHECK && a->check > 0,
                                             .gap = i == E_NEW || i == E_UNDO || i == E_PLAY, .bottom = i == E_HELP };
        return;
    }
    static const char *const tips[B_COUNT] = { N_("Map  Backspace"), N_("This level again  R"), N_("Pause  P"), N_("Make a level  E"), N_("Music  M"), N_("Sounds  N"), N_("Keys  F1") };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_map, ic_restart, ic_pause, ic_edit, ic_music, ic_sound, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_teal, lm_theme.btn_purple, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green_lit, lm_theme.btn_amber_lit, lm_theme.btn_teal_lit, lm_theme.btn_purple_lit, lm_theme.btn_slate_lit, lm_theme.btn_rose_lit };
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = i == B_MAP && a->test ? tr("Back to the editor  Esc") : tr(tips[i]), .icon = i == B_MAP && a->test ? ic_edit : icons[i],
                                         .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i],
                                         .show = i == B_EDIT ? a->map : i != B_MAP || !a->file, .idle = a->map && (i == B_MAP || i == B_RESTART || i == B_PAUSE),
                                         .lit = (i == B_PAUSE && a->paused) || (i == B_MUSIC && a->rec.music) || (i == B_SOUND && a->rec.sounds),
                                         .gap = i == B_MUSIC, .bottom = i == B_HELP };
}

static void press_editor(struct app *a, int i);

static void press_button(struct app *a, int i)
{
    if (a->edit) {
        press_editor(a, i);
        return;
    }
    switch (i) {
    case B_EDIT:
        if (a->map)
            to_editor(a);
        break;
    case B_MAP:
        if (a->test) {
            to_editor(a);
            break;
        }
        if (a->file || a->map)
            break;
        if (a->ended || a->g.steps == 0)
            to_map(a);
        else {
            a->prompt = P_LEAVE;
            a->pc_hover = a->pc_down = -1;
            keys_release(a);
        }
        break;
    case B_RESTART:
        if (a->map)
            break;
        if (a->g.over && !custom(a))
            a->level = 0;
        begin(a, a->g.over ? START_NEW : START_AGAIN);
        break;
    case B_PAUSE:
        if (a->prompt == P_NONE && !a->map) {
            a->paused = !a->paused;
            keys_release(a);
        }
        break;
    case B_MUSIC:
        a->rec.music = !a->rec.music;
        records_save(&a->rec);
        break;
    case B_SOUND:
        a->rec.sounds = !a->rec.sounds;
        records_save(&a->rec);
        break;
    case B_HELP:
        a->prompt = P_HELP;
        a->pc_hover = a->pc_down = -1;
        keys_release(a);
        break;
    default: break;
    }
    a->win.redraw = true;
}

/* ---- the cards ---- */

static void card_rect(const struct app *a, struct wlcard *c, int *nb)
{
    *nb = a->prompt == P_HELP ? 1 : 2;
    c->w = LM_MIN(a->prompt == P_HELP ? 600 : 400, a->win.bw - 16);
    c->h = LM_MIN(a->prompt == P_HELP ? 410 : a->prompt == P_LEAVE || a->prompt == P_DISCARD ? 130 : 200, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static const char *const HELP_LINES[] = {
    N_("Left and Right (or A and D) walk, Shift runs."),
    N_("Space, Up or W jumps: hold it for a high jump, tap it for a hop."),
    N_("Jump on a mouse. From the side it bites, and Tom has nine lives."),
    N_("Cardboard boxes are opened with the head: fish, a cat coin, yarn, a life."),
    N_("Under water every press of Space is a stroke upward."),
    N_("The coin makes Tom big: a bite then takes his size and not a life."),
    N_("With the yarn (and its red scarf) X or F throws a ball."),
    N_("Walk into Filip to send him sliding. With Shift held Tom picks him up,"),
    N_("he is a shield then; let Shift go and off he slides."),
    N_("A green sign is where a lost life starts again. 50 fish give a life back."),
    N_("P or Esc pauses, R plays this level again, Backspace goes to the map."),
    N_("M switches the music, N the sounds."),
};

static const char *const ED_HELP_LINES[] = {
    N_("Choose a thing above the picture and draw with the left mouse button."),
    N_("The right mouse button erases, Ctrl+Z takes a stroke back."),
    N_("The wheel, the bar below or Left and Right move along the level."),
    N_("A level needs Tom (where he starts) and a flag. With a boss on it"),
    N_("the flag is free only when the boss is down."),
    N_("Enter tries the level at once, Esc comes back to the drawing."),
    N_("The tick asks whether the flag, the fish and the boxes can be reached."),
    N_("World is how the level looks and sounds; Water makes it one to swim in."),
    N_("- and + change the width by 16 tiles (with Shift by 64)."),
    N_("What you draw is kept when you leave. Ctrl+S saves it as a file,"),
    N_("which can be played with  mellagui-hop --file NAME.txt"),
};

static void ed_replace(struct app *a, int what);

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    wlcard_frame(w, &c, c.w, c.h, a->prompt == P_WON ? tr("Level done") : a->prompt == P_OVER ? tr("Game over") : a->prompt == P_LEAVE ? tr("Map") : a->prompt == P_DISCARD ? tr("Not saved") : a->edit ? tr("Making a level") : tr("Keys"), lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    bool more = a->prompt == P_WON && !custom(a) && a->level + 1 < HOP_NLEVELS;
    const char *labels[2] = { a->prompt == P_LEAVE ? tr("Stay") : a->prompt == P_DISCARD ? tr("Cancel") : a->prompt == P_HELP || a->file ? tr("Close") : a->test ? tr("Editor") : tr("Map"),
                              a->prompt == P_LEAVE ? tr("Leave") : a->prompt == P_DISCARD ? tr("Discard") : more ? tr("Next level") : tr("Play again") };
    uint32_t cols[2] = { a->prompt == P_HELP ? lm_theme.btn_blue : lm_theme.btn_grey, lm_theme.btn_green };
    if (a->prompt == P_WON || a->prompt == P_OVER) {
        char line[120];
        int s = (int)(a->g.steps / HOP_HZ);
        if (a->prompt == P_WON && !more && !custom(a))
            snprintf(line, sizeof(line), trn("The whole house is safe! Tom has %d life left.", "The whole house is safe! Tom has %d lives left.", a->g.lives), a->g.lives);
        else if (a->prompt == P_WON)
            snprintf(line, sizeof(line), trn("Tom made it in %d:%02d with %d life left.", "Tom made it in %d:%02d with %d lives left.", a->g.lives), s / 60, s % 60, a->g.lives);
        else
            snprintf(line, sizeof(line), tr("That was the ninth life."));
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
        snprintf(line, sizeof(line), tr("Fish %d, mice %d."), a->g.fish, a->g.stomps);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
        snprintf(line, sizeof(line), tr("Score %d."), a->g.score);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + 2 * (LM_FONT_H + 6), line, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
        if (a->prompt == P_WON && a->record)
            wlwin_text_bold(w, c.x + WLCARD_PAD, c.y + 46 + 3 * (LM_FONT_H + 6), tr("A new record!"), 1, 0xffc928u, c.w - 2 * WLCARD_PAD);
    } else if (a->prompt == P_LEAVE) {
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, tr("Give this game up and go to the map?"), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    } else if (a->prompt == P_DISCARD) {
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, tr("The level on the board has changes that are not saved."), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    } else {
        const char *const *lines = a->edit ? ED_HELP_LINES : HELP_LINES;
        size_t n = a->edit ? sizeof(ED_HELP_LINES) / sizeof(ED_HELP_LINES[0]) : sizeof(HELP_LINES) / sizeof(HELP_LINES[0]);
        for (size_t i = 0; i < n; i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 42 + (int)i * (LM_FONT_H + 6), tr(lines[i]), 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    if (a->prompt == P_DISCARD) {
        if (which == 1)
            ed_replace(a, a->after);
        else
            a->prompt = P_NONE;
        a->win.redraw = true;
        return;
    }
    if ((a->prompt == P_WON || a->prompt == P_OVER) && which == 0 && a->test) {
        to_editor(a);
        return;
    }
    if ((a->prompt == P_LEAVE && which == 1) || ((a->prompt == P_WON || a->prompt == P_OVER) && which == 0 && !a->file)) {
        to_map(a);
        return;
    }
    if ((a->prompt == P_WON || a->prompt == P_OVER) && which == 1) {
        bool more = a->prompt == P_WON && !custom(a) && a->level + 1 < HOP_NLEVELS;
        begin(a, more ? START_NEXT : START_NEW);
        if (!more && !custom(a)) {                            /* a new game is from the first level */
            a->level = 0;
            begin(a, START_NEW);
        }
        return;
    }
    a->prompt = P_NONE;
    a->win.redraw = true;
}

/* ---- paint ---- */

static void *room(void *p, size_t *have, size_t want)
{
    if (want <= *have)
        return p;
    void *q = realloc(p, want * sizeof(uint32_t));
    if (!q)
        abort();
    *have = want;
    return q;
}

static bool solvable(const struct hop_level *lv, bool big, char *missed, int missedn);

/* ================================================================ the level editor ================================================================ */

static const struct { char c; const char *name; } TOOLS[] = {
    { '.', N_("Eraser (or the right mouse button)") }, { '#', N_("Ground") }, { 'B', N_("Bricks") }, { 'X', N_("Stone") }, { '=', N_("Plank: jumped through from below") },
    { '^', N_("Spike: bites") }, { 'o', N_("Fish") }, { '?', N_("Box with a fish") }, { 'C', N_("Box with the cat coin") }, { 'Y', N_("Box with yarn") }, { '9', N_("Box with a life") },
    { 'T', N_("Filip the turtle") }, { 'm', N_("Mouse") }, { 'g', N_("Gull") }, { 'p', N_("Angry fish") }, { 'd', N_("Dust bunny") },
    { 'K', N_("Boss: the Rat King") }, { 'G', N_("Boss: the Gull Baron") }, { 'N', N_("Boss: the Pike") }, { 'V', N_("Boss: the Big Vacuum") },
    { 'S', N_("Where Tom starts") }, { 'P', N_("Checkpoint") }, { 'F', N_("The flag: the end of the level") },
};
#define NTOOLS ((int)(sizeof(TOOLS) / sizeof(TOOLS[0])))

/* what is above the picture: the tools, then the worlds, the water and the width */
enum { U_TOOL = 0, U_WORLD = 100, U_WATER = 200, U_NARROWER, U_COLS, U_WIDER };
struct uitem { int id, x, y, w, h; };
struct uilay { struct uitem it[NTOOLS + WORLDS + 4]; int n, bottom; };

static void ed_flow(const struct app *a, struct uilay *U)
{
    int x0 = WLRAIL_W + 6, x = x0, y = 6, right = a->win.bw - 6;
    U->n = 0;
#define ADD(ID, W, H) do { if (x + (W) > right && x > x0) { x = x0; y += (H) + 3; } U->it[U->n++] = (struct uitem){ ID, x, y, W, H }; x += (W) + 3; } while (0)
    for (int i = 0; i < NTOOLS; i++)
        ADD(U_TOOL + i, 32, 32);
    x = x0;
    y += 38;
    for (int i = 0; i < WORLDS; i++)
        ADD(U_WORLD + i, 82, 24);
    x += 10;
    ADD(U_WATER, 62, 24);
    x += 10;
    ADD(U_NARROWER, 26, 24);
    ADD(U_COLS, 78, 24);
    ADD(U_WIDER, 26, 24);
#undef ADD
    U->bottom = y + 24 + 6;
}

struct edlay { int k, vw, x, y; struct wlsbar bar; };

static void ed_layout(const struct app *a, struct edlay *L)
{
    struct uilay U;
    ed_flow(a, &U);
    int s = wlwin_scale(&a->win), bar = wlsbar_w();
    int aw = a->win.bw - WLRAIL_W, ah = a->win.bh - STAT_H - U.bottom - bar - 2;
    L->k = LM_MAX(1, LM_MIN(ah * s / VIEW_H, aw * s / 256));
    L->vw = LM_MAX(64, LM_MIN(LM_MIN(aw * s / L->k, VIEW_MAX_W), a->ed.p.cols * HOP_TILE));
    L->x = WLRAIL_W + (aw - L->vw * L->k / s) / 2;
    L->y = U.bottom;
    L->bar = (struct wlsbar){ L->x, L->y + VIEW_H * L->k / s + 2, L->vw * L->k / s, bar, a->ed.p.cols * HOP_TILE, L->vw, a->ed_cam };
}

static void ed_scroll(struct app *a, int to)
{
    struct edlay L;
    ed_layout(a, &L);
    a->ed_cam = LM_CLAMP(to, 0, LM_MAX(0, a->ed.p.cols * HOP_TILE - L.vw));
    a->win.redraw = true;
}

static void levels_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/hop-levels", x);
    else
        snprintf(out, n, "%s/.local/share/mellagui/hop-levels", h && *h ? h : ".");
    for (char *p = out + 1; ; p++)
        if (*p == '/' || !*p) {
            char was = *p;
            *p = 0;
            mkdir(out, 0700);
            *p = was;
            if (!was)
                break;
        }
}

static bool write_whole(const char *path, const char *a, const char *b)
{
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    bool ok = fputs(a, f) >= 0 && fputs(b, f) >= 0;
    ok = !fclose(f) && ok;
    if (ok && rename(tmp, path) == 0)
        return true;
    unlink(tmp);
    return false;
}

static int read_text(const char *path, char out[HOPEDIT_TEXT_MAX + PATH_MAX])
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t n = fread(out, 1, HOPEDIT_TEXT_MAX + PATH_MAX - 1, f);
    fclose(f);
    out[n] = 0;
    return n == HOPEDIT_TEXT_MAX + PATH_MAX - 1 ? -1 : 0;
}

/* What is on the drawing board is kept beside the levels, with the name of its file and whether it was saved there: nothing is lost by leaving. */
static void draft_save(struct app *a)
{
    if (!a->ed_loaded)
        return;
    char dir[PATH_MAX], path[PATH_MAX + 16], head[PATH_MAX + 32];
    static char text[HOPEDIT_TEXT_MAX];
    levels_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/.draft", dir);
    snprintf(head, sizeof(head), "@file %s\n%s", a->ed_path, a->ed_dirty ? "@unsaved\n" : "");
    hopedit_text(&a->ed, text);
    write_whole(path, head, text);
}

static void draft_load(struct app *a)
{
    if (a->ed_loaded)
        return;
    a->ed_loaded = true;
    char dir[PATH_MAX], path[PATH_MAX + 16], err[160];
    static char text[HOPEDIT_TEXT_MAX + PATH_MAX];
    levels_dir(dir, sizeof(dir));
    snprintf(path, sizeof(path), "%s/.draft", dir);
    a->ed_path[0] = 0;
    a->ed_dirty = false;
    if (read_text(path, text) < 0 || hopedit_load(&a->ed, text, err, sizeof(err)) < 0) {
        hopedit_new(&a->ed);
        return;
    }
    if (!strncmp(text, "@file ", 6))
        snprintf(a->ed_path, sizeof(a->ed_path), "%.*s", (int)strcspn(text + 6, "\n"), text + 6);
    a->ed_dirty = strstr(text, "\n@unsaved\n") != NULL;
}

static void check_stop(struct app *a)
{
    if (a->check <= 0)
        return;
    kill(a->check, SIGKILL);
    waitpid(a->check, NULL, 0);
    close(a->check_fd);
    a->check = 0;
}

static void ed_say(struct app *a, const char *text)
{
    snprintf(a->msg, sizeof(a->msg), "%s", text);
    a->win.redraw = true;
}

static void to_editor(struct app *a)
{
    draft_load(a);
    a->edit = true;
    a->map = a->test = a->paused = false;
    a->prompt = P_NONE;
    a->msg[0] = 0;
    a->stroke = 0;
    a->bar_grab = -1;
    keys_release(a);
    a->win.redraw = true;
}

static void ed_leave(struct app *a)
{
    check_stop(a);
    draft_save(a);
    a->edit = false;
    to_map(a);
}

static void ed_play(struct app *a)
{
    static char text[HOPEDIT_TEXT_MAX];
    char err[160];
    hopedit_text(&a->ed, text);
    static struct hop_level lv;
    if (hop_level_parse(&lv, text, err, sizeof(err)) < 0) {
        ed_say(a, err);
        return;
    }
    check_stop(a);
    draft_save(a);
    a->lv = lv;
    a->edit = false;
    a->test = true;
    begin(a, START_NEW);
}

static void ed_check(struct app *a)
{
    static char text[HOPEDIT_TEXT_MAX];
    char err[160];
    static struct hop_level lv;
    hopedit_text(&a->ed, text);
    if (hop_level_parse(&lv, text, err, sizeof(err)) < 0) {
        ed_say(a, err);
        return;
    }
    if (lv.finish < 0) {
        ed_say(a, tr("There is no flag yet"));
        return;
    }
    check_stop(a);
    int fd[2];
    if (pipe(fd) < 0)
        return;
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        char missed[100], line[180];
        if (!solvable(&lv, false, missed, sizeof(missed)))
            snprintf(line, sizeof(line), tr("I found no way to the flag"));
        else if (missed[0])
            snprintf(line, sizeof(line), tr("The flag can be reached, but not the %s"), missed);
        else
            snprintf(line, sizeof(line), tr("All good: the flag, every fish and every box can be reached"));
        ssize_t w = write(fd[1], line, strlen(line));
        _exit(w < 0);
    }
    close(fd[1]);
    if (pid < 0) {
        close(fd[0]);
        return;
    }
    a->check = pid;
    a->check_fd = fd[0];
    ed_say(a, tr("Tom is trying the level..."));
}

static void check_poll(struct app *a)
{
    int st;
    if (a->check <= 0 || waitpid(a->check, &st, WNOHANG) != a->check)
        return;
    char line[180];
    ssize_t n = read(a->check_fd, line, sizeof(line) - 1);
    line[LM_MAX(n, 0)] = 0;
    close(a->check_fd);
    a->check = 0;
    ed_say(a, n > 0 ? line : tr("The check did not finish"));
}

static bool txt_file(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && !strcasecmp(name + n - 4, ".txt");
}

static void file_prompt(struct app *a, enum prompt p)
{
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    a->prompt = p;
    if (p == P_SAVEAS)
        snprintf(a->field, sizeof(a->field), "%s", a->ed_path[0] ? a->ed_path : "my-level.txt");
    else
        a->field[0] = 0;
    wltext_end(a->field);
    wlpicker_reset(&a->pk);
    a->cmsg[0] = 0;
    a->pc_hover = a->pc_down = -1;
    a->win.redraw = true;
}

static bool ed_write(struct app *a, const char *path)
{
    static char text[HOPEDIT_TEXT_MAX];
    hopedit_text(&a->ed, text);
    if (!write_whole(path, "", text)) {
        snprintf(a->cmsg, sizeof(a->cmsg), tr("Could not save: %s"), strerror(errno));
        ed_say(a, a->cmsg);
        return false;
    }
    if (path != a->ed_path)
        snprintf(a->ed_path, sizeof(a->ed_path), "%s", path);
    a->ed_dirty = false;
    draft_save(a);
    snprintf(a->msg, sizeof(a->msg), tr("Saved %.180s"), path);
    a->win.redraw = true;
    return true;
}

static void ed_save(struct app *a)
{
    if (a->ed_path[0])
        ed_write(a, a->ed_path);
    else
        file_prompt(a, P_SAVEAS);
}

/* New or Open: at once when nothing would be lost, after a question otherwise. */
static void ed_replace(struct app *a, int what)
{
    if (a->ed_dirty && a->prompt != P_DISCARD) {
        a->after = what;
        a->prompt = P_DISCARD;
        a->pc_hover = a->pc_down = -1;
        a->win.redraw = true;
        return;
    }
    a->prompt = P_NONE;
    if (what == 'o') {
        file_prompt(a, P_OPEN);
        return;
    }
    check_stop(a);
    hopedit_new(&a->ed);
    a->ed_path[0] = 0;
    a->ed_dirty = false;
    a->msg[0] = 0;
    ed_scroll(a, 0);
}

static void file_accept(struct app *a)
{
    char dir[PATH_MAX], path[PATH_MAX], err[160];
    levels_dir(dir, sizeof(dir));
    if (!a->field[0]) {
        snprintf(a->cmsg, sizeof(a->cmsg), a->prompt == P_OPEN ? tr("Choose a level") : tr("Give the level a name"));
        return;
    }
    lm_resolve_path(dir, a->field, path, sizeof(path));
    struct stat st;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        if (a->field[strlen(a->field) - 1] != '/' && strlen(a->field) + 2 < sizeof(a->field))
            strcat(a->field, "/");
        wltext_end(a->field);
        wlpicker_typed(&a->pk);
        return;
    }
    if (a->prompt == P_SAVEAS) {
        if (!txt_file(path) && strlen(path) + 5 < sizeof(path))
            strcat(path, ".txt");
        if (ed_write(a, path))
            a->prompt = P_NONE;
        return;
    }
    static char text[HOPEDIT_TEXT_MAX + PATH_MAX];
    if (read_text(path, text) < 0) {
        snprintf(a->cmsg, sizeof(a->cmsg), tr("That file cannot be read as a level"));
        return;
    }
    if (hopedit_load(&a->ed, text, err, sizeof(err)) < 0) {
        snprintf(a->cmsg, sizeof(a->cmsg), "%s", err);
        return;
    }
    check_stop(a);
    snprintf(a->ed_path, sizeof(a->ed_path), "%s", path);
    a->ed_dirty = false;
    a->prompt = P_NONE;
    a->msg[0] = 0;
    ed_scroll(a, 0);
    draft_save(a);
}

static void file_layout(const struct app *a, struct wlcard *c, int *fx, int *fy, int *fw, int *ly, int *rows)
{
    *rows = wlpicker_fit(a->win.bh, 200);
    c->w = LM_MIN(LM_CLAMP(a->win.bw - 16, 260, 560), a->win.bw - 16);
    c->h = LM_MIN(WLCARD_PAD + 24 + 34 + (*rows ? *rows * WLPICKER_ROW_H + 12 : 0) + 20 + WLCARD_BTN_H + WLCARD_PAD, a->win.bh - 16);
    wlcard_center(&a->win, c);
    *fx = c->x + WLCARD_PAD;
    *fy = c->y + WLCARD_PAD + 24;
    *fw = c->w - 2 * WLCARD_PAD;
    *ly = *fy + 34;
}

static void paint_file_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int fx, fy, fw, ly, rows;
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    file_layout(a, &c, &fx, &fy, &fw, &ly, &rows);
    wlcard_frame(w, &c, c.w, c.h, a->prompt == P_OPEN ? tr("Open a level") : tr("Save the level as"), lm_theme.accent, lm_theme.bar, lm_theme.accent);
    wlwin_round_fill(w, fx, fy, fw, 28, 14, lm_theme.background);
    wltext_paint(w, fx + 12, fy + 6, fw - 24, a->field, true, lm_theme.text_soft, lm_theme.button_hover, lm_theme.text_soft);
    if (rows)
        wlpicker_paint(w, &a->pk, dir, a->field, fx, ly, fw, rows, a->px, a->py, true);
    if (a->cmsg[0])
        wlwin_text(w, fx, c.y + c.h - WLCARD_PAD - WLCARD_BTN_H - 24, a->cmsg, 1, lm_theme.caution, fw);
    const char *labels[2] = { tr("Cancel"), a->prompt == P_OPEN ? tr("Open") : tr("Save") };
    uint32_t cols[2] = { lm_theme.btn_slate, lm_theme.btn_blue };
    wlcard_buttons(w, &c, labels, 2, cols, a->pc_hover, -1, lm_theme.on_colour);
}

static void file_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int fx, fy, fw, ly, rows;
    char dir[PATH_MAX];
    levels_dir(dir, sizeof(dir));
    file_layout(a, &c, &fx, &fy, &fw, &ly, &rows);
    w->redraw = true;
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (wlcard_drag_motion(w, &c, a->px, a->py))
            return;
        wlpicker_motion(&a->pk, dir, a->field, ly, rows, a->py);
        a->pc_hover = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
    } else if (op == LM_WL_POINTER_EVT_AXIS && args[1].u == 0) {
        wlpicker_wheel(&a->pk, args[2].f > 0 ? 1 : -1);
    } else if (op == LM_WL_POINTER_EVT_BUTTON) {
        a->clip.serial = args[0].u;
        if (args[3].u == 0) {
            wlcard_drag_release(w);
            wlpicker_release(&a->pk);
            return;
        }
        uint32_t button = args[2].u;
        bool in_field = a->px >= fx && a->px < fx + fw && a->py >= fy && a->py < fy + 28;
        int k = wlcard_button_at(&c, 2, (int)a->px, (int)a->py);
        if (button == 273 && in_field)
            wlwin_menu(w, wltext_menu(a->field));
        if (button != 272)
            return;
        if (k == 0)
            a->prompt = P_NONE;
        else if (k == 1)
            file_accept(a);
        else if (wlcard_drag_press(w, &c, a->px, a->py))
            return;
        else if (in_field)
            wltext_click(a->field, (int)a->px - (fx + 12), (w->mods & LM_MOD_SHIFT) != 0);
        else if (rows && wlpicker_inside(fx, ly, fw, rows, a->px, a->py)) {
            if (wlpicker_press(&a->pk, dir, a->field, sizeof(a->field), fx, ly, fw, rows, a->px, a->py, args[1].u, (uint32_t)lm_metrics.double_click_ms) == WLPICKER_OPEN)
                file_accept(a);
        } else if (!wlcard_has(&c, (int)a->px, (int)a->py))
            a->prompt = P_NONE;
    }
}

static void file_key(struct app *a, uint32_t ks)
{
    struct wlwin *w = &a->win;
    char dir[PATH_MAX], lst[160];
    levels_dir(dir, sizeof(dir));
    int rows = wlpicker_fit(w->bh, 200);
    if (wlpicker_arrow(&a->pk, ks) || ks == LM_KS_Page_Up || ks == LM_KS_Page_Down || ((ks == LM_KS_Return || ks == LM_KS_KP_Enter) && a->pk.sel >= 0)) {
        if (wlpicker_key(&a->pk, dir, a->field, sizeof(a->field), rows, ks) == WLPICKER_OPEN)
            file_accept(a);
    } else if (ks == LM_KS_Escape)
        a->prompt = P_NONE;
    else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
        file_accept(a);
    else if (ks == LM_KS_Tab) {
        lm_complete_path(dir, a->field, sizeof(a->field), true, lst, sizeof(lst));
        wltext_end(a->field);
        wlpicker_typed(&a->pk);
    } else if (wltext_edit(&a->clip, a->field, sizeof(a->field), ks, w->mods)) {
        wlpicker_typed(&a->pk);
        a->cmsg[0] = 0;
    }
}

/* the boxes look alike in the game, which is the point of them; on the drawing board each has a mark of what is in it */
static void box_mark(struct canvas *c, char ch, int x, int y)
{
    uint32_t col = ch == '?' ? 0x4aa3e0 : ch == 'C' ? 0xffc928 : ch == 'Y' ? 0xe2483d : ch == '9' ? 0x35c04a : 0;
    if (!col)
        return;
    box(c, x + 9, y + 9, 7, 7, 0x1b1b20);
    box(c, x + 10, y + 10, 5, 5, col);
}

/* the picture of a tool, 32 game pixels square */
static void tool_picture(uint32_t *px, char ch, int world, uint32_t back)
{
    static struct hop_level lv;
    static struct hop_game g;
    uint32_t raw[64 * 64];
    for (int i = 0; i < 64 * 64; i++)
        raw[i] = back;
    struct canvas c = { raw, 64, 64 };
    int size = 20, ox = 0, oy = 0;
    memset(&g, 0, sizeof(g));
    memset(lv.cell, HOP_AIR, sizeof(lv.cell));
    lv.cols = 4;
    if (ch == '.') {
        box(&c, 3, 7, 14, 7, 0xf08aa0);
        box(&c, 3, 7, 5, 7, 0x5b8bd0);
    } else if (strchr("mgpd", ch)) {
        const char *const *rows = ch == 'g' ? GULL[0] : ch == 'p' ? ANGRY[0] : ch == 'd' ? DUST[0] : MOUSE[0];
        sprite(&c, 2, 6, rows, 16, 9, false, false, ch == 'm' ? mouse_colour : enemy_colour);
    } else if (strchr("KGNV", ch)) {
        struct hop_boss b = { .x = 8, .y = 20, .dir = -1, .state = HOP_B_ASLEEP,
                              .kind = (int8_t)(ch == 'G' ? HOP_K_GULL : ch == 'N' ? HOP_K_PIKE : ch == 'V' ? HOP_K_VACUUM : HOP_K_RAT) };
        draw_boss(&c, &b, 0, 0);
        size = ch == 'N' ? 56 : 48;
        ox = ch == 'V' ? 0 : 2;
        oy = ch == 'N' ? 0 : 6;
    } else if (ch == 'S') {
        g.ground = true;
        g.face = 1;
        g.x = 5;
        g.y = 19 - HOP_H;
        draw_tom(&c, &g, 0, 0);
    } else if (ch == 'T') {
        g.nfilips = 1;
        g.filip[0] = (struct hop_filip){ .x = 2, .y = 6 };
        draw_things(&c, &g, 0, 0);
    } else if (ch == 'F') {
        box(&c, 5, 2, 2, 16, 0xdde3ea);
        box(&c, 7, 2, 10, 7, 0xe2483d);
    } else {
        lv.cell[0][0] = (uint8_t)ch;
        draw_tile(&c, &g, &lv, world, 0, 0, 2, 0);
        box_mark(&c, ch, 2, 0);
    }
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++)
            px[y * 32 + x] = raw[(oy + y * size / 32) * 64 + ox + x * size / 32];
}

static void paint_editor(struct app *a)
{
    struct wlwin *w = &a->win;
    int s = wlwin_scale(w);
    wlwin_fill(w, 0, 0, w->bw, w->bh, 0x0f131cu);
    struct edlay L;
    ed_layout(a, &L);
    a->ed_cam = LM_CLAMP(a->ed_cam, 0, LM_MAX(0, a->ed.p.cols * HOP_TILE - L.vw));
    int cam = a->ed_cam, pw = L.vw * L.k, ph = VIEW_H * L.k;
    a->low = room(a->low, &a->low_n, (size_t)L.vw * VIEW_H);
    a->big = room(a->big, &a->big_n, (size_t)pw * ph);
    struct canvas c = { a->low, L.vw, VIEW_H };
    static struct hop_level lv;
    static struct hop_game g;
    bool start;
    hopedit_view(&a->ed, &lv, &start);
    hop_reset(&g, &lv);
    draw_scene(&c, lv.world, 0, cam, 0);
    for (int tx = cam / HOP_TILE; tx <= (cam + c.w) / HOP_TILE && tx < lv.cols; tx++)
        for (int ty = 0; ty < HOP_ROWS; ty++)
        {
            draw_tile(&c, &g, &lv, lv.world, tx, ty, tx * HOP_TILE - cam, 0);
            box_mark(&c, (char)lv.cell[ty][tx], tx * HOP_TILE - cam, ty * HOP_TILE);
        }
    draw_finish(&c, &g, &lv, cam, 0);
    draw_mice(&c, &g, cam);
    draw_things(&c, &g, cam, 0);
    if (start) {
        g.ground = true;
        g.face = 1;
        draw_tom(&c, &g, cam, 0);
    }
    for (int y = 0; y < VIEW_H; y++)                        /* the grid, faintly */
        for (int x = 0; x < L.vw; x++)
            if (((x + cam) % HOP_TILE == 0 || y % HOP_TILE == 0) && ((x + y) & 1))
                a->low[y * L.vw + x] = (a->low[y * L.vw + x] >> 1 & 0x7f7f7f) + 0x303030;
    if (a->hx >= 0) {
        int x = a->hx * HOP_TILE - cam, y = a->hy * HOP_TILE;
        box(&c, x, y, 16, 1, 0xfff3b0);
        box(&c, x, y + 15, 16, 1, 0xfff3b0);
        box(&c, x, y, 1, 16, 0xfff3b0);
        box(&c, x + 15, y, 1, 16, 0xfff3b0);
    }
    for (int y = 0; y < VIEW_H; y++) {
        uint32_t *row = a->big + (size_t)y * L.k * pw;
        for (int x = 0; x < L.vw; x++)
            for (int i = 0; i < L.k; i++)
                row[x * L.k + i] = a->low[y * L.vw + x];
        for (int i = 1; i < L.k; i++)
            memcpy(row + (size_t)i * pw, row, (size_t)pw * 4);
    }
    wlwin_blit_px(w, L.x, L.y, a->big, pw, ph, pw, WLRAIL_W, 0, w->bw - WLRAIL_W, w->bh - STAT_H);
    wlsbar_h_paint(w, &L.bar, a->bar_grab >= 0);

    struct uilay U;
    ed_flow(a, &U);
    int hot = -1;
    for (int n = 0; n < U.n; n++) {
        const struct uitem *u = &U.it[n];
        bool over = a->px >= u->x && a->px < u->x + u->w && a->py >= u->y && a->py < u->y + u->h && a->prompt == P_NONE;
        if (u->id < U_WORLD) {
            int i = u->id - U_TOOL;
            if (over)
                hot = i;
            uint32_t back = i == a->tool ? 0x4a6fa5u : over ? 0x2e3a50u : 0x1d2533u;
            wlwin_round_fill(w, u->x, u->y, u->w, u->h, 8, back);
            uint32_t pic[32 * 32], big[28 * 28 * 16];
            tool_picture(pic, TOOLS[i].c, a->ed.p.world, back);
            int side = 28 * s;
            if (s <= 4) {
                for (int y = 0; y < side; y++)
                    for (int x = 0; x < side; x++)
                        big[y * side + x] = pic[y * 32 / side * 32 + x * 32 / side];
                wlwin_blit_px(w, u->x + 2, u->y + 2, big, side, side, side, 0, 0, w->bw, w->bh);
            }
            continue;
        }
        char label[32];
        bool on = false;
        if (u->id < U_WATER) {
            snprintf(label, sizeof(label), "%s", tr(WORLD_NAMES[u->id - U_WORLD]));
            on = u->id - U_WORLD == a->ed.p.world;
        } else if (u->id == U_WATER) {
            snprintf(label, sizeof(label), tr("Water"));
            on = a->ed.p.water;
        } else if (u->id == U_COLS) {
            snprintf(label, sizeof(label), "%d wide", a->ed.p.cols);
        } else {
            snprintf(label, sizeof(label), "%s", u->id == U_WIDER ? "+" : "-");
        }
        if (u->id != U_COLS)
            wlwin_drop(w, u->x, u->y, u->w, u->h, lm_button_radius(12), on ? lm_theme.btn_blue : over ? lm_theme.btn_slate_lit : lm_theme.btn_slate);
        wlwin_text(w, u->x + (u->w - lm_font_text_width(label)) / 2, u->y + (u->h - LM_FONT_H) / 2, label, 1, u->id == U_COLS ? lm_theme.text_soft : lm_theme.on_colour, 0);
    }
    int sy = w->bh - STAT_H;
    wlwin_fill(w, 0, sy, w->bw, STAT_H, lm_theme.bar);
    char line[260];
    const char *name = strrchr(a->ed_path, '/') ? strrchr(a->ed_path, '/') + 1 : tr("new level");
    if (hot >= 0)
        snprintf(line, sizeof(line), "%s", tr(TOOLS[hot].name));
    else if (a->msg[0])
        snprintf(line, sizeof(line), "%s", a->msg);
    else
        snprintf(line, sizeof(line), tr("%s%s   %s   Enter tries the level"), name, a->ed_dirty ? " *" : "", TOOLS[a->tool].name);
    wlwin_text(w, WLRAIL_W + 12, sy + (STAT_H - LM_FONT_H) / 2, line, 1, a->msg[0] && hot < 0 ? 0xfff3bfu : lm_theme.text_soft, w->bw - WLRAIL_W - 24);
}

static void ed_paint_at(struct app *a, int tx, int ty)
{
    char c = a->stroke == 2 ? '.' : TOOLS[a->tool].c;
    if (hopedit_put(&a->ed, tx, ty, c)) {
        a->stroke_hit = true;
        a->ed_dirty = true;
        check_stop(a);
        a->msg[0] = 0;
    }
}

static bool ed_cell(const struct app *a, int *tx, int *ty)
{
    struct edlay L;
    ed_layout(a, &L);
    int s = wlwin_scale(&a->win);
    double gx = (a->px - L.x) * s / L.k, gy = (a->py - L.y) * s / L.k;
    if (gx < 0 || gx >= L.vw || gy < 0 || gy >= VIEW_H)
        return false;
    *tx = ((int)gx + a->ed_cam) / HOP_TILE;
    *ty = (int)gy / HOP_TILE;
    return *tx < a->ed.p.cols;
}

static void ed_stroke_end(struct app *a)
{
    if (a->stroke && !a->stroke_hit)
        hopedit_undo(&a->ed);                               /* nothing was drawn: nothing to take back */
    if (a->stroke && a->stroke_hit)
        draft_save(a);
    a->stroke = 0;
}

static void ed_undo(struct app *a)
{
    ed_stroke_end(a);
    if (hopedit_undo(&a->ed)) {
        a->ed_dirty = true;
        check_stop(a);
        a->msg[0] = 0;
        draft_save(a);
    }
    a->win.redraw = true;
}

static void ed_pointer(struct app *a, uint32_t op, const union lm_arg *args)
{
    struct wlwin *w = &a->win;
    struct edlay L;
    ed_layout(a, &L);
    w->redraw = true;
    if (op == LM_WL_POINTER_EVT_MOTION) {
        if (a->bar_grab >= 0) {
            ed_scroll(a, wlsbar_h_drag(&L.bar, a->px, a->bar_grab));
            return;
        }
        int tx, ty;
        if (!ed_cell(a, &tx, &ty)) {
            a->hx = -1;
            return;
        }
        if (a->stroke && a->hx >= 0) {                      /* a quick hand leaves no holes: every cell on the way */
            int n = LM_MAX(abs(tx - a->hx), abs(ty - a->hy));
            for (int i = 1; i <= n; i++)
                ed_paint_at(a, a->hx + (tx - a->hx) * i / n, a->hy + (ty - a->hy) * i / n);
        } else if (a->stroke) {
            ed_paint_at(a, tx, ty);
        }
        a->hx = tx;
        a->hy = ty;
        return;
    }
    if (op == LM_WL_POINTER_EVT_AXIS) {
        double v = lm_fixed_to_double(args[2].f);
        if (v != 0)
            ed_scroll(a, a->ed_cam + (v > 0 ? 48 : -48));
        a->hx = -1;
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    uint32_t button = args[2].u;
    if (args[3].u == 0) {
        a->bar_grab = -1;
        ed_stroke_end(a);
        return;
    }
    if (button != 272 && button != 273)
        return;
    if (button == 272) {
        int top = a->ed_cam, grab = 0, hit = wlsbar_h_press(&L.bar, a->px, a->py, &top, &grab);
        if (hit == 1)
            a->bar_grab = grab;
        else if (hit == 2)
            ed_scroll(a, top);
        if (hit)
            return;
        struct uilay U;
        ed_flow(a, &U);
        for (int n = 0; n < U.n; n++) {
            const struct uitem *u = &U.it[n];
            if (a->px < u->x || a->px >= u->x + u->w || a->py < u->y || a->py >= u->y + u->h)
                continue;
            if (u->id < U_WORLD) {
                a->tool = u->id - U_TOOL;
            } else if (u->id != U_COLS) {
                int step = (w->mods & LM_MOD_SHIFT) ? 64 : 16, cols = a->ed.p.cols + (u->id == U_WIDER ? step : -step);
                hopedit_mark(&a->ed);
                if (u->id < U_WATER)
                    a->ed.p.world = u->id - U_WORLD;
                else if (u->id == U_WATER)
                    a->ed.p.water = !a->ed.p.water;
                else
                    hopedit_width(&a->ed, cols);
                a->ed_dirty = true;
                check_stop(a);
                a->msg[0] = 0;
                draft_save(a);
            }
            return;
        }
    }
    int tx, ty;
    if (!a->stroke && ed_cell(a, &tx, &ty)) {
        hopedit_mark(&a->ed);
        a->stroke = button == 273 ? 2 : 1;
        a->stroke_hit = false;
        a->hx = tx;
        a->hy = ty;
        ed_paint_at(a, tx, ty);
    }
}

static void press_editor(struct app *a, int i)
{
    ed_stroke_end(a);
    switch (i) {
    case E_BACK: ed_leave(a); break;
    case E_NEW: ed_replace(a, 'n'); break;
    case E_OPEN: ed_replace(a, 'o'); break;
    case E_SAVE: ed_save(a); break;
    case E_SAVEAS: file_prompt(a, P_SAVEAS); break;
    case E_UNDO: ed_undo(a); break;
    case E_PLAY: ed_play(a); break;
    case E_CHECK: ed_check(a); break;
    case E_HELP:
        a->prompt = P_HELP;
        a->pc_hover = a->pc_down = -1;
        break;
    default: break;
    }
    a->win.redraw = true;
}

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    FILE *f = fopen(g_dump, "w");
    if (!f)
        return;
    if (a->edit) {
        struct edlay L;
        ed_layout(a, &L);
        fprintf(f, "edit x=%d y=%d k=%d vw=%d cam=%d cols=%d tool=%d world=%d water=%d dirty=%d undo=%d prompt=%d msg=%s\n", L.x, L.y, L.k, L.vw, a->ed_cam, a->ed.p.cols, a->tool, a->ed.p.world, a->ed.p.water, a->ed_dirty, a->ed.n, (int)a->prompt, a->msg);
        fclose(f);
        return;
    }
    fprintf(f, "state map=%d pick=%d unlocked=%d music=%d sounds=%d level=%d power=%d x=%d y=%d ground=%d dead=%d won=%d falls=%d paused=%d prompt=%d cols=%d lives=%d fish=%d score=%d over=%d\n", a->map, a->pick, a->rec.unlocked, a->rec.music, a->rec.sounds, a->level, a->g.power,
            (int)a->g.x, (int)a->g.y, a->g.ground, a->g.dead > 0, a->g.won, a->g.falls, a->paused, (int)a->prompt, a->lv.cols,
            a->g.lives, a->g.fish, a->g.score, a->g.over);
    fclose(f);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    if (a->edit) {
        paint_editor(a);
        struct wlrail R;
        rails(a, &R);
        wlrail_paint(w, &R, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
        if (a->prompt == P_OPEN || a->prompt == P_SAVEAS)
            paint_file_card(a);
        else if (a->prompt != P_NONE)
            paint_card(a);
        write_dump(a);
        return;
    }
    wlwin_fill(w, 0, 0, w->bw, w->bh, 0x0f131cu);
    struct lay L;
    layout(a, &L);
    int pw = L.vw * L.k, ph = VIEW_H * L.k;
    a->low = room(a->low, &a->low_n, (size_t)L.vw * VIEW_H);
    a->big = room(a->big, &a->big_n, (size_t)pw * ph);
    struct canvas c = { a->low, L.vw, VIEW_H };
    if (a->map)
        draw_map(&c, a->map_at, a->pick, a->pick < a->map_at ? -1 : 1, a->rec.unlocked, a->rec.steps, now_ms());
    else
        draw_game(&c, &a->g, &a->lv, custom(a) ? -1 : a->level, cam_clamp(a->cam, &a->lv, L.vw), now_ms());
    for (int y = 0; y < VIEW_H; y++) {
        uint32_t *row = a->big + (size_t)y * L.k * pw;
        for (int x = 0; x < L.vw; x++)
            for (int i = 0; i < L.k; i++)
                row[x * L.k + i] = a->low[y * L.vw + x];
        for (int i = 1; i < L.k; i++)
            memcpy(row + (size_t)i * pw, row, (size_t)pw * 4);
    }
    int s = wlwin_scale(w);
    wlwin_blit_px(w, L.x, L.y, a->big, pw, ph, pw, WLRAIL_W, 0, w->bw - WLRAIL_W, w->bh - STAT_H);
    if (a->map) {
        int world = a->pick / 3, vw = pw / s;
        uint32_t ink = world == W_GARDEN || world == W_ROOFS ? 0x1d3550u : 0xffffffu;
        const char *t = tr("Nine Lives");
        wlwin_text_bold(w, L.x + (vw - lm_font_text_width_bold(t) * 3) / 2, L.y + 10 * L.k / s, t, 3, ink, 0);
        char name[64];
        snprintf(name, sizeof(name), "%s   %d / %d", tr(WORLD_NAMES[world]), world + 1, WORLDS);
        wlwin_text_bold(w, L.x + (vw - lm_font_text_width_bold(name)) / 2, L.y + 10 * L.k / s + 3 * LM_FONT_H + 6, name, 1, ink, 0);
        for (int i = world * 3; i < world * 3 + 3; i++) {
            int gx, gy;
            map_node(i, L.vw, &gx, &gy);
            int cx = L.x + gx * L.k / s, ty = L.y + (gy + 25) * L.k / s;
            snprintf(name, sizeof(name), "%s %d-%d", tr(WORLD_NAMES[world]), world + 1, i % 3 + 1);
            wlwin_text_bold(w, cx - lm_font_text_width_bold(name) / 2, ty, name, 1, i == a->pick ? 0xfff3b0u : 0xffffffu, 0);
            if (i >= a->rec.unlocked)
                snprintf(name, sizeof(name), "%s", tr("locked"));
            else if (a->rec.steps[i])
                snprintf(name, sizeof(name), "%d:%02d   %d", a->rec.steps[i] / HOP_HZ / 60, a->rec.steps[i] / HOP_HZ % 60, a->rec.score[i]);
            else
                snprintf(name, sizeof(name), tr("not finished"));
            wlwin_text(w, cx - lm_font_text_width(name) / 2, ty + LM_FONT_H + 2, name, 1, 0xe4f3dcu, 0);
        }
    }
    if (a->paused) {
        const char *t = tr("Paused");
        wlwin_text_bold(w, L.x + (pw / s - lm_font_text_width_bold(t) * 2) / 2, L.y + ph / s / 3, t, 2, 0x1d3550u, 0);
    }
    int sy = w->bh - STAT_H;
    wlwin_fill(w, 0, sy, w->bw, STAT_H, lm_theme.bar);
    char line[200];
    int sec = (int)(a->g.steps / HOP_HZ);
    if (a->map)
        snprintf(line, sizeof(line), tr("Left and Right choose a level, Enter plays it, E makes a level of your own"));
    else if (a->msg[0])
        snprintf(line, sizeof(line), "%s", a->msg);
    else if (custom(a))
        snprintf(line, sizeof(line), tr("%s   Time %d:%02d   Lives %d   Fish %d   Score %d"), a->test ? tr("Trying the level (Esc: back to the drawing)") : tr("Level"), sec / 60, sec % 60, a->g.lives, a->g.fish, a->g.score);
    else
        snprintf(line, sizeof(line), tr("%s %d-%d   Time %d:%02d   Lives %d   Fish %d   Score %d"), tr(WORLD_NAMES[a->level / 3]), a->level / 3 + 1, a->level % 3 + 1, sec / 60, sec % 60, a->g.lives, a->g.fish, a->g.score);
    wlwin_text(w, WLRAIL_W + 12, sy + (STAT_H - LM_FONT_H) / 2, line, 1, a->msg[0] ? 0xfff3bfu : lm_theme.text_soft, w->bw - WLRAIL_W - 24);
    struct wlrail R;
    rails(a, &R);
    wlrail_paint(w, &R, &a->ran, a->hover, now_ms(), lm_theme.bar, lm_theme.bar, lm_theme.accent, lm_theme.text);
    if (a->prompt != P_NONE)
        paint_card(a);
    write_dump(a);
}

/* ---- the pointer and the keys ---- */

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
        else if (!wlcard_drag_press(&a->win, &c, a->px, a->py) && !wlcard_has(&c, (int)a->px, (int)a->py) && a->prompt == P_HELP)
            a->prompt = P_NONE;
    } else {
        wlcard_drag_release(&a->win);
        if (a->pc_down >= 0 && a->pc_down == k)
            card_accept(a, k);
        a->pc_down = -1;
    }
    a->win.redraw = true;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = lm_fixed_to_double(args[2].f);
        a->py = lm_fixed_to_double(args[3].f);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_LEAVE:
        a->hover = -1;
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        break;
    default: break;
    }
    if (op == LM_WL_POINTER_EVT_BUTTON)
        a->clip.serial = args[0].u;
    if (a->prompt == P_OPEN || a->prompt == P_SAVEAS) {
        file_pointer(a, op, args);
        return;
    }
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->hover = wlrail_at(&L, a->px, a->py);
        w->redraw = true;
        if (a->edit)
            ed_pointer(a, op, args);
        return;
    }
    if (a->edit && (op != LM_WL_POINTER_EVT_BUTTON || args[3].u != 1 || wlrail_at(&L, a->px, a->py) < 0)) {
        if (op == LM_WL_POINTER_EVT_BUTTON && args[3].u == 0)
            wlrail_release(&a->ran);
        ed_pointer(a, op, args);
        return;
    }
    if (op != LM_WL_POINTER_EVT_BUTTON)
        return;
    if (args[3].u != 1) {
        wlrail_release(&a->ran);
        w->redraw = true;
        return;
    }
    int bi = wlrail_at(&L, a->px, a->py);
    if (args[2].u == 272 && bi >= 0) {
        wlrail_press(&a->ran, bi, now_ms());
        if (!L.it[bi].idle)
            press_button(a, bi);
    } else if (args[2].u == 272 && a->map) {                /* a place on the map */
        struct lay M;
        layout(a, &M);
        int s = wlwin_scale(w);
        double gx = (a->px - M.x) * s / M.k, gy = (a->py - M.y) * s / M.k;
        for (int i = a->pick / 3 * 3; i < a->pick / 3 * 3 + 3; i++) {
            int nx, ny;
            map_node(i, M.vw, &nx, &ny);
            if (hypot(gx - nx, gy - ny) < 24)
                play_level(a, i);
        }
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_KEYBOARD_EVT_ENTER) {
        a->focused = true;
        return;
    }
    if (op == LM_WL_KEYBOARD_EVT_LEAVE) {
        a->focused = false;
        keys_release(a);
        if (a->edit)
            ed_stroke_end(a);
        if (running(a))
            a->paused = true;
        w->redraw = true;
        return;
    }
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
    if (args[3].u)
        a->clip.serial = args[0].u;
    uint32_t code = args[2].u;
    bool down = args[3].u != 0;
    int k = 0;
    while (k < K_COUNT && k_code[k] != code)
        k++;
    if (!down) {
        if (k < K_COUNT)
            a->down[k] = false;
        return;
    }
    w->redraw = true;
    uint32_t ks = lm_keymap_keysym(code, w->mods);
    if (a->prompt == P_OPEN || a->prompt == P_SAVEAS) {
        file_key(a, ks);
        return;
    }
    if (a->prompt != P_NONE) {
        if (ks == LM_KS_Escape)
            card_accept(a, 0);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            card_accept(a, 1);
        return;
    }
    if (w->mods & LM_MOD_CTRL) {
        if (code == 16)
            w->running = false;
        else if (a->edit && code == 44)
            press_button(a, E_UNDO);
        else if (a->edit && code == 31)
            press_button(a, w->mods & LM_MOD_SHIFT ? E_SAVEAS : E_SAVE);
        else if (a->edit && code == 24)
            press_button(a, E_OPEN);
        else if (a->edit && code == 49)
            press_button(a, E_NEW);
        return;
    }
    if (a->edit) {
        if (ks == LM_KS_F1)
            press_button(a, E_HELP);
        else if (ks == LM_KS_Escape)
            press_button(a, E_BACK);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter)
            press_button(a, E_PLAY);
        else if (code == 105 || code == 106)
            ed_scroll(a, a->ed_cam + (code == 106 ? 64 : -64));
        return;
    }
    if (a->test && (ks == LM_KS_Escape || code == 14)) {
        to_editor(a);
        return;
    }
    if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (code == 50)
        press_button(a, B_MUSIC);
    else if (code == 49)
        press_button(a, B_SOUND);
    else if (a->map) {
        if (code == 18 && !a->file)
            to_editor(a);
        else if (k == K_LEFT || k == K_A)
            a->pick = LM_MAX(a->pick - 1, 0);
        else if (k == K_RIGHT || k == K_D)
            a->pick = LM_MIN(a->pick + 1, a->rec.unlocked - 1);
        else if (ks == LM_KS_Return || ks == LM_KS_KP_Enter || k == K_SPACE)
            play_level(a, a->pick);
    } else if (code == 14)
        press_button(a, B_MAP);
    else if (code == 19)
        press_button(a, B_RESTART);
    else if ((k == K_X || k == K_F) && !a->paused) {
        a->down[k] = true;
        a->fire_tap = true;
    }
    else if (code == 25 || ks == LM_KS_Escape)
        press_button(a, B_PAUSE);
    else if (k < K_COUNT && !a->paused) {
        a->down[k] = true;
        if (k == K_SPACE || k == K_UP || k == K_W)
            a->jump_tap = true;
    }
}

static bool close_event(struct wlwin *w)
{
    (void)w;
    return true;
}

static void menu_event(struct wlwin *w, int index)
{
    struct app *a = w->data;
    if (a->prompt == P_OPEN || a->prompt == P_SAVEAS)
        wltext_menu_do(&a->clip, a->field, sizeof(a->field), index);
    w->redraw = true;
}

static void global_event(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    struct app *a = w->data;
    wlclip_global(&a->clip, w, name, iface, ver);
}

/* ================================================================ without a display ================================================================ */

static void steps(struct hop_game *g, const struct hop_level *lv, struct hop_keys k, int n)
{
    while (n--)
        hop_step(g, lv, k);
}

/* Is there a way to the flag, and to every fish and box? A search over Tom's own moves (without the mice): every choice of keys held for a twelfth of a
 * second, states that are nearly alike tried once. `missed` gets the first fish or box that nothing reached ("" when all were). */
static bool solvable(const struct hop_level *lv, bool big, char *missed, int missedn)
{
    enum { MAX = 100000, BITS = 1 << 24 };
    static struct hop_level quiet;
    quiet = *lv;
    quiet.nmice = quiet.nfilips = 0;
    quiet.boss_tx = -1;
    struct hop_game *stack = malloc(sizeof(*stack) * MAX);
    uint8_t *seen = calloc(BITS / 8, 1);
    static struct hop_game all;
    memset(&all, 0, sizeof(all));
    if (!stack || !seen)
        abort();
    int items = 0, got = 0;
    for (int ty = 0; ty < HOP_ROWS; ty++)
        for (int tx = 0; tx < lv->cols; tx++)
            items += strchr("o?CY9", lv->cell[ty][tx]) != NULL;
    int n = 1;
    bool found = false;
    hop_reset(&stack[0], &quiet);
    if (big)
        stack[0].power = HOP_BIG;
    while (n > 0 && !(found && (got == items || big))) {
        struct hop_game at = stack[--n];
        static const struct hop_keys moves[] = {            /* the last is tried first */
            { .left = true }, { .left = true, .jump = true }, { 0 }, { .jump = true },
            { .right = true }, { .right = true, .jump = true }, { .right = true, .run = true }, { .right = true, .run = true, .jump = true },
        };
        for (size_t m = 0; m < sizeof(moves) / sizeof(moves[0]); m++) {
            struct hop_game g = at;
            g.ev = 0;
            steps(&g, &quiet, moves[m], lv->water ? 18 : 10);      /* (everything is slower under water: a shorter move stays in the same cell of the search) */
            if (g.ev & (HOP_EV_FISH | HOP_EV_BOX)) {
                got = 0;
                for (int ty = 0; ty < HOP_ROWS; ty++)
                    for (int w = 0; w < HOP_MAX_COLS / 64; w++) {
                        all.used[ty][w] |= g.used[ty][w];
                        got += __builtin_popcountll(all.used[ty][w]);
                    }
            }
            if (g.won) {
                found = true;
                continue;
            }
            if (g.dead)
                continue;
            uint32_t h = hash2((int)(g.x / 5) * 64 + (int)(g.vx / 40), ((int)(g.y / 5) * 64 + (int)(g.vy / 70)) * 4 + g.ground * 2 + g.jump_was) % BITS;
            if (seen[h / 8] & 1 << (h & 7))
                continue;
            seen[h / 8] |= (uint8_t)(1 << (h & 7));
            if (n < MAX)
                stack[n++] = g;
        }
    }
    missed[0] = 0;
    for (int ty = 0; ty < HOP_ROWS && !missed[0]; ty++)
        for (int tx = 0; tx < lv->cols; tx++)
            if (strchr("o?CY9", lv->cell[ty][tx]) && !hop_used(&all, tx, ty)) {
                snprintf(missed, (size_t)missedn, tr("'%c' at column %d, row %d"), lv->cell[ty][tx], tx, ty);
                break;
            }
    free(stack);
    free(seen);
    return found;
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(cond, ...) do { if (!(cond)) { fprintf(stderr, "selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    static struct hop_level lv;
    char err[160];
    struct hop_game g;
    const struct hop_keys none = { 0 }, right = { .right = true }, run = { .right = true, .run = true }, jump = { .jump = true };
    const char *flat = "S.......................................\n"
                       "########################################\n";
    CHECK(hop_level_parse(&lv, flat, err, sizeof(err)) == 0, "the flat level: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 30);
    double floor_y = g.y;
    CHECK(g.ground && floor_y == 14 * HOP_TILE - HOP_H, "Tom does not stand on the ground (y %.1f)", g.y);
    steps(&g, &lv, right, 120);
    CHECK(g.vx > 91 && g.vx < 93, "walking speed %.1f", g.vx);
    steps(&g, &lv, run, 120);
    CHECK(g.vx > 157 && g.vx < 159, "running speed %.1f", g.vx);
    hop_step(&g, &lv, (struct hop_keys){ .left = true });
    CHECK(g.skid, "no skid when turning round at a run");
    steps(&g, &lv, none, 240);
    CHECK(g.vx == 0, "he does not stop (%.1f)", g.vx);
    /* a held jump against a tap */
    double high = g.y, low = g.y;
    struct hop_game t = g;
    for (int i = 0; i < 140; i++) {
        hop_step(&t, &lv, jump);
        high = LM_MIN(high, t.y);
    }
    CHECK(floor_y - high > 58 && floor_y - high < 76, "a full jump is %.1f px", floor_y - high);
    CHECK(t.ground && t.y == floor_y, "a key that stays down jumped again");
    t = g;
    steps(&t, &lv, jump, 6);
    for (int i = 0; i < 140; i++) {
        hop_step(&t, &lv, none);
        low = LM_MIN(low, t.y);
    }
    CHECK(floor_y - low > 8 && floor_y - low < 40, "a tap is %.1f px", floor_y - low);
    /* coyote time */
    CHECK(hop_level_parse(&lv, "S..................\n...................\n...................\n...................\n####...............\n", err, sizeof(err)) == 0, "the ledge: %s", err);
    lv.sy = 10;
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 120);
    CHECK(g.ground, "he does not stand on the ledge");
    for (int i = 0; i < 400 && g.ground; i++)
        hop_step(&g, &lv, right);
    CHECK(!g.ground, "he did not walk off the ledge");
    t = g;
    steps(&t, &lv, right, 6);
    hop_step(&t, &lv, (struct hop_keys){ .right = true, .jump = true });
    CHECK(t.vy < -200, "no jump just after the edge");
    t = g;
    steps(&t, &lv, right, 30);
    hop_step(&t, &lv, (struct hop_keys){ .right = true, .jump = true });
    CHECK(t.vy > 0, "a jump long after the edge");
    /* a press just before landing is remembered */
    CHECK(hop_level_parse(&lv, flat, err, sizeof(err)) == 0, "flat again");
    hop_reset(&g, &lv);
    g.y = floor_y - 12;
    g.vy = 200;
    bool jumped = false;
    for (int i = 0; i < 30; i++) {
        hop_step(&g, &lv, jump);
        jumped = jumped || (g.ev & HOP_EV_JUMP);
    }
    CHECK(jumped, "a jump pressed just before landing was lost");
    /* a wall stops him, a plank lets him up through it and holds him */
    CHECK(hop_level_parse(&lv, "........X...\nS.......X...\n############\n", err, sizeof(err)) == 0, "the wall: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, run, 400);
    CHECK(g.x == 8 * HOP_TILE - HOP_W, "the wall did not stop him (x %.1f)", g.x);
    CHECK(hop_level_parse(&lv, "===.........\n............\n............\nS...........\n############\n", err, sizeof(err)) == 0, "the plank: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 30);
    steps(&g, &lv, jump, 130);
    CHECK(g.ground && g.y == 10 * HOP_TILE - HOP_H, "he is not on the plank (y %.1f)", g.y);
    /* a pit: he falls and comes back */
    CHECK(hop_level_parse(&lv, "S.....................\n##....................\n", err, sizeof(err)) == 0, "the pit: %s", err);
    hop_reset(&g, &lv);
    for (int i = 0; i < 2000 && !g.dead; i++)
        hop_step(&g, &lv, right);
    CHECK(g.dead && g.falls == 1, "the pit did not take him");
    steps(&g, &lv, none, HOP_HZ * 2);
    CHECK(!g.dead && g.x < 16, "he did not come back to the start");
    /* levels that are wrong say why */
    CHECK(hop_level_parse(&lv, "....\n####\n", err, sizeof(err)) < 0, "a level without a start was taken");
    CHECK(hop_level_parse(&lv, "S.@.\n####\n", err, sizeof(err)) < 0 && strstr(err, "'@'"), "an unknown tile was taken");
    /* the flag, and the way to it */
    CHECK(hop_level_parse(&lv, "S....F..\n########\n", err, sizeof(err)) == 0, "the short level: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, right, 240);
    CHECK(g.won, "the flag was not reached");
    int64_t at = g.steps;
    steps(&g, &lv, right, 60);
    CHECK(g.steps == at, "the clock went on after the flag");
    CHECK(hop_level_parse(&lv, "S...X...F.\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n....X.....\n##########\n", err, sizeof(err)) == 0, "the closed level: %s", err);
    char missed[100];
    CHECK(!solvable(&lv, false, missed, sizeof(missed)), "the solver climbed a wall as high as the level");
    pid_t child[HOP_NLEVELS];                               /* every level is searched in a process of its own, all at once */
    for (int i = 0; i < HOP_NLEVELS; i++) {
        child[i] = fork();
        if (child[i] != 0)
            continue;
        bad = 0;
        int wd = i / 3 + 1, n = i % 3 + 1;
        CHECK(hop_level_parse(&lv, HOP_LEVELS[i], err, sizeof(err)) == 0, "level %d-%d: %s", wd, n, err);
        CHECK(solvable(&lv, false, missed, sizeof(missed)), "%d-%d: no way to the flag", wd, n);
        CHECK(!missed[0], "%d-%d: nobody can reach the %s", wd, n, missed);
        CHECK(solvable(&lv, true, missed, sizeof(missed)), "%d-%d: a big Tom cannot get to the flag", wd, n);
        CHECK(lv.nmice > 5 && lv.nfilips > 0, "%d-%d: %d enemies, %d Filips", wd, n, lv.nmice, lv.nfilips);
        CHECK((lv.boss_tx >= 0) == (i % 3 == 2) && (lv.boss_tx < 0 || lv.boss_kind == i / 3), "%d-%d: the boss is wrong", wd, n);
        CHECK(lv.water == (i / 3 == 2), "%d-%d: the water is wrong", wd, n);
        _exit(bad ? 1 : 0);
    }
    for (int i = 0; i < HOP_NLEVELS; i++) {
        int st = 0;
        CHECK(child[i] > 0 && waitpid(child[i], &st, 0) == child[i] && WIFEXITED(st) && WEXITSTATUS(st) == 0, "level %d-%d is not right", i / 3 + 1, i % 3 + 1);
    }
    /* a fish is taken once */
    CHECK(hop_level_parse(&lv, "S..o......\n##########\n", err, sizeof(err)) == 0, "a fish: %s", err);
    hop_reset(&g, &lv);
    CHECK(g.lives == 9, "a game starts with %d lives", g.lives);
    steps(&g, &lv, right, 110);
    CHECK(g.fish == 1 && g.score == HOP_PTS_FISH && hop_used(&g, 3, 14 - 1), "the fish was not taken (fish %d)", g.fish);
    steps(&g, &lv, (struct hop_keys){ .left = true }, 140);
    steps(&g, &lv, right, 140);
    CHECK(g.fish == 1, "the same fish twice");
    /* fifty fish give a life back */
    g.fish = 49;
    g.lives = 5;
    memset(g.used, 0, sizeof(g.used));
    g.x = 3 * HOP_TILE;
    hop_step(&g, &lv, none);
    CHECK(g.fish == 50 && g.lives == 6, "no life for the fiftieth fish (fish %d, lives %d)", g.fish, g.lives);
    /* a box opens once, from below, and the mouse on it goes flying */
    CHECK(hop_level_parse(&lv, "..m.......\nBB?BB.....\n..........\n..S.......\n##########\n", err, sizeof(err)) == 0, "a box: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 20);
    CHECK(g.fish == 0, "the box opened by itself");
    g.mouse[0].x = 2 * HOP_TILE + 2;
    for (int i = 0; i < 80 && !g.fish; i++)
        hop_step(&g, &lv, jump);
    CHECK(g.fish == 1 && hop_used(&g, 2, 11), "the box did not open");
    CHECK(g.mouse[0].state == HOP_M_KNOCKED && g.stomps == 1, "the mouse on the box stayed (state %d)", g.mouse[0].state);
    steps(&g, &lv, none, 120);
    steps(&g, &lv, jump, 80);
    CHECK(g.fish == 1, "a box gave two fish");
    /* a mouse turns at a wall and at the end of its floor */
    CHECK(hop_level_parse(&lv, "S.........X...m....\n###################\n", err, sizeof(err)) == 0, "a mouse: %s", err);
    lv.cols = 19;
    hop_reset(&g, &lv);
    g.x = 0;
    bool west = false, east = false;
    for (int i = 0; i < HOP_HZ * 12; i++) {
        hop_step(&g, &lv, none);
        west = west || g.mouse[0].dir < 0;
        east = east || g.mouse[0].dir > 0;
        CHECK(g.mouse[0].x >= 11 * HOP_TILE - 1 && g.mouse[0].x + HOP_MOUSE_W <= 19 * HOP_TILE + 1, "the mouse left its place (x %.1f)", g.mouse[0].x);
        if (bad)
            break;
    }
    CHECK(west && east, "the mouse never turned");
    CHECK(hop_level_parse(&lv, "........m...\nS.....=====.\n............\n############\n", err, sizeof(err)) == 0, "a mouse on a plank: %s", err);
    hop_reset(&g, &lv);
    for (int i = 0; i < HOP_HZ * 12; i++) {
        hop_step(&g, &lv, none);
        if (g.mouse[0].x < 6 * HOP_TILE - 1 || g.mouse[0].x + HOP_MOUSE_W > 11 * HOP_TILE + 1) {
            CHECK(false, "the mouse walked off its plank (x %.1f)", g.mouse[0].x);
            break;
        }
    }
    /* jumped on: flat, points, a bounce */
    CHECK(hop_level_parse(&lv, "S........m..\n############\n", err, sizeof(err)) == 0, "a stomp: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 5);
    g.x = g.mouse[0].x;
    g.y = g.mouse[0].y - HOP_H - 4;
    g.vy = 120;
    for (int i = 0; i < 30 && !g.stomps; i++)
        hop_step(&g, &lv, none);
    CHECK(g.stomps == 1 && g.score == HOP_PTS_MOUSE && g.mouse[0].state == HOP_M_FLAT && g.vy < -150 && g.lives == 9, "the stomp (stomps %d, vy %.0f)", g.stomps, g.vy);
    steps(&g, &lv, none, HOP_HZ);
    CHECK(g.mouse[0].state == HOP_M_GONE, "a flat mouse stayed");
    /* from the side: a life, and everything back in its place */
    hop_reset(&g, &lv);
    for (int i = 0; i < 400 && !g.dead; i++)
        hop_step(&g, &lv, right);
    CHECK(g.dead && g.hurt && g.lives == 8 && g.falls == 0, "the bite (dead %d, lives %d)", g.dead, g.lives);
    steps(&g, &lv, none, HOP_HZ * 6 / 5);
    CHECK(!g.dead && !g.hurt && g.x < 16 && g.mouse[0].x > 8 * HOP_TILE, "after the bite he and the mouse are not back");
    /* the ninth is the last */
    g.lives = 1;
    for (int i = 0; i < 400 && !g.dead; i++)
        hop_step(&g, &lv, right);
    steps(&g, &lv, none, HOP_HZ * 2);
    CHECK(g.over && g.lives == 0 && (g.ev & HOP_EV_OVER), "no end after the last life");
    /* the lives that are left count at the flag */
    CHECK(hop_level_parse(&lv, "S....F..\n########\n", err, sizeof(err)) == 0, "the flag again");
    hop_reset(&g, &lv);
    steps(&g, &lv, right, 240);
    CHECK(g.won && g.score == 9 * HOP_PTS_LIFE, "the score at the flag is %d", g.score);
    /* the coin makes him big, a bite then takes the size, the next one a life */
    CHECK(hop_level_parse(&lv, "..C.......\n..........\n..........\n..S.......\n##########\n", err, sizeof(err)) == 0, "a coin: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 20);
    for (int i = 0; i < 80 && !g.bump_tx; i++)
        hop_step(&g, &lv, jump);
    steps(&g, &lv, none, HOP_HZ * 4);
    CHECK(g.power == HOP_BIG && g.big && g.score == HOP_PTS_POWER, "the coin did not make him big (power %d)", g.power);
    CHECK(g.ground && g.y == 14 * HOP_TILE - HOP_BIG_H, "a big Tom does not stand on the ground (y %.1f)", g.y);
    g.nmice = 1;
    g.mouse[0] = (struct hop_mouse){ .x = (float)g.x + 6, .y = 14 * HOP_TILE - HOP_MOUSE_H, .dir = -1, .state = HOP_M_WALK };
    hop_step(&g, &lv, none);
    CHECK(!g.dead && g.power == HOP_SMALL && !g.big && g.lives == 9 && g.safe, "a bite on a big Tom (dead %d, lives %d)", g.dead, g.lives);
    g.mouse[0].x = (float)g.x + 4;
    hop_step(&g, &lv, none);
    CHECK(!g.dead, "he was bitten again at once");
    g.safe = 0;
    g.mouse[0].x = (float)g.x + 4;
    hop_step(&g, &lv, none);
    CHECK(g.dead && g.lives == 8, "a bite on a small Tom");
    /* a life out of a box */
    CHECK(hop_level_parse(&lv, "..9.......\n..........\n..........\n..S.......\n##########\n", err, sizeof(err)) == 0, "a life: %s", err);
    hop_reset(&g, &lv);
    g.lives = 4;
    steps(&g, &lv, none, 20);
    for (int i = 0; i < 80 && !g.bump_tx; i++)
        hop_step(&g, &lv, jump);
    steps(&g, &lv, none, HOP_HZ * 4);
    CHECK(g.lives == 5, "the box with a life gave %d", g.lives);
    /* yarn: a ball only with it, and the ball takes a mouse */
    CHECK(hop_level_parse(&lv, "S.......m...\n############\n", err, sizeof(err)) == 0, "yarn: %s", err);
    hop_reset(&g, &lv);
    const struct hop_keys fire = { .fire = true };
    steps(&g, &lv, none, 5);
    hop_step(&g, &lv, fire);
    CHECK(!g.ball[0].t, "a ball without the yarn");
    hop_step(&g, &lv, none);
    g.power = HOP_YARN;
    hop_step(&g, &lv, none);
    hop_step(&g, &lv, fire);
    CHECK(g.ball[0].t, "no ball");
    for (int i = 0; i < HOP_HZ * 2 && !g.stomps; i++)
        hop_step(&g, &lv, none);
    CHECK(g.stomps == 1 && g.mouse[0].state == HOP_M_KNOCKED, "the ball did not take the mouse");
    /* Filip: walked into he slides and takes mice with him */
    CHECK(hop_level_parse(&lv, "S..T......m.........\n####################\n", err, sizeof(err)) == 0, "Filip: %s", err);
    hop_reset(&g, &lv);
    for (int i = 0; i < 300 && g.filip[0].state != HOP_F_SLIDE; i++)
        hop_step(&g, &lv, right);
    CHECK(g.filip[0].state == HOP_F_SLIDE && g.filip[0].vx > 0 && !g.dead, "Filip was not kicked");
    for (int i = 0; i < HOP_HZ * 3 && !g.stomps; i++)
        hop_step(&g, &lv, none);
    CHECK(g.stomps == 1, "a sliding Filip did not take the mouse");
    /* with Shift he is carried, and is a shield */
    hop_reset(&g, &lv);
    for (int i = 0; i < 300 && g.carry < 0; i++)
        hop_step(&g, &lv, run);
    CHECK(g.carry == 0 && g.filip[0].state == HOP_F_CARRIED, "Filip was not picked up");
    for (int i = 0; i < 400 && !g.stomps && !g.dead; i++)
        hop_step(&g, &lv, (struct hop_keys){ .run = true, .right = g.x < 7 * HOP_TILE });
    CHECK(g.stomps == 1 && !g.dead && g.lives == 9, "Filip was no shield (stomps %d, dead %d)", g.stomps, g.dead);
    hop_step(&g, &lv, none);
    CHECK(g.carry < 0 && g.filip[0].state == HOP_F_SLIDE, "letting Shift go did not send Filip off");
    /* the checkpoint */
    CHECK(hop_level_parse(&lv, "S....P..............\n##########..########\n", err, sizeof(err)) == 0, "a checkpoint: %s", err);
    hop_reset(&g, &lv);
    for (int i = 0; i < 2000 && !g.dead; i++)
        hop_step(&g, &lv, right);
    CHECK(g.dead && g.post_tx == 5, "the checkpoint was not noted");
    steps(&g, &lv, none, HOP_HZ * 6 / 5);
    CHECK(!g.dead && g.x > 4 * HOP_TILE && g.x < 7 * HOP_TILE, "he did not come back at the checkpoint (x %.1f)", g.x);
    /* every boss holds the flag, takes several hits and then it is free */
    for (int kind = 0; kind < HOP_KINGS; kind++) {
        char arena[] = "S.........K......F..\n####################\n";
        arena[10] = "KGNV"[kind];
        CHECK(hop_level_parse(&lv, arena, err, sizeof(err)) == 0, "boss %d: %s", kind, err);
        hop_reset(&g, &lv);
        steps(&g, &lv, none, 5);
        CHECK(g.boss.state == HOP_B_AWAKE && g.boss.kind == kind && g.boss.hp == hop_kings[kind].hp, "boss %d did not wake", kind);
        g.x = 18 * HOP_TILE;
        hop_step(&g, &lv, none);
        CHECK(!g.won, "the flag was taken past boss %d", kind);
        for (int n = 0; n < hop_kings[kind].hp / 2; n++) {
            CHECK(g.boss.state == HOP_B_AWAKE, "boss %d fell after %d stomps", kind, n);
            g.boss.inv = 0;
            g.boss.vy = 0;
            g.x = g.boss.x + 8;
            g.y = g.boss.y - hop_h(&g) + 3;
            g.vx = 0;
            g.vy = 150;
            hop_step(&g, &lv, none);
            CHECK(g.vy < 0 && !g.dead, "stomp %d on boss %d", n + 1, kind);
        }
        CHECK(g.boss.state == HOP_B_DOWN, "boss %d did not fall (hp %d)", kind, g.boss.hp);
        g.x = 18 * HOP_TILE;
        g.y = 10 * HOP_TILE;
        g.vy = 0;
        for (int i = 0; i < 120 && !g.won; i++)
            hop_step(&g, &lv, none);
        CHECK(g.won, "the flag was not free after boss %d", kind);
    }
    /* under water he sinks slowly and a press is a stroke upward, on land or off it */
    CHECK(hop_level_parse(&lv, "~.........\n..........\n..........\n..........\n..........\n..........\n..........\n..S.......\n##########\n", err, sizeof(err)) == 0 && lv.water, "water: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, HOP_HZ);
    hop_step(&g, &lv, jump);
    CHECK(g.vy < -140, "no stroke from the floor");
    steps(&g, &lv, none, 30);
    CHECK(!g.ground, "he is on the floor right after a stroke");
    hop_step(&g, &lv, jump);
    CHECK(g.vy < -140, "no second stroke in mid water");
    double fastest = 0;
    for (int i = 0; i < HOP_HZ * 2; i++) {
        hop_step(&g, &lv, none);
        fastest = LM_MAX(fastest, g.vy);
    }
    CHECK(fastest > 30 && fastest < 83, "he sinks at %.0f", fastest);
    /* a spike bites */
    CHECK(hop_level_parse(&lv, "S....^....\n##########\n", err, sizeof(err)) == 0, "a spike: %s", err);
    hop_reset(&g, &lv);
    for (int i = 0; i < 300 && !g.dead; i++)
        hop_step(&g, &lv, right);
    CHECK(g.dead && g.hurt && g.lives == 8, "the spike did not bite");
    /* a gull stays in the air and by its place, a dust bunny hops */
    CHECK(hop_level_parse(&lv, "............g.......\n....................\n....................\n....................\nS.................d.\n####################\n", err, sizeof(err)) == 0, "a gull: %s", err);
    hop_reset(&g, &lv);
    g.safe = 1 << 30;
    float home = g.mouse[0].hx, ground_y = g.mouse[1].hy, top = ground_y;
    for (int i = 0; i < HOP_HZ * 8; i++) {
        g.safe = 1000;
        g.mouse[0].state = g.mouse[1].state = HOP_M_WALK;
        hop_step(&g, &lv, none);
        top = LM_MIN(top, g.mouse[1].y);
        if (fabsf(g.mouse[0].x - home) > 50 || g.mouse[0].y > 11 * HOP_TILE) {
            CHECK(false, "the gull left its place (%.0f, %.0f)", g.mouse[0].x, g.mouse[0].y);
            break;
        }
    }
    CHECK(ground_y - top > 15, "the dust bunny did not hop (%.0f px)", ground_y - top);
    /* the next level: what he has comes along */
    g.lives = 4;
    g.fish = 17;
    g.power = HOP_YARN;
    int score = g.score;
    CHECK(hop_level_parse(&lv, "S.....\n......\n######\n", err, sizeof(err)) == 0, "a next level");
    hop_next(&g, &lv);
    steps(&g, &lv, none, 5);
    CHECK(g.lives == 4 && g.fish == 17 && g.score == score && g.power == HOP_YARN && g.big && !g.won && g.post_tx < 0, "what came along to the next level");
    /* the editor's board: what is saved is the same level, one start, undo */
    {
        static struct hopedit e;
        static char text[HOPEDIT_TEXT_MAX];
        static struct hop_level a, b;
        for (int i = 0; i < HOP_NLEVELS; i++) {
            CHECK(hopedit_load(&e, HOP_LEVELS[i], err, sizeof(err)) == 0, "editor, level %d: %s", i, err);
            hopedit_text(&e, text);
            CHECK(hop_level_parse(&a, HOP_LEVELS[i], err, sizeof(err)) == 0 && hop_level_parse(&b, text, err, sizeof(err)) == 0, "editor, level %d saved: %s", i, err);
            b.world = a.world;
            CHECK(!memcmp(&a, &b, sizeof(a)), "level %d is another one after the editor", i);
        }
        hopedit_new(&e);
        hopedit_text(&e, text);
        CHECK(hop_level_parse(&a, text, err, sizeof(err)) == 0 && solvable(&a, false, missed, sizeof(missed)), "a new level cannot be finished: %s", err);
        hopedit_mark(&e);
        CHECK(hopedit_put(&e, 10, 5, 'S') && e.p.cell[12][3] == '.' && e.p.cell[5][10] == 'S', "there are two starts");
        CHECK(hopedit_put(&e, 20, 5, 'K') && hopedit_put(&e, 30, 5, 'V') && e.p.cell[5][20] == '.', "there are two bosses");
        CHECK(!hopedit_put(&e, -1, 5, '#') && !hopedit_put(&e, e.p.cols, 5, '#'), "drawn outside the level");
        CHECK(hopedit_undo(&e) && e.p.cell[12][3] == 'S' && e.p.cell[5][30] == '.' && !hopedit_undo(&e), "undo");
        e.p.world = 3;
        e.p.water = true;
        hopedit_text(&e, text);
        CHECK(hop_level_parse(&a, text, err, sizeof(err)) == 0 && a.world == 3 && a.water, "the world and the water did not come back: %s", err);
        hopedit_width(&e, 40);
        CHECK(e.p.cols == 40 && e.p.cell[12][88] == '.', "what was cut off stayed");
        CHECK(hopedit_load(&e, "hello\n", err, sizeof(err)) < 0 && e.p.cols == 40, "a text that is no level was opened");
        free(e.undo);
        e.undo = NULL;
    }
    /* every tune can be read and is heard, every effect is heard and ends */
    CHECK(!hs_check(), "the music: %s", hs_check());
    for (int i = HS_QUIET + 1; i < HS_TUNES; i++) {
        struct hs_mix m;
        static int16_t buf[HS_RATE];
        hs_mix_init(&m);
        hs_mix_tune(&m, i);
        hs_mix_render(&m, buf, HS_RATE);
        int loud = 0;
        for (int k = 0; k < HS_RATE; k++)
            loud += abs(buf[k]) > 500;
        CHECK(loud > HS_RATE / 10, "tune %d is silent", i);
    }
    for (int i = 0; i < HS_SFX; i++) {
        struct hs_mix m;
        static int16_t buf[HS_RATE * 3];
        hs_mix_init(&m);
        hs_mix_sfx(&m, i);
        hs_mix_render(&m, buf, HS_RATE * 3);
        int peak = 0;
        for (int k = 0; k < HS_RATE * 3; k++)
            peak = LM_MAX(peak, abs(buf[k]));
        CHECK(peak > 1500 && m.voice[0].sfx < 0, "sound %d (peak %d)", i, peak);
    }
    /* the records: a finish opens the next level, only a better one replaces them, and they come back from the file */
    {
        char dir[] = "/tmp/hop-selftest-XXXXXX", path[PATH_MAX];
        CHECK(mkdtemp(dir), "no folder for the records");
        const char *had = getenv("XDG_CONFIG_HOME");
        char *keep = had ? strdup(had) : NULL;
        setenv("XDG_CONFIG_HOME", dir, 1);
        struct records r, back;
        records_load(&r);
        CHECK(r.unlocked == 1 && r.music && r.sounds && !r.steps[0], "the records of a first evening");
        CHECK(!records_won(&r, 0, 5000, 3000) && r.unlocked == 2, "the first finish");
        CHECK(!records_won(&r, 0, 6000, 2000) && r.steps[0] == 5000 && r.score[0] == 3000, "a worse finish replaced the best");
        CHECK(records_won(&r, 0, 4000, 1000) && r.steps[0] == 4000 && r.score[0] == 3000, "a faster finish");
        records_won(&r, HOP_NLEVELS - 1, 9000, 9000);
        CHECK(r.unlocked == HOP_NLEVELS, "the last level opened one that is not there");
        r.music = 0;
        records_save(&r);
        records_load(&back);
        CHECK(!memcmp(&r, &back, sizeof(r)), "the records did not come back from the file");
        records_path(path, sizeof(path));
        unlink(path);
        *strrchr(path, '/') = 0;
        rmdir(path);
        rmdir(dir);
        if (keep)
            setenv("XDG_CONFIG_HOME", keep, 1);
        else
            unsetenv("XDG_CONFIG_HOME");
        free(keep);
    }
    printf("mellagui-hop selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

static int shot(const char *path, int at, int level, int power)
{
    static struct hop_level lv;
    char err[160];
    level = LM_CLAMP(level, 0, HOP_NLEVELS - 1);
    if (read_level(&lv, NULL, level, err, sizeof(err)) < 0)
        return 1;
    struct hop_game g;
    hop_reset(&g, &lv);
    g.power = LM_CLAMP(power, 0, 2);
    g.big = g.power != HOP_SMALL;
    g.x = at;
    g.ground = true;
    g.vx = 60;
    g.walked = at;
    g.y = 13 * HOP_TILE - hop_h(&g);
    for (int i = 0; i < g.nmice; i++)
        g.mouse[i].state = HOP_M_WALK;
    if (g.boss.state)
        g.boss.state = HOP_B_AWAKE;
    enum { W = 320, K = 3 };
    static uint32_t px[W * VIEW_H];
    struct canvas c = { px, W, VIEW_H };
    draw_game(&c, &g, &lv, level, cam_clamp(at - W * 0.42, &lv, W), 1000);
    FILE *f = fopen(path, "wb");
    if (!f)
        return 1;
    fprintf(f, "P6\n%d %d\n255\n", W * K, VIEW_H * K);
    for (int y = 0; y < VIEW_H * K; y++)
        for (int x = 0; x < W * K; x++) {
            uint32_t p = px[y / K * W + x / K];
            unsigned char rgb[3] = { (unsigned char)(p >> 16), (unsigned char)(p >> 8), (unsigned char)p };
            fwrite(rgb, 1, 3, f);
        }
    return fclose(f) ? 1 : 0;
}

int main(int argc, char **argv)
{
    wlwin_hidpi();
    lm_theme_load_env();
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);                               /* (inherited as ignored from some launchers: the sound player is waited for) */
    int win_w = WLRAIL_W + 960, win_h = 720 + STAT_H;
    const char *file = NULL;
    int level = 0;
    bool direct = false, edit = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest"))
            return selftest();
        if (!strcmp(argv[i], "--print-level")) {
            fputs(HOP_LEVELS[LM_CLAMP(i + 1 < argc ? atoi(argv[i + 1]) - 1 : 0, 0, HOP_NLEVELS - 1)], stdout);
            return 0;
        }
        if (!strcmp(argv[i], "--shot") && i + 1 < argc)
            return shot(argv[i + 1], i + 2 < argc ? atoi(argv[i + 2]) : 48, i + 3 < argc ? atoi(argv[i + 3]) - 1 : 0, i + 4 < argc ? atoi(argv[i + 4]) : 0);
        if (!strcmp(argv[i], "--level") && i + 1 < argc) {
            int wd, n;                                      /* "3-2", or the level's number 1..12 */
            i++;
            level = sscanf(argv[i], "%d-%d", &wd, &n) == 2 ? (wd - 1) * 3 + n - 1 : atoi(argv[i]) - 1;
            level = LM_CLAMP(level, 0, HOP_NLEVELS - 1);
            direct = true;
        } else if (!strcmp(argv[i], "--edit")) {
            edit = true;
        } else if (!strcmp(argv[i], "--file") && i + 1 < argc) {
            file = argv[++i];
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 320 || win_h < 280) {
                fprintf(stderr, "mellagui-hop: --size wants a size like 1012x744\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: mellagui-hop [--level 1-1 .. 4-3] [--file LEVEL.txt] [--edit] [--size WxH] | --print-level [1..12] | --selftest\n");
            return 2;
        }
    }
    g_dump = getenv("MELLAGUI_HOP_DUMP");
    static struct app a;
    a.file = file;
    a.level = level;
    char err[160];
    if (read_level(&a.lv, file, level, err, sizeof(err)) < 0) {
        fprintf(stderr, "mellagui-hop: %s: %s\n", file ? file : "the built-in level", err);
        return 1;
    }
    a.hover = -1;
    a.pc_hover = a.pc_down = -1;
    wlrail_init(&a.ran);
    static const struct wlwin_ops ops = { .paint = paint, .global = global_event, .pointer = pointer_event, .keyboard = keyboard_event, .menu = menu_event, .close = close_event };
    if (wlwin_connect(&a.win, "mellagui-hop", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, N_("Nine Lives"), "mellagui.hop", win_w, win_h, WLRAIL_W + 320, 240 + STAT_H) < 0)
        return 1;
    wlclip_attach(&a.clip, &a.win);
    wlpicker_init(&a.pk, txt_file);
    a.hx = a.bar_grab = -1;
    a.tool = 1;
    records_load(&a.rec);
    a.focused = true;
    begin(&a, START_NEW);
    if (!file && !direct)
        to_map(&a);
    if (edit && !file)
        to_editor(&a);
    hs_open();
    a.last_ms = now_ms();
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        if ((running(&a) || a.map) && (timeout < 0 || timeout > 15))
            timeout = 15;
        if (a.check > 0 && (timeout < 0 || timeout > 150))
            timeout = 150;
        if (!wlwin_step(&a.win, timeout))
            break;
        advance(&a, now_ms());
    }
    check_stop(&a);
    draft_save(&a);
    hs_close();
    wlwin_destroy(&a.win);
    free(a.low);
    free(a.big);
    return 0;
}
