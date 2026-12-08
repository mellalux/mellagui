/*
 * tileart.h - mahjong tiles as pictures (header only, no files, no fonts).
 *
 *   tileart_tile(kind, fw, fh, d)     a malloc'd (fw + d) x (fh + d) picture (straight ARGB): the face of fw x fh at the top left and the tile's
 *                                     thickness d to the right and below (ivory, then the green back)
 *   tileart_tint(fw, fh, argb)        a malloc'd fw x fh sheet of one see-through colour in the shape of a face (selected, hint, blocked, pointer)
 *
 * kind: 0..8 dots 1..9, 9..17 bamboo 1..9, 18..26 characters 1..9, 27..30 winds E S W N, 31..33 dragons red green white,
 *       34..37 flowers 1..4, 38..41 seasons 1..4.
 *
 * Everything is drawn from distance functions with an anti-aliased edge (the helpers of cardart.h); the Chinese characters, digits and letters are
 * strokes on a 9 x 9 grid (ta_str: points are pairs of digits, a space starts a new stroke), so no font is needed.
 */
#ifndef MELLAGUI_TILEART_H
#define MELLAGUI_TILEART_H

#include "cardart.h"

#define TA_KINDS 42

#define TA_FACE 0xfbf6e4u
#define TA_EDGE 0x8a8264u
#define TA_SIDE 0xd6ccaau
#define TA_BACK 0x2f8f5bu
#define TA_BACK_EDGE 0x1c5c39u
#define TA_RED 0xc22a2au
#define TA_GREEN 0x1f7a45u
#define TA_BLUE 0x22509cu
#define TA_INK 0x1d1f26u

/* distance to the strokes of s drawn in the box of half sizes (hw, hh) around (cx, cy) */
static inline float ta_str(const char *s, float x, float y, float cx, float cy, float hw, float hh)
{
    float d = 1e9f, px = 0, py = 0;
    bool have = false;
    if (fabsf(x - cx) > hw + 0.2f || fabsf(y - cy) > hh + 0.2f)
        return d;
    while (*s) {
        if (*s == ' ') {
            have = false;
            s++;
            continue;
        }
        float qx = cx + ((float)(s[0] - '0') / 4.0f - 1.0f) * hw, qy = cy + ((float)(s[1] - '0') / 4.0f - 1.0f) * hh;
        if (have)
            d = fminf(d, ca_seg(x, y, px, py, qx, qy));
        px = qx;
        py = qy;
        have = true;
        s += 2;
    }
    return d;
}

static const char *const TA_DIGIT[9] = {
    "224048 2868", "12305072731878", "11206071736434 647577682817", "600585 6068", "7111146475776818",
    "60321417286877756414", "107038", "206071736424131120 241517286877756424", "74241311206071764828",
};
static const char *const TA_NUMERAL[9] = {                  /* the Chinese numerals one to nine */
    "0484", "1272 0686", "1171 2464 0787", "1171771711 313425 515474", "1171 4137 246467 0787",
    "4042 0383 3417 5477", "0583 3136478785", "322507 51536687", "30341708 135356678785",
};
static const char *const TA_WAN = "0181 31341708 3464665847";
static const char *const TA_WIND[4] = {                     /* east, south, west, north */
    "0181 2262662622 2464 4048 4608 4688",
    "0181 4043 1813737867 3445 5445 2565 2666 4548",
    "0181 1373781813 313425 515565",
    "3038 0232 0736 5057688886 8254",
};
static const char *const TA_LETTER[4] = {
    "70101878 1454", "716020111324647577682817", "0028436880", "18107870",
};
static const char *const TA_ZHONG = "1272761612 4048";
static const char *const TA_FA = "3123 0383 413318 34644618 3588 6172";

static inline void ta_dot(struct ca_px *p, float x, float y, float aa, float cx, float cy, float r, uint32_t rgb)
{
    float c = ca_circle(x, y, cx, cy, r);
    ca_lay(p, c, aa, rgb, 1);
    ca_lay(p, fabsf(c + r * 0.38f) - r * 0.09f, aa, TA_FACE, 1);
    ca_lay(p, c + r * 0.75f, aa, TA_FACE, 1);
}

