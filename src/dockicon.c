/*
 * The dock's built-in icons. See dockicon.h. Everything works in units of the disc radius (the disc is the unit circle, y points down)
 * and every glyph is a signed distance: negative inside. The edge is anti-aliased over one pixel (`px` units wide).
 */
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

#include "dockicon.h"
#include "metrics.h"
#include "theme.h"

static const struct { const char *name; uint32_t color; } icons[LM_DOCKICON_COUNT] = {
    [LM_DOCKICON_GENERIC] = { "generic", 0 },
    [LM_DOCKICON_TERMINAL] = { "terminal", 0 },
    [LM_DOCKICON_CALCULATOR] = { "calculator", 0 },
    [LM_DOCKICON_FILES] = { "files", 0 },
    [LM_DOCKICON_EDITOR] = { "editor", 0 },
    [LM_DOCKICON_IMAGES] = { "images", 0 },
    [LM_DOCKICON_SETTINGS] = { "settings", 0 },
    [LM_DOCKICON_CODE] = { "code", 0 },
    [LM_DOCKICON_WEB] = { "web", 0 },
    [LM_DOCKICON_RUN] = { "run", 0 },
    [LM_DOCKICON_LAUNCHER] = { "launcher", 0 },
    [LM_DOCKICON_CAMERA] = { "camera", 0 },
    [LM_DOCKICON_RECORD] = { "record", 0 },
    [LM_DOCKICON_MONITOR] = { "monitor", 0 },
    [LM_DOCKICON_OVERVIEW] = { "overview", 0 },
    [LM_DOCKICON_KEYBOARD] = { "keyboard", 0 },
    [LM_DOCKICON_BELL] = { "bell", 0 },
    [LM_DOCKICON_BLUETOOTH] = { "bluetooth", 0 },
    [LM_DOCKICON_SHOT] = { "shot", 0 },
    [LM_DOCKICON_DISK] = { "disk", 0 },
    [LM_DOCKICON_TIMER] = { "timer", 0 },
    [LM_DOCKICON_NOTE] = { "note", 0 },
    [LM_DOCKICON_HOME] = { "home", 0 },
    [LM_DOCKICON_ARCHIVE] = { "archive", 0 },
    [LM_DOCKICON_PAINT] = { "paint", 0 },
    [LM_DOCKICON_DISPLAY] = { "display", 0 },
    [LM_DOCKICON_CARDS] = { "cards", 0 },
    [LM_DOCKICON_MAHJONG] = { "mahjong", 0 },
    [LM_DOCKICON_CRATE] = { "crate", 0 },
    [LM_DOCKICON_REVERSI] = { "reversi", 0 },
    [LM_DOCKICON_TV] = { "tv", 0 },
    [LM_DOCKICON_WEATHER] = { "weather", 0 },
    [LM_DOCKICON_MUSIC] = { "music", 0 },
    [LM_DOCKICON_PHOTOS] = { "photos", 0 },
    [LM_DOCKICON_DRAUGHTS] = { "draughts", 0 },
    [LM_DOCKICON_GOMOKU] = { "gomoku", 0 },
    [LM_DOCKICON_SYNTH] = { "synth", 0 },
    [LM_DOCKICON_EQUALIZER] = { "equalizer", 0 },
    [LM_DOCKICON_STOCKS] = { "stocks", 0 },
    [LM_DOCKICON_MAIL] = { "mail", 0 },
    [LM_DOCKICON_SCANNER] = { "scanner", 0 },
    [LM_DOCKICON_PAW] = { "paw", 0 },
    [LM_DOCKICON_LADDER] = { "ladder", 0 },
    [LM_DOCKICON_BLOCKS] = { "blocks", 0 },
    [LM_DOCKICON_CHESS] = { "chess", 0 },
    [LM_DOCKICON_CUBE] = { "cube", 0 },
    [LM_DOCKICON_MOUSE] = { "mouse", 0 },
    [LM_DOCKICON_CAT] = { "cat", 0 },
    [LM_DOCKICON_CCTV] = { "cctv", 0 },
    [LM_DOCKICON_SERVER] = { "server", 0 },
    [LM_DOCKICON_GADGETS] = { "gadgets", 0 },
    [LM_DOCKICON_EYE] = { "eye", 0 },
    [LM_DOCKICON_SPEAKER] = { "speaker", 0 },
    [LM_DOCKICON_BOLT] = { "bolt", 0 },
};

/* The disc colour of a built-in icon: the palette's icon-* colours. */
static uint32_t icon_color(int kind)
{
    switch (kind) {
    case LM_DOCKICON_TERMINAL: return lm_theme.icon_terminal;
    case LM_DOCKICON_CALCULATOR: return lm_theme.icon_calculator;
    case LM_DOCKICON_FILES: return lm_theme.icon_files;
    case LM_DOCKICON_EDITOR: return lm_theme.icon_editor;
    case LM_DOCKICON_IMAGES: return lm_theme.icon_images;
    case LM_DOCKICON_SETTINGS: return lm_theme.icon_settings;
    case LM_DOCKICON_CODE: return lm_theme.icon_code;
    case LM_DOCKICON_WEB: return lm_theme.icon_web;
    case LM_DOCKICON_RUN: return lm_theme.icon_run;
    case LM_DOCKICON_LAUNCHER: return lm_theme.icon_launcher;
    case LM_DOCKICON_CAMERA: return lm_theme.icon_camera;
    case LM_DOCKICON_RECORD: return lm_theme.icon_record;
    case LM_DOCKICON_MONITOR: return lm_theme.icon_monitor;
    case LM_DOCKICON_OVERVIEW: return lm_theme.icon_overview;
    case LM_DOCKICON_KEYBOARD: return lm_theme.icon_keyboard;
    case LM_DOCKICON_BELL: return lm_theme.icon_bell;
    case LM_DOCKICON_BLUETOOTH: return lm_theme.icon_bluetooth;
    case LM_DOCKICON_SHOT: return lm_theme.icon_shot;
    case LM_DOCKICON_DISK: return lm_theme.icon_disk;
    case LM_DOCKICON_TIMER: return lm_theme.icon_timer;
    case LM_DOCKICON_NOTE: return lm_theme.icon_note;
    case LM_DOCKICON_HOME: return lm_theme.icon_home;
    case LM_DOCKICON_ARCHIVE: return lm_theme.icon_archive;
    case LM_DOCKICON_PAINT: return lm_theme.icon_paint;
    case LM_DOCKICON_CARDS: return lm_theme.icon_cards;
    case LM_DOCKICON_MAHJONG: return lm_theme.icon_mahjong;
    case LM_DOCKICON_CRATE: return lm_theme.icon_crate;
    case LM_DOCKICON_REVERSI: return lm_theme.icon_reversi;
    case LM_DOCKICON_TV: return lm_theme.icon_tv;
    case LM_DOCKICON_WEATHER: return lm_theme.icon_weather;
    case LM_DOCKICON_MUSIC: return lm_theme.icon_music;
    case LM_DOCKICON_PHOTOS: return lm_theme.icon_photos;
    case LM_DOCKICON_DRAUGHTS: return lm_theme.icon_draughts;
    case LM_DOCKICON_GOMOKU: return lm_theme.icon_gomoku;
    case LM_DOCKICON_SYNTH: return lm_theme.icon_synth;
    case LM_DOCKICON_EQUALIZER: return lm_theme.icon_equalizer;
    case LM_DOCKICON_STOCKS: return lm_theme.icon_stocks;
    case LM_DOCKICON_MAIL: return lm_theme.icon_mail;
    case LM_DOCKICON_SCANNER: return lm_theme.icon_scanner;
    case LM_DOCKICON_PAW: return lm_theme.icon_paw;
    case LM_DOCKICON_LADDER: return lm_theme.icon_ladder;
    case LM_DOCKICON_MOUSE: return lm_theme.icon_mouse;
    case LM_DOCKICON_DISPLAY: return lm_theme.icon_display;
    case LM_DOCKICON_BLOCKS: return lm_theme.icon_blocks;
    case LM_DOCKICON_CHESS: return lm_theme.icon_chess;
    case LM_DOCKICON_CUBE: return lm_theme.icon_cube;
    case LM_DOCKICON_CAT: return lm_theme.icon_cat;
    case LM_DOCKICON_CCTV: return lm_theme.icon_cctv;
    case LM_DOCKICON_SERVER: return lm_theme.icon_server;
    case LM_DOCKICON_GADGETS: return lm_theme.icon_overview;
    case LM_DOCKICON_EYE: return lm_theme.icon_bluetooth;
    case LM_DOCKICON_SPEAKER: return lm_theme.icon_music;
    case LM_DOCKICON_BOLT: return lm_theme.icon_note;
    default: return lm_theme.icon_generic;
    }
}

