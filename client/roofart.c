#include "roofart.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "matrixcat.h"
#include "matrixturtle.h"
#include "util.h"

/* ================================================================ Tom and Filip as pictures ================================================================ */

enum { P_SIT, P_STAND, P_WALK, P_JUMP, P_CLIMB, P_ROLL, P_PEEK, P_BRISTLE, P_SWIPE, P_BACK, P_LEAP, P_FALL, P_RUN };
#define LEAP_FRAMES 16
#define WALK_FRAMES 8
#define CLIMB_FRAMES 4
#define NSPRITES 320
#define SS 2                            /* samples along each side of a pixel */

struct sprite { int key, size; uint32_t *px; };
static struct sprite g_sprite[NSPRITES];
static int g_next;

static uint8_t g_fur[MCAT_GLYPHS][16], g_horn[16];
static const uint8_t *g_glyph[MCAT_GLYPHS], *g_smooth[MCAT_GLYPHS];

/* The models are dressed in letters in the Matrix room; here the "letters" are nearly solid with a few holes, which reads as fur and as horn. */
static void fur_make(void)
{
    if (g_glyph[0])
        return;
    uint32_t r = 2463534242u;
    memset(g_horn, 0xff, sizeof(g_horn));               /* Filip's shell is smooth */
    for (int i = 0; i < MCAT_GLYPHS; i++) {
        for (int j = 0; j < 16; j++) {
            r ^= r << 13;
            r ^= r >> 17;
            r ^= r << 5;
            g_fur[i][j] = (uint8_t)(0xffu & ~(1u << (r & 7)) & ~(j % 3 ? 0u : 1u << (r >> 8 & 7)));
        }
        g_glyph[i] = g_fur[i];
        g_smooth[i] = g_horn;
    }
}

static const float LDIR[3] = { -0.40f, 0.70f, -0.59f }, LCOL[3] = { 255, 236, 205 };

struct shot {
    float eye[3], right[3], up[3], fwd[3];
    float cu, cv;                       /* the middle of the picture, metres from the looked-at point along right / up */
    float span;                         /* the picture's width and height, metres */
};

static void look(struct shot *s, float tx, float ty, float elev, float span, float cv)
{
    const float dist = 14.0f;
    s->fwd[0] = 0;
    s->fwd[1] = -sinf(elev);
    s->fwd[2] = cosf(elev);
    s->right[0] = 1;
    s->right[1] = s->right[2] = 0;
    s->up[0] = 0;
    s->up[1] = cosf(elev);
    s->up[2] = sinf(elev);
    s->eye[0] = tx - s->fwd[0] * dist;
    s->eye[1] = ty - s->fwd[1] * dist;
    s->eye[2] = -s->fwd[2] * dist;
    s->cu = 0;
    s->cv = cv;
    s->span = span;
}

static void ray(const struct shot *s, float u, float v, float dn[3])
{
    const float dist = 14.0f;
    float len = 0;
    for (int i = 0; i < 3; i++) {
        dn[i] = s->fwd[i] * dist + s->right[i] * u + s->up[i] * v;
        len += dn[i] * dn[i];
    }
    len = sqrtf(len);
    for (int i = 0; i < 3; i++)
        dn[i] /= len;
}

static uint32_t *render(int size, const struct shot *s, const struct mcat *cat, const struct mturtle *tur)
{
    uint32_t *px = malloc((size_t)size * (size_t)size * 4);
    if (!px)
        return NULL;
    float inv_f = s->span / (float)(size * SS) / 14.0f;
    /* the models shine in the dark of the Matrix room: here the night takes some of it, and Filip is olive */
    static const float CAT[3] = { 0.86f, 0.74f, 0.62f }, TURTLE[3] = { 0.46f, 0.60f, 0.40f };
    const float *tint = cat ? CAT : TURTLE;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            float sum[3] = { 0, 0, 0 }, cover = 0;
            for (int k = 0; k < SS * SS; k++) {
                float u = s->cu + (((float)i + ((float)(k % SS) + 0.5f) / SS) / (float)size - 0.5f) * s->span;
                float v = s->cv - (((float)j + ((float)(k / SS) + 0.5f) / SS) / (float)size - 0.5f) * s->span;
                float dn[3], rgb[3] = { 0, 0, 0 }, through = 1;
                ray(s, u, v, dn);
                if (cat) {
                    if (!mcat_shade_in(cat, NULL, s->eye, dn, 100.0f, inv_f, rgb, &through))
                        continue;
                } else {
                    if (!mturtle_shade(tur, s->eye, dn, 100.0f, inv_f, rgb))
                        continue;
                    through = 0;
                }
                cover += 1 - LM_CLAMP(through, 0.0f, 1.0f);
                for (int c = 0; c < 3; c++)
                    sum[c] += rgb[c];
            }
            uint32_t a = (uint32_t)(LM_CLAMP(cover / (SS * SS), 0.0f, 1.0f) * 255 + 0.5f);
            if (a < 8) {
                px[j * size + i] = 0;
                continue;
            }
            uint32_t p = a << 24;
            for (int c = 0; c < 3; c++)
                p |= (uint32_t)LM_CLAMP(sum[c] / cover * tint[c], 0.0f, 255.0f) << (16 - 8 * c);
            px[j * size + i] = p;
        }
    }
    return px;
}

/* Tom's height on his feet, metres: the sizes of the pictures are counted by it */
#define TOM_M 0.62f

