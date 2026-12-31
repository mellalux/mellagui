/* gazering - see gazering.h. */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "gazering.h"
#include "../src/lang.h"

#define TERMS GAZE_TERMS

static void set(struct gaze *g, const char *value) { g->send(g->data, "gaze", value); }

/* Where the two eyes' rays meet the tracker's plane (mm), the mean of the eyes that have a gaze. */
static bool look(const struct tobii_state *s, double *hx, double *hy)
{
    int n = 0;
    *hx = *hy = 0;
    for (int i = 0; i < 2 && s->status == TOBII_STREAMING; i++)
        if (s->eye[i].gaze)
            *hx += s->eye[i].hit_x_mm, *hy += s->eye[i].hit_y_mm, n++;
    if (n)
        *hx /= n, *hy /= n;
    return n > 0;
}

/* ---- the calibration: a curve from the tracker's mm to the screen ------------------------------------------------------------------------------------ */

static void terms(double hx, double hy, double t[TERMS])
{
    double x = hx / 500, y = (hy - 300) / 300;
    t[0] = 1, t[1] = x, t[2] = y, t[3] = x * y, t[4] = x * x, t[5] = y * y;
}

/* Least squares, the bent terms held back a little (nine points are few). */
static bool solve(int n, double f[][TERMS], const double *want, double k[TERMS])
{
    double a[TERMS][TERMS + 1] = { { 0 } };
    for (int i = 0; i < n; i++)
        for (int r = 0; r < TERMS; r++) {
            for (int q = 0; q < TERMS; q++)
                a[r][q] += f[i][r] * f[i][q];
            a[r][TERMS] += f[i][r] * want[i];
        }
    for (int r = 3; r < TERMS; r++)
        a[r][r] += 0.002;
    for (int c = 0; c < TERMS; c++) {
        int best = c;
        for (int r = c + 1; r < TERMS; r++)
            if (fabs(a[r][c]) > fabs(a[best][c]))
                best = r;
        if (fabs(a[best][c]) < 1e-9)
            return false;
        for (int q = c; q <= TERMS; q++) {
            double t = a[c][q];
            a[c][q] = a[best][q];
            a[best][q] = t;
        }
        for (int r = 0; r < TERMS; r++) {
            if (r == c)
                continue;
            double m = a[r][c] / a[c][c];
            for (int q = c; q <= TERMS; q++)
                a[r][q] -= m * a[c][q];
        }
    }
    for (int r = 0; r < TERMS; r++)
        k[r] = a[r][TERMS] / a[r][r];
    return true;
}

static double apply_fit(const double k[TERMS], const double t[TERMS])
{
    double v = 0;
    for (int i = 0; i < TERMS; i++)
        v += k[i] * t[i];
    return v;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static bool conf_path(char *out, size_t cap)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    char dir[PATH_MAX];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%s/mellagui", x);
    else if (h && *h)
        snprintf(dir, sizeof(dir), "%s/.config/mellagui", h);
    else
        return false;
    mkdir(dir, 0700);
    return snprintf(out, cap, "%s/gaze.conf", dir) < (int)cap;
}

static bool conf_load(double kx[TERMS], double ky[TERMS])
{
    char path[PATH_MAX];
    FILE *f = conf_path(path, sizeof(path)) ? fopen(path, "r") : NULL;
    if (!f)
        return false;
    int n = 0;
    for (int i = 0; i < TERMS; i++)
        n += fscanf(f, "%lf", &kx[i]) == 1;
    for (int i = 0; i < TERMS; i++)
        n += fscanf(f, "%lf", &ky[i]) == 1;
    fclose(f);
    return n == 2 * TERMS;
}

bool gaze_calibrated(void)
{
    double kx[TERMS], ky[TERMS];
    return conf_load(kx, ky);
}

static void conf_save(const double kx[TERMS], const double ky[TERMS])
{
    char path[PATH_MAX];
    FILE *f = conf_path(path, sizeof(path)) ? fopen(path, "w") : NULL;
    if (!f)
        return;
    for (int i = 0; i < TERMS; i++)
        fprintf(f, "%.9g ", kx[i]);
    for (int i = 0; i < TERMS; i++)
        fprintf(f, "%.9g ", ky[i]);
    fputc('\n', f);
    fclose(f);
}

