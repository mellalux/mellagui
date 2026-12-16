/*
 * mellagui-hop - Nine Lives, a side-on platform game with Tom the cat.
 *
 *   mellagui-hop [--level 1..3] [--size WxH]            play the garden (from 1-1, or from the level named)
 *   mellagui-hop --file LEVEL.txt                       play a level of your own; R reads the file again
 *   mellagui-hop --print-level [1..3]                   a built-in level as text, to start one's own from
 *   mellagui-hop --selftest                             the rules without a display, and a solver that walks the built-in level to its end
 *   mellagui-hop --shot FILE.ppm [X [LEVEL [POWER]]]                    one picture of the game with Tom at X game pixels, without a display
 *
 * Fish are points (fifty give a lost life back), a cardboard box hit from below has one, a mouse is jumped on and bites from the side. Tom has nine lives.
 *
 * It opens on a map of the garden: a level is open once the one before it has been finished, and the best time and score of each are kept in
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
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "hop.h"
#include "hoplevel.h"
#include "hopsound.h"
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
        box(c, x, 32, 100 * g->boss.hp / HOP_BOSS_HP, 6, 0xe2483d);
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
        } else {
            int frame = m->state == HOP_M_WALK ? (int)fabsf(m->x / 5) & 1 : 0;
            sprite(c, x, y, MOUSE[frame], 16, 9, m->dir > 0, m->state == HOP_M_KNOCKED, mouse_colour);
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
    const struct hop_boss *b = &g->boss;
    if ((b->state == HOP_B_ASLEEP || b->state == HOP_B_AWAKE || (b->state == HOP_B_DOWN && b->y < HOP_ROWS * HOP_TILE)) && !(b->inv / 7 & 1)) {
        int ox = (int)lroundf(b->x) - cam - 2, oy = (int)lroundf(b->y) - 2;
        bool down = b->state == HOP_B_DOWN, right = b->dir > 0;
        int frame = b->state == HOP_B_AWAKE ? (int)fabsf(b->x / 7) & 1 : 0;
        for (int r = 0; r < 9; r++)
            for (int i = 0; i < 16; i++)
                if (MOUSE[frame][r][i] != '.')
                    box(c, ox + (right ? 15 - i : i) * 2, oy + (down ? 8 - r : r) * 2, 2, 2, rat_colour(MOUSE[frame][r][i]));
        if (!down) {                                        /* the crown */
            int cx = ox + (right ? 17 : 4);
            box(c, cx - 1, oy - 7, 13, 8, 0x4a3526);
            box(c, cx, oy - 2, 11, 2, 0xffc928);
            for (int k = 0; k < 3; k++)
                box(c, cx + k * 4, oy - 6, 3, 4, 0xffc928);
            box(c, cx + 5, oy - 2, 1, 1, 0xe2483d);
        }
    }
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

static void draw_back(struct canvas *c, const struct light *li, int cam, int64_t t)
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

