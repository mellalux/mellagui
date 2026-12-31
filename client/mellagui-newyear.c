/*
 * mellagui-newyear - the last minute of the year on the screen: the seconds count down from 23:59:00, at midnight fireworks go up over the desktop, and
 * the desktop's Tom walks to a sofa and lies down under it.
 *
 *   mellagui-newyear          waits for 23:59 with no window, then shows itself; it ends by itself after the fireworks (the compositor starts it at every
 *                             login, src/main.c)
 *   mellagui-newyear --now    a rehearsal: midnight is 12 seconds away
 *
 * The window takes no pointer. It uses the app id of the equalizer's disco ball (src/wm_pet.c), so that a compositor that is already running paints it over
 * everything, under the panel, and nobody has to restart the session for one night. So it is not shown while the disco ball is on.
 */
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "../src/lang.h"
#include "protocol.h"
#include "theme.h"
#include "util.h"
#include "wlc.h"
#include "wlwin.h"

#define MAX_SPARKS 2600
#define SHOW_S 3600.0                   /* how long the fireworks go on */
#define FADE_S 6.0

struct spark {
    float x, y, vx, vy, age, life;
    uint32_t rgb;
    bool rocket;
};

struct app {
    struct wlwin win;
    uint32_t idle_mgr;
    int64_t midnight_ms;                /* on the monotonic clock */
    int year;                           /* the one that begins */
    double left, t, next_rocket;        /* seconds to midnight (negative: after it) */
    struct spark s[MAX_SPARKS];
};

static double frand(void) { return rand() / (RAND_MAX + 1.0); }

static void add_spark(struct app *a, struct spark n)
{
    for (int i = 0; i < MAX_SPARKS; i++)
        if (a->s[i].life <= 0) {
            a->s[i] = n;
            return;
        }
}

static const uint32_t COLOURS[] = { 0xff4d5a, 0xffb52e, 0xffe66b, 0x6dff8a, 0x4de1ff, 0x7b8bff, 0xd77bff, 0xff7bc8, 0xffffff };

static void burst(struct app *a, float x, float y)
{
    uint32_t c1 = COLOURS[rand() % 9], c2 = COLOURS[rand() % 9];
    int n = 130 + rand() % 90;
    double speed = a->win.bh * (0.16 + 0.12 * frand());
    bool ring = rand() % 4 == 0;
    for (int i = 0; i < n; i++) {
        double an = frand() * 2 * M_PI, v = speed * (ring ? 0.95 + 0.05 * frand() : sqrt(frand()));
        add_spark(a, (struct spark){ x, y, (float)(cos(an) * v), (float)(sin(an) * v), 0, (float)(1.3 + frand()), i % 3 ? c1 : c2, false });
    }
}

static void rocket(struct app *a)
{
    double h = a->win.bh, rise = h * (0.45 + 0.35 * frand()), g = h * 0.35;
    add_spark(a, (struct spark){ (float)(a->win.bw * (0.08 + 0.84 * frand())), (float)h, (float)((frand() - 0.5) * h * 0.06), (float)-sqrt(2 * g * rise), 0,
                                 (float)sqrt(2 * rise / g), 0xffd9a0, true });
}

static void step(struct app *a, double dt)
{
    double g = a->win.bh * 0.35;
    if (a->left <= 0 && -a->left < SHOW_S - FADE_S && a->t >= a->next_rocket) {
        rocket(a);
        if (-a->left < 8) {                                             /* the first seconds are the busiest */
            rocket(a);
            a->next_rocket = a->t + 0.25;
        } else
            a->next_rocket = a->t + 0.35 + 0.6 * frand();
    }
    for (int i = 0; i < MAX_SPARKS; i++) {
        struct spark *p = &a->s[i];
        if (p->life <= 0)
            continue;
        p->age += (float)dt;
        if (p->rocket) {
            p->vy += (float)(g * dt);
        } else {
            double drag = exp(-1.6 * dt);
            p->vx *= (float)drag;
            p->vy = (float)(p->vy * drag + g * 0.45 * dt);
        }
        p->x += p->vx * (float)dt;
        p->y += p->vy * (float)dt;
        if (p->age >= p->life) {
            p->life = 0;
            if (p->rocket)
                burst(a, p->x, p->y);
        }
    }
}

