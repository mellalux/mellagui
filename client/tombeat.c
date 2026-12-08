#include "tombeat.h"

#include <math.h>
#include <string.h>

#define RATE 44100.0f
#define SLICES_A_SECOND (RATE / (float)TOMBEAT_SLICE)
#define LAG_MIN 28                      /* 185 beats a minute */
#define LAG_MAX 75                      /* 69 */
#define FOUND_SURE 0.25f                /* how clear a beat must be to be taken for one (talk is seldom above this for long) */
#define KEEP_SURE 0.15f                 /* ... and to go on being one */
#define FOUND_RUNS 6                    /* 3 s */
#define LOST 8                          /* 4 s: a break or a fill does not stop him */

void tombeat_reset(struct tombeat *t)
{
    memset(t, 0, sizeof(*t));
}

/* The onset `back` slices ago (0 = the newest). */
static float onset_at(const struct tombeat *t, int back)
{
    return t->onset[(t->head - 1 - back + 2 * TOMBEAT_HISTORY) % TOMBEAT_HISTORY];
}

/* How the onsets repeat `lag` slices apart: their correlation, 0 .. 1 of what they correlate with themselves. */
static float repeats(const struct tombeat *t, int lag, float mean)
{
    float sum = 0.0f;
    for (int i = 0; i + lag < t->filled; i++)
        sum += (onset_at(t, i) - mean) * (onset_at(t, i + lag) - mean);
    return sum / (float)(t->filled - lag);
}

static void find_tempo(struct tombeat *t)
{
    if (t->filled < 3 * LAG_MAX) {
        t->period = t->sure = 0.0f;
        return;
    }
    float mean = 0.0f;
    for (int i = 0; i < t->filled; i++)
        mean += onset_at(t, i);
    mean /= (float)t->filled;
    float zero = repeats(t, 0, mean);
    if (zero < 1e-4f) {                                 /* nothing happens: a steady tone, silence */
        t->period = t->sure = 0.0f;
        return;
    }
    float c[LAG_MAX + 2], best = 0.0f;
    int lag = 0;
    for (int l = LAG_MIN - 1; l <= LAG_MAX + 1; l++)
        c[l] = repeats(t, l, mean);
    for (int l = LAG_MIN; l <= LAG_MAX; l++) {
        float bpm = 60.0f * SLICES_A_SECOND / (float)l, off = log2f(bpm / 118.0f);
        float v = c[l] * expf(-0.5f * off * off / 0.45f);       /* of a tempo and its half or double, the one a body would take */
        if (v > best) {
            best = v;
            lag = l;
        }
    }
    if (!lag) {
        t->period = t->sure = 0.0f;
        return;
    }
    float a = c[lag - 1], b = c[lag], d = c[lag + 1], bend = a - 2.0f * b + d;     /* between two slices: the top of a parabola */
    float shift = bend < -1e-9f ? 0.5f * (a - d) / bend : 0.0f;
    float period = (float)lag + (shift < -0.5f ? -0.5f : shift > 0.5f ? 0.5f : shift);
    if (t->period > 0.0f && fabsf(period - t->period) < 0.06f * t->period)
        period = t->period + 0.35f * (period - t->period);                      /* the same beat: settle on it */
    t->period = period;
    float sure = b / zero;
    t->sure = sure < 0.0f ? 0.0f : sure > 1.0f ? 1.0f : sure;
}

/* Steady or not: found when the tempo has been clear and the same FOUND_RUNS times on end, lost when it was not found again LOST times on end. */
static void judge(struct tombeat *t)
{
    bool same = t->period > 0.0f && t->held > 0.0f && fabsf(t->period - t->held) < 0.05f * t->held;
    if (t->steady) {
        if (same && t->sure > KEEP_SURE) {
            t->held = t->period;
            t->missed = 0;
        } else if (++t->missed >= LOST) {
            t->steady = false;
            t->held = 0.0f;
            t->run = t->missed = 0;
        }
        return;
    }
    bool clear = t->period > 0.0f && t->sure > FOUND_SURE;
    t->run = clear && same ? t->run + 1 : 0;
    t->held = clear ? t->period : 0.0f;
    t->steady = t->run >= FOUND_RUNS;
}

static void slice(struct tombeat *t)
{
    float low = t->sum_low / (float)TOMBEAT_SLICE, all = t->sum_all / (float)TOMBEAT_SLICE;
    t->level += (sqrtf(all) - t->level) * 0.05f;
    float l = log10f(low + 100.0f), a = log10f(all + 100.0f);
    float rise = fmaxf(l - t->last_low, 0.0f) + 0.4f * fmaxf(a - t->last_all, 0.0f);
    t->last_low = l;
    t->last_all = a;
    t->onset[t->head] = fminf(rise, 2.0f);
    t->head = (t->head + 1) % TOMBEAT_HISTORY;
    if (t->filled < TOMBEAT_HISTORY)
        t->filled++;
    if (++t->since >= 43) {                             /* twice a second */
        t->since = 0;
        find_tempo(t);
        judge(t);
    }
    t->sum_low = t->sum_all = 0.0f;
    t->gathered = 0;
}

void tombeat_feed(struct tombeat *t, const int16_t *pcm, size_t frames)
{
    const float k = 0.0282f;                            /* a low pass at ~200 Hz, twice */
    for (size_t i = 0; i < frames; i++) {
        float v = 0.5f * ((float)pcm[2 * i] + (float)pcm[2 * i + 1]);
        t->low1 += k * (v - t->low1);
        t->low2 += k * (t->low1 - t->low2);
        t->sum_low += t->low2 * t->low2;
        t->sum_all += v * v;
        if (++t->gathered == TOMBEAT_SLICE)
            slice(t);
    }
}

float tombeat_get(const struct tombeat *t, float *bpm, float *phase)
{
    *bpm = *phase = 0.0f;
    if (t->period <= 0.0f || t->sure < 0.08f)
        return 0.0f;
    /* where a comb of the period, the newest beats counting most, catches the most onsets: that many slices ago was a beat */
    int steps = (int)t->period;
    float best = -1.0f;
    int at = 0;
    for (int off = 0; off < steps; off++) {
        float sum = 0.0f, w = 1.0f;
        for (float back = (float)off; back < (float)t->filled - 1.0f; back += t->period, w *= 0.88f)
            sum += w * onset_at(t, (int)(back + 0.5f));
        if (sum > best) {
            best = sum;
            at = off;
        }
    }
    *bpm = 60.0f * SLICES_A_SECOND / t->period;
    float p = ((float)at + (float)t->gathered / (float)TOMBEAT_SLICE) / t->period;
    *phase = p - floorf(p);
    return t->sure;
}

bool tombeat_steady(const struct tombeat *t, float *bpm)
{
    *bpm = t->steady ? 60.0f * SLICES_A_SECOND / t->held : 0.0f;
    return t->steady;
}
