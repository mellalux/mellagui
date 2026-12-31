/*
 * musictags.c - see musictags.h.
 */
#include "musictags.h"

#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "img.h"
#include "png.h"
#include "../src/lang.h"

#define MIN_SZ(a, b) ((size_t)(a) < (size_t)(b) ? (size_t)(a) : (size_t)(b))

#define MAX_TAG (16u << 20)                     /* the most of a tag that is read (a big cover) */
#define SCAN_COMMENTS (1u << 20)                /* without a cover wanted, an Ogg comment packet is read this far */

struct cover {
    bool want;
    uint8_t *data;
    size_t len;
    int score;                                  /* 2 = the front cover, 1 = another picture */
};

struct src {
    int fd;
    uint64_t size;
    const struct mtags_io *io;                  /* reads through it instead of fd (a file of a network drive) */
};

static bool at(const struct src *s, uint64_t off, void *buf, size_t n)
{
    if (off > s->size || n > s->size - off)
        return false;
    size_t got = 0;
    while (got < n) {
        ssize_t r = s->io ? s->io->pread(s->io->ud, (char *)buf + got, n - got, off + got) : pread(s->fd, (char *)buf + got, n - got, (off_t)(off + got));
        if (r <= 0)
            return false;
        got += (size_t)r;
    }
    return true;
}

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be24(const uint8_t *p) { return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2]; }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0]; }
static uint64_t le64(const uint8_t *p) { return (uint64_t)le32(p + 4) << 32 | le32(p); }
static uint32_t syncsafe(const uint8_t *p) { return (uint32_t)(p[0] & 0x7f) << 21 | (uint32_t)(p[1] & 0x7f) << 14 | (uint32_t)(p[2] & 0x7f) << 7 | (p[3] & 0x7f); }

/* ---- text ---- */

static void cpy(char *dst, size_t cap, const char *src)
{
    size_t n = strnlen(src, cap - 1);
    while (n && n < strlen(src) && (src[n] & 0xc0) == 0x80)
        n--;                                                            /* not in the middle of a character */
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void put_cp(char *dst, size_t cap, size_t *o, uint32_t cp)
{
    char b[4];
    int n;
    if (cp < 0x80) {
        b[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xc0 | cp >> 6);
        b[1] = (char)(0x80 | (cp & 0x3f));
        n = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xe0 | cp >> 12);
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        b[2] = (char)(0x80 | (cp & 0x3f));
        n = 3;
    } else {
        b[0] = (char)(0xf0 | cp >> 18);
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
        b[3] = (char)(0x80 | (cp & 0x3f));
        n = 4;
    }
    if (*o + (size_t)n < cap) {
        memcpy(dst + *o, b, (size_t)n);
        *o += (size_t)n;
    }
}

static bool valid_utf8(const uint8_t *s, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t c = s[i];
        int k = c < 0x80 ? 0 : (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : (c & 0xf8) == 0xf0 ? 3 : -1;
        if (k < 0 || (size_t)k >= n - i)
            return false;
        for (int j = 1; j <= k; j++)
            if ((s[i + (size_t)j] & 0xc0) != 0x80)
                return false;
        i += (size_t)k + 1;
    }
    return true;
}

/* text of encoding `enc` (ID3: 0 Latin-1, 1 UTF-16 with a BOM, 2 UTF-16BE, 3 UTF-8) into UTF-8, up to its first NUL; trailing blanks go */
static void decode(int enc, const uint8_t *s, size_t n, char *dst, size_t cap)
{
    size_t o = 0;
    if (!cap)
        return;
    if (enc == 1 || enc == 2) {
        bool be = enc == 2;
        size_t i = 0;
        if (n >= 2 && s[0] == 0xff && s[1] == 0xfe) {
            be = false;
            i = 2;
        } else if (n >= 2 && s[0] == 0xfe && s[1] == 0xff) {
            be = true;
            i = 2;
        }
        for (; i + 1 < n; i += 2) {
            uint32_t u = be ? (uint32_t)s[i] << 8 | s[i + 1] : (uint32_t)s[i + 1] << 8 | s[i];
            if (!u)
                break;
            if (u >= 0xd800 && u < 0xdc00 && i + 3 < n) {
                uint32_t lo = be ? (uint32_t)s[i + 2] << 8 | s[i + 3] : (uint32_t)s[i + 3] << 8 | s[i + 2];
                if (lo >= 0xdc00 && lo < 0xe000) {
                    u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
                    i += 2;
                }
            }
            put_cp(dst, cap, &o, u);
        }
    } else {
        size_t len = 0;
        while (len < n && s[len])
            len++;
        if (valid_utf8(s, len)) {                                       /* UTF-8, or Latin-1 that is plain ASCII (or UTF-8 a tagger declared Latin-1) */
            for (size_t i = 0; i < len && o + 1 < cap; i++)
                dst[o++] = (char)s[i];
        } else {
            for (size_t i = 0; i < len; i++)
                put_cp(dst, cap, &o, s[i]);
        }
    }
    while (o && (dst[o - 1] == ' ' || dst[o - 1] == '\n' || dst[o - 1] == '\r'))
        o--;
    dst[o] = 0;
}

static const char *const GENRES[] = {
    "Blues", "Classic Rock", "Country", "Dance", "Disco", "Funk", "Grunge", "Hip-Hop", "Jazz", "Metal", "New Age", "Oldies", "Other", "Pop", "R&B", "Rap",
    "Reggae", "Rock", "Techno", "Industrial", "Alternative", "Ska", "Death Metal", "Pranks", "Soundtrack", "Euro-Techno", "Ambient", "Trip-Hop", "Vocal",
    "Jazz+Funk", "Fusion", "Trance", "Classical", "Instrumental", "Acid", "House", "Game", "Sound Clip", "Gospel", "Noise", "AlternRock", "Bass", "Soul",
    "Punk", "Space", "Meditative", "Instrumental Pop", "Instrumental Rock", "Ethnic", "Gothic", "Darkwave", "Techno-Industrial", "Electronic", "Pop-Folk",
    "Eurodance", "Dream", "Southern Rock", "Comedy", "Cult", "Gangsta", "Top 40", "Christian Rap", "Pop/Funk", "Jungle", "Native American", "Cabaret",
    "New Wave", "Psychadelic", "Rave", "Showtunes", "Trailer", "Lo-Fi", "Tribal", "Acid Punk", "Acid Jazz", "Polka", "Retro", "Musical", "Rock & Roll",
    "Hard Rock",
};
#define NGENRES ((int)(sizeof(GENRES) / sizeof(GENRES[0])))

/* "(17)", "(17)Rock", "17" -> "Rock"; anything else stays */
static void genre_fix(char *g, size_t cap)
{
    const char *p = g;
    if (*p == '(')
        p++;
    if (!isdigit((unsigned char)*p))
        return;
    int k = atoi(p);
    while (isdigit((unsigned char)*p))
        p++;
    if (*p == ')')
        p++;
    if (*p) {                                                           /* "(17)Rock": the words win */
        memmove(g, p, strlen(p) + 1);
        return;
    }
    if (k >= 0 && k < NGENRES)
        snprintf(g, cap, "%s", GENRES[k]);
}

static void number_pair(const char *s, int *a, int *b)
{
    *a = atoi(s);
    const char *slash = strchr(s, '/');
    if (slash && b)
        *b = atoi(slash + 1);
}

