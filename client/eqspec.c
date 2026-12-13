/* The level of the sound in the equalizer's ten bands (eqspec.h). */
#include "eqspec.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "audiocap.h"
#include "eq.h"

#define N 4096                          /* the FFT: 10.8 Hz a bin */
#define RATE 44100.0
#define DB_LO -70.0
#define DB_HI -10.0
#define REOPEN_S 10                     /* this long without any sound: the capture is opened again (the default output may be another one now) */

struct eqspec {
    struct audiocap *cap;
    char src[256];
    time_t heard;                       /* when sound last came, or the capture was opened */
    float ring[N];                      /* the last N samples (mono), newest at pos - 1 */
    int pos;
    long fed;
    double level[EQSPEC_BANDS], peak[EQSPEC_BANDS], total;
    double chan[2], chan_peak[2];       /* the left and right channel's level and peak hold */
    float cmax[2];                      /* the largest sample of each channel since the last update (0 .. 1) */
    float win[N];                       /* the Hann window */
    int lo[EQSPEC_BANDS], hi[EQSPEC_BANDS];     /* the bins of each band: lo .. hi - 1 */
};

static time_t seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}

static struct eqspec *make(void)
{
    struct eqspec *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    for (int i = 0; i < N; i++)
        s->win[i] = (float)(0.5 - 0.5 * cos(2 * M_PI * i / N));
    for (int b = 0; b < EQSPEC_BANDS; b++) {
        double f = eq_freq[b];
        s->lo[b] = (int)ceil(f / sqrt(2.0) * N / RATE);
        s->hi[b] = b == EQSPEC_BANDS - 1 ? N / 2 : (int)ceil(f * sqrt(2.0) * N / RATE);
        if (s->hi[b] <= s->lo[b])
            s->hi[b] = s->lo[b] + 1;
    }
    return s;
}

struct eqspec *eqspec_create(void) { return make(); }

struct eqspec *eqspec_start(void)
{
    const char *src = getenv("MELLAGUI_EQ_SOURCE");
    if (!src || !*src)
        src = "pulse:@DEFAULT_MONITOR@";
    if (!strcmp(src, "none") || !audiocap_available())
        return NULL;
    struct eqspec *s = make();
    if (!s)
        return NULL;
    char err[200];
    snprintf(s->src, sizeof(s->src), "%s", src);
    s->heard = seconds();
    audiocap_after_filters(true);                       /* what is heard: after the equalizer */
    s->cap = audiocap_start(s->src, NULL, err, sizeof(err));
    if (!s->cap) {
        free(s);
        return NULL;
    }
    return s;
}

void eqspec_free(struct eqspec *s)
{
    if (!s)
        return;
    if (s->cap)
        audiocap_stop(s->cap);
    free(s);
}

void eqspec_feed(struct eqspec *s, const int16_t *f, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        for (int c = 0; c < 2; c++) {
            float m = (float)abs(f[2 * i + c]) / 32768.0f;
            if (m > s->cmax[c])
                s->cmax[c] = m;
        }
        s->ring[s->pos] = (float)(f[2 * i] + f[2 * i + 1]) / (2.0f * 32768.0f);
        s->pos = (s->pos + 1) % N;
    }
    s->fed += (long)n;
}

/* in place, radix 2 */
static void fft(float *re, float *im)
{
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        double ang = -2 * M_PI / len;
        float wr = (float)cos(ang), wi = (float)sin(ang);
        for (int i = 0; i < N; i += len) {
            float cr = 1, ci = 0;
            for (int k = 0; k < len / 2; k++) {
                int a = i + k, b = i + k + len / 2;
                float xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
                float nr = cr * wr - ci * wi;
                ci = cr * wi + ci * wr;
                cr = nr;
            }
        }
    }
}

static double to_level(double amp)
{
    double db = 20.0 * log10(amp + 1e-9);
    double v = (db - DB_LO) / (DB_HI - DB_LO);
    return v < 0 ? 0 : v > 1 ? 1 : v;
}

