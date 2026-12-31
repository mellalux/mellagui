/* staffview.c - see staffview.h. */
#include "staffview.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "font.h"
#include "../src/lang.h"

#define PAPER 0xf2eee1u
#define INK 0x23262eu
#define RULE 0x8d8a80u
#define AHEAD_MS 4000                   /* what fits right of the line */
#define TREBLE_LOW 30                   /* E4, the treble staff's bottom line */
#define BASS_LOW 18                     /* G2, the bass staff's */

int staff_step(int note, int *sharp)
{
    static const int letter[12] = { 0, 0, 1, 1, 2, 3, 3, 4, 4, 5, 5, 6 };
    static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
    if (sharp)
        *sharp = black[note % 12];
    return (note / 12 - 1) * 7 + letter[note % 12];
}

static int draw_key;
static double g_zoom = 1.0;
#define REF_KEY 99                      /* draw_note_ex: the sign is judged against the key signature */

void staff_write_zoom(double zoom) { g_zoom = zoom < 0.3 ? 0.3 : zoom > 3 ? 3 : zoom; }                    /* the key signature the notes are written in (the lesson's staff has none) */

int staff_key_alt(int key, int letter)
{
    static const int sharps[7] = { 3, 0, 4, 1, 5, 2, 6 }, flats[7] = { 6, 2, 5, 1, 4, 0, 3 };     /* F C G D A E B, and B E A D G C F */
    for (int i = 0; i < (key < 0 ? -key : key) && i < 7; i++)
        if ((key > 0 ? sharps[i] : flats[i]) == letter)
            return key > 0 ? 1 : -1;
    return 0;
}

struct page {
    struct wlwin *w;
    int top, bottom;
    double s;                           /* between two lines */
    int treble, bass, pedal;            /* y of the bottom lines of the staves (pedal: 0 when there is no third one) */
};

static int g_pedal;                     /* the writer shows a third staff, for the pedal */
void staff_write_pedal(bool on) { g_pedal = on; }
static const char (*g_sound_names)[24];
void staff_write_sounds(const char (*names)[24]) { g_sound_names = names; }
static int hand_idx(int hand) { return hand == HAND_LEFT ? 1 : hand == HAND_PEDAL ? 2 : 0; }
static int staff_base(const struct page *p, int st) { return st == 2 ? p->pedal : st == 1 ? p->bass : p->treble; }
static int lowest(const struct page *p) { return p->pedal ? p->pedal : p->bass; }

static void fill(const struct page *p, int x, int y, int width, int height, uint32_t c)
{
    if (y < p->top)
        height -= p->top - y, y = p->top;
    if (y + height > p->bottom)
        height = p->bottom - y;
    if (height > 0 && width > 0)
        wlwin_fill(p->w, x, y, width, height, c);
}

/* a thick line through points given in line spaces from (x, y), upwards positive */
static void stroke(const struct page *p, double x, double y, const double (*pt)[2], int n, double thick, uint32_t c)
{
    int th = (int)(thick * p->s + 0.5);
    th = th < 2 ? 2 : th;
    for (int i = 0; i + 1 < n; i++) {
        double dx = (pt[i + 1][0] - pt[i][0]) * p->s, dy = (pt[i + 1][1] - pt[i][1]) * p->s;
        int steps = (int)((dx < 0 ? -dx : dx) + (dy < 0 ? -dy : dy)) + 1;
        for (int k = 0; k <= steps; k++) {
            int px = (int)(x + pt[i][0] * p->s + dx * k / steps) - th / 2;
            int py = (int)(y - pt[i][1] * p->s - dy * k / steps) - th / 2;
            if (py >= p->top && py + th <= p->bottom)
                wlwin_round_fill(p->w, px, py, th, th, th / 2, c);
        }
    }
}

static void ellipse(const struct page *p, int cx, int cy, double rx, double ry, uint32_t c)
{
    for (int dy = (int)-ry; dy <= (int)ry; dy++) {
        double t = 1 - dy * dy / (ry * ry), half = 0;
        for (double step = rx; step > 0.05; step /= 2)        /* sqrt(t) * rx, without libm */
            if ((half + step) * (half + step) <= t * rx * rx)
                half += step;
        fill(p, cx - (int)(half + 0.5), cy + dy, 2 * (int)(half + 0.5) + 1, 1, c);
    }
}

static int step_y(const struct page *p, int step, int bass)
{
    return staff_base(p, bass) - (int)((step - (bass ? BASS_LOW : TREBLE_LOW)) * p->s / 2);
}

/* the staff a note of `bass` (0 treble, 1 bass, 2 pedal) is really drawn on: one that is too far from its own staff for ledger lines is written on the next one
 * (what draw_note_ex does; the signs, ties and beams of the note must follow it) */
static int eff_staff(int step, int bass)
{
    int low = bass ? BASS_LOW : TREBLE_LOW;
    if (bass == 2 && step > low + 14)
        bass = 1;
    if (bass != 2 && step > low + 18)
        return 0;
    if (bass != 2 && step < low - 10)
        return 1;
    return bass;
}

/* a sharp, a flat or a natural sign, its middle at x, y */
static void accidental(const struct page *p, int x, int y, int sign, uint32_t c)
{
    if (sign < 0) {
        static const double b[][2] = { { -0.25, 1.4 }, { -0.25, -0.5 }, { 0.3, 0.0 }, { 0.3, 0.45 }, { -0.25, 0.3 } };
        stroke(p, x, y, b, 5, 0.14, c);
    } else if (sign > 0) {
        static const double v1[2][2] = { { -0.22, -0.9 }, { -0.22, 0.8 } }, v2[2][2] = { { 0.22, -0.8 }, { 0.22, 0.9 } };
        static const double h1[2][2] = { { -0.45, 0.2 }, { 0.45, 0.45 } }, h2[2][2] = { { -0.45, -0.45 }, { 0.45, -0.2 } };
        stroke(p, x, y, v1, 2, 0.1, c);
        stroke(p, x, y, v2, 2, 0.1, c);
        stroke(p, x, y, h1, 2, 0.18, c);
        stroke(p, x, y, h2, 2, 0.18, c);
    } else {
        static const double v1[2][2] = { { -0.22, -1.0 }, { -0.22, 0.55 } }, v2[2][2] = { { 0.22, -0.55 }, { 0.22, 1.0 } };
        static const double h1[2][2] = { { -0.22, 0.55 }, { 0.22, 0.35 } }, h2[2][2] = { { -0.22, -0.35 }, { 0.22, -0.55 } };
        stroke(p, x, y, v1, 2, 0.1, c);
        stroke(p, x, y, v2, 2, 0.1, c);
        stroke(p, x, y, h1, 2, 0.18, c);
        stroke(p, x, y, h2, 2, 0.18, c);
    }
}

/* the key signature after the clefs of both staves */
static void draw_signature(const struct page *p, int key)
{
    static const int sharp_at[2][7] = { { 38, 35, 39, 36, 33, 37, 34 }, { 24, 21, 25, 22, 19, 23, 20 } };    /* F C G D A E B: treble, bass */
    static const int flat_at[2][7] = { { 34, 37, 33, 36, 32, 35, 31 }, { 20, 23, 19, 22, 18, 21, 17 } };     /* B E A D G C F */
    for (int i = 0; i < (key < 0 ? -key : key) && i < 7; i++)
        for (int k = 0; k < 2; k++)
            accidental(p, 24 + (int)((3.2 + 0.75 * i) * p->s), step_y(p, key > 0 ? sharp_at[k][i] : flat_at[k][i], k), key > 0 ? 1 : -1, INK);
}

/* One note: its head at x, ledger lines, a sharp, stem, flags and dot after its length in quarters (0 = a head only). */
static bool draw_cross;                                     /* the head being drawn is a drum's */

