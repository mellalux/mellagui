/* ficons.c - see ficons.h. */
#include <math.h>
#include <string.h>

#include "ficons.h"
#include "theme.h"
#include "uikit.h"
#include "util.h"

/* A pixel of straight ARGB laid over what is in the picture. */
void ficon_put_px(uint32_t *buf, int P, int x, int y, uint32_t rgb, double alpha)
{
    if (x < 0 || y < 0 || x >= P || y >= P || alpha <= 0)
        return;
    if (alpha > 1)
        alpha = 1;
    uint32_t d = buf[(size_t)y * (size_t)P + (size_t)x];
    double da = (double)(d >> 24) / 255.0, oa = alpha + da * (1 - alpha);
    uint32_t out = (uint32_t)(oa * 255.0 + 0.5) << 24;
    for (int sh = 0; sh <= 16; sh += 8) {
        double c = ((double)((rgb >> sh) & 255) * alpha + (double)((d >> sh) & 255) * da * (1 - alpha)) / (oa > 0 ? oa : 1);
        out |= (uint32_t)(c > 255 ? 255 : c + 0.5) << sh;
    }
    buf[(size_t)y * (size_t)P + (size_t)x] = out;
}

/* Coverage of a rounded rectangle (units of P) at a pixel. */
static double rr_cov(double fx, double fy, double x0, double y0, double x1, double y1, double r, double P)
{
    double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, hx = (x1 - x0) / 2 - r, hy = (y1 - y0) / 2 - r;
    double qx = fabs(fx - cx) - hx, qy = fabs(fy - cy) - hy;
    double d = sqrt((qx > 0 ? qx : 0) * (qx > 0 ? qx : 0) + (qy > 0 ? qy : 0) * (qy > 0 ? qy : 0)) + (qx > qy ? (qx < 0 ? qx : 0) : (qy < 0 ? qy : 0)) - r;
    double c = 0.5 - d * P;
    return c < 0 ? 0 : c > 1 ? 1 : c;
}

/* A rounded rectangle with a vertical gradient from `top` to `bot` (colours 0xRRGGBB). */
static void rr_fill(uint32_t *buf, int P, double x0, double y0, double x1, double y1, double r, uint32_t top, uint32_t bot, double alpha)
{
    int ya = (int)floor(y0 * P) - 1, yb = (int)ceil(y1 * P) + 1, xa = (int)floor(x0 * P) - 1, xb = (int)ceil(x1 * P) + 1;
    for (int y = ya; y < yb; y++)
        for (int x = xa; x < xb; x++) {
            double c = rr_cov(((double)x + 0.5) / P, ((double)y + 0.5) / P, x0, y0, x1, y1, r, P);
            if (c <= 0)
                continue;
            double t = ((double)y + 0.5) / P;
            t = (t - y0) / (y1 - y0);
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            uint32_t rgb = lm_mix_rgb(top, bot, t);
            ficon_put_px(buf, P, x, y, rgb, c * alpha);
        }
}

static void shadow(uint32_t *buf, int P, double x0, double y0, double x1, double y1, double r)
{
    for (int i = 4; i >= 1; i--) {
        double g = 0.012 * i;
        rr_fill(buf, P, x0 - g, y0 - g + 0.025, x1 + g, y1 + g + 0.025, r + g, 0x000000, 0x000000, 0.07);
    }
}

void ficon_folder(uint32_t *buf, int P, uint32_t base)
{
    uint32_t back = 0xd9962a, back_low = 0xc98820, mid = 0xe0a030, front = 0xffd468, front_low = 0xf2b23c;
    if (base) {
        back = lm_mix_rgb(base, 0x000000, 0.30);
        back_low = lm_mix_rgb(base, 0x000000, 0.38);
        mid = lm_mix_rgb(base, 0x000000, 0.24);
        front = lm_mix_rgb(base, 0xffffff, 0.28);
        front_low = lm_mix_rgb(base, 0x000000, 0.08);
    }
    shadow(buf, P, 0.06, 0.20, 0.94, 0.86, 0.08);
    rr_fill(buf, P, 0.06, 0.16, 0.44, 0.34, 0.05, back, back_low, 1);
    rr_fill(buf, P, 0.06, 0.24, 0.94, 0.84, 0.08, mid, back_low, 1);
    rr_fill(buf, P, 0.06, 0.32, 0.94, 0.88, 0.08, front, front_low, 1);
    rr_fill(buf, P, 0.08, 0.33, 0.92, 0.345, 0.01, 0xffffff, 0xffffff, 0.35);
}

uint32_t ficon_colour(enum fic k)
{
    switch (k) {
    case FIC_IMAGE: return 0x2f9fb8;
    case FIC_VIDEO: return 0x8e5bd6;
    case FIC_AUDIO: return 0xe0813a;
    case FIC_ARCHIVE: return 0x9a6b3d;
    case FIC_PDF: return 0xd64545;
    case FIC_CODE: return 0x3f9f5a;
    case FIC_TEXT: return 0x5b7fb5;
    default: return 0x7a8594;
    }
}

