/* staffview.c - see staffview.h. */
#include "staffview.h"

#include <stdio.h>
#include <string.h>

#include "font.h"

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

struct page {
    struct wlwin *w;
    int top, bottom;
    double s;                           /* between two lines */
    int treble, bass;                   /* y of the two bottom lines */
};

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
    return (bass ? p->bass : p->treble) - (int)((step - (bass ? BASS_LOW : TREBLE_LOW)) * p->s / 2);
}

/* One note: its head at x, ledger lines, a sharp, stem, flags and dot after its length in quarters (0 = a head only). */
static void draw_note(const struct page *p, int x, int note, int bass, double quarters, uint32_t c, bool flat)
{
    int sharp, step = staff_step(note, &sharp), low = bass ? BASS_LOW : TREBLE_LOW;
    if (flat && sharp)
        step++;
    else
        flat = false;
    if (step > low + 18)                                    /* too far for ledger lines: the other staff */
        bass = 0, low = TREBLE_LOW;
    else if (step < low - 10)
        bass = 1, low = BASS_LOW;
    int y = step_y(p, step, bass);
    double s = p->s, rx = 0.66 * s, ry = 0.47 * s;
    for (int k = low - 2; k >= step; k -= 2)
        fill(p, x - (int)s, step_y(p, k, bass), (int)(2 * s), 1, RULE);
    for (int k = low + 10; k <= step; k += 2)
        fill(p, x - (int)s, step_y(p, k, bass), (int)(2 * s), 1, RULE);
    bool open = quarters >= 1.7, stem = quarters > 0 && quarters < 3.4;
    bool dot = (quarters >= 2.6 && quarters < 3.4) || (quarters >= 1.3 && quarters < 1.7) || (quarters >= 0.6 && quarters < 0.75);
    ellipse(p, x, y, rx, ry, c);
    if (open)
        ellipse(p, x, y, rx * 0.6, ry * 0.55, PAPER);
    if (flat) {
        static const double b[][2] = { { -0.25, 1.4 }, { -0.25, -0.5 }, { 0.3, 0.0 }, { 0.3, 0.45 }, { -0.25, 0.3 } };
        stroke(p, x - 1.45 * s, y, b, 5, 0.14, c);
    } else if (sharp) {
        static const double v1[2][2] = { { -0.22, -0.9 }, { -0.22, 0.8 } }, v2[2][2] = { { 0.22, -0.8 }, { 0.22, 0.9 } };
        static const double h1[2][2] = { { -0.45, 0.2 }, { 0.45, 0.45 } }, h2[2][2] = { { -0.45, -0.45 }, { 0.45, -0.2 } };
        double sx = x - 1.45 * s;
        stroke(p, sx, y, v1, 2, 0.1, c);
        stroke(p, sx, y, v2, 2, 0.1, c);
        stroke(p, sx, y, h1, 2, 0.18, c);
        stroke(p, sx, y, h2, 2, 0.18, c);
    }
    if (dot)
        ellipse(p, x + (int)(1.15 * s), step % 2 == low % 2 ? y - (int)(s / 2) : y, 0.18 * s, 0.18 * s, c);
    if (!stem)
        return;
    int up = step < low + 4, len = (int)(3.4 * s), th = s > 11 ? 2 : 1;
    int sx = up ? x + (int)rx - th + 1 : x - (int)rx, end = up ? y - len : y + len;
    fill(p, sx, up ? end : y, th, len, c);
    int flags = quarters < 0.36 ? 2 : quarters < 0.75 ? 1 : 0;
    for (int k = 0; k < flags; k++) {
        double d = up ? -1 : 1;
        const double flag[3][2] = { { 0, 0 }, { 0.75, d * 0.8 }, { 0.65, d * 1.7 } };
        stroke(p, sx, end + (up ? 1 : -1) * k * 0.8 * s, flag, 3, 0.18, c);
    }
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
}