bool eqspec_update(struct eqspec *s)
{
    if (s->cap) {
        int16_t buf[2 * 4096];
        size_t k;
        int guard = 0;
        while ((k = audiocap_read(s->cap, buf, 4096)) > 0 && guard++ < 8)
            eqspec_feed(s, buf, k);
    }
    if (s->src[0]) {
        time_t now = seconds();
        if (s->cmax[0] > 0 || s->cmax[1] > 0) {
            s->heard = now;
        } else if (now - s->heard >= REOPEN_S) {
            char err[200];
            if (s->cap)
                audiocap_stop(s->cap);
            s->cap = audiocap_start(s->src, NULL, err, sizeof(err));
            s->heard = now;
        }
    }
    static float re[N], im[N];
    double energy = 0;
    for (int i = 0; i < N; i++) {
        float v = s->ring[(s->pos + i) % N];
        re[i] = v * s->win[i];
        im[i] = 0;
        energy += (double)v * v;
    }
    fft(re, im);
    bool changed = false;
    for (int b = 0; b < EQSPEC_BANDS; b++) {
        double p = 0;
        for (int k = s->lo[b]; k < s->hi[b]; k++) {
            double a = 4.0 * sqrt((double)re[k] * re[k] + (double)im[k] * im[k]) / N;      /* the amplitude of a sine in that bin */
            p += a * a;
        }
        double now = to_level(sqrt(p));
        double old = s->level[b];
        double nl = now > old ? old + (now - old) * 0.6 : old + (now - old) * 0.12;
        s->level[b] = nl < 0.002 ? 0 : nl;
        double pk = s->peak[b] - 0.012;
        s->peak[b] = s->level[b] > pk ? s->level[b] : pk < 0 ? 0 : pk;
        if (fabs(s->level[b] - old) > 0.004)
            changed = true;
    }
    for (int c = 0; c < 2; c++) {                                       /* the two channels: the peak of what came since the last time, -60 dB .. 0 dB */
        double db = 20.0 * log10((double)s->cmax[c] + 1e-9), now = (db + 60.0) / 60.0, old = s->chan[c];
        now = now < 0 ? 0 : now > 1 ? 1 : now;
        s->cmax[c] = 0;
        double nl = now > old ? old + (now - old) * 0.7 : old + (now - old) * 0.15;
        s->chan[c] = nl < 0.002 ? 0 : nl;
        double pk = s->chan_peak[c] - 0.012;
        s->chan_peak[c] = s->chan[c] > pk ? s->chan[c] : pk < 0 ? 0 : pk;
        if (fabs(s->chan[c] - old) > 0.004)
            changed = true;
    }
    double tot = to_level(sqrt(energy / N) * 1.4);
    s->total = tot > s->total ? s->total + (tot - s->total) * 0.6 : s->total + (tot - s->total) * 0.12;
    if (s->total < 0.002)
        s->total = 0;
    return changed;
}

double eqspec_level(const struct eqspec *s, int b) { return b >= 0 && b < EQSPEC_BANDS ? s->level[b] : 0; }
double eqspec_peak(const struct eqspec *s, int b) { return b >= 0 && b < EQSPEC_BANDS ? s->peak[b] : 0; }
double eqspec_total(const struct eqspec *s) { return s->total; }
double eqspec_channel(const struct eqspec *s, int c) { return c >= 0 && c < 2 ? s->chan[c] : 0; }
double eqspec_channel_peak(const struct eqspec *s, int c) { return c >= 0 && c < 2 ? s->chan_peak[c] : 0; }

bool eqspec_alive(const struct eqspec *s)
{
    for (int b = 0; b < EQSPEC_BANDS; b++)
        if (s->level[b] > 0 || s->peak[b] > 0)
            return true;
    return s->total > 0 || s->chan[0] > 0 || s->chan[1] > 0 || s->chan_peak[0] > 0 || s->chan_peak[1] > 0;
}