/* a premultiplied dot laid over what is there */
static void dot(struct wlwin *w, int cx, int cy, int r, uint32_t rgb, double alpha)
{
    for (int y = cy - r; y <= cy + r; y++)
        for (int x = cx - r; x <= cx + r; x++) {
            if (x < 0 || y < 0 || x >= w->pw || y >= w->ph || (x - cx) * (x - cx) + (y - cy) * (y - cy) > r * r + r / 2)
                continue;
            unsigned al = (unsigned)(LM_CLAMP(alpha, 0.0, 1.0) * 255);
            uint32_t src = al << 24 | ((rgb >> 16 & 255) * al / 255) << 16 | ((rgb >> 8 & 255) * al / 255) << 8 | (rgb & 255) * al / 255;
            uint32_t *d = &w->pixels[(size_t)y * (size_t)w->pw + (size_t)x], o = *d, out = 0;
            for (int sh = 24; sh >= 0; sh -= 8)
                out |= LM_MIN(255u, (src >> sh & 255) + (o >> sh & 255) * (255 - al) / 255) << sh;
            *d = out;
        }
}

static void text_mid(struct wlwin *w, int y, const char *s, double size, uint32_t rgb)
{
    wlwin_text_sized(w, (w->bw - wlwin_text_sized_w(w, s, size, true)) / 2, y, s, size, true, rgb, 0);
}

static void panel(struct wlwin *w, int y, int pw, int ph)
{
    wlwin_round_fill(w, (w->bw - pw) / 2, y, pw, ph, 28, 0x141a33);
}

/* The sofa at the bottom right. The desktop's own Tom goes under it: this window is painted over him (it counts as the disco ball), and while the sofa is on
 * the screen mellagui-tom reads where it is from $XDG_RUNTIME_DIR/mellagui-newyear.sofa ("pid x", x = its middle, pixels from the screen's left edge). */
#define SOFA_W 340
#define SOFA_GAP 80                     /* from the floor to the seat: he lies down in it */

static int sofa_left(const struct wlwin *w) { return w->bw - SOFA_W - 60; }

static void sofa_path(char *out, size_t cap)
{
    const char *run = getenv("XDG_RUNTIME_DIR");
    snprintf(out, cap, "%s/mellagui-newyear.sofa", run ? run : "/tmp");
}

static void sofa_tell(const struct wlwin *w)
{
    char path[512];
    sofa_path(path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "%d %d\n", (int)getpid(), sofa_left(w) + SOFA_W / 2);
        fclose(f);
    }
}

static void sofa(struct app *a)
{
    struct wlwin *w = &a->win;
    int x = sofa_left(w), base = w->bh - 4, seat = base - SOFA_GAP;
    wlwin_round_fill(w, x + 22, seat - 104, SOFA_W - 44, 90, 28, 0x8e3b4f);         /* the back */
    wlwin_round_fill(w, x + 46, seat - 40, SOFA_W - 92, 42, 16, 0xbd566d);          /* the seat */
    wlwin_round_fill(w, x, seat - 66, 56, 70, 22, 0xa8475e);                        /* the arms */
    wlwin_round_fill(w, x + SOFA_W - 56, seat - 66, 56, 70, 22, 0xa8475e);
    wlwin_fill(w, x + 18, seat + 4, 13, SOFA_GAP - 4, 0x4a2a1c);                    /* the legs */
    wlwin_fill(w, x + SOFA_W - 31, seat + 4, 13, SOFA_GAP - 4, 0x4a2a1c);
}

static void paint(struct wlwin *wn)
{
    struct app *a = wn->data;
    double fade = a->left <= 0 ? LM_CLAMP((SHOW_S + a->left) / FADE_S, 0.0, 1.0) : 1.0;
    for (int i = 0; i < MAX_SPARKS; i++) {
        const struct spark *p = &a->s[i];
        if (p->life <= 0)
            continue;
        double k = p->rocket ? 1.0 : 1.0 - p->age / p->life;
        for (int j = 0; j < 4; j++)                                              /* a tail against the way it flies */
            dot(wn, (int)(p->x - p->vx * 0.025f * j), (int)(p->y - p->vy * 0.025f * j), j ? 1 : 3, p->rgb, k * (1.0 - j * 0.22) * fade);
    }
    if (fade < 1.0)
        return;
    sofa(a);
    char buf[96];
    if (a->left > 0) {
        int sec = (int)ceil(a->left);
        snprintf(buf, sizeof(buf), "%d", sec);
        if (sec > 10) {
            panel(wn, 40, 260, 170);
            text_mid(wn, 64, buf, 8.0, 0xffffff);
        } else {                                                                 /* the last ten: in the middle, each one a flash */
            int y = wn->bh / 2 - 130;
            panel(wn, y, 340, 260);
            double f = a->left - floor(a->left);
            text_mid(wn, y + 70, buf, 8.0, f > 0.6 ? 0xffe66b : 0xffffff);
        }
    } else if (-a->left < 45) {
        int y = wn->bh / 5;
        panel(wn, y, 860, 250);
        text_mid(wn, y + 30, tr("Happy New Year!"), 5.0, 0xffe66b);
        snprintf(buf, sizeof(buf), "%d", a->year);
        text_mid(wn, y + 125, buf, 6.0, 0xffffff);
    }
}