static void draw_note_ex(const struct page *p, int x, int note, int bass, double quarters, uint32_t c, bool flat, bool nostem, int ref, int dir)
{
    int sharp, step = staff_step(note, &sharp), low = bass ? BASS_LOW : TREBLE_LOW;
    int sign = 0;                                           /* the accidental the note has: -1 flat, 0 natural, +1 sharp */
    if (flat && sharp)
        step++, sign = -1;
    else if (sharp)
        sign = 1;
    int key_alt = ref == REF_KEY ? staff_key_alt(draw_key, step % 7) : ref;
    bass = eff_staff(step, bass);                           /* too far for ledger lines: the other staff (above the pedal staff: the bass staff) */
    low = bass ? BASS_LOW : TREBLE_LOW;
    int y = step_y(p, step, bass);
    double s = p->s, rx = 0.66 * s, ry = 0.47 * s;
    for (int k = low - 2; k >= step; k -= 2)
        fill(p, x - (int)s, step_y(p, k, bass), (int)(2 * s), 1, RULE);
    for (int k = low + 10; k <= step; k += 2)
        fill(p, x - (int)s, step_y(p, k, bass), (int)(2 * s), 1, RULE);
    bool open = quarters >= 1.7, stem = quarters > 0 && quarters < 3.4;
    bool dot = (quarters >= 2.6 && quarters < 3.4) || (quarters >= 1.3 && quarters < 1.7) || (quarters >= 0.6 && quarters < 0.8);
    if (draw_cross) {                                       /* a drum: a cross for a head */
        static const double d1[2][2] = { { -0.6, -0.5 }, { 0.6, 0.5 } }, d2[2][2] = { { -0.6, 0.5 }, { 0.6, -0.5 } };
        stroke(p, x, y, d1, 2, 0.16, c);
        stroke(p, x, y, d2, 2, 0.16, c);
    } else
        ellipse(p, x, y, rx, ry, c);
    if (open && !draw_cross)
        ellipse(p, x, y, rx * 0.6, ry * 0.55, PAPER);
    if (sign != key_alt)
        accidental(p, x - (int)(1.45 * s), y, sign, c);
    if (dot)
        ellipse(p, x + (int)(1.15 * s), step % 2 == low % 2 ? y - (int)(s / 2) : y, 0.18 * s, 0.18 * s, c);
    if (!stem || nostem)
        return;
    int up = dir ? dir > 0 : step < low + 4, len = (int)(3.4 * s), th = s > 11 ? 2 : 1;
    int sx = up ? x + (int)rx - th + 1 : x - (int)rx, end = up ? y - len : y + len;
    fill(p, sx, up ? end : y, th, len, c);
    int flags = quarters < 0.4 ? 2 : quarters < 0.8 ? 1 : 0;
    for (int k = 0; k < flags; k++) {
        double d = up ? -1 : 1;
        const double flag[3][2] = { { 0, 0 }, { 0.75, d * 0.8 }, { 0.65, d * 1.7 } };
        stroke(p, sx, end + (up ? 1 : -1) * k * 0.8 * s, flag, 3, 0.18, c);
    }
}

static void draw_note(const struct page *p, int x, int note, int bass, double quarters, uint32_t c, bool flat)
{
    draw_note_ex(p, x, note, bass, quarters, c, flat, false, REF_KEY, 0);
}

static void draw_clefs(const struct page *p, int x)
{
    static const double g[][2] = { { 0.9, 0.0 }, { 0.6, 0.5 }, { 1.1, 0.9 }, { 1.7, 0.5 }, { 1.8, -0.2 }, { 1.2, -0.8 }, { 0.4, -0.7 }, { 0.0, 0.1 },
                                   { 0.2, 1.0 }, { 1.0, 1.9 }, { 1.6, 2.7 }, { 1.7, 3.6 }, { 1.4, 4.1 }, { 1.0, 3.6 }, { 0.9, 2.8 }, { 1.1, 1.5 },
                                   { 1.3, 0.0 }, { 1.5, -1.4 }, { 1.4, -2.0 }, { 0.9, -2.2 }, { 0.5, -1.9 } };
    static const double f[][2] = { { 0.3, 0.0 }, { 0.5, 0.6 }, { 1.2, 0.9 }, { 1.9, 0.5 }, { 2.0, -0.3 }, { 1.6, -1.3 }, { 0.9, -2.0 }, { 0.0, -2.6 } };
    stroke(p, x, p->treble - p->s, g, (int)(sizeof(g) / sizeof(g[0])), 0.17, INK);             /* round the G line */
    stroke(p, x, p->bass - 3 * p->s, f, (int)(sizeof(f) / sizeof(f[0])), 0.2, INK);            /* from the F line */
    ellipse(p, x + (int)(0.45 * p->s), p->bass - (int)(3 * p->s), 0.4 * p->s, 0.4 * p->s, INK);
    for (int d = -1; d <= 1; d += 2)
        ellipse(p, x + (int)(2.6 * p->s), p->bass - (int)((3 + 0.5 * d) * p->s), 0.2 * p->s, 0.2 * p->s, INK);
    if (p->pedal) {                                         /* the third staff: another bass clef */
        stroke(p, x, p->pedal - 3 * p->s, f, (int)(sizeof(f) / sizeof(f[0])), 0.2, INK);
        ellipse(p, x + (int)(0.45 * p->s), p->pedal - (int)(3 * p->s), 0.4 * p->s, 0.4 * p->s, INK);
        for (int d = -1; d <= 1; d += 2)
            ellipse(p, x + (int)(2.6 * p->s), p->pedal - (int)((3 + 0.5 * d) * p->s), 0.2 * p->s, 0.2 * p->s, INK);
    }
}

/* the paper with both staves and their clefs */
static struct page blank_page(struct wlwin *w, int top, int bottom, bool pedal)
{
    struct page p = { w, top, bottom, 0, 0, 0, 0 };
    p.s = (bottom - top) / (pedal ? 25.0 : 17.0);
    p.s = p.s > 17 ? 17 : p.s < 6 ? 6 : p.s;
    int mid = (top + bottom) / 2;
    p.treble = pedal ? top + (int)(6.5 * p.s) : mid - (int)(2 * p.s);
    p.bass = pedal ? p.treble + (int)(8 * p.s) : mid + (int)(6 * p.s);
    p.pedal = pedal ? p.bass + (int)(8 * p.s) : 0;
    fill(&p, 0, top, w->bw, bottom - top, PAPER);
    for (int k = 0; k < 5; k++) {
        fill(&p, 12, p.treble - (int)(k * p.s), w->bw - 24, 1, RULE);
        fill(&p, 12, p.bass - (int)(k * p.s), w->bw - 24, 1, RULE);
        if (pedal)
            fill(&p, 12, p.pedal - (int)(k * p.s), w->bw - 24, 1, RULE);
    }
    fill(&p, 12, p.treble - (int)(4 * p.s), 2, lowest(&p) - p.treble + (int)(4 * p.s) + 1, INK);
    draw_clefs(&p, 24);
    return p;
}

static void draw_word(const struct page *p, int x, int y, const char *txt, uint32_t ink, bool bold, int avail);