static uint32_t *tom_render(int pose, int frame, int face, int size)
{
    static struct mcat cat;
    fur_make();
    struct mcat_state st = { .yaw = face > 0 ? 1.95f : -1.95f };
    float t = 0.6f;
    switch (pose) {
    case P_SIT:
        st.yaw = face > 0 ? 2.45f : -2.45f;
        break;
    case P_STAND:
        st.stand = 1;
        break;
    case P_WALK:
        st.stand = st.walk = 1;
        st.dist = 0.34f * (float)frame / WALK_FRAMES;
        break;
    case P_RUN:                                         /* the long, flying gait of the cat's run */
        st.stand = st.walk = st.run = 1;
        st.dist = 0.34f * 1.78f * (float)frame / WALK_FRAMES;
        break;
    case P_JUMP:
        st.stand = st.stretch = 1;
        st.reach = 0.6f;
        break;
    case P_BRISTLE:                                     /* the back arched, the tail up and thick, hissing */
        st.stand = st.bristle = st.hiss = 1;
        break;
    case P_SWIPE:                                       /* flying at him paws first */
        st.stand = st.hiss = st.reach = st.stretch = 1;
        break;
    case P_BACK:                                        /* on his back, kicking */
        st.stand = st.hiss = st.back = st.kick = 1;
        t = 0.6f + 0.13f * (float)frame;
        break;
    case P_LEAP:                                        /* the paws go by leap_at; onto the fore paws the front comes down */
        st.stand = st.leap = 1;
        st.leap_at = (float)frame / (LEAP_FRAMES - 1);
        st.bow = LM_MAX(0, st.leap_at - 0.75f) * 2.0f;
        break;
    case P_FALL:                                        /* nearly head on, a little the way he was going; all four legs down and apart */
        st.yaw = face > 0 ? 2.70f : -2.70f;
        st.stand = st.splay = st.low = 1;              /* (the tail low: seen head on, one held up is a horn) */
        break;
    default:                                            /* climbing, seen from behind */
        st.yaw = 0;
        st.stand = st.climb = 1;
        st.climb_step = (float)frame / CLIMB_FRAMES;
        break;
    }
    const float cam[3] = { 0, 0.5f, -14.0f };
    mcat_pose_state(&cat, t, &st, cam, g_glyph, MCAT_GLYPHS, LDIR, LCOL, 0.9f);
    cat.att_k = 0;
    struct shot s;
    look(&s, 0, 0, 0.10f, TOM_M * 2.3f, TOM_M * 2.3f * 0.35f);      /* the floor 0.85 of the way down */
    return render(size, &s, &cat, NULL);
}

#define FILIP_SPAN 0.62f

static uint32_t *filip_render(int pose, int face, int size)
{
    static struct mturtle tur;
    fur_make();
    struct mturtle_state st = { .yaw = face > 0 ? 1.75f : -1.75f };
    st.pos[1] = 0.3f;
    struct shot s;
    if (pose == P_ROLL) {                               /* drawn in, seen from above: the window turns this picture round */
        st.yaw = 1.5708f;
        st.head_in = 0.85f;
        st.fore_in = st.hind_in = 0.8f;
        look(&s, 0, 0.3f, 1.45f, FILIP_SPAN, 0);
    } else {
        look(&s, 0, 0.3f, 0.35f, FILIP_SPAN * 1.45f, 0);
    }
    mturtle_pose_state(&tur, 0.6f, &st, g_smooth, MCAT_GLYPHS, LDIR, LCOL, 0.9f);
    tur.att_k = 0;
    tur.nbub = 0;
    return render(size, &s, NULL, &tur);
}

/* a picture turned by `angle` about its middle */
static uint32_t *turned(const uint32_t *src, int size, float angle)
{
    uint32_t *out = calloc((size_t)size * (size_t)size, 4);
    if (!out)
        return NULL;
    float cs = cosf(angle), sn = sinf(angle), h = (float)size / 2;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            float x = (float)i + 0.5f - h, y = (float)j + 0.5f - h;
            int u = (int)floorf(h + x * cs + y * sn), v = (int)floorf(h - x * sn + y * cs);
            if (u >= 0 && u < size && v >= 0 && v < size)
                out[j * size + i] = src[v * size + u];
        }
    }
    return out;
}

#define ROLL_FRAMES 12

static const uint32_t *sprite_get(int who, int pose, int frame, int face, int size)
{
    int key = who << 12 | pose << 8 | frame << 1 | (face > 0);
    for (int i = 0; i < NSPRITES; i++)
        if (g_sprite[i].px && g_sprite[i].key == key && g_sprite[i].size == size)
            return g_sprite[i].px;
    uint32_t *px;
    if (!who) {
        px = tom_render(pose, frame, face, size);
    } else if (pose == P_ROLL && frame) {
        const uint32_t *flat = sprite_get(1, P_ROLL, 0, 1, size);
        px = flat ? turned(flat, size, 6.2831853f * (float)frame / ROLL_FRAMES) : NULL;
    } else {
        px = filip_render(pose, face, size);
    }
    if (!px)
        return NULL;
    struct sprite *s = &g_sprite[g_next++ % NSPRITES];
    free(s->px);
    *s = (struct sprite){ .key = key, .size = size, .px = px };
    return px;
}

int roofart_sheet(const char *path)
{
    static const struct { int who, pose, frame, face; } SHOT[16] = {
        { 0, P_SIT, 0, 1 },  { 0, P_SIT, 0, -1 },  { 0, P_STAND, 0, 1 }, { 0, P_WALK, 0, 1 },
        { 0, P_FALL, 0, -1 }, { 0, P_FALL, 0, 1 },  { 0, P_JUMP, 0, 1 },  { 0, P_CLIMB, 1, 1 },
        { 1, P_ROLL, 0, 1 }, { 1, P_ROLL, 3, 1 },  { 1, P_ROLL, 6, 1 },  { 1, P_ROLL, 9, 1 },
        { 0, P_LEAP, 0, 1 }, { 0, P_LEAP, 6, 1 },    { 0, P_LEAP, 11, 1 },  { 0, P_LEAP, 15, 1 },
    };
    enum { N = 240 };
    static uint8_t out[4 * N][4 * N][3];
    for (int i = 0; i < 16; i++) {
        const uint32_t *s = sprite_get(SHOT[i].who, SHOT[i].pose, SHOT[i].frame, SHOT[i].face, N);
        for (int y = 0; y < N; y++)
            for (int x = 0; x < N; x++) {
                uint32_t p = s ? s[y * N + x] : 0, al = p >> 24;
                for (int c = 0; c < 3; c++)
                    out[i / 4 * N + y][i % 4 * N + x][c] = (uint8_t)(((p >> (16 - 8 * c) & 255) * al + (c == 2 ? 90u : 40u) * (255 - al)) / 255);
            }
    }
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    fprintf(f, "P6\n%d %d\n255\n", 4 * N, 4 * N);
    bool ok = fwrite(out, 1, sizeof(out), f) == sizeof(out);
    return fclose(f) == 0 && ok ? 0 : -1;
}