/* the paper with both staves and their clefs */
static struct page blank_page(struct wlwin *w, int top, int bottom)
{
    struct page p = { w, top, bottom, 0, 0, 0 };
    p.s = (bottom - top) / 17.0;
    p.s = p.s > 17 ? 17 : p.s < 6 ? 6 : p.s;
    int mid = (top + bottom) / 2;
    p.treble = mid - (int)(2 * p.s);
    p.bass = mid + (int)(6 * p.s);
    fill(&p, 0, top, w->bw, bottom - top, PAPER);
    for (int k = 0; k < 5; k++) {
        fill(&p, 12, p.treble - (int)(k * p.s), w->bw - 24, 1, RULE);
        fill(&p, 12, p.bass - (int)(k * p.s), w->bw - 24, 1, RULE);
    }
    fill(&p, 12, p.treble - (int)(4 * p.s), 2, p.bass - p.treble + (int)(4 * p.s) + 1, INK);
    draw_clefs(&p, 24);
    return p;
}

int staff_paint(struct wlwin *w, int top, int bottom, const struct lesson *l, const uint8_t down[128])
{
    struct page p = blank_page(w, top, bottom);
    int now = 24 + (int)(9 * p.s);                          /* the line the notes are played at */
    const struct song *song = l->song;
    int count = 0;
    if (song && song->nbeats > 1) {
        char num[8];
        snprintf(num, sizeof(num), "%d", song->beats[0].per);
        const char *den = song->unit == 8 ? "8" : "4";
        double size = p.s / 8.0;
        for (int k = 0; k < 2; k++) {
            int base = k ? p.bass : p.treble;
            wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(4.1 * p.s), num, size, true, INK, 60);
            wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(2.1 * p.s), den, size, true, INK, 60);
        }
    }
    fill(&p, now, p.treble - (int)(6 * p.s), 2, p.bass - p.treble + (int)(8 * p.s), 0x3d7fe0u);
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
            }
        }
        int beat = 0;
        for (int i = 0; i < song->n; i++) {
            const struct song_note *n = &song->notes[i];
            int x = now + (int)((n->start - l->pos) * per_ms);
            if (x >= w->bw - 12)
                break;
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
            uint32_t c = l->state[i] == NOTE_HIT ? 0xc07c14u : l->state[i] == NOTE_MISSED ? 0xc23b3bu : n->hand == HAND_LEFT ? 0x1f8a4cu : 0x2a5fc0u;
            draw_note(&p, x, n->note, n->hand == HAND_LEFT, quarters, c, false);
            count++;
            if (due) {                                      /* its name, to learn the places by */
                char name[16];
                snprintf(name, sizeof(name), "%s", song_note_name(n->note));
                int y = n->hand == HAND_LEFT ? p.bass + (int)(0.9 * p.s) : p.treble - (int)(6 * p.s);     /* above and below, clear of notes */
                y = y < top + 1 ? top + 1 : y > bottom - 14 ? bottom - 14 : y;
                wlwin_text_sized(w, x + (int)(0.5 * p.s), y, name, 0.8, true, c, 40);
            }
        }
        if (l->loop_b >= 0) {
            int x = now + (int)((l->loop_b - l->pos) * per_ms);
            if (x > left && x < w->bw - 12)
                fill(&p, x, p.treble - (int)(5 * p.s), 2, p.bass - p.treble + (int)(6 * p.s), 0xd08a1eu);
        }
    }
    for (int n = 0; n < 128; n++)                           /* free play: the keys held, to the left of the line (in a lesson */
        if (!song && down[n] && n >= 24 && n < 108)         /* the program's own notes are held keys too) */
            draw_note(&p, now - (int)(1.2 * p.s), n, n < 60, 0, 0x7a3fb0u, false);
    return count;
}

/* ---- writing ---- */

#define LEFT_EDGE 9                     /* in line spaces from 24: where tick 0 is, after the clefs and the time signature */

static struct page write_page(struct wlwin *w, int top, int bottom)
{
    struct page p = { w, top, bottom, 0, 0, 0 };
    p.s = (bottom - top) / 17.0;
    p.s = p.s > 17 ? 17 : p.s < 6 ? 6 : p.s;
    int mid = (top + bottom) / 2;
    p.treble = mid - (int)(2 * p.s);
    p.bass = mid + (int)(6 * p.s);
    return p;
}

static double px_per_tick(const struct page *p) { return p->s * 7 / SCORE_PPQ; }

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
    *hand = y > (p.treble + p.bass - (int)(4 * p.s)) / 2 ? HAND_LEFT : HAND_RIGHT;
    int bass = *hand == HAND_LEFT;
    double d = ((bass ? p.bass : p.treble) - y) / (p.s / 2);
    int step = (bass ? BASS_LOW : TREBLE_LOW) + (int)(d + (d < 0 ? -0.5 : 0.5));
    static const int semis[7] = { 0, 2, 4, 5, 7, 9, 11 };
    if (step < 7)
        return false;
    *note = (step / 7 + 1) * 12 + semis[step % 7];
    return true;
}