static void draw_tile(struct canvas *c, const struct hop_game *g, const struct hop_level *lv, int tx, int ty, int x, int64_t t)
{
    int y0 = ty * HOP_TILE;
    switch (lv->cell[ty][tx]) {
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
        box(c, x, y0, 16, 16, 0xa86b3c);
        for (int i = 0; i < 6; i++) {
            uint32_t h = hash2(tx * 7 + i, ty);
            box(c, x + (int)(h % 14), y0 + (int)(h >> 8) % 14, 2, 2, i & 1 ? 0x8a5330 : 0xc2895a);
        }
        if (ty == 0 || lv->cell[ty - 1][tx] != HOP_GROUND) {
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

static void draw_game(struct canvas *c, const struct hop_game *g, const struct hop_level *lv, int light, int cam, int64_t t)
{
    draw_back(c, &LIGHTS[light % 3], cam, t);
    for (int tx = LM_MAX(0, cam / HOP_TILE - 1); tx <= (cam + c->w) / HOP_TILE && tx < lv->cols; tx++)
        for (int ty = 0; ty < HOP_ROWS; ty++)
            draw_tile(c, g, lv, tx, ty, tx * HOP_TILE - cam, t);
    draw_finish(c, g, lv, cam, t);
    draw_mice(c, g, cam);
    draw_things(c, g, cam, t);
    if (!g->over)
        draw_tom(c, g, cam, t);
    draw_hud(c, g);
}

/* ---- the map ---- */

static void map_node(int i, int vw, int *x, int *y)
{
    static const int ys[HOP_NLEVELS] = { 176, 126, 162 };
    *x = vw * (2 * i + 1) / (2 * HOP_NLEVELS);
    *y = ys[i];
}

/* `at` is where Tom is along the path: 0 = the first place, 1.5 = half way from the second to the third */
static void draw_map(struct canvas *c, double at, int face, int unlocked, const int *best, int64_t t)
{
    draw_back(c, &LIGHTS[0], 0, t);
    box(c, 0, 206, c->w, c->h - 206, 0x4fae3f);
    for (int i = 0; i + 1 < HOP_NLEVELS; i++) {
        int x0, y0, x1, y1;
        map_node(i, c->w, &x0, &y0);
        map_node(i + 1, c->w, &x1, &y1);
        for (int k = 1; k < 12; k++)
            disc(c, x0 + (x1 - x0) * k / 12, y0 + (y1 - y0) * k / 12, 2, i + 1 < unlocked ? 0xfff3b0 : 0x6d8a6e);
    }
    for (int i = 0; i < HOP_NLEVELS; i++) {
        int x, y;
        map_node(i, c->w, &x, &y);
        disc(c, x, y + 3, 17, 0x2f6e2a);
        disc(c, x, y, 17, 0x3d2c1c);
        disc(c, x, y, 15, i >= unlocked ? 0x9aa0a8 : best[i] ? 0x3fae4a : 0xffc928);
        if (i >= unlocked) {                                /* a padlock */
            box(c, x - 4, y - 8, 9, 9, 0x4a4f58);
            box(c, x - 2, y - 6, 5, 7, 0x9aa0a8);
            box(c, x - 6, y - 1, 13, 10, 0x4a4f58);
        } else {
            number(c, x - 3, y - 5, i + 1);
        }
        if (i == HOP_NLEVELS - 1) {                         /* the King lives here */
            box(c, x - 7, y - 30, 15, 10, 0x4a3526);
            box(c, x - 6, y - 23, 13, 2, 0xffc928);
            for (int k = 0; k < 3; k++)
                box(c, x - 6 + k * 5, y - 29, 3, 6, 0xffc928);
        }
    }
    int a = LM_CLAMP((int)at, 0, HOP_NLEVELS - 1), b = LM_MIN(a + 1, HOP_NLEVELS - 1), x0, y0, x1, y1;
    double u = at - a;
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

enum prompt { P_NONE, P_WON, P_OVER, P_HELP, P_LEAVE };
enum { B_MAP, B_RESTART, B_PAUSE, B_MUSIC, B_SOUND, B_HELP, B_COUNT };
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
};

static const char *g_dump;

static int64_t now_ms(void) { return wlrail_now(); }
static bool running(const struct app *a) { return !a->paused && a->prompt == P_NONE && !a->map; }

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
        snprintf(err, (size_t)errn, "the file is too big for a level");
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
    if (a->file) {                                          /* a level that is being made: what was saved is what is played */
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
    a->paused = false;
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
    if ((ev & HOP_EV_WON) && !a->file) {
        a->record = records_won(&a->rec, a->level, (int)a->g.steps, a->g.score - a->entry.score);
        records_save(&a->rec);
    }
}

static int tune_now(const struct app *a)
{
    if (a->map)
        return HS_MAP;
    if (a->g.won || a->g.over)
        return HS_QUIET;
    if (a->g.boss.state == HOP_B_AWAKE)
        return HS_BOSS;
    return HS_DAY + (a->file ? 0 : a->level);
}

static void advance(struct app *a, int64_t now)
{
    double dt = (double)LM_CLAMP(now - a->last_ms, 0, 50) / 1000.0;
    a->last_ms = now;
    hs_tune(tune_now(a));
    hs_set(a->rec.music, a->rec.sounds, a->focused && !a->paused);
    if (a->map) {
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

static void rails(const struct app *a, struct wlrail *L)
{
    static const char *const tips[B_COUNT] = { "Map  Backspace", "This level again  R", "Pause  P", "Music  M", "Sounds  N", "Keys  F1" };
    static void (*const icons[B_COUNT])(struct wlwin *, int, int, uint32_t, uint32_t) = { ic_map, ic_restart, ic_pause, ic_music, ic_sound, NULL };
    const uint32_t base[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green, lm_theme.btn_amber, lm_theme.btn_purple, lm_theme.btn_slate, lm_theme.btn_rose };
    const uint32_t lite[B_COUNT] = { lm_theme.btn_blue, lm_theme.btn_green_lit, lm_theme.btn_amber_lit, lm_theme.btn_purple_lit, lm_theme.btn_slate_lit, lm_theme.btn_rose_lit };
    memset(L, 0, sizeof(*L));
    L->y1 = a->win.bh > 0 ? a->win.bh - STAT_H : 400;
    L->n = B_COUNT;
    for (int i = 0; i < B_COUNT; i++)
        L->it[i] = (struct wlrail_item){ .tip = tips[i], .icon = icons[i], .text = i == B_HELP ? "?" : NULL, .base = base[i], .lite = lite[i],
                                         .show = i != B_MAP || !a->file, .idle = a->map && (i == B_MAP || i == B_RESTART || i == B_PAUSE),
                                         .lit = (i == B_PAUSE && a->paused) || (i == B_MUSIC && a->rec.music) || (i == B_SOUND && a->rec.sounds),
                                         .gap = i == B_MUSIC, .bottom = i == B_HELP };
}

static void press_button(struct app *a, int i)
{
    switch (i) {
    case B_MAP:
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
        if (a->g.over)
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
    c->h = LM_MIN(a->prompt == P_HELP ? 390 : a->prompt == P_LEAVE ? 130 : 200, a->win.bh - 16);
    wlcard_center(&a->win, c);
}

static const char *const HELP_LINES[] = {
    "Left and Right (or A and D) walk, Shift runs.",
    "Space, Up or W jumps: hold it for a high jump, tap it for a hop.",
    "Jump on a mouse. From the side it bites, and Tom has nine lives.",
    "Cardboard boxes are opened with the head: fish, a cat coin, yarn, a life.",
    "The coin makes Tom big: a bite then takes his size and not a life.",
    "With the yarn (and its red scarf) X or F throws a ball.",
    "Walk into Filip to send him sliding. With Shift held Tom picks him up,",
    "he is a shield then; let Shift go and off he slides.",
    "A green sign is where a lost life starts again. 50 fish give a life back.",
    "P or Esc pauses, R plays this level again, Backspace goes to the map.",
    "M switches the music, N the sounds.",
};

static void paint_card(struct app *a)
{
    struct wlwin *w = &a->win;
    struct wlcard c;
    int nb;
    card_rect(a, &c, &nb);
    wlcard_frame(w, &c, c.w, c.h, a->prompt == P_WON ? "Level done" : a->prompt == P_OVER ? "Game over" : a->prompt == P_LEAVE ? "Map" : "Keys", lm_theme.accent, lm_theme.background, lm_theme.text_bright);
    bool more = a->prompt == P_WON && !a->file && a->level + 1 < HOP_NLEVELS;
    const char *labels[2] = { a->prompt == P_LEAVE ? "Stay" : a->prompt == P_HELP || a->file ? "Close" : "Map",
                              a->prompt == P_LEAVE ? "Leave" : more ? "Next level" : "Play again" };
    uint32_t cols[2] = { a->prompt == P_HELP ? lm_theme.btn_blue : lm_theme.btn_grey, lm_theme.btn_green };
    if (a->prompt == P_WON || a->prompt == P_OVER) {
        char line[120];
        int s = (int)(a->g.steps / HOP_HZ);
        if (a->prompt == P_WON && !more && !a->file)
            snprintf(line, sizeof(line), "The garden is safe! Tom has %d %s left.", a->g.lives, a->g.lives == 1 ? "life" : "lives");
        else if (a->prompt == P_WON)
            snprintf(line, sizeof(line), "Tom made it in %d:%02d with %d %s left.", s / 60, s % 60, a->g.lives, a->g.lives == 1 ? "life" : "lives");
        else
            snprintf(line, sizeof(line), "That was the ninth life.");
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, line, 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
        snprintf(line, sizeof(line), "Fish %d, mice %d.", a->g.fish, a->g.stomps);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + LM_FONT_H + 6, line, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
        snprintf(line, sizeof(line), "Score %d.", a->g.score);
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46 + 2 * (LM_FONT_H + 6), line, 1, lm_theme.text_dim, c.w - 2 * WLCARD_PAD);
        if (a->prompt == P_WON && a->record)
            wlwin_text_bold(w, c.x + WLCARD_PAD, c.y + 46 + 3 * (LM_FONT_H + 6), "A new record!", 1, 0xffc928u, c.w - 2 * WLCARD_PAD);
    } else if (a->prompt == P_LEAVE) {
        wlwin_text(w, c.x + WLCARD_PAD, c.y + 46, "Give this game up and go to the map?", 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    } else {
        for (size_t i = 0; i < sizeof(HELP_LINES) / sizeof(HELP_LINES[0]); i++)
            wlwin_text(w, c.x + WLCARD_PAD, c.y + 42 + (int)i * (LM_FONT_H + 6), HELP_LINES[i], 1, lm_theme.text, c.w - 2 * WLCARD_PAD);
    }
    wlcard_buttons(w, &c, labels, nb, cols, a->pc_hover, a->pc_down, lm_theme.on_colour);
}

static void card_accept(struct app *a, int which)
{
    if ((a->prompt == P_LEAVE && which == 1) || ((a->prompt == P_WON || a->prompt == P_OVER) && which == 0 && !a->file)) {
        to_map(a);
        return;
    }
    if ((a->prompt == P_WON || a->prompt == P_OVER) && which == 1) {
        bool more = a->prompt == P_WON && !a->file && a->level + 1 < HOP_NLEVELS;
        begin(a, more ? START_NEXT : START_NEW);
        if (!more && !a->file) {                            /* a new game is from the first level */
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

static void write_dump(struct app *a)
{
    if (!g_dump)
        return;
    FILE *f = fopen(g_dump, "w");
    if (!f)
        return;
    fprintf(f, "state map=%d pick=%d unlocked=%d music=%d sounds=%d level=%d power=%d x=%d y=%d ground=%d dead=%d won=%d falls=%d paused=%d prompt=%d cols=%d lives=%d fish=%d score=%d over=%d\n", a->map, a->pick, a->rec.unlocked, a->rec.music, a->rec.sounds, a->level, a->g.power,
            (int)a->g.x, (int)a->g.y, a->g.ground, a->g.dead > 0, a->g.won, a->g.falls, a->paused, (int)a->prompt, a->lv.cols,
            a->g.lives, a->g.fish, a->g.score, a->g.over);
    fclose(f);
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    wlwin_fill(w, 0, 0, w->bw, w->bh, 0x0f131cu);
    struct lay L;
    layout(a, &L);
    int pw = L.vw * L.k, ph = VIEW_H * L.k;
    a->low = room(a->low, &a->low_n, (size_t)L.vw * VIEW_H);
    a->big = room(a->big, &a->big_n, (size_t)pw * ph);
    struct canvas c = { a->low, L.vw, VIEW_H };
    if (a->map)
        draw_map(&c, a->map_at, a->pick < a->map_at ? -1 : 1, a->rec.unlocked, a->rec.steps, now_ms());
    else
        draw_game(&c, &a->g, &a->lv, a->file ? 0 : a->level, cam_clamp(a->cam, &a->lv, L.vw), now_ms());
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
        const char *t = "Nine Lives";
        int vw = pw / s;
        wlwin_text_bold(w, L.x + (vw - lm_font_text_width_bold(t) * 3) / 2, L.y + 16 * L.k / s, t, 3, 0x1d3550u, 0);
        for (int i = 0; i < HOP_NLEVELS; i++) {
            char name[64];
            int gx, gy;
            map_node(i, L.vw, &gx, &gy);
            int cx = L.x + gx * L.k / s, ty = L.y + (gy + 25) * L.k / s;
            snprintf(name, sizeof(name), "Garden 1-%d", i + 1);
            wlwin_text_bold(w, cx - lm_font_text_width_bold(name) / 2, ty, name, 1, i == a->pick ? 0xfff3b0u : 0xffffffu, 0);
            if (i >= a->rec.unlocked)
                snprintf(name, sizeof(name), "locked");
            else if (a->rec.steps[i])
                snprintf(name, sizeof(name), "%d:%02d   %d", a->rec.steps[i] / HOP_HZ / 60, a->rec.steps[i] / HOP_HZ % 60, a->rec.score[i]);
            else
                snprintf(name, sizeof(name), "not finished");
            wlwin_text(w, cx - lm_font_text_width(name) / 2, ty + LM_FONT_H + 2, name, 1, 0xe4f3dcu, 0);
        }
    }
    if (a->paused) {
        const char *t = "Paused";
        wlwin_text_bold(w, L.x + (pw / s - lm_font_text_width_bold(t) * 2) / 2, L.y + ph / s / 3, t, 2, 0x1d3550u, 0);
    }
    int sy = w->bh - STAT_H;
    wlwin_fill(w, 0, sy, w->bw, STAT_H, lm_theme.bar);
    char line[200];
    int sec = (int)(a->g.steps / HOP_HZ);
    if (a->map)
        snprintf(line, sizeof(line), "Left and Right choose a level, Enter plays it");
    else if (a->msg[0])
        snprintf(line, sizeof(line), "%s", a->msg);
    else
        snprintf(line, sizeof(line), "Garden 1-%d   Time %d:%02d   Lives %d   Fish %d   Score %d", a->level + 1, sec / 60, sec % 60, a->g.lives, a->g.fish, a->g.score);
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
    if (a->prompt != P_NONE) {
        card_pointer(a, op, args);
        return;
    }
    struct wlrail L;
    rails(a, &L);
    if (op == LM_WL_POINTER_EVT_MOTION) {
        a->hover = wlrail_at(&L, a->px, a->py);
        w->redraw = true;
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
        for (int i = 0; i < HOP_NLEVELS; i++) {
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
        if (running(a))
            a->paused = true;
        w->redraw = true;
        return;
    }
    if (op != LM_WL_KEYBOARD_EVT_KEY)
        return;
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
        return;
    }
    if (ks == LM_KS_F1)
        press_button(a, B_HELP);
    else if (code == 50)
        press_button(a, B_MUSIC);
    else if (code == 49)
        press_button(a, B_SOUND);
    else if (a->map) {
        if (k == K_LEFT || k == K_A)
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
            steps(&g, &quiet, moves[m], 10);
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
                snprintf(missed, (size_t)missedn, "'%c' at column %d, row %d", lv->cell[ty][tx], tx, ty);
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
    for (int i = 0; i < HOP_NLEVELS; i++) {
        CHECK(hop_level_parse(&lv, HOP_LEVELS[i], err, sizeof(err)) == 0, "level 1-%d: %s", i + 1, err);
        CHECK(solvable(&lv, false, missed, sizeof(missed)), "1-%d: no way to the flag", i + 1);
        CHECK(!missed[0], "1-%d: nobody can reach the %s", i + 1, missed);
        CHECK(solvable(&lv, true, missed, sizeof(missed)), "1-%d: a big Tom cannot get to the flag", i + 1);
        CHECK(lv.nmice > 5 && lv.nfilips > 0, "1-%d: %d mice, %d Filips", i + 1, lv.nmice, lv.nfilips);
        CHECK((lv.boss_tx >= 0) == (i == 2), "1-%d: the King is in the wrong level", i + 1);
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
    /* the King holds the flag, takes several hits and then it is free */
    CHECK(hop_level_parse(&lv, "S.........K......F..\n####################\n", err, sizeof(err)) == 0, "the King: %s", err);
    hop_reset(&g, &lv);
    steps(&g, &lv, none, 5);
    CHECK(g.boss.state == HOP_B_AWAKE && g.boss.hp == HOP_BOSS_HP, "the King did not wake");
    g.x = 18 * HOP_TILE;
    hop_step(&g, &lv, none);
    CHECK(!g.won, "the flag was taken past a standing King");
    for (int n = 0; n < HOP_BOSS_HP / 2; n++) {
        CHECK(g.boss.state == HOP_B_AWAKE, "the King fell after %d stomps", n);
        g.boss.inv = 0;
        g.boss.vy = 0;
        g.x = g.boss.x + 8;
        g.y = g.boss.y - hop_h(&g) + 3;
        g.vx = 0;
        g.vy = 150;
        hop_step(&g, &lv, none);
        CHECK(g.vy < 0 && !g.dead, "stomp %d on the King", n + 1);
    }
    CHECK(g.boss.state == HOP_B_DOWN, "four stomps did not finish the King (hp %d)", g.boss.hp);
    g.x = 18 * HOP_TILE;
    g.y = 10 * HOP_TILE;
    hop_step(&g, &lv, none);
    CHECK(g.won, "the flag was not free after the King");
    /* the next level: what he has comes along */
    g.lives = 4;
    g.fish = 17;
    g.power = HOP_YARN;
    int score = g.score;
    CHECK(hop_level_parse(&lv, "S.....\n......\n######\n", err, sizeof(err)) == 0, "a next level");
    hop_next(&g, &lv);
    steps(&g, &lv, none, 5);
    CHECK(g.lives == 4 && g.fish == 17 && g.score == score && g.power == HOP_YARN && g.big && !g.won && g.post_tx < 0, "what came along to the next level");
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
        records_won(&r, 2, 9000, 9000);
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
    bool direct = false;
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
            level = LM_CLAMP(atoi(argv[++i]), 1, HOP_NLEVELS) - 1;
            direct = true;
        } else if (!strcmp(argv[i], "--file") && i + 1 < argc) {
            file = argv[++i];
        } else if (!strcmp(argv[i], "--size") && i + 1 < argc) {
            char junk;
            if (sscanf(argv[++i], "%dx%d%c", &win_w, &win_h, &junk) != 2 || win_w < 320 || win_h < 280) {
                fprintf(stderr, "mellagui-hop: --size wants a size like 1012x744\n");
                return 2;
            }
        } else {
            fprintf(stderr, "usage: mellagui-hop [--level 1..3] [--file LEVEL.txt] [--size WxH] | --print-level [1..3] | --selftest\n");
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
    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event, .close = close_event };
    if (wlwin_connect(&a.win, "mellagui-hop", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Nine Lives", "mellagui.hop", win_w, win_h, WLRAIL_W + 320, 240 + STAT_H) < 0)
        return 1;
    records_load(&a.rec);
    a.focused = true;
    begin(&a, START_NEW);
    if (!file && !direct)
        to_map(&a);
    hs_open();
    a.last_ms = now_ms();
    while (a.win.running) {
        struct wlrail L;
        rails(&a, &L);
        int timeout = wlrail_loop(&a.win, &a.ran, &L, a.hover, -1);
        if ((running(&a) || a.map) && (timeout < 0 || timeout > 15))
            timeout = 15;
        if (!wlwin_step(&a.win, timeout))
            break;
        advance(&a, now_ms());
    }
    hs_close();
    wlwin_destroy(&a.win);
    free(a.low);
    free(a.big);
    return 0;
}