static inline void ta_stick(struct ca_px *p, float x, float y, float aa, float cx, float cy, float hw, float hh, uint32_t rgb)
{
    ca_lay(p, ca_rbox(x, y, cx, cy, hw, hh, hw), aa, rgb, 1);
    ca_lay(p, ca_seg(x, y, cx - hw, cy, cx + hw, cy) - 0.012f, aa, TA_FACE, 1);
    ca_lay(p, ca_seg(x, y, cx, cy - hh + hw, cx, cy - 0.04f) - 0.008f, aa, TA_FACE, 0.8f);
    ca_lay(p, ca_seg(x, y, cx, cy + 0.04f, cx, cy + hh - hw) - 0.008f, aa, TA_FACE, 0.8f);
}

/* where the marks of 2..9 are, and their colours (0 blue, 1 red, 2 green); x, y in the face's units */
struct ta_mark { float x, y; int col; };

static inline void ta_dots(struct ca_px *p, float x, float y, float aa, int n)
{
    static const uint32_t col[3] = { TA_BLUE, TA_RED, TA_GREEN };
    static const struct ta_mark m[8][9] = {
        { { 0, -0.27f, 2 }, { 0, 0.31f, 0 } },
        { { -0.24f, -0.3f, 0 }, { 0, 0.03f, 1 }, { 0.24f, 0.36f, 2 } },
        { { -0.2f, -0.24f, 0 }, { 0.2f, -0.24f, 2 }, { -0.2f, 0.3f, 2 }, { 0.2f, 0.3f, 0 } },
        { { -0.23f, -0.3f, 0 }, { 0.23f, -0.3f, 2 }, { 0, 0.03f, 1 }, { -0.23f, 0.36f, 2 }, { 0.23f, 0.36f, 0 } },
        { { -0.2f, -0.34f, 2 }, { 0.2f, -0.34f, 2 }, { -0.2f, 0.07f, 1 }, { 0.2f, 0.07f, 1 }, { -0.2f, 0.41f, 1 }, { 0.2f, 0.41f, 1 } },
        { { -0.27f, -0.42f, 2 }, { 0, -0.31f, 2 }, { 0.27f, -0.2f, 2 }, { -0.19f, 0.11f, 1 }, { 0.19f, 0.11f, 1 }, { -0.19f, 0.43f, 1 }, { 0.19f, 0.43f, 1 } },
        { { -0.19f, -0.37f, 0 }, { 0.19f, -0.37f, 0 }, { -0.19f, -0.1f, 0 }, { 0.19f, -0.1f, 0 }, { -0.19f, 0.17f, 0 }, { 0.19f, 0.17f, 0 }, { -0.19f, 0.44f, 0 },
          { 0.19f, 0.44f, 0 } },
        { { -0.27f, -0.33f, 2 }, { 0, -0.33f, 2 }, { 0.27f, -0.33f, 2 }, { -0.27f, 0.05f, 1 }, { 0, 0.05f, 1 }, { 0.27f, 0.05f, 1 }, { -0.27f, 0.43f, 0 },
          { 0, 0.43f, 0 }, { 0.27f, 0.43f, 0 } },
    };
    if (n == 1) {
        float c = ca_circle(x, y, 0, 0.05f, 0.34f);
        ca_lay(p, c, aa, TA_GREEN, 1);
        ca_lay(p, c + 0.06f, aa, TA_FACE, 1);
        ca_lay(p, c + 0.1f, aa, TA_RED, 1);
        for (int k = 0; k < 8; k++) {
            float an = (float)k * 0.7853982f;
            ca_lay(p, ca_circle(x, y, 0.17f * cosf(an), 0.05f + 0.17f * sinf(an), 0.035f), aa, TA_FACE, 1);
        }
        ca_lay(p, ca_circle(x, y, 0, 0.05f, 0.07f), aa, TA_FACE, 1);
        return;
    }
    float r = n == 2 ? 0.2f : n == 3 ? 0.15f : n <= 5 ? 0.145f : n <= 7 ? 0.125f : 0.12f;
    for (int i = 0; i < n; i++)
        ta_dot(p, x, y, aa, m[n - 2][i].x, m[n - 2][i].y, r, col[m[n - 2][i].col]);
}