void staff_write_paint(struct wlwin *w, int top, int bottom, const struct score *s, int scroll, int32_t playing,
                       int32_t sel_from, int32_t sel_to, const struct score_note *ghost)
{
    struct page p = blank_page(w, top, bottom);
    int now = 24 + (int)(LEFT_EDGE * p.s), left = now - (int)p.s;
    double ppt = px_per_tick(&p);
    char num[8], den[8];
    snprintf(num, sizeof(num), "%d", score_meters[s->meter].num);
    snprintf(den, sizeof(den), "%d", score_meters[s->meter].den);
    for (int k = 0; k < 2; k++) {
        int base = k ? p.bass : p.treble;
        wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(4.1 * p.s), num, p.s / 8.0, true, INK, 60);
        wlwin_text_sized(w, 24 + (int)(3.8 * p.s), base - (int)(2.1 * p.s), den, p.s / 8.0, true, INK, 60);
    }
    int bar = score_bar(s);
    for (int32_t t = 0, nr = 1;; t += bar, nr++) {
        int x = now + (int)(t * ppt) - scroll - (int)(1.2 * p.s);
        if (x >= w->bw - 12)
            break;
        if (x < left)
            continue;
        fill(&p, x, p.treble - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
        fill(&p, x, p.bass - (int)(4 * p.s), 1, (int)(4 * p.s), RULE);
        char at[12];
        snprintf(at, sizeof(at), "%d", (int)nr);
        wlwin_text_sized(w, x + 2, p.treble - (int)(6 * p.s), at, 0.75, false, RULE, 40);
    }
    int cx = now + (int)(s->cursor * ppt) - scroll;
    if (playing >= 0)
        cx = now + (int)(playing * ppt) - scroll;
    if (cx >= left && cx < w->bw - 12)
    {
        int x = cx - (int)(0.8 * p.s), y = p.treble - (int)(6 * p.s);
        fill(&p, x, y, 2, p.bass - p.treble + (int)(8 * p.s), playing >= 0 ? 0xd0661eu : 0x3d7fe0u);
        if (playing < 0 && y >= top)
            wlwin_round_fill(w, x - 5, y, 12, 12, 6, 0x3d7fe0u);           /* a knob to take it by, at both ends: the card may hide one */
        if (playing < 0) {
            int end = y + p.bass - p.treble + (int)(8 * p.s);
            wlwin_round_fill(w, x - 5, (end > bottom ? bottom : end) - 12, 12, 12, 6, 0x3d7fe0u);
        }
    }
    for (int i = 0; i < s->count; i++) {
        const struct score_note *n = &s->n[i];
        int x = now + (int)(n->tick * ppt) - scroll;
        if (x >= w->bw - 12)
            break;
        if (x < left)
            continue;
        draw_note(&p, x, n->note, n->hand == HAND_LEFT, n->len / (double)SCORE_PPQ, n->hand == HAND_LEFT ? 0x1f8a4cu : 0x2a5fc0u, n->flat);
    }
    if (ghost) {
        int x = now + (int)(ghost->tick * ppt) - scroll;
        if (x >= left && x < w->bw - 12)
            draw_note(&p, x, ghost->note, ghost->hand == HAND_LEFT, ghost->len / (double)SCORE_PPQ, 0x7a3fb0u, ghost->flat);
    }
    if (sel_to > sel_from) {
        int x0 = now + (int)(sel_from * ppt) - scroll - (int)(0.8 * p.s), x1 = now + (int)(sel_to * ppt) - scroll - (int)(0.8 * p.s);
        x0 = x0 < left ? left : x0;
        x1 = x1 > w->bw - 12 ? w->bw - 12 : x1;
        int y = p.treble - (int)(6 * p.s), h = p.bass - p.treble + (int)(8 * p.s);
        y = y < top ? top : y;
        if (x1 > x0)
            wlwin_shade(w, x0, y, x1 - x0, y + h > bottom ? bottom - y : h, 0x3d7fe0u, 60);
    }
}