/* a picture of the two turned by `turn` forty-eighths of a circle (clockwise) about the middle of the body, which comes to the middle of the new picture */
static const uint32_t *sprite_turned(int who, int pose, int frame, int face, int size, int turn)
{
    turn = (turn % 48 + 48) % 48;
    int key = 1 << 28 | turn << 16 | who << 12 | pose << 8 | frame << 1 | (face > 0);
    for (int i = 0; i < NSPRITES; i++)
        if (g_sprite[i].px && g_sprite[i].key == key && g_sprite[i].size == size)
            return g_sprite[i].px;
    const uint32_t *src = sprite_get(who, pose, frame, face, size);
    uint32_t *px = src ? calloc((size_t)size * (size_t)size, 4) : NULL;
    if (!px)
        return NULL;
    float angle = 6.2831853f * (float)turn / 48, cs = cosf(angle), sn = sinf(angle);
    float h = (float)size / 2, py = who ? h : (float)size * 0.68f;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            uint32_t al = 0, r = 0, g = 0, b = 0;           /* the mean of four dots: no steps along the edges */
            for (int q = 0; q < 4; q++) {
                float x = (float)i + 0.25f + 0.5f * (float)(q & 1) - h, y = (float)j + 0.25f + 0.5f * (float)(q >> 1) - h;
                int u = (int)floorf(h + x * cs + y * sn), v = (int)floorf(py - x * sn + y * cs);
                if (u < 0 || u >= size || v < 0 || v >= size)
                    continue;
                uint32_t c = src[v * size + u], w = c >> 24;
                al += w;
                r += (c >> 16 & 255) * w;
                g += (c >> 8 & 255) * w;
                b += (c & 255) * w;
            }
            if (al)
                px[j * size + i] = (al / 4) << 24 | (r / al) << 16 | (g / al) << 8 | (b / al);
        }
    }
    struct sprite *s = &g_sprite[g_next++ % NSPRITES];
    free(s->px);
    *s = (struct sprite){ .key = key, .size = size, .px = px };
    return px;
}

void roofart_free(void)
{
    for (int i = 0; i < NSPRITES; i++) {
        free(g_sprite[i].px);
        g_sprite[i].px = NULL;
    }
}

/* ================================================================ the town ================================================================ */

struct pen {
    struct wlwin *w;
    int x0, y0, x1, y1;                 /* the picture: nothing is drawn outside */
    int c, d;                           /* a cell, and the depth of things (towards up and right) */
    bool off;                           /* the switch is on 'off': the blocks are ghosts */
};

static void fill(const struct pen *p, int x, int y, int w, int h, uint32_t rgb)
{
    int x1 = LM_MIN(x + w, p->x1), y1 = LM_MIN(y + h, p->y1);
    x = LM_MAX(x, p->x0);
    y = LM_MAX(y, p->y0);
    if (x1 > x && y1 > y)
        wlwin_fill(p->w, x, y, x1 - x, y1 - y, rgb);
}

static void round_fill(const struct pen *p, int x, int y, int w, int h, int r, uint32_t rgb)
{
    if (x >= p->x0 && y >= p->y0 && x + w <= p->x1 && y + h <= p->y1 && w > 0 && h > 0)
        wlwin_round_fill(p->w, x, y, w, h, LM_MIN(r, LM_MIN(w, h) / 2), rgb);
}

static void disc(const struct pen *p, int cx, int cy, int r, uint32_t rgb) { round_fill(p, cx - r, cy - r, r * 2, r * 2, r, rgb); }

static uint32_t mix(uint32_t a, uint32_t b, double t)
{
    uint32_t out = 0;
    t = LM_CLAMP(t, 0.0, 1.0);
    for (int s = 0; s <= 16; s += 8)
        out |= (uint32_t)((double)(a >> s & 255) * (1 - t) + (double)(b >> s & 255) * t) << s;
    return out;
}

static uint32_t hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x45d9f3bu;
    x ^= x >> 16;
    return x;
}

/* a row of houses with gabled and spired roofs and some lit windows; `shift` slides it (the camera leaning after Tom) */
static void houses(const struct pen *p, int shift, int base, int unit, uint32_t body, uint32_t lit, uint32_t seed, bool towers)
{
    int width = p->x1 - p->x0;
    int x = p->x0 - unit * 4 + shift;
    for (uint32_t i = 0; x < p->x0 + width + unit * 4; i++) {
        uint32_t h = hash(seed + i);
        int hw = unit * (2 + (int)(h % 3)), hh = unit * (2 + (int)(h >> 4) % 4);
        bool tower = towers && (h >> 9) % 7 == 0;
        if (tower) {
            hw = unit * 2;
            hh = unit * 7;
        }
        int top = base - hh;
        fill(p, x, top, hw, p->y1 - top, body);
        int roof = tower ? hw * 2 : hw / 2;
        for (int k = 0; k < roof; k += 2) {
            int half = hw / 2 * (roof - k) / LM_MAX(1, roof);
            fill(p, x + hw / 2 - half, top - k - 2, half * 2 + 1, 2, body);
        }
        for (int wy = top + unit / 2; wy < base - unit / 2; wy += unit)
            for (int wx = x + unit / 3; wx < x + hw - unit / 3; wx += unit * 2 / 3) {
                uint32_t q = hash(h + (uint32_t)(wx - x) * 131u + (uint32_t)(wy - top));
                if (q % 6 == 0)
                    fill(p, wx, wy, LM_MAX(2, unit / 5), LM_MAX(2, unit / 3), lit);
            }
        x += hw + (int)(h >> 14) % 3;
    }
}