void gaze_stop(struct gaze *g)
{
    if (g->stage == GAZE_OFF)
        return;
    g->stage = GAZE_OFF;
    set(g, "0");
}

void gaze_start(struct gaze *g, bool calibrate, double now)
{
    g->recal = calibrate;
    g->stage = GAZE_WAIT;
    g->since = now;
    g->seen = g->said = 0;
    set(g, "on");
}

static void run(struct gaze *g)
{
    g->stage = GAZE_ON;
    g->x = g->y = 0.5;
    g->seen = g->said = 0;
    set(g, "on");
}

static void calibrated(struct gaze *g)
{
    double kx[TERMS], ky[TERMS], err = 0;
    bool ok = g->n >= 7 && solve(g->n, g->f, g->wx, kx) && solve(g->n, g->f, g->wy, ky);
    for (int i = 0; ok && i < g->n; i++)
        err += hypot(apply_fit(kx, g->f[i]) - g->wx[i], apply_fit(ky, g->f[i]) - g->wy[i]) / g->n;
    if (ok)
        fprintf(stderr, "gaze: %d dots, mean error %.3f of the screen\n", g->n, err);
    if (ok && err < 0.1) {
        memcpy(g->kx, kx, sizeof(kx));
        memcpy(g->ky, ky, sizeof(ky));
        conf_save(kx, ky);
        run(g);
        return;
    }
    char why[160];                                          /* say which half failed: the tracker not finding the gaze, or a fit that is too far off */
    if (g->n < 7)
        snprintf(why, sizeof(why), tr("Gaze bubble\tCalibration: the gaze was found on only %d of %d dots."), g->n, GAZE_DOTS);
    else if (!ok)                                           /* (no curve at all: the same gaze for every dot) */
        snprintf(why, sizeof(why), tr("Gaze bubble\tCalibration: the eyes did not move from dot to dot, try again."));
    else
        snprintf(why, sizeof(why), tr("Gaze bubble\tCalibration was off by %.0f %% of the screen, try again."), err * 100);
    fprintf(stderr, "gaze: calibration failed, %d of %d dots, error %.3f\n", g->n, GAZE_DOTS, ok ? err : -1.0);
    g->send(g->data, "notify", why);
    if (conf_load(g->kx, g->ky))
        run(g);                                             /* (the earlier one stays) */
    else
        gaze_stop(g);
}

/* Have the eyes come to the dot shown and stayed? Only so that it can show it: the latest samples lie close together, and away from where they rested
 * at the dot before (mm in the tracker's plane; its noise is a couple of cm). */
static bool rests_on_dot(const struct gaze *g)
{
    if (g->dot < 0 || g->m < 8)
        return false;
    double x[8], y[8];
    memcpy(x, g->sx + g->m - 8, sizeof(x));
    memcpy(y, g->sy + g->m - 8, sizeof(y));
    qsort(x, 8, sizeof(double), cmp_double);
    qsort(y, 8, sizeof(double), cmp_double);
    if (x[6] - x[1] > 60 || y[6] - y[1] > 60)
        return false;
    if (!g->n)
        return true;
    double t[TERMS];                                        /* the dot before: its x and y terms are its mm, scaled (terms()) */
    memcpy(t, g->f[g->n - 1], sizeof(t));
    return hypot(x[4] - t[1] * 500, y[4] - (t[2] * 300 + 300)) > 80;
}

/* A dot stays until the eyes have rested on it this long; without that it goes on after DOT_LIMIT (the screen must not stay black). Seconds. */
#define DOT_HOLD 1.2
#define DOT_LIMIT 6.0

static void cal_dot(const struct gaze *g, double *x, double *y)
{
    int d = g->dot < 0 ? 0 : g->dot;
    *x = 0.08 + 0.42 * (d % 3);
    *y = 0.12 + 0.38 * (d / 3);
}

