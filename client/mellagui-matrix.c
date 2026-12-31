/*
 * mellagui-matrix: a screensaver, falling green code in the manner of the film.
 *
 *   mellagui-matrix                 full screen, any key, button or a pointer movement ends it (the compositor also ends it by itself
 *                                   when it started the program as the screensaver: settings, Screensaver page)
 *   mellagui-matrix --flat          the classic flat rain instead of the room
 *   mellagui-matrix --at SECONDS   starts the camera's drift and the cat's story at that moment (to look at a certain pose, and the tests)
 *   mellagui-matrix --no-cat        the room without Tom, the cat that lives on its floor (client/matrixcat.c)
 *   mellagui-matrix --no-turtle     the room without Filip, the map turtle that swims through its air (client/matrixturtle.c)
 *   mellagui-matrix --meow          Tom meows (a sound made in code, client/meow.c) now and then, the moment he turns his head to the camera
 *   mellagui-matrix --meow-wav FILE writes one meow (--seed N picks which) as a WAV file and ends
 *   mellagui-matrix --density PCT   how crowded the rain is, 50..300 (default 260)
 *   mellagui-matrix --time HH:MM    the window shows that time of day (default: the real time, following the clock): sun, moon and stars, colours
 *   mellagui-matrix --clock-speed N the day passes N minutes a second (to look at it)
 *   mellagui-matrix --sun HH:MM,HH:MM|auto|none   when the sun rises and sets (see below); default: auto with the real clock, none with --time / --clock-speed
 *   mellagui-matrix --bench WxH     draws the room a few seconds without a display and prints the time of a frame
 *   mellagui-matrix --windowed      an ordinary window (to look at it, or to leave running beside other windows)
 *   mellagui-matrix --speed PERCENT how fast the rain falls, 25..400 (default 100)
 *   mellagui-matrix --seed N        fixed random numbers (tests)
 *   mellagui-matrix --selftest      checks the rain's arithmetic without a display
 *
 * The sun and the moon follow the real day: with the real clock the window takes today's sunrise and sunset of the place (src/smartsun.h: the smart home's
 * place, else the time zone's; $MELLAGUI_SMART_SUN replaces the calculation), so in a Tallinn December the sun is up from 09:17 to 15:21 and the moon from the
 * sunset to the sunrise. `--time` / `--clock-speed` keep the plain 06:00 / 18:00 of the sky model unless --sun says otherwise (the tests rely on it).
 *
 * By default the rain is on the walls, the floor and the ceiling of a room (software ray casting, the camera drifts slowly, there is a dark window in
 * the far wall). Every column has a bright head that falls at its own speed and leaves a trail that fades out. The letters are the digits, the Latin letters
 * and some signs of the built-in font, mirrored like the ones in the film, and they change here and there while they fade.
 * Drawn in software into one shm buffer like the other small programs (wlwin.c); the flat rain about 25 frames a second, the room 12.5.
 */
#pragma GCC optimize("O3", "fast-math")
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../src/lang.h"
#include "font.h"
#include "keymap.h"
#include "matrixcat.h"
#include "matrixturtle.h"
#include "meow.h"
#include "smartsun.h"
#include "theme.h"
#include "util.h"
#include "wlwin.h"

#define TICK_MS 40                      /* one step of the rain (25 a second) */
#define ROOM_TICKS 2                    /* the room is drawn every 2nd step (12.5 pictures a second): a ray for every pixel is dear */
#define ROOM_PIXELS 1300000u            /* ... and with at most this many pixels: a bigger screen gets a half (third) size picture, enlarged */
#define MOVE_END_PX 14                  /* the pointer has to travel this far to end the show (a bump of the desk should not) */
#define GLYPHS_MAX 128

struct column {
    float pos;                          /* row of the head (fractional; negative = still waiting above the screen) */
    float speed;                        /* rows per step */
    int row;                            /* last row the head has written */
    int fade;                           /* 0..255: how much of a cell's brightness is left after a step (256 = nothing fades) */
};

struct rain {
    int cols, rows;
    uint16_t *glyph;                    /* cols * rows code points */
    uint8_t *bright;                    /* cols * rows: 255 = the head, then fading */
    struct column *col;                 /* cols * heads: several heads may fall down one column when it is crowded */
    uint64_t rng;
    int speed_pct;
    int density;                        /* percent: 100 = the old rain; more = shorter gaps between heads, longer trails */
    uint32_t set[GLYPHS_MAX];
    int nset;
};

/* ---- random numbers and the character set ---------------------------------------------------------------------------- */

static uint32_t rnd(struct rain *r)
{
    r->rng ^= r->rng << 13;
    r->rng ^= r->rng >> 7;
    r->rng ^= r->rng << 17;
    return (uint32_t)(r->rng >> 11);
}

static int rnd_range(struct rain *r, int n)
{
    return n > 0 ? (int)(rnd(r) % (uint32_t)n) : 0;
}

static void make_set(struct rain *r)
{
    r->nset = 0;
    for (uint32_t c = '0'; c <= '9'; c++)
        r->set[r->nset++] = c;
    for (uint32_t c = 'A'; c <= 'Z'; c++)
        r->set[r->nset++] = c;
    for (const char *s = ":.=*+-<>|\"'~^?!#$%&@"; *s; s++)
        r->set[r->nset++] = (uint32_t)(unsigned char)*s;
    for (uint32_t c = 0xc0; c <= 0xff && r->nset < GLYPHS_MAX; c++)     /* the accented Latin letters look the most foreign */
        if (c != 0xd7 && c != 0xf7)
            r->set[r->nset++] = c;
    for (uint32_t c = 0x2550; c <= 0x256c && r->nset < GLYPHS_MAX; c += 3)
        r->set[r->nset++] = c;
}

static uint32_t pick_glyph(struct rain *r)
{
    return r->set[rnd_range(r, r->nset)];
}

/* ---- the rain -------------------------------------------------------------------------------------------------------- */

static void restart(struct rain *r, struct column *c, bool first)
{
    int pct = LM_CLAMP(r->speed_pct, 25, 400);
    c->speed = (0.22f + (float)rnd_range(r, 60) / 100.0f) * (float)pct / 100.0f;      /* 0.22 .. 0.81 rows a step */
    int dens = LM_CLAMP(r->density > 0 ? r->density : 100, 50, 300);
    int fade = 226 + rnd_range(r, 22) + (dens - 100) / 12;                          /* trails of roughly 18 to 70 rows, longer when it is crowded */
    c->fade = fade > 252 ? 252 : fade;
    c->pos = first ? -(float)rnd_range(r, LM_MAX(r->rows * 100 / dens, 2)) : -(float)rnd_range(r, LM_MAX(r->rows / 3 * 100 / dens, 2) + 2);
    c->row = (int)c->pos - 1;
}

static int rain_heads(const struct rain *r)
{
    int n = (LM_CLAMP(r->density > 0 ? r->density : 100, 50, 300) + 50) / 100;
    return LM_CLAMP(n, 1, 3);
}

static bool rain_resize(struct rain *r, int cols, int rows)
{
    if (cols < 1 || rows < 1)
        return false;
    free(r->glyph);
    free(r->bright);
    free(r->col);
    r->cols = cols;
    r->rows = rows;
    r->glyph = calloc((size_t)cols * (size_t)rows, sizeof(uint16_t));
    r->bright = calloc((size_t)cols * (size_t)rows, 1);
    r->col = calloc((size_t)cols * (size_t)rain_heads(r), sizeof(struct column));
    if (!r->glyph || !r->bright || !r->col)
        return false;
    for (int x = 0; x < cols * rain_heads(r); x++)
        restart(r, &r->col[x], true);
    for (size_t i = 0; i < (size_t)cols * (size_t)rows; i++)
        r->glyph[i] = (uint16_t)pick_glyph(r);
    return true;
}

static void rain_step(struct rain *r);

/* A rain that has been falling for a while already (so the screen is not empty at the start). */
static void rain_warm_up(struct rain *r)
{
    for (int i = 0; i < r->rows * 3 + 40; i++)
        rain_step(r);
}

/* One step: everything fades, the heads move on, and a few letters change. */
static void rain_step(struct rain *r)
{
    int nh = rain_heads(r);
    for (int x = 0; x < r->cols; x++) {
        int fade = r->col[x * nh].fade;                              /* the column's cells fade by its first head's rate */
        for (int y = 0; y < r->rows; y++) {
            uint8_t *b = &r->bright[(size_t)y * (size_t)r->cols + (size_t)x];
            if (*b)
                *b = (uint8_t)((*b * fade) >> 8);
        }
        for (int k = 0; k < nh; k++) {
            struct column *c = &r->col[x * nh + k];
            c->pos += c->speed;
            int head = (int)c->pos;
            while (c->row < head) {
                c->row++;
                if (c->row >= 0 && c->row < r->rows) {
                    size_t i = (size_t)c->row * (size_t)r->cols + (size_t)x;
                    r->bright[i] = 255;
                    r->glyph[i] = (uint16_t)pick_glyph(r);
                }
            }
            if (head - 8 > r->rows + (255 * 4 / (256 - c->fade)))      /* the whole trail has left the screen */
                restart(r, c, false);
        }
    }
    int mutate = LM_MAX(r->cols * r->rows / 50, 1);                  /* some letters change while they fade */
    for (int k = 0; k < mutate; k++) {
        size_t i = (size_t)rnd_range(r, r->cols * r->rows);
        if (r->bright[i] > 24 && r->bright[i] < 250)
            r->glyph[i] = (uint16_t)pick_glyph(r);
    }
}

/* Cell colour: the head is almost white, the trail green, fading to black. */
static uint32_t cell_color(int b)
{
    if (b >= 250)
        return 0xd8ffe0u;
    int g = b * b / 255 * 4 / 5 + b / 5;                              /* a little steeper than linear: the trail dies out gently */
    return ((uint32_t)(g / 9) << 16) | ((uint32_t)g << 8) | (uint32_t)(g / 4 + (b > 128 ? (b - 128) / 6 : 0));
}

/* ---- the room: rain on six surfaces, drawn by casting a ray for every pixel ------------------------------------------------ */

#define ROOM_W 8.0f                     /* x from -4 to 4 */
#define ROOM_H 3.0f                     /* y from 0 (floor) to 3 (ceiling) */
#define ROOM_D 6.0f                     /* the far wall with the window is at z = 6 (Tom and the turtle live near it) ... */
#define ROOM_Z0 (-6.0f)                 /* ... and the room reaches back to here, so that the camera can be 5..10 m from the window */
#define ROOM_L (ROOM_D - ROOM_Z0)       /* the room's length */
#define CELL_W 0.096f                   /* one letter (with its gap) in metres: big enough to read at a few metres */
#define CELL_H 0.17f
#define NSURF 6                         /* 0 left, 1 right, 2 near, 3 far, 4 floor, 5 ceiling */
/* The window in the far wall, in cells of that wall's rain (columns from the left, rows from the ceiling): glass in [WIN_C0, WIN_C1) x [WIN_R0, WIN_R1), the frame
 * FRAME_T wide around it and a cross of bars. The frame is made of finer letters (half the size) than the walls: they rain down the frame and the bars. */
#define WIN_C0 28                       /* (the window is about as wide as before, 2.8 m, in the middle of the 8 m wall) */
#define WIN_C1 57
#define WIN_R0 2
#define WIN_R1 13
#define FRAME_T 0.14f                   /* the frame's width in metres */
#define FCW (CELL_W * 0.5f)             /* the frame's letters: half the size of the walls' */
#define FCH (CELL_H * 0.5f)
#define GLYPH_MAX_CP 0x2600

/* The window in 3D: the frame stands out of the wall by ROOM_D - ZF, the opening is a recess (a tube of letters) down to the glass at ZG, and a cross of bars
 * sits in it between ZB0 and ZB1. Everything in metres. */
#define OPEN_X0 ((float)WIN_C0 * CELL_W - ROOM_W / 2)
#define OPEN_X1 ((float)WIN_C1 * CELL_W - ROOM_W / 2)
#define OPEN_Y1 (ROOM_H - (float)WIN_R0 * CELL_H)
#define OPEN_Y0 (ROOM_H - (float)WIN_R1 * CELL_H)
#define OUT_X0 (OPEN_X0 - FRAME_T)
#define OUT_X1 (OPEN_X1 + FRAME_T)
#define OUT_Y0 (OPEN_Y0 - FRAME_T)
#define OUT_Y1 (OPEN_Y1 + FRAME_T)
#define ZF (ROOM_D - 0.12f)
#define ZG (ROOM_D + 0.32f)
#define ZB0 (ROOM_D + 0.04f)
#define ZB1 (ROOM_D + 0.15f)
#define BAR_HALF_W 0.05f
#define BAR_HALF_H 0.06f

struct cam {
    float ox, oy, oz;                   /* position */
    float fx, fy, fz, rx, ry, rz, ux, uy, uz;       /* forward, right, up */
};

/* The weather behind the window (`--weather`, or the weather program's $XDG_CACHE_HOME/mellagui/weather/now.txt): what the sky, the land and the glass
 * show. The numbers are 0..1; `cur` moves towards `want` in a few seconds when the weather changes. */
enum wkind { WK_NONE, WK_CLEAR, WK_FEW, WK_PARTLY, WK_CLOUDY, WK_SHOWER, WK_RAIN, WK_SNOWSHOWER, WK_SNOW, WK_SLEET, WK_BLIZZARD, WK_HAIL, WK_THUNDER,
             WK_FOG, WK_GLAZE, WK_COUNT };
static const char *const WK_NAMES[WK_COUNT] = { "none", "clear", "few", "partly", "cloudy", "shower", "rain", "snowshower", "snow", "sleet", "blizzard",
                                                "hail", "thunder", "fog", "glaze" };

struct wxset {
    float cloud;                        /* how much of the sky the clouds cover */
    float dark;                         /* how dark they are (rain clouds) */
    float rain, snow;                   /* how hard it rains / snows (sleet: both) */
    float hail;                         /* the snow falls as hard white pellets */
    float fog;
    float frost;                        /* ice flowers in the glass's corners (a hard frost) */
    float ground;                       /* snow on the land and on the window's ledge */
    float wind;                         /* the slant of the rain, the drift of the snow and of the clouds (m/s / 15) */
    float thunder;                      /* lightning now and then */
};

struct wxroom {
    bool on;                            /* any weather at all (off: the sky as before) */
    enum wkind kind;
    int strength;                       /* 1 light .. 3 heavy */
    float temp, wind_ms;
    struct wxset want, cur;
    float t;                            /* seconds (the room's clock): the fall, the drift */
    float flash;                        /* 0..1: the lightning's light now */
    uint32_t bolt;                      /* the flash's number (its bolt's shape) */
};

/* The sky behind the window, from the time of day: the sun and the moon in the sky, the colours, and which light falls on the floor. */
struct sky {
    float sun[3], moon[3];              /* directions towards them (unit; x to the right, y up, z out of the window) */
    float sun_el, moon_el;              /* elevations in degrees */
    float zen[3], hor[3];               /* the sky's colour at the zenith and at the horizon */
    float day, night;                   /* 0..1: how much of a day it is / how deep the night is */
    float land;                         /* 0..1: how much light the land gets (it is lit a little longer than the sky is blue) */
    float light_dir[3], light_col[3];   /* the light on the floor: direction towards its source (z > 0) and its colour, already scaled by its strength */
    float light_str;                    /* 0 = no light */
    float phase;                        /* seconds, for the twinkling of the stars */
    struct wxroom w;                    /* the weather */
};

struct room {
    struct sky sky;
    float minutes;                      /* the time of day shown, minutes since midnight */
    float clock_speed;                  /* simulated minutes per real second; 0 = the real clock */
    bool fixed;                         /* --time: the clock stands still */
    int rise, set;                      /* sunrise and sunset, minutes since midnight; 0 / 0 = the model's plain 06:00 and 18:00 */
    bool sun_auto;                      /* take today's from the place (smartsun), again when the day changes */
    int sun_day;                        /* the day (year * 400 + day of the year) `rise` / `set` are for */
    bool wx_auto;                       /* the weather from the weather program's now.txt (looked at every minute) */
    time_t wx_read;                     /* when it was looked at */
    struct rain s[NSURF];
    struct rain fr;                     /* the letters of the window's frame, bars and recess (finer) */
    bool ready;
    float t;                            /* seconds of the camera's drift */
    bool no_cat;                        /* --no-cat */
    bool no_turtle;                     /* --no-turtle */
    bool meow;                          /* --meow: Tom meows when he looks at the camera (a sound) */
    float glow_prev, meow_last;         /* the eyes' glow at the tick before, the time of the last meow */
    unsigned meows;                     /* how many meows so far (the seed of the next) */
    const uint8_t *catg[MCAT_GLYPHS];   /* the glyphs the cat's fur is made of */
    float lut[256][3];                  /* cell colour by brightness */
    const uint8_t *gptr[GLYPH_MAX_CP];  /* glyph rows by code point */
};

static void room_surface_size(int surf, int *cols, int *rows)
{
    float lu = surf < 2 ? ROOM_L : ROOM_W, lv = surf < 4 ? ROOM_H : (surf == 4 || surf == 5) ? ROOM_L : ROOM_H;
    *cols = (int)ceilf(lu / CELL_W);
    *rows = (int)ceilf(lv / CELL_H);
}

static void sky_update(struct sky *k, float minutes);
static float solar_minutes(float minutes, int rise, int set);
static void ridge_init(void);

/* Today's sunrise and sunset for the window (sun_auto): again when the day has changed; a day without a sunrise or sunset, an unknown place or a silly
 * answer leaves the model's plain 06:00 / 18:00. */