static inline void ta_bamboo(struct ca_px *p, float x, float y, float aa, int n)
{
    static const uint32_t col[3] = { TA_BLUE, TA_RED, TA_GREEN };
    static const struct ta_mark m[8][9] = {
        { { 0, -0.25f, 2 }, { 0, 0.31f, 2 } },
        { { 0, -0.25f, 2 }, { -0.2f, 0.31f, 2 }, { 0.2f, 0.31f, 2 } },
        { { -0.19f, -0.25f, 2 }, { 0.19f, -0.25f, 2 }, { -0.19f, 0.31f, 2 }, { 0.19f, 0.31f, 2 } },
        { { -0.26f, -0.25f, 2 }, { 0.26f, -0.25f, 2 }, { 0, 0.03f, 1 }, { -0.26f, 0.31f, 2 }, { 0.26f, 0.31f, 2 } },
        { { -0.24f, -0.25f, 2 }, { 0, -0.25f, 2 }, { 0.24f, -0.25f, 2 }, { -0.24f, 0.31f, 2 }, { 0, 0.31f, 2 }, { 0.24f, 0.31f, 2 } },
        { { 0, -0.38f, 1 }, { -0.24f, -0.02f, 2 }, { 0, -0.02f, 2 }, { 0.24f, -0.02f, 2 }, { -0.24f, 0.37f, 2 }, { 0, 0.37f, 2 }, { 0.24f, 0.37f, 2 } },
        { { -0.31f, -0.25f, 2 }, { -0.105f, -0.25f, 2 }, { 0.105f, -0.25f, 2 }, { 0.31f, -0.25f, 2 }, { -0.31f, 0.31f, 0 }, { -0.105f, 0.31f, 0 },
          { 0.105f, 0.31f, 0 }, { 0.31f, 0.31f, 0 } },
        { { -0.24f, -0.34f, 1 }, { 0, -0.34f, 0 }, { 0.24f, -0.34f, 2 }, { -0.24f, 0.04f, 1 }, { 0, 0.04f, 0 }, { 0.24f, 0.04f, 2 }, { -0.24f, 0.42f, 1 },
          { 0, 0.42f, 0 }, { 0.24f, 0.42f, 2 } },
    };
    if (n == 1) {                                           /* a bird, as on a real set */
        ca_lay(p, ca_tri(x, y, -0.12f, 0.1f, -0.36f, 0.48f, -0.14f, 0.42f), aa, TA_BLUE, 1);
        ca_lay(p, ca_tri(x, y, -0.06f, 0.16f, -0.12f, 0.52f, 0.06f, 0.4f), aa, TA_RED, 1);
        ca_lay(p, ca_smin(ca_circle(x, y, 0.0f, 0.1f, 0.2f), ca_circle(x, y, 0.1f, -0.18f, 0.12f), 0.12f), aa, TA_GREEN, 1);
        ca_lay(p, ca_tri(x, y, -0.16f, 0.02f, 0.1f, 0.06f, -0.22f, 0.26f), aa, TA_BLUE, 1);
        ca_lay(p, ca_tri(x, y, 0.19f, -0.22f, 0.36f, -0.16f, 0.19f, -0.11f), aa, 0xd98a1au, 1);
        ca_lay(p, ca_circle(x, y, 0.13f, -0.2f, 0.032f), aa, TA_FACE, 1);
        ca_lay(p, ca_circle(x, y, 0.07f, -0.34f, 0.045f), aa, TA_RED, 1);
        ca_lay(p, ca_seg(x, y, -0.02f, 0.28f, -0.02f, 0.44f) - 0.018f, aa, TA_RED, 1);
        ca_lay(p, ca_seg(x, y, 0.09f, 0.27f, 0.11f, 0.44f) - 0.018f, aa, TA_RED, 1);
        return;
    }
    float hw = n >= 8 ? 0.065f : 0.072f, hh = n <= 6 ? 0.22f : n == 7 ? 0.165f : n == 8 ? 0.23f : 0.17f;
    for (int i = 0; i < n; i++)
        ta_stick(p, x, y, aa, m[n - 2][i].x, m[n - 2][i].y, hw, hh, col[m[n - 2][i].col]);
}

static inline void ta_flower(struct ca_px *p, float x, float y, float aa, int k)
{
    static const uint32_t petal[4] = { 0xd6336cu, 0x7048e8u, 0xe8590cu, 0xc92a2au };
    static const int count[4] = { 5, 6, 8, 4 };
    ca_lay(p, ca_seg(x, y, 0, 0.05f, 0.02f, 0.5f) - 0.025f, aa, TA_GREEN, 1);
    ca_lay(p, ca_tri(x, y, 0.02f, 0.4f, 0.28f, 0.24f, 0.2f, 0.44f), aa, TA_GREEN, 1);
    ca_lay(p, ca_tri(x, y, 0.01f, 0.34f, -0.26f, 0.2f, -0.18f, 0.4f), aa, TA_GREEN, 1);
    for (int i = 0; i < count[k]; i++) {
        float an = (float)i * 6.2831853f / (float)count[k] - 1.5707963f;
        float r = count[k] > 6 ? 0.085f : count[k] > 4 ? 0.11f : 0.14f;
        ca_lay(p, ca_circle(x, y, 0.18f * cosf(an), -0.1f + 0.18f * sinf(an), r), aa, petal[k], 0.92f);
    }
    ca_lay(p, ca_circle(x, y, 0, -0.1f, 0.09f), aa, CA_GOLD, 1);
}