/* A sheet of paper with a folded corner and a band of the kind's colour (the letters go in the band when the icon is shown). */
void ficon_page(uint32_t *buf, int P, uint32_t colour, bool broken)
{
    double x0 = 0.20, y0 = 0.05, x1 = 0.80, y1 = 0.95, f = 0.2;
    shadow(buf, P, x0, y0, x1, y1, 0.05);
    for (int y = 0; y < P; y++)
        for (int x = 0; x < P; x++) {
            double fx = ((double)x + 0.5) / P, fy = ((double)y + 0.5) / P;
            double c = rr_cov(fx, fy, x0, y0, x1, y1, 0.05, P);
            if (c <= 0)
                continue;
            double u = (fx - (x1 - f)) / f, v = (fy - y0) / f;
            uint32_t col = lm_mix_rgb(0xffffff, 0xdfe4ec, (fy - y0) / (y1 - y0));
            if (u > 0 && v > 0 && u < 1.2 && v < 1.2 && u > v + 0.02) {         /* above the fold: cut (and the shadow with it) */
                buf[(size_t)y * (size_t)P + (size_t)x] = 0;
                continue;
            }
            if (u > 0 && v > 0 && v <= 1 && u <= v)
                col = lm_mix_rgb(0xc2c9d6, 0xe6eaf1, 1 - v);                  /* the folded flap */
            ficon_put_px(buf, P, x, y, col, c);
        }
    for (int i = 0; i < 3; i++)                                                 /* lines of "text" */
        rr_fill(buf, P, 0.28, 0.27 + 0.075 * i, 0.72 - (i == 2 ? 0.16 : 0), 0.30 + 0.075 * i, 0.01, 0xaab3c4, 0xaab3c4, 0.85);
    rr_fill(buf, P, x0, 0.58, x1, 0.82, 0.03, broken ? 0xb0b0b0 : colour, broken ? 0x909090 : lm_mix_rgb(colour, 0x000000, 0.18), 1);
}

/* The picture `src` (straight ARGB, sw x sh) laid into the box (ox, oy, bw, bh) of the icon, by averaging when it is shrunk. */
void ficon_blit_scaled(uint32_t *buf, int P, const uint32_t *src, int sw, int sh, int ox, int oy, int bw, int bh)
{
    for (int y = 0; y < bh; y++) {
        int y0 = (int)((int64_t)y * sh / bh), y1 = (int)((int64_t)(y + 1) * sh / bh);
        y1 = LM_MIN(LM_MAX(y1, y0 + 1), sh);
        for (int x = 0; x < bw; x++) {
            int x0 = (int)((int64_t)x * sw / bw), x1 = (int)((int64_t)(x + 1) * sw / bw);
            x1 = LM_MIN(LM_MAX(x1, x0 + 1), sw);
            double r = 0, g = 0, b = 0, al = 0;
            int cnt = 0;
            for (int yy = y0; yy < y1; yy++)
                for (int xx = x0; xx < x1; xx++) {
                    uint32_t p = src[(size_t)yy * (size_t)sw + (size_t)xx];
                    double pa = (double)(p >> 24) / 255.0;
                    r += (double)((p >> 16) & 255) * pa;
                    g += (double)((p >> 8) & 255) * pa;
                    b += (double)(p & 255) * pa;
                    al += pa;
                    cnt++;
                }
            if (al <= 0 || cnt == 0)
                continue;
            uint32_t rgb = ((uint32_t)(r / al + 0.5) << 16) | ((uint32_t)(g / al + 0.5) << 8) | (uint32_t)(b / al + 0.5);
            ficon_put_px(buf, P, ox + x, oy + y, rgb, al / cnt);
        }
    }
}

void ficon_thumb(uint32_t *buf, int P, const struct lm_image *img)
{
    if (img->w <= 0 || img->h <= 0)
        return;
    memset(buf, 0, (size_t)P * (size_t)P * 4);
    double box = P * 0.88;
    int bw = img->w >= img->h ? (int)box : LM_MAX((int)(box * img->w / img->h), 1), bh = img->h >= img->w ? (int)box : LM_MAX((int)(box * img->h / img->w), 1);
    int ox = (P - bw) / 2, oy = (P - bh) / 2;
    double b = LM_MAX(P / 24, 2);
    shadow(buf, P, (double)(ox - b) / P, (double)(oy - b) / P, (double)(ox + bw + b) / P, (double)(oy + bh + b) / P, 0.03);
    rr_fill(buf, P, (double)(ox - b) / P, (double)(oy - b) / P, (double)(ox + bw + b) / P, (double)(oy + bh + b) / P, 0.03, 0xffffff, 0xf0f0f0, 1);
    ficon_blit_scaled(buf, P, img->px, img->w, img->h, ox, oy, bw, bh);
}