static void sun_refresh(struct room *rm)
{
    if (!rm->sun_auto)
        return;
    time_t now = time(NULL);
    struct tm tm;
    if (!localtime_r(&now, &tm))
        return;
    int day = (tm.tm_year + 1900) * 400 + tm.tm_yday;
    if (day == rm->sun_day)
        return;
    rm->sun_day = day;
    int r = 0, s = 0;
    if (sun_today(now, &r, &s) && r > 0 && s > r + 60 && s < 1440) {
        rm->rise = r;
        rm->set = s;
    } else {
        rm->rise = rm->set = 0;
    }
}

static inline float clamp01(float v);
static float mixf(float a, float b, float t);
static inline uint32_t hash3(int a, int b, int c);

/* What a kind of weather looks like (strength 1..3, the temperature and the wind as the service gave them). */
static void wx_set(struct wxroom *w, enum wkind kind, int strength, float temp, float wind)
{
    w->kind = kind;
    w->strength = strength < 1 ? 1 : strength > 3 ? 3 : strength;
    w->temp = temp;
    w->wind_ms = wind;
    w->on = kind != WK_NONE;
    struct wxset z = { 0 };
    float st = (float)w->strength;
    switch (kind) {
    case WK_NONE: case WK_CLEAR: z.cloud = kind == WK_CLEAR ? 0.04f : 0.0f; break;
    case WK_FEW: z.cloud = 0.28f; break;
    case WK_PARTLY: z.cloud = 0.55f; break;
    case WK_CLOUDY: z.cloud = 0.97f; z.dark = 0.25f; break;
    case WK_SHOWER: z.cloud = 0.75f; z.dark = 0.45f; z.rain = 0.25f + 0.15f * st; break;
    case WK_RAIN: z.cloud = 1.0f; z.dark = 0.5f; z.rain = 0.25f + 0.22f * st; break;
    case WK_SNOWSHOWER: z.cloud = 0.75f; z.dark = 0.3f; z.snow = 0.25f + 0.15f * st; break;
    case WK_SNOW: z.cloud = 1.0f; z.dark = 0.35f; z.snow = 0.25f + 0.22f * st; break;
    case WK_SLEET: z.cloud = 1.0f; z.dark = 0.45f; z.rain = 0.3f + 0.1f * st; z.snow = 0.2f + 0.1f * st; break;
    case WK_BLIZZARD: z.cloud = 1.0f; z.dark = 0.4f; z.snow = 1.0f; z.fog = 0.35f; break;
    case WK_HAIL: z.cloud = 0.9f; z.dark = 0.6f; z.snow = 0.45f; z.hail = 1.0f; break;
    case WK_THUNDER: z.cloud = 1.0f; z.dark = 0.7f; z.rain = 0.55f + 0.12f * st; z.thunder = 1.0f; break;
    case WK_FOG: z.cloud = 0.7f; z.dark = 0.1f; z.fog = 0.55f + 0.12f * st; break;
    case WK_GLAZE: z.cloud = 1.0f; z.dark = 0.35f; z.rain = 0.3f; z.frost = 0.45f; break;
    default: break;
    }
    if (z.snow > 0.0f && temp <= 1.5f)                                      /* snow that stays */
        z.ground = 1.0f;
    if (temp < -4.0f)                                                       /* a hard frost draws on the glass */
        z.frost = fmaxf(z.frost, clamp01((-temp - 4.0f) / 12.0f) * 0.9f + 0.1f);
    float wn = isnan(wind) ? 0.0f : wind;
    z.wind = clamp01(wn / 15.0f) + (kind == WK_BLIZZARD ? 0.4f : 0.0f);
    w->want = z;
}

/* --weather ICON[,STRENGTH[,TEMP[,WIND]]]: false when ICON is not one of the names. */
static bool wx_parse(struct wxroom *w, const char *spec)
{
    char name[24];
    int st = 1;
    float temp = 5.0f, wind = 3.0f;
    size_t n = strcspn(spec, ",");
    if (n == 0 || n >= sizeof(name))
        return false;
    memcpy(name, spec, n);
    name[n] = 0;
    if (spec[n])
        sscanf(spec + n + 1, "%d,%f,%f", &st, &temp, &wind);
    for (int k = 0; k < WK_COUNT; k++)
        if (!strcmp(name, WK_NAMES[k])) {
            wx_set(w, (enum wkind)k, st, temp, wind);
            w->cur = w->want;
            return true;
        }
    return false;
}

/* The weather program's summary of the weather now (mellagui-weather and its card write it): used when it is less than three hours old. */
static void wx_read_now(struct room *rm)
{
    time_t now = time(NULL);
    if (!rm->wx_auto || (rm->wx_read && now - rm->wx_read < 60 && now >= rm->wx_read))
        return;
    rm->wx_read = now;
    char path[4096];
    const char *x = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(path, sizeof(path), "%s/mellagui/weather/now.txt", x);
    else
        snprintf(path, sizeof(path), "%s/.cache/mellagui/weather/now.txt", home ? home : "/tmp");
    FILE *f = fopen(path, "r");
    enum wkind kind = WK_NONE;
    int strength = 1;
    float temp = NAN, wind = NAN;
    long long when = 0;
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\n")] = 0;
            if (!strncmp(line, "icon=", 5)) {
                for (int k = 0; k < WK_COUNT; k++)
                    if (!strcmp(line + 5, WK_NAMES[k]))
                        kind = (enum wkind)k;
            } else if (!strncmp(line, "strength=", 9)) {
                strength = atoi(line + 9);
            } else if (!strncmp(line, "temp=", 5)) {
                temp = strtof(line + 5, NULL);
            } else if (!strncmp(line, "wind=", 5)) {
                wind = strtof(line + 5, NULL);
            } else if (!strncmp(line, "time=", 5)) {
                when = atoll(line + 5);
            }
        }
        fclose(f);
    }
    if (!when || llabs((long long)now - when) > 3 * 3600)                   /* an old summary says nothing about now */
        kind = WK_NONE;
    bool first = !rm->sky.w.on && rm->sky.w.cur.cloud == 0.0f;
    wx_set(&rm->sky.w, kind, strength, isnan(temp) ? 5.0f : temp, wind);
    if (first)
        rm->sky.w.cur = rm->sky.w.want;
}

/* One tick of the weather: towards what it should be, the lightning, and the sky's colours and the light on the floor under the clouds. */
static void wx_step(struct sky *k, float t, float dt)
{
    struct wxroom *w = &k->w;
    w->t = t;
    float a = clamp01(dt / 4.0f);
    float *c = &w->cur.cloud, *g = &w->want.cloud;
    for (size_t i = 0; i < sizeof(struct wxset) / sizeof(float); i++)
        c[i] += (g[i] - c[i]) * a;
    w->flash = 0.0f;
    if (w->cur.thunder > 0.05f) {                                           /* a flash every 9 s slot, three in four slots: two pulses */
        int slot = (int)floorf(t / 9.0f);
        uint32_t h = hash3(slot, 77, 31);
        if ((h & 3u) != 0u) {
            float start = (float)slot * 9.0f + 1.0f + (float)((h >> 4) & 1023) / 1023.0f * 6.0f, d = t - start;
            float e = 0.0f;
            if (d >= 0.0f)
                e += expf(-d / 0.07f);
            if (d >= 0.18f)
                e += 0.7f * expf(-(d - 0.18f) / 0.06f);
            w->flash = clamp01(e) * w->cur.thunder;
            w->bolt = h;
        }
    }
    if (!w->on && w->cur.cloud < 0.001f)
        return;
    const struct wxset *s = &w->cur;
    float grey = clamp01((s->cloud - 0.45f) * 1.6f + s->fog * 0.5f), dim = 1.0f - 0.45f * s->dark * s->cloud;   /* (blue between scattered clouds) */
    for (int q = 0; q < 2; q++) {                                           /* the sky goes grey under the clouds */
        float *col = q == 0 ? k->zen : k->hor;
        float lum = 0.3f * col[0] + 0.59f * col[1] + 0.11f * col[2];
        float gc[3] = { lum * 0.96f, lum * 0.99f, lum * 1.04f + 4.0f };
        for (int i = 0; i < 3; i++)
            col[i] = mixf(col[i], gc[i], grey) * dim;
    }
    float shade = 1.0f - 0.85f * clamp01(s->cloud * 1.1f - 0.1f);           /* the sun's patch on the floor fades behind them */
    k->light_str *= shade;
    for (int i = 0; i < 3; i++)
        k->light_col[i] *= shade;
    k->land *= 1.0f - 0.25f * s->cloud - 0.35f * s->cloud * s->dark;
}

static bool room_init(struct room *rm, uint64_t seed, int speed_pct, int density)
{
    for (int i = 0; i < NSURF; i++) {
        struct rain *r = &rm->s[i];
        memset(r, 0, sizeof(*r));
        r->rng = seed * 6364136223846793005ull + (uint64_t)(i + 1) * 1442695040888963407ull + 1;
        r->speed_pct = speed_pct;
        r->density = density;
        make_set(r);
        int cols, rows;
        room_surface_size(i, &cols, &rows);
        if (!rain_resize(r, cols, rows))
            return false;
        rain_warm_up(r);
    }
    {                                                                   /* the finer letters of the window's frame */
        struct rain *f = &rm->fr;
        memset(f, 0, sizeof(*f));
        f->rng = seed * 6364136223846793005ull + 99991ull;
        f->speed_pct = speed_pct;
        f->density = density;
        make_set(f);
        if (!rain_resize(f, (int)ceilf((OUT_X1 - OUT_X0) / FCW) + 2, (int)ceilf((OUT_Y1 - OUT_Y0) / FCH) + 2))
            return false;
        rain_warm_up(f);
    }
    for (int b = 0; b < 256; b++) {
        uint32_t c = cell_color(b);
        float gain = b >= 250 ? 1.0f : 2.0f;                              /* the room is lit by its own letters: brighter than the flat rain */
        rm->lut[b][0] = fminf((float)((c >> 16) & 255) * gain, 255.0f);
        rm->lut[b][1] = fminf((float)((c >> 8) & 255) * gain, 255.0f);
        rm->lut[b][2] = fminf((float)(c & 255) * gain, 255.0f);
    }
    for (int i = 0; i < rm->s[0].nset; i++)
        if (rm->s[0].set[i] < GLYPH_MAX_CP)
            rm->gptr[rm->s[0].set[i]] = lm_font_glyph(rm->s[0].set[i]);
    if (!rm->fixed) {
        time_t now = time(NULL);
        struct tm tm;
        if (localtime_r(&now, &tm))
            rm->minutes = (float)tm.tm_hour * 60.0f + (float)tm.tm_min + (float)tm.tm_sec / 60.0f;
    }
    for (int i = 0; i < MCAT_GLYPHS; i++)                               /* the fur's alphabet: a spread over the rain's own set */
        rm->catg[i] = lm_font_glyph(rm->s[0].set[(i * 7) % rm->s[0].nset]);
    ridge_init();
    sun_refresh(rm);
    sky_update(&rm->sky, solar_minutes(rm->minutes, rm->rise, rm->set));
    wx_read_now(rm);
    wx_step(&rm->sky, rm->t, 0.0f);
    rm->ready = true;
    return true;
}

static void room_free(struct room *rm)
{
    for (int i = 0; i < NSURF; i++) {
        free(rm->s[i].glyph);
        free(rm->s[i].bright);
        free(rm->s[i].col);
    }
    free(rm->fr.glyph);
    free(rm->fr.bright);
    free(rm->fr.col);
}

struct cam;
static struct cam cam_at(float t);

/* Does Tom meow now? Every time his eyes begin to glow, i.e. the moment his head turns to the camera. Only a guard of 1.5 s keeps two meows from
 * overlapping when the glow wavers around its threshold. Deterministic from the time (and the count of meows). */
static bool meow_due(struct room *rm)
{
    if (!rm->meow || rm->no_cat)
        return false;
    struct cam c = cam_at(rm->t);
    float co[3] = { c.ox, c.oy, c.oz }, ld[3] = { 0.0f, 0.7f, 0.7f }, lc[3] = { 255.0f, 230.0f, 180.0f };
    struct mcat ct;
    mcat_pose(&ct, rm->t, co, rm->catg, MCAT_GLYPHS, ld, lc, 0.0f);
    bool rising = ct.glow > 0.6f && rm->glow_prev <= 0.6f;
    rm->glow_prev = ct.glow;
    if (!rising || rm->t - rm->meow_last < 1.5f)
        return false;
    rm->meow_last = rm->t;
    return true;
}

static void room_step(struct room *rm)
{
    for (int i = 0; i < NSURF; i++)
        rain_step(&rm->s[i]);
    rain_step(&rm->fr);
    for (size_t i = 0; i < (size_t)rm->fr.cols * (size_t)rm->fr.rows; i++)      /* the letters of the frame keep changing, as the others do while they fade */
        if (rnd_range(&rm->fr, 100) < 4)
            rm->fr.glyph[i] = (uint16_t)pick_glyph(&rm->fr);
    rm->t += (float)TICK_MS / 1000.0f;
    if (meow_due(rm))
        lm_meow_play(0x5eed0000u + rm->meows++ * 7919u + (uint32_t)rm->t);
    if (rm->fixed) {
        /* a fixed time stands still */
    } else if (rm->clock_speed > 0.0f) {
        rm->minutes = fmodf(rm->minutes + rm->clock_speed * (float)TICK_MS / 1000.0f, 1440.0f);
    } else {
        time_t now = time(NULL);
        struct tm tm;
        if (localtime_r(&now, &tm))
            rm->minutes = (float)tm.tm_hour * 60.0f + (float)tm.tm_min + (float)tm.tm_sec / 60.0f;
    }
    sun_refresh(rm);
    sky_update(&rm->sky, solar_minutes(rm->minutes, rm->rise, rm->set));
    rm->sky.phase = rm->t;
    wx_read_now(rm);
    wx_step(&rm->sky, rm->t, (float)TICK_MS / 1000.0f);
}

#define CAM_DIST_MID 7.5f               /* the camera is 5 .. 10 m from the window: this is the middle ... */
#define CAM_DIST_AMP 2.5f               /* ... and how far it goes either way */
#define CAM_PERIOD 150.0f               /* seconds for one trip back and forth */

/* The camera: a slow drift in the room and a slow turn of the head, so the walls move and the window slides over. */
static struct cam cam_at(float t)
{
    struct cam c;
    c.ox = 1.20f * sinf(t * 0.11f) + 0.35f * sinf(t * 0.29f + 1.0f);
    c.oy = 1.55f + 0.05f * sinf(t * 0.63f);
    c.oz = ROOM_D - (CAM_DIST_MID - CAM_DIST_AMP * cosf(t * (6.2831853f / CAM_PERIOD)));       /* 5 m from the window at the start (--at 0), up to 10 m back and again */
    float yaw = 0.30f * sinf(t * 0.09f) + 0.05f * sinf(t * 0.37f) + 0.24f * sinf(t * 0.031f), pitch = 0.05f * sinf(t * 0.13f + 2.0f) - 0.13f;       /* now and then it turns further (the slow term) */
    float sy = sinf(yaw), cy = cosf(yaw), sp = sinf(pitch), cp = cosf(pitch);
    c.fx = sy * cp; c.fy = sp; c.fz = cy * cp;
    c.rx = cy; c.ry = 0.0f; c.rz = -sy;
    c.ux = -sy * sp; c.uy = cp; c.uz = -cy * sp;
    return c;
}

/* Which surface a ray from the camera meets first and how far along it (t in units of the direction's length). */
static inline int room_hit(const struct cam *c, float dx, float dy, float dz, float *t_out)
{
    float tx = 1e9f, ty = 1e9f, tz = 1e9f;
    int sx = 0, sz = 3, sy = 4;
    if (dx > 1e-6f) { tx = (ROOM_W / 2 - c->ox) / dx; sx = 1; }
    else if (dx < -1e-6f) { tx = (-ROOM_W / 2 - c->ox) / dx; sx = 0; }
    if (dy > 1e-6f) { ty = (ROOM_H - c->oy) / dy; sy = 5; }
    else if (dy < -1e-6f) { ty = -c->oy / dy; sy = 4; }
    if (dz > 1e-6f) { tz = (ROOM_D - c->oz) / dz; sz = 3; }
    else if (dz < -1e-6f) { tz = (ROOM_Z0 - c->oz) / dz; sz = 2; }
    if (tx <= ty && tx <= tz) { *t_out = tx; return sx; }
    if (ty <= tz) { *t_out = ty; return sy; }
    *t_out = tz;
    return sz;
}

static inline float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

struct rjob {
    const struct room *rm;
    const struct cam *cam;
    const struct mcat *cat;             /* NULL = no cat */
    const struct mturtle *turtle;       /* NULL = no turtle */
    int cx0, cx1, cy0, cy1;             /* the part of the picture the cat (and its glow) can be in ... */
    int tx0, tx1, ty0, ty1;             /* ... and the turtle (with its bubbles) */
    const uint8_t *cmask;               /* ... and which 8 x 8 pixel tiles of it (the spheres of its parts, projected: bit 0 the cat, bit 1 the turtle), `ctw` tiles a row */
    int ctw;
    uint32_t *dst;
    int w, h, stride, y0, y1, ystep;    /* the rows y0, y0 + ystep, ... below y1: the threads take every n-th row, so that a busy part of the picture is shared */
    float f;                            /* focal length in pixels */
};