/* a Vorbis comment / APE-like "KEY=value" or an ID3 frame's meaning into the fields */
static void set_field(struct mtags *t, const char *key, const char *v)
{
    if (!*v)
        return;
    if (!strcasecmp(key, "TITLE"))
        cpy(t->title, sizeof(t->title), v);
    else if (!strcasecmp(key, "ARTIST")) {
        if (!t->artist[0])
            cpy(t->artist, sizeof(t->artist), v);
    } else if (!strcasecmp(key, "ALBUM"))
        cpy(t->album, sizeof(t->album), v);
    else if (!strcasecmp(key, "ALBUMARTIST") || !strcasecmp(key, "ALBUM ARTIST") || !strcasecmp(key, "ALBUM_ARTIST"))
        cpy(t->albumartist, sizeof(t->albumartist), v);
    else if (!strcasecmp(key, "GENRE")) {
        cpy(t->genre, sizeof(t->genre), v);
        genre_fix(t->genre, sizeof(t->genre));
    } else if (!strcasecmp(key, "TRACKNUMBER") || !strcasecmp(key, "TRACK"))
        number_pair(v, &t->track, &t->tracks);
    else if (!strcasecmp(key, "TRACKTOTAL") || !strcasecmp(key, "TOTALTRACKS"))
        t->tracks = atoi(v);
    else if (!strcasecmp(key, "DISCNUMBER") || !strcasecmp(key, "DISC"))
        number_pair(v, &t->disc, NULL);
    else if (!strcasecmp(key, "DATE") || !strcasecmp(key, "YEAR") || !strcasecmp(key, "ORIGINALDATE")) {
        if (!t->year)
            t->year = atoi(v);
    }
}

static void cover_take(struct cover *c, const uint8_t *data, size_t len, int score)
{
    if (!c || !c->want || !len || score <= c->score)
        return;
    uint8_t *copy = malloc(len);
    if (!copy)
        return;
    memcpy(copy, data, len);
    free(c->data);
    c->data = copy;
    c->len = len;
    c->score = score;
}

/* ---- ID3 ---- */

static void undo_unsync(uint8_t *b, size_t *n)
{
    size_t o = 0;
    for (size_t i = 0; i < *n; i++) {
        b[o++] = b[i];
        if (b[i] == 0xff && i + 1 < *n && b[i + 1] == 0)
            i++;
    }
    *n = o;
}

/* the ID3v2 tag at `off`: returns its whole size (header and footer included), 0 when there is none */
static uint32_t id3v2(const struct src *s, uint64_t off, struct mtags *t, struct cover *cv)
{
    uint8_t h[10];
    if (!at(s, off, h, 10) || memcmp(h, "ID3", 3) || h[3] < 2 || h[3] > 4)
        return 0;
    int ver = h[3];
    uint32_t size = syncsafe(h + 6), whole = size + 10 + ((h[5] & 0x10) ? 10 : 0);
    size_t n = MIN_SZ(size, MAX_TAG);
    uint8_t *b = malloc(n ? n : 1);
    if (!b || !at(s, off + 10, b, n)) {
        free(b);
        return whole;
    }
    bool unsync_all = (h[5] & 0x80) && ver < 4;
    if (unsync_all)
        undo_unsync(b, &n);
    size_t p = 0;
    if (h[5] & 0x40 && ver >= 3 && n >= 4) {                            /* an extended header */
        uint32_t ext = ver == 4 ? syncsafe(b) : be32(b) + 4;
        p = ext;
    }
    int idlen = ver == 2 ? 3 : 4, hlen = ver == 2 ? 6 : 10;
    while (p + (size_t)hlen <= n) {
        const uint8_t *f = b + p;
        if (!f[0])
            break;                                                      /* padding */
        char id[5] = { 0 };
        memcpy(id, f, (size_t)idlen);
        uint32_t fs = ver == 2 ? be24(f + 3) : ver == 4 ? syncsafe(f + 4) : be32(f + 4);
        uint8_t fl2 = ver >= 3 ? f[9] : 0;
        p += (size_t)hlen;
        if (fs > n - p)
            break;
        uint8_t *d = b + p;
        size_t dl = fs;
        uint64_t d_file = unsync_all ? 0 : off + 10 + p;
        if (ver == 4) {
            if (fl2 & 0x01 && dl >= 4) {                               /* a data length indicator */
                d += 4;
                dl -= 4;
                d_file += 4;
            }
            if (fl2 & 0x02) {                                          /* this frame is unsynchronised */
                undo_unsync(d, &dl);
                d_file = 0;
            }
        }
        p += fs;
        if (fl2 & 0x0c && ver == 3)                                     /* compressed / encrypted (2.3): skip */
            continue;
        if (!dl)
            continue;
        char v[400];
        bool text = id[0] == 'T' && strcmp(id, "TXXX") && strcmp(id, "TXX");
        if (text)
            decode(d[0], d + 1, dl - 1, v, sizeof(v));
        if (!strcmp(id, "TIT2") || !strcmp(id, "TT2"))
            cpy(t->title, sizeof(t->title), v);
        else if (!strcmp(id, "TPE1") || !strcmp(id, "TP1"))
            cpy(t->artist, sizeof(t->artist), v);
        else if (!strcmp(id, "TPE2") || !strcmp(id, "TP2"))
            cpy(t->albumartist, sizeof(t->albumartist), v);
        else if (!strcmp(id, "TALB") || !strcmp(id, "TAL"))
            cpy(t->album, sizeof(t->album), v);
        else if (!strcmp(id, "TCON") || !strcmp(id, "TCO")) {
            cpy(t->genre, sizeof(t->genre), v);
            genre_fix(t->genre, sizeof(t->genre));
        } else if (!strcmp(id, "TRCK") || !strcmp(id, "TRK"))
            number_pair(v, &t->track, &t->tracks);
        else if (!strcmp(id, "TPOS") || !strcmp(id, "TPA"))
            number_pair(v, &t->disc, NULL);
        else if (!strcmp(id, "TYER") || !strcmp(id, "TYE") || !strcmp(id, "TDRC") || !strcmp(id, "TORY")) {
            if (!t->year || !strcmp(id, "TDRC"))
                t->year = atoi(v);
        } else if (!strcmp(id, "TLEN") && !t->duration_ms) {
            t->duration_ms = (uint32_t)strtoul(v, NULL, 10);
        } else if (!strcmp(id, "APIC") || !strcmp(id, "PIC")) {
            int enc = d[0];
            size_t q = 1;
            if (ver == 2) {
                q += 3;                                                 /* "JPG" */
            } else {
                while (q < dl && d[q])
                    q++;
                q++;                                                    /* the MIME type and its NUL */
            }
            if (q >= dl)
                continue;
            int type = d[q++];
            if (enc == 1 || enc == 2) {                                 /* the description, ended by 00 00 on an even place */
                while (q + 1 < dl && (d[q] || d[q + 1]))
                    q += 2;
                q += 2;
            } else {
                while (q < dl && d[q])
                    q++;
                q++;
            }
            if (q >= dl)
                continue;
            int score = type == 3 ? 2 : 1;
            if (!t->cover || score == 2) {
                t->cover = true;
                t->cover_off = d_file ? d_file + q : 0;
                t->cover_len = (uint32_t)(dl - q);
            }
            cover_take(cv, d + q, dl - q, score);
        }
    }
    free(b);
    return whole;
}

static bool id3v1(const struct src *s, struct mtags *t)
{
    uint8_t b[128];
    if (s->size < 128 || !at(s, s->size - 128, b, 128) || memcmp(b, "TAG", 3))
        return false;
    char v[64];
    if (!t->title[0]) {
        decode(0, b + 3, 30, v, sizeof(v));
        cpy(t->title, sizeof(t->title), v);
    }
    if (!t->artist[0]) {
        decode(0, b + 33, 30, v, sizeof(v));
        cpy(t->artist, sizeof(t->artist), v);
    }
    if (!t->album[0]) {
        decode(0, b + 63, 30, v, sizeof(v));
        cpy(t->album, sizeof(t->album), v);
    }
    if (!t->year) {
        char y[5];
        memcpy(y, b + 93, 4);
        y[4] = 0;
        t->year = atoi(y);
    }
    if (!t->track && b[125] == 0 && b[126])
        t->track = b[126];
    if (!t->genre[0] && b[127] < NGENRES)
        cpy(t->genre, sizeof(t->genre), GENRES[b[127]]);
    return true;
}

