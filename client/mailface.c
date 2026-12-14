/*
 * mailface.c - serif and monospace glyphs for letters (mailface.h).
 */
#include "mailface.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "ttf.h"

#define SLOTS 2048

static const char *const FILES[2][2][3] = {             /* [serif, mono][regular, bold][choices] */
    { { "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf", "/usr/share/fonts/truetype/liberation/LiberationSerif-Regular.ttf", "/usr/share/fonts/dejavu-serif-fonts/DejaVuSerif.ttf" },
      { "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSerif-Bold.ttf", "/usr/share/fonts/dejavu-serif-fonts/DejaVuSerif-Bold.ttf" } },
    { { "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf", "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf" },
      { "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf", "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono-Bold.ttf" } },
};

static struct lm_ttf *font(int face, bool bold)
{
    static struct lm_ttf *f[2][2];
    static bool tried[2][2];
    int a = face - 1;
    if (!tried[a][bold]) {
        tried[a][bold] = true;
        for (int i = 0; i < 3 && !f[a][bold]; i++)
            f[a][bold] = lm_ttf_open(FILES[a][bold][i], NULL);
    }
    return f[a][bold] ? f[a][bold] : bold ? font(face, false) : NULL;
}

struct slot {
    uint64_t key;                       /* 0 = empty */
    uint8_t *px;
    struct lm_font_glyph g;
};

void mf_glyph(int face, uint32_t cp, double scale, bool bold, struct lm_font_glyph *out)
{
    static struct slot cache[SLOTS];
    struct lm_ttf *f = face == MF_SERIF || face == MF_MONO ? font(face, bold) : NULL;
    int gid = f ? lm_ttf_glyph(f, cp) : 0;
    int h = (int)lround(LM_FONT_H * scale);
    if (!gid || h < 2 || h > 200) {
        lm_font_label_scaled(cp, scale, bold, out);
        return;
    }
    uint64_t key = (uint64_t)cp << 24 | (uint64_t)h << 8 | (uint64_t)face << 1 | bold;
    struct slot *s = &cache[(key * 0x9e3779b97f4a7c15ull) >> 53];
    if (s->key != key) {
        double asc = lm_ttf_ascent(f), desc = -lm_ttf_descent(f), u = h / (asc + desc);
        if (face == MF_MONO)
            u *= 0.94;                                          /* (its letters are wide: a little smaller looks the same size) */
        int adv = (int)lround(lm_ttf_advance(f, gid) * u), pad = 2 + h / 8, w = adv + 2 * pad;
        uint8_t *px = calloc((size_t)w, (size_t)h);
        if (!px) {
            lm_font_label_scaled(cp, scale, bold, out);
            return;
        }
        lm_ttf_render(f, gid, u, u, pad, floor(h * 0.78 + 0.5), px, w, h);
        free(s->px);
        s->px = px;
        s->key = key;
        s->g = (struct lm_font_glyph){ px, w, h, pad, adv };
    }
    *out = s->g;
}

int mf_family(const char *css)
{
    /* the first name that says which kind it is */
    static const struct { const char *name; int face; } KNOWN[] = {
        { "monospace", MF_MONO }, { "courier", MF_MONO }, { "consolas", MF_MONO }, { "monaco", MF_MONO }, { "menlo", MF_MONO }, { "mono", MF_MONO },
        { "sans-serif", MF_SANS }, { "arial", MF_SANS }, { "helvetica", MF_SANS }, { "verdana", MF_SANS }, { "tahoma", MF_SANS }, { "segoe", MF_SANS },
        { "roboto", MF_SANS }, { "calibri", MF_SANS }, { "sans", MF_SANS },
        { "georgia", MF_SERIF }, { "times", MF_SERIF }, { "cambria", MF_SERIF }, { "garamond", MF_SERIF }, { "palatino", MF_SERIF }, { "serif", MF_SERIF },
    };
    while (*css) {
        while (*css && !isalpha((unsigned char)*css))
            css++;
        size_t n = strcspn(css, ",");
        for (size_t i = 0; i < sizeof(KNOWN) / sizeof(KNOWN[0]); i++) {
            size_t l = strlen(KNOWN[i].name);
            if (l <= n && !strncasecmp(css, KNOWN[i].name, l))
                return KNOWN[i].face;
        }
        css += n;
    }
    return MF_SANS;
}