/* One letter's pixel: cell (ci, cj) of surface `r`, (fu, fv) inside the cell, brightness at least `bfloor`, `foot` = metres a pixel covers, k = light. */
static inline void letters_px(const struct room *rm, const struct rain *r, int ci, int cj, float fu, float fv, int bfloor, float foot, float gp, float k, float rgb[3])
{
    size_t ix = (size_t)cj * (size_t)r->cols + (size_t)ci;
    int b = r->bright[ix];
    if (b < bfloor)
        b = bfloor;
    rgb[0] = 0.0f; rgb[1] = 7.0f; rgb[2] = 3.0f;                            /* the bare wall: a very dark green */
    if (b > 6) {
        int gx = (int)(fu * 9.0f), gy = (int)(fv * 16.0f);
        const uint8_t *g = r->glyph[ix] < GLYPH_MAX_CP ? rm->gptr[r->glyph[ix]] : NULL;
        float bit = (g && gx < 8 && gy < 16 && ((g[gy] >> gx) & 1)) ? 1.0f : 0.0f;
        float mix = clamp01((foot / gp - 0.9f) * 0.6f) * 0.6f;              /* far / grazing: part of it stays the letter's own shape, so it still reads as text */
        float cov = bit * (1.0f - mix) + 0.3f * mix;
        cov = cov * 0.92f + 0.08f;                                          /* the cell glows a little around its letter */
        for (int q = 0; q < 3; q++)
            rgb[q] += rm->lut[b][q] * cov;
    }
    rgb[0] *= k; rgb[1] *= k; rgb[2] *= k;
}

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* ---- the sky ---------------------------------------------------------------------------------------------------------- */

static float mixf(float a, float b, float t) { return a + (b - a) * t; }

static float smooth(float a, float b, float v)
{
    float t = clamp01((v - a) / (b - a));
    return t * t * (3.0f - 2.0f * t);
}

/* A direction towards a body that crosses the sky between 06:00 and 18:00 of its own day (`phase` hours since it rose; outside 0..12 it is below the horizon):
 * from the left to the right of the window, as high as `max_el` degrees. */
static void body_dir(float phase, float max_el, float dir[3], float *el_deg, float *az_rad)
{
    float t = phase / 12.0f, el = max_el * sinf(3.14159265f * t);
    float az = (-40.0f + 80.0f * clamp01(t)) * 3.14159265f / 180.0f, e = el * 3.14159265f / 180.0f;
    dir[0] = sinf(az) * cosf(e);
    dir[1] = sinf(e);
    dir[2] = cosf(az) * cosf(e);
    *el_deg = el;
    *az_rad = az;
}

/* The sky colours by the sun's elevation: night, dusk, sunset, golden hour, day. */
static void sky_colors(float el, float zen[3], float hor[3])
{
    static const float E[5] = { -8.0f, -3.0f, 0.0f, 3.0f, 10.0f };
    static const float Z[5][3] = { { 3, 5, 14 }, { 22, 30, 70 }, { 70, 90, 160 }, { 80, 130, 210 }, { 72, 135, 228 } };
    static const float H[5][3] = { { 6, 10, 22 }, { 120, 70, 90 }, { 255, 150, 80 }, { 240, 185, 140 }, { 160, 205, 245 } };
    int i = 0;
    while (i < 3 && el > E[i + 1])
        i++;
    float t = clamp01((el - E[i]) / (E[i + 1] - E[i]));
    for (int q = 0; q < 3; q++) {
        zen[q] = mixf(Z[i][q], Z[i + 1][q], t);
        hor[q] = mixf(H[i][q], H[i + 1][q], t);
    }
}

/* The sky model has its sun up from 06:00 to 18:00. A real day is shorter or longer: this maps the time of day so that the sunrise lands on 06:00 and the
 * sunset on 18:00 (the day and the night each stretched evenly), and the moon, which rises at 18:00 of the model, rises at the real sunset. With no
 * sunrise (0 / 0) it is the identity. */
static float solar_minutes(float minutes, int rise, int set)
{
    if (set <= rise)
        return minutes;
    float r = (float)rise, s = (float)set, h;
    if (minutes >= r && minutes < s) {
        h = 6.0f + 12.0f * (minutes - r) / (s - r);
    } else {
        float night = 1440.0f - (s - r), since = fmodf(minutes - s + 1440.0f, 1440.0f);
        h = 18.0f + 12.0f * since / night;
        if (h >= 24.0f)
            h -= 24.0f;
    }
    return h * 60.0f;
}

static void sky_update(struct sky *k, float minutes)
{
    float h = minutes / 60.0f;
    float saz, maz;
    body_dir(h - 6.0f, 11.0f, k->sun, &k->sun_el, &saz);
    float mh = h - 18.0f;
    if (mh < 0.0f)
        mh += 24.0f;
    if (mh > 24.0f)
        mh -= 24.0f;
    body_dir(mh, 10.0f, k->moon, &k->moon_el, &maz);
    if (k->sun_el < 0.0f && h > 6.0f && h < 18.0f)
        k->sun_el = 0.0f;
    sky_colors(k->sun_el, k->zen, k->hor);
    k->day = smooth(-3.0f, 6.0f, k->sun_el);
    k->night = smooth(-2.0f, -8.0f, k->sun_el);
    k->land = smooth(-4.0f, 3.0f, k->sun_el);
    /* the light on the floor: the sun while it is up, else the moon */
    float sunl = smooth(0.5f, 4.5f, k->sun_el), moonl = 0.3f * smooth(1.0f, 6.0f, k->moon_el) * k->night;
    /* (the light comes from a higher point of the sky than the body shows at: the patch has to land where the camera can see it) */
    float az = sunl >= moonl ? saz : maz, el = sunl >= moonl ? k->sun_el : k->moon_el;
    float lel = (sunl >= moonl ? 38.0f + 0.9f * el : 42.0f + 0.7f * el) * 3.14159265f / 180.0f;
    k->light_str = sunl >= moonl ? sunl : moonl;
    k->light_dir[0] = sinf(az) * cosf(lel);
    k->light_dir[1] = sinf(lel);
    k->light_dir[2] = cosf(az) * cosf(lel);
    if (sunl >= moonl) {
        float w = clamp01(k->sun_el / 12.0f);                            /* low sun: orange; high sun: pale yellow */
        k->light_col[0] = 255.0f;
        k->light_col[1] = mixf(140.0f, 228.0f, w);
        k->light_col[2] = mixf(60.0f, 150.0f, w);
    } else {
        k->light_col[0] = 150.0f; k->light_col[1] = 180.0f; k->light_col[2] = 255.0f;
    }
    if (k->light_dir[1] < 0.05f || k->light_dir[2] < 0.05f)
        k->light_str = 0.0f;
}

/* How much of the light (direction b towards its source) reaches the floor at (x, z): the window's opening carried along the light, tested at the frame's and
 * the glass's plane, with the shadows of the bars at their depth and soft edges. */
static float sun_light(float x, float z, const float b[3])
{
    float cx = (OPEN_X0 + OPEN_X1) * 0.5f, cy = (OPEN_Y0 + OPEN_Y1) * 0.5f, f = 1.0f;
    static const float planes[3] = { ZG, ZF, ZB0 + (ZB1 - ZB0) * 0.5f };
    if (b[2] < 0.05f || b[1] < 0.03f)
        return 0.0f;
    for (int i = 0; i < 3; i++) {
        float sdist = (planes[i] - z) / b[2];
        if (sdist < 0.0f)
            return 0.0f;                                                  /* the point is behind that plane: not lit through it */
        float qx = x + sdist * b[0], qy = sdist * b[1];
        if (i < 2) {                                                      /* through the frame's opening and the glass's */
            float m = fminf(fminf(qx - OPEN_X0, OPEN_X1 - qx), fminf(qy - OPEN_Y0, OPEN_Y1 - qy));
            f *= clamp01(m / 0.07f);
        } else {                                                          /* the bars throw shadows */
            float m = fminf(fabsf(qx - cx) - BAR_HALF_W, fabsf(qy - cy) - BAR_HALF_H);
            f *= clamp01(m / 0.05f);
        }
        if (f <= 0.0f)
            return 0.0f;
    }
    return f;
}

static inline uint32_t hash3(int a, int b, int c)
{
    uint32_t h = (uint32_t)a * 73856093u ^ (uint32_t)b * 19349663u ^ (uint32_t)c * 83492791u;
    h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
    return h;
}

/* Smooth value noise in two dimensions, 0..1. */
static inline float vnoise2(float x, float y, int seed)
{
    float fx = floorf(x), fy = floorf(y), tx = x - fx, ty = y - fy;
    int ix = (int)fx, iy = (int)fy;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    float a = (float)(hash3(ix, iy, seed) & 0xffffu), b = (float)(hash3(ix + 1, iy, seed) & 0xffffu);
    float c = (float)(hash3(ix, iy + 1, seed) & 0xffffu), d = (float)(hash3(ix + 1, iy + 1, seed) & 0xffffu);
    return (a + (b - a) * tx + (c - a + (a - b - c + d) * tx) * ty) * (1.0f / 65535.0f);
}

/* ---- the weather in the sky and on the land ---------------------------------------------------------------------------------------------------- */

/* How much of the direction (hx, hy, hz) the clouds hide (0..1), and how thick they are there (for their shading). */
static float cloud_cover(const struct wxroom *w, float hx, float hy, float hz, float *thick)
{
    const struct wxset *s = &w->cur;
    *thick = 0.0f;
    if (s->cloud < 0.01f || hy < -0.03f)
        return 0.0f;
    float p = 1.0f / (hy + 0.07f);                                          /* a layer of clouds above: far ones crowd towards the horizon */
    float drift = w->t * (0.004f + 0.02f * s->wind);
    float u = hx * p * 2.4f + drift, v = hz * p * 0.8f + drift * 0.3f;
    float n = 0.55f * vnoise2(u, v, 101) + 0.3f * vnoise2(u * 2.3f + 5.1f, v * 2.1f, 102) + 0.15f * vnoise2(u * 5.2f, v * 4.7f + 2.0f, 103);
    float thr = 0.84f - s->cloud * 0.62f;                                   /* (the noise gathers round 0.5: few = puffs, partly = about half) */
    float cov = clamp01((n - thr) / 0.12f);
    cov = fmaxf(cov, clamp01((s->cloud - 0.8f) / 0.15f));                  /* overcast: no gaps */
    *thick = clamp01((n - thr) / 0.5f);
    return cov;
}

/* The lightning's bolt: how much of the direction it covers (a jagged line from the clouds to the hills, its shape from the flash's number). */
static float bolt_at(const struct wxroom *w, float hx, float hy, float hz)
{
    if (w->flash < 0.35f || hz < 0.2f)
        return 0.0f;
    float u = hx / hz, v = hy / hz;
    if (v < -0.01f || v > 0.32f)
        return 0.0f;
    float u0 = -0.14f + 0.28f * (float)((w->bolt >> 12) & 255) / 255.0f;     /* (in the window's reach from the camera) */
    float pos = (0.32f - v) / 0.032f;                                       /* ten pieces from the top down */
    int k = (int)pos;
    float f = pos - (float)k;
    float a = k == 0 ? 0.0f : ((float)(hash3((int)w->bolt, k, 5) & 255) / 255.0f - 0.5f) * 0.05f;
    float b = ((float)(hash3((int)w->bolt, k + 1, 5) & 255) / 255.0f - 0.5f) * 0.05f;
    float x = u0 + a + (b - a) * f + (float)k * 0.004f;
    float d = fabsf(u - x);
    return clamp01(1.0f - d / 0.0025f) + 0.35f * clamp01(1.0f - d / 0.02f);
}

/* The weather over the land: snow on it, fog over it (`deep` = how far away it is, 0 near .. 1 the hills). */
static void land_weather(const struct sky *k, float deep, float rgb[3])
{
    const struct wxset *s = &k->w.cur;
    if (s->ground > 0.01f && !(rgb[0] > 150.0f && rgb[0] > rgb[2] + 60.0f && k->night > 0.3f)) {      /* (the lights of the night stay) */
        float lum = 0.3f * rgb[0] + 0.59f * rgb[1] + 0.11f * rgb[2];
        float lit = 0.25f + 0.75f * k->land;
        float snow[3] = { 214.0f * lit + 0.25f * lum, 222.0f * lit + 0.25f * lum, 236.0f * lit + 0.3f * lum + 6.0f };
        for (int q = 0; q < 3; q++)
            rgb[q] = mixf(rgb[q], snow[q], s->ground * 0.82f);
    }
    if (s->fog > 0.01f) {
        float f = clamp01(s->fog * (0.45f + 0.75f * deep));
        for (int q = 0; q < 3; q++)
            rgb[q] = mixf(rgb[q], k->hor[q] * 1.05f + 6.0f, f);
    }
}

/* ---- the land behind the window: three rows of hills, a meadow with fields and a path, village lights at night ---------------------------------- */

static inline float noise1(float x, float p)
{
    return 0.5f + 0.5f * (0.5f * sinf(x * 1.7f + p) + 0.3f * sinf(x * 4.3f + p * 2.1f) + 0.2f * sinf(x * 9.1f + p * 0.7f));
}

/* The three ridges' heights by the sideways position u (-4..4), made once: three rows of sines per pixel were the most expensive part of the picture. */
#define RIDGE_N 4096
#define RIDGE_U 4.0f
static float ridge_tab[3][RIDGE_N + 1];
static bool ridge_ready;

static void ridge_init(void)
{
    if (ridge_ready)
        return;
    for (int i = 0; i <= RIDGE_N; i++) {
        float u = -RIDGE_U + 2.0f * RIDGE_U * (float)i / (float)RIDGE_N;
        ridge_tab[0][i] = 0.012f + 0.030f * noise1(u * 2.0f, 1.3f);
        ridge_tab[1][i] = -0.018f + 0.034f * noise1(u * 3.1f, 4.1f);
        ridge_tab[2][i] = -0.080f + 0.038f * noise1(u * 4.3f, 7.7f);
    }
    ridge_ready = true;
}

static inline float ridge_at(int which, float u)
{
    float t = (clamp01((u + RIDGE_U) / (2.0f * RIDGE_U))) * (float)RIDGE_N;
    int i = (int)t;
    if (i >= RIDGE_N)
        return ridge_tab[which][RIDGE_N];
    float f = t - (float)i;
    return ridge_tab[which][i] + (ridge_tab[which][i + 1] - ridge_tab[which][i]) * f;
}

/* Blends the colour `c` (scaled by the light of the hour) over rgb with coverage `cov`. */
static inline void land_mix(float rgb[3], const float c[3], float cov)
{
    for (int q = 0; q < 3; q++)
        rgb[q] = mixf(rgb[q], c[q], cov);
}

/* Lights a colour like the day does: full sun by day (warm when low), the dim blue of the night otherwise, a little of the sky's horizon colour as haze. */
static void land_light(const struct sky *k, const float base[3], float haze, float out[3])
{
    float w = clamp01(k->sun_el / 12.0f);
    float tint[3] = { 1.0f, mixf(0.66f, 1.0f, w), mixf(0.48f, 0.96f, w) };
    for (int q = 0; q < 3; q++) {
        float nightc = base[q] * (q == 2 ? 0.20f : q == 1 ? 0.13f : 0.09f) + (q == 2 ? 10.0f : 3.0f);     /* dark blue-green */
        float dayc = base[q] * tint[q];
        float c = mixf(nightc, dayc, k->land);
        out[q] = mixf(c, k->hor[q] * mixf(0.35f, 0.85f, k->land), haze);
    }
}

/* The three layers of the land, one function each. `cov` = how much of the pixel the layer covers. */
static void layer_far(const struct sky *k, float cov, float rgb[3])
{
    float c[3], base[3] = { 78.0f, 108.0f, 140.0f };                        /* blue with haze */
    land_light(k, base, 0.55f, c);
    land_mix(rgb, c, cov);
}

static void layer_mid(const struct sky *k, float u, float hy, float rmid, float cov, float rgb[3])
{
    float c[3];
    float edge = clamp01(1.0f - (rmid - hy) / 0.012f);                      /* the top of the hill catches the light */
    float base[3] = { 58.0f + 22.0f * edge, 98.0f + 24.0f * edge, 80.0f + 8.0f * edge };
    land_light(k, base, 0.28f, c);
    land_mix(rgb, c, cov);
    if (k->night > 0.3f && hy < rmid - 0.002f) {                            /* the lights of a village */
        uint32_t h = hash3((int)floorf(u * 520.0f), (int)floorf(hy * 700.0f), 5);
        if ((h & 0xffu) < 5u) {
            float tw = 0.7f + 0.3f * sinf(k->phase * 2.0f + (float)(h >> 8));
            static const float lamp[3] = { 255.0f, 205.0f, 120.0f };
            land_mix(rgb, lamp, clamp01(k->night * tw));
        }
    }
}

static void layer_near(const struct sky *k, float hx, float hy, float hz, float cov, float rgb[3])
{
    float c[3], base[3];                                                    /* a meadow of fields in perspective with a winding path */
    float ey = fminf(hy, -0.004f);                                          /* (a view from a height of 40 m: the ground at 40 / -hy metres) */
    float inv = 40.0f / -ey, gx = hx * inv, gz = hz * inv, dist = inv;
    uint32_t h = hash3((int)floorf(gx * (1.0f / 70.0f)), (int)floorf(gz * (1.0f / 70.0f)), 11);
    static const float fields[4][3] = { { 66, 116, 56 }, { 92, 132, 60 }, { 126, 142, 66 }, { 52, 98, 62 } };
    const float *f = fields[h & 3];
    float stripe = 0.88f + 0.12f * sinf((h & 4u ? gx : gz) * 0.55f);       /* furrows, one way or the other */
    base[0] = f[0] * stripe; base[1] = f[1] * stripe; base[2] = f[2] * stripe;
    float pathd = fabsf(gx - 55.0f * sinf(gz * (1.0f / 160.0f)) - 20.0f);  /* the path */
    if (pathd < 6.0f + dist * 0.002f) {
        base[0] = 150.0f; base[1] = 126.0f; base[2] = 92.0f;
    }
    land_light(k, base, clamp01(dist * (1.0f / 2600.0f)) * 0.45f, c);
    land_mix(rgb, c, cov);
    if (k->night > 0.3f && dist > 200.0f) {                                 /* a few windows in the dark */
        uint32_t hl = hash3((int)floorf(gx * (1.0f / 9.0f)), (int)floorf(gz * (1.0f / 9.0f)), 23);
        if ((hl & 0xffu) < 3u) {
            static const float lamp[3] = { 255.0f, 205.0f, 120.0f };
            land_mix(rgb, lamp, clamp01(k->night * 0.9f));
        }
    }
}