const char *lm_dockicon_name(int kind)
{
    return kind >= 0 && kind < LM_DOCKICON_COUNT ? icons[kind].name : NULL;
}

int lm_dockicon_by_name(const char *name)
{
    for (int i = 0; i < LM_DOCKICON_COUNT; i++)
        if (!strcasecmp(icons[i].name, name))
            return i;
    return -1;
}

int lm_dockicon_guess(const char *entry_name)
{
    static const struct { const char *part; int kind; } hints[] = {
        { "mellagui-cellar", LM_DOCKICON_MOUSE }, { "tom's cellar", LM_DOCKICON_MOUSE }, { "gadget", LM_DOCKICON_GADGETS }, { "server", LM_DOCKICON_SERVER }, { "mellagui-tom", LM_DOCKICON_CAT }, { "mellagui-hop", LM_DOCKICON_PAW }, { "nine lives", LM_DOCKICON_PAW }, { "mellagui-rooftop", LM_DOCKICON_LADDER }, { "rooftop", LM_DOCKICON_LADDER }, { "cctv", LM_DOCKICON_CCTV }, { "surveillance", LM_DOCKICON_CCTV }, { "chess", LM_DOCKICON_CHESS }, { "voxel", LM_DOCKICON_CUBE }, { "cube", LM_DOCKICON_CUBE }, { "sandbox", LM_DOCKICON_CUBE }, { "tetris", LM_DOCKICON_BLOCKS }, { "blocks", LM_DOCKICON_BLOCKS }, { "mahjong", LM_DOCKICON_MAHJONG }, { "sokoban", LM_DOCKICON_CRATE }, { "reversi", LM_DOCKICON_REVERSI }, { "weather", LM_DOCKICON_WEATHER }, { "forecast", LM_DOCKICON_WEATHER }, { "mellagui-equalizer", LM_DOCKICON_EQUALIZER }, { "equalizer", LM_DOCKICON_EQUALIZER }, { "equaliser", LM_DOCKICON_EQUALIZER }, { "mellagui-music", LM_DOCKICON_MUSIC }, { "music", LM_DOCKICON_MUSIC }, { "audio player", LM_DOCKICON_MUSIC }, { "rhythmbox", LM_DOCKICON_MUSIC }, { "audacious", LM_DOCKICON_MUSIC }, { "clementine", LM_DOCKICON_MUSIC }, { "strawberry", LM_DOCKICON_MUSIC }, { "mellagui-photos", LM_DOCKICON_PHOTOS }, { "photos", LM_DOCKICON_PHOTOS }, { "shotwell", LM_DOCKICON_PHOTOS }, { "digikam", LM_DOCKICON_PHOTOS }, { "draughts", LM_DOCKICON_DRAUGHTS }, { "checkers", LM_DOCKICON_DRAUGHTS }, { "kabe", LM_DOCKICON_DRAUGHTS }, { "mellagui-stocks", LM_DOCKICON_STOCKS }, { "stocks", LM_DOCKICON_STOCKS }, { "mellagui-mail", LM_DOCKICON_MAIL }, { "mellagui-scan", LM_DOCKICON_SCANNER }, { "scanner", LM_DOCKICON_SCANNER }, { "simple-scan", LM_DOCKICON_SCANNER }, { "mail", LM_DOCKICON_MAIL }, { "email", LM_DOCKICON_MAIL }, { "e-mail", LM_DOCKICON_MAIL }, { "imap", LM_DOCKICON_MAIL }, { "thunderbird", LM_DOCKICON_MAIL }, { "evolution", LM_DOCKICON_MAIL }, { "stock market", LM_DOCKICON_STOCKS }, { "portfolio", LM_DOCKICON_STOCKS }, { "mellagui-synth", LM_DOCKICON_SYNTH }, { "synth", LM_DOCKICON_SYNTH }, { "piano", LM_DOCKICON_SYNTH }, { "gomoku", LM_DOCKICON_GOMOKU }, { "gobang", LM_DOCKICON_GOMOKU }, { "five in a row", LM_DOCKICON_GOMOKU }, { "renju", LM_DOCKICON_GOMOKU }, { "television", LM_DOCKICON_TV }, { "mellagui-tv", LM_DOCKICON_TV }, { "radio", LM_DOCKICON_TV }, { "iptv", LM_DOCKICON_TV }, { "solitaire", LM_DOCKICON_CARDS }, { "cards", LM_DOCKICON_CARDS }, { "game", LM_DOCKICON_CARDS }, { "paint", LM_DOCKICON_PAINT }, { "picture editor", LM_DOCKICON_PAINT }, { "draw", LM_DOCKICON_PAINT }, { "archive", LM_DOCKICON_ARCHIVE }, { "zip", LM_DOCKICON_ARCHIVE }, { "compress", LM_DOCKICON_ARCHIVE }, { "overview", LM_DOCKICON_OVERVIEW }, { "bluetooth", LM_DOCKICON_BLUETOOTH }, { "shortcut", LM_DOCKICON_KEYBOARD }, { "keyboard", LM_DOCKICON_KEYBOARD },
        { "notification", LM_DOCKICON_BELL }, { "bell", LM_DOCKICON_BELL }, { "screenshot", LM_DOCKICON_SHOT }, { "disk", LM_DOCKICON_DISK }, { "timer", LM_DOCKICON_TIMER }, { "pomodoro", LM_DOCKICON_TIMER }, { "stopwatch", LM_DOCKICON_TIMER }, { "sticky", LM_DOCKICON_NOTE }, { "memo", LM_DOCKICON_NOTE },
        { "display", LM_DOCKICON_DISPLAY }, { "record", LM_DOCKICON_RECORD }, { "process", LM_DOCKICON_MONITOR }, { "monitor", LM_DOCKICON_MONITOR }, { "task", LM_DOCKICON_MONITOR },
        { "cam", LM_DOCKICON_CAMERA },   /* before "web": a Webcam is a camera */
        { "term", LM_DOCKICON_TERMINAL }, { "console", LM_DOCKICON_TERMINAL }, { "shell", LM_DOCKICON_TERMINAL },
        { "calc", LM_DOCKICON_CALCULATOR }, { "file", LM_DOCKICON_FILES }, { "folder", LM_DOCKICON_FILES },
        { "edit", LM_DOCKICON_EDITOR }, { "text", LM_DOCKICON_EDITOR }, { "note", LM_DOCKICON_EDITOR },
        { "image", LM_DOCKICON_IMAGES }, { "photo", LM_DOCKICON_IMAGES }, { "picture", LM_DOCKICON_IMAGES }, { "view", LM_DOCKICON_IMAGES },
        { "setting", LM_DOCKICON_SETTINGS }, { "config", LM_DOCKICON_SETTINGS }, { "prefer", LM_DOCKICON_SETTINGS },
        { "code", LM_DOCKICON_CODE }, { "firefox", LM_DOCKICON_WEB }, { "browser", LM_DOCKICON_WEB }, { "chrom", LM_DOCKICON_WEB },
        { "web", LM_DOCKICON_WEB }, { "internet", LM_DOCKICON_WEB }, { "run", LM_DOCKICON_RUN }, { "launcher", LM_DOCKICON_LAUNCHER },
        { "smart", LM_DOCKICON_HOME }, { "home", LM_DOCKICON_HOME },
    };
    for (size_t i = 0; i < sizeof(hints) / sizeof(hints[0]); i++)
        if (strcasestr(entry_name, hints[i].part))
            return hints[i].kind;
    return LM_DOCKICON_GENERIC;
}

