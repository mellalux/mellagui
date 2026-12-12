/*
 * mellagui-disco - a big disco ball on the screen (switched on and off in the equalizer's window: eq_disco_start / eq_disco_stop).
 *
 * The window (app id "mellagui.disco") is one of the compositor's pet windows (src/wm_pet.c: win_is_disco): it is painted over everything, hangs from the
 * top of the first screen under the panel in the middle, takes no pointer and is on every workspace. The ball is a sphere of small flat mirrors that turns
 * slowly; every mirror throws the light of two lamps back, and flashes in the colour of one of the ten bands of the equalizer (client/eqspec.c: what is
 * heard) as hard as that band is loud; where it flashes a lot a star shines. With no sound a few mirrors twinkle.
 *
 *   mellagui-disco              the ball (SIGTERM ends it; one at a time: a second one is closed by the compositor)
 *   mellagui-disco --selftest   the picture's checks
 *
 * $MELLAGUI_DISCO_DUMP: a file that gets one line `disco w= h= flashing= energy=` for every picture (tests). $MELLAGUI_EQ_SOURCE: see eqspec.h.
 * The pid is in $XDG_RUNTIME_DIR/mellagui-disco.pid while it runs.
 */
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "eq.h"
#include "eqspec.h"
#include "util.h"
#include "wlwin.h"

#define WIN_W 300
#define BALL_R 125
#define STRING_H 64
#define WIN_H (STRING_H + 2 * BALL_R + 8)
#define LAT_ROWS 14
#define LON_EQ 30                       /* the mirrors round the equator; fewer nearer the poles */

struct app {
    struct wlwin win;
    struct eqspec *spec;
    double angle;
    double t;                           /* seconds since the start */
    int64_t last_ms;
    int flashing;                       /* mirrors that flashed in the last picture */
    double energy;
    double speed;                       /* 0.5 / 1 / 2: the equalizer's `spin` */
    long long stamp;
    int64_t conf_ms;
};

static volatile sig_atomic_t g_end;

static void on_end(int sig)
{
    (void)sig;
    g_end = 1;
}

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

static double unit(uint32_t x) { return (hash32(x) & 0xffffff) / 16777216.0; }

/* the number of mirrors in a row of the sphere */
static int row_cols(int row)
{
    double lat = ((row + 0.5) / LAT_ROWS - 0.5) * M_PI;
    int n = (int)lround(LON_EQ * cos(lat));
    return n < 5 ? 5 : n;
}

static uint32_t premul(double r, double g, double b, double a)
{
    r = r < 0 ? 0 : r > 1 ? 1 : r;
    g = g < 0 ? 0 : g > 1 ? 1 : g;
    b = b < 0 ? 0 : b > 1 ? 1 : b;
    a = a < 0 ? 0 : a > 1 ? 1 : a;
    return (uint32_t)(a * 255 + 0.5) << 24 | (uint32_t)(r * a * 255 + 0.5) << 16 | (uint32_t)(g * a * 255 + 0.5) << 8 | (uint32_t)(b * a * 255 + 0.5);
}

/* adds light (premultiplied, additive) to a pixel */
static void add_px(uint32_t *px, int w, int h, int x, int y, double r, double g, double b, double a)
{
    if (x < 0 || y < 0 || x >= w || y >= h)
        return;
    uint32_t o = px[(size_t)y * (size_t)w + (size_t)x];
    double oa = (o >> 24) / 255.0, orr = ((o >> 16) & 255) / 255.0, og = ((o >> 8) & 255) / 255.0, ob = (o & 255) / 255.0;
    double na = oa + a * (1 - oa), nr = orr + r * a, ng = og + g * a, nb = ob + b * a;
    if (nr > na)
        na = nr;
    if (ng > na)
        na = ng;
    if (nb > na)
        na = nb;
    na = na > 1 ? 1 : na;
    px[(size_t)y * (size_t)w + (size_t)x] = (uint32_t)(na * 255 + 0.5) << 24 | (uint32_t)(fmin(nr, na) * 255 + 0.5) << 16 | (uint32_t)(fmin(ng, na) * 255 + 0.5) << 8 |
                                              (uint32_t)(fmin(nb, na) * 255 + 0.5);
}

static void rgb_of(uint32_t c, double *r, double *g, double *b)
{
    *r = ((c >> 16) & 255) / 255.0;
    *g = ((c >> 8) & 255) / 255.0;
    *b = (c & 255) / 255.0;
}

