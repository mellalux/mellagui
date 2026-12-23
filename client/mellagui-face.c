/*
 * mellagui-face - is the person in front of the camera the one who taught it their face? For the screen lock (lock.c runs `--check`) and the settings
 * panel's User page (`--learn`). The networks are faceid.h's (the models in ~/.local/share/mellagui/models).
 *
 *   mellagui-face --learn PRINTS     look for some seconds, keep what describes the face (no pictures) in PRINTS (mode 0600); "ok N" or "error: why"
 *   mellagui-face --check PRINTS [DOTS START]
 *                                    "match" (status 0) when two looks in a row show that face, else "no match" (status 1). With DOTS ("x,y;x,y;..." in
 *                                    fractions of the screen) and START (CLOCK_MONOTONIC ms of the first one) the eye tracker (tobii.h) also has to
 *                                    see two eyes, a plausible distance apart, that follow the dot - a picture held up does not know where it goes.
 *   mellagui-face --follow DOTS START   only that last part: "follow" or "no follow" (the tests, and to try it)
 *
 * The camera: $MELLAGUI_FACE_CAMERA, else /dev/video0; a name outside /dev is a picture file (the tests), shown again and again. $MELLAGUI_FFMPEG.
 *
 * Without the dots a photograph of the person is that person too; with them it is not, but this is still a convenience and no vault door.
 */

#include <fcntl.h>
#include <pthread.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "faceid.h"
#include "tobii.h"

#define DOT_MS 900              /* each dot shows this long (lock.c has the same numbers) */
#define DOTS_MAX 6

#define CW 640
#define CH 480
#define PRINTS_MAX 12
#define MIN_FACE 90             /* points high: someone at the screen, not somebody at the back of the room */
#define MATCH 0.45f             /* stricter than the cameras' naming (0.40) */

static const char magic[4] = { 'M', 'F', 'P', '2' };   /* magic, float mm between the eyes (0 = not known), the prints; MFP1 had no distance */

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static pid_t cam_pid;

static int cam_open(void)
{
    const char *dev = getenv("MELLAGUI_FACE_CAMERA"), *ffmpeg = getenv("MELLAGUI_FFMPEG");
    if (!dev || !*dev)
        dev = "/dev/video0";
    int live = !strncmp(dev, "/dev/", 5), fd[2];
    if (pipe(fd) < 0)
        return -1;
    cam_pid = fork();
    if (cam_pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 2);
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        const char *a[24];
        int n = 0;
        a[n++] = ffmpeg && *ffmpeg ? ffmpeg : "ffmpeg";
        a[n++] = "-nostdin";
        a[n++] = "-loglevel", a[n++] = "quiet";
        if (live) {
            a[n++] = "-f", a[n++] = "v4l2";
        } else {
            a[n++] = "-re", a[n++] = "-stream_loop", a[n++] = "-1";
        }
        a[n++] = "-i", a[n++] = dev;
        a[n++] = "-vf", a[n++] = "fps=4,scale=640:480:force_original_aspect_ratio=decrease,pad=640:480";
        a[n++] = "-f", a[n++] = "rawvideo", a[n++] = "-pix_fmt", a[n++] = "rgb24";
        a[n++] = "-";
        a[n] = NULL;
        execvp(a[0], (char *const *)a);
        _exit(127);
    }
    close(fd[1]);
    if (cam_pid > 0)
        return fd[0];
    close(fd[0]);
    return -1;
}

static void cam_close(int fd)
{
    close(fd);
    if (cam_pid > 0) {
        kill(cam_pid, SIGKILL);
        waitpid(cam_pid, NULL, 0);
    }
}

static int read_full(int fd, uint8_t *p, size_t n)
{
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r <= 0)
            return 0;
        p += r;
        n -= (size_t)r;
    }
    return 1;
}

/* The one face of the next picture: 1 = got its print, 0 = none (or several, or too small), -1 = the camera or the networks failed. */
static int look(int cam, struct faceid *f, uint8_t *rgb, float print[FACEID_PRINT])
{
    if (!read_full(cam, rgb, CW * CH * 3))
        return -1;
    struct faceid_face face[4];
    int n = faceid_find(f, rgb, CW, CH, face, 4);
    if (n < 0)
        return -1;
    if (n < 1 || face[0].h < MIN_FACE || (n > 1 && face[1].h >= MIN_FACE))
        return 0;
    return faceid_print(f, rgb, CW, CH, &face[0], print) ? 1 : -1;
}