static void sky(const struct pen *p, const struct roof_game *g, double time)
{
    int H = p->y1 - p->y0, W = p->x1 - p->x0, c = p->c;
    for (int y = p->y0; y < p->y1; y += 3) {
        double t = (double)(y - p->y0) / H;
        fill(p, p->x0, y, W, 3, t < 0.7 ? mix(0x0a1028u, 0x27305cu, t / 0.7) : mix(0x27305cu, 0x6a4a66u, (t - 0.7) / 0.3));
    }
    for (int i = 0; i < 60; i++) {
        uint32_t h = hash((uint32_t)i + 77u);
        bool bright = sin(time * 1.7 + i) > 0.6;
        fill(p, p->x0 + (int)(h % (uint32_t)LM_MAX(1, W)), p->y0 + (int)(h >> 11) % LM_MAX(1, H / 2), 2, 2, bright ? 0xffffffu : 0x8f9ac8u);
    }
    int lean = (int)((g->x - ROOF_COLS / 2) * c);
    int mx = p->x0 + W * 3 / 4 - lean / 60, my = p->y0 + c * 3;
    disc(p, mx, my, c * 7 / 4, 0x202a52u);
    disc(p, mx, my, c * 5 / 4, 0xf3efd2u);
    disc(p, mx - c / 3, my - c / 4, c / 4, 0xddd7b4u);
    disc(p, mx + c / 3, my + c / 3, c / 6, 0xddd7b4u);
    houses(p, -lean / 24, p->y0 + H * 3 / 4, c, 0x1e2548u, 0x8a6f48u, 11u, true);
    houses(p, -lean / 10, p->y0 + H * 15 / 16, c * 5 / 4, 0x151a34u, 0xd9a552u, 503u, false);
}

static bool solid_ch(char c) { return c == ROOF_TILE || c == ROOF_WALL || c == ROOF_LOOSE || c == ROOF_BLOCK; }

static char cell_at(const struct roof_game *g, int x, int y)
{
    if (x < 0 || x >= ROOF_COLS || y < 0 || y >= ROOF_ROWS)
        return ROOF_AIR;
    return g->cell[y][x] == ROOF_BLOCK && g->off ? ROOF_AIR : g->cell[y][x];       /* a red block the switch has taken is not there at all */
}

/* the top and right faces of a block whose front is (x, y, w, h) */
static void depth_faces(const struct pen *p, int x, int y, int w, int h, uint32_t top, uint32_t side, bool has_top, bool has_side)
{
    for (int k = 0; k < p->d; k++) {
        if (has_top)
            fill(p, x + k, y - 1 - k, w, 1, k == p->d - 1 ? mix(top, 0xffffffu, 0.25) : top);
        if (has_side)
            fill(p, x + w + k, y - 1 - k, 1, h, side);
    }
}

static void block(const struct pen *p, const struct roof_game *g, int gx, int gy, int x, int y)
{
    char ch = g->cell[gy][gx];
    int c = p->c;
    bool top = !solid_ch(cell_at(g, gx, gy - 1)), side = !solid_ch(cell_at(g, gx + 1, gy)) && gx + 1 < ROOF_COLS;
    if (ch == ROOF_TILE) {
        depth_faces(p, x, y, c, c, 0xb4563au, 0x4a2018u, top, side);
        fill(p, x, y, c, c, 0x7a3626u);
        for (int row = 0; row < 3; row++) {             /* courses of tiles, each half a tile on from the one above */
            int ty = y + row * c / 3, th = (row + 1) * c / 3 - row * c / 3;
            fill(p, x, ty, c, LM_MAX(1, th / 3), 0x93442fu);
            fill(p, x, ty + th - 1, c, 1, 0x4f2117u);
            fill(p, x + ((gx + row) % 2 ? c / 4 : c * 3 / 4), ty, 1, th, 0x4f2117u);
        }
        fill(p, x, y, c, LM_MAX(2, c / 7), 0xd0714au);  /* the eave catches the moon */
    } else if (ch == ROOF_WALL) {
        depth_faces(p, x, y, c, c, 0x8a909cu, 0x3a3e47u, top, side);
        fill(p, x, y, c, c, 0x646a75u);
        fill(p, x, y + c / 2, c, 1, 0x3a3e47u);
        fill(p, x + (gy % 2 ? c / 3 : c * 2 / 3), y, 1, c / 2, 0x3a3e47u);
    } else if (ch == ROOF_BLOCK) {                      /* red while it is there, nothing at all once the switch has taken it */
        if (!p->off) {
            depth_faces(p, x, y, c, c, 0xff6b6bu, 0x7a1f2au, top, side);
            fill(p, x, y, c, c, 0xd23c4au);
            fill(p, x + c / 6, y + c / 6, c * 2 / 3, c * 2 / 3, 0xe5606cu);
            fill(p, x, y, c, LM_MAX(2, c / 7), 0xff8a8au);
        }
    } else {                                            /* a loose plank with a gap and a crack */
        depth_faces(p, x + 1, y, c - 3, c / 2, 0xc59a66u, 0x5a4128u, top, side);
        fill(p, x + 1, y, c - 3, c / 2, 0x94704au);
        fill(p, x + c / 2, y, 2, c / 4, 0x3f2d1cu);
        fill(p, x + c / 2 - 2, y + c / 4, 2, c / 4, 0x3f2d1cu);
    }
}