uint32_t eqspec_hue_rgb(double h, double sat, double val)
{
    h = fmod(h, 360.0) / 60.0;
    int i = (int)h;
    double f = h - i, p = val * (1 - sat), q = val * (1 - sat * f), t = val * (1 - sat * (1 - f)), r, g, b;
    switch (i % 6) {
    case 0: r = val; g = t; b = p; break;
    case 1: r = q; g = val; b = p; break;
    case 2: r = p; g = val; b = t; break;
    case 3: r = p; g = q; b = val; break;
    case 4: r = t; g = p; b = val; break;
    default: r = val; g = p; b = q; break;
    }
    return (uint32_t)(r * 255) << 16 | (uint32_t)(g * 255) << 8 | (uint32_t)(b * 255);
}

double eqspec_band_hue(int band) { return band < 0 ? 210 : 175 + band * 19; }

/* ================================================================ self test ================================================================ */

static int bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "eqspec selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)

static void tone(struct eqspec *s, double hz, double amp, int frames)
{
    static int16_t buf[2 * 1024];
    static long t;
    while (frames > 0) {
        int n = frames > 1024 ? 1024 : frames;
        for (int i = 0; i < n; i++, t++)
            buf[2 * i] = buf[2 * i + 1] = (int16_t)(amp * 32767.0 * sin(2 * M_PI * hz * (double)t / RATE));
        eqspec_feed(s, buf, (size_t)n);
        frames -= n;
    }
}

int eqspec_selftest(void)
{
    struct eqspec *s = eqspec_create();
    CHECK(s && !eqspec_alive(s));
    for (int i = 0; i < 6; i++)
        eqspec_update(s);
    CHECK(!eqspec_alive(s));                                            /* (silence: nothing to show) */
    for (int b = 0; b < EQSPEC_BANDS; b++) {                            /* a tone in the middle of each band shows in that band, and hardly in the far ones */
        for (int i = 0; i < 30; i++) {
            tone(s, eq_freq[b], 0.3, 1500);
            eqspec_update(s);
        }
        int top = 0;
        for (int k = 1; k < EQSPEC_BANDS; k++)
            if (eqspec_level(s, k) > eqspec_level(s, top))
                top = k;
        CHECK(top == b);
        CHECK(eqspec_level(s, b) > 0.6);
        if (b >= 3)
            CHECK(eqspec_level(s, b - 3) < 0.35);
        if (b <= 6)
            CHECK(eqspec_level(s, b + 3) < 0.35);
        for (int i = 0; i < 40; i++)                                    /* (and it dies away) */
            eqspec_update(s), tone(s, 100, 0.0, 1500);
    }
    tone(s, 1000, 0.3, 8192);
    eqspec_update(s);
    CHECK(eqspec_alive(s) && eqspec_total(s) > 0.3 && eqspec_peak(s, 5) >= eqspec_level(s, 5));
    for (int i = 0; i < 200; i++) {
        tone(s, 100, 0.0, 1500);
        eqspec_update(s);
    }
    CHECK(!eqspec_alive(s));
    {                                                                   /* the two channels on their own: a sound in the left one only */
        static int16_t buf[2 * 1024];
        for (int k = 0; k < 20; k++) {
            for (int i = 0; i < 1024; i++) {
                buf[2 * i] = (int16_t)(0.5 * 32767.0 * sin(2 * M_PI * 440.0 * (double)(k * 1024 + i) / RATE));
                buf[2 * i + 1] = 0;
            }
            eqspec_feed(s, buf, 1024);
            eqspec_update(s);
        }
        CHECK(eqspec_channel(s, 0) > 0.8 && eqspec_channel(s, 1) == 0);       /* -6 dB: 0.9 */
        CHECK(eqspec_channel_peak(s, 0) >= eqspec_channel(s, 0) && eqspec_channel_peak(s, 1) == 0);
        for (int i = 0; i < 200; i++) {                                 /* (and it dies away) */
            tone(s, 100, 0.0, 1500);
            eqspec_update(s);
        }
        CHECK(eqspec_channel(s, 0) == 0 && !eqspec_alive(s));
    }
    eqspec_free(s);
    printf("eqspec selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