int staff_paint(struct wlwin *w, int top, int bottom, const struct lesson *l, const uint8_t down[128])
{
    const struct song *song = l->song;
    bool pedal = false;                                     /* a song written with a pedal staff has it here too */
    for (int i = 0; song && i < song->n && !pedal; i++)
        pedal = song->notes[i].pedal && !SONG_IS_DRUM(song->notes[i].prog);
    struct page p = blank_page(w, top, bottom, pedal);
    draw_key = 0;
    int now = 24 + (int)(9 * p.s);                          /* the line the notes are played at */
    int count = 0;
    if (song && song->nbeats > 1) {
        char num[8];
        snprintf(num, sizeof(num), "%d", song->beats[0].per);
        const char *den = song->unit == 8 ? "8" : "4";
        double size = p.s / 8.0;
        for (int k = 0; k < (pedal ? 3 : 2); k++) {
            int base = staff_base(&p, k);
            wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(4.1 * p.s), num, size, true, INK, 60);
            wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(2.1 * p.s), den, size, true, INK, 60);
        }
    }
    fill(&p, now, p.treble - (int)(6 * p.s), 2, lowest(&p) - p.treble + (int)(8 * p.s), 0x3d7fe0u);
    if (song) {
        double per_ms = (w->bw - now) / (double)AHEAD_MS;
        int left = now - (int)(2.5 * p.s);
        for (int i = 0; i < song->nbeats; i++) {            /* bar lines, a little before the bar's first note */
            int x = now + (int)((song->beats[i].ms - l->pos) * per_ms - 1.8 * p.s);
            if (x >= w->bw - 12)
                break;
            if (song->beats[i].first && x > left) {
                fill(&p, x, p.treble - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
                fill(&p, x, p.bass - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
                if (pedal)
                    fill(&p, x, p.pedal - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
            }
        }
        int beat = 0;
        for (int i = 0; i < song->n; i++) {
            const struct song_note *n = &song->notes[i];
            int x = now + (int)((n->start - l->pos) * per_ms);
            if (x >= w->bw - 12)
                break;
            if (SONG_IS_DRUM(n->prog))
                continue;
            if (x < left)
                continue;
            double quarters = 1;
            if (song->nbeats > 1) {
                while (beat + 2 < song->nbeats && song->beats[beat + 1].ms <= n->start)
                    beat++;
                double len = song->beats[beat + 1].ms - song->beats[beat].ms;
                if (len > 0)
                    quarters = n->dur / len * 4.0 / (song->unit == 8 ? 8 : 4);
            }
            bool due = l->state[i] == NOTE_PENDING && lesson_yours(l, i) && n->start <= l->pos + 30;
            uint32_t c = l->state[i] == NOTE_HIT ? 0xc07c14u : l->state[i] == NOTE_MISSED ? 0xc23b3bu : song_colour(song->multi ? n->col : 0, n->hand == HAND_LEFT);
            int st = pedal && n->pedal ? 2 : n->hand == HAND_LEFT;
            draw_note(&p, x, n->note, st, quarters, c, false);
            count++;
            if (due) {                                      /* its name, to learn the places by */
                char name[16];
                snprintf(name, sizeof(name), "%s", song_note_name(n->note));
                int y = st == 2 ? p.pedal + (int)(0.9 * p.s) : st ? p.bass + (int)(0.9 * p.s) : p.treble - (int)(6 * p.s);     /* above and below, clear of notes */
                y = y < top + 1 ? top + 1 : y > bottom - 14 ? bottom - 14 : y;
                wlwin_text_sized(w, x + (int)(0.5 * p.s), y, name, 0.8, true, c, 40);
            }
        }
        for (int i = 0; i < song->ntexts; i++) {            /* the words in the gap under the right hand, the chord names over it, at their times */
            const struct song_text *t = &song->texts[i];
            int x = now + (int)((t->ms - l->pos) * per_ms);
            if (x >= w->bw - 12)
                break;
            if (x < left - 40)
                continue;
            char txt[40];
            snprintf(txt, sizeof(txt), "%s%s", t->s, t->kind == 0 && (t->flags & SONG_TEXT_JOIN) ? "-" : "");
            uint32_t tc = t->ms <= l->pos ? 0x2a5fc0u : t->kind == 0 ? 0x4a2f8au : 0x7a4a14u;
            int avail = 0;
            for (int j = i + 1; j < song->ntexts; j++)
                if (song->texts[j].kind == t->kind) {
                    avail = now + (int)((song->texts[j].ms - l->pos) * per_ms) - x - 4;
                    break;
                }
            draw_word(&p, x, t->kind == 0 ? p.treble + (int)(1.5 * p.s) : p.treble - (int)(7.4 * p.s), txt, tc, t->kind == 1, avail);
        }
        if (l->loop_b >= 0) {
            int x = now + (int)((l->loop_b - l->pos) * per_ms);
            if (x > left && x < w->bw - 12)
                fill(&p, x, p.treble - (int)(5 * p.s), 2, lowest(&p) - p.treble + (int)(6 * p.s), 0xd08a1eu);
        }
    }
    for (int n = 0; n < 128; n++)                           /* free play: the keys held, to the left of the line (in a lesson */
        if (!song && down[n] && n >= 24 && n < 108)         /* the program's own notes are held keys too) */
            draw_note(&p, now - (int)(1.2 * p.s), n, n < 60, 0, 0x7a3fb0u, false);
    return count;
}

/* ---- writing ---- */

#define LEFT_EDGE 11                     /* in line spaces from 24: where tick 0 is, after the clefs and the time signature */

static struct page write_page(struct wlwin *w, int top, int bottom)
{
    struct page p = { w, top, bottom, 0, 0, 0, 0 };
    p.s = (bottom - top) / (g_pedal ? 25.0 : 17.0);
    p.s = p.s > 17 ? 17 : p.s < 6 ? 6 : p.s;
    int mid = (top + bottom) / 2;
    p.treble = g_pedal ? top + (int)(6.5 * p.s) : mid - (int)(2 * p.s);
    p.bass = g_pedal ? p.treble + (int)(8 * p.s) : mid + (int)(6 * p.s);
    p.pedal = g_pedal ? p.bass + (int)(8 * p.s) : 0;
    return p;
}

static double px_per_tick(const struct page *p) { return p->s * 7 / SCORE_PPQ * g_zoom; }

int staff_write_x(struct wlwin *w, int top, int bottom, int scroll, int32_t tick)
{
    struct page p = write_page(w, top, bottom);
    return 24 + (int)(LEFT_EDGE * p.s) + (int)(tick * px_per_tick(&p)) - scroll;
}

int staff_write_line(struct wlwin *w, int top, int bottom, int scroll, int32_t tick)
{
    struct page p = write_page(w, top, bottom);
    return staff_write_x(w, top, bottom, scroll, tick) - (int)(0.8 * p.s);
}

double staff_write_at_line(struct wlwin *w, int top, int bottom, int scroll, int x)
{
    struct page p = write_page(w, top, bottom);
    return (x + (int)(0.8 * p.s) - 24 - (int)(LEFT_EDGE * p.s) + scroll) / px_per_tick(&p);
}

void staff_write_extent(struct wlwin *w, int top, int bottom, const struct score *s, int *total, int *view)
{
    struct page p = write_page(w, top, bottom);
    *view = w->bw - 24 - (int)(LEFT_EDGE * p.s);
    int32_t end = score_end(s) > s->cursor ? score_end(s) : s->cursor;
    *total = (int)((end + 2 * score_bar(s)) * px_per_tick(&p));
}

bool staff_write_hit(struct wlwin *w, int top, int bottom, int scroll, int x, int y, double *tick, int *note, int *hand)
{
    struct page p = write_page(w, top, bottom);
    int now = 24 + (int)(LEFT_EDGE * p.s);
    if (y < top || y >= bottom || x < now - (int)p.s)
        return false;
    *tick = (x - now + scroll) / px_per_tick(&p) ;
    *hand = p.pedal && y > (p.bass + p.pedal - (int)(4 * p.s)) / 2 ? HAND_PEDAL : y > (p.treble + p.bass - (int)(4 * p.s)) / 2 ? HAND_LEFT : HAND_RIGHT;
    int bass = hand_idx(*hand);
    double d = (staff_base(&p, bass) - y) / (p.s / 2);
    int step = (bass ? BASS_LOW : TREBLE_LOW) + (int)(d + (d < 0 ? -0.5 : 0.5));
    static const int semis[7] = { 0, 2, 4, 5, 7, 9, 11 };
    if (step < 7)
        return false;
    *note = (step / 7 + 1) * 12 + semis[step % 7];
    return true;
}


/* ---- what is written, as it would be engraved: bars, ties, beams, rests ---- */

struct seg { int32_t tick; int16_t dur; uint8_t note, hand, flat, tie, up; uint16_t beam; uint16_t art; int8_t ref; uint8_t voice, part; };
#define MAX_SEGS 4096
static const int std_dur[] = { 192, 144, 96, 72, 48, 36, 24, 12 };      /* whole, dotted half, half, dotted quarter, quarter, dotted eighth, eighth, sixteenth */

static int by_seg(const void *x, const void *y)
{
    const struct seg *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : (int)a->note - (int)b->note;
}

/* the notes cut at the bar lines and into the lengths a note can have; the pieces of one note are tied */
static int segments(const struct score *s, int32_t t_from, int32_t t_to, struct seg *out, int max)
{
    int k = 0;
    for (int i = 0; i < s->count && k < max; i++) {
        const struct score_note *n = &s->n[i];
        if (n->tick > t_to)
            break;
        if (n->tick + n->len < t_from || (n->art & SCORE_GRACE))        /* (a grace note is drawn on its own) */
            continue;
        if (n->art & SCORE_TRIPLET) {                       /* a note of a triplet looks as long as it would without it */
            out[k++] = (struct seg){ n->tick, (int16_t)(n->len * 3 / 2), n->note, n->hand, n->flat, 0, 0, 0, n->art, 0, n->voice, n->part };
            continue;
        }
        int32_t t = n->tick, remain = n->len;
        int prev = -1;
        while (remain >= 12 && k < max) {
            int32_t be = score_bar_next(s, t);
            int whole = remain < be - t ? remain : be - t, piece = whole;
            int32_t pt = t;
            while (piece >= 12 && k < max) {
                int d = 12;
                for (size_t q = 0; q < sizeof(std_dur) / sizeof(std_dur[0]); q++)
                    if (std_dur[q] <= piece) {
                        d = std_dur[q];
                        break;
                    }
                out[k++] = (struct seg){ pt, (int16_t)d, n->note, n->hand, n->flat, 0, 0, 0, n->art, 0, n->voice, n->part };
                if (prev >= 0)
                    out[prev].tie = 1;
                prev = k - 1;
                pt += d;
                piece -= d;
            }
            t += whole;
            remain -= whole;
        }
    }
    qsort(out, (size_t)k, sizeof(*out), by_seg);
    return k;
}

static bool beamable(const struct seg *g) { return g->dur < 48; }

/* which group of a bar a tick is in: eighths hang together by the beat (by the dotted quarter in 6/8) */
static int beam_window(const struct score *s, int32_t tick)
{
    int32_t at = score_bar_start(s, tick);
    int gl = score_meters[score_meter_at(s, tick)].den == 8 ? 72 : 48;
    return (int)(at * 8 + (tick - at) / gl);
}

static int seg_step(const struct seg *g)
{
    int sharp, st = staff_step(g->note, &sharp);
    return g->flat && sharp ? st + 1 : st;
}

static uint32_t hand_colour(int hand) { return song_colour(0, hand != HAND_RIGHT); }
static uint32_t seg_colour(const struct seg *g) { return song_colour(g->part, g->hand != HAND_RIGHT); }       /* (the first part keeps the hand's colour) */

/* the beams of run `id`: one stem to each onset, a beam across (a second one for sixteenths) */
static void draw_run(const struct page *p, const struct seg *sg, int n, int id, int now, int scroll, double ppt, bool up)
{
    int onset_tick[64], onset_min[64], onset_max[64], onset_dur[64], m = 0;
    int bass = 0;
    for (int i = 0; i < n; i++) {
        if (sg[i].beam != id)
            continue;
        int st = seg_step(&sg[i]);
        bass = eff_staff(st, hand_idx(sg[i].hand));
        int y = step_y(p, st, bass);
        if (!m || onset_tick[m - 1] != sg[i].tick) {
            if (m == 64)
                break;
            onset_tick[m] = sg[i].tick, onset_min[m] = onset_max[m] = y, onset_dur[m] = sg[i].dur;
            m++;
        } else {
            onset_min[m - 1] = y < onset_min[m - 1] ? y : onset_min[m - 1];
            onset_max[m - 1] = y > onset_max[m - 1] ? y : onset_max[m - 1];
            onset_dur[m - 1] = sg[i].dur < onset_dur[m - 1] ? sg[i].dur : onset_dur[m - 1];
        }
    }
    if (m < 2)
        return;
    double s = p->s, rx = 0.66 * s;
    int th = s > 11 ? 2 : 1, bt = (int)(0.42 * s) < 2 ? 2 : (int)(0.42 * s), gap = (int)(0.2 * s) < 1 ? 1 : (int)(0.2 * s);
    int yb = up ? onset_min[0] : onset_max[0];
    for (int k = 0; k < m; k++)
        yb = up ? (onset_min[k] < yb ? onset_min[k] : yb) : (onset_max[k] > yb ? onset_max[k] : yb);
    yb += up ? -(int)(3.2 * s) : (int)(3.2 * s);
    uint32_t c = hand_colour(bass ? HAND_LEFT : HAND_RIGHT);
    int sx[64];
    for (int k = 0; k < m; k++) {
        int x = now + (int)(onset_tick[k] * ppt) - scroll;
        sx[k] = up ? x + (int)rx - th + 1 : x - (int)rx;
        if (up)
            fill(p, sx[k], yb, th, onset_max[k] - yb, c);
        else
            fill(p, sx[k], onset_min[k], th, yb - onset_min[k], c);
    }
    fill(p, sx[0], up ? yb : yb - bt, sx[m - 1] - sx[0] + th, bt, c);
    int y2 = up ? yb + bt + gap : yb - bt - gap - bt;
    for (int k = 0; k < m; k++) {
        if (onset_dur[k] > 12)
            continue;
        if (k + 1 < m && onset_dur[k + 1] <= 12)
            fill(p, sx[k], y2, sx[k + 1] - sx[k] + th, bt, c);
        else if (!(k > 0 && onset_dur[k - 1] <= 12))
            fill(p, k + 1 < m ? sx[k] : sx[k] - (int)(0.9 * s), y2, (int)(0.9 * s) + th, bt, c);
    }
}

/* a tie from a head to the same note's next piece, on the side the stem is not */
static void draw_tie(const struct page *p, int x0, int x1, int y, bool below, uint32_t c)
{
    if (x1 - x0 < 6)
        return;
    int sag = (int)(0.7 * p->s), n = x1 - x0;
    for (int q = 0; q <= n; q++) {
        double u = (double)q / n;
        int yy = y + (below ? 1 : -1) * (int)(sag * 4 * u * (1 - u));
        fill(p, x0 + (int)((x1 - x0) * u), yy, 2, 2, c);
    }
}

/* the rests of a hand: the gaps between its notes, up to the end of the last bar */
#define TWO_BARS 4096
static uint8_t two_bars[3][TWO_BARS];            /* [hand][bar]: the bar has a second voice in that hand (set by draw_piece) */

static const struct score *draw_s;               /* the piece being drawn (its bars are not all of one length) */

static bool two_voices(int hand, int32_t tick, int bar)
{
    (void)bar;
    int b = score_bar_index(draw_s, tick);
    return b >= 0 && b < TWO_BARS && two_bars[hand_idx(hand)][b];
}

static void draw_rests(const struct page *p, const struct score *s, int hand, int voice, int now, int left, int scroll, double ppt)
{
    int bar = 0, base = staff_base(p, hand_idx(hand));
    int32_t limit = score_end(s) > 0 ? score_bar_next(s, score_end(s) - 1) : 0, covered = 0;
    bool any = false;
    for (int i = 0; i < s->count; i++)
        any = any || (s->n[i].hand == hand && s->n[i].voice == voice);
    if (!any)
        return;
    const uint32_t c = 0x555a66u;
    double sp = p->s;
    for (int i = 0; i <= s->count; i++) {
        int32_t next = limit;
        if (i < s->count) {
            if (s->n[i].hand != hand || s->n[i].voice != voice)
                continue;
            next = s->n[i].tick;
        }
        for (int32_t t = covered; t < next;) {                      /* the gap, in pieces that do not cross a bar */
            int32_t be = score_bar_next(s, t), end = next < be ? next : be, len = end - t;
            int x = now + (int)(t * ppt) - scroll;
            bool two = two_voices(hand, t, bar), whole_bar = len == score_bar_len(s, t) && t == score_bar_start(s, t);
            int dy = !two ? 0 : (voice & 1 ? 1 : -1) * (int)((voice >= 2 ? 2.6 : 1.3) * p->s);   /* several voices: the rests keep apart (the third and fourth outside the first two) */
            if (voice && !two)                      /* the second voice has rests only where it plays */
                goto next_piece;
            if (whole_bar)
                x += (int)(len * ppt / 2) - (int)(1.2 * sp);
            for (int at = t; len >= ((at % 12) || (len % 12) ? 8 : 12);) {
                static const int tri_dur[] = { 128, 64, 32, 16, 8 };          /* the rests of a triplet: they look as long as 192, 96, 48, 24, 12 */
                bool tri = (at % 12) || (len % 12);
                int d = tri ? 8 : 12;
                for (size_t q = 0; q < (tri ? 5 : sizeof(std_dur) / sizeof(std_dur[0])); q++)
                    if ((tri ? tri_dur[q] : std_dur[q]) <= len) {
                        d = tri ? tri_dur[q] : std_dur[q];
                        break;
                    }
                int rx = whole_bar ? x : now + (int)(at * ppt) - scroll;
                int dd = whole_bar ? 192 : tri ? d * 3 / 2 : d;
                if (rx >= left && rx < p->w->bw - 12) {
                    int mid = base + dy - (int)(2 * sp);
                    bool dotted = dd == 144 || dd == 72 || dd == 36;
                    int basic = dd == 144 ? 96 : dd == 72 ? 48 : dd == 36 ? 24 : dd;
                    if (basic == 192) {
                        fill(p, rx - (int)(0.7 * sp), base + dy - (int)(3 * sp), (int)(1.4 * sp), (int)(0.5 * sp) + 1, c);
                    } else if (basic == 96) {
                        fill(p, rx - (int)(0.7 * sp), mid - (int)(0.5 * sp), (int)(1.4 * sp), (int)(0.5 * sp) + 1, c);
                    } else if (basic == 48) {
                        static const double z[][2] = { { 0.3, 1.5 }, { -0.3, 0.8 }, { 0.3, 0.0 }, { -0.3, -0.7 }, { 0.2, -1.4 } };
                        stroke(p, rx, mid, z, 5, 0.26, c);
                    } else {
                        static const double sl[2][2] = { { 0.5, 1.0 }, { -0.4, -1.3 } };
                        stroke(p, rx, mid, sl, 2, 0.2, c);
                        ellipse(p, rx - (int)(0.35 * sp), mid - (int)(0.6 * sp), 0.3 * sp, 0.3 * sp, c);
                        if (basic == 12)
                            ellipse(p, rx - (int)(0.65 * sp), mid + (int)(0.1 * sp), 0.3 * sp, 0.3 * sp, c);
                    }
                    if (dotted)
                        ellipse(p, rx + (int)(1.0 * sp), mid - (int)(0.5 * sp), 0.18 * sp, 0.18 * sp, c);
                }
                if (whole_bar)
                    break;
                at += d;
                len -= d;
            }
        next_piece:
            t = end;
        }
        if (i < s->count && s->n[i].tick + s->n[i].len > covered)
            covered = s->n[i].tick + s->n[i].len;
        else if (i < s->count && s->n[i].tick > covered)
            covered = s->n[i].tick;
    }
}

/* A word or a chord name, after the notes, on a patch of paper so no stem runs through it. Words go in the gap between the staves, where the right hand's
 * low notes are few; their size grows with the staff's. */
static void draw_word(const struct page *p, int x, int y, const char *txt, uint32_t ink, bool bold, int avail)
{
    double sc = p->s / 9.5;
    sc = sc < 1.0 ? 1.0 : sc > 1.8 ? 1.8 : sc;
    int tw = wlwin_text_sized_w(p->w, txt, sc, bold);
    if (avail > 8 && tw > avail) {                                  /* the next word is close: this one is smaller, not over it */
        sc = sc * avail / tw < 0.6 ? 0.6 : sc * avail / tw;
        tw = wlwin_text_sized_w(p->w, txt, sc, bold);
    }
    int th = (int)(LM_FONT_H * sc);
    y = y < p->top + 1 ? p->top + 1 : y > p->bottom - th - 2 ? p->bottom - th - 2 : y;
    fill(p, x - 2, y - 1, tw + 4, th + 2, PAPER);
    wlwin_text_sized(p->w, x, y, txt, sc, bold, ink, tw + 8);
}

/* every note of the piece: rests, then heads with stems or beams, and the ties */
static void draw_piece(const struct page *p, const struct score *s, int now, int left, int scroll, double ppt)
{
    struct wlwin *w = p->w;
    int32_t t_from = (int32_t)((scroll - 2 * p->s) / ppt), t_to = (int32_t)((scroll + w->bw) / ppt);
    static struct seg sg[MAX_SEGS];
    int n = segments(s, t_from - 400, t_to, sg, MAX_SEGS);
    int prev = -1;                                                  /* the dynamics between the staves, where they change */
    for (int i = 0, at = -1; i < s->count; i++) {
        if (s->n[i].tick == at)
            continue;
        at = s->n[i].tick;
        int level = score_dynamic(s->n[i].vel), x = now + (int)(at * ppt) - scroll - (int)(0.4 * p->s);
        if (level != prev && x >= left && x < w->bw - 40)
            wlwin_text_sized(w, x, p->treble + (int)(0.3 * p->s), score_dynamic_name[level], p->s / 14.0, true, 0x9a3030u, 40);
        prev = level;
    }
    draw_s = s;
    memset(two_bars, 0, sizeof(two_bars));
    for (int i = 0; i < s->count; i++)
        if (s->n[i].voice)
            for (int b = score_bar_index(s, s->n[i].tick); b <= score_bar_index(s, s->n[i].tick + s->n[i].len - 1) && b < TWO_BARS; b++)
                two_bars[hand_idx(s->n[i].hand)][b] = 1;
    for (int v = 0; v < 4; v++) {
        draw_rests(p, s, HAND_RIGHT, v, now, left, scroll, ppt);
        draw_rests(p, s, HAND_LEFT, v, now, left, scroll, ppt);
        if (p->pedal)
            draw_rests(p, s, HAND_PEDAL, v, now, left, scroll, ppt);
    }
    {                                                               /* a sign holds to the end of the bar: only a change of it is written */
        int8_t state[3][128];
        int bar_no[3] = { -1, -1, -1 };
        memset(state, 99, sizeof(state));
        for (int i = 0; i < n; i++) {
            int h = hand_idx(sg[i].hand), sharp, step = staff_step(sg[i].note, &sharp), alt = sharp ? (sg[i].flat ? -1 : 1) : 0;
            if (sg[i].flat && sharp)
                step++;
            if (bar_no[h] != score_bar_index(s, sg[i].tick)) {
                bar_no[h] = score_bar_index(s, sg[i].tick);
                memset(state[h], 99, sizeof(state[h]));
            }
            int cur = state[h][step & 127] == 99 ? staff_key_alt(draw_key, step % 7) : state[h][step & 127];
            sg[i].ref = (int8_t)(i && sg[i - 1].tie && sg[i - 1].note == sg[i].note && sg[i - 1].hand == sg[i].hand ? alt : cur);
            state[h][step & 127] = (int8_t)alt;
        }
    }
    int runs = 0;
    for (int hv = 0; hv < 12; hv++) {                                /* which eighths and sixteenths hang together: those of one beat, of one voice */
        int hand = hv % 3 == 1 ? HAND_LEFT : hv % 3 == 2 ? HAND_PEDAL : HAND_RIGHT, voice = hv / 3;
        for (int i = 0; i < n;) {
            if (sg[i].hand != hand || sg[i].voice != voice || !beamable(&sg[i])) {
                i++;
                continue;
            }
            int win = beam_window(s, sg[i].tick), j = i, ticks = 1, last = sg[i].tick;
            for (j = i + 1; j < n; j++) {
                if (sg[j].hand != hand || sg[j].voice != voice)
                    continue;
                if (!beamable(&sg[j]) || beam_window(s, sg[j].tick) != win)
                    break;
                if (sg[j].tick != last)
                    ticks++, last = sg[j].tick;
            }
            if (ticks >= 2 && runs < 60000) {
                runs++;
                int sum = 0, cnt = 0;
                for (int k = i; k < j; k++)
                    if (sg[k].hand == hand && sg[k].voice == voice) {
                        sg[k].beam = (uint16_t)runs;
                        sum += seg_step(&sg[k]);
                        cnt++;
                    }
                bool up = two_voices(hand, sg[i].tick, score_bar(s)) ? !(voice & 1) : sum < (hand != HAND_RIGHT ? BASS_LOW + 4 : TREBLE_LOW + 4) * cnt;
                for (int k = i; k < j; k++)
                    if (sg[k].beam == runs)
                        sg[k].up = up;
            }
            i = j;
        }
    }
    for (int i = 0; i < n; i++)                                     /* the stem of what is not beamed: by the pitch, or by the voice where a hand has two */
        if (!sg[i].beam) {
            int bass = sg[i].hand != HAND_RIGHT;
            sg[i].up = two_voices(sg[i].hand, sg[i].tick, score_bar(s)) ? !(sg[i].voice & 1) : seg_step(&sg[i]) < (bass ? BASS_LOW : TREBLE_LOW) + 4;
        }
    for (int i = 0; i < n; i++) {                                   /* heads, and stems where nothing is beamed */
        int x = now + (int)(sg[i].tick * ppt) - scroll;
        if (x >= w->bw - 12)
            break;
        if (x < left)
            continue;
        if (sg[i].voice && !sg[i].beam) {                           /* a head of the second voice next to one of the first: pushed aside */
            int st = seg_step(&sg[i]);
            for (int k = i - 1; k <= i + 1; k += 2)
                if (k >= 0 && k < n && sg[k].tick == sg[i].tick && sg[k].hand == sg[i].hand && sg[k].voice < sg[i].voice && abs(seg_step(&sg[k]) - st) <= 1)
                    x += (int)(1.3 * p->s);
        }
        draw_cross = SCORE_IS_DRUMS(s->prog[sg[i].part % SCORE_PARTS]);
        draw_note_ex(p, x, sg[i].note, hand_idx(sg[i].hand), sg[i].dur / (double)SCORE_PPQ, seg_colour(&sg[i]), sg[i].flat, sg[i].beam != 0, sg[i].ref, sg[i].up ? 1 : -1);
        draw_cross = false;
    }
    for (int i = 0; i < n; i++) {                                   /* staccato dots and accents, on the side the stem is not */
        if (!(sg[i].art & (SCORE_STACCATO | SCORE_ACCENT)))
            continue;
        int st = seg_step(&sg[i]), bass = eff_staff(st, hand_idx(sg[i].hand)), x = now + (int)(sg[i].tick * ppt) - scroll;
        if (x < left || x >= w->bw - 12)
            continue;
        bool up = sg[i].up;
        int side = up ? 1 : -1, y = step_y(p, st, bass) + side * (int)(1.5 * p->s);
        uint32_t c = seg_colour(&sg[i]);
        if (sg[i].art & SCORE_STACCATO) {
            ellipse(p, x, y, 0.2 * p->s, 0.2 * p->s, c);
            y += side * (int)(1.0 * p->s);
        }
        if (sg[i].art & SCORE_ACCENT) {
            static const double ac[3][2] = { { -0.6, -0.35 }, { 0.55, 0.0 }, { -0.6, 0.35 } };
            stroke(p, x, y, ac, 3, 0.1, c);
        }
    }
    for (int i = 0; i < n; i++) {                                   /* a tremolo: three slashes across the stem (over the head of a note that has none) */
        if (!(sg[i].art & SCORE_TREM))
            continue;
        int st = seg_step(&sg[i]), bass = eff_staff(st, hand_idx(sg[i].hand)), x = now + (int)(sg[i].tick * ppt) - scroll;
        if (x < left || x >= w->bw - 12)
            continue;
        double quarters = sg[i].dur / (double)SCORE_PPQ, sl = p->s;
        int y = step_y(p, st, bass), len = (int)(3.4 * sl);
        bool stem = quarters > 0 && quarters < 3.4, up = sg[i].up;
        int sx = stem ? (up ? x + (int)(0.66 * sl) : x - (int)(0.66 * sl)) : x;             /* (the stem's x, as draw_note_ex has it, about) */
        int end = up ? y - len : y + len;
        static const double slash[2][2] = { { -0.6, -0.25 }, { 0.6, 0.25 } };
        for (int k = 0; k < 3; k++) {
            int ky = stem ? (up ? end + (int)((0.7 + 0.55 * k) * sl) : end - (int)((0.7 + 0.55 * k) * sl)) : y - (int)((2.2 + 0.45 * k) * sl);
            stroke(p, sx, ky, slash, 2, 0.16, seg_colour(&sg[i]));
        }
    }
    for (int i = 0; i < n; i++) {                                   /* a 3 over each triplet */
        if (!(sg[i].art & SCORE_TRIPLET))
            continue;
        int len = sg[i].dur * 2 / 3 > 0 ? sg[i].dur * 2 / 3 : 1, gid = sg[i].tick / (len * 3);
        int count = 0, x0 = 1 << 30, x1 = -1;
        bool first = true;
        for (int k = 0; k < n; k++)
            if ((sg[k].art & SCORE_TRIPLET) && sg[k].hand == sg[i].hand && sg[k].voice == sg[i].voice && sg[k].dur == sg[i].dur && sg[k].tick / (len * 3) == gid) {
                if (k < i)
                    first = false;
                int xx = now + (int)(sg[k].tick * ppt) - scroll;
                x0 = xx < x0 ? xx : x0;
                x1 = xx > x1 ? xx : x1;
                count++;
            }
        if (!first || count < 2)
            continue;
        int mid = (x0 + x1) / 2, base = staff_base(p, hand_idx(sg[i].hand));
        if (mid >= left && mid < w->bw - 12)
            wlwin_text_sized(w, mid - (int)(0.3 * p->s), base - (int)(5.9 * p->s), "3", p->s / 12.0, true, seg_colour(&sg[i]), 20);
    }
    for (int i = 0; i < n; i++) {                                   /* beams, each run once */
        if (!sg[i].beam)
            continue;
        bool first = true;
        for (int k = 0; k < i; k++)
            first = first && sg[k].beam != sg[i].beam;
        if (first)
            draw_run(p, sg, n, sg[i].beam, now, scroll, ppt, sg[i].up);
    }
    for (int i = 0; i < n; i++) {                                   /* ties */
        if (!sg[i].tie)
            continue;
        int st = seg_step(&sg[i]), bass = eff_staff(st, hand_idx(sg[i].hand));
        bool up = sg[i].up;
        int x0 = now + (int)(sg[i].tick * ppt) - scroll + (int)(0.5 * p->s), x1 = now + (int)((sg[i].tick + sg[i].dur) * ppt) - scroll - (int)(0.5 * p->s);
        if (x1 < left || x0 > w->bw - 12)
            continue;
        draw_tie(p, x0, x1, step_y(p, st, bass) + (up ? 1 : -1) * (int)(0.6 * p->s), up, seg_colour(&sg[i]));
    }
    {                                                               /* grace notes, fermatas, ornaments, slurs and hairpins */
        for (int i = 0; i < s->count; i++) {
            const struct score_note *nt = &s->n[i];
            if (!(nt->art & (SCORE_GRACE | SCORE_FERMATA | SCORE_TRILL | SCORE_MORDENT | SCORE_TURN | SCORE_IMORDENT | SCORE_ITURN | SCORE_TREM | SCORE_ARPEGGIO | SCORE_GLISS)))
                continue;
            int x = now + (int)(nt->tick * ppt) - scroll;
            if (x < left - 20 || x >= w->bw - 12)
                continue;
            int sharp, st = staff_step(nt->note, &sharp);
            st = nt->flat && sharp ? st + 1 : st;
            int bass = eff_staff(st, hand_idx(nt->hand));
            int y = step_y(p, st, bass), top = staff_base(p, bass) - (int)(4 * p->s);
            uint32_t col = song_colour(nt->part, bass);
            if (nt->art & SCORE_GRACE) {                                /* a small head, a stem and a slash */
                int gx = x - (int)(1.5 * p->s);
                ellipse(p, gx, y, 0.5 * p->s, 0.36 * p->s, col);
                fill(p, gx + (int)(0.45 * p->s), y - (int)(2.3 * p->s), 1, (int)(2.3 * p->s), col);
                static const double sl[2][2] = { { -0.2, 0.2 }, { 1.0, 2.1 } };
                stroke(p, gx + 0.45 * p->s, y - 1.7 * p->s, sl, 2, 0.1, col);
                continue;
            }
            int above = y - (int)(3.6 * p->s) < top - (int)(1.2 * p->s) ? y - (int)(3.6 * p->s) : top - (int)(1.2 * p->s);
            if (nt->art & SCORE_ARPEGGIO) {                             /* a wavy line left of the head (a chord has one long line: each of its notes one piece of it) */
                static const double wv[5][2] = { { 0.0, 1.0 }, { 0.3, 0.5 }, { 0.0, 0.0 }, { 0.3, -0.5 }, { 0.0, -1.0 } };
                double pts[5][2];
                for (int k = 0; k < 5; k++)
                    pts[k][0] = wv[k][0], pts[k][1] = wv[k][1];
                stroke(p, x - (int)(1.6 * p->s), y, pts, 5, 0.12, INK);
            }
            if (nt->art & SCORE_GLISS) {                                /* a line from this head to the next one */
                const struct score_note *gn = score_gliss_next(s, nt);
                if (gn) {
                    int gsharp, gst = staff_step(gn->note, &gsharp);
                    gst = gn->flat && gsharp ? gst + 1 : gst;
                    int gx = now + (int)(gn->tick * ppt) - scroll, gy = step_y(p, gst, eff_staff(gst, hand_idx(gn->hand)));
                    double ex = (gx - x) / p->s - 0.8, ey = (y - gy) / p->s;      /* (up is positive for stroke) */
                    if (ex > 0.5) {
                        double pts[2][2] = { { 0.8, 0 }, { ex, ey } };
                        stroke(p, x, y, pts, 2, 0.12, col);
                    }
                }
            }
            if (!(nt->art & (SCORE_GRACE | SCORE_FERMATA | SCORE_TRILL | SCORE_MORDENT | SCORE_TURN | SCORE_IMORDENT | SCORE_ITURN)))
                continue;
            if (nt->art & SCORE_FERMATA) {
                static const double arc[5][2] = { { -0.9, 0 }, { -0.6, 0.55 }, { 0, 0.85 }, { 0.6, 0.55 }, { 0.9, 0 } };
                stroke(p, x, above, arc, 5, 0.14, INK);
                ellipse(p, x, above - (int)(0.2 * p->s), 0.17 * p->s, 0.17 * p->s, INK);
            } else if (nt->art & SCORE_TRILL) {
                wlwin_text_sized(w, x - (int)(0.6 * p->s), above - (int)(0.9 * p->s), tr("tr"), p->s / 10.0, true, 0x5a3a9au, 40);
            } else if (nt->art & (SCORE_TURN | SCORE_ITURN)) {         /* a lying S (an inverted turn: with a stroke through it) */
                static const double sw[6][2] = { { -0.9, 0.1 }, { -0.5, 0.65 }, { -0.05, 0.45 }, { 0.05, 0.05 }, { 0.5, -0.1 }, { 0.9, 0.45 } };
                stroke(p, x, above, sw, 6, 0.14, INK);
                if (nt->art & SCORE_ITURN) {
                    static const double bar[2][2] = { { 0, -0.2 }, { 0, 1.0 } };
                    stroke(p, x, above, bar, 2, 0.12, INK);
                }
            } else {
                static const double zig[5][2] = { { -0.8, 0 }, { -0.4, 0.6 }, { 0, 0 }, { 0.4, 0.6 }, { 0.8, 0 } };
                stroke(p, x, above, zig, 5, 0.14, INK);
                if (nt->art & SCORE_IMORDENT) {                         /* (the inverted mordent has a stroke through it) */
                    static const double bar[2][2] = { { 0, -0.2 }, { 0, 0.8 } };
                    stroke(p, x, above, bar, 2, 0.12, INK);
                }
            }
        }
        for (int i = 0; i < s->nspan; i++) {
            const struct score_span *sp = &s->span[i];
            int bass = hand_idx(sp->hand);
            int x0 = now + (int)(sp->from * ppt) - scroll, x1 = now + (int)(sp->to * ppt) - scroll;
            if (x1 < left || x0 >= w->bw - 12)
                continue;
            if (sp->kind == SPAN_SLUR) {                                /* over the notes: above the stems that go up */
                int y = staff_base(p, bass) - (int)(5.2 * p->s);
                for (int j = 0; j < n; j++)
                    if (sg[j].hand == sp->hand && sg[j].tick >= sp->from && sg[j].tick <= sp->to) {
                        int hy = step_y(p, seg_step(&sg[j]), bass) - (int)((sg[j].up ? 3.6 : 1.0) * p->s);
                        y = hy < y ? hy : y;
                    }
                draw_tie(p, x0 + (int)(0.3 * p->s), x1 + (int)(0.3 * p->s), y, false, 0x2b323eu);
            } else {                                                    /* a hairpin under the staff */
                int y = staff_base(p, bass) + (int)(1.1 * p->s);
                double len = (x1 - x0) / p->s, h = 0.5;
                double a1[2][2] = { { 0, 0 }, { len, h } }, a2[2][2] = { { 0, 0 }, { len, -h } };
                double b1[2][2] = { { 0, h }, { len, 0 } }, b2[2][2] = { { 0, -h }, { len, 0 } };
                bool open = sp->kind == SPAN_CRESC;
                stroke(p, x0, y, open ? a1 : b1, 2, 0.12, 0x9a3030u);
                stroke(p, x0, y, open ? a2 : b2, 2, 0.12, 0x9a3030u);
            }
        }
    }
    for (int i = 0; i < s->ntext; i++) {                            /* chord names over the staff, the words of a song in the gap under the right hand */
        const struct score_text *t = &s->t[i];
        int x = now + (int)(t->tick * ppt) - scroll - (int)(0.4 * p->s);
        if (t->kind == SCORE_CHORD && t->tick == score_bar_start(s, t->tick))
            x += (int)(1.2 * p->s);
        if (x < left || x >= w->bw - 30)
            continue;
        int avail = 0;
        for (int j = i + 1; j < s->ntext; j++)
            if (s->t[j].kind == t->kind) {
                avail = now + (int)(s->t[j].tick * ppt) - scroll - (int)(0.4 * p->s) - x - 4;
                break;
            }
        draw_word(p, x, t->kind == SCORE_CHORD ? p->treble - (int)(6.2 * p->s) : p->treble + (int)(1.5 * p->s), t->s, t->kind == SCORE_CHORD ? 0x5a3a9au : 0x2b323eu, t->kind == SCORE_CHORD, avail);
    }
}

void staff_write_paint(struct wlwin *w, int top, int bottom, const struct score *s, int scroll, int32_t playing,
                       int32_t sel_from, int32_t sel_to, const struct score_note *ghost)
{
    struct page p = blank_page(w, top, bottom, g_pedal);
    int now = 24 + (int)(LEFT_EDGE * p.s), left = now - (int)p.s;
    double ppt = px_per_tick(&p);
    draw_key = s->key;
    draw_signature(&p, s->key);
    int meter_x = 24 + (int)((3.8 + 0.75 * (s->key < 0 ? -s->key : s->key)) * p.s);
    draw_s = s;
    {
        char num[8], den[8];
        snprintf(num, sizeof(num), "%d", score_meters[s->meter].num);
        snprintf(den, sizeof(den), "%d", score_meters[s->meter].den);
        for (int k = 0; k < (p.pedal ? 3 : 2); k++) {
            int base = staff_base(&p, k);
            wlwin_text_sized(w, meter_x, base - (int)(4.1 * p.s), num, p.s / 8.0, true, INK, 60);
            wlwin_text_sized(w, meter_x, base - (int)(2.1 * p.s), den, p.s / 8.0, true, INK, 60);
        }
    }
    int prev_meter = s->meter, prev_bpm = -1, prev_ramp = 0, last_x = -1000;
    int32_t piece_end = score_end(s) > 0 ? score_bar_next(s, score_end(s) - 1) : 0;
    for (int32_t t = 0, nr = 1;; t = score_bar_next(s, t), nr++) {
        int x = now + (int)(t * ppt) - scroll - (int)(1.2 * p.s);
        if (x >= w->bw - 12)
            break;
        int meter = score_meter_at(s, t), bpm = score_bpm_at(s, t), ramp = score_ramp_at(s, t);
        bool new_meter = meter != prev_meter, new_bpm = !ramp && bpm != prev_bpm, new_ramp = ramp && !prev_ramp;
        prev_meter = meter;
        if (!ramp)
            prev_bpm = bpm;
        prev_ramp = ramp;
        if (x < left && !(new_meter || new_bpm || new_ramp)) {
            continue;
        }
        if (x >= left) {
            fill(&p, x, p.treble - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
            fill(&p, x, p.bass - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
            if (p.pedal)
                fill(&p, x, p.pedal - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
            char at[12];
            snprintf(at, sizeof(at), "%d", (int)nr);
            wlwin_text_sized(w, x + 2, p.treble - (int)(6 * p.s), at, 0.75, false, RULE, 40);
            if (new_meter) {                                        /* a new time signature: in the room before the bar line */
                char num[8], den[8];
                snprintf(num, sizeof(num), "%d", score_meters[meter].num);
                snprintf(den, sizeof(den), "%d", score_meters[meter].den);
                for (int k = 0; k < (p.pedal ? 3 : 2); k++) {
                    int base = staff_base(&p, k);
                    wlwin_text_sized(w, x - (int)(1.1 * p.s), base - (int)(4.1 * p.s), num, p.s / 8.0, true, 0xa03a00u, 60);
                    wlwin_text_sized(w, x - (int)(1.1 * p.s), base - (int)(2.1 * p.s), den, p.s / 8.0, true, 0xa03a00u, 60);
                }
            }
            if (new_ramp)
                wlwin_text_sized(w, x + 2 + (int)(1.6 * p.s), p.treble - (int)(6 * p.s), ramp > 0 ? tr("accel.") : tr("rit."), 0.85, true, 0xa03a00u, 80);
            if (new_bpm) {
                char tp[16];
                snprintf(tp, sizeof(tp), "= %d", bpm);
                wlwin_text_sized(w, x + 2 + (int)(1.6 * p.s), p.treble - (int)(6 * p.s), tp, 0.85, true, 0xa03a00u, 80);
                last_x = x;
            }
        }
    }
    (void)last_x;
    for (int i = 0; i < s->npch && g_sound_names; i++) {            /* a part changes its sound: its name, in the part's colour, under the staves */
        int x = now + (int)(s->pch[i].tick * ppt) - scroll - (int)(1.2 * p.s);
        char t[32];
        snprintf(t, sizeof(t), "> %s", g_sound_names[i]);
        if (x > left - 80 && x < w->bw - 12)
            wlwin_text_sized(w, x + 3, lowest(&p) + (int)(1.6 * p.s), t, 0.85, true, song_colour(s->pch[i].part, false), 150);
    }
    for (int i = 0; i < s->nmark; i++) {                            /* repeat signs and endings */
        const struct score_mark *k = &s->mark[i];
        int x = now + (int)(k->tick * ppt) - scroll - (int)(1.2 * p.s);
        int y0 = p.treble - (int)(4 * p.s), h = (int)(4 * p.s), y1 = p.bass - (int)(4 * p.s), y2 = p.pedal - (int)(4 * p.s);
        if (k->kind >= MARK_SEGNO) {                                /* jumps: words under the staves, at the bar's start, or ending at its closing line */
            static const char *const word[] = { N_("Segno"), N_("Coda"), N_("Fine"), N_("D.C."), N_("D.S."), N_("To Coda") };
            const char *t = word[k->kind - MARK_SEGNO];
            int tw = (int)(strlen(t) * 7.2 * 0.95) + 6, y = lowest(&p) + (int)(0.7 * p.s);
            int tx = k->kind <= MARK_CODA ? x + 5 : x - tw;
            if (tx + tw >= left && tx < w->bw - 12)
                wlwin_text_sized(w, tx, y, t, 0.95, true, 0x9a3030u, tw + 8);
            continue;
        }
        if (k->kind == MARK_START || k->kind == MARK_END) {
            bool start = k->kind == MARK_START;
            int dir = start ? 1 : -1, tx = start ? x - 1 : x - 2;
            if (x < left - 40 || x >= w->bw - 12)
                continue;
            for (int st = 0; st < (p.pedal ? 3 : 2); st++) {
                int y = st == 2 ? y2 : st ? y1 : y0;
                fill(&p, tx, y, 3, h + 1, INK);
                fill(&p, start ? x + 4 : x - 6, y, 1, h + 1, INK);
                int dx = start ? x + 8 + (int)(0.3 * p.s) : x - 9 - (int)(0.3 * p.s);
                (void)dir;
                ellipse(&p, dx, y + (int)(1.5 * p.s), 0.3 * p.s, 0.3 * p.s, INK);
                ellipse(&p, dx, y + (int)(2.5 * p.s), 0.3 * p.s, 0.3 * p.s, INK);
            }
        } else {
            int32_t end = piece_end;
            for (int j = i + 1; j < s->nmark; j++)
                if (k->kind == MARK_VOLTA1 ? s->mark[j].kind == MARK_END : (s->mark[j].kind == MARK_START || s->mark[j].kind == MARK_VOLTA1)) {
                    end = s->mark[j].tick;
                    break;
                }
            int xe = now + (int)(end * ppt) - scroll - (int)(1.2 * p.s);
            int xs = x < left ? left : x, xt = xe > w->bw - 12 ? w->bw - 12 : xe, y = p.treble - (int)(5.4 * p.s);
            if (xt <= xs)
                continue;
            fill(&p, xs, y, xt - xs, 2, INK);
            if (x >= left)
                fill(&p, x, y, 2, (int)(1.0 * p.s), INK);
            wlwin_text_sized(w, x + 5, y + 3, k->kind == MARK_VOLTA1 ? "1." : "2.", 0.8, true, INK, 30);
        }
    }
    int cx = now + (int)(s->cursor * ppt) - scroll;
    if (playing >= 0)
        cx = now + (int)(playing * ppt) - scroll;
    if (cx >= left && cx < w->bw - 12)
    {
        int x = cx - (int)(0.8 * p.s), y = p.treble - (int)(6 * p.s);
        fill(&p, x, y, 2, lowest(&p) - p.treble + (int)(8 * p.s), playing >= 0 ? 0xd0661eu : 0x3d7fe0u);
        if (playing < 0 && y >= top)
            wlwin_round_fill(w, x - 5, y, 12, 12, 6, 0x3d7fe0u);           /* a knob to take it by, at both ends: the card may hide one */
        if (playing < 0) {
            int end = y + lowest(&p) - p.treble + (int)(8 * p.s);
            wlwin_round_fill(w, x - 5, (end > bottom ? bottom : end) - 12, 12, 12, 6, 0x3d7fe0u);
        }
    }
    draw_piece(&p, s, now, left, scroll, ppt);
    if (ghost) {
        int x = now + (int)(ghost->tick * ppt) - scroll;
        if (x >= left && x < w->bw - 12)
            draw_note(&p, x, ghost->note, hand_idx(ghost->hand), ghost->len / (double)SCORE_PPQ, 0x7a3fb0u, ghost->flat);
    }
    if (sel_to > sel_from) {
        int x0 = now + (int)(sel_from * ppt) - scroll - (int)(0.8 * p.s), x1 = now + (int)(sel_to * ppt) - scroll - (int)(0.8 * p.s);
        x0 = x0 < left ? left : x0;
        x1 = x1 > w->bw - 12 ? w->bw - 12 : x1;
        int y = p.treble - (int)(6 * p.s), h = lowest(&p) - p.treble + (int)(8 * p.s);
        y = y < top ? top : y;
        if (x1 > x0)
            wlwin_shade(w, x0, y, x1 - x0, y + h > bottom ? bottom - y : h, 0x3d7fe0u, 60);
    }
}