/* ---- MP3 frames ---- */

struct mpa {
    int version;                                /* 1, 2, 25 */
    int layer, kbps, rate, pad, mono, len, samples;
};

static bool mpa_header(const uint8_t *h, struct mpa *m)
{
    static const int BR[2][3][15] = {
        { { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 }, { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
          { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
        { { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 }, { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
          { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } },
    };
    static const int SR[3] = { 44100, 48000, 32000 };
    if (h[0] != 0xff || (h[1] & 0xe0) != 0xe0)
        return false;
    int v = (h[1] >> 3) & 3, l = (h[1] >> 1) & 3, bi = h[2] >> 4, si = (h[2] >> 2) & 3;
    if (v == 1 || l == 0 || bi == 0 || bi == 15 || si == 3)
        return false;
    m->version = v == 3 ? 1 : v == 2 ? 2 : 25;
    m->layer = 4 - l;
    m->kbps = BR[m->version == 1 ? 0 : 1][m->layer - 1][bi];
    m->rate = SR[si] / (m->version == 1 ? 1 : m->version == 2 ? 2 : 4);
    m->pad = (h[2] >> 1) & 1;
    m->mono = (h[3] >> 6) == 3;
    if (m->layer == 1) {
        m->samples = 384;
        m->len = (12 * m->kbps * 1000 / m->rate + m->pad) * 4;
    } else {
        m->samples = m->layer == 3 && m->version != 1 ? 576 : 1152;
        m->len = m->samples / 8 * m->kbps * 1000 / m->rate + m->pad;
    }
    return m->len > 4;
}

static void mp3_length(const struct src *s, uint64_t start, struct mtags *t)
{
    uint8_t buf[16384];
    size_t n = (size_t)MIN_SZ(sizeof(buf), s->size > start ? s->size - start : 0);
    if (n < 4 || !at(s, start, buf, n))
        return;
    for (size_t i = 0; i + 4 <= n; i++) {
        struct mpa m, m2;
        if (!mpa_header(buf + i, &m))
            continue;
        uint64_t next = start + i + (uint64_t)m.len;
        uint8_t h2[4];
        if (!at(s, next, h2, 4) || !mpa_header(h2, &m2) || m2.rate != m.rate || m2.layer != m.layer)
            continue;
        uint8_t fr[240];
        size_t fl = (size_t)MIN_SZ(sizeof(fr), s->size - (start + i));
        at(s, start + i, fr, fl);
        size_t side = m.version == 1 ? (m.mono ? 17 : 32) : (m.mono ? 9 : 17);
        size_t xo = 4 + side;
        uint64_t frames = 0, trim = 0;
        if (xo + 12 <= fl && (!memcmp(fr + xo, "Xing", 4) || !memcmp(fr + xo, "Info", 4))) {
            uint32_t flags = be32(fr + xo + 4);
            if (flags & 1)
                frames = be32(fr + xo + 8);
            size_t lame = xo + 8 + (flags & 1 ? 4 : 0) + (flags & 2 ? 4 : 0) + (flags & 4 ? 100 : 0) + (flags & 8 ? 4 : 0);
            if (lame + 24 <= fl && (!memcmp(fr + lame, "LAME", 4) || !memcmp(fr + lame, "Lavc", 4) || !memcmp(fr + lame, "Lavf", 4)))
                trim = (uint64_t)(fr[lame + 21] << 4 | fr[lame + 22] >> 4) + (uint64_t)((fr[lame + 22] & 0x0f) << 8 | fr[lame + 23]);   /* the encoder's delay and padding */
        } else if (36 + 18 <= fl && !memcmp(fr + 36, "VBRI", 4)) {
            frames = be32(fr + 36 + 14);
        }
        if (frames && m.rate) {
            uint64_t samples = frames * (uint64_t)m.samples;
            t->duration_ms = (uint32_t)((samples > trim ? samples - trim : samples) * 1000 / (uint64_t)m.rate);
        }
        else if (m.kbps) {
            uint64_t end = s->size;
            uint8_t tag[3];
            if (end >= 128 && at(s, end - 128, tag, 3) && !memcmp(tag, "TAG", 3))
                end -= 128;
            uint64_t bytes = end > start + i ? end - (start + i) : 0;
            t->duration_ms = (uint32_t)(bytes * 8 / (uint64_t)m.kbps);
        }
        return;
    }
}

/* ---- FLAC and Vorbis comments ---- */

static const int8_t B64[256] = {
    ['A'] = 1, ['B'] = 2, ['C'] = 3, ['D'] = 4, ['E'] = 5, ['F'] = 6, ['G'] = 7, ['H'] = 8, ['I'] = 9, ['J'] = 10, ['K'] = 11, ['L'] = 12, ['M'] = 13,
    ['N'] = 14, ['O'] = 15, ['P'] = 16, ['Q'] = 17, ['R'] = 18, ['S'] = 19, ['T'] = 20, ['U'] = 21, ['V'] = 22, ['W'] = 23, ['X'] = 24, ['Y'] = 25,
    ['Z'] = 26, ['a'] = 27, ['b'] = 28, ['c'] = 29, ['d'] = 30, ['e'] = 31, ['f'] = 32, ['g'] = 33, ['h'] = 34, ['i'] = 35, ['j'] = 36, ['k'] = 37,
    ['l'] = 38, ['m'] = 39, ['n'] = 40, ['o'] = 41, ['p'] = 42, ['q'] = 43, ['r'] = 44, ['s'] = 45, ['t'] = 46, ['u'] = 47, ['v'] = 48, ['w'] = 49,
    ['x'] = 50, ['y'] = 51, ['z'] = 52, ['0'] = 53, ['1'] = 54, ['2'] = 55, ['3'] = 56, ['4'] = 57, ['5'] = 58, ['6'] = 59, ['7'] = 60, ['8'] = 61,
    ['9'] = 62, ['+'] = 63, ['/'] = 64,
};

static size_t unbase64(const char *in, size_t n, uint8_t *out)
{
    uint32_t acc = 0;
    int bits = 0;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        int v = B64[(unsigned char)in[i]];
        if (!v)
            continue;
        acc = acc << 6 | (uint32_t)(v - 1);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    return o;
}

/* a FLAC PICTURE block's body: the picture's bytes (offset into b) and its type */
static bool flac_picture(const uint8_t *b, size_t n, size_t *data, size_t *len, int *type)
{
    if (n < 32)
        return false;
    *type = (int)be32(b);
    size_t q = 4;
    uint32_t ml = be32(b + q);
    if (ml > n - q - 4)
        return false;
    q += 4 + ml;
    if (q + 4 > n)
        return false;
    uint32_t dsl = be32(b + q);
    if (dsl > n - q - 4)
        return false;
    q += 4 + dsl + 16;
    if (q + 4 > n)
        return false;
    uint32_t dl = be32(b + q);
    q += 4;
    if (dl > n - q)
        dl = (uint32_t)(n - q);                                         /* cut (a packet read only so far) */
    *data = q;
    *len = dl;
    return true;
}

/* Vorbis comments (vendor, count, "KEY=value" ...), little endian */
static void vorbis_comments(const uint8_t *b, size_t n, struct mtags *t, struct cover *cv)
{
    if (n < 8)
        return;
    uint32_t vl = le32(b);
    if (vl > n - 8)
        return;
    size_t p = 4 + vl;
    uint32_t count = le32(b + p);
    p += 4;
    for (uint32_t i = 0; i < count && p + 4 <= n; i++) {
        uint32_t l = le32(b + p);
        p += 4;
        bool cut = l > n - p;
        size_t len = cut ? n - p : l;
        const char *c = (const char *)b + p;
        const char *eq = memchr(c, '=', len);
        if (eq) {
            size_t kl = (size_t)(eq - c);
            char key[48];
            snprintf(key, sizeof(key), "%.*s", (int)MIN_SZ(kl, sizeof(key) - 1), c);
            if (!strcasecmp(key, "METADATA_BLOCK_PICTURE") || !strcasecmp(key, "COVERART")) {
                t->cover = true;
                if (cv && cv->want && !cut) {
                    uint8_t *raw = malloc(len);
                    size_t rl = raw ? unbase64(eq + 1, len - kl - 1, raw) : 0;
                    size_t d, dl;
                    int type;
                    if (rl && !strcasecmp(key, "COVERART"))
                        cover_take(cv, raw, rl, 1);
                    else if (rl && flac_picture(raw, rl, &d, &dl, &type))
                        cover_take(cv, raw + d, dl, type == 3 ? 2 : 1);
                    free(raw);
                }
            } else if (!cut) {
                char v[400];
                size_t vl2 = len - kl - 1;
                decode(3, (const uint8_t *)eq + 1, vl2, v, sizeof(v));
                set_field(t, key, v);
            }
        }
        if (cut)
            break;
        p += l;
    }
}

static bool flac(const struct src *s, uint64_t off, struct mtags *t, struct cover *cv)
{
    uint8_t h[4];
    if (!at(s, off, h, 4) || memcmp(h, "fLaC", 4))
        return false;
    snprintf(t->format, sizeof(t->format), "flac");
    uint64_t p = off + 4;
    for (int k = 0; k < 64; k++) {
        uint8_t bh[4];
        if (!at(s, p, bh, 4))
            break;
        int type = bh[0] & 0x7f;
        uint32_t len = be24(bh + 1);
        p += 4;
        if (type == 0 && len >= 18) {
            uint8_t si[18];
            if (at(s, p, si, 18)) {
                uint32_t rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
                uint64_t total = (uint64_t)(si[13] & 0x0f) << 32 | be32(si + 14);
                if (rate)
                    t->duration_ms = (uint32_t)(total * 1000 / rate);
            }
        } else if (type == 4 && len < MAX_TAG) {
            uint8_t *b = malloc(len ? len : 1);
            if (b && at(s, p, b, len))
                vorbis_comments(b, len, t, cv);
            free(b);
        } else if (type == 6 && len < MAX_TAG) {
            uint8_t head[1024];
            size_t hl = MIN_SZ(len, sizeof(head));
            size_t d, dl;
            int ptype;
            if (at(s, p, head, hl)) {
                uint8_t *b = NULL;
                bool whole = hl == len;
                if (!whole && cv && cv->want && (b = malloc(len)) && at(s, p, b, len))
                    whole = true;
                const uint8_t *src = b ? b : head;
                if (flac_picture(src, whole ? len : hl, &d, &dl, &ptype)) {
                    uint32_t full = be32(src + d - 4);
                    if (!t->cover || ptype == 3) {
                        t->cover = true;
                        t->cover_off = p + d;
                        t->cover_len = full;
                    }
                    if (whole)
                        cover_take(cv, src + d, dl, ptype == 3 ? 2 : 1);
                }
                free(b);
            }
        }
        p += len;
        if (bh[0] & 0x80)
            break;
    }
    return true;
}

/* ---- Ogg ---- */

static bool ogg(const struct src *s, struct mtags *t, struct cover *cv)
{
    size_t cap = cv && cv->want ? MAX_TAG : SCAN_COMMENTS, len[2] = { 0, 0 };
    uint8_t *pk[2] = { malloc(4096), malloc(cap) };
    size_t pcap[2] = { 4096, cap };
    if (!pk[0] || !pk[1]) {
        free(pk[0]);
        free(pk[1]);
        return false;
    }
    uint64_t p = 0;
    uint32_t serial = 0;
    int cur = 0;
    bool first = true, done = false, opus = false;
    while (!done && cur < 2) {
        uint8_t h[27], lace[255];
        if (!at(s, p, h, 27) || memcmp(h, "OggS", 4))
            break;
        int nseg = h[26];
        if (!at(s, p + 27, lace, (size_t)nseg))
            break;
        uint32_t ser = le32(h + 14);
        if (first) {
            serial = ser;
            first = false;
        }
        uint64_t d = p + 27 + (uint64_t)nseg;
        size_t total = 0;
        for (int i = 0; i < nseg; i++)
            total += lace[i];
        if (ser == serial) {
            uint64_t q = d;
            for (int i = 0; i < nseg && cur < 2; i++) {
                size_t l = lace[i];
                size_t room = pcap[cur] - len[cur], take = l < room ? l : room;
                if (take && !at(s, q, pk[cur] + len[cur], take)) {
                    done = true;
                    break;
                }
                len[cur] += take;
                q += l;
                if (l < 255)
                    cur++;                                              /* the packet ends here */
                else if (len[cur] >= pcap[cur] && cur == 1) {
                    done = true;                                        /* read far enough */
                    cur = 2;
                }
            }
        }
        p = d + total;
    }
    bool ok = false;
    uint32_t rate = 0, preskip = 0;
    if (len[0] >= 19 && !memcmp(pk[0], "OpusHead", 8)) {
        opus = true;
        rate = 48000;
        preskip = (uint32_t)pk[0][10] | (uint32_t)pk[0][11] << 8;
        snprintf(t->format, sizeof(t->format), "opus");
        if (len[1] >= 8 && !memcmp(pk[1], "OpusTags", 8))
            vorbis_comments(pk[1] + 8, len[1] - 8, t, cv);
        ok = true;
    } else if (len[0] >= 16 && !memcmp(pk[0], "\x01vorbis", 7)) {
        rate = le32(pk[0] + 12);
        snprintf(t->format, sizeof(t->format), "ogg");
        if (len[1] >= 7 && !memcmp(pk[1], "\x03vorbis", 7))
            vorbis_comments(pk[1] + 7, len[1] - 7, t, cv);
        ok = true;
    } else if (len[0] >= 13 && !memcmp(pk[0], "\x7f" "FLAC", 5)) {          /* FLAC in Ogg: STREAMINFO follows "fLaC" */
        snprintf(t->format, sizeof(t->format), "ogg");
        if (len[0] >= 13 + 4 + 18) {
            const uint8_t *si = pk[0] + 13 + 4;
            rate = (uint32_t)si[10] << 12 | (uint32_t)si[11] << 4 | si[12] >> 4;
        }
        if (len[1] >= 4)
            vorbis_comments(pk[1] + 4, len[1] - 4, t, cv);
        ok = true;
    }
    free(pk[0]);
    free(pk[1]);
    if (ok && rate) {                                                   /* the last page's granule position */
        uint8_t tail[65536];
        size_t n = (size_t)MIN_SZ(sizeof(tail), s->size);
        if (at(s, s->size - n, tail, n))
            for (size_t i = n >= 27 ? n - 27 : 0;; i--) {
                if (!memcmp(tail + i, "OggS", 4) && le32(tail + i + 14) == serial) {
                    uint64_t g = le64(tail + i + 6);
                    if (g != UINT64_MAX && g > preskip)
                        t->duration_ms = (uint32_t)((g - preskip) * 1000 / rate);
                    break;
                }
                if (!i)
                    break;
            }
    }
    (void)opus;
    return ok;
}

/* ---- MP4 ---- */

static void mp4_ilst(const uint8_t *b, size_t n, uint64_t file_off, struct mtags *t, struct cover *cv)
{
    for (size_t p = 0; p + 8 <= n;) {
        uint32_t sz = be32(b + p);
        if (sz < 8 || sz > n - p)
            break;
        const uint8_t *item = b + p;
        uint8_t ty[4];
        memcpy(ty, item + 4, 4);
        for (size_t q = 8; q + 16 <= sz;) {                             /* its 'data' atoms */
            uint32_t ds = be32(item + q);
            if (ds < 16 || ds > sz - q)
                break;
            if (!memcmp(item + q + 4, "data", 4)) {
                const uint8_t *v = item + q + 16;
                size_t vl = ds - 16;
                uint32_t kind = be32(item + q + 8) & 0xffffff;
                char s[400];
                decode(3, v, vl, s, sizeof(s));
                if (!memcmp(ty, "\xa9nam", 4))
                    cpy(t->title, sizeof(t->title), s);
                else if (!memcmp(ty, "\xa9" "ART", 4))
                    cpy(t->artist, sizeof(t->artist), s);
                else if (!memcmp(ty, "aART", 4))
                    cpy(t->albumartist, sizeof(t->albumartist), s);
                else if (!memcmp(ty, "\xa9" "alb", 4))
                    cpy(t->album, sizeof(t->album), s);
                else if (!memcmp(ty, "\xa9" "day", 4))
                    t->year = atoi(s);
                else if (!memcmp(ty, "\xa9gen", 4)) {
                    cpy(t->genre, sizeof(t->genre), s);
                } else if (!memcmp(ty, "gnre", 4) && vl >= 2) {
                    int g = (v[0] << 8 | v[1]) - 1;
                    if (g >= 0 && g < NGENRES)
                        cpy(t->genre, sizeof(t->genre), GENRES[g]);
                } else if (!memcmp(ty, "trkn", 4) && vl >= 6) {
                    t->track = v[2] << 8 | v[3];
                    t->tracks = v[4] << 8 | v[5];
                } else if (!memcmp(ty, "disk", 4) && vl >= 4) {
                    t->disc = v[2] << 8 | v[3];
                } else if (!memcmp(ty, "covr", 4) && vl) {
                    if (!t->cover) {
                        t->cover = true;
                        t->cover_off = file_off ? file_off + p + q + 16 : 0;
                        t->cover_len = (uint32_t)vl;
                    }
                    cover_take(cv, v, vl, kind == 13 || kind == 14 ? 2 : 1);
                }
                break;
            }
            q += ds;
        }
        p += sz;
    }
}

/* walks the atoms of b looking for the ones that hold the tags; `path` = the containers above ("moov/udta/meta") */
static void mp4_walk(const uint8_t *b, size_t n, uint64_t file_off, int depth, struct mtags *t, struct cover *cv)
{
    for (size_t p = 0; p + 8 <= n && depth < 8;) {
        uint64_t sz = be32(b + p);
        size_t hl = 8;
        if (sz == 1 && p + 16 <= n) {
            sz = (uint64_t)be32(b + p + 8) << 32 | be32(b + p + 12);
            hl = 16;
        } else if (sz == 0) {
            sz = n - p;
        }
        if (sz < hl || sz > n - p)
            break;
        const uint8_t *ty = b + p + 4, *body = b + p + hl;
        size_t bl = (size_t)sz - hl;
        if (!memcmp(ty, "mvhd", 4) && bl >= 20) {
            uint32_t scale;
            uint64_t dur;
            if (body[0] == 1 && bl >= 32) {
                scale = be32(body + 20);
                dur = (uint64_t)be32(body + 24) << 32 | be32(body + 28);
            } else {
                scale = be32(body + 12);
                dur = be32(body + 16);
            }
            if (scale)
                t->duration_ms = (uint32_t)(dur * 1000 / scale);
        } else if (!memcmp(ty, "udta", 4) || !memcmp(ty, "moov", 4)) {
            mp4_walk(body, bl, file_off ? file_off + p + hl : 0, depth + 1, t, cv);
        } else if (!memcmp(ty, "meta", 4) && bl >= 4) {
            size_t skip = (bl >= 12 && !memcmp(body + 4, "hdlr", 4)) ? 0 : 4;   /* a full box (version + flags), except in QuickTime files */
            mp4_walk(body + skip, bl - skip, file_off ? file_off + p + hl + skip : 0, depth + 1, t, cv);
        } else if (!memcmp(ty, "ilst", 4)) {
            mp4_ilst(body, bl, file_off ? file_off + p + hl : 0, t, cv);
        }
        p += (size_t)sz;
    }
}

static bool mp4(const struct src *s, struct mtags *t, struct cover *cv)
{
    uint8_t h[16];
    if (!at(s, 0, h, 12) || memcmp(h + 4, "ftyp", 4))
        return false;
    snprintf(t->format, sizeof(t->format), "m4a");
    for (uint64_t p = 0; p + 8 <= s->size;) {
        if (!at(s, p, h, 8))
            break;
        uint64_t sz = be32(h);
        size_t hl = 8;
        if (sz == 1) {
            if (!at(s, p + 8, h + 8, 8))
                break;
            sz = (uint64_t)be32(h + 8) << 32 | be32(h + 12);
            hl = 16;
        } else if (sz == 0) {
            sz = s->size - p;
        }
        if (sz < hl)
            break;
        if (!memcmp(h + 4, "moov", 4) && sz - hl <= MAX_TAG) {
            size_t bl = (size_t)(sz - hl);
            uint8_t *b = malloc(bl ? bl : 1);
            if (b && at(s, p + hl, b, bl))
                mp4_walk(b, bl, p + hl, 1, t, cv);
            free(b);
            return true;
        }
        p += sz;
    }
    return true;
}

/* ---- WAV ---- */

static bool wav(const struct src *s, struct mtags *t, struct cover *cv)
{
    uint8_t h[12];
    if (!at(s, 0, h, 12) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVE", 4))
        return false;
    snprintf(t->format, sizeof(t->format), "wav");
    uint32_t byterate = 0;
    for (uint64_t p = 12; p + 8 <= s->size;) {
        uint8_t ch[8];
        if (!at(s, p, ch, 8))
            break;
        uint32_t len = le32(ch + 4);
        uint64_t body = p + 8;
        if (!memcmp(ch, "fmt ", 4) && len >= 16) {
            uint8_t f[16];
            if (at(s, body, f, 16))
                byterate = le32(f + 8);
        } else if (!memcmp(ch, "data", 4)) {
            uint64_t dl = len == 0xffffffffu || body + len > s->size ? s->size - body : len;
            if (byterate)
                t->duration_ms = (uint32_t)(dl * 1000 / byterate);
        } else if (!memcmp(ch, "LIST", 4) && len >= 4 && len < (1u << 20)) {
            uint8_t *b = malloc(len);
            if (b && at(s, body, b, len) && !memcmp(b, "INFO", 4))
                for (size_t q = 4; q + 8 <= len;) {
                    uint32_t il = le32(b + q + 4);
                    if (il > len - q - 8)
                        break;
                    char v[200];
                    decode(0, b + q + 8, il, v, sizeof(v));
                    const char *id = (const char *)b + q;
                    if (!memcmp(id, "INAM", 4))
                        set_field(t, "TITLE", v);
                    else if (!memcmp(id, "IART", 4))
                        set_field(t, "ARTIST", v);
                    else if (!memcmp(id, "IPRD", 4))
                        set_field(t, "ALBUM", v);
                    else if (!memcmp(id, "ICRD", 4))
                        set_field(t, "DATE", v);
                    else if (!memcmp(id, "IGNR", 4))
                        set_field(t, "GENRE", v);
                    else if (!memcmp(id, "ITRK", 4) || !memcmp(id, "IPRT", 4))
                        set_field(t, "TRACKNUMBER", v);
                    q += 8 + il + (il & 1);
                }
            free(b);
        } else if (!strncasecmp((const char *)ch, "id3 ", 4)) {
            id3v2(s, body, t, cv);
        }
        p = body + len + (len & 1);
    }
    return true;
}

/* ---- the whole ---- */

static const char *ext_of(const char *path)
{
    const char *slash = strrchr(path, '/'), *dot = strrchr(path, '.');
    return dot && (!slash || dot > slash) ? dot + 1 : "";
}

bool mtags_name_ok(const char *name)
{
    static const char *const E[] = { "mp3", "flac", "ogg", "oga", "opus", "m4a", "m4b", "wav", "mp2" };
    const char *e = ext_of(name);
    for (size_t i = 0; i < sizeof(E) / sizeof(E[0]); i++)
        if (!strcasecmp(e, E[i]))
            return true;
    return false;
}

static bool parse_src(const struct src *sp, const char *path, struct mtags *t, struct cover *cv);

static bool parse(const char *path, struct mtags *t, struct cover *cv)
{
    memset(t, 0, sizeof(*t));
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return false;
    }
    struct src s = { fd, (uint64_t)st.st_size, NULL };
    bool ok = parse_src(&s, path, t, cv);
    close(fd);
    return ok;
}

static bool parse_src(const struct src *sp, const char *path, struct mtags *t, struct cover *cv)
{
    struct src s = *sp;
    memset(t, 0, sizeof(*t));
    uint8_t h[12] = { 0 };
    at(&s, 0, h, MIN_SZ(12, s.size));
    bool ok = false;
    if (!memcmp(h, "ID3", 3)) {
        uint32_t tl = id3v2(&s, 0, t, cv);
        if (flac(&s, tl, t, cv)) {
            ok = true;
        } else {
            snprintf(t->format, sizeof(t->format), "mp3");
            uint32_t keep = t->duration_ms;
            t->duration_ms = 0;
            mp3_length(&s, tl, t);
            if (!t->duration_ms)
                t->duration_ms = keep;
            id3v1(&s, t);
            ok = true;
        }
    } else if (!memcmp(h, "fLaC", 4)) {
        ok = flac(&s, 0, t, cv);
    } else if (!memcmp(h, "OggS", 4)) {
        ok = ogg(&s, t, cv);
    } else if (!memcmp(h + 4, "ftyp", 4)) {
        ok = mp4(&s, t, cv);
    } else if (!memcmp(h, "RIFF", 4)) {
        ok = wav(&s, t, cv);
    } else {
        struct mpa m;
        if (s.size >= 4 && mpa_header(h, &m)) {
            snprintf(t->format, sizeof(t->format), "mp3");
            mp3_length(&s, 0, t);
            id3v1(&s, t);
            ok = true;
        } else if (!strcasecmp(ext_of(path), "mp3") || !strcasecmp(ext_of(path), "mp2")) {
            snprintf(t->format, sizeof(t->format), "mp3");                /* junk before the first frame */
            mp3_length(&s, 0, t);
            id3v1(&s, t);
            ok = true;
        }
    }
    return ok;
}

bool mtags_read(const char *path, struct mtags *t)
{
    return parse(path, t, NULL);
}

bool mtags_read_io(const struct mtags_io *io, struct mtags *t)
{
    struct src s = { -1, io->size, io };
    return parse_src(&s, io->name ? io->name : "", t, NULL);
}

bool mtags_cover_io(const struct mtags_io *io, struct lm_image *img)
{
    struct mtags t;
    struct cover cv = { .want = true };
    struct src s = { -1, io->size, io };
    memset(img, 0, sizeof(*img));
    if (!parse_src(&s, io->name ? io->name : "", &t, &cv) || !cv.data) {
        free(cv.data);
        return false;
    }
    char err[128];
    bool ok = lm_img_decode(cv.data, cv.len, img, err, sizeof(err)) == 0;
    free(cv.data);
    return ok;
}

bool mtags_cover(const char *path, struct lm_image *img)
{
    struct mtags t;
    struct cover cv = { .want = true };
    memset(img, 0, sizeof(*img));
    if (!parse(path, &t, &cv) || !cv.data) {
        free(cv.data);
        return false;
    }
    char err[128];
    bool ok = lm_img_decode(cv.data, cv.len, img, err, sizeof(err)) == 0;
    free(cv.data);
    return ok;
}

/* ---- self test: a file of every kind, written and read back ---- */

struct buf {
    uint8_t *b;
    size_t n, cap;
};

static void put(struct buf *b, const void *p, size_t n)
{
    if (b->n + n > b->cap) {
        b->cap = (b->n + n) * 2 + 64;
        b->b = realloc(b->b, b->cap);
    }
    memcpy(b->b + b->n, p, n);
    b->n += n;
}
static void put8(struct buf *b, unsigned v) { uint8_t c = (uint8_t)v; put(b, &c, 1); }
static void putbe32(struct buf *b, uint32_t v) { uint8_t c[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; put(b, c, 4); }
static void putle32(struct buf *b, uint32_t v) { uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; put(b, c, 4); }
static void putstr(struct buf *b, const char *s) { put(b, s, strlen(s)); }
static void putsync(struct buf *b, uint32_t v) { put8(b, (v >> 21) & 0x7f); put8(b, (v >> 14) & 0x7f); put8(b, (v >> 7) & 0x7f); put8(b, v & 0x7f); }
static void patchbe32(struct buf *b, size_t at_, uint32_t v) { b->b[at_] = (uint8_t)(v >> 24); b->b[at_ + 1] = (uint8_t)(v >> 16); b->b[at_ + 2] = (uint8_t)(v >> 8); b->b[at_ + 3] = (uint8_t)v; }

static void frame(struct buf *b, int ver, const char *id, const void *data, size_t n)
{
    putstr(b, id);
    if (ver == 4)
        putsync(b, (uint32_t)n);
    else
        putbe32(b, (uint32_t)n);
    put8(b, 0);
    put8(b, 0);
    put(b, data, n);
}

static void tframe_n(struct buf *b, int ver, const char *id, int enc, const char *text, size_t n)
{
    struct buf f = { 0 };
    put8(&f, (unsigned)enc);
    put(&f, text, n);
    frame(b, ver, id, f.b, f.n);
    free(f.b);
}

static void tframe(struct buf *b, int ver, const char *id, int enc, const char *text)
{
    tframe_n(b, ver, id, enc, text, strlen(text));
}

static bool write_file(const char *dir, const char *name, const struct buf *b, char *path, size_t n)
{
    snprintf(path, n, "%s/%s", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    fwrite(b->b, 1, b->n, f);
    return fclose(f) == 0;
}

static void mp3_frames(struct buf *b, int count, uint32_t xing_frames)
{
    for (int k = 0; k < count; k++) {                                   /* MPEG-1 layer III, 128 kbit/s, 44.1 kHz, stereo: 417 bytes a frame */
        uint8_t fr[417] = { 0xff, 0xfb, 0x90, 0x00 };
        if (k == 0 && xing_frames) {
            memcpy(fr + 36, "Xing", 4);
            fr[43] = 1;                                                 /* flags: the frame count is there */
            fr[44] = (uint8_t)(xing_frames >> 24);
            fr[45] = (uint8_t)(xing_frames >> 16);
            fr[46] = (uint8_t)(xing_frames >> 8);
            fr[47] = (uint8_t)xing_frames;
        }
        put(b, fr, sizeof(fr));
    }
}

int mtags_selftest(const char *dir)
{
    int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "musictags selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    uint32_t px[4] = { 0xff0000, 0x00ff00, 0x0000ff, 0xffffff };
    size_t pnglen = 0;
    uint8_t *png = lm_png_encode_xrgb(px, 2, 2, 2 * sizeof(uint32_t), &pnglen);
    CHECK(png && pnglen, "no picture to store");
    char path[PATH_MAX];
    struct mtags t;
    struct lm_image img;

    /* ID3v2.3: UTF-16 with a BOM, Latin-1, "(17)", a picture; a constant bit rate */
    struct buf b = { 0 }, tag = { 0 };
    tframe_n(&tag, 3, "TIT2", 1, "\xff\xfeS\0o\0n\0g\0", 10);
    tframe(&tag, 3, "TPE1", 0, "M\xf5nus");
    tframe(&tag, 3, "TALB", 0, "Album");
    tframe(&tag, 3, "TRCK", 0, "3/12");
    tframe(&tag, 3, "TYER", 0, "1999");
    tframe(&tag, 3, "TCON", 0, "(17)");
    struct buf apic = { 0 };
    put8(&apic, 0);
    putstr(&apic, "image/png");
    put8(&apic, 0);
    put8(&apic, 3);
    put8(&apic, 0);
    put(&apic, png, pnglen);
    frame(&tag, 3, "APIC", apic.b, apic.n);
    putstr(&b, "ID3\x03");
    put8(&b, 0);
    put8(&b, 0);
    putsync(&b, (uint32_t)tag.n + 100);
    put(&b, tag.b, tag.n);
    for (int i = 0; i < 100; i++)
        put8(&b, 0);                                                    /* padding */
    mp3_frames(&b, 100, 0);
    CHECK(write_file(dir, "a.mp3", &b, path, sizeof(path)) && mtags_read(path, &t), "a.mp3");
    CHECK(!strcmp(t.title, "Song") && !strcmp(t.artist, "M\xc3\xb5nus") && !strcmp(t.album, "Album") && t.track == 3 && t.tracks == 12 && t.year == 1999,
          "a.mp3 fields: %s / %s / %s %d/%d %d", t.title, t.artist, t.album, t.track, t.tracks, t.year);
    CHECK(!strcmp(t.genre, "Rock") && !strcmp(t.format, "mp3") && t.cover && t.cover_len == pnglen, "a.mp3: genre %s, cover %d %u", t.genre, t.cover, t.cover_len);
    CHECK(t.duration_ms >= 2590 && t.duration_ms <= 2620, "a.mp3: %u ms", t.duration_ms);
    CHECK(mtags_cover(path, &img) && img.w == 2 && img.h == 2, "a.mp3: the cover");
    lm_img_free(&img);
    free(apic.b);

    /* ID3v2.4: syncsafe frame sizes, UTF-8, TDRC; a Xing header */
    b.n = tag.n = 0;
    tframe(&tag, 4, "TIT2", 3, "\xc3\x96\xc3\xb6");
    tframe(&tag, 4, "TDRC", 3, "2004-05-01");
    tframe(&tag, 4, "TPE2", 3, "Various");
    putstr(&b, "ID3\x04");
    put8(&b, 0);
    put8(&b, 0);
    putsync(&b, (uint32_t)tag.n);
    put(&b, tag.b, tag.n);
    mp3_frames(&b, 3, 1000);
    CHECK(write_file(dir, "b.mp3", &b, path, sizeof(path)) && mtags_read(path, &t), "b.mp3");
    CHECK(!strcmp(t.title, "\xc3\x96\xc3\xb6") && t.year == 2004 && !strcmp(t.albumartist, "Various") && !t.cover, "b.mp3 fields: %s %d", t.title, t.year);
    CHECK(t.duration_ms == 26122, "b.mp3: %u ms (Xing)", t.duration_ms);

    /* no ID3v2, ID3v1 at the end */
    b.n = 0;
    mp3_frames(&b, 10, 0);
    uint8_t v1[128] = "TAG";
    memcpy(v1 + 3, "Old", 3);
    memcpy(v1 + 33, "Band", 4);
    memcpy(v1 + 93, "1987", 4);
    v1[126] = 5;
    v1[127] = 17;
    put(&b, v1, 128);
    CHECK(write_file(dir, "c.mp3", &b, path, sizeof(path)) && mtags_read(path, &t), "c.mp3");
    CHECK(!strcmp(t.title, "Old") && !strcmp(t.artist, "Band") && t.year == 1987 && t.track == 5 && !strcmp(t.genre, "Rock"), "c.mp3 fields: %s %s", t.title, t.genre);
    CHECK(t.duration_ms >= 250 && t.duration_ms <= 265, "c.mp3: %u ms", t.duration_ms);

    /* FLAC: STREAMINFO, comments, a picture */
    b.n = 0;
    putstr(&b, "fLaC");
    put8(&b, 0);
    put8(&b, 0);
    put8(&b, 0);
    put8(&b, 34);
    uint8_t si[34] = { 0 };
    uint32_t rate = 44100;
    uint64_t total = 441000;
    si[10] = (uint8_t)(rate >> 12);
    si[11] = (uint8_t)(rate >> 4);
    si[12] = (uint8_t)((rate & 0xf) << 4 | (1 << 1));
    si[13] = (uint8_t)(0xf0 | (total >> 32));
    si[14] = (uint8_t)(total >> 24);
    si[15] = (uint8_t)(total >> 16);
    si[16] = (uint8_t)(total >> 8);
    si[17] = (uint8_t)total;
    put(&b, si, 34);
    struct buf vc = { 0 };
    putle32(&vc, 1);
    putstr(&vc, "x");
    const char *cm[] = { "TITLE=Flac song", "artist=A", "ALBUMARTIST=B", "TRACKNUMBER=2", "DATE=2010-01-02", "GENRE=Jazz" };
    putle32(&vc, 6);
    for (int i = 0; i < 6; i++) {
        putle32(&vc, (uint32_t)strlen(cm[i]));
        putstr(&vc, cm[i]);
    }
    put8(&b, 4);
    put8(&b, (vc.n >> 16) & 0xff);
    put8(&b, (vc.n >> 8) & 0xff);
    put8(&b, vc.n & 0xff);
    put(&b, vc.b, vc.n);
    struct buf pic = { 0 };
    putbe32(&pic, 3);
    putbe32(&pic, 9);
    putstr(&pic, "image/png");
    putbe32(&pic, 0);
    for (int i = 0; i < 4; i++)
        putbe32(&pic, 0);
    putbe32(&pic, (uint32_t)pnglen);
    put(&pic, png, pnglen);
    put8(&b, 0x80 | 6);
    put8(&b, (pic.n >> 16) & 0xff);
    put8(&b, (pic.n >> 8) & 0xff);
    put8(&b, pic.n & 0xff);
    put(&b, pic.b, pic.n);
    CHECK(write_file(dir, "d.flac", &b, path, sizeof(path)) && mtags_read(path, &t), "d.flac");
    CHECK(!strcmp(t.title, "Flac song") && !strcmp(t.artist, "A") && !strcmp(t.albumartist, "B") && t.track == 2 && t.year == 2010 && !strcmp(t.genre, "Jazz"),
          "d.flac fields: %s %s %d", t.title, t.artist, t.year);
    CHECK(t.duration_ms == 10000 && t.cover && !strcmp(t.format, "flac"), "d.flac: %u ms, cover %d", t.duration_ms, t.cover);
    CHECK(mtags_cover(path, &img) && img.w == 2, "d.flac: the cover");
    lm_img_free(&img);

    /* Ogg Opus: the head, the tags with a picture (base64 of a FLAC picture), the last page */
    b.n = 0;
    struct buf head = { 0 };
    putstr(&head, "OpusHead");
    put8(&head, 1);
    put8(&head, 2);
    put8(&head, 312 & 0xff);
    put8(&head, 312 >> 8);
    putle32(&head, 48000);
    put8(&head, 0);
    put8(&head, 0);
    put8(&head, 0);
    struct buf tags = { 0 };
    putstr(&tags, "OpusTags");
    putle32(&tags, 1);
    putstr(&tags, "x");
    static const char B64C[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    struct buf mb = { 0 };
    putstr(&mb, "METADATA_BLOCK_PICTURE=");
    for (size_t i = 0; i < pic.n; i += 3) {
        uint32_t v = (uint32_t)pic.b[i] << 16 | (i + 1 < pic.n ? (uint32_t)pic.b[i + 1] << 8 : 0) | (i + 2 < pic.n ? pic.b[i + 2] : 0);
        put8(&mb, (unsigned)B64C[v >> 18 & 63]);
        put8(&mb, (unsigned)B64C[v >> 12 & 63]);
        put8(&mb, i + 1 < pic.n ? (unsigned)B64C[v >> 6 & 63] : '=');
        put8(&mb, i + 2 < pic.n ? (unsigned)B64C[v & 63] : '=');
    }
    const char *oc[] = { "TITLE=Opus", "ARTIST=\xc3\x96" };
    putle32(&tags, 3);
    for (int i = 0; i < 2; i++) {
        putle32(&tags, (uint32_t)strlen(oc[i]));
        putstr(&tags, oc[i]);
    }
    putle32(&tags, (uint32_t)mb.n);
    put(&tags, mb.b, mb.n);
    struct { const struct buf *pk; uint64_t granule; } pages[3] = { { &head, 0 }, { &tags, 0 }, { NULL, 48000ull * 5 + 312 } };
    for (int k = 0; k < 3; k++) {
        uint8_t ph[27] = { 'O', 'g', 'g', 'S', 0, (uint8_t)(k == 0 ? 2 : k == 2 ? 4 : 0) };
        for (int i = 0; i < 8; i++)
            ph[6 + i] = (uint8_t)(pages[k].granule >> (8 * i));
        ph[14] = 7;
        ph[18] = (uint8_t)k;
        size_t n = pages[k].pk ? pages[k].pk->n : 10;
        uint8_t lace[255];
        int ns = 0;
        size_t left = n;
        while (left >= 255 && ns < 254) {
            lace[ns++] = 255;
            left -= 255;
        }
        lace[ns++] = (uint8_t)left;
        ph[26] = (uint8_t)ns;
        put(&b, ph, 27);
        put(&b, lace, (size_t)ns);
        if (pages[k].pk)
            put(&b, pages[k].pk->b, n);
        else
            for (int i = 0; i < 10; i++)
                put8(&b, 0);
    }
    CHECK(write_file(dir, "e.opus", &b, path, sizeof(path)) && mtags_read(path, &t), "e.opus");
    CHECK(!strcmp(t.title, "Opus") && !strcmp(t.artist, "\xc3\x96") && t.duration_ms == 5000 && !strcmp(t.format, "opus") && t.cover,
          "e.opus: %s %s %u ms cover %d", t.title, t.artist, t.duration_ms, t.cover);
    CHECK(mtags_cover(path, &img) && img.w == 2, "e.opus: the cover");
    lm_img_free(&img);

    /* MP4: ftyp, mdat, moov with mvhd and the iTunes list */
    b.n = 0;
    putbe32(&b, 16);
    putstr(&b, "ftypM4A ");
    putbe32(&b, 0);
    putbe32(&b, 18);
    putstr(&b, "mdat0123456789");
    size_t moov = b.n;
    putbe32(&b, 0);
    putstr(&b, "moov");
    putbe32(&b, 108);
    putstr(&b, "mvhd");
    uint8_t mv[100] = { 0 };
    mv[15] = 0xe8;
    mv[14] = 0x03;                                                      /* time scale 1000 */
    mv[18] = 0x1b;
    mv[19] = 0x58;                                                      /* 7000 */
    put(&b, mv, 100);
    size_t udta = b.n;
    putbe32(&b, 0);
    putstr(&b, "udta");
    size_t meta = b.n;
    putbe32(&b, 0);
    putstr(&b, "meta");
    putbe32(&b, 0);
    putbe32(&b, 33);
    putstr(&b, "hdlr");
    for (int i = 0; i < 25; i++)
        put8(&b, 0);
    size_t ilst = b.n;
    putbe32(&b, 0);
    putstr(&b, "ilst");
    struct { const char *ty; uint32_t kind; const void *v; size_t n; } items[] = {
        { "\xa9nam", 1, "M4A song", 8 }, { "\xa9" "ART", 1, "Artist", 6 }, { "\xa9" "alb", 1, "Record", 6 },
        { "trkn", 0, "\0\0\0\x04\0\x09\0\0", 8 }, { "covr", 14, png, pnglen },
    };
    for (size_t i = 0; i < sizeof(items) / sizeof(items[0]); i++) {
        putbe32(&b, (uint32_t)(8 + 16 + items[i].n));
        putstr(&b, items[i].ty);
        putbe32(&b, (uint32_t)(16 + items[i].n));
        putstr(&b, "data");
        putbe32(&b, items[i].kind);
        putbe32(&b, 0);
        put(&b, items[i].v, items[i].n);
    }
    patchbe32(&b, ilst, (uint32_t)(b.n - ilst));
    patchbe32(&b, meta, (uint32_t)(b.n - meta));
    patchbe32(&b, udta, (uint32_t)(b.n - udta));
    patchbe32(&b, moov, (uint32_t)(b.n - moov));
    CHECK(write_file(dir, "f.m4a", &b, path, sizeof(path)) && mtags_read(path, &t), "f.m4a");
    CHECK(!strcmp(t.title, "M4A song") && !strcmp(t.artist, "Artist") && !strcmp(t.album, "Record") && t.track == 4 && t.tracks == 9 && t.duration_ms == 7000 && t.cover,
          "f.m4a: %s %s %s %d/%d %u ms", t.title, t.artist, t.album, t.track, t.tracks, t.duration_ms);
    CHECK(mtags_cover(path, &img) && img.w == 2, "f.m4a: the cover");
    lm_img_free(&img);

    /* WAV with LIST INFO */
    b.n = 0;
    putstr(&b, "RIFF");
    putle32(&b, 0);
    putstr(&b, "WAVEfmt ");
    putle32(&b, 16);
    uint8_t fmt[16] = { 1, 0, 2, 0, 0x44, 0xac, 0, 0, 0x10, 0xb1, 0x02, 0, 4, 0, 16, 0 };
    put(&b, fmt, 16);
    putstr(&b, "LIST");
    putle32(&b, 4 + 8 + 5 + 1 + 8 + 2);
    putstr(&b, "INFOINAM");
    putle32(&b, 5);
    putstr(&b, "Wave");
    put8(&b, 0);
    put8(&b, 0);
    putstr(&b, "IART");
    putle32(&b, 2);
    putstr(&b, "W");
    put8(&b, 0);
    putstr(&b, "data");
    putle32(&b, 17640);
    for (int i = 0; i < 17640; i++)
        put8(&b, 0);
    CHECK(write_file(dir, "g.wav", &b, path, sizeof(path)) && mtags_read(path, &t), "g.wav");
    CHECK(!strcmp(t.title, "Wave") && !strcmp(t.artist, "W") && t.duration_ms == 100, "g.wav: %s %s %u ms", t.title, t.artist, t.duration_ms);

    CHECK(mtags_name_ok("x/Song.FLAC") && mtags_name_ok("a.opus") && !mtags_name_ok("a.txt") && !mtags_name_ok("mp3"), "names");
    CHECK(!mtags_read("/nonexistent/x.mp3", &t), "a missing file");
    free(b.b);
    free(tag.b);
    free(vc.b);
    free(pic.b);
    free(head.b);
    free(tags.b);
    free(mb.b);
    free(png);
    return bad;
#undef CHECK
}