/* a star: two thin crossing rays and a bright heart */
static void star(uint32_t *px, int w, int h, int cx, int cy, int len, double r, double g, double b, double k)
{
    for (int i = -len; i <= len; i++) {
        double f = 1.0 - fabs((double)i) / (len + 1);
        f *= f * k;
        add_px(px, w, h, cx + i, cy, r, g, b, f);
        add_px(px, w, h, cx, cy + i, r, g, b, f);
        if (abs(i) <= len / 3) {
            double d = f * 0.6;
            add_px(px, w, h, cx + i, cy + i, r, g, b, d);
            add_px(px, w, h, cx + i, cy - i, r, g, b, d);
        }
    }
    add_px(px, w, h, cx, cy, 1, 1, 1, k);
}

/*
 * One picture of the ball into `px` (premultiplied ARGB, w x h), turned `angle` radians at `t` seconds; `level[b]` 0 .. 1 is the sound in band b (NULL: silence).
 * Returns how many mirrors flashed.
 */
static int render(uint32_t *px, int w, int h, double angle, double t, const double *level, double energy)
{
    memset(px, 0, (size_t)w * (size_t)h * 4);
    double R = (double)BALL_R * w / WIN_W, cx = w / 2.0, cy = (double)(STRING_H + BALL_R) * w / WIN_W;
    int sx = (int)lround(cx);
    for (int y = 0; y < (int)(cy - R) + 2 && y < h; y++) {                         /* the string */
        double a = 0.85;
        add_px(px, w, h, sx, y, 0.75, 0.78, 0.85, a);
        add_px(px, w, h, sx + 1, y, 0.45, 0.48, 0.55, a * 0.7);
    }
    double halo = 0.10 + 0.45 * energy;                                              /* a glow round the ball that breathes with the sound */
    double hr, hg, hb;
    rgb_of(eqspec_hue_rgb(260 + 80 * sin(t * 0.4), 0.5, 1.0), &hr, &hg, &hb);
    for (int y = (int)(cy - R * 1.28); y <= (int)(cy + R * 1.28); y++)
        for (int x = (int)(cx - R * 1.28); x <= (int)(cx + R * 1.28); x++) {
            double d = sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / R;
            if (d > 1.0 && d < 1.28) {
                double f = 1.0 - (d - 1.0) / 0.28;
                add_px(px, w, h, x, y, hr, hg, hb, halo * f * f * 0.5);
            }
        }
    double ca = cos(angle), sa = sin(angle);
    /* two lamps: a white one up on the left, a coloured one low on the right (unit vectors towards them) */
    const double l1[3] = { -0.45, 0.60, 0.66 }, l2[3] = { 0.62, -0.25, 0.74 };
    double l1n = sqrt(l1[0] * l1[0] + l1[1] * l1[1] + l1[2] * l1[2]), l2n = sqrt(l2[0] * l2[0] + l2[1] * l2[1] + l2[2] * l2[2]);
    long slot = (long)floor(t * 9.0);
    double slotf = t * 9.0 - (double)slot;
    int flashing = 0;
    struct bright { int x, y; double r, g, b, k; } stars[16];
    int nstars = 0;
    int y0 = (int)floor(cy - R) - 1, y1 = (int)ceil(cy + R) + 1;
    for (int y = y0 < 0 ? 0 : y0; y <= y1 && y < h; y++) {
        for (int x = (int)floor(cx - R) - 1 < 0 ? 0 : (int)floor(cx - R) - 1; x <= (int)ceil(cx + R) + 1 && x < w; x++) {
            double dx = (x + 0.5 - cx) / R, dy = -(y + 0.5 - cy) / R, r2 = dx * dx + dy * dy;
            if (r2 >= 1.0 + 3.0 / R)
                continue;
            double edge = r2 <= 1.0 ? 1.0 : fmax(0.0, 1.0 - (sqrt(r2) - 1.0) * R);       /* one pixel of soft rim */
            double nz = r2 >= 1.0 ? 0.0 : sqrt(1.0 - r2);
            double nx = dx, ny = dy;
            double bx = nx * ca - nz * sa, bz = nx * sa + nz * ca;                       /* the point in the ball's own frame */
            double lon = atan2(bx, bz), lat = asin(ny > 1 ? 1 : ny < -1 ? -1 : ny);
            double rowf = (lat / M_PI + 0.5) * LAT_ROWS;
            int row = (int)rowf;
            row = row < 0 ? 0 : row >= LAT_ROWS ? LAT_ROWS - 1 : row;
            int cols = row_cols(row);
            double colf = (lon / (2 * M_PI) + 0.5) * cols;
            int col = (int)colf % cols;
            double fu = rowf - (int)rowf, fv = colf - floor(colf);
            double gap = 0.07 + 0.05 * (1.0 - nz);                                        /* the grooves are wider near the rim, where it is seen slanted */
            if (fu < gap || fu > 1 - gap || fv < gap || fv > 1 - gap) {
                px[(size_t)y * (size_t)w + (size_t)x] = premul(0.07, 0.08, 0.11, edge);
                continue;
            }
            /* this mirror's own normal, turned back into the picture's frame */
            double flat = ((row + 0.5) / LAT_ROWS - 0.5) * M_PI, flon = ((col + 0.5) / cols - 0.5) * 2 * M_PI;
            double fy = sin(flat), fxz = cos(flat), fbx = fxz * sin(flon), fbz = fxz * cos(flon);
            double mx = fbx * ca + fbz * sa, mz = -fbx * sa + fbz * ca, my = fy;           /* (the inverse of the turn above) */
            double s1 = fmax(0.0, (mx * l1[0] + my * l1[1] + mz * l1[2]) / l1n), s2 = fmax(0.0, (mx * l2[0] + my * l2[1] + mz * l2[2]) / l2n);
            double lamp = pow(s1, 9.0) * 0.85 + pow(s2, 9.0) * 0.6;
            double shade = 0.10 + 0.22 * (0.5 + 0.5 * mz) + 0.14 * (0.5 + 0.5 * my);       /* the mirror's own tone: lighter towards the viewer and the top */
            uint32_t id = (uint32_t)(row * 97 + col);
            double r = 0.62 * shade + lamp * 0.8, g = 0.68 * shade + lamp * 0.8, b = 0.85 * shade + lamp * 0.9;
            int band = (int)(hash32(id * 7919u + 3u) % EQSPEC_BANDS);                         /* the band this mirror answers to */
            double lv = level ? level[band] : 0.0;
            double roll = unit(id * 2654435761u + (uint32_t)slot * 40503u);
            double fl = 0.0;
            if (roll < 0.04 + 0.95 * lv)                                                      /* flashes: the louder the band, the more mirrors */
                fl = (1.0 - slotf * 0.8) * (0.35 + 0.65 * lv);
            if (fl > 0.0) {
                double fr, fg, fb;
                rgb_of(eqspec_hue_rgb(eqspec_band_hue(band) * 1.6 + 25.0 * unit(id), 0.95, 1.0), &fr, &fg, &fb);
                double core = fl > 0.6 ? (fl - 0.6) * 0.9 : 0.0;                              /* a strong flash burns white in the middle */
                r += fr * fl * 1.3 + core;
                g += fg * fl * 1.3 + core;
                b += fb * fl * 1.3 + core;
                flashing++;
                if (fl > 0.5 && nz > 0.15 && nstars < 16 && (x * 31 + y * 17) % 37 == 0)
                    stars[nstars++] = (struct bright){ x, y, fmin(1, fr + 0.4), fmin(1, fg + 0.4), fmin(1, fb + 0.4), fmin(1.0, fl) };
            }
            px[(size_t)y * (size_t)w + (size_t)x] = premul(r, g, b, edge);
        }
    }
    for (int i = 0; i < nstars; i++)
        star(px, w, h, stars[i].x, stars[i].y, 9 + (int)(10 * stars[i].k), stars[i].r, stars[i].g, stars[i].b, 0.9 * stars[i].k);
    return flashing;
}