/* Draws the land over `rgb` for the direction (hx, hy, hz): from the far hills to the near meadow (a layer that covers a pixel completely hides the ones behind). */
static void land_px(const struct sky *k, float hx, float hy, float hz, float rgb[3])
{
    float u = hx / fmaxf(hz, 0.3f);                                         /* the sideways position along the view */
    const float w = 0.0016f;                                                /* the soft edge of a ridge */
    float rfar = ridge_at(0, u), rmid = ridge_at(1, u), rnear = ridge_at(2, u);
    float cn = clamp01((rnear - hy) / w + 0.5f), cm = clamp01((rmid - hy) / w + 0.5f), cf = clamp01((rfar - hy) / w + 0.5f);
    if (cn >= 1.0f) {                                                       /* the meadow only: the common case */
        layer_near(k, hx, hy, hz, 1.0f, rgb);
        return;
    }
    if (cm >= 1.0f) {
        layer_mid(k, u, hy, rmid, 1.0f, rgb);
    } else {
        if (cf > 0.0f)
            layer_far(k, cf, rgb);
        if (cm > 0.0f)
            layer_mid(k, u, hy, rmid, cm, rgb);
    }
    if (cn > 0.0f)
        layer_near(k, hx, hy, hz, cn, rgb);
}

/* The sky seen along the unit direction (hx, hy, hz): the sky's gradient, the sun, the moon and stars at night, the ground below the horizon. */
static void sky_px(const struct sky *k, float hx, float hy, float hz, float rgb[3])
{
    if (hy < 0.0f) {                                                        /* below the horizon: only land */
        for (int q = 0; q < 3; q++)
            rgb[q] = k->hor[q];
        land_px(k, hx, hy, hz, rgb);
        if (k->w.on) {
            land_weather(k, clamp01(1.0f + hy / 0.12f), rgb);
            if (k->w.flash > 0.0f)
                for (int q = 0; q < 3; q++)
                    rgb[q] += k->w.flash * (q == 2 ? 60.0f : 45.0f);
        }
        return;
    }
    float t = powf(clamp01(hy / 0.65f), 0.7f);
    for (int q = 0; q < 3; q++)
        rgb[q] = mixf(k->hor[q], k->zen[q], t);
    if (k->night > 0.02f) {                                                 /* a starry sky: the Milky Way, faint stars, bright stars that twinkle */
        float side = hx * 0.45f - hy * 0.35f + hz * 0.82f;                   /* the band's distance (in the sky's units) from its middle plane */
        if (side * side < 0.2f) {
            float band = expf(-(side * side) / 0.03f);
            uint32_t mh = hash3((int)floorf(hx * 14.0f), (int)floorf(hy * 14.0f), (int)floorf(hz * 14.0f));
            float mott = 0.55f + 0.45f * (float)(mh & 255) / 255.0f;          /* cloudy, not smooth */
            float glow = band * mott * 0.16f * k->night * clamp01(hy / 0.12f);
            static const float milk[3] = { 150.0f, 165.0f, 215.0f };
            for (int q = 0; q < 3; q++)
                rgb[q] = mixf(rgb[q], milk[q], glow);
        }
        for (int layer = 0; layer < 2; layer++) {
            const float K = layer == 0 ? 90.0f : 230.0f;
            int ix = (int)floorf(hx * K), iy = (int)floorf(hy * K), iz = (int)floorf(hz * K);
            uint32_t h = hash3(ix + layer * 977, iy, iz);
            if ((h & 0x3ffu) < (layer == 0 ? 60u : 90u)) {
                float cxs = ((float)((h >> 10) & 255) + 0.5f) / 256.0f, cys = ((float)((h >> 18) & 255) + 0.5f) / 256.0f;
                float dx = hx * K - (float)ix - cxs, dy = hy * K - (float)iy - cys;
                float r2 = (dx * dx + dy * dy) * (1.0f / (K * K));
                float rad = layer == 0 ? 0.0013f + 0.0006f * (float)((h >> 26) & 3) : 0.0007f;
                if (r2 < rad * rad) {
                    float tw = 0.78f + 0.22f * sinf(k->phase * (1.0f + (float)((h >> 5) & 3)) + (float)((h >> 8) & 63));
                    float b = k->night * (layer == 0 ? 0.55f + 0.45f * (float)((h >> 8) & 255) / 255.0f : 0.4f) * tw * clamp01(hy / 0.08f);
                    float tint = (float)((h >> 12) & 3);                         /* a few are bluish or warm */
                    float col[3] = { tint == 0.0f ? 255.0f : 235.0f, 244.0f, tint == 1.0f ? 255.0f : 225.0f };
                    for (int q = 0; q < 3; q++)
                        rgb[q] = mixf(rgb[q], col[q], clamp01(b));
                }
            }
        }
    }
    float cs = hx * k->sun[0] + hy * k->sun[1] + hz * k->sun[2];            /* the sun: a disc and a glow */
    if (cs > 0.76f && k->sun_el > -3.0f) {
        float ang = acosf(fminf(cs, 1.0f)), vis = smooth(-3.0f, 1.0f, k->sun_el);
        float glow = clamp01(1.0f - ang / 0.7f);
        glow = glow * glow * 0.8f * vis;
        float core = clamp01((0.085f - ang) / 0.012f) * vis;
        float w = clamp01(k->sun_el / 12.0f);
        float warm[3] = { 255.0f, mixf(150.0f, 238.0f, w), mixf(70.0f, 175.0f, w) }, white[3] = { 255.0f, mixf(225.0f, 252.0f, w), mixf(190.0f, 235.0f, w) };
        for (int q = 0; q < 3; q++) {
            rgb[q] = mixf(rgb[q], warm[q], glow);
            rgb[q] = mixf(rgb[q], white[q], core);
        }
    }
    float cm = hx * k->moon[0] + hy * k->moon[1] + hz * k->moon[2];         /* the moon: a crescent (a disc with another disc cut out of it) and a soft glow */
    if (cm > 0.92f && k->night > 0.05f && k->moon_el > -1.0f) {
        const float *m = k->moon;
        float t1[3] = { m[2], 0.0f, -m[0] }, tl = sqrtf(t1[0] * t1[0] + t1[2] * t1[2]);        /* the sky's right and up at the moon */
        t1[0] /= tl; t1[2] /= tl;
        float t2[3] = { m[1] * t1[2] - m[2] * t1[1], m[2] * t1[0] - m[0] * t1[2], m[0] * t1[1] - m[1] * t1[0] };
        float lx = hx * t1[0] + hy * t1[1] + hz * t1[2], ly = hx * t2[0] + hy * t2[1] + hz * t2[2];
        const float R = 0.088f, e = 0.009f;
        float d1 = hypotf(lx, ly), d2 = hypotf(lx - 0.058f, ly - 0.026f);                      /* the second disc is moved up and to the right: the lit part is the left */
        float disc = clamp01((R - d1) / e), bite = clamp01((R * 0.92f - d2) / e);
        float core = disc * (1.0f - bite) * k->night;
        float glow = clamp01(1.0f - d1 / 0.4f);
        glow = glow * glow * 0.22f * k->night;
        for (int q = 0; q < 3; q++) {
            static const float pale[3] = { 238, 240, 255 };
            rgb[q] = mixf(rgb[q], 150.0f, glow);
            rgb[q] = mixf(rgb[q], pale[q], core);
        }
    }
    if (k->w.on || k->w.cur.cloud > 0.001f) {                               /* the clouds hide the stars, the sun and the moon */
        float thick, cov = cloud_cover(&k->w, hx, hy, hz, &thick);
        if (cov > 0.0f) {
            const struct wxset *s = &k->w.cur;
            float day = clamp01(k->day), lum = 0.3f * k->hor[0] + 0.59f * k->hor[1] + 0.11f * k->hor[2];
            float top = mixf(lum * 0.55f + 18.0f, 232.0f, day) * (1.0f - 0.55f * s->dark);       /* lit tops, darker thick bellies */
            float shade = 1.0f - 0.35f * thick * (0.4f + s->dark);
            float cc[3] = { mixf(top, k->hor[0], 0.25f) * shade, mixf(top, k->hor[1], 0.22f) * shade, (mixf(top, k->hor[2], 0.2f) + 6.0f) * shade };
            if (k->sun_el > -3.0f) {                                        /* the sun through thin cloud: a bright patch */
                float cs = hx * k->sun[0] + hy * k->sun[1] + hz * k->sun[2];
                if (cs > 0.9f) {
                    float g = clamp01((cs - 0.9f) / 0.1f);
                    g = g * g * (1.0f - thick) * 0.6f;
                    for (int q = 0; q < 3; q++)
                        cc[q] = mixf(cc[q], 250.0f, g);
                }
            }
            for (int q = 0; q < 3; q++)
                rgb[q] = mixf(rgb[q], cc[q], cov);
        }
        if (k->w.flash > 0.0f) {                                            /* the lightning lights the clouds, and its bolt */
            float b = bolt_at(&k->w, hx, hy, hz);
            for (int q = 0; q < 3; q++)
                rgb[q] = rgb[q] + k->w.flash * (0.3f + 0.7f * cov) * (q == 2 ? 150.0f : 120.0f) + b * k->w.flash * 255.0f;
        }
    }
    if (hy < 0.07f) {
        float keep[3] = { rgb[0], rgb[1], rgb[2] };
        land_px(k, hx, hy, hz, rgb);                                        /* the hills rise above the horizon: they hide the sun and the stars behind them */
        if (k->w.on && (rgb[0] != keep[0] || rgb[1] != keep[1] || rgb[2] != keep[2])) {
            land_weather(k, 1.0f, rgb);
            float f = 0.3f * k->w.flash;
            for (int q = 0; q < 3; q++)
                rgb[q] += f * (q == 2 ? 60.0f : 45.0f);
        }
    }
}

/* What falls behind the glass, over `rgb`: three layers of rain or snow at 1.2, 3 and 7 m (so they move with parallax), for the ray from the camera
 * (c, d) that meets the glass. inv_f = the size of a pixel at 1 m. */
static void wx_fall(const struct wxroom *w, const struct cam *c, float dx, float dy, float dz, float len, float inv_f, float rgb[3])
{
    const struct wxset *s = &w->cur;
    static const float depth[3] = { 1.2f, 3.0f, 7.0f };
    float lum = 0.3f * rgb[0] + 0.59f * rgb[1] + 0.11f * rgb[2];
    for (int L = 2; L >= 0; L--) {                                          /* the far one first: the near ones over it */
        float tl = (ZG + depth[L] - c->oz) / dz;
        float X = c->ox + tl * dx, Y = c->oy + tl * dy, foot = tl * len * inv_f;     /* metres a pixel there */
        if (s->rain > 0.01f) {                                              /* streaks, slanted by the wind, falling 6 m/s */
            float slant = 0.08f + 0.45f * s->wind;
            float yf = Y + 6.0f * w->t, xf = X + slant * yf;
            const float cw = 0.16f + 0.12f * (float)L, ch = 1.4f;
            int ix = (int)floorf(xf / cw), iy = (int)floorf(yf / ch);
            uint32_t h = hash3(ix, iy, 41 + L);
            if ((float)(h & 255u) < s->rain * 90.0f) {
                float x0 = ((float)ix + 0.2f + 0.6f * (float)((h >> 8) & 255) / 255.0f) * cw;
                float y0 = ((float)iy + 0.1f + 0.4f * (float)((h >> 16) & 255) / 255.0f) * ch, l = 0.3f + 0.25f * (float)((h >> 24) & 15) / 15.0f;
                float along = yf - y0;
                if (along > 0.0f && along < l) {
                    float hw = fmaxf(0.002f, foot * 0.6f), d = fabsf(xf - x0);
                    float a = clamp01(1.0f - d / hw) * fminf(1.0f, 0.009f / (2.0f * hw)) * (0.3f + 0.7f * along / l);
                    a *= 0.6f - 0.12f * (float)L;
                    float col = fminf(255.0f, lum + 55.0f);
                    for (int q = 0; q < 3; q++)
                        rgb[q] = mixf(rgb[q], q == 2 ? col + 12.0f : col, a);
                }
            }
        }
        if (s->snow > 0.01f) {                                              /* flakes that sway and drift (hail: small, fast, straight) */
            float speed = s->hail > 0.5f ? 5.0f : 0.9f + 0.25f * (float)L;
            const float cs = 0.3f + 0.15f * (float)L;
            float yf = Y + speed * w->t, xf = X - s->wind * 2.2f * w->t;
            int ix = (int)floorf(xf / cs), iy = (int)floorf(yf / cs);
            uint32_t h = hash3(ix, iy, 61 + L);
            if ((float)(h & 255u) < s->snow * 170.0f) {
                float ph = (float)((h >> 8) & 255) / 255.0f * 6.283f;
                float sway = s->hail > 0.5f ? 0.0f : 0.05f * sinf(w->t * 1.3f + ph);
                float fx = ((float)ix + 0.3f + 0.4f * (float)((h >> 16) & 255) / 255.0f) * cs + sway;
                float fy = ((float)iy + 0.3f + 0.4f * (float)((h >> 24) & 255) / 255.0f) * cs;
                float r = (s->hail > 0.5f ? 0.009f : 0.016f + 0.018f * (float)((h >> 4) & 15) / 15.0f);
                float rr = fmaxf(r, foot * 0.6f), d = hypotf(xf - fx, yf - fy);
                if (d < rr) {
                    float a = clamp01((rr - d) / fmaxf(foot, 0.002f)) * fminf(1.0f, (r * r) / (rr * rr)) * (0.95f - 0.15f * (float)L);
                    float col = fminf(255.0f, 150.0f + lum * 0.5f);
                    for (int q = 0; q < 3; q++)
                        rgb[q] = mixf(rgb[q], q == 2 ? fminf(255.0f, col + 8.0f) : col, a);
                }
            }
        }
    }
}

/* The glass itself at (px, py) in the window's plane: drops of rain (beads that come and go, and some that run down), snow on the ledge outside, ice
 * flowers in the corners. `base` is the view through the glass; a drop shows the view bent (upside down and narrow, like a lens). */
static void wx_glass(const struct room *rm, float px, float py, float dx, float dy, float dz, float len, float foot, float rgb[3])
{
    const struct sky *k = &rm->sky;
    const struct wxroom *w = &k->w;
    const struct wxset *s = &w->cur;
    if (s->ground > 0.01f) {                                                /* snow on the ledge outside, at the bottom of the glass */
        float hgt = (0.03f + 0.018f * vnoise2(px * 9.0f, 0.5f, 71) + 0.008f * vnoise2(px * 40.0f, 0.5f, 72)) * s->ground;
        float a = clamp01((OPEN_Y0 + hgt - py) / fmaxf(foot, 0.002f));
        if (a > 0.0f) {
            float lit = 0.3f + 0.7f * k->land, sh = 0.85f + 0.15f * clamp01((OPEN_Y0 + hgt - py) / 0.02f);
            float sn[3] = { 220.0f * lit * sh + 10.0f, 226.0f * lit * sh + 10.0f, 238.0f * lit * sh + 16.0f };
            for (int q = 0; q < 3; q++)
                rgb[q] = mixf(rgb[q], sn[q], a);
        }
    }
    float wet = s->rain + (w->temp > 0.5f ? s->snow * 0.2f : 0.0f);       /* (snow melts into drops only above zero) */
    if (wet > 0.01f) {
        float vx = dx / len, vy = dy / len, vz = dz / len;
        /* beads: one in a cell of 4.5 cm or none; each lives 5..13 s, then another comes */
        const float cell = 0.045f;
        float gx = px / cell, gy = py / cell;
        int ix = (int)floorf(gx), iy = (int)floorf(gy);
        uint32_t h0 = hash3(ix, iy, 91);
        float life = 5.0f + 8.0f * (float)(h0 & 255) / 255.0f, ph = (float)((h0 >> 8) & 255) / 255.0f * life;
        int slot = (int)floorf((w->t + ph) / life);
        uint32_t h = hash3(ix * 7 + slot, iy, 92);
        float drop_a = 0.0f, ox = 0.0f, oy = 0.0f, rad = 0.0f;
        if ((float)(h & 255u) < wet * 110.0f) {
            float cx = (float)ix + 0.3f + 0.4f * (float)((h >> 8) & 255) / 255.0f, cy = (float)iy + 0.3f + 0.4f * (float)((h >> 16) & 255) / 255.0f;
            float r = (0.12f + 0.16f * (float)((h >> 24) & 15) / 15.0f) * cell;
            float age = fmodf(w->t + ph, life) / life;                        /* it grows in, then dries away */
            r *= clamp01(age * 8.0f) * clamp01((1.0f - age) * 5.0f + 0.2f);
            ox = (gx - cx) * cell;
            oy = (gy - cy) * cell;
            float d = hypotf(ox, oy);
            if (r > 0.0f && d < r + foot) {
                drop_a = clamp01((r - d) / fmaxf(foot, 0.0008f) + 0.5f);
                rad = r;
            }
        }
        /* runners: a few columns of 5 cm where a drop slides down, a trail of wet glass above it */
        const float colw = 0.05f;
        int ci = (int)floorf(px / colw);
        uint32_t hc = hash3(ci, 0, 93);
        if (drop_a <= 0.0f && (float)(hc & 255u) < wet * 70.0f) {
            float period = 4.0f + 6.0f * (float)((hc >> 8) & 255) / 255.0f;
            float run = OPEN_Y1 - OPEN_Y0 + 0.4f;
            float head = OPEN_Y1 + 0.2f - fmodf(w->t + (float)((hc >> 16) & 255) / 255.0f * period, period) / period * run;
            float cx = ((float)ci + 0.5f) * colw + 0.006f * sinf(py * 18.0f + (float)(hc >> 24));
            float r = 0.009f, ddx = px - cx, ddy = py - head;
            float d = hypotf(ddx, ddy * 0.8f);
            if (d < r + foot) {
                drop_a = clamp01((r - d) / fmaxf(foot, 0.0008f) + 0.5f);
                ox = ddx; oy = ddy; rad = r;
            } else if (py > head && py < head + 0.22f && fabsf(ddx) < 0.0035f + foot * 0.5f) {
                float tr = (1.0f - (py - head) / 0.22f) * 0.35f * fminf(1.0f, 0.0032f / (0.0032f + foot));
                for (int q = 0; q < 3; q++)
                    rgb[q] = mixf(rgb[q], rgb[q] * 1.15f + 10.0f, tr);
            }
        }
        if (drop_a > 0.0f && rad > 0.0f) {
            float nx = ox / rad, ny = oy / rad, n2 = fminf(nx * nx + ny * ny, 1.0f);
            float lens[3];
            sky_px(k, vx - nx * 0.25f, vy - ny * 0.25f + 0.05f, vz, lens);  /* the drop bends the view: upside down, a wide angle */
            float rim = 0.62f + 0.38f * (1.0f - n2 * n2);
            float hl = clamp01(1.0f - hypotf(nx + 0.35f, ny - 0.4f) / 0.28f);
            for (int q = 0; q < 3; q++) {
                float dc = lens[q] * rim + hl * hl * 110.0f * (0.4f + 0.6f * k->day);
                rgb[q] = mixf(rgb[q], dc, drop_a * 0.9f);
            }
        }
    }
    if (s->frost > 0.01f) {                                                 /* ice flowers growing from the corners */
        float ex = fminf(px - OPEN_X0, OPEN_X1 - px), ey = fminf(py - OPEN_Y0, OPEN_Y1 - py);
        float d = hypotf(ex, ey * 1.3f) - fminf(ex, ey) * 0.4f;
        float n = vnoise2(px * 30.0f, py * 30.0f, 81) * 0.6f + vnoise2(px * 90.0f, py * 90.0f, 82) * 0.4f;
        float reach = s->frost * (0.26f + 0.3f * n);
        float a = clamp01((reach - d) / 0.06f);
        if (a > 0.0f) {
            float fern = 0.55f + 0.45f * fabsf(sinf((px * 0.7f + py) * 260.0f + n * 9.0f)) * fabsf(sinf((px - py * 0.7f) * 190.0f + n * 5.0f));
            float lit = 0.35f + 0.65f * fmaxf(k->day, 0.15f);
            float ice[3] = { 205.0f * lit + 30.0f, 222.0f * lit + 30.0f, 240.0f * lit + 15.0f };
            for (int q = 0; q < 3; q++)
                rgb[q] = mixf(rgb[q], ice[q], a * fern * 0.75f);
        }
    }
}