static inline void ta_season(struct ca_px *p, float x, float y, float aa, int k)
{
    static const uint32_t ring[4] = { 0x2f9e44u, 0xe8a400u, 0xc2561au, 0x1c7ed6u };
    float c = ca_circle(x, y, 0, 0.08f, 0.38f);
    ca_lay(p, fabsf(c) - 0.028f, aa, ring[k], 1);           /* the ring says "season": a flower has none */
    float u = x, v = y - 0.08f;
    if (k == 0) {                                           /* spring: a sprout */
        ca_lay(p, ca_seg(u, v, 0, -0.02f, 0, 0.24f) - 0.028f, aa, ring[k], 1);
        ca_lay(p, ca_smin(ca_circle(u, v, -0.11f, -0.08f, 0.1f), ca_tri(u, v, -0.22f, -0.2f, 0.0f, 0.02f, -0.12f, 0.0f), 0.03f), aa, ring[k], 1);
        ca_lay(p, ca_smin(ca_circle(u, v, 0.11f, -0.12f, 0.1f), ca_tri(u, v, 0.22f, -0.24f, 0.0f, -0.02f, 0.12f, -0.04f), 0.03f), aa, ring[k], 1);
    } else if (k == 1) {                                    /* summer: the sun */
        ca_lay(p, ca_circle(u, v, 0, 0, 0.12f), aa, ring[k], 1);
        for (int i = 0; i < 8; i++) {
            float an = (float)i * 0.7853982f;
            ca_lay(p, ca_seg(u, v, 0.18f * cosf(an), 0.18f * sinf(an), 0.27f * cosf(an), 0.27f * sinf(an)) - 0.022f, aa, ring[k], 1);
        }
    } else if (k == 2) {                                    /* autumn: a leaf */
        static const float leaf[22] = { 0, -0.27f, 0.07f, -0.12f, 0.2f, -0.17f, 0.17f, -0.02f, 0.27f, 0.03f, 0.1f, 0.15f, -0.1f, 0.15f, -0.27f, 0.03f,
                                        -0.17f, -0.02f, -0.2f, -0.17f, -0.07f, -0.12f };
        ca_lay(p, ca_poly(u, v, leaf, 11), aa, ring[k], 1);
        ca_lay(p, ca_seg(u, v, 0, -0.05f, 0, 0.27f) - 0.02f, aa, TA_INK, 0.7f);
    } else {                                                /* winter: a snowflake */
        for (int i = 0; i < 6; i++) {
            float an = (float)i * 1.0471976f - 1.5707963f, ex = 0.27f * cosf(an), ey = 0.27f * sinf(an);
            ca_lay(p, ca_seg(u, v, 0, 0, ex, ey) - 0.018f, aa, ring[k], 1);
            for (int s = -1; s <= 1; s += 2)
                ca_lay(p, ca_seg(u, v, ex * 0.6f, ey * 0.6f, ex * 0.6f + 0.09f * cosf(an + (float)s * 0.8f), ey * 0.6f + 0.09f * sinf(an + (float)s * 0.8f)) - 0.014f,
                       aa, ring[k], 1);
        }
    }
}