static void on_global(struct wlwin *w, uint32_t name, const char *iface, uint32_t ver)
{
    (void)ver;
    struct app *a = w->data;
    if (!strcmp(iface, "zwp_idle_inhibit_manager_v1"))
        a->idle_mgr = wlc_bind(w->c, w->registry, name, &lm_zwp_idle_inhibit_manager_v1_interface, 1, NULL, NULL);
}

/* Takes the lock of the one instance that waits for midnight; false: another one has it. Held until the program ends. */
static bool only_one(void)
{
    char path[512];
    const char *run = getenv("XDG_RUNTIME_DIR");
    snprintf(path, sizeof(path), "%s/mellagui-newyear.lock", run ? run : "/tmp");
    int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    return fd < 0 || flock(fd, LOCK_EX | LOCK_NB) == 0;
}

int main(int argc, char **argv)
{
    bool now_mode = argc == 2 && !strcmp(argv[1], "--now");
    if (argc > 1 && !now_mode) {
        fprintf(stderr, "usage: mellagui-newyear [--now]\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    if (!now_mode && !only_one())                                                /* started at login and by hand: one waits */
        return 0;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    static struct app a;
    a.year = tm.tm_year + (now_mode && tm.tm_mon == 0 ? 1900 : 1901);       /* (a rehearsal in January: the year that has just begun) */
    struct tm next = { .tm_year = tm.tm_year + 1, .tm_mday = 1, .tm_isdst = -1 };
    time_t target = now_mode ? t + 12 : mktime(&next);
    wlwin_argb();
    static const struct wlwin_ops ops = { .paint = paint, .global = on_global };
    lm_theme_load_env();
    if (wlwin_connect(&a.win, "mellagui-newyear", &ops, &a) < 0)
        return 1;
    /* The wait, with no window: 30 s naps until the last minute and a half. By the wall clock, so a suspend does not put it off. The connection is held all
     * the while, so it ends with the session it was started in. */
    while (!now_mode && target - time(NULL) > 60) {
        time_t away = target - time(NULL);
        if (wlc_dispatch(a.win.c, away > 90 ? 30000 : 500) < 0 || wlc_dead(a.win.c))
            return 0;
    }
    lm_theme_load_env();                                                         /* (the theme and the language of tonight) */
    struct timespec real;
    clock_gettime(CLOCK_REALTIME, &real);
    a.midnight_ms = lm_mono_ms() + ((int64_t)target - real.tv_sec) * 1000 - real.tv_nsec / 1000000;
    srand((unsigned)(t ^ getpid()));

    wlc_roundtrip(a.win.c);                                                      /* the output's mode */
    int w = a.win.out_mode_w > 0 ? a.win.out_mode_w : 1280, h = a.win.out_mode_h > 0 ? a.win.out_mode_h : 720;
    if (a.win.nout > 0 && a.win.out_scale[0] > 1) {
        w /= a.win.out_scale[0];
        h /= a.win.out_scale[0];
    }
    h -= 32;                                                                     /* (it hangs under the panel) */
    if (wlwin_open(&a.win, N_("New Year"), "mellagui.disco", w, h, w, h) < 0)
        return 1;
    wlwin_input_rects(&a.win, NULL, 0);                                          /* everything under it stays usable */
    if (a.idle_mgr) {                                                            /* no screensaver in the middle of it */
        uint32_t inh = wlc_alloc(a.win.c, &lm_zwp_idle_inhibitor_v1_interface, NULL, NULL);
        WLC_SEND(a.win.c, a.idle_mgr, LM_ZWP_IDLE_INHIBIT_MANAGER_V1_REQ_CREATE_INHIBITOR, { .n = inh }, { .o = a.win.surface });
    }
    bool told = false;
    int64_t last = lm_mono_ms();
    a.win.redraw = true;
    while (wlwin_step(&a.win, 30)) {
        int64_t now = lm_mono_ms();
        double dt = (now - last) / 1000.0;
        if (dt < 0.033)
            continue;
        last = now;
        if (!told && a.win.configured && a.win.bw > 0) {                           /* (the width is known only now) */
            sofa_tell(&a.win);
            told = true;
        }
        a.t += dt;
        a.left = (a.midnight_ms - now) / 1000.0;
        if (-a.left >= SHOW_S)
            break;
        step(&a, LM_MIN(dt, 0.1));
        a.win.redraw = true;
    }
    char path[512];
    sofa_path(path, sizeof(path));
    unlink(path);
    wlwin_destroy(&a.win);
    return 0;
}