static void thing(const struct pen *p, char ch, int gx, int gy, int x, int y, double time)
{
    int c = p->c, d = p->d, mx = x + c / 2 + d / 2;
    (void)gy;
    switch (ch) {
    case ROOF_LADDER: {                                         /* two rails and evenly set rungs, a dark edge on their right for the depth */
        int rail = LM_MAX(2, c / 9), edge = LM_MAX(1, c / 14), lx = x + c / 6 + d / 2, rx = x + c * 5 / 6 - rail + d / 2, up = y - d / 2;
        for (int k = 0; k < 3; k++) {
            int ry = up + k * c / 3 + c / 6;
            fill(p, lx + rail, ry, rx - lx - rail, LM_MAX(2, c / 10), 0xd2a95fu);
            fill(p, lx + rail, ry + LM_MAX(2, c / 10), rx - lx - rail, edge, 0x6b4f27u);
        }
        fill(p, lx, up, rail, c, 0xedc983u);
        fill(p, rx, up, rail, c, 0xedc983u);
        fill(p, lx + rail, up, edge, c, 0x8a6a35u);
        fill(p, rx + rail, up, edge, c, 0x8a6a35u);
        break;
    }
    case ROOF_COIN: {                                           /* a fish, bobbing */
        int cy = y + c / 2 - d / 2 + (int)(sin(time * 3 + gx) * c / 10);
        round_fill(p, mx - c / 3, cy - c / 6, c / 2, c / 3, c / 6, 0xffcf3fu);
        for (int k = 0; k < c / 4; k++)
            fill(p, mx + c / 8 + k, cy - k / 2 - 1, 1, k + 2, 0xf0a81cu);
        fill(p, mx - c / 5, cy - c / 12, LM_MAX(2, c / 10), LM_MAX(2, c / 10), 0x3a2606u);
        break;
    }
    case ROOF_FIRE: {                                           /* a chimney pot with a fire in it, and its smoke */
        depth_faces(p, x + c / 5, y + c / 2, c * 3 / 5, c / 2, 0xa5503au, 0x4a2018u, true, true);
        fill(p, x + c / 5, y + c / 2, c * 3 / 5, c / 2, 0x84382au);
        fill(p, x + c / 8, y + c * 2 / 5, c * 3 / 4, c / 6, 0xb4563au);
        for (int i = 0; i < 3; i++) {
            int h = c / 3 + (int)((sin(time * 11 + i * 2.1 + gx) + 1) * c / 9);
            round_fill(p, x + c / 4 + i * c / 6 + d / 3, y + c * 2 / 5 - h, c / 4, h, c / 8, i == 1 ? 0xffd43bu : 0xff6d1cu);
        }
        for (int i = 0; i < 3; i++) {
            double f = fmod(time * 0.5 + i / 3.0 + gx * 0.13, 1.0);
            disc(p, mx + (int)(f * c / 2), y - (int)(f * c * 1.6), 2 + (int)((1 - f) * c / 7), mix(0x8b90a4u, 0x27305cu, f));
        }
        break;
    }
    case ROOF_LINE: {                                           /* a washing line with the washing */
        int sag = c / 8;
        fill(p, x, y + sag, c, 2, 0xe8e8e8u);
        fill(p, x + c / 6, y + sag + 2, c / 3, c / 2, gx % 2 ? 0x7fb2f0u : 0xf0f0f0u);
        fill(p, x + c * 3 / 5, y + sag + 2, c / 4, c / 3, 0xe8707au);
        break;
    }
    case ROOF_DRAIN:
        round_fill(p, x + 1, y + c - c / 3 - d / 2, c - 2, c / 3, c / 8, 0x303848u);
        for (int i = 1; i < 4; i++)
            fill(p, x + i * c / 4, y + c - c / 3 - d / 2 + 2, LM_MAX(1, c / 12), c / 3 - 4, 0x0b0e14u);
        break;
    case ROOF_HATCH: {                                          /* a dormer window with a lamp behind it */
        depth_faces(p, x - c / 6, y + c / 6, c * 4 / 3, c * 5 / 6, 0x8a5a44u, 0x3a241au, true, true);
        fill(p, x - c / 6, y + c / 6, c * 4 / 3, c * 5 / 6, 0x6a4534u);
        fill(p, x + c / 8, y + c / 3, c * 3 / 4, c * 2 / 3, 0x2a1c12u);
        fill(p, x + c / 4, y + c * 2 / 5, c / 2, c / 2, mix(0x7a4a10u, 0xffb540u, 0.5 + 0.2 * sin(time * 5 + gx)));
        break;
    }
    case ROOF_BOOST:
    case ROOF_BOOST2:
    case ROOF_BOOST3: {                                         /* a lightning bolt in a glowing ring, bobbing; the colour and the dots above say how fast */
        int tier = ch == ROOF_BOOST ? 1 : ch == ROOF_BOOST2 ? 2 : 3;
        uint32_t ring = tier == 1 ? 0x3fc7ffu : tier == 2 ? 0x6fe35bu : 0xffa13bu;
        int cx = mx - d / 2, cy = y + c / 2 - d / 2 + (int)(sin(time * 4 + gx) * c / 12), r = c * 2 / 5;
        disc(p, cx, cy, r, ring);
        disc(p, cx, cy, r - LM_MAX(1, c / 12), 0x0e2a46u);
        int h = r * 3 / 2, half = h / 2, w = LM_MAX(2, c / 5), top = cy - half;
        for (int k = 0; k < half; k++) {                        /* two slanted bars and the step between them */
            int off = (r * 2 / 3) * k / half;
            fill(p, cx + r / 3 - off, top + k, w, 1, 0xffe14bu);
            fill(p, cx + r / 5 - off, cy + k, w, 1, 0xffe14bu);
        }
        fill(p, cx - r / 5, cy - 1, r * 3 / 4, 2, 0xffe14bu);
        for (int i = 0; i < tier; i++)
            disc(p, cx + (2 * i - tier + 1) * LM_MAX(2, c / 8), y + LM_MAX(2, c / 12) - d / 2, LM_MAX(1, c / 14), ring);
        break;
    }
    case ROOF_BLUE:
    case ROOF_RED: {                                            /* a plate on the roof; the one that would do something now is raised and lit */
        bool blue = ch == ROOF_BLUE, live = blue != p->off, base = 0 == 0;
        int ph = live ? c / 3 : c / 6, py = y + c - ph - d / 2;
        (void)base;
        round_fill(p, x + c / 8, py, c * 3 / 4, ph, c / 8, blue ? 0x24408au : 0x7a1f2au);
        round_fill(p, x + c / 8, py, c * 3 / 4, LM_MAX(2, ph * 2 / 3), c / 10, blue ? (live ? 0x5b8cff : 0x34508a) : (live ? 0xff5560 : 0x8a3a42));
        break;
    }
    case ROOF_VANE: {
        int turn = (int)(cos(time * 1.3) * c * 0.55);
        fill(p, mx - 1, y - c / 4, LM_MAX(2, c / 10), c + c / 4 - d / 2, 0xc7cbd4u);
        fill(p, mx - abs(turn), y - c / 6, abs(turn) * 2 + 1, LM_MAX(2, c / 9), 0x69db7cu);
        for (int k = 0; k < c / 3; k++) {                       /* the arrow head, on the side it points to */
            int ax = turn >= 0 ? mx + abs(turn) - k : mx - abs(turn) + k;
            fill(p, ax, y - c / 6 - k / 2, 1, k + LM_MAX(2, c / 9), 0x69db7cu);
        }
        disc(p, mx, y - c / 4, LM_MAX(2, c / 8), 0xffd43bu);
        break;
    }
    default:
        break;
    }
}