/* A ray (from the camera, direction d) that reaches the window's frame or opening before anything else of the room: its colour. `tf` = where it crosses the
 * frame's front plane ZF. False when it misses the window altogether. */
static bool window_trace(const struct room *rm, const struct cam *c, float dx, float dy, float dz, float tf, float len, float inv_f, float rgb[3])
{
    const struct rain *r = &rm->fr;
    const float gp = FCH / 16.0f;
    float x = c->ox + tf * dx, y = c->oy + tf * dy;
    if (x < OUT_X0 || x > OUT_X1 || y < OUT_Y0 || y > OUT_Y1)
        return false;
    if (x < OPEN_X0 || x > OPEN_X1 || y < OPEN_Y0 || y > OPEN_Y1) {                        /* the front of the frame */
        float cu = (x - OUT_X0) / FCW, cv = (OUT_Y1 - y) / FCH;
        int ci = clampi((int)cu, 0, r->cols - 1), cj = clampi((int)cv, 0, r->rows - 1);
        float dist = tf * len, foot = dist * inv_f / fmaxf(fabsf(dz) / len, 0.12f);
        letters_px(rm, r, ci, cj, cu - (float)ci, cv - (float)cj, 150, foot, gp, 1.0f / (1.0f + 0.018f * dist * dist), rgb);
        return true;
    }
    /* inside the opening: the first of the bars, the sides of the recess and the glass */
    float tg = (ZG - c->oz) / dz;
    float tsx = dx > 1e-6f ? (OPEN_X1 - c->ox) / dx : dx < -1e-6f ? (OPEN_X0 - c->ox) / dx : 1e9f;
    float tsy = dy > 1e-6f ? (OPEN_Y1 - c->oy) / dy : dy < -1e-6f ? (OPEN_Y0 - c->oy) / dy : 1e9f;
    float tend = fminf(tg, fminf(tsx, tsy));
    float cx = (OPEN_X0 + OPEN_X1) * 0.5f, cy = (OPEN_Y0 + OPEN_Y1) * 0.5f;
    for (int face = 0; face < 2; face++) {                                                   /* the bars: the front face, then the side the ray comes in at */
        float tb = ((face == 0 ? ZB0 : ZB1) - c->oz) / dz;
        if (tb >= tend)
            continue;
        float bx = c->ox + tb * dx, by = c->oy + tb * dy;
        if (fabsf(bx - cx) < BAR_HALF_W || fabsf(by - cy) < BAR_HALF_H) {
            float cu = (bx - OUT_X0) / FCW, cv = (OUT_Y1 - by) / FCH;
            int ci = clampi((int)cu, 0, r->cols - 1), cj = clampi((int)cv, 0, r->rows - 1);
            float dist = tb * len, foot = dist * inv_f / fmaxf(fabsf(dz) / len, 0.12f);
            letters_px(rm, r, ci, cj, cu - (float)ci, cv - (float)cj, 140, foot, gp, (face == 0 ? 1.0f : 0.6f) / (1.0f + 0.018f * dist * dist), rgb);
            return true;
        }
    }
    float dist = tend * len;
    float px = c->ox + tend * dx, py = c->oy + tend * dy, pz = c->oz + tend * dz;
    if (tend == tg) {                                                                        /* the glass */
        sky_px(&rm->sky, dx / len, dy / len, dz / len, rgb);                              /* the sky at infinity, seen along the ray */
        if (rm->sky.w.on) {
            wx_fall(&rm->sky.w, c, dx, dy, dz, len, inv_f, rgb);                          /* the rain or the snow behind the glass */
            wx_glass(rm, px, py, dx, dy, dz, len, dist * inv_f, rgb);                     /* and what is on it */
        }
        return true;
    }
    float foot = dist * inv_f / 0.5f, k = 0.8f / (1.0f + 0.018f * dist * dist);              /* the sides of the recess: letters on the reveal */
    if (tend == tsx) {
        float cv = (OUT_Y1 - py) / FCH, cu = (pz - ZF) / FCW + (dx > 0 ? 0.0f : 7.0f);
        int cj = clampi((int)cv, 0, r->rows - 1), ci = (int)cu % r->cols;
        letters_px(rm, r, ci, cj, cu - floorf(cu), cv - (float)cj, 140, foot, gp, k, rgb);
    } else {
        float cu = (px - OUT_X0) / FCW, cv = (pz - ZF) / FCH + (dy > 0 ? 0.0f : 5.0f);
        int ci = clampi((int)cu, 0, r->cols - 1), cj = (int)cv % r->rows;
        letters_px(rm, r, ci, cj, cu - (float)ci, cv - floorf(cv), 140, foot, gp, k, rgb);
    }
    return true;
}

static void render_rows(const struct rjob *j)
{
    const struct room *rm = j->rm;
    const struct cam *c = j->cam;
    float inv_f = 1.0f / j->f, cxp = (float)j->w * 0.5f, cyp = (float)j->h * 0.5f;
    for (int y = j->y0; y < j->y1; y += j->ystep) {
        float vy = (cyp - ((float)y + 0.5f)) * inv_f;
        float bx = c->fx + vy * c->ux, by = c->fy + vy * c->uy, bz = c->fz + vy * c->uz;
        uint32_t *row = j->dst + (size_t)y * (size_t)j->stride;
        for (int x = 0; x < j->w; x++) {
            float hx = (((float)x + 0.5f) - cxp) * inv_f;
            float dx = bx + hx * c->rx, dy = by + hx * c->ry, dz = bz + hx * c->rz;
            float t, rgb[3];
            int surf = room_hit(c, dx, dy, dz, &t);
            float len = sqrtf(dx * dx + dy * dy + dz * dz);
            bool win = false;
            if (dz > 1e-6f) {
                float tf = (ZF - c->oz) / dz;
                if (tf > 0.0f && tf < t)
                    win = window_trace(rm, c, dx, dy, dz, tf, len, inv_f, rgb);
            }
            if (!win) {
                float px = c->ox + t * dx, py = c->oy + t * dy, pz = c->oz + t * dz;
                float dist = t * len;
                float u, v, du, dvv, along;                                    /* the point on the surface, the distance to its edges, the ray's share across it */
                if (surf < 2) {
                    u = pz - ROOM_Z0; v = ROOM_H - py; du = fminf(pz - ROOM_Z0, ROOM_D - pz); dvv = fminf(py, ROOM_H - py); along = fabsf(dx);
                } else if (surf < 4) {
                    u = px + ROOM_W / 2; v = ROOM_H - py; du = fminf(u, ROOM_W - u); dvv = fminf(py, ROOM_H - py); along = fabsf(dz);
                } else {
                    u = px + ROOM_W / 2; v = pz - ROOM_Z0; du = fminf(u, ROOM_W - u); dvv = fminf(pz - ROOM_Z0, ROOM_D - pz); along = fabsf(dy);
                }
                const struct rain *r = &rm->s[surf];
                float cu = u / CELL_W, cv = v / CELL_H;
                int ci = clampi((int)cu, 0, r->cols - 1), cj = clampi((int)cv, 0, r->rows - 1);
                float ao = 0.45f + 0.55f * clamp01(fminf(du, dvv) / 0.5f);
                letters_px(rm, r, ci, cj, cu - (float)ci, cv - (float)cj, 0, dist * inv_f / fmaxf(along / len, 0.12f), CELL_H / 16.0f,
                           ao / (1.0f + 0.018f * dist * dist), rgb);
                if (surf == 4) {                                               /* the sun's patch on the floor: the letters in it are brighter and the light is warm */
                    float sl = rm->sky.light_str > 0.0f ? sun_light(px, pz, rm->sky.light_dir) * rm->sky.light_str : 0.0f;
                    if (sl > 0.0f) {
                        float lit = sl / (1.0f + 0.02f * dist * dist);
                        for (int q = 0; q < 3; q++)
                            rgb[q] = rgb[q] * (1.0f + 1.3f * sl) + rm->sky.light_col[q] * 0.50f * lit;
                    }
                }
                if (surf == 4 && j->turtle) {                                  /* Filip's, when he swims low or lies on the floor */
                    float sh = mturtle_floor_shade(j->turtle, px, pz);
                    rgb[0] *= sh; rgb[1] *= sh; rgb[2] *= sh;
                }
                if (surf == 4 && j->cat) {                                     /* Tom's shadow on the floor (after the sun's patch: the light is what he blocks) */
                    float sh = mcat_floor_shade(j->cat, px, pz);
                    rgb[0] *= sh; rgb[1] *= sh; rgb[2] *= sh;
                }
            }
            if ((j->cat || j->turtle) && j->cmask[(y >> 3) * j->ctw + (x >> 3)]) {   /* the cat and the turtle, if they are nearer than what the ray met (the farther one first, so the nearer lies over it) */
                float o3[3] = { c->ox, c->oy, c->oz }, dn[3] = { dx / len, dy / len, dz / len }, tmax = (win ? (ZF - c->oz) / dz : t) * len;
                uint8_t mk = j->cmask[(y >> 3) * j->ctw + (x >> 3)];
                bool do_cat = j->cat && (mk & 1) && x >= j->cx0 && x <= j->cx1 && y >= j->cy0 && y <= j->cy1;
                bool do_tur = j->turtle && (mk & 2) && x >= j->tx0 && x <= j->tx1 && y >= j->ty0 && y <= j->ty1;
                if (do_cat && do_tur) {
                    float dc = (j->cat->centre[0] - o3[0]) * dn[0] + (j->cat->centre[1] - o3[1]) * dn[1] + (j->cat->centre[2] - o3[2]) * dn[2];
                    float dt = (j->turtle->centre[0] - o3[0]) * dn[0] + (j->turtle->centre[1] - o3[1]) * dn[1] + (j->turtle->centre[2] - o3[2]) * dn[2];
                    if (dc > dt) {
                        mcat_shade(j->cat, o3, dn, tmax, inv_f, rgb);
                        mturtle_shade(j->turtle, o3, dn, tmax, inv_f, rgb);
                    } else {
                        mturtle_shade(j->turtle, o3, dn, tmax, inv_f, rgb);
                        mcat_shade(j->cat, o3, dn, tmax, inv_f, rgb);
                    }
                } else if (do_cat) {
                    mcat_shade(j->cat, o3, dn, tmax, inv_f, rgb);
                } else if (do_tur) {
                    mturtle_shade(j->turtle, o3, dn, tmax, inv_f, rgb);
                }
            }
            if (rm->sky.w.flash > 0.0f && !win) {                              /* the lightning lights the room too */
                float fl = rm->sky.w.flash;
                rgb[0] = rgb[0] * (1.0f + 0.6f * fl) + 16.0f * fl;
                rgb[1] = rgb[1] * (1.0f + 0.6f * fl) + 18.0f * fl;
                rgb[2] = rgb[2] * (1.0f + 0.6f * fl) + 28.0f * fl;
            }
            int r8 = (int)rgb[0], g8 = (int)rgb[1], b8 = (int)rgb[2];
            row[x] = 0xff000000u | ((uint32_t)(r8 > 255 ? 255 : r8) << 16) | ((uint32_t)(g8 > 255 ? 255 : g8) << 8) | (uint32_t)(b8 > 255 ? 255 : b8);
        }
    }
}

static void *render_thread(void *arg)
{
    render_rows(arg);
    return NULL;
}

