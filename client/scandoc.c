#include "scandoc.h"
#include "../src/lang.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

int scan_parse_devices(const char *text, struct scan_device *out, int max)
{
    int n = 0;
    while (*text) {
        const char *end = strchr(text, '\n');
        size_t len = end ? (size_t)(end - text) : strlen(text);
        char line[400];
        snprintf(line, sizeof(line), "%.*s", (int)(len < sizeof(line) - 1 ? len : sizeof(line) - 1), text);
        text += len + (end != NULL);
        char *vendor = strchr(line, '\t'), *model = vendor ? strchr(vendor + 1, '\t') : NULL;
        if (!model || vendor == line)
            continue;                                               /* (a warning of a driver, not a device) */
        *vendor++ = 0;
        *model++ = 0;
        struct scan_device d;
        snprintf(d.id, sizeof(d.id), "%.191s", line);
        if (!strcmp(vendor, "eSCL") || !strcmp(vendor, "WSD"))
            vendor = "";                                            /* (airscan gives the protocol here, the maker is in the model) */
        bool said = !strncasecmp(model, vendor, strlen(vendor));    /* "Canon TS3100" of the vendor Canon */
        snprintf(d.name, sizeof(d.name), "%.30s%s%.45s", said ? "" : vendor, said || !*vendor ? "" : " ", model);
        int same = -1;
        for (int i = 0; i < n; i++)
            if (!strcasecmp(out[i].name, d.name))
                same = i;
        if (same >= 0) {
            if (!strncmp(d.id, "airscan:", 8))
                out[same] = d;
        } else if (n < max) {
            out[n++] = d;
        }
    }
    return n;
}

/* The next number of a PNM header (blanks and # comments before it). */
static bool number(const uint8_t *d, size_t len, size_t *at, long *out)
{
    while (*at < len && (isspace(d[*at]) || d[*at] == '#'))
        if (d[(*at)++] == '#')
            while (*at < len && d[*at] != '\n')
                (*at)++;
    long v = 0;
    size_t from = *at;
    while (*at < len && isdigit(d[*at]) && v < 1000000)
        v = v * 10 + (d[(*at)++] - '0');
    *out = v;
    return *at > from;
}

uint32_t *scan_parse_pnm(const uint8_t *data, size_t len, int *w, int *h)
{
    if (len < 3 || data[0] != 'P' || (data[1] != '5' && data[1] != '6'))
        return NULL;
    size_t at = 2;
    long wd, ht, max;
    if (!number(data, len, &at, &wd) || !number(data, len, &at, &ht) || !number(data, len, &at, &max) || at >= len)
        return NULL;
    at++;                                                           /* the one blank after the header */
    size_t comp = data[1] == '6' ? 3 : 1, deep = max > 255 ? 2 : 1;
    if (wd < 1 || ht < 1 || wd > 20000 || ht > 20000 || wd * ht > 80000000L || max < 1 || max > 65535 ||
        (len - at) / (comp * deep) < (size_t)wd * (size_t)ht)
        return NULL;
    uint32_t *px = malloc((size_t)wd * (size_t)ht * 4);
    if (!px)
        return NULL;
    const uint8_t *s = data + at;
    for (size_t i = 0; i < (size_t)wd * (size_t)ht; i++) {
        uint32_t c[3];
        for (size_t k = 0; k < comp; k++, s += deep)
            c[k] = (uint32_t)(deep == 2 ? (s[0] << 8 | s[1]) : s[0]) * 255 / (uint32_t)max & 255;
        px[i] = comp == 3 ? c[0] << 16 | c[1] << 8 | c[2] : c[0] * 0x010101u;
    }
    *w = (int)wd;
    *h = (int)ht;
    return px;
}

uint32_t *scan_rotate(const uint32_t *px, int *w, int *h, int turns)
{
    int sw = *w, sh = *h, t = turns & 3;
    int dw = t & 1 ? sh : sw, dh = t & 1 ? sw : sh;
    uint32_t *out = malloc((size_t)dw * (size_t)dh * 4);
    if (!out)
        return NULL;
    for (int y = 0; y < dh; y++)
        for (int x = 0; x < dw; x++) {
            int sx = t == 0 ? x : t == 1 ? y : t == 2 ? sw - 1 - x : sw - 1 - y;
            int sy = t == 0 ? y : t == 1 ? sh - 1 - x : t == 2 ? sh - 1 - y : x;
            out[(size_t)y * (size_t)dw + (size_t)x] = px[(size_t)sy * (size_t)sw + (size_t)sx];
        }
    *w = dw;
    *h = dh;
    return out;
}

bool scan_write_pdf(FILE *f, const struct scan_pdf_page *pages, int n)
{
    if (n < 1)
        return false;
    int objects = 2 + 3 * n;                                        /* catalog, page tree; page, content, picture of each */
    long *at = calloc((size_t)objects + 1, sizeof(*at));
    if (!at)
        return false;
    fputs("%PDF-1.4\n%\xe2\xe3\xcf\xd3\n", f);
    at[1] = ftell(f);
    fputs("1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n", f);
    at[2] = ftell(f);
    fprintf(f, "2 0 obj\n<< /Type /Pages /Count %d /Kids [", n);
    for (int i = 0; i < n; i++)
        fprintf(f, " %d 0 R", 3 + 3 * i);
    fputs(" ] >>\nendobj\n", f);
    for (int i = 0; i < n; i++) {
        const struct scan_pdf_page *p = &pages[i];
        int page = 3 + 3 * i;
        /* points = pixels * 72 / dpi, written in whole hundredths: the locale may not turn the dot into a comma */
        long w100 = (long)p->w * 7200 / p->dpi, h100 = (long)p->h * 7200 / p->dpi;
        char ws[32], hs[32], content[128];
        snprintf(ws, sizeof(ws), "%ld.%02ld", w100 / 100, w100 % 100);
        snprintf(hs, sizeof(hs), "%ld.%02ld", h100 / 100, h100 % 100);
        at[page] = ftell(f);
        fprintf(f, "%d 0 obj\n<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %s %s] /Rotate %d /Contents %d 0 R /Resources << /XObject << /P %d 0 R >> >> >>\nendobj\n",
                page, ws, hs, (p->turns & 3) * 90, page + 1, page + 2);
        int len = snprintf(content, sizeof(content), "q %s 0 0 %s 0 0 cm /P Do Q\n", ws, hs);
        at[page + 1] = ftell(f);
        fprintf(f, "%d 0 obj\n<< /Length %d >>\nstream\n%sendstream\nendobj\n", page + 1, len, content);
        at[page + 2] = ftell(f);
        fprintf(f, "%d 0 obj\n<< /Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceRGB /BitsPerComponent 8 /Filter /DCTDecode /Length %zu >>\nstream\n",
                page + 2, p->w, p->h, p->len);
        fwrite(p->jpeg, 1, p->len, f);
        fputs("\nendstream\nendobj\n", f);
    }
    long xref = ftell(f);
    fprintf(f, "xref\n0 %d\n0000000000 65535 f \n", objects + 1);
    for (int i = 1; i <= objects; i++)
        fprintf(f, "%010ld 00000 n \n", at[i]);
    fprintf(f, "trailer\n<< /Size %d /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n", objects + 1, xref);
    free(at);
    return !ferror(f);
}