void gaze_tick(struct gaze *g, const struct tobii_state *s, double now)
{
    char v[64];
    double hx, hy;
    if (g->stage == GAZE_WAIT) {
        if (s->status == TOBII_STREAMING) {
            if (g->recal || !conf_load(g->kx, g->ky)) {
                g->stage = GAZE_CAL;
                g->dot = -1;
                g->on_at = 0;
                g->n = g->m = 0;
                g->since = now;
                g->send(g->data, "notify", tr("Gaze bubble\tLook at each dot until it moves."));
            } else {
                run(g);
            }
        } else if (now - g->since > 6) {
            g->send(g->data, "notify", tr("Gaze bubble\tThe eye tracker does not answer."));
            gaze_stop(g);
        } else if (now - g->said > 0.5) {
            set(g, "on");
            g->said = now;
        }
        return;
    }
    if (g->stage == GAZE_CAL) {
        double x, y;
        cal_dot(g, &x, &y);
        bool held = g->on_at && now - g->on_at >= DOT_HOLD;
        if (now - g->since >= (g->dot < 0 ? 2.5 : DOT_LIMIT) || (g->dot >= 0 && held)) {    /* the first dot is not measured: time to read and find it */
            int from = g->on_at ? g->from : 0, count = g->m - from;        /* (what was looked at since the eyes arrived) */
            if (g->dot >= 0)
                fprintf(stderr, "gaze: dot %d: %d looks, eyes seen in %d, gaze in %d\n", g->dot + 1, g->looks, g->eyes, g->m);
            if (g->dot >= 0 && count >= 10) {
                qsort(g->sx + from, (size_t)count, sizeof(double), cmp_double);
                qsort(g->sy + from, (size_t)count, sizeof(double), cmp_double);
                terms(g->sx[from + count / 2], g->sy[from + count / 2], g->f[g->n]);
                g->wx[g->n] = x, g->wy[g->n] = y, g->n++;
            }
            g->dot++;
            g->m = g->looks = g->eyes = 0;
            g->on_at = 0;
            g->since = now;
            if (g->dot >= GAZE_DOTS) {
                calibrated(g);
                return;
            }
            cal_dot(g, &x, &y);
        }
        if (g->dot >= 0 && now - g->since > 0.5) {
            g->looks++;
            g->eyes += s->status == TOBII_STREAMING && (s->eye[0].seen || s->eye[1].seen);
            if (look(s, &hx, &hy)) {
                if (g->m == GAZE_SAMPLES) {                 /* (a long wait: the older half goes) */
                    int drop = GAZE_SAMPLES / 2;
                    memmove(g->sx, g->sx + drop, (size_t)(g->m - drop) * sizeof(double));
                    memmove(g->sy, g->sy + drop, (size_t)(g->m - drop) * sizeof(double));
                    g->m -= drop;
                    g->from = g->from > drop ? g->from - drop : 0;
                }
                g->sx[g->m] = hx, g->sy[g->m] = hy, g->m++;
                g->seen = now;
            }
            if (now - g->seen > 0.4 || !rests_on_dot(g))    /* the eyes are gone or on the move: the hold starts over */
                g->on_at = 0;
            else if (!g->on_at) {
                g->on_at = now;
                g->from = g->m - 8;
            }
        }
        snprintf(v, sizeof(v), "target,%.3f,%.3f,%d", x, y, g->on_at ? (int)fmin((now - g->on_at) / DOT_HOLD * 100, 100) : 0);
        set(g, v);
        return;
    }
    if (g->stage != GAZE_ON)
        return;
    if (look(s, &hx, &hy)) {
        double t[TERMS];
        terms(hx, hy, t);
        double nx = fmin(fmax(apply_fit(g->kx, t), 0), 1), ny = fmin(fmax(apply_fit(g->ky, t), 0), 1);
        double a = now - g->seen > 0.5 || hypot(nx - g->x, ny - g->y) > 0.12 ? 1 : 0.18;      /* a jump of the eyes is followed at once, their tremble is not */
        g->x += a * (nx - g->x);
        g->y += a * (ny - g->y);
        g->seen = now;
    }
    if (now - g->seen < 0.6) {
        snprintf(v, sizeof(v), "ring,%.4f,%.4f", g->x, g->y);
        set(g, v);
    } else if (now - g->said > 0.5) {
        set(g, "on");
        g->said = now;
    }
}