/* ---- signed distances ------------------------------------------------------------------------------------------------ */

static float fminf2(float a, float b) { return a < b ? a : b; }
static float fmaxf2(float a, float b) { return a > b ? a : b; }
static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static float sd_circle(float u, float v, float cx, float cy, float r)
{
    return hypotf(u - cx, v - cy) - r;
}

/* Rounded box with half sizes hw, hh and corner radius r. */
static float sd_box(float u, float v, float cx, float cy, float hw, float hh, float r)
{
    float qx = fabsf(u - cx) - (hw - r), qy = fabsf(v - cy) - (hh - r);
    float ox = fmaxf2(qx, 0.0f), oy = fmaxf2(qy, 0.0f);
    return hypotf(ox, oy) + fminf2(fmaxf2(qx, qy), 0.0f) - r;
}

/* A line segment with round ends, `h` = half its thickness. */
static float sd_line(float u, float v, float ax, float ay, float bx, float by, float h)
{
    float vx = bx - ax, vy = by - ay, wx = u - ax, wy = v - ay;
    float t = clampf((wx * vx + wy * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
    return hypotf(u - (ax + t * vx), v - (ay + t * vy)) - h;
}

static float sd_tri(float u, float v, float ax, float ay, float bx, float by, float cx, float cy);
static float sd_face(float u, float v, const float p[8]);
static float sd_tri(float u, float v, float ax, float ay, float bx, float by, float cx, float cy)
{
    float ex[3] = { bx - ax, cx - bx, ax - cx }, ey[3] = { by - ay, cy - by, ay - cy };
    float px[3] = { u - ax, u - bx, u - cx }, py[3] = { v - ay, v - by, v - cy };
    float d = 1e9f, s = 0.0f;
    for (int i = 0; i < 3; i++) {
        float t = clampf((px[i] * ex[i] + py[i] * ey[i]) / (ex[i] * ex[i] + ey[i] * ey[i]), 0.0f, 1.0f);
        float qx = px[i] - ex[i] * t, qy = py[i] - ey[i] * t;
        d = fminf2(d, qx * qx + qy * qy);
        float cr = ex[i] * py[i] - ey[i] * px[i];
        s += cr > 0.0f ? 1.0f : -1.0f;
    }
    return (fabsf(s) == 3.0f ? -1.0f : 1.0f) * sqrtf(d);
}

/* A four cornered face (x, y of each corner), pulled in a little round its middle so that neighbouring faces leave a gap. */
static float sd_face(float u, float v, const float p[8])
{
    float cx = (p[0] + p[2] + p[4] + p[6]) * 0.25f, cy = (p[1] + p[3] + p[5] + p[7]) * 0.25f, q[8];
    for (int i = 0; i < 4; i++) {
        q[2 * i] = cx + (p[2 * i] - cx) * 0.88f;
        q[2 * i + 1] = cy + (p[2 * i + 1] - cy) * 0.88f;
    }
    return fminf2(sd_tri(u, v, q[0], q[1], q[2], q[3], q[4], q[5]), sd_tri(u, v, q[0], q[1], q[4], q[5], q[6], q[7]));
}

static float sd_sub(float a, float b) { return fmaxf2(a, -b); }       /* a without b */

/* ---- the glyphs ------------------------------------------------------------------------------------------------------ */

static float glyph(int kind, float u, float v)
{
    switch (kind) {
    case LM_DOCKICON_TERMINAL: {
        float d = sd_line(u, v, -0.40f, -0.24f, -0.12f, 0.0f, 0.075f);
        d = fminf2(d, sd_line(u, v, -0.12f, 0.0f, -0.40f, 0.24f, 0.075f));
        return fminf2(d, sd_line(u, v, 0.02f, 0.27f, 0.42f, 0.27f, 0.075f));
    }
    case LM_DOCKICON_CALCULATOR: {
        float d = sd_box(u, v, 0, 0, 0.31f, 0.44f, 0.08f);
        d = sd_sub(d, sd_box(u, v, 0, -0.26f, 0.21f, 0.09f, 0.03f));
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                d = sd_sub(d, sd_circle(u, v, -0.15f + 0.15f * (float)c, 0.0f + 0.15f * (float)r + 0.02f, 0.045f));
        return d;
    }
    case LM_DOCKICON_FILES: {
        float d = sd_box(u, v, 0, 0.09f, 0.46f, 0.29f, 0.06f);
        return fminf2(d, sd_box(u, v, -0.26f, -0.25f, 0.20f, 0.09f, 0.04f));
    }
    case LM_DOCKICON_EDITOR: {
        float d = sd_box(u, v, 0, 0, 0.32f, 0.44f, 0.07f);
        for (int i = 0; i < 4; i++)
            d = sd_sub(d, sd_box(u, v, i == 3 ? -0.07f : 0.0f, -0.24f + 0.16f * (float)i, i == 3 ? 0.13f : 0.2f, 0.028f, 0.012f));
        return d;
    }
    case LM_DOCKICON_IMAGES: {
        float ring = sd_sub(sd_box(u, v, 0, 0, 0.46f, 0.36f, 0.07f), sd_box(u, v, 0, 0, 0.38f, 0.28f, 0.03f));
        float in = sd_circle(u, v, 0.19f, -0.11f, 0.075f);
        in = fminf2(in, sd_tri(u, v, -0.36f, 0.26f, -0.09f, -0.05f, 0.18f, 0.26f));
        in = fminf2(in, sd_tri(u, v, 0.0f, 0.26f, 0.19f, 0.05f, 0.36f, 0.26f));
        in = fmaxf2(in, sd_box(u, v, 0, 0, 0.40f, 0.30f, 0.03f));
        return fminf2(ring, in);
    }
    case LM_DOCKICON_SETTINGS: {
        float d = hypotf(u, v), th = atan2f(v, u);
        float c = cosf(8.0f * th), x = clampf(2.2f * c, -1.0f, 1.0f);
        float ro = 0.37f + 0.06f * (x + 1.0f);
        float dro = fabsf(2.2f * c) < 1.0f ? 0.06f * 2.2f * 8.0f * -sinf(8.0f * th) : 0.0f;
        float g = sqrtf(1.0f + (dro / (d + 0.05f)) * (dro / (d + 0.05f)));
        return fmaxf2((d - ro) / g, 0.17f - d);
    }
    case LM_DOCKICON_CODE: {
        float d = sd_line(u, v, -0.20f, -0.22f, -0.44f, 0.0f, 0.065f);
        d = fminf2(d, sd_line(u, v, -0.44f, 0.0f, -0.20f, 0.22f, 0.065f));
        d = fminf2(d, sd_line(u, v, 0.20f, -0.22f, 0.44f, 0.0f, 0.065f));
        d = fminf2(d, sd_line(u, v, 0.44f, 0.0f, 0.20f, 0.22f, 0.065f));
        return fminf2(d, sd_line(u, v, 0.07f, -0.28f, -0.07f, 0.28f, 0.05f));
    }
    case LM_DOCKICON_WEB: {
        float r = hypotf(u, v);
        float d = fabsf(r - 0.46f) - 0.04f;
        float inside = r - 0.46f;
        float e = hypotf(u / 0.21f, v / 0.46f);
        d = fminf2(d, fabsf(e - 1.0f) * 0.21f - 0.03f);
        d = fminf2(d, fmaxf2(fabsf(v) - 0.03f, inside));
        d = fminf2(d, fmaxf2(fabsf(fabsf(v) - 0.25f) - 0.03f, inside));
        return fminf2(d, fmaxf2(fabsf(u) - 0.03f, inside));
    }
    case LM_DOCKICON_LAUNCHER: {
        float d = 1e9f;
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                d = fminf2(d, sd_box(u, v, -0.28f + 0.28f * (float)c, -0.28f + 0.28f * (float)r, 0.095f, 0.095f, 0.03f));
        return d;
    }
    case LM_DOCKICON_CAMERA: {
        float d = sd_box(u, v, 0, 0.05f, 0.44f, 0.27f, 0.07f);
        d = fminf2(d, sd_box(u, v, -0.22f, -0.22f, 0.13f, 0.07f, 0.03f));
        d = sd_sub(d, sd_circle(u, v, 0.0f, 0.05f, 0.18f));
        return fminf2(d, sd_circle(u, v, 0.0f, 0.05f, 0.095f));
    }
    case LM_DOCKICON_RECORD:                            /* a ring with a dot in it */
        return fminf2(fabsf(hypotf(u, v) - 0.40f) - 0.05f, sd_circle(u, v, 0.0f, 0.0f, 0.21f));
    case LM_DOCKICON_MONITOR: {                         /* a screen with three bars */
        float d = sd_sub(sd_box(u, v, 0, -0.04f, 0.46f, 0.34f, 0.07f), sd_box(u, v, 0, -0.04f, 0.37f, 0.25f, 0.03f));
        d = fminf2(d, sd_box(u, v, 0, 0.39f, 0.14f, 0.045f, 0.02f));
        d = fminf2(d, sd_box(u, v, -0.19f, 0.05f, 0.055f, 0.12f, 0.015f));
        d = fminf2(d, sd_box(u, v, 0.0f, -0.02f, 0.055f, 0.19f, 0.015f));
        return fminf2(d, sd_box(u, v, 0.19f, -0.09f, 0.055f, 0.08f, 0.015f));
    }
    case LM_DOCKICON_KEYBOARD: {                        /* a keyboard: a frame, two rows of keys and the space bar */
        float d = sd_sub(sd_box(u, v, 0, 0.02f, 0.44f, 0.29f, 0.07f), sd_box(u, v, 0, 0.02f, 0.385f, 0.235f, 0.03f));
        for (int r = 0; r < 2; r++)
            for (int c = 0; c < 5; c++)
                d = fminf2(d, sd_box(u, v, -0.24f + 0.12f * (float)c, -0.075f + 0.115f * (float)r, 0.04f, 0.04f, 0.012f));
        return fminf2(d, sd_box(u, v, 0, 0.17f, 0.17f, 0.035f, 0.012f));
    }
    case LM_DOCKICON_BELL: {                            /* a bell: a dome, a flare, a lip, a knob and a clapper */
        float d = fminf2(sd_circle(u, v, 0, -0.07f, 0.24f), sd_box(u, v, 0, 0.07f, 0.24f, 0.14f, 0.0f));
        d = fminf2(d, sd_tri(u, v, -0.24f, 0.07f, 0.24f, 0.07f, 0.34f, 0.2f));
        d = fminf2(d, sd_tri(u, v, -0.24f, 0.07f, -0.34f, 0.2f, 0.34f, 0.2f));
        d = fminf2(d, sd_box(u, v, 0, 0.2f, 0.34f, 0.045f, 0.03f));
        d = fminf2(d, sd_circle(u, v, 0, -0.33f, 0.05f));
        return fminf2(d, sd_circle(u, v, 0, 0.3f, 0.07f));
    }
    case LM_DOCKICON_BLUETOOTH: {                       /* the rune: a vertical stroke with two arrowheads */
        float h = 0.04f;
        float d = sd_line(u, v, -0.17f, -0.17f, 0.17f, 0.17f, h);
        d = fminf2(d, sd_line(u, v, 0.17f, 0.17f, 0.0f, 0.33f, h));
        d = fminf2(d, sd_line(u, v, 0.0f, 0.33f, 0.0f, -0.33f, h));
        d = fminf2(d, sd_line(u, v, 0.0f, -0.33f, 0.17f, -0.17f, h));
        return fminf2(d, sd_line(u, v, 0.17f, -0.17f, -0.17f, 0.17f, h));
    }
    case LM_DOCKICON_SHOT: {                            /* four viewfinder corners round a dot */
        float d = sd_circle(u, v, 0, 0, 0.08f);
        for (int k = 0; k < 4; k++) {
            float sx = (k & 1) ? 0.3f : -0.3f, sy = (k & 2) ? 0.3f : -0.3f;
            d = fminf2(d, sd_line(u, v, sx, sy, sx * 0.35f, sy, 0.04f));
            d = fminf2(d, sd_line(u, v, sx, sy, sx, sy * 0.35f, 0.04f));
        }
        return d;
    }
    case LM_DOCKICON_TIMER: {                           /* a stopwatch: a ring, two hands and the button on top */
        float d = sd_sub(sd_circle(u, v, 0, 0.05f, 0.30f), sd_circle(u, v, 0, 0.05f, 0.235f));
        d = fminf2(d, sd_line(u, v, 0, 0.05f, 0.0f, -0.13f, 0.028f));
        d = fminf2(d, sd_line(u, v, 0, 0.05f, 0.10f, 0.11f, 0.028f));
        d = fminf2(d, sd_box(u, v, 0, -0.30f, 0.055f, 0.035f, 0.012f));
        d = fminf2(d, sd_line(u, v, 0.23f, -0.14f, 0.28f, -0.19f, 0.03f));
        return d;
    }
    case LM_DOCKICON_HOME: {                            /* a house: a roof with a chimney, the walls and a door */
        float d = sd_tri(u, v, 0.0f, -0.34f, -0.36f, -0.02f, 0.36f, -0.02f) - 0.02f;
        d = fminf2(d, sd_box(u, v, 0.21f, -0.24f, 0.045f, 0.10f, 0.01f));
        d = fminf2(d, sd_box(u, v, 0, 0.13f, 0.25f, 0.17f, 0.02f));
        return sd_sub(d, sd_box(u, v, 0, 0.19f, 0.065f, 0.12f, 0.015f));
    }
    case LM_DOCKICON_ARCHIVE: {                         /* a box: a wide lid over a body with a slot for the handle */
        float d = sd_box(u, v, 0, -0.17f, 0.32f, 0.085f, 0.02f);
        d = fminf2(d, sd_box(u, v, 0, 0.12f, 0.26f, 0.19f, 0.02f));
        return sd_sub(d, sd_box(u, v, 0, 0.0f, 0.08f, 0.02f, 0.012f));
    }
    case LM_DOCKICON_CARDS: {                           /* a playing card with a diamond in the middle */
        float d = sd_box(u, v, 0, 0, 0.27f, 0.36f, 0.05f);
        d = sd_sub(d, fminf2(sd_tri(u, v, 0.0f, -0.17f, -0.1f, 0.0f, 0.1f, 0.0f), sd_tri(u, v, 0.0f, 0.17f, -0.1f, 0.0f, 0.1f, 0.0f)));
        d = sd_sub(d, sd_box(u, v, -0.17f, -0.25f, 0.03f, 0.04f, 0.01f));
        return sd_sub(d, sd_box(u, v, 0.17f, 0.25f, 0.03f, 0.04f, 0.01f));
    }
    case LM_DOCKICON_MAHJONG: {                         /* a tile with its thickness below and to the right, three dots on a slant */
        float d = sd_box(u, v, -0.03f, -0.04f, 0.24f, 0.32f, 0.06f);
        d = sd_sub(d, sd_circle(u, v, -0.13f, -0.2f, 0.06f));
        d = sd_sub(d, sd_circle(u, v, -0.03f, -0.04f, 0.06f));
        d = sd_sub(d, sd_circle(u, v, 0.07f, 0.12f, 0.06f));
        float side = sd_box(u, v, 0.04f, 0.04f, 0.24f, 0.32f, 0.06f);
        return fminf2(d, sd_sub(side, sd_box(u, v, -0.03f, -0.04f, 0.27f, 0.35f, 0.08f)));
    }
    case LM_DOCKICON_CRATE: {                           /* a crate: a frame, a slanting brace across the opening */
        float d = sd_box(u, v, 0, 0, 0.33f, 0.33f, 0.06f);
        d = sd_sub(d, sd_box(u, v, 0, 0, 0.22f, 0.22f, 0.02f));
        return fminf2(d, sd_line(u, v, -0.2f, 0.2f, 0.2f, -0.2f, 0.05f));
    }
    case LM_DOCKICON_REVERSI: {                         /* two discs, one hollow (the other colour) */
        float ring = sd_sub(sd_circle(u, v, -0.13f, -0.13f, 0.22f), sd_circle(u, v, -0.13f, -0.13f, 0.13f));
        ring = sd_sub(ring, sd_circle(u, v, 0.12f, 0.12f, 0.26f));
        return fminf2(ring, sd_circle(u, v, 0.12f, 0.12f, 0.22f));
    }
    case LM_DOCKICON_TV: {                              /* a TV set: the screen cut out, two knobs, the antenna, two feet */
        float d = sd_sub(sd_box(u, v, 0.0f, 0.06f, 0.34f, 0.25f, 0.07f), sd_box(u, v, -0.06f, 0.06f, 0.22f, 0.17f, 0.04f));
        d = sd_sub(d, sd_circle(u, v, 0.245f, 0.0f, 0.035f));
        d = sd_sub(d, sd_circle(u, v, 0.245f, 0.12f, 0.035f));
        d = fminf2(d, sd_line(u, v, 0.0f, -0.19f, -0.15f, -0.37f, 0.03f));
        d = fminf2(d, sd_line(u, v, 0.0f, -0.19f, 0.13f, -0.35f, 0.03f));
        d = fminf2(d, sd_box(u, v, -0.2f, 0.34f, 0.05f, 0.03f, 0.01f));
        return fminf2(d, sd_box(u, v, 0.2f, 0.34f, 0.05f, 0.03f, 0.01f));
    }
    case LM_DOCKICON_WEATHER: {                         /* a sun with its rays, half behind a cloud (a gap round the cloud) */
        float cloud = sd_box(u, v, -0.05f, 0.17f, 0.32f, 0.11f, 0.11f);
        cloud = fminf2(cloud, sd_circle(u, v, -0.17f, 0.06f, 0.14f));
        cloud = fminf2(cloud, sd_circle(u, v, 0.05f, 0.0f, 0.2f));
        float sun = sd_circle(u, v, 0.17f, -0.17f, 0.15f);
        for (int k = 0; k < 8; k++) {
            float an = (float)k * 0.7853982f, c = cosf(an), s = sinf(an);
            sun = fminf2(sun, sd_line(u, v, 0.17f + c * 0.21f, -0.17f + s * 0.21f, 0.17f + c * 0.29f, -0.17f + s * 0.29f, 0.03f));
        }
        return fminf2(cloud, sd_sub(sun, cloud - 0.06f));
    }
    case LM_DOCKICON_EQUALIZER: {                       /* three sliders: thin tracks, a knob on each at another height */
        float d = 1e9f;
        const float xs[3] = { -0.24f, 0.0f, 0.24f }, ys[3] = { -0.1f, 0.13f, -0.2f };
        for (int i = 0; i < 3; i++) {
            d = fminf2(d, sd_box(u, v, xs[i], 0.0f, 0.032f, 0.31f, 0.03f));
            d = fminf2(d, sd_box(u, v, xs[i], ys[i], 0.1f, 0.055f, 0.045f));
        }
        return d;
    }
    case LM_DOCKICON_MUSIC: {                           /* two eighth notes: round heads, stems, one thick beam on top */
        float d = sd_circle(u, v, -0.17f, 0.24f, 0.12f);
        d = fminf2(d, sd_circle(u, v, 0.21f, 0.16f, 0.12f));
        d = fminf2(d, sd_line(u, v, -0.07f, 0.22f, -0.07f, -0.24f, 0.035f));
        d = fminf2(d, sd_line(u, v, 0.31f, 0.14f, 0.31f, -0.32f, 0.035f));
        return fminf2(d, sd_line(u, v, -0.07f, -0.22f, 0.31f, -0.30f, 0.07f));
    }
    case LM_DOCKICON_PHOTOS: {                          /* a picture's frame with a hill and a sun in it, the edge of another frame behind */
        const float k = 1.3f;                               /* (drawn small, then made larger: distances scale back by k) */
        u /= k;
        v /= k;
        float frame = sd_sub(sd_box(u, v, 0.04f, 0.05f, 0.31f, 0.25f, 0.05f), sd_box(u, v, 0.04f, 0.05f, 0.24f, 0.18f, 0.02f));
        float back = sd_sub(sd_box(u, v, -0.06f, -0.06f, 0.31f, 0.25f, 0.05f), sd_box(u, v, 0.04f, 0.05f, 0.37f, 0.31f, 0.08f));
        float d = fminf2(frame, sd_sub(back, sd_box(u, v, -0.06f, -0.06f, 0.24f, 0.18f, 0.02f)));
        const float hill[8] = { -0.18f, 0.21f, -0.04f, 0.0f, 0.06f, 0.12f, 0.26f, 0.21f };
        d = fminf2(d, sd_face(u, v, hill));
        return k * fminf2(d, sd_circle(u, v, 0.15f, -0.04f, 0.05f));
    }
    case LM_DOCKICON_DRAUGHTS: {                        /* a king of the draughts game from above: a disc with a groove round it, a crown cut out */
        float disc = sd_circle(u, v, 0.0f, 0.0f, 0.37f);
        float groove = fabsf(sd_circle(u, v, 0.0f, 0.0f, 0.29f)) - 0.018f;
        float crown = sd_box(u, v, 0.0f, 0.09f, 0.17f, 0.045f, 0.01f);
        crown = fminf2(crown, sd_line(u, v, -0.13f, 0.06f, -0.16f, -0.1f, 0.035f));
        crown = fminf2(crown, sd_line(u, v, 0.0f, 0.06f, 0.0f, -0.15f, 0.035f));
        crown = fminf2(crown, sd_line(u, v, 0.13f, 0.06f, 0.16f, -0.1f, 0.035f));
        crown = fminf2(crown, sd_circle(u, v, -0.165f, -0.13f, 0.04f));
        crown = fminf2(crown, sd_circle(u, v, 0.0f, -0.18f, 0.04f));
        crown = fminf2(crown, sd_circle(u, v, 0.165f, -0.13f, 0.04f));
        return sd_sub(sd_sub(disc, groove), crown);
    }
    case LM_DOCKICON_SYNTH: {                           /* a keyboard's piece: a frame of white keys with the black ones cut out of its upper part */
        float d = sd_box(u, v, 0.0f, 0.0f, 0.32f, 0.26f, 0.05f);
        d = sd_sub(d, sd_box(u, v, -0.107f, 0.10f, 0.012f, 0.16f, 0.0f));
        d = sd_sub(d, sd_box(u, v, 0.107f, 0.10f, 0.012f, 0.16f, 0.0f));
        d = sd_sub(d, sd_box(u, v, -0.107f, -0.11f, 0.06f, 0.15f, 0.01f));
        return sd_sub(d, sd_box(u, v, 0.107f, -0.11f, 0.06f, 0.15f, 0.01f));
    }
    case LM_DOCKICON_GOMOKU: {                          /* five stones along a diagonal, from the bottom left up, two rings of the other side beside them */
        const float k = 1.18f;                              /* (drawn small, then made larger: distances scale back by k) */
        u /= k;
        v /= k;
        float d = 1e9f;
        for (int i = -2; i <= 2; i++)
            d = fminf2(d, sd_circle(u, v, 0.135f * i, -0.135f * i, 0.088f));
        d = fminf2(d, sd_sub(sd_circle(u, v, 0.19f, 0.19f, 0.088f), sd_circle(u, v, 0.19f, 0.19f, 0.045f)));
        return k * fminf2(d, sd_sub(sd_circle(u, v, -0.19f, -0.19f, 0.088f), sd_circle(u, v, -0.19f, -0.19f, 0.045f)));
    }
    case LM_DOCKICON_STOCKS: {                          /* three bars at the bottom, a line over them that dips and climbs to an arrow's head */
        float d = sd_box(u, v, -0.24f, 0.29f, 0.06f, 0.07f, 0.015f);
        d = fminf2(d, sd_box(u, v, 0.0f, 0.24f, 0.06f, 0.12f, 0.015f));
        d = fminf2(d, sd_box(u, v, 0.24f, 0.18f, 0.06f, 0.18f, 0.015f));
        float line = sd_line(u, v, -0.36f, -0.02f, -0.14f, -0.18f, 0.045f);
        line = fminf2(line, sd_line(u, v, -0.14f, -0.18f, 0.03f, -0.06f, 0.045f));
        line = fminf2(line, sd_line(u, v, 0.03f, -0.06f, 0.27f, -0.3f, 0.045f));
        line = fminf2(line, sd_tri(u, v, 0.37f, -0.4f, 0.15f, -0.36f, 0.33f, -0.18f));
        return fminf2(sd_sub(d, line - 0.06f), line);
    }
    case LM_DOCKICON_MAIL: {                            /* an envelope: a rounded sheet with its flap's V cut into it */
        float d = sd_box(u, v, 0.0f, 0.02f, 0.37f, 0.25f, 0.045f);
        float flap = sd_line(u, v, -0.33f, -0.15f, 0.0f, 0.09f, 0.022f);
        flap = fminf2(flap, sd_line(u, v, 0.0f, 0.09f, 0.33f, -0.15f, 0.022f));
        return sd_sub(d, flap);
    }
    case LM_DOCKICON_SCANNER: {                         /* a flatbed: the box with its light's line, the lid standing open behind */
        float d = sd_box(u, v, 0.0f, 0.15f, 0.36f, 0.13f, 0.045f);
        d = sd_sub(d, sd_box(u, v, 0.0f, 0.12f, 0.27f, 0.022f, 0.01f));
        return fminf2(d, sd_line(u, v, -0.32f, -0.03f, 0.22f, -0.29f, 0.045f));
    }
    case LM_DOCKICON_PAW: {                             /* a paw print: the pad and four toes above it */
        float d = sd_circle(u, v, 0.0f, 0.17f, 0.19f);
        d = fminf2(d, sd_circle(u, v, -0.14f, 0.23f, 0.125f));
        d = fminf2(d, sd_circle(u, v, 0.14f, 0.23f, 0.125f));
        d = fminf2(d, sd_circle(u, v, -0.29f, -0.05f, 0.095f));
        d = fminf2(d, sd_circle(u, v, -0.115f, -0.25f, 0.105f));
        d = fminf2(d, sd_circle(u, v, 0.115f, -0.25f, 0.105f));
        return fminf2(d, sd_circle(u, v, 0.29f, -0.05f, 0.095f));
    }
    case LM_DOCKICON_LADDER: {                          /* a ladder: two rails and four rungs */
        float d = sd_box(u, v, -0.19f, 0.0f, 0.045f, 0.36f, 0.03f);
        d = fminf2(d, sd_box(u, v, 0.19f, 0.0f, 0.045f, 0.36f, 0.03f));
        for (int i = 0; i < 4; i++)
            d = fminf2(d, sd_box(u, v, 0.0f, -0.24f + 0.16f * (float)i, 0.19f, 0.035f, 0.02f));
        return d;
    }
    case LM_DOCKICON_BLOCKS: {                          /* a T of four blocks with a gap between them (the tetris game) */
        float d = sd_box(u, v, -0.24f, -0.16f, 0.105f, 0.105f, 0.02f);
        d = fminf2(d, sd_box(u, v, 0.0f, -0.16f, 0.105f, 0.105f, 0.02f));
        d = fminf2(d, sd_box(u, v, 0.24f, -0.16f, 0.105f, 0.105f, 0.02f));
        return fminf2(d, sd_box(u, v, 0.0f, 0.10f, 0.105f, 0.105f, 0.02f));
    }
    case LM_DOCKICON_MOUSE: {                           /* a mouse's head: two round ears, a pointed face, the eyes cut out (Tom's Cellar) */
        float d = sd_circle(u, v, -0.21f, -0.17f, 0.155f);
        d = fminf2(d, sd_circle(u, v, 0.21f, -0.17f, 0.155f));
        d = fminf2(d, sd_tri(u, v, -0.25f, -0.02f, 0.25f, -0.02f, 0.0f, 0.34f));
        d = fminf2(d, sd_circle(u, v, 0.0f, 0.02f, 0.2f));
        d = sd_sub(d, sd_circle(u, v, -0.085f, 0.03f, 0.042f));
        return sd_sub(d, sd_circle(u, v, 0.085f, 0.03f, 0.042f));
    }
    case LM_DOCKICON_CUBE: {                            /* a cube seen from a corner: top, left and right face, a thin gap between them (the blocks game) */
        const float s = 0.37f, hx = 0.866f * s;
        const float top[8] = { 0, -s, hx, -0.5f * s, 0, 0, -hx, -0.5f * s };
        const float left[8] = { -hx, -0.5f * s, 0, 0, 0, s, -hx, 0.5f * s };
        const float right[8] = { 0, 0, hx, -0.5f * s, hx, 0.5f * s, 0, s };
        return fminf2(sd_face(u, v, top), fminf2(sd_face(u, v, left), sd_face(u, v, right)));
    }
    case LM_DOCKICON_CCTV: {                            /* a surveillance camera: a tilted body with a lens, on an arm from its plate */
        float d = sd_line(u, v, -0.24f, -0.18f, 0.14f, -0.04f, 0.13f);
        d = fminf2(d, sd_line(u, v, 0.2f, -0.02f, 0.29f, 0.015f, 0.085f));
        d = sd_sub(d, sd_circle(u, v, 0.27f, 0.008f, 0.04f));
        d = fminf2(d, sd_line(u, v, -0.1f, 0.0f, -0.1f, 0.22f, 0.04f));
        d = fminf2(d, sd_line(u, v, -0.1f, 0.22f, -0.27f, 0.22f, 0.04f));
        return fminf2(d, sd_box(u, v, -0.3f, 0.22f, 0.04f, 0.13f, 0.02f));
    }
    case LM_DOCKICON_SERVER: {                          /* two rack units, each with a light and a slot */
        float top = sd_box(u, v, 0.0f, -0.135f, 0.29f, 0.115f, 0.045f), bot = sd_box(u, v, 0.0f, 0.135f, 0.29f, 0.115f, 0.045f);
        float d = fminf2(top, bot);
        for (int k = 0; k < 2; k++) {
            float cy = k ? 0.135f : -0.135f;
            d = sd_sub(d, sd_circle(u, v, -0.17f, cy, 0.042f));
            d = sd_sub(d, sd_box(u, v, 0.085f, cy, 0.12f, 0.022f, 0.02f));
        }
        return d;
    }
    case LM_DOCKICON_CAT: {                             /* a cat's head: two ears, the eyes and the nose cut out */
        float d = sd_circle(u, v, 0.0f, 0.06f, 0.29f);
        d = fminf2(d, sd_tri(u, v, -0.285f, 0.02f, -0.27f, -0.33f, -0.03f, -0.19f));
        d = fminf2(d, sd_tri(u, v, 0.285f, 0.02f, 0.27f, -0.33f, 0.03f, -0.19f));
        d = sd_sub(d, sd_circle(u, v, -0.115f, 0.015f, 0.055f));
        d = sd_sub(d, sd_circle(u, v, 0.115f, 0.015f, 0.055f));
        return sd_sub(d, sd_tri(u, v, -0.055f, 0.12f, 0.055f, 0.12f, 0.0f, 0.185f));
    }
    case LM_DOCKICON_CHESS: {                           /* a pawn: a ball, a collar, a cone and a foot (the chess game) */
        float d = sd_circle(u, v, 0.0f, -0.215f, 0.115f);
        d = fminf2(d, sd_box(u, v, 0.0f, -0.085f, 0.145f, 0.03f, 0.015f));
        d = fminf2(d, sd_tri(u, v, -0.19f, 0.185f, 0.19f, 0.185f, 0.0f, -0.07f));
        return fminf2(d, sd_box(u, v, 0.0f, 0.245f, 0.255f, 0.05f, 0.03f));
    }
    case LM_DOCKICON_DISPLAY: {                         /* a screen on a stand with a sun in it: the display (brightness, resolution), not the process monitor's bars */
        float d = sd_sub(sd_box(u, v, 0, -0.06f, 0.46f, 0.31f, 0.06f), sd_box(u, v, 0, -0.06f, 0.385f, 0.235f, 0.03f));
        d = fminf2(d, sd_box(u, v, 0, 0.29f, 0.045f, 0.075f, 0.01f));
        d = fminf2(d, sd_box(u, v, 0, 0.385f, 0.19f, 0.04f, 0.02f));
        d = fminf2(d, sd_circle(u, v, 0, -0.06f, 0.095f));
        for (int k = 0; k < 8; k++) {
            float a = (float)k * 0.7853982f, ca = cosf(a), sa = sinf(a);
            d = fminf2(d, sd_line(u, v, ca * 0.145f, -0.06f + sa * 0.145f, ca * 0.2f, -0.06f + sa * 0.2f, 0.024f));
        }
        return d;
    }
    case LM_DOCKICON_PAINT: {                           /* a painter's palette: a disc with a thumb hole and three dabs of paint */
        float d = sd_circle(u, v, 0, 0, 0.36f);
        d = sd_sub(d, sd_circle(u, v, 0.13f, 0.24f, 0.095f));
        d = sd_sub(d, sd_circle(u, v, -0.17f, -0.07f, 0.06f));
        d = sd_sub(d, sd_circle(u, v, -0.03f, -0.21f, 0.06f));
        return sd_sub(d, sd_circle(u, v, 0.17f, -0.08f, 0.06f));
    }
    case LM_DOCKICON_NOTE: {                            /* a sheet with lines of writing and a folded corner */
        float d = sd_box(u, v, 0, 0, 0.26f, 0.30f, 0.03f);
        d = sd_sub(d, sd_tri(u, v, 0.26f, -0.30f, 0.07f, -0.30f, 0.26f, -0.11f));
        for (int i = 0; i < 3; i++)
            d = sd_sub(d, sd_box(u, v, -0.02f, -0.04f + (float)i * 0.12f, 0.15f, 0.018f, 0.01f));
        return d;
    }
    case LM_DOCKICON_DISK: {                            /* a pie with a slice pulled out: where the space went */
        float body = fmaxf2(sd_circle(u, v, 0, 0, 0.36f), fminf2(u, -v));
        float uo = u - 0.07f, vo = v + 0.07f;
        float slice = fmaxf2(sd_circle(uo, vo, 0, 0, 0.36f), fmaxf2(-uo, vo));
        return fminf2(body, slice);
    }
    case LM_DOCKICON_OVERVIEW: {                        /* four windows side by side: frames with a title bar each (Exposé) */
        float d = 1e9f;
        static const float cxs[4] = { -0.235f, 0.235f, -0.235f, 0.235f }, cys[4] = { -0.215f, -0.215f, 0.225f, 0.225f };
        static const float hws[4] = { 0.215f, 0.19f, 0.19f, 0.215f }, hhs[4] = { 0.17f, 0.17f, 0.17f, 0.17f };
        for (int k = 0; k < 4; k++) {
            float ring = sd_sub(sd_box(u, v, cxs[k], cys[k], hws[k], hhs[k], 0.05f), sd_box(u, v, cxs[k], cys[k], hws[k] - 0.045f, hhs[k] - 0.045f, 0.02f));
            d = fminf2(d, ring);
            d = fminf2(d, sd_box(u, v, cxs[k], cys[k] - hhs[k] + 0.085f, hws[k] - 0.05f, 0.022f, 0.01f));      /* the title bar */
        }
        return d;
    }
    case LM_DOCKICON_GADGETS: {                         /* cards on a desktop: a tall one at the left, a disc and a wide one at the right */
        float d = sd_box(u, v, -0.21f, 0.0f, 0.15f, 0.34f, 0.06f);
        d = fminf2(d, sd_circle(u, v, 0.20f, -0.17f, 0.17f));
        return fminf2(d, sd_box(u, v, 0.20f, 0.20f, 0.18f, 0.14f, 0.06f));
    }
    case LM_DOCKICON_EYE: {                             /* the lens of two circles, its iris cut round, a pupil with a glint */
        float lens = fmaxf2(sd_circle(u, v, 0.0f, 0.30f, 0.55f), sd_circle(u, v, 0.0f, -0.30f, 0.55f));
        float d = sd_sub(lens, sd_circle(u, v, 0, 0, 0.19f));
        return fminf2(d, sd_sub(sd_circle(u, v, 0, 0, 0.12f), sd_circle(u, v, 0.05f, -0.05f, 0.04f)));
    }
    case LM_DOCKICON_SPEAKER: {
        float d = sd_box(u, v, -0.28f, 0.0f, 0.10f, 0.13f, 0.03f);
        d = fminf2(d, sd_tri(u, v, -0.22f, 0.0f, 0.04f, -0.32f, 0.04f, 0.32f) - 0.02f);
        for (int k = 0; k < 2; k++) {                   /* the waves: arcs of rings, to the right only */
            float r = 0.17f + 0.15f * (float)k;
            float ring = sd_sub(sd_circle(u, v, 0.07f, 0.0f, r + 0.035f), sd_circle(u, v, 0.07f, 0.0f, r - 0.035f));
            d = fminf2(d, fmaxf2(ring, fmaxf2(0.14f - u, fabsf(v) - (u - 0.02f) * 1.3f)));
        }
        return d;
    }
    case LM_DOCKICON_BOLT:
        return fminf2(sd_tri(u, v, 0.10f, -0.42f, -0.26f, 0.07f, 0.06f, 0.07f), sd_tri(u, v, -0.10f, 0.42f, 0.26f, -0.07f, -0.06f, -0.07f)) - 0.015f;
    case LM_DOCKICON_RUN:
        return sd_tri(u, v, -0.15f, -0.27f, -0.15f, 0.27f, 0.29f, 0.0f) - 0.05f;
    default: {                                          /* GENERIC: four rounded squares */
        float qx = fabsf(u) - 0.2f, qy = fabsf(v) - 0.2f;
        return sd_box(qx, qy, 0, 0, 0.14f, 0.14f, 0.05f);
    }
    }
}

static float cov(float sd, float px)
{
    return clampf(0.5f - sd / px, 0.0f, 1.0f);
}

/* The icon's outline, in units of R: the unit circle at roundness 100, a rounded square (half size 1) below. Negative inside. */
static float shape_sd(float u, float v)
{
    float rr = (float)lm_metrics.button_roundness / 100.0f;
    if (rr >= 0.999f)
        return hypotf(u, v) - 1.0f;
    return sd_box(u, v, 0.0f, 0.0f, 1.0f, 1.0f, rr);
}

float lm_dockicon_shape_coverage(float dx, float dy, float R)
{
    if (R <= 0.0f)
        return 0.0f;
    return cov(shape_sd(dx / R, dy / R), 1.0f / R);
}

uint32_t lm_dockicon_plate_pixel(uint32_t base, float dx, float dy, float R, float lift)
{
    if (R <= 0.0f)
        return 0;
    float u = dx / R, v = dy / R, px = 1.0f / R;
    float shadow = 0.0f;
    float sd = shape_sd(u, v - 0.07f);
    if (sd < 0.3f)
        shadow = 0.42f * (1.0f - clampf(sd / 0.3f, 0.0f, 1.0f)) * (1.0f - clampf(sd / 0.3f, 0.0f, 1.0f));
    float dc = cov(shape_sd(u, v), px);
    if (dc <= 0.0f && shadow <= 0.004f)
        return 0;
    float shade = 1.04f - 0.16f * (v * 0.5f + 0.5f);   /* a plain plate: a little lighter at the top, darker at the foot */
    float out[3];
    for (int i = 0; i < 3; i++) {
        float c = (float)((base >> (16 - 8 * i)) & 255) * shade;
        c += (255.0f - c) * 0.20f * lift;
        out[i] = clampf(c, 0.0f, 255.0f) * dc;
    }
    float a = dc + shadow * (1.0f - dc);
    return ((uint32_t)(a * 255.0f + 0.5f) << 24) | ((uint32_t)(out[0] + 0.5f) << 16) | ((uint32_t)(out[1] + 0.5f) << 8) |
           (uint32_t)(out[2] + 0.5f);
}

uint32_t lm_dockicon_pixel(int kind, float dx, float dy, float R, float lift)
{
    if (kind < 0 || kind >= LM_DOCKICON_COUNT || R <= 0.0f)
        return 0;
    float u = dx / R, v = dy / R, px = 1.0f / R;
    float shadow = 0.0f;
    float sd = shape_sd(u, v - 0.07f);                  /* the shadow: the shape moved a little down, fading out over 0.3 R */
    if (sd < 0.3f)
        shadow = 0.42f * (1.0f - clampf(sd / 0.3f, 0.0f, 1.0f)) * (1.0f - clampf(sd / 0.3f, 0.0f, 1.0f));
    float dc = cov(shape_sd(u, v), px);
    if (dc <= 0.0f && shadow <= 0.004f)
        return 0;

    uint32_t base = icon_color(kind);
    float shade = 1.14f - 0.28f * (v * 0.5f + 0.5f);   /* lighter at the top */
    float rgb[3];
    for (int i = 0; i < 3; i++) {
        float c = (float)((base >> (16 - 8 * i)) & 255) * shade;
        c += (255.0f - c) * 0.20f * lift;
        rgb[i] = clampf(c, 0.0f, 255.0f);
    }
    float g = dc > 0.0f ? cov(glyph(kind, u, v), px) : 0.0f;
    float a = dc + shadow * (1.0f - dc);
    float out[3];
    for (int i = 0; i < 3; i++)
        out[i] = (rgb[i] * (1.0f - g) + 255.0f * g) * dc;     /* premultiplied: the shadow is black and adds no colour */
    return ((uint32_t)(a * 255.0f + 0.5f) << 24) | ((uint32_t)(out[0] + 0.5f) << 16) | ((uint32_t)(out[1] + 0.5f) << 8) |
           (uint32_t)(out[2] + 0.5f);
}