/* One picture of the room into dst (w x h, `stride` pixels per row), on up to `threads` threads. */
static void room_render(const struct room *rm, uint32_t *dst, int w, int h, int stride, int threads)
{
    struct cam c = cam_at(rm->t);
    struct mcat cat;
    memset(&cat, 0, sizeof(cat));
    if (!rm->no_cat) {
        float co[3] = { c.ox, c.oy, c.oz };
        mcat_pose(&cat, rm->t, co, rm->catg, MCAT_GLYPHS, rm->sky.light_dir, rm->sky.light_col, rm->sky.light_str);
    }
    float f = (float)h * 0.5f / tanf(0.5f * 62.0f * 3.14159265f / 180.0f);          /* a vertical field of view of 62 degrees */
    int cx0 = 0, cx1 = w - 1, cy0 = 0, cy1 = h - 1;
    if (!rm->no_cat) {                                                  /* where the cat's sphere shows: a rectangle round it (the whole picture when we are close) */
        float vx = cat.centre[0] - c.ox, vy = cat.centre[1] - c.oy, vz = cat.centre[2] - c.oz;
        float zc = vx * c.fx + vy * c.fy + vz * c.fz, xc = vx * c.rx + vy * c.ry + vz * c.rz, yc = vx * c.ux + vy * c.uy + vz * c.uz;
        float rr = cat.radius;
        if (zc > rr * 1.2f) {
            float rpx = f * rr / sqrtf(zc * zc - rr * rr) + 4.0f, mx = (float)w * 0.5f + f * xc / zc, my = (float)h * 0.5f - f * yc / zc;
            cx0 = (int)fmaxf(mx - rpx, 0.0f); cx1 = (int)fminf(mx + rpx, (float)(w - 1));
            cy0 = (int)fmaxf(my - rpx, 0.0f); cy1 = (int)fminf(my + rpx, (float)(h - 1));
        }
    }
    struct mturtle tur;
    memset(&tur, 0, sizeof(tur));
    int tx0 = 0, tx1 = w - 1, ty0 = 0, ty1 = h - 1;
    if (!rm->no_turtle) {
        mturtle_pose(&tur, rm->t, rm->catg, MCAT_GLYPHS, rm->sky.light_dir, rm->sky.light_col, rm->sky.light_str);
        float vx = tur.centre[0] - c.ox, vy = tur.centre[1] - c.oy, vz = tur.centre[2] - c.oz;      /* its sphere's rectangle, as for the cat (the bubbles are in the mask's tiles) */
        float zc = vx * c.fx + vy * c.fy + vz * c.fz, xc = vx * c.rx + vy * c.ry + vz * c.rz, yc = vx * c.ux + vy * c.uy + vz * c.uz;
        float rr = tur.radius;
        if (zc > rr * 1.2f) {
            float rpx = f * rr / sqrtf(zc * zc - rr * rr) + 4.0f, mx = (float)w * 0.5f + f * xc / zc, my = (float)h * 0.5f - f * yc / zc;
            tx0 = (int)fmaxf(mx - rpx, 0.0f); tx1 = (int)fminf(mx + rpx, (float)(w - 1));
            ty0 = (int)fmaxf(my - rpx, 0.0f); ty1 = (int)fminf(my + rpx, (float)(h - 1));
        }
        for (int i = 0; i < tur.nbub; i++) {                            /* the bubbles rise out of that rectangle: widen it to hold them (a rectangle in the picture, so the mask's tiles do the work) */
            float bx = tur.bub[i].c[0] - c.ox, by = tur.bub[i].c[1] - c.oy, bz = tur.bub[i].c[2] - c.oz;
            float bzc = bx * c.fx + by * c.fy + bz * c.fz;
            if (bzc <= 0.3f) {
                tx0 = 0; tx1 = w - 1; ty0 = 0; ty1 = h - 1;
                break;
            }
            float bxc = bx * c.rx + by * c.ry + bz * c.rz, byc = bx * c.ux + by * c.uy + bz * c.uz, rp = f * tur.bub[i].r / bzc + 4.0f;
            float mx = (float)w * 0.5f + f * bxc / bzc, my = (float)h * 0.5f - f * byc / bzc;
            tx0 = (int)fminf((float)tx0, fmaxf(mx - rp, 0.0f)); tx1 = (int)fmaxf((float)tx1, fminf(mx + rp, (float)(w - 1)));
            ty0 = (int)fminf((float)ty0, fmaxf(my - rp, 0.0f)); ty1 = (int)fmaxf((float)ty1, fminf(my + rp, (float)(h - 1)));
        }
    }
    int ctw = (w + 7) / 8, cth = (h + 7) / 8;
    uint8_t *cmask = NULL;
    if (!rm->no_cat || !rm->no_turtle) {                                /* which 8 x 8 tiles the parts of the cat (bit 0) and of the turtle (bit 1) can be in: the spheres of its parts, projected */
        cmask = calloc((size_t)ctw * (size_t)cth, 1);
        for (int who = 0; who < 2 && cmask; who++) {
            if (who == 0 ? rm->no_cat : rm->no_turtle)
                continue;
            float sp[64][4];
            int ns = who == 0 ? mcat_spheres(&cat, sp, 48) : mturtle_spheres(&tur, sp, 64);
            uint8_t bit = (uint8_t)(1u << who);
            for (int i = 0; i < ns; i++) {
                float vx = sp[i][0] - c.ox, vy = sp[i][1] - c.oy, vz = sp[i][2] - c.oz;
                float zc = vx * c.fx + vy * c.fy + vz * c.fz, xc = vx * c.rx + vy * c.ry + vz * c.rz, yc = vx * c.ux + vy * c.uy + vz * c.uz;
                if (zc <= sp[i][3] * 1.2f) {                            /* too close to project: the whole picture */
                    for (size_t q = 0; q < (size_t)ctw * (size_t)cth; q++)
                        cmask[q] |= bit;
                    break;
                }
                float rpx = f * sp[i][3] / sqrtf(zc * zc - sp[i][3] * sp[i][3]) + 3.0f, mx = (float)w * 0.5f + f * xc / zc, my = (float)h * 0.5f - f * yc / zc;
                int ax0 = (int)fmaxf((mx - rpx) / 8.0f, 0.0f), ax1 = (int)fminf((mx + rpx) / 8.0f, (float)(ctw - 1));
                int ay0 = (int)fmaxf((my - rpx) / 8.0f, 0.0f), ay1 = (int)fminf((my + rpx) / 8.0f, (float)(cth - 1));
                for (int ty = ay0; ty <= ay1; ty++)
                    for (int tx = ax0; tx <= ax1; tx++) {
                        float ddx = ((float)tx + 0.5f) * 8.0f - mx, ddy = ((float)ty + 0.5f) * 8.0f - my, lim = rpx + 6.0f;
                        if (ddx * ddx + ddy * ddy <= lim * lim)
                            cmask[ty * ctw + tx] |= bit;
                    }
            }
        }
    }
    threads = LM_CLAMP(threads, 1, 8);
    struct rjob jobs[8];
    pthread_t th[8];
    bool started[8] = { false };
    for (int i = 0; i < threads; i++) {
        jobs[i] = (struct rjob){ rm, &c, cmask && !rm->no_cat ? &cat : NULL, cmask && !rm->no_turtle ? &tur : NULL, cx0, cx1, cy0, cy1, tx0, tx1, ty0, ty1, cmask, ctw, dst, w, h, stride, i, h, threads, f };
        if (i > 0)
            started[i] = pthread_create(&th[i], NULL, render_thread, &jobs[i]) == 0;
    }
    render_rows(&jobs[0]);
    for (int i = 1; i < threads; i++) {
        if (started[i])
            pthread_join(th[i], NULL);
        else
            render_rows(&jobs[i]);
    }
    free(cmask);
}

/* ---- the window ------------------------------------------------------------------------------------------------------ */

struct app {
    struct wlwin win;
    struct rain rain;
    struct room room;                   /* the room (unless --flat) */
    bool flat;
    int threads;
    uint32_t *scratch;                  /* the room's picture when it is drawn smaller than the window */
    size_t scratch_n;
    int scale, cw, ch;                  /* glyph scale, cell size in pixels */
    bool windowed;
    bool have_ptr;
    double px, py, bx, by;              /* pointer now / where it first appeared */
    int64_t last_ms;
    int frames;
};

/* Mirrored glyph, `scale` times bigger, written straight into the buffer. */
static void draw_cell(struct wlwin *w, int x0, int y0, uint32_t cp, int scale, uint32_t rgb)
{
    const uint8_t *g = lm_font_glyph(cp);
    uint32_t px = 0xff000000u | rgb;
    for (int row = 0; row < LM_FONT_H; row++) {
        for (int bit = 0; bit < LM_FONT_W; bit++) {
            if (!(g[row] & (1u << bit)))                    /* bit 0 is the rightmost pixel: reading it first mirrors the letter */
                continue;
            for (int dy = 0; dy < scale; dy++) {
                int y = y0 + row * scale + dy;
                if (y < 0 || y >= w->ph)
                    break;
                uint32_t *line = w->pixels + (size_t)y * (size_t)w->pw;
                for (int dx = 0; dx < scale; dx++) {
                    int x = x0 + bit * scale + dx;
                    if (x >= 0 && x < w->pw)
                        line[x] = px;
                }
            }
        }
    }
}

/* The room, drawn at the buffer's size (the screen's own pixels) or (above ROOM_PIXELS: 1080p and up) at a half or a third of it and
 * enlarged: the picture is a ray cast, so it costs as much as the pixels that are really drawn. */
static void paint_room(struct wlwin *w)
{
    struct app *a = w->data;
    int rs = 1;
    while ((size_t)(w->pw / rs) * (size_t)(w->ph / rs) > ROOM_PIXELS)
        rs++;
    int rw = w->pw / rs, rh = w->ph / rs;
    if (rs == 1) {
        room_render(&a->room, w->pixels, w->pw, w->ph, w->pw, a->threads);
    } else {
        if (a->scratch_n < (size_t)rw * (size_t)rh) {
            free(a->scratch);
            a->scratch_n = (size_t)rw * (size_t)rh;
            a->scratch = malloc(a->scratch_n * 4);
        }
        if (!a->scratch)
            return;
        room_render(&a->room, a->scratch, rw, rh, rw, a->threads);
        for (int y = 0; y < w->ph; y++) {
            const uint32_t *src = a->scratch + (size_t)LM_MIN(y / rs, rh - 1) * (size_t)rw;
            uint32_t *dst = w->pixels + (size_t)y * (size_t)w->pw;
            for (int x = 0; x < w->pw; x++)
                dst[x] = src[LM_MIN(x / rs, rw - 1)];
        }
    }
    a->frames++;
}

static void paint(struct wlwin *w)
{
    struct app *a = w->data;
    if (!a->flat && a->room.ready) {
        paint_room(w);
        return;
    }
    struct rain *r = &a->rain;
    a->scale = (w->bh >= 900 ? 2 : 1) * wlwin_scale(w);               /* the letters are as big as before on the screen: in the buffer's pixels */
    a->cw = (LM_FONT_W + 1) * a->scale;
    a->ch = LM_FONT_H * a->scale;
    int cols = w->pw / a->cw, rows = (w->ph + a->ch - 1) / a->ch;
    if (cols != r->cols || rows != r->rows) {
        if (!rain_resize(r, cols, rows))
            return;
        rain_warm_up(r);
    }
    memset(w->pixels, 0, (size_t)w->pw * (size_t)w->ph * 4);
    int xoff = (w->pw - cols * a->cw) / 2;
    for (int y = 0; y < r->rows; y++)
        for (int x = 0; x < r->cols; x++) {
            int b = r->bright[(size_t)y * (size_t)r->cols + (size_t)x];
            if (b > 10)
                draw_cell(w, xoff + x * a->cw, y * a->ch, r->glyph[(size_t)y * (size_t)r->cols + (size_t)x], a->scale, cell_color(b));
        }
    a->frames++;
}

static void pointer_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    switch (op) {
    case LM_WL_POINTER_EVT_ENTER:
        a->px = a->bx = lm_fixed_to_double(args[2].f);
        a->py = a->by = lm_fixed_to_double(args[3].f);
        a->have_ptr = true;
        if (!a->windowed)                       /* no cursor in the middle of the show */
            WLC_SEND(w->c, w->pointer, LM_WL_POINTER_REQ_SET_CURSOR, { .u = args[0].u }, { .o = 0 }, { .i = 0 }, { .i = 0 });
        break;
    case LM_WL_POINTER_EVT_MOTION:
        a->px = lm_fixed_to_double(args[1].f);
        a->py = lm_fixed_to_double(args[2].f);
        if (!a->windowed && a->have_ptr && (a->px - a->bx > MOVE_END_PX || a->bx - a->px > MOVE_END_PX || a->py - a->by > MOVE_END_PX ||
                                            a->by - a->py > MOVE_END_PX))
            w->running = false;
        break;
    case LM_WL_POINTER_EVT_BUTTON:
        if (!a->windowed && args[3].u == 1)
            w->running = false;
        break;
    case LM_WL_POINTER_EVT_AXIS:
        if (!a->windowed)
            w->running = false;
        break;
    }
}

static void keyboard_event(struct wlwin *w, uint32_t op, const union lm_arg *args)
{
    struct app *a = w->data;
    if (op == LM_WL_KEYBOARD_EVT_KEY && args[3].u == 1) {
        if (!a->windowed || lm_keymap_keysym(args[2].u, w->mods) == LM_KS_Escape)
            w->running = false;
    }
}

/* ---- self test ------------------------------------------------------------------------------------------------------- */

static int selftest_fail;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "selftest: %s:%d: %s\n", __FILE__, __LINE__, #cond); selftest_fail++; } } while (0)