/* ---- the eyes follow the dot ----------------------------------------------------------------------------------------------------------------------- */

struct follow {
    int n;
    double dot[DOTS_MAX][2], start_ms, ipd_known;           /* ipd_known: mm between the eyes when the face was taught, 0 = not known */
    int have[DOTS_MAX], both;                               /* samples with a gaze per dot; samples with both eyes */
    double az[DOTS_MAX][100], el[DOTS_MAX][100], ipd_sum;
};

static int parse_dots(struct follow *f, const char *s, const char *start)
{
    for (f->n = 0; f->n < DOTS_MAX && *s; f->n++) {
        int used = 0;
        if (sscanf(s, "%lf,%lf;%n", &f->dot[f->n][0], &f->dot[f->n][1], &used) != 2 || !used)
            return 0;
        s += used;
    }
    f->start_ms = atof(start);
    return f->n >= 3 && f->start_ms > 0;
}

static int cmp_double(const void *a, const void *b);

/* Has the gaze come to dot i? Only for the lock screen to show it (the verdict is followed()'s, over all the dots): the eyes turned from the dot before the
 * way the dot went; for the first dot there is nothing to compare with, the gaze only has to rest. */
static int on_dot(const struct follow *f, int i)
{
    int n = f->have[i];
    if (n < 8)
        return 0;
    for (int axis = 0; axis < 2; axis++) {
        const double *now = axis ? f->el[i] : f->az[i];
        double last[8];
        memcpy(last, now + n - 8, sizeof(last));                    /* (the latest ones: the eyes may have arrived late) */
        qsort(last, 8, sizeof(double), cmp_double);
        if (last[6] - last[1] > 4)                                  /* not resting */
            return 0;
        if (!i || !f->have[i - 1])
            continue;
        double before[100];
        memcpy(before, axis ? f->el[i - 1] : f->az[i - 1], (size_t)f->have[i - 1] * sizeof(double));
        qsort(before, (size_t)f->have[i - 1], sizeof(double), cmp_double);
        double turned = last[4] - before[f->have[i - 1] / 2], went = f->dot[i][axis] - f->dot[i - 1][axis];
        if (axis)
            turned = -turned;                                       /* down the screen = the gaze goes down */
        if (fabs(went) < 0.2 ? fabs(turned) > 10 : turned * (went > 0 ? 1 : -1) < fabs(went) * (axis ? 8 : 25))
            return 0;
    }
    return 1;
}