/* the shadow on the first floor under a point */
static void shadow(const struct pen *p, const struct roof_game *g, int cx, int feet, int width, int gx, int gy, int oy)
{
    for (int y = gy + 1; y < ROOF_ROWS; y++) {
        char ch = cell_at(g, gx, y);
        if (solid_ch(ch)) {
            int fy = oy + y * p->c;
            double fade = 1.0 - (double)LM_MAX(0, fy - feet) / (p->c * 6);
            if (fade > 0.1) {
                int w = (int)(width * (0.5 + 0.5 * fade));
                round_fill(p, cx - w / 2 + p->d / 2, fy - p->d * 3 / 4, w, LM_MAX(2, p->d / 2), p->d / 4, mix(0xb4563au, 0x3a140cu, fade));
            }
            return;
        }
        if (ch == ROOF_LINE || ch == ROOF_LADDER)
            return;
    }
}

static double slide(int from, int to, double t) { return abs(to - from) > 1 ? to : from + (to - from) * t; }

/* the sprite of one of the two about the point (cx, cy) */
static void put(const struct pen *p, const uint32_t *s, int cx, int cy, int side)
{
    int sc = wlwin_scale(p->w), x = cx - side / 2, y = cy - side / 2;
    if (s && x >= p->x0 - p->c * 2 && x + side <= p->x1 + p->c * 2)
        wlwin_blit_px_over(p->w, x, y, s, side * sc, side * sc, side * sc);
}

/* the dust: soft round puffs that churn, thin enough for what is under them to be seen */
static void cloud(const struct pen *p, int cx, int cy, double time)
{
    enum { N = 14 };
    static uint32_t *px;
    static int cap;
    int sc = wlwin_scale(p->w), w = p->c * 6, h = p->c * 4, pw = w * sc, ph = h * sc;
    if (pw * ph > cap) {
        free(px);
        cap = pw * ph;
        px = malloc((size_t)cap * 4);
        if (!px) {
            cap = 0;
            return;
        }
    }
    float at[N][3], c = (float)(p->c * sc);
    for (int i = 0; i < N; i++) {
        double a = i * 6.2831853 / N + time * (i % 2 ? 3.1 : -2.2), far = i < 4 ? 0.5 : 1.5 + 0.3 * sin(time * 9 + i);
        at[i][0] = (float)pw / 2 + (float)(cos(a) * far) * c;
        at[i][1] = (float)ph / 2 + (float)(sin(a) * far * 0.6) * c;
        at[i][2] = (float)(0.55 + 0.2 * sin(time * 11 + i * 2.3)) * c;
    }
    for (int j = 0; j < ph; j++) {
        for (int i = 0; i < pw; i++) {
            float clear = 1;
            for (int k = 0; k < N; k++) {
                float dx = (float)i - at[k][0], dy = (float)j - at[k][1], r = at[k][2], d2 = dx * dx + dy * dy;
                if (d2 < r * r)
                    clear *= 1 - 0.36f * LM_MIN(1.0f, (1 - sqrtf(d2) / r) * 1.3f);
            }
            uint32_t a = (uint32_t)(LM_MIN(1 - clear, 0.62f) * 255);
            px[j * pw + i] = a ? a << 24 | 0xcfc8dcu : 0;
        }
    }
    if (cx - w / 2 >= p->x0 - p->c * 3 && cx + w / 2 <= p->x1 + p->c * 3)
        wlwin_blit_px_over(p->w, cx - w / 2, cy - h / 2, px, pw, ph, pw);
}

/* Tom is caught: he and the Filip who got him go round and round each other under a thin cloud of dust (without a Filip - a hot pot, the clock - Tom
 * thrashes alone). The fight goes in beats: at each he takes another pose and another tilt. */