/* what is printed on the face; (x, y) from its centre, 1 = the face's width */
static inline void ta_print(struct ca_px *p, float x, float y, float aa, int kind)
{
    const char *idx = NULL;
    if (kind < 9) {
        ta_dots(p, x, y, aa, kind + 1);
        idx = TA_DIGIT[kind];
    } else if (kind < 18) {
        ta_bamboo(p, x, y, aa, kind - 9 + 1);
        idx = TA_DIGIT[kind - 9];
    } else if (kind < 27) {
        ca_lay(p, ta_str(TA_NUMERAL[kind - 18], x, y, 0.03f, -0.19f, 0.25f, 0.23f) - 0.04f, aa, TA_BLUE, 1);
        ca_lay(p, ta_str(TA_WAN, x, y, 0, 0.3f, 0.28f, 0.22f) - 0.042f, aa, TA_RED, 1);
        idx = TA_DIGIT[kind - 18];
    } else if (kind < 31) {
        ca_lay(p, ta_str(TA_WIND[kind - 27], x, y, 0, 0.12f, 0.33f, 0.39f) - 0.038f, aa, TA_INK, 1);
        idx = TA_LETTER[kind - 27];
    } else if (kind == 31) {
        ca_lay(p, ta_str(TA_ZHONG, x, y, 0, 0.02f, 0.3f, 0.47f) - 0.062f, aa, TA_RED, 1);
    } else if (kind == 32) {
        ca_lay(p, ta_str(TA_FA, x, y, 0, 0.02f, 0.34f, 0.46f) - 0.047f, aa, TA_GREEN, 1);
    } else if (kind == 33) {                                /* the white dragon: a frame */
        float o = ca_rbox(x, y, 0, 0.02f, 0.32f, 0.46f, 0.05f);
        ca_lay(p, fabsf(o + 0.035f) - 0.038f, aa, TA_BLUE, 1);
        ca_lay(p, fabsf(o + 0.14f) - 0.016f, aa, TA_BLUE, 1);
    } else if (kind < 38) {
        ta_flower(p, x, y, aa, kind - 34);
        idx = TA_DIGIT[kind - 34];
    } else {
        ta_season(p, x, y, aa, kind - 38);
        idx = TA_DIGIT[kind - 38];
    }
    if (idx)                                                /* the small number or letter at the corner */
        ca_lay(p, ta_str(idx, x, y, -0.36f, -0.52f, 0.055f, 0.08f) - 0.02f, aa, TA_INK, 0.9f);
}

static inline uint32_t ta_pack(const struct ca_px *p)       /* premultiplied floats to straight ARGB */
{
    if (p->a <= 0.002f)
        return 0;
    uint32_t a = (uint32_t)(ca_clamp(p->a, 0, 1) * 255 + 0.5f);
    uint32_t r = (uint32_t)ca_clamp(p->r / p->a + 0.5f, 0, 255), g = (uint32_t)ca_clamp(p->g / p->a + 0.5f, 0, 255), b = (uint32_t)ca_clamp(p->b / p->a + 0.5f, 0, 255);
    return a << 24 | r << 16 | g << 8 | b;
}

static inline uint32_t *tileart_tile(int kind, int fw, int fh, int d)
{
    int W = fw + d, H = fh + d;
    if (fw < 4 || fh < 4 || d < 0)
        return NULL;
    uint32_t *img = malloc((size_t)W * (size_t)H * 4);
    if (!img)
        return NULL;
    float u = (float)fw, r = u * 0.11f, hx = u / 2, hy = (float)fh / 2;
    for (int j = 0; j < H; j++) {
        for (int i = 0; i < W; i++) {
            float px = (float)i + 0.5f, py = (float)j + 0.5f;
            struct ca_px p = { 0, 0, 0, 0 };
            float whole = 1e9f, half = 1e9f;                /* the face drawn out along the diagonal: its thickness */
            for (int t = 0; t <= d; t++) {
                float s = ca_rbox(px, py, hx + (float)t, hy + (float)t, hx, hy, r);
                whole = fminf(whole, s);
                if (t <= d / 2)
                    half = fminf(half, s);
            }
            ca_lay(&p, whole, 1, TA_BACK_EDGE, 1);
            ca_lay(&p, whole + 1, 1, TA_BACK, 1);
            ca_lay(&p, half, 1, TA_SIDE, 1);
            float face = ca_rbox(px, py, hx, hy, hx, hy, r);
            ca_lay(&p, face, 1, TA_EDGE, 1);
            ca_lay(&p, face + 1, 1, TA_FACE, 1);
            if (face < -1)
                ta_print(&p, (px - hx) / u, (py - hy) / u, 1.0f / u, kind);
            img[(size_t)j * (size_t)W + (size_t)i] = ta_pack(&p);
        }
    }
    return img;
}

static inline uint32_t *tileart_tint(int fw, int fh, uint32_t argb)
{
    if (fw < 4 || fh < 4)
        return NULL;
    uint32_t *img = malloc((size_t)fw * (size_t)fh * 4);
    if (!img)
        return NULL;
    float hx = (float)fw / 2, hy = (float)fh / 2;
    for (int j = 0; j < fh; j++)
        for (int i = 0; i < fw; i++) {
            float cov = ca_cov(ca_rbox((float)i + 0.5f, (float)j + 0.5f, hx, hy, hx, hy, (float)fw * 0.11f), 1);
            img[(size_t)j * (size_t)fw + (size_t)i] = (uint32_t)((float)(argb >> 24) * cov + 0.5f) << 24 | (argb & 0xffffffu);
        }
    return img;
}

#endif