static int selftest(void)
{
    {                                                                   /* the weather: the words, what they mean, the clouds */
        struct wxroom w;
        memset(&w, 0, sizeof(w));
        CHECK(!wx_parse(&w, "drizzle") && !wx_parse(&w, "") && !wx_parse(&w, ",2"));
        CHECK(wx_parse(&w, "snow,2,-3,6") && w.on && w.kind == WK_SNOW && w.strength == 2 && w.temp == -3.0f && w.cur.snow > 0.4f && w.cur.ground == 1.0f &&
              w.cur.rain == 0.0f && fabsf(w.cur.wind - 0.4f) < 1e-4f);
        CHECK(wx_parse(&w, "snow,1,4") && w.cur.ground == 0.0f);          /* snow at +4 does not stay */
        CHECK(wx_parse(&w, "clear,1,-16") && w.cur.frost > 0.8f && w.cur.cloud < 0.1f);
        CHECK(wx_parse(&w, "thunder") && w.cur.thunder == 1.0f && w.cur.rain > 0.5f);
        CHECK(wx_parse(&w, "none") && !w.on);
        float th, seen[3] = { 0 };
        const char *kinds[3] = { "clear", "partly", "cloudy" };
        for (int k = 0; k < 3; k++) {                                   /* more cloud, more of the sky hidden; overcast hides it all */
            CHECK(wx_parse(&w, kinds[k]));
            for (int i = 0; i < 400; i++) {
                float hx = -0.3f + 0.6f * (float)(i % 20) / 19.0f, hy = 0.02f + 0.3f * (float)(i / 20) / 19.0f, l = sqrtf(hx * hx + hy * hy + 1.0f);
                float cv = cloud_cover(&w, hx / l, hy / l, 1.0f / l, &th);
                CHECK(cv >= 0.0f && cv <= 1.0f && th >= 0.0f && th <= 1.0f);
                seen[k] += cv / 400.0f;
            }
        }
        CHECK(seen[0] < 0.05f && seen[1] > 0.2f && seen[1] < 0.8f && seen[2] > 0.98f);
        struct sky k;                                                   /* a flash now and then in a thunderstorm, never without one */
        memset(&k, 0, sizeof(k));
        CHECK(wx_parse(&k.w, "thunder"));
        int flashes = 0;
        for (int i = 0; i < 2250; i++) {
            wx_step(&k, (float)i * 0.04f, 0.04f);
            flashes += k.w.flash > 0.5f;
        }
        CHECK(flashes > 5 && flashes < 120);
        CHECK(wx_parse(&k.w, "rain"));
        for (int i = 0; i < 2250; i++) {
            wx_step(&k, (float)i * 0.04f, 0.04f);
            CHECK(k.w.flash == 0.0f);
        }
    }
    struct rain r = { .rng = 88172645463325252ull, .speed_pct = 100 };
    make_set(&r);
    CHECK(r.nset > 60 && r.nset <= GLYPHS_MAX);
    for (int i = 0; i < r.nset; i++)
        CHECK(lm_font_glyph(r.set[i]) != lm_font_glyph(0xfffd));        /* every letter of the set really exists in the font */
    CHECK(rain_resize(&r, 40, 30));
    rain_warm_up(&r);
    bool saw_head = false, saw_trail = false;
    for (int step = 0; step < 400; step++) {
        rain_step(&r);
        for (int i = 0; i < r.cols * r.rows; i++) {
            if (r.bright[i] == 255)
                saw_head = true;
            else if (r.bright[i] > 30 && r.bright[i] < 250)
                saw_trail = true;
            CHECK(r.glyph[i] != 0);
        }
    }
    CHECK(saw_head && saw_trail);
    int lit = 0;
    for (int i = 0; i < r.cols * r.rows; i++)
        lit += r.bright[i] > 10;
    CHECK(lit > r.cols * r.rows / 20 && lit < r.cols * r.rows);          /* a rain, not a blank screen and not a solid block */
    CHECK(cell_color(255) == 0xd8ffe0u);
    CHECK(((cell_color(120) >> 8) & 255) > ((cell_color(60) >> 8) & 255));
    CHECK(((cell_color(120) >> 8) & 255) > ((cell_color(120) >> 16) & 255));      /* green dominates */
    CHECK(cell_color(0) == 0);
    struct rain s1 = { .rng = 7, .speed_pct = 100 }, s2 = { .rng = 7, .speed_pct = 100 };    /* the same seed gives the same rain */
    make_set(&s1);
    make_set(&s2);
    CHECK(rain_resize(&s1, 20, 20) && rain_resize(&s2, 20, 20));
    for (int step = 0; step < 50; step++) {
        rain_step(&s1);
        rain_step(&s2);
    }
    CHECK(!memcmp(s1.bright, s2.bright, 400) && !memcmp(s1.glyph, s2.glyph, 800));
    CHECK(!rain_resize(&s1, 0, 5));
    {                                                                    /* the room: which wall a ray meets, the window, a picture that is not blank */
        struct cam c = { 0.0f, 1.5f, 2.0f, 0, 0, 1, 1, 0, 0, 0, 1, 0 };
        float t;
        CHECK(room_hit(&c, 0, 0, 1, &t) == 3 && fabsf(t - (ROOM_D - 2.0f)) < 1e-3f);        /* ahead: the far wall */
        CHECK(room_hit(&c, 0, 0, -1, &t) == 2 && fabsf(t - (2.0f - ROOM_Z0)) < 1e-3f);                  /* behind: the near wall */
        CHECK(room_hit(&c, -1, 0, 0, &t) == 0 && room_hit(&c, 1, 0, 0, &t) == 1);            /* left, right */
        CHECK(room_hit(&c, 0, -1, 0, &t) == 4 && room_hit(&c, 0, 1, 0, &t) == 5);            /* floor, ceiling */
        {                                                                /* the sky, hour by hour */
            struct sky k;
            memset(&k, 0, sizeof(k));                                    /* (no weather) */
            float g[3];
            ridge_init();
            sky_update(&k, 12.0f * 60.0f);
            CHECK(k.day > 0.95f && k.night < 0.05f && k.sun_el > 9.0f && k.light_str > 0.9f);
            sky_px(&k, 0.0f, 0.7f, 0.714f, g);                                               /* a blue sky by day */
            CHECK(g[2] > g[0] + 60.0f && g[2] > 150.0f);
            sky_px(&k, 0.0f, -0.3f, 0.95f, g);                                               /* ground below the horizon */
            CHECK(g[1] > g[2] && g[1] > 40.0f);
            int green = 0, lit = 0;                                                           /* the land: fields and hills in daylight ... */
            for (int i = 0; i < 4000; i++) {
                float hy = -0.02f - 0.12f * (float)(i / 100) / 40.0f, hx = -0.3f + 0.006f * (float)(i % 100);
                sky_px(&k, hx, hy, 0.9f, g);
                green += g[1] > g[2] && g[1] > g[0] && g[1] > 50.0f;
            }
            CHECK(green > 2400);
            sky_update(&k, 0.0f);                                                             /* ... and with lights at night */
            for (int i = 0; i < 40000; i++) {
                float hy = -0.06f - 0.09f * (float)(i / 200) / 200.0f, hx = -0.3f + 0.003f * (float)(i % 200);
                sky_px(&k, hx, hy, 0.9f, g);
                lit += g[0] > 150.0f && g[1] > 120.0f;
            }
            CHECK(lit > 3);
            sky_update(&k, 12.0f * 60.0f);
            sky_update(&k, 0.0f);
            CHECK(k.day < 0.05f && k.night > 0.95f && k.sun_el < -9.0f);
            sky_px(&k, -0.5f, 0.6f, 0.62f, g);                                               /* nearly black at night (away from the moon) */
            CHECK(g[0] < 40.0f && g[1] < 40.0f && g[2] < 60.0f);
            int stars = 0;
            for (int i = 0; i < 40000; i++) {                                                /* ... with stars in it */
                float hx = -0.3f + 0.0015f * (float)(i % 200), hy = 0.3f + 0.0015f * (float)(i / 200);
                sky_px(&k, hx, hy, 0.8f, g);
                stars += g[0] > 100.0f;
            }
            CHECK(stars > 20 && stars < 4000);
            sky_update(&k, 18.0f * 60.0f);                                                   /* sunset: an orange horizon, the sun low on the right */
            CHECK(k.hor[0] > 200.0f && k.hor[2] < k.hor[0] - 60.0f && k.sun[0] > 0.5f && k.sun_el < 1.0f);
            sky_update(&k, 6.0f * 60.0f);                                                    /* sunrise: on the left */
            CHECK(k.sun[0] < -0.5f);
            sky_update(&k, 14.0f * 60.0f);
            float sunp[3] = { k.light_dir[0], k.light_dir[1], k.light_dir[2] }, qx = (OPEN_X0 + OPEN_X1) * 0.5f + 0.7f, qy = OPEN_Y0 + 0.55f * (OPEN_Y1 - OPEN_Y0);
            float sd = qy / sunp[1];                                                         /* a floor point whose light comes through a pane */
            CHECK(sun_light(qx - sd * sunp[0], ZG - sd * sunp[2], sunp) > 0.0f);
            CHECK(sun_light(-2.9f, 0.3f, sunp) == 0.0f);
            sky_update(&k, 23.0f * 60.0f);                                                   /* the moon's light is dimmer and blue */
            CHECK(k.moon_el > 4.0f && k.light_str > 0.0f && k.light_str < 0.35f && k.light_col[2] > k.light_col[0]);
            CHECK(OPEN_X1 - OPEN_X0 > 2.0f && OPEN_Y1 > OPEN_Y0 && ZG > ROOM_D && ZF < ROOM_D);
            /* a short winter day (Tallinn in December: sun up 09:17 .. 15:21): the model's day is stretched to it */
            const int rise = 9 * 60 + 17, set = 15 * 60 + 21;
            CHECK(fabsf(solar_minutes(rise, rise, set) - 360.0f) < 0.01f && fabsf(solar_minutes(set, rise, set) - 1080.0f) < 0.01f);
            CHECK(fabsf(solar_minutes(0.0f, 0, 0) - 0.0f) < 0.01f && fabsf(solar_minutes(700.0f, 360, 1080) - 700.0f) < 0.01f);      /* no sun times: the identity */
            sky_update(&k, solar_minutes(2.0f * 60.0f, rise, set));                         /* 02:00 is night, the moon up ... */
            CHECK(k.sun_el < -5.0f && k.night > 0.5f && k.moon_el > 0.0f);
            sky_update(&k, solar_minutes(8.0f * 60.0f, rise, set));                         /* ... 08:00 is dawn: the sun still below the edge ... */
            CHECK(k.sun_el < 0.0f && k.sun_el > -5.0f);
            sky_update(&k, solar_minutes(10.0f * 60.0f, rise, set));                        /* ... 10:00 is morning: the sun is up on the left ... */
            CHECK(k.sun_el > 3.0f && k.sun[0] < 0.0f);
            sky_update(&k, solar_minutes(12.0f * 60.0f + 19.0f, rise, set));               /* ... noon (the middle of 09:17..15:21) the highest, in the middle ... */
            CHECK(k.sun_el > 10.0f && fabsf(k.sun[0]) < 0.05f);
            sky_update(&k, solar_minutes(16.0f * 60.0f, rise, set));                        /* ... 16:00 is dusk, the moon rises ... */
            CHECK(k.sun_el < 0.0f && k.hor[0] < 200.0f && k.sun[0] > 0.3f);
            sky_update(&k, solar_minutes(22.0f * 60.0f, rise, set));                        /* ... and 22:00 is the deep night */
            CHECK(k.night > 0.95f && k.moon_el > 4.0f);
        }
        struct cam c0 = cam_at(0.0f), c1 = cam_at(20.0f);
        CHECK(c0.fz > 0.9f && (fabsf(c0.ox - c1.ox) > 0.05f || fabsf(c0.oz - c1.oz) > 0.05f));    /* it looks into the room and it drifts */
        struct room rm = { 0 };
        CHECK(room_init(&rm, 3, 100, 220));
        for (int i = 0; i < 40; i++)
            room_step(&rm);
        static uint32_t img[96 * 54];
        room_render(&rm, img, 96, 54, 96, 2);
        int lit = 0, dark = 0;
        for (int i = 0; i < 96 * 54; i++) {
            lit += ((img[i] >> 8) & 255) > 40;
            dark += ((img[i] >> 8) & 255) < 12;
        }
        CHECK(lit > 20 && dark > 96 * 54 / 3);                                             /* rain on dark walls, not one or the other */
        CHECK(rain_heads(&rm.s[0]) == 2);
        {                                                                /* the cat: it is hit, it turns its head, its eyes glow when it looks at the camera */
            struct mcat ct;
            float cam[3] = { 0.0f, 1.55f, 1.6f }, ld[3] = { 0.0f, 0.7f, 0.7f }, lc[3] = { 255.0f, 230.0f, 180.0f };
            int n = 0, glowing = 0, away = 0;
            float ymin = 9.0f, ymax = -9.0f;
            for (float t = 0.0f; t < 240.0f; t += 0.1f) {
                mcat_pose(&ct, t, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                n++;
                glowing += ct.glow > 0.5f;
                away += ct.glow < 0.01f;
                ymin = fminf(ymin, ct.head_yaw);
                ymax = fmaxf(ymax, ct.head_yaw);
                CHECK(ct.glow <= 1.0f && (ct.glow < 0.5f || ct.look > 0.9f));        /* a glow means the head really points at the camera */
            }
            CHECK(glowing > n / 10 && glowing < n * 3 / 4 && away > n / 5);            /* it does look at us now and then, and elsewhere the rest of the time */
            CHECK(ymax - ymin > 1.0f);                                                /* the head turns */
            mcat_pose(&ct, 12.0f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
            float chest[3] = { ct.pos[0] + ct.scale * 0.25f * ct.sy, ct.pos[1] + ct.scale * 0.25f, ct.pos[2] + ct.scale * 0.25f * ct.cy }, dn[3], rgb[3] = { 12.0f, 34.0f, 56.0f };
            float len = sqrtf((chest[0] - cam[0]) * (chest[0] - cam[0]) + (chest[1] - cam[1]) * (chest[1] - cam[1]) + (chest[2] - cam[2]) * (chest[2] - cam[2]));
            for (int i = 0; i < 3; i++)
                dn[i] = (chest[i] - cam[i]) / len;
            CHECK(mcat_shade(&ct, cam, dn, 30.0f, 0.001f, rgb) && (rgb[0] != 12.0f || rgb[1] != 34.0f));        /* a ray at its chest meets it */
            rgb[0] = 12.0f; rgb[1] = 34.0f; rgb[2] = 56.0f;
            CHECK(mcat_shade(&ct, cam, dn, len - 0.5f, 0.001f, rgb) == false && rgb[1] == 34.0f);            /* ... not when something nearer was hit first */
            float up[3] = { 0.0f, 1.0f, 0.0f };
            CHECK(!mcat_shade(&ct, cam, up, 30.0f, 0.001f, rgb));                                             /* ... and a ray at the ceiling misses it */
            CHECK(mcat_floor_shade(&ct, ct.pos[0], ct.pos[2]) < 0.5f && mcat_floor_shade(&ct, -2.0f, 1.0f) == 1.0f);   /* its shadow */
            {                                                                   /* Tom's day: sits, stands up and walks, sits elsewhere, lies down, walks back */
                float cyc = mcat_cycle(), maxlie = 0.0f, maxwalk = 0.0f, xmin = 99.0f, xmax = -99.0f, tlie = 0.0f, twalk = 0.0f, tw0 = -1.0f, tw1 = 0.0f, maxrate = 0.0f;
                struct mcat_state prev = { 0 };
                for (float t = 0.0f; t < cyc; t += 0.25f) {
                    struct mcat d;
                    mcat_pose(&d, t, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                    CHECK(d.lie == 0.0f || d.stand == 0.0f);                                   /* never lying and standing at once */
                    if (d.lie > maxlie) { maxlie = d.lie; tlie = t; }
                    if (d.walk > maxwalk) maxwalk = d.walk;
                    if (d.walk > 0.99f && (tw0 < 0.0f || t - tw1 < 1.0f)) {            /* (the first walk: A to B) */
                        if (tw0 < 0.0f) tw0 = t;
                        tw1 = t;
                    }
                    struct mcat_state cur;
                    mcat_state(t, &cur);
                    if (t > 0.0f) {                                                            /* how fast the body turns: only while he walks, and smoothly */
                        float dyaw = fmodf(cur.yaw - prev.yaw + 9.4247780f, 6.2831853f) - 3.1415927f;
                        if (fabsf(dyaw) / 0.25f > maxrate)
                            maxrate = fabsf(dyaw) / 0.25f;
                        if (cur.walk < 0.01f && prev.walk < 0.01f)
                            CHECK(fabsf(dyaw) < 1e-4f);                                       /* never turns on the spot */
                    }
                    prev = cur;
                    xmin = fminf(xmin, d.pos[0]);
                    xmax = fmaxf(xmax, d.pos[0]);
                }
                twalk = 0.5f * (tw0 + tw1);
                CHECK(maxlie > 0.99f && maxwalk > 0.95f && xmax - xmin > 1.2f && tw0 > 0.0f);
                CHECK(maxrate < 0.95f);                                                          /* the body never turns faster than about a radian a second (a run) */               /* he lies down, he walks, and he goes somewhere */
                struct mcat w0, w1, home;
                mcat_pose(&home, cyc, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                mcat_pose(&ct, 0.0f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                {
                    struct mcat_state q0 = { 0 };
                    int moves = 0, runs = 0, hops = 0;
                    for (float t = 0.0f; t < 12.0f * cyc; t += 0.1f) {
                        struct mcat_state s2;
                        mcat_state(t, &s2);
                        CHECK(s2.z > -5.0f && s2.z < 5.7f && fabsf(s2.x) < 3.95f);                          /* the next cycle goes on where this one ended, and he stays in the area whatever the day brings */
                        if (t > 0.0f) {
                            float dy = fmodf(fmodf(s2.yaw - q0.yaw, 6.2831853f) + 9.4247780f, 6.2831853f) - 3.1415927f;
                            CHECK(fabsf(dy) / 0.1f < 1.1f);                                          /* he never whirls round, over twelve cycles of random days */
                            CHECK(s2.walk > 0.01f || q0.walk > 0.01f || fabsf(dy) < 1e-4f);         /* ... nor turns on the spot */
                            moves += s2.walk > 0.5f && q0.walk <= 0.5f;
                            runs += s2.run > 0.5f && q0.run <= 0.5f;
                            hops += s2.crouch > 0.5f && q0.crouch <= 0.5f;
                        }
                        q0 = s2;
                    }
                    CHECK(moves > 12 && runs > 2 && hops > 5);                                      /* the random days have walks, runs and hops in them */
                }
                float zlo = 99.0f, zhi = -99.0f;
                for (uint32_t sd = 1; sd <= 6; sd++) {                                              /* days of their own (a seed each): Tom walks about from the start, on the whole floor */
                    mcat_set_seed(sd);
                    int walks = 0;
                    struct mcat_state q0 = { 0 };
                    for (float t = 0.0f; t < 4.0f * cyc; t += 0.2f) {
                        struct mcat_state s2;
                        mcat_state(t, &s2);
                        CHECK(s2.z > -5.0f && s2.z < 5.7f && fabsf(s2.x) < 3.95f);                          /* (inside the room, off the walls) */
                        zlo = fminf(zlo, s2.z);
                        zhi = fmaxf(zhi, s2.z);
                        walks += s2.walk > 0.5f && q0.walk <= 0.5f;
                        q0 = s2;
                    }
                    CHECK(walks > 4);
                }
                CHECK(zlo < -2.0f && zhi > 3.0f);                                                   /* he uses the whole length of the room, not just the part by the window */
                mcat_set_seed(0);
                {
                    struct mcat_state e0, e1;
                    mcat_state(cyc * 3.0f - 0.02f, &e0);
                    mcat_state(cyc * 3.0f + 0.02f, &e1);
                    CHECK(fabsf(e0.x - e1.x) < 0.01f && fabsf(e0.z - e1.z) < 0.01f);                        /* (no jump at the end of a cycle) */
                }
                mcat_pose(&w0, twalk, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                mcat_pose(&w1, twalk + 0.3f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                CHECK(w0.stand > 0.99f && fabsf(w1.pos[0] - w0.pos[0]) + fabsf(w1.pos[2] - w0.pos[2]) > 0.05f);       /* the body moves ... */
                CHECK(fabsf(w1.tube[1].p[2][2] - w0.tube[1].p[2][2]) > 0.02f || fabsf(w1.tube[2].p[2][2] - w0.tube[2].p[2][2]) > 0.02f);   /* ... and so do the paws */
                CHECK(w0.neck[1] > ct.neck[1] - 0.1f && w0.tube[0].p[7][1] > 0.5f);                  /* standing, the tail is up */
                struct mcat lying;
                mcat_pose(&lying, tlie, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                CHECK(ct.lie == 0.0f && lying.lie > 0.99f && lying.neck[1] < ct.neck[1] - 0.15f);
                float low[3] = { lying.pos[0] + lying.scale * 0.12f * lying.sy, lying.pos[1] + lying.scale * 0.12f, lying.pos[2] + lying.scale * 0.12f * lying.cy };
                float dl = sqrtf((low[0] - cam[0]) * (low[0] - cam[0]) + (low[1] - cam[1]) * (low[1] - cam[1]) + (low[2] - cam[2]) * (low[2] - cam[2]));
                for (int i = 0; i < 3; i++)
                    dn[i] = (low[i] - cam[i]) / dl;
                rgb[0] = 12.0f; rgb[1] = 34.0f; rgb[2] = 56.0f;
                CHECK(mcat_shade(&lying, cam, dn, 30.0f, 0.001f, rgb) && (rgb[0] != 12.0f || rgb[1] != 34.0f));      /* a ray at its low back meets it */
                CHECK(mcat_floor_shade(&lying, lying.pos[0], lying.pos[2]) < 0.4f);                                  /* and it casts a shadow, too */
                {                                                                                  /* lying, the tail is somewhere else every 14 seconds (and always on the floor) */
                    float seen[5][2];
                    int distinct = 0;
                    for (int k = 0; k < 4; k++) {
                        struct mcat lt;
                        mcat_pose(&lt, tlie - 6.0f + 14.0f * (float)k + 5.5f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                        CHECK(lt.lie > 0.9f && lt.tube[0].p[7][1] < 0.2f);
                        seen[k][0] = lt.tube[0].p[7][0];
                        seen[k][1] = lt.tube[0].p[7][2];
                        for (int j = 0; j < k; j++)
                            distinct += fabsf(seen[j][0] - seen[k][0]) + fabsf(seen[j][1] - seen[k][1]) > 0.08f;
                    }
                    CHECK(distinct >= 3);
                }
            }
            {                                                                   /* Tom's meow: made in code, a voice of its own every time, and heard only when he looks at the camera */
                static int16_t m1[LM_MEOW_MAX], m2[LM_MEOW_MAX];
                size_t n1 = lm_meow_render(m1, LM_MEOW_MAX, 1), n2 = lm_meow_render(m2, LM_MEOW_MAX, 2);
                int peak = 0, diff = 0;
                for (size_t i = 0; i < n1; i++)
                    peak = abs(m1[i]) > peak ? abs(m1[i]) : peak;
                for (size_t i = 0; i < n1 && i < n2; i++)
                    diff += m1[i] != m2[i];
                CHECK(n1 > LM_MEOW_RATE / 2 && n1 < LM_MEOW_MAX && n2 > LM_MEOW_RATE / 2 && n2 < LM_MEOW_MAX);        /* a meow is a little over half a second */
                CHECK(peak > 3000 && peak < 20000 && abs(m1[0]) < 200 && abs(m1[n1 - 1]) < 200);                     /* heard, not loud, starts and ends softly */
                CHECK(diff > (int)n1 / 2);                                                                              /* another seed, another meow */
                int count = 0, edges = 0;
                float last = -100.0f, gprev = 0.0f;
                rm.meow = true;
                rm.glow_prev = 0.0f;
                rm.meow_last = -100.0f;
                for (float t = 0.0f; t < 3.0f * 360.0f; t += 0.1f) {
                    rm.t = t;
                    struct cam c3 = cam_at(t);
                    float co3[3] = { c3.ox, c3.oy, c3.oz };
                    struct mcat g3;
                    mcat_pose(&g3, t, co3, rm.catg, MCAT_GLYPHS, ld, lc, 0.0f);
                    if (g3.glow > 0.6f && gprev <= 0.6f && t - last >= 1.5f)
                        edges++;                                                                                        /* every look at the camera... */
                    gprev = g3.glow;
                    if (meow_due(&rm)) {
                        CHECK(t - last >= 1.4f);                                                                       /* ...no two meows on top of each other */
                        last = t;
                        count++;
                    }
                }
                CHECK(count >= 3 && count == edges);                                                                   /* ...is a meow */
                rm.meow = false;
                rm.meow_last = -100.0f;
                for (float t = 0.0f; t < 400.0f; t += 0.1f) {
                    rm.t = t;
                    CHECK(!meow_due(&rm));                                                                              /* off: silent */
                }
                rm.t = 0.0f;
            }
            mcat_pose(&ct, 12.0f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
            struct mcat c2;
            mcat_pose(&c2, 12.0f, cam, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
            CHECK(c2.glow == ct.glow && c2.head_yaw == ct.head_yaw);                  /* the same time, the same pose */
        }
        {                                                                /* the turtle: always at a safe distance from Tom, inside the room, swimming smoothly, heading where it goes */
            float ld[3] = { 0.0f, 0.7f, 0.7f }, lc[3] = { 255.0f, 230.0f, 180.0f };
            static const uint32_t seeds[4] = { 0u, 1u, 7u, 12345u };
            for (int si = 0; si < 4; si++) {
                mcat_set_seed(seeds[si]);
                mturtle_set_seed(seeds[si]);
                float dmin = 1e9f, stepmax = 0.0f, vmin = 1e9f, vmax = 0.0f, prev[3] = { 0 }, prev2[3] = { 0 }, ymin = 9.0f, ymax = -9.0f;
                int inside = 0, total = 0, headed = 0, bubbles = 0, seen = 0, fast = 0, low = 0, still = 0, hin = 0, hout = 0, allin = 0, lowfast = 0, moving = 0;
                for (float t = 0.0f; t < 4.0f * 360.0f; t += 0.25f) {
                    float p[3], tc[3];
                    mturtle_where(t, p);
                    mturtle_tom_centre(t, tc);
                    float d = sqrtf((p[0] - tc[0]) * (p[0] - tc[0]) + (p[1] - tc[1]) * (p[1] - tc[1]) + (p[2] - tc[2]) * (p[2] - tc[2]));
                    dmin = fminf(dmin, d);
                    inside += fabsf(p[0]) <= 3.501f && p[1] >= 0.049f && p[1] <= 2.551f && p[2] >= -4.651f && p[2] <= 5.251f;
                    ymin = fminf(ymin, p[1]);
                    ymax = fmaxf(ymax, p[1]);
                    if (total > 0) {
                        float st = sqrtf((p[0] - prev[0]) * (p[0] - prev[0]) + (p[1] - prev[1]) * (p[1] - prev[1]) + (p[2] - prev[2]) * (p[2] - prev[2]));
                        stepmax = fmaxf(stepmax, st);
                        if (p[1] > 0.2f && prev[1] > 0.2f)
                            vmin = fminf(vmin, st / 0.25f);                              /* (it lies still on the floor) */
                        vmax = fmaxf(vmax, st / 0.25f);
                        fast += st / 0.25f > 0.8f;
                    }
                    memcpy(prev2, prev, sizeof(prev2));
                    memcpy(prev, p, sizeof(prev));
                    total++;
                    struct mturtle tu;
                    mturtle_pose(&tu, t, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
                    bubbles += tu.nbub > 0;
                    low += p[1] < 0.2f;
                    still += p[1] < 0.1f && total > 1 && sqrtf((p[0] - prev2[0]) * (p[0] - prev2[0]) + (p[2] - prev2[2]) * (p[2] - prev2[2])) < 0.002f;
                    hin += tu.head_in > 0.95f;
                    hout += tu.hind_in < -0.95f;
                    allin += tu.head_in > 0.95f && tu.fore_in > 0.95f && tu.hind_in > 0.95f;
                    lowfast += p[1] < 0.1f && tu.stroke > 0.05f;
                    float v[3], q[3];
                    mturtle_where(t + 0.4f, q);
                    v[0] = q[0] - p[0]; v[2] = q[2] - p[2];
                    float vl = sqrtf(v[0] * v[0] + v[2] * v[2]), fx = tu.m[2], fz = tu.m[8], fl = sqrtf(fx * fx + fz * fz);
                    moving += vl > 0.02f;
                    headed += vl > 0.02f && fl > 0.1f && (v[0] * fx + v[2] * fz) / (vl * fl) > 0.9f;
                    struct cam cm = cam_at(t);                                                /* is it in the picture (a 62 degree view, 16 : 9)? */
                    float vx = p[0] - cm.ox, vy = p[1] - cm.oy, vz = p[2] - cm.oz;
                    float zc = vx * cm.fx + vy * cm.fy + vz * cm.fz, xc = vx * cm.rx + vz * cm.rz, yc = vx * cm.ux + vy * cm.uy + vz * cm.uz;
                    float th = tanf(0.5f * 62.0f * 3.14159265f / 180.0f);
                    seen += zc > 0.5f && fabsf(yc / zc) < th * 0.92f && fabsf(xc / zc) < th * 16.0f / 9.0f * 0.92f;
                }
                CHECK(dmin >= MTURTLE_SAFE - 0.02f);                                           /* never nearer to Tom than the safe distance */
                CHECK(inside == total);                                                         /* inside the room, clear of the walls, the window and the camera */
                CHECK(stepmax < 0.7f && vmin > 0.02f && vmax < 2.6f && fast < total / 12);     /* swims: no jumps, never stands still, flees at Tom's own pace only when he runs at it */
                CHECK(ymin < 0.1f && ymax > 1.9f);                                              /* it rises and sinks, down to the floor */
                CHECK(low > total / 25 && low < total * 2 / 5);                                 /* it rests on the floor a good part of the time, not all of it */
                CHECK(still > low / 4 && lowfast < 4);                                         /* and lies still there, without paddling (a sample or two at the moment of landing may still stroke) */
                CHECK(hin > 8 && hout > 8 && allin > 8);                                        /* head in, hind legs out and everything in all happen */                                              /* it rises and sinks */
                CHECK(headed > moving * 9 / 10);                                                 /* it swims head first */
                CHECK(bubbles > total / 5 && bubbles < total * 4 / 5);                          /* it lets bubbles go now and then, not all the time */
                CHECK(seen > total / 4);                                                        /* and the camera sees it a good part of the time (the room is 12 m long now, the camera looks one way) */
            }
            mcat_set_seed(0);
            mturtle_set_seed(0);
            struct mturtle a1, a2;
            mturtle_pose(&a1, 30.0f, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
            mturtle_pose(&a2, 30.0f, rm.catg, MCAT_GLYPHS, ld, lc, 1.0f);
            CHECK(a1.n == a2.n && a1.yaw == a2.yaw && a1.pos[0] == a2.pos[0] && a1.prim[5].c[1] == a2.prim[5].c[1]);   /* the same time, the same pose */
            CHECK(a1.n > 20 && a1.n <= MTURTLE_PRIMS);
            float o[3] = { 0.0f, 1.55f, 0.9f }, dn[3] = { a1.centre[0] - o[0], a1.centre[1] - o[1], a1.centre[2] - o[2] }, rgb[3] = { 12.0f, 34.0f, 56.0f };
            float dl = sqrtf(dn[0] * dn[0] + dn[1] * dn[1] + dn[2] * dn[2]);
            dn[0] /= dl; dn[1] /= dl; dn[2] /= dl;
            CHECK(mturtle_shade(&a1, o, dn, 30.0f, 0.001f, rgb) && (rgb[0] != 12.0f || rgb[1] != 34.0f));       /* a ray at its middle meets it */
            rgb[0] = 12.0f; rgb[1] = 34.0f; rgb[2] = 56.0f;
            CHECK(!mturtle_shade(&a1, o, dn, dl - 1.0f, 0.001f, rgb) && rgb[1] == 34.0f);                       /* ... not when something nearer was hit first */
            float up[3] = { 0.0f, 1.0f, 0.0f };
            CHECK(!mturtle_shade(&a1, (float[3]){ 0.0f, 2.9f, 5.0f }, up, 30.0f, 0.001f, rgb));              /* ... and a ray along the ceiling misses it */
            for (int i = 0; i < 9; i++) {                                                           /* the axes of its frame are a rotation */
                float dot = 0.0f;
                int ci = i / 3, cj = i % 3;
                for (int k = 0; k < 3; k++)
                    dot += a1.m[k * 3 + ci] * a1.m[k * 3 + cj];
                CHECK(fabsf(dot - (ci == cj ? 1.0f : 0.0f)) < 1e-3f);
            }
        }
        room_free(&rm);
    }
    free(r.glyph); free(r.bright); free(r.col);
    free(s1.glyph); free(s1.bright); free(s1.col);
    free(s2.glyph); free(s2.bright); free(s2.col);
    if (selftest_fail)
        return 1;
    puts("mellagui-matrix selftest ok");
    return 0;
}

/* ---- main ------------------------------------------------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    wlwin_hidpi();                      /* the picture is made for the screen's own pixels */
    lm_theme_load_env();
    struct app a = { 0 };
    a.rain.speed_pct = 100;
    a.rain.rng = (uint64_t)lm_mono_ms() * 2654435761u + (uint64_t)getpid() + 1;
    bool selftest_only = false;
    const char *bench = NULL;
    bool at_given = false, seed_given = false;
    const char *meow_wav = NULL;
    bool sun_set = false;                                                 /* --sun was given */
    bool weather_set = false;                                             /* --weather was given */
    a.rain.density = 260;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--selftest")) {
            selftest_only = true;
        } else if (!strcmp(argv[i], "--windowed")) {
            a.windowed = true;
        } else if (!strcmp(argv[i], "--flat")) {
            a.flat = true;
        } else if (!strcmp(argv[i], "--at") && i + 1 < argc) {
            double at = atof(argv[++i]);                                        /* (a macro would evaluate argv[++i] several times) */
            a.room.t = (float)LM_CLAMP(at, 0.0, 100000.0);
            at_given = true;
        } else if (!strcmp(argv[i], "--no-cat")) {
            a.room.no_cat = true;
        } else if (!strcmp(argv[i], "--no-turtle")) {
            a.room.no_turtle = true;
        } else if (!strcmp(argv[i], "--meow")) {
            a.room.meow = true;
        } else if (!strcmp(argv[i], "--meow-wav") && i + 1 < argc) {          /* writes one meow (seed from --seed) as a WAV file and ends: to listen to it, and the tests */
            meow_wav = argv[++i];
        } else if (!strcmp(argv[i], "--density") && i + 1 < argc) {
            int dens = atoi(argv[++i]);
            a.rain.density = LM_CLAMP(dens, 50, 300);
        } else if (!strcmp(argv[i], "--time") && i + 1 < argc) {              /* the time of day the window shows: HH:MM, standing still */
            int hh = 0, mm = 0;
            if (sscanf(argv[++i], "%d:%d", &hh, &mm) != 2 || hh < 0 || hh > 23 || mm < 0 || mm > 59) {
                fprintf(stderr, "mellagui-matrix: --time wants HH:MM\n");
                return 2;
            }
            a.room.minutes = (float)(hh * 60 + mm);
            a.room.fixed = true;
        } else if (!strcmp(argv[i], "--sun") && i + 1 < argc) {               /* when the sun rises and sets: HH:MM,HH:MM, auto (today's, from the place) or none */
            const char *v = argv[++i];
            int h1, m1, h2, m2;
            sun_set = true;
            if (!strcmp(v, "auto")) {
                a.room.sun_auto = true;
            } else if (!strcmp(v, "none")) {
                a.room.sun_auto = false;
            } else if (sscanf(v, "%d:%d,%d:%d", &h1, &m1, &h2, &m2) == 4 && h1 >= 0 && h1 < 24 && h2 >= 0 && h2 < 24 && m1 >= 0 && m1 < 60 && m2 >= 0 && m2 < 60 &&
                       h1 * 60 + m1 > 0 && h2 * 60 + m2 > h1 * 60 + m1 + 60) {
                a.room.rise = h1 * 60 + m1;
                a.room.set = h2 * 60 + m2;
            } else {
                fprintf(stderr, "mellagui-matrix: --sun wants HH:MM,HH:MM (sunrise, sunset), auto or none\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--weather") && i + 1 < argc) {           /* the weather behind the window: auto (the weather program's), none, or ICON[,STRENGTH[,TEMP[,WIND]]] */
            const char *v = argv[++i];
            weather_set = true;
            if (!strcmp(v, "auto")) {
                a.room.wx_auto = true;
            } else if (!strcmp(v, "none")) {
                a.room.wx_auto = false;
            } else if (!wx_parse(&a.room.sky.w, v)) {
                fprintf(stderr, "mellagui-matrix: --weather wants auto, none or a kind (clear, few, partly, cloudy, shower, rain, snowshower, snow, sleet, blizzard, hail, thunder, fog, glaze), then ,STRENGTH,TEMP,WIND\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--clock-speed") && i + 1 < argc) {      /* the day passes faster: this many minutes a second (to look at the sky) */
            double spd = atof(argv[++i]);                                       /* (a macro would evaluate argv[++i] several times) */
            a.room.clock_speed = (float)LM_CLAMP(spd, 0.0, 1440.0);
        } else if (!strcmp(argv[i], "--bench") && i + 1 < argc) {
            bench = argv[++i];
        } else if (!strcmp(argv[i], "--speed") && i + 1 < argc) {
            int pct = atoi(argv[++i]);
            a.rain.speed_pct = LM_CLAMP(pct, 25, 400);
        } else if (!strcmp(argv[i], "--seed") && i + 1 < argc) {
            a.rain.rng = (uint64_t)atoll(argv[++i]) * 2654435761u + 1;
            seed_given = true;
        } else {
            fprintf(stderr, "usage: mellagui-matrix [--windowed] [--flat] [--no-cat] [--no-turtle] [--meow] [--meow-wav FILE] [--at SECONDS] [--density PERCENT] [--time HH:MM] [--sun HH:MM,HH:MM|auto|none] [--weather auto|none|KIND[,STRENGTH,TEMP,WIND]] [--clock-speed MIN_PER_S] [--speed PERCENT] [--seed N] [--bench WxH] [--selftest]\n");
            return 2;
        }
    }
    {                                                                   /* Tom's day: the same script for --at / --bench / the selftest (tests), else a day of its own every time */
        bool fixed_day = bench || selftest_only || at_given;
        uint32_t cs = (uint32_t)(a.rain.rng >> 8) ^ (seed_given ? 0u : (uint32_t)time(NULL) * 2654435761u ^ (uint32_t)getpid());
        mcat_set_seed(fixed_day ? 0u : (cs ? cs : 1u));
        mturtle_set_seed(fixed_day ? 0u : (cs ? (cs ^ 0x5bd1e995u) : 3u));
    }
    if (meow_wav)
        return lm_meow_write_wav(meow_wav, seed_given ? (uint32_t)(a.rain.rng >> 8) : 1u) ? 0 : 1;
    make_set(&a.rain);
    if (!sun_set)                                                         /* the real clock gets the real sun; a fixed or fast clock the model's 06:00 / 18:00 */
        a.room.sun_auto = !a.room.fixed && a.room.clock_speed <= 0.0f;
    if (!weather_set)                                                     /* ... and the real weather (the pictures of a fixed time stay the same) */
        a.room.wx_auto = !a.room.fixed && a.room.clock_speed <= 0.0f;
    if (selftest_only)
        return selftest();
    long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
    a.threads = (int)LM_CLAMP(ncpu, 1, 4);
    if (!a.flat) {
        if (!room_init(&a.room, a.rain.rng, a.rain.speed_pct, a.rain.density)) {
            fprintf(stderr, "mellagui-matrix: out of memory\n");
            return 1;
        }
    }
    if (bench) {
        int bw = 1920, bh = 1080;
        sscanf(bench, "%dx%d", &bw, &bh);
        uint32_t *buf = malloc((size_t)bw * (size_t)bh * 4);
        if (!buf || a.flat)
            return 1;
        int64_t t0 = lm_mono_ms();
        int n = 20;
        for (int i = 0; i < n; i++) {
            room_step(&a.room);
            room_render(&a.room, buf, bw, bh, bw, a.threads);
        }
        printf("%dx%d: %.1f ms a frame on %d threads\n", bw, bh, (double)(lm_mono_ms() - t0) / n, a.threads);
        if (getenv("MELLAGUI_MATRIX_PPM")) {
            FILE *f = fopen(getenv("MELLAGUI_MATRIX_PPM"), "wb");
            if (f) {
                fprintf(f, "P6\n%d %d\n255\n", bw, bh);
                for (size_t i = 0; i < (size_t)bw * (size_t)bh; i++) {
                    uint8_t rgb[3] = { (uint8_t)(buf[i] >> 16), (uint8_t)(buf[i] >> 8), (uint8_t)buf[i] };
                    fwrite(rgb, 1, 3, f);
                }
                fclose(f);
            }
        }
        return 0;
    }

    static const struct wlwin_ops ops = { .paint = paint, .pointer = pointer_event, .keyboard = keyboard_event };
    if (wlwin_connect(&a.win, "mellagui-matrix", &ops, &a) < 0)
        return 1;
    a.win.want_fullscreen = !a.windowed;
    if (wlwin_open(&a.win, N_("Matrix"), "mellagui.matrix", 960, 540, 160, 100) < 0)
        return 1;
    a.last_ms = lm_mono_ms();
    a.win.redraw = true;
    int undrawn = 0;                                                  /* steps since the last picture was asked for */
    while (wlwin_step(&a.win, TICK_MS)) {
        int64_t now = lm_mono_ms();
        int ticks = 0;
        while (now - a.last_ms >= TICK_MS && ticks < 4) {            /* keep the speed when a frame took long, but never run far behind */
            if (a.flat)
                rain_step(&a.rain);
            else
                room_step(&a.room);
            a.last_ms += TICK_MS;
            ticks++;
        }
        if (now - a.last_ms >= TICK_MS * 4)
            a.last_ms = now;
        undrawn += ticks;
        if (undrawn >= (a.flat ? 1 : ROOM_TICKS)) {
            a.win.redraw = true;
            undrawn = 0;
        }
    }
    wlwin_destroy(&a.win);
    if (a.room.ready)
        room_free(&a.room);
    free(a.scratch);
    free(a.rain.glyph);
    free(a.rain.bright);
    free(a.rain.col);
    return 0;
}