static void paint(struct wlwin *wn)
{
    struct app *a = wn->data;
    double level[EQSPEC_BANDS];
    if (a->spec)
        for (int b = 0; b < EQSPEC_BANDS; b++)
            level[b] = eqspec_level(a->spec, b);
    a->energy = a->spec ? eqspec_total(a->spec) : 0.0;
    a->flashing = render(wn->pixels, wn->pw, wn->ph, a->angle, a->t, a->spec ? level : NULL, a->energy);
    const char *dump = getenv("MELLAGUI_DISCO_DUMP");
    if (dump) {
        FILE *f = fopen(dump, "w");
        if (f) {
            fprintf(f, "disco w=%d h=%d flashing=%d energy=%.3f spec=%d\n", wn->bw, wn->bh, a->flashing, a->energy, a->spec != NULL);
            fclose(f);
        }
    }
}

static int selftest(void)
{
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "disco selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)
    static uint32_t a[WIN_W * WIN_H], b[WIN_W * WIN_H];
    double loud[EQSPEC_BANDS];
    for (int i = 0; i < EQSPEC_BANDS; i++)
        loud[i] = 1.0;
    int quiet = render(a, WIN_W, WIN_H, 0.0, 0.0, NULL, 0.0);
    int cxp = WIN_W / 2, cyp = STRING_H + BALL_R;
    CHECK((a[cyp * WIN_W + cxp] >> 24) == 255);                         /* the middle of the ball is solid */
    CHECK((a[(STRING_H / 2) * WIN_W + cxp] >> 24) > 100);               /* the string is there */
    CHECK((a[0] >> 24) == 0 && (a[(WIN_H - 1) * WIN_W + WIN_W - 1] >> 24) == 0);   /* the corners are clear */
    CHECK((a[cyp * WIN_W] >> 24) < 40);                                 /* the sides beside the ball: only the faint glow */
    int loud_n = render(b, WIN_W, WIN_H, 0.0, 0.0, loud, 1.0);
    CHECK(loud_n > quiet * 3 && loud_n > 200);                          /* a loud sound flashes many more mirrors */
    int diff = 0;
    for (int i = 0; i < WIN_W * WIN_H; i++)
        diff += a[i] != b[i];
    CHECK(diff > 5000);
    render(b, WIN_W, WIN_H, 0.4, 0.0, NULL, 0.0);                       /* turned: another picture */
    diff = 0;
    for (int i = 0; i < WIN_W * WIN_H; i++)
        diff += a[i] != b[i];
    CHECK(diff > 3000);
    for (int i = 0; i < WIN_W * WIN_H; i++) {                           /* premultiplied: no channel above the alpha */
        uint32_t p = b[i];
        CHECK((p >> 24) >= ((p >> 16) & 255) && (p >> 24) >= ((p >> 8) & 255) && (p >> 24) >= (p & 255));
        if (bad > 3)
            break;
    }
    printf("disco selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--selftest"))
        return selftest();
    if (argc > 1) {
        fprintf(stderr, "usage: mellagui-disco [--selftest]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    if (eq_disco_pid() > 0 && eq_disco_pid() != (int)getpid())          /* one ball is enough (the compositor would close a second one too) */
        return 0;
    wlwin_argb();
    static struct app a;
    static const struct wlwin_ops ops = { .paint = paint };
    if (wlwin_connect(&a.win, "mellagui-disco", &ops, &a) < 0)
        return 1;
    if (wlwin_open(&a.win, "Disco ball", "mellagui.disco", WIN_W, WIN_H, WIN_W, WIN_H) < 0)
        return 1;
    {                                                                /* only the ball takes the pointer (its right button: a menu in the compositor); a ring of strips */
        int rects[64][4], n = 0;
        for (int y = STRING_H; y < STRING_H + 2 * BALL_R && n < 64; y += 8) {
            double dy = (y + 4.0) - (STRING_H + BALL_R);
            double hw = sqrt(fmax(0.0, (double)BALL_R * BALL_R - dy * dy));
            rects[n][0] = (int)(WIN_W / 2.0 - hw);
            rects[n][1] = y;
            rects[n][2] = (int)(2 * hw);
            rects[n][3] = 8;
            n++;
        }
        wlwin_input_rects(&a.win, (const int (*)[4])rects, n);
    }
    struct sigaction sa = { .sa_handler = on_end };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    char pidp[512];
    snprintf(pidp, sizeof(pidp), "%s/mellagui-disco.pid", getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/tmp");
    FILE *pf = fopen(pidp, "w");
    if (pf) {
        fprintf(pf, "%d\n", (int)getpid());
        fclose(pf);
    }
    a.speed = 1.0;
    a.spec = eqspec_start();
    a.last_ms = now_ms();
    a.win.redraw = true;
    while (!g_end && wlwin_step(&a.win, 40)) {
        int64_t now = now_ms();
        double dt = (now - a.last_ms) / 1000.0;
        if (dt < 0.033)
            continue;
        a.last_ms = now;
        a.t += dt;
        double e = a.spec ? eqspec_total(a.spec) : 0.0;
        if (now - a.conf_ms >= 700) {                                       /* the speed: the menu on the ball sets it through the equalizer's file */
            a.conf_ms = now;
            long long st = eq_conf_stamp();
            if (st != a.stamp) {
                struct eq cfg;
                eq_load(&cfg);
                a.speed = cfg.spin == 0 ? 0.45 : cfg.spin == 2 ? 2.2 : 1.0;
                a.stamp = st;
            }
        }
        a.angle += dt * a.speed * (0.45 + 0.9 * e);                                   /* it turns faster when it is loud */
        if (a.spec)
            eqspec_update(a.spec);
        a.win.redraw = true;
    }
    FILE *own = fopen(pidp, "r");                                       /* (the file is ours to remove) */
    int stored = 0;
    if (own) {
        if (fscanf(own, "%d", &stored) != 1)
            stored = 0;
        fclose(own);
    }
    if (stored == (int)getpid())
        unlink(pidp);
    eqspec_free(a.spec);
    wlwin_destroy(&a.win);
    return 0;
}