static void scuffle(const struct pen *p, const struct roof_game *g, const struct roofart_view *v, int cx, int feet)
{
    static const struct { int pose, turn; } TOM[] = {
        { P_BRISTLE, 0 }, { P_SWIPE, -4 }, { P_JUMP, 12 }, { P_BACK, 0 }, { P_SWIPE, 8 }, { P_BRISTLE, -8 }, { P_JUMP, 24 }, { P_BACK, 4 },
    };
    int c = p->c, sc = wlwin_scale(p->w), lift = p->d / 2, mx = cx + lift, my = feet - c - lift;
    bool filip = false;
    for (int i = 0; i < ROOF_MAX_BARRELS; i++)
        filip |= g->barrel[i].used && g->barrel[i].x == g->x && g->barrel[i].y == g->y;
    int beat = (int)(v->time * 4.5);
    double a = v->time * 6.5, far = filip ? 1.25 : 0.4;
    int face = -sin(a) >= 0 ? 1 : -1;                      /* each looks the way he runs */
    int tx = mx + (int)(cos(a) * c * far), ty = my + (int)(sin(a) * c * 0.55) - (int)(fabs(sin(v->time * 14)) * c * 0.35);
    int fx = mx - (int)(cos(a) * c * far), fy = my - (int)(sin(a) * c * 0.55) - (int)(fabs(cos(v->time * 11)) * c * 0.35);
    int tom = c * 3, turtle = c * 5 / 2;
    for (int order = 0; order < 2; order++) {              /* the one farther back first */
        if ((order == 0) == (sin(a) < 0)) {
            int k = beat % (int)(sizeof(TOM) / sizeof(TOM[0]));
            put(p, sprite_turned(0, TOM[k].pose, TOM[k].pose == P_BACK ? beat / 2 % 2 : 0, face, tom * sc, TOM[k].turn), tx, ty, tom);
        } else if (filip) {
            if (beat / 3 % 2)                               /* drawn into his shell and spinning ... */
                put(p, sprite_turned(1, P_ROLL, 0, 1, turtle * sc * 3 / 4, (int)(v->time * 80)), fx, fy, turtle * 3 / 4);
            else                                            /* ... then out again, snapping */
                put(p, sprite_turned(1, P_PEEK, 0, -face, turtle * sc, beat % 2 ? 4 : -4), fx, fy, turtle);
        }
    }
    cloud(p, mx, my, v->time);
    for (int i = 0; i < 4; i++) {                           /* stars fly */
        double f = fmod(v->time * 1.6 + i / 4.0, 1.0), b = i * 2.1 + floor(v->time * 1.6 + i / 4.0) * 1.3;
        int sx = mx + (int)(cos(b) * c * (1.0 + f * 1.8)), sy = my - (int)(fabs(sin(b)) * c * (0.8 + f * 1.3));
        fill(p, sx - 4, sy - 1, 9, 3, 0xffe25au);
        fill(p, sx - 1, sy - 4, 3, 9, 0xffe25au);
    }
}

/* the dust a boosted Tom kicks up behind him: puffs along the way he came, older ones bigger, higher and paler */
static void dust(const struct pen *p, const struct roof_game *g, const struct roofart_view *v, int cx, int feet)
{
    if (!g->boost || g->x == g->px || g->y != g->py || v->still || g->dead)
        return;
    int tier = g->rate - 2, n = 2 + tier * 2, c = p->c, dir = g->x > g->px ? 1 : -1, lift = p->d / 2;
    for (int k = n - 1; k >= 0; k--) {
        double age = (k + 1.0) / n;
        int bx = cx - dir * (int)((0.55 + 0.4 * k) * c), r = LM_MAX(2, (int)(c / 9 + age * c / 3));
        int by = feet - r / 2 - (int)(age * c * 0.45 + sin(v->time * 7 + k * 1.7) * c / 24);
        disc(p, bx + lift, by - lift, r, mix(0xd2c2a6u, 0x2a3260u, age * 0.8));
    }
}