/* Watches the eyes until the last dot has gone; says "on I" (a line of its own) when the gaze has come to dot I. */
static void *follow_watch(void *arg)
{
    struct follow *f = arg;
    double end = f->start_ms + f->n * DOT_MS;
    int told = -1;
    for (double t; (t = now_s() * 1000) < end && t > f->start_ms - 5000; usleep(11000)) {
        struct tobii_state s = tobii_get();
        double slot = (t - f->start_ms) / DOT_MS;
        if (s.status != TOBII_STREAMING || slot < 0)
            continue;
        const struct tobii_eye *l = &s.eye[0], *r = &s.eye[1];
        if (l->seen && r->seen) {
            double dx = l->x_mm - r->x_mm, dy = l->y_mm - r->y_mm, dz = l->dist_mm - r->dist_mm;
            f->ipd_sum += sqrt(dx * dx + dy * dy + dz * dz);
            f->both++;
        }
        int i = (int)slot, ng = l->gaze + r->gaze;
        if (slot - i < 0.45 || !ng || f->have[i] >= 100)        /* the start of a slot is the eyes still on their way */
            continue;
        f->az[i][f->have[i]] = ((l->gaze ? l->az : 0) + (r->gaze ? r->az : 0)) / ng;
        f->el[i][f->have[i]] = ((l->gaze ? l->el : 0) + (r->gaze ? r->el : 0)) / ng;
        f->have[i]++;
        if (told != i && on_dot(f, i)) {
            told = i;
            printf("on %d\n", i);
            fflush(stdout);
        }
    }
    return NULL;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* The line that best gives the gaze angle from the dot's place along one axis: how alike they are and how many degrees per whole screen. */
static void fit(const double *at, const double *angle, int n, double *corr, double *slope)
{
    double ma = 0, mg = 0, saa = 0, sag = 0, sgg = 0;
    for (int i = 0; i < n; i++)
        ma += at[i] / n, mg += angle[i] / n;
    for (int i = 0; i < n; i++) {
        saa += (at[i] - ma) * (at[i] - ma);
        sag += (at[i] - ma) * (angle[i] - mg);
        sgg += (angle[i] - mg) * (angle[i] - mg);
    }
    *slope = saa > 0 ? sag / saa : 0;
    *corr = saa > 0 && sgg > 0 ? sag / sqrt(saa * sgg) : 0;
}

/* No calibration is asked for: the gaze has to turn right and down as the dot does, by about as much as eyes at a screen do (a wide screen at 40 to
 * 90 cm), and all the dots have to lie near one line. Dots that all share a row (or column) say nothing along the other way. */
static int followed(struct follow *f)
{
    double x[DOTS_MAX], y[DOTS_MAX], az[DOTS_MAX], el[DOTS_MAX];
    int n = 0;
    for (int i = 0; i < f->n; i++) {
        if (f->have[i] < 8)
            continue;
        qsort(f->az[i], (size_t)f->have[i], sizeof(double), cmp_double);
        qsort(f->el[i], (size_t)f->have[i], sizeof(double), cmp_double);
        x[n] = f->dot[i][0];
        y[n] = f->dot[i][1];
        az[n] = f->az[i][f->have[i] / 2];
        el[n] = f->el[i][f->have[i] / 2];
        n++;
    }
    double ipd = f->both ? f->ipd_sum / f->both : 0;
    if (getenv("MELLAGUI_FACE_DEBUG"))
        for (int i = 0; i < n; i++)
            fprintf(stderr, "dot %.2f,%.2f gaze %.1f %.1f deg\n", x[i], y[i], az[i], el[i]);
    if (n < 3 || f->both < 20 || ipd < 45 || ipd > 80 || (f->ipd_known > 0 && fabs(ipd - f->ipd_known) > 6))
        return 0;
    int ok = 1, told = 0;
    for (int axis = 0; axis < 2; axis++) {
        const double *at = axis ? y : x, *angle = axis ? el : az;
        double lo = at[0], hi = at[0], corr, slope;
        for (int i = 1; i < n; i++)
            lo = at[i] < lo ? at[i] : lo, hi = at[i] > hi ? at[i] : hi;
        if (hi - lo < 0.2)
            continue;
        fit(at, angle, n, &corr, &slope);
        double want = axis ? -slope : slope;                    /* down the screen = the gaze goes down */
        if (getenv("MELLAGUI_FACE_DEBUG"))
            fprintf(stderr, "%s: corr %.2f, %.0f deg a screen, eyes %.0f mm apart\n", axis ? "down" : "across", axis ? -corr : corr, want, ipd);
        ok = ok && (axis ? -corr : corr) > (axis ? 0.7 : 0.9) && want > (axis ? 8 : 25) && want < (axis ? 90 : 150);
        told++;
    }
    return ok && told;
}

static int save(const char *path, float print[][FACEID_PRINT], int n, float ipd)
{
    char tmp[1100];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp))
        return 0;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return 0;
    size_t len = (size_t)n * sizeof(print[0]);
    int ok = write(fd, magic, 4) == 4 && write(fd, &ipd, 4) == 4 && write(fd, print, len) == (ssize_t)len;
    close(fd);
    if (!ok || rename(tmp, path) < 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static int load(const char *path, float print[][FACEID_PRINT], float *ipd)
{
    FILE *f = fopen(path, "rb");
    char m[4];
    int n = 0;
    if (!f)
        return 0;
    if (fread(m, 1, 4, f) == 4 && (!memcmp(m, "MFP1", 4) || (!memcmp(m, magic, 4) && fread(ipd, 4, 1, f) == 1)))
        while (n < PRINTS_MAX && fread(print[n], sizeof(print[0]), 1, f) == 1)
            n++;
    fclose(f);
    return n;
}

int main(int argc, char **argv)
{
    static struct follow fw;
    if (argc == 4 && !strcmp(argv[1], "--follow") && parse_dots(&fw, argv[2], argv[3])) {
        tobii_start();
        follow_watch(&fw);
        tobii_stop();
        int yes = followed(&fw);
        puts(yes ? "follow" : "no follow");
        return !yes;
    }
    int learn = argc == 3 && !strcmp(argv[1], "--learn");
    int dots = argc == 5 && !strcmp(argv[1], "--check") && parse_dots(&fw, argv[3], argv[4]);
    if (!learn && !dots && !(argc == 3 && !strcmp(argv[1], "--check"))) {
        fprintf(stderr, "usage: mellagui-face --learn PRINTS | --check PRINTS [DOTS START] | --follow DOTS START\n");
        return 2;
    }
    static float known[PRINTS_MAX][FACEID_PRINT];
    float ipd = 0;
    int nknown = learn ? 0 : load(argv[2], known, &ipd);
    if (!learn && !nknown) {
        puts("error: no face has been taught");
        return 2;
    }
    char dir[1024], err[200] = "";
    struct faceid *f = faceid_installed() ? faceid_open(faceid_dir(dir, sizeof(dir)), err, sizeof(err)) : NULL;
    if (!f) {
        puts("error: the face models are not installed");
        return 2;
    }
    /* the eyes are watched from the start: the dots do not wait for the camera */
    pthread_t watcher;
    int watching = 0;
    fw.ipd_known = ipd;
    if (dots) {
        tobii_start();
        watching = pthread_create(&watcher, NULL, follow_watch, &fw) == 0;
    } else if (learn) {
        tobii_start();                  /* how far apart the eyes are, if a tracker is there */
    }
    double ipd_sum = 0;
    int ipd_n = 0;
    int cam = cam_open();
    static uint8_t rgb[CW * CH * 3];
    int n = 0, row = 0, result = learn ? 2 : 1;
    double end = now_s() + (learn ? 12 : 6), last = 0;
    while (cam >= 0 && now_s() < end) {
        float p[FACEID_PRINT];
        int r = look(cam, f, rgb, p);
        if (r < 0)
            break;
        if (learn) {
            struct tobii_state s = tobii_get();
            if (s.eye[0].seen && s.eye[1].seen) {
                double dx = s.eye[0].x_mm - s.eye[1].x_mm, dy = s.eye[0].y_mm - s.eye[1].y_mm, dz = s.eye[0].dist_mm - s.eye[1].dist_mm;
                ipd_sum += sqrt(dx * dx + dy * dy + dz * dz);
                ipd_n++;
            }
            if (r && now_s() - last >= 0.7) {                   /* spread out: a head that moves a little teaches more */
                memcpy(known[n++], p, sizeof(p));
                last = now_s();
                if (n == PRINTS_MAX)
                    break;
            }
            continue;
        }
        float best = -1;
        for (int i = 0; r && i < nknown; i++) {
            float s = faceid_alike(p, known[i]);
            best = s > best ? s : best;
        }
        row = best >= MATCH ? row + 1 : 0;
        if (row >= 2) {
            result = 0;
            break;
        }
    }
    if (cam >= 0)
        cam_close(cam);
    if (watching) {
        pthread_join(watcher, NULL);
        if (result == 0 && !followed(&fw))
            result = 3;                             /* the face is right, the eyes are not */
    } else if (dots) {
        result = 1;
    }
    if (dots || learn)
        tobii_stop();
    faceid_close(f);
    if (learn) {
        if (n >= 4 && save(argv[2], known, n, ipd_n ? (float)(ipd_sum / ipd_n) : 0)) {
            printf("ok %d\n", n);
            return 0;
        }
        puts(n ? "error: the face was seen too seldom; look at the camera in good light" : "error: no face in view");
        return 1;
    }
    puts(result == 0 ? "match" : result == 3 ? "no follow" : "no match");
    return result;
}