void roofart_paint(struct wlwin *w, const struct roof_game *g, const struct roofart_view *v)
{
    int c = v->cell, sc = wlwin_scale(w);
    struct pen p = { .w = w, .x0 = v->ox, .y0 = v->oy, .x1 = v->ox + c * ROOF_COLS, .y1 = v->oy + c * ROOF_ROWS, .c = c, .d = LM_MAX(2, c * 5 / 16), .off = g->off };
    sky(&p, g, v->time);
    for (int y = ROOF_ROWS - 1; y >= 0; y--)
        for (int x = 0; x < ROOF_COLS; x++)
            if (solid_ch(g->cell[y][x]))
                block(&p, g, x, y, v->ox + x * c, v->oy + y * c);
    for (int y = 0; y < ROOF_ROWS; y++)
        for (int x = 0; x < ROOF_COLS; x++)
            if (!solid_ch(g->cell[y][x]))
                thing(&p, g->cell[y][x], x, y, v->ox + x * c, v->oy + y * c, v->time);

    int lift = p.d / 2;                                     /* the two stand in the middle of the roof's depth, not on its front edge */
    for (int i = 0; i < ROOF_MAX_BARRELS; i++) {            /* Filip, as many of him as the hatches let out */
        const struct roof_barrel *b = &g->barrel[i];
        if (!b->used || (g->dead && b->x == g->x && b->y == g->y))        /* that one is in the cloud with Tom */
            continue;
        double bx = slide(b->px, b->x, v->rt), by = slide(b->py, b->y, v->rt);
        int cx = v->ox + (int)((bx + 0.5) * c), feet = v->oy + (int)((by + 1) * c);
        shadow(&p, g, cx, feet, c, b->x, (b->y), v->oy);
        bool rolls = !b->falling && !b->climbing;
        int side = rolls ? c * 5 / 4 : c * 7 / 4;
        int frame = 0;
        if (rolls) {
            double turn = bx * ROLL_FRAMES / 3.0;           /* a turn every three cells */
            frame = ((int)floor(turn) % ROLL_FRAMES + ROLL_FRAMES) % ROLL_FRAMES;
        }
        const uint32_t *s = sprite_get(1, rolls ? P_ROLL : P_PEEK, frame, rolls ? 1 : b->dir, side * sc);
        int top = rolls ? feet - side * 7 / 8 : feet - side * 3 / 4;
        if (s && cx - side / 2 >= p.x0 && cx + side / 2 <= p.x1 && top >= p.y0 && top + side <= p.y1 + c)
            wlwin_blit_px_over(w, cx - side / 2 + lift, top - lift, s, side * sc, side * sc, side * sc);
    }

    if (g->y >= ROOF_ROWS)
        return;
    double tx = slide(g->px, g->x, v->st), ty = slide(g->py, g->y, v->st);
    int cx = v->ox + (int)((tx + 0.5) * c), feet = v->oy + (int)((ty + 1) * c);
    if (g->dead) {
        scuffle(&p, g, v, cx, feet);
        return;
    }
    shadow(&p, g, cx, feet, c, g->x, g->y, v->oy);
    dust(&p, g, v, cx, feet);
    bool on_ladder = cell_at(g, g->x, g->y) == ROOF_LADDER;
    /* A leap goes by steps in the rules (up, up, along, down, down); it is drawn as a parabola through the same beginning and end */
    double leap = -1;
    if (g->arc >= 1 && g->arc <= 5 && !g->jkind && !g->caught && !v->still) {
        static const int HIGH[] = { 0, 1, 2, 2, 1, 0 };
        if (g->py - g->y == HIGH[g->arc] - HIGH[g->arc - 1]) {      /* nothing has got in its way */
            leap = (g->arc - 1 + v->st) / 5.0;
            double by_steps = HIGH[g->arc - 1] + (HIGH[g->arc] - HIGH[g->arc - 1]) * v->st;
            feet -= (int)lround((2.3 * 4 * leap * (1 - leap) - by_steps) * c);
        }
    }
    char under = cell_at(g, g->x, g->y + 1);
    bool floor = (solid_ch(under) && !(under == ROOF_BLOCK && g->off)) || under == ROOF_LINE;
    /* straight down, the last step onto the floor too */
    bool dropping = g->y > g->py && g->x == g->px && !g->jump && !g->arc && !on_ladder && under != ROOF_LADDER && v->st < 0.9 && !v->still;
    int pose = P_SIT, frame = 0, tilt = 0;                  /* wherever he comes to a stop, he sits down */
    if (g->caught && g->x != g->px && v->st < 0.95 && !v->still) {
        pose = P_JUMP;                                      /* (while he is still on his way sideways into the ladder) */
    } else if (leap >= 0) {
        /* one smooth leap: the nose follows the curve, up as he pushes off and down to the fore paws */
        pose = P_LEAP;
        frame = (int)lround(leap * (LEAP_FRAMES - 1));
        tilt = (int)lround((leap - 0.5) * (g->x != g->px ? 8.0 : 4.0)) * g->face;       /* 48ths: up to 30 degrees either way, half that straight up */
        if (leap > 0.85)                                    /* levelling out as the paws take the weight */
            tilt = (int)lround(tilt - (tilt - 2 * g->face) * (leap - 0.85) / 0.15);
    } else if (g->jump) {
        pose = P_JUMP;                                      /* (about to take off) */
    } else if ((g->y != g->py && g->x == g->px && (on_ladder || under == ROOF_LADDER)) || (on_ladder && !floor)) {
        pose = P_CLIMB;                                     /* climbing, or holding on half way up */
        frame = ((int)(ty * 2)) % CLIMB_FRAMES;
    } else if (g->x != g->px && !v->still && g->boost && g->rate >= 4) {
        pose = P_RUN;                                       /* the faster boosts: a run, the body leaning into it */
        frame = ((int)(tx * WALK_FRAMES / 3)) % WALK_FRAMES;
        tilt = (g->rate >= 5 ? 3 : 2) * g->face;
    } else if (g->x != g->px && !v->still) {
        pose = P_WALK;
        frame = ((int)(tx * WALK_FRAMES / 2)) % WALK_FRAMES;
    } else if (dropping || (!floor && under != ROOF_LADDER)) {       /* (the top of a ladder holds him too) */
        pose = P_FALL;
    }
    int side = c * 5 / 2;
    int face = pose == P_CLIMB ? 1 : g->face;
    if (tilt) {                                             /* turned about the middle of his body, which is 0.17 of the picture above his feet */
        put(&p, sprite_turned(0, pose, frame, face, side * sc, tilt), cx + lift, feet - side * 17 / 100 - lift, side);
        return;
    }
    const uint32_t *s = sprite_get(0, pose, frame, face, side * sc);
    if (s) {
        /* the cat's floor is 0.85 of the way down the picture (tom_render) */
        int px = cx - side / 2, py = feet - side * 85 / 100;
        if (px >= p.x0 - c * 2 && px + side <= p.x1 + c * 2)
            wlwin_blit_px_over(w, px + lift, py - lift, s, side * sc, side * sc, side * sc);
    }
}

void roofart_icon(struct wlwin *w, char c, int x, int y, int cell)
{
    static struct roof_game g;
    struct pen p = { .w = w, .x0 = x - cell / 4, .y0 = y - cell / 2, .x1 = x + cell * 3 / 2, .y1 = y + cell, .c = cell, .d = LM_MAX(2, cell * 5 / 16) };
    memset(g.cell, ROOF_AIR, sizeof(g.cell));
    g.cell[1][1] = c;
    g.cell[0][1] = g.cell[1][2] = ROOF_AIR;
    if (c == ROOF_START) {
        const uint32_t *s = sprite_get(0, P_SIT, 0, 1, cell * 2 * wlwin_scale(w));
        if (s)
            wlwin_blit_px_over(w, x - cell / 2, y - cell * 7 / 10, s, cell * 2 * wlwin_scale(w), cell * 2 * wlwin_scale(w), cell * 2 * wlwin_scale(w));
    } else if (c == 'o') {                                  /* Filip in his shell */
        int side = cell * 3 / 2 * wlwin_scale(w);
        const uint32_t *s = sprite_get(1, P_ROLL, 0, 1, side);
        if (s)
            wlwin_blit_px_over(w, x - cell / 4, y - cell / 4, s, side, side, side);
    } else if (solid_ch(c)) {
        block(&p, &g, 1, 1, x, y);
    } else {
        thing(&p, c, 1, 1, x, y, 0);
    }
}
