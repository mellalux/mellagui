#include "cctvpath.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PIX (CCTV_PATH_W * CCTV_PATH_H)
#define CELL 4
#define GW (CCTV_PATH_W / CELL)
#define GH (CCTV_PATH_H / CELL)
#define CELLS (GW * GH)

#define DIFFERENT 24                    /* grey levels from the scene, after the change of the light is taken off */
#define CELL_ON 6                       /* so many of a cell's 16 pixels */
#define SHAPE_CELLS 14                  /* a smaller shape is rain, a bird, noise */
#define SHAPE_HIGH 6
#define SHAPES 8
#define TRACKS 8
#define NEAR 0.22                       /* a shape this far from where one was (in picture heights) is another one */
#define SURE 3                          /* pictures in a row before it is believed */
#define OLD 8                           /* ... of a shape followed this long at least */
#define LOST 10                         /* a track not seen for this many pictures is forgotten */
#define BESIDE 0.08                     /* this far outside the path still counts */
/* places along the path: 0 = its exit end, 1 = its door end (beyond them less than 0 and more than 1) */
#define CAME_FROM 0.30                  /* who is first seen before this ... */
#define CAME_NEAR 0.30                  /* ... and this near the exit end's middle (in picture heights) can arrive */
#define WENT_FROM 0.50                  /* who has been seen after this can leave ... */
#define GONE 0.15                       /* ... and has, on getting this near the exit end */
#define SHRUNK 0.04                     /* a top that sank this much while the foot rose: the shape lost its legs, it did not walk away */
#define KEEP 3                          /* a pixel counts when it has differed in so many pictures in a row: snow and rain falling past the lamp
                                         * (long bright streaks across the whole picture) are somewhere else in the next one, a person is still there */
#define WARM 12                         /* pictures at the start (and after the light changed) that only make the scene, ... */
#define WARM_STEP 12                    /* ... each moving it at most so many grey levels: what passes by (snow, somebody) does not stay in it */
#define REPEAT 10                       /* a picture that differs from the one before by less than 1 / this of a grey level on average is the same
                                         * again (the cameras' own streams repeat pictures, exactly; a new one differs by 0.3 or more) */

struct shape {
    double cx, cy, fx, fy;              /* the middle, and the place it stands on; 0..1 of the picture */
    double top;
    int cells;
    bool cut;                           /* by the picture's side: what it stands on may be out of sight */
};

struct track {
    bool used, anchored, came, inside;  /* came: it was first seen at the exit; inside: it has been in the door's half */
    bool somebody;                      /* CCTV_SOMEBODY has been said of it */
    unsigned told;
    double cx, cy, fx, fy;
    int count, miss, age;
    int out;                            /* pictures in a row at the exit end */
    double from, foot, top;             /* how far along it was first, and how high its ends were when it was last on the door's side */
};

struct cctv_walk {
    double x[4], y[4];                  /* the path's corners: door, exit, exit, door; x stretched to the picture's shape (4 : 3) */
    double nx, ny, exit, length;        /* along it towards the door: x * nx + y * ny; ... the exit end, and from there to the door end */
    uint16_t scene[PIX];                /* grey * 256 */
    uint8_t fg[PIX];
    uint8_t held[PIX];                  /* pictures in a row the pixel has differed from the scene */
    uint8_t last[PIX];                  /* the picture before */
    struct track t[TRACKS];
    int warm;                           /* pictures still to make the scene of */
    bool begun, verbose;
};

bool cctv_path_parse(const char *text, int path[CCTV_PATH_N])
{
    char junk;
    int v[CCTV_PATH_N];
    if (sscanf(text, "%d,%d,%d,%d,%d,%d,%d,%d%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &junk) != CCTV_PATH_N)
        return false;
    for (int i = 0; i < CCTV_PATH_N; i++)
        if (v[i] < 0 || v[i] > 1000)
            return false;
    for (int s = 0; s < CCTV_PATH_N; s += 4)        /* each side is a line, not a dot; and the two ends are apart */
        if (abs(v[s + 2] - v[s]) + abs(v[s + 3] - v[s + 1]) < 80)
            return false;
    if (abs(v[0] + v[4] - v[2] - v[6]) + abs(v[1] + v[5] - v[3] - v[7]) < 160)
        return false;
    memcpy(path, v, sizeof(v));
    return true;
}

struct cctv_walk *cctv_walk_new(const int path[CCTV_PATH_N])
{
    struct cctv_walk *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    static const int at[4] = { 0, 2, 6, 4 };        /* door 1, exit 1, exit 2, door 2 */
    for (int i = 0; i < 4; i++) {
        c->x[i] = path[at[i]] / 1000.0 * 4 / 3;
        c->y[i] = path[at[i] + 1] / 1000.0;
    }
    /* the path's ends lie across it (in perspective too): "along" is at right angles to the two of them together */
    double ex = (c->x[3] - c->x[0]) + (c->x[2] - c->x[1]), ey = (c->y[3] - c->y[0]) + (c->y[2] - c->y[1]), len = hypot(ex, ey);
    double dx = (c->x[0] + c->x[3]) - (c->x[1] + c->x[2]), dy = (c->y[0] + c->y[3]) - (c->y[1] + c->y[2]);
    c->nx = len > 0.01 ? -ey / len : dx / hypot(dx, dy);
    c->ny = len > 0.01 ? ex / len : dy / hypot(dx, dy);
    if (c->nx * dx + c->ny * dy < 0) {              /* towards the door */
        c->nx = -c->nx;
        c->ny = -c->ny;
    }
    c->exit = ((c->x[1] + c->x[2]) * c->nx + (c->y[1] + c->y[2]) * c->ny) / 2;
    c->length = ((c->x[0] + c->x[3]) * c->nx + (c->y[0] + c->y[3]) * c->ny) / 2 - c->exit;
    if (c->length < 0.05)
        c->length = 0.05;
    return c;
}

void cctv_walk_free(struct cctv_walk *c) { free(c); }

/* Is the place on the path or next to it? */
static bool on_path(const struct cctv_walk *c, double px, double py)
{
    bool in = false;
    double near = 1e9;
    for (int i = 0, j = 3; i < 4; j = i++) {
        double dx = c->x[i] - c->x[j], dy = c->y[i] - c->y[j], l = dx * dx + dy * dy;
        double u = l > 0 ? ((px - c->x[j]) * dx + (py - c->y[j]) * dy) / l : 0;
        u = u < 0 ? 0 : u > 1 ? 1 : u;
        double d = hypot(px - c->x[j] - u * dx, py - c->y[j] - u * dy);
        near = d < near ? d : near;
        if ((c->y[i] > py) != (c->y[j] > py) && px < c->x[j] + (py - c->y[j]) / (c->y[i] - c->y[j]) * dx)
            in = !in;
    }
    return in || near <= BESIDE;
}

/* The shapes of what differs from the scene, the largest first; -1 when nearly everything does (the light or the camera changed). */
static int shapes(struct cctv_walk *c, const uint8_t *grey, bool again, struct shape *out)
{
    int hist[511] = { 0 };
    for (int i = 0; i < PIX; i++)
        hist[grey[i] - (c->scene[i] >> 8) + 255]++;
    int light = -255;                   /* the middle difference: the whole picture got lighter or darker by this */
    for (int sum = 0; light < 255; light++)
        if ((sum += hist[light + 255]) >= PIX / 2)
            break;
    static const int stack_max = CELLS;
    uint8_t cell[CELLS], wide[CELLS];
    int stack[CELLS], fg = 0;
    for (int i = 0; i < PIX; i++) {
        bool now = abs(grey[i] - (c->scene[i] >> 8) - light) > DIFFERENT;
        if (!again)
            c->held[i] = now ? (uint8_t)(c->held[i] < KEEP ? c->held[i] + 1 : KEEP) : 0;
        c->fg[i] = c->held[i] >= KEEP;
        fg += now;
    }
    if (fg > PIX / 2) {
        for (int i = 0; i < PIX; i++)
            c->scene[i] = (uint16_t)(grey[i] << 8);
        c->warm = WARM;
        return -1;
    }
    for (int i = 0; i < PIX; i++) {     /* the scene follows what is there: quickly where nothing happens, very slowly under a shape */
        int d = (grey[i] << 8) - c->scene[i];
        c->scene[i] = (uint16_t)(c->scene[i] + d / (c->fg[i] ? 1024 : 32));
    }
    for (int gy = 0; gy < GH; gy++)
        for (int gx = 0; gx < GW; gx++) {
            int on = 0;
            for (int y = 0; y < CELL; y++)
                for (int x = 0; x < CELL; x++)
                    on += c->fg[(gy * CELL + y) * CCTV_PATH_W + gx * CELL + x];
            cell[gy * GW + gx] = on >= CELL_ON;
        }
    for (int gy = 0; gy < GH; gy++)     /* grown by a cell, so that legs and body are one */
        for (int gx = 0; gx < GW; gx++) {
            int on = 0;
            for (int y = gy - 1; y <= gy + 1; y++)
                for (int x = gx - 1; x <= gx + 1; x++)
                    on |= x >= 0 && x < GW && y >= 0 && y < GH && cell[y * GW + x];
            wide[gy * GW + gx] = (uint8_t)on;
        }
    int n = 0;
    for (int start = 0; start < CELLS; start++) {
        if (!wide[start])
            continue;
        int top = 0, count = 0, x0 = GW, x1 = 0, y0 = GH, y1 = 0, members[CELLS];
        double sx = 0, sy = 0;
        stack[top++] = start;
        wide[start] = 0;
        while (top) {
            int at = stack[--top], x = at % GW, y = at / GW;
            if (cell[at]) {             /* measured by the cells that are really on */
                members[count++] = at;
                sx += x;
                sy += y;
                x0 = x < x0 ? x : x0;
                x1 = x > x1 ? x : x1;
                y0 = y < y0 ? y : y0;
                y1 = y > y1 ? y : y1;
            }
            const int next[4] = { x > 0 ? at - 1 : -1, x < GW - 1 ? at + 1 : -1, y > 0 ? at - GW : -1, y < GH - 1 ? at + GW : -1 };
            for (int k = 0; k < 4; k++)
                if (next[k] >= 0 && wide[next[k]] && top < stack_max) {
                    wide[next[k]] = 0;
                    stack[top++] = next[k];
                }
        }
        if (count < SHAPE_CELLS || y1 - y0 + 1 < SHAPE_HIGH)
            continue;
        double fx = 0;
        int feet = 0, low = y1 - (y1 - y0) / 6;
        for (int i = 0; i < count; i++)
            if (members[i] / GW >= low) {
                fx += members[i] % GW;
                feet++;
            }
        struct shape s = { .cx = (sx / count + 0.5) / GW, .cy = (sy / count + 0.5) / GH, .fx = (fx / feet + 0.5) / GW, .fy = (y1 + 1.0) / GH, .cells = count, .top = (double)y0 / GH,
                           .cut = x0 == 0 || x1 == GW - 1 };
        int at = n < SHAPES ? n : SHAPES - 1;
        if (n == SHAPES && out[at].cells >= s.cells)
            continue;
        while (at > 0 && out[at - 1].cells < s.cells) {
            out[at] = out[at - 1];
            at--;
        }
        out[at] = s;
        n += n < SHAPES;
    }
    return n;
}

unsigned cctv_walk_picture(struct cctv_walk *c, const uint8_t *grey)
{
    if (!c->begun) {
        for (int i = 0; i < PIX; i++)
            c->scene[i] = (uint16_t)(grey[i] << 8);
        memcpy(c->last, grey, PIX);
        c->begun = true;
        c->warm = WARM;
        return 0;
    }
    if (c->warm > 0) {                  /* towards each picture by a step: the scene becomes what is there most of the time */
        for (int i = 0; i < PIX; i++) {
            int d = (grey[i] << 8) - c->scene[i];
            d = d > WARM_STEP << 8 ? WARM_STEP << 8 : d < -(WARM_STEP << 8) ? -(WARM_STEP << 8) : d;
            c->scene[i] = (uint16_t)(c->scene[i] + d);
        }
        if (--c->warm == 0)
            memset(c->held, 0, sizeof(c->held));
        memcpy(c->last, grey, PIX);
        return 0;
    }
    long change = 0;                    /* the same picture again (a stream or a file may give one twice): it does not make a pixel held longer */
    for (int i = 0; i < PIX; i += 7)
        change += abs(grey[i] - c->last[i]);
    bool again = change * REPEAT < PIX / 7;
    memcpy(c->last, grey, PIX);
    struct shape s[SHAPES];
    int n = shapes(c, grey, again, s);
    if (n < 0) {
        memset(c->t, 0, sizeof(c->t));
        return 0;
    }
    bool seen[TRACKS] = { false };
    unsigned told = 0;
    for (int i = 0; i < n; i++) {
        int best = -1;
        double near = NEAR;
        for (int k = 0; k < TRACKS; k++) {
            double d = hypot((s[i].cx - c->t[k].cx) * 4 / 3, s[i].cy - c->t[k].cy);
            if (c->t[k].used && !seen[k] && d < near) {
                near = d;
                best = k;
            }
        }
        struct track *t;
        if (best >= 0) {
            t = &c->t[best];
            t->fx += 0.6 * (s[i].fx - t->fx);
            t->fy += 0.6 * (s[i].fy - t->fy);
        } else {
            for (best = 0; best < TRACKS && c->t[best].used; best++) {}
            if (best == TRACKS)
                continue;
            t = &c->t[best];
            *t = (struct track){ .used = true, .fx = s[i].fx, .fy = s[i].fy };
        }
        seen[best] = true;
        t->cx = s[i].cx;
        t->cy = s[i].cy;
        t->miss = 0;
        t->age++;
        double px = t->fx * 4 / 3, py = t->fy, along = px * c->nx + py * c->ny;
        if (c->verbose)
            printf("  track %d foot %.3f %.3f top %.3f along %+.3f cells %d%s%s\n", best, t->fx, t->fy, s[i].top, (along - c->exit) / c->length, s[i].cells,
                   s[i].cut ? " cut" : "", on_path(c, px, py) ? " path" : "");
        if (s[i].cut)
            continue;
        double place = (along - c->exit) / c->length;
        if (!t->anchored) {
            double mx = (c->x[1] + c->x[2]) / 2, my = (c->y[1] + c->y[2]) / 2;
            t->anchored = true;
            t->came = place < CAME_FROM && hypot(px - mx, py - my) < CAME_NEAR;
            t->from = along;
        }
        if (place > WENT_FROM) {
            t->inside = true;
            t->foot = t->fy;
            t->top = s[i].top;
        }
        bool path = on_path(c, px, py), shrunk = t->fy < t->foot - 0.02 && s[i].top > t->top + SHRUNK;
        t->count = t->came && along - t->from >= CCTV_MOVED && path ? t->count + 1 : 0;
        t->out = t->inside && place < GONE && !shrunk && path ? t->out + 1 : 0;
        unsigned now = 0;
        if (t->count >= SURE && t->age >= OLD)
            now |= 1u << CCTV_ARRIVING;
        if (t->out >= SURE && t->age >= OLD)
            now |= 1u << CCTV_LEAVING;
        told |= now & ~t->told;
        t->told |= now;
        if (!t->somebody && t->age >= SURE && s[i].cells >= CCTV_SOMEBODY_CELLS && fabs(along - t->from) >= CCTV_SOMEBODY_MOVED) {
            t->somebody = true;
            told |= CCTV_SOMEBODY;
        }
    }
    for (int k = 0; k < TRACKS; k++)
        if (c->t[k].used && !seen[k] && ++c->t[k].miss > LOST)
            c->t[k].used = false;
    return told;
}

/* ---- ffmpeg: coded video in, grey pictures out ------------------------------------------------------------------------------ */

static pid_t grey_start(const char *ffmpeg, const char *format, const char *file, int *in, int *out)
{
    int to[2] = { -1, -1 }, from[2];
    if (pipe2(from, O_CLOEXEC) < 0)
        return -1;
    if (!file && pipe2(to, O_CLOEXEC) < 0) {
        close(from[0]);
        close(from[1]);
        return -1;
    }
    char vf[80];
    snprintf(vf, sizeof(vf), "%sscale=%d:%d,format=gray", file ? "fps=12," : "", CCTV_PATH_W, CCTV_PATH_H);
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (!file)
            dup2(to[0], 0);
        dup2(from[1], 1);
        if (file)
            execl(ffmpeg, ffmpeg, "-nostdin", "-hide_banner", "-loglevel", "quiet", "-i", file, "-an", "-sn", "-vf", vf, "-f", "rawvideo", "-pix_fmt", "gray",
                  "pipe:1", (char *)NULL);
        else
            /* (one thread: more of them hold pictures back) */
            execl(ffmpeg, ffmpeg, "-hide_banner", "-loglevel", "quiet", "-threads", "1", "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0", "-f", format,
                  "-i", "pipe:0", "-an", "-sn", "-vf", vf, "-fps_mode", "passthrough", "-f", "rawvideo", "-pix_fmt", "gray", "-flush_packets", "1",
                  "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(from[1]);
    if (!file)
        close(to[0]);
    if (pid < 0) {
        close(from[0]);
        if (!file)
            close(to[1]);
        return -1;
    }
    *out = from[0];
    if (in) {
        *in = to[1];
        fcntl(to[1], F_SETFL, O_NONBLOCK);
        fcntl(from[0], F_SETFL, O_NONBLOCK);
    }
    return pid;
}

int cctv_path_test(const char *file, const int path[CCTV_PATH_N], const char *ffmpeg, bool verbose)
{
    int out = -1;
    pid_t pid = ffmpeg ? grey_start(ffmpeg, NULL, file, NULL, &out) : -1;
    if (pid < 0)
        return 1;
    uint8_t *all = NULL;
    size_t len = 0, cap = 0;
    for (;;) {
        if (len == cap) {
            uint8_t *b = cap < 4000u * PIX ? realloc(all, cap + 64u * PIX) : NULL;
            if (!b)
                break;
            all = b;
            cap += 64u * PIX;
        }
        ssize_t k = read(out, all + len, cap - len);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            break;
        len += (size_t)k;
    }
    close(out);
    waitpid(pid, NULL, 0);
    int n = (int)(len / PIX);
    struct cctv_walk *c = n ? cctv_walk_new(path) : NULL;
    if (!c) {
        free(all);
        return 1;
    }
    c->verbose = verbose;
    for (int i = 0; i < n; i++) {
        if (verbose)
            printf("%.2f\n", i / 12.0);
        unsigned x = cctv_walk_picture(c, all + (size_t)i * PIX);
        if ((x & CCTV_SOMEBODY) && verbose)
            printf("%.1f somebody\n", i / 12.0);
        if (x & 1u << CCTV_LEAVING)
            printf("%.1f leaving\n", i / 12.0);
        if (x & 1u << CCTV_ARRIVING)
            printf("%.1f arriving\n", i / 12.0);
    }
    cctv_walk_free(c);
    free(all);
    return 0;
}

/* ---- the follower ----------------------------------------------------------------------------------------------------------- */

#define FEED_MAX (8u << 20)             /* ffmpeg is this far behind: begin anew */

struct cctv_follow {
    pthread_t thread;
    pthread_mutex_t lock;
    int wake[2];
    char name[48], host[128], user[64], pass[96], ffmpeg[512];
    int port, path[CCTV_PATH_N];
    /* under the lock */
    bool quit;
    unsigned seen;
    /* the thread's own */
    struct dv_session s;
    struct dv_packets packets;
    struct dv_demux demux;
    int codec;
    int64_t picture_at;
    bool broken;
    pid_t pid;                          /* ffmpeg, 0 = it waits for a key frame */
    int in, out;
    uint8_t *feed;
    size_t feed_len, feed_cap, got;
    uint8_t grey[PIX];
    struct cctv_walk *walk;
    unsigned decoded;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void look_stop(struct cctv_follow *f)
{
    if (!f->pid)
        return;
    close(f->in);
    close(f->out);
    kill(f->pid, SIGKILL);
    waitpid(f->pid, NULL, 0);
    f->pid = 0;
    cctv_walk_free(f->walk);
    f->walk = NULL;
    free(f->feed);
    f->feed = NULL;
    f->feed_len = f->feed_cap = 0;
}

static void look_start(struct cctv_follow *f)
{
    f->walk = cctv_walk_new(f->path);
    if (f->walk)
        f->pid = grey_start(f->ffmpeg, f->codec == DV_CODEC_H265 ? "hevc" : "h264", NULL, &f->in, &f->out);
    if (f->pid <= 0) {
        f->pid = 0;
        cctv_walk_free(f->walk);
        f->walk = NULL;
    }
    f->got = 0;
}

static void feed(struct cctv_follow *f, const void *data, size_t len)
{
    if (f->feed_len + len > f->feed_cap) {
        size_t cap = f->feed_cap ? f->feed_cap : 1u << 18;
        while (cap < f->feed_len + len && cap < FEED_MAX)
            cap *= 2;
        uint8_t *b = cap >= f->feed_len + len ? realloc(f->feed, cap) : NULL;
        if (!b) {
            look_stop(f);
            return;
        }
        f->feed = b;
        f->feed_cap = cap;
    }
    memcpy(f->feed + f->feed_len, data, len);
    f->feed_len += len;
}

static void on_video(void *ud, const struct dv_frame *v)
{
    struct cctv_follow *f = ud;
    if ((v->kind != DV_VIDEO_KEY && v->kind != DV_VIDEO) || !v->len)
        return;
    f->picture_at = now_ms();
    if (v->kind == DV_VIDEO_KEY) {
        if (f->pid && v->codec != f->codec)
            look_stop(f);
        f->codec = v->codec;
        if (!f->pid)
            look_start(f);
    }
    if (f->pid)
        feed(f, v->data, v->len);
}

static void on_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct cctv_follow *f = ud;
    if (msg == DV_MSG_STREAM && !dv_demux_feed(&f->demux, body, len, on_video, f))
        f->broken = true;
}

static void picture(struct cctv_follow *f)
{
    unsigned x = cctv_walk_picture(f->walk, f->grey);
    f->decoded++;
    if (x) {
        pthread_mutex_lock(&f->lock);
        f->seen |= x;
        pthread_mutex_unlock(&f->lock);
    }
}

static void hang_up(struct cctv_follow *f)
{
    look_stop(f);
    dv_close(&f->s);
    f->packets.len = 0;
    dv_demux_free(&f->demux);
    memset(&f->demux, 0, sizeof(f->demux));
}

static void *follow_thread(void *ud)
{
    struct cctv_follow *f = ud;
    int64_t next_try = 0, next_alive = 0;
    int backoff = 0;
    bool refused = false;
    static const int CHUNK = 65536;
    uint8_t *buf = malloc((size_t)CHUNK);
    while (buf) {
        char b[64];
        while (read(f->wake[0], b, sizeof(b)) > 0) {}
        pthread_mutex_lock(&f->lock);
        bool quit = f->quit;
        pthread_mutex_unlock(&f->lock);
        if (quit)
            break;
        int64_t now = now_ms();
        if (f->s.ctl < 0 && !refused && now >= next_try) {
            char err[160] = "";
            int r = dv_login(&f->s, f->host, f->port, f->user, f->pass, -1, err, sizeof(err));
            if (r > 0) {
                refused = true;
                fprintf(stderr, "mellagui-cctv: %s: the path is not watched: %s\n", f->name, err);
            } else if (r == 0 && dv_start(&f->s, true, -1, err, sizeof(err)) == 0) {
                fcntl(f->s.ctl, F_SETFL, O_NONBLOCK);
                fcntl(f->s.data, F_SETFL, O_NONBLOCK);
                next_alive = now_ms() + f->s.alive_s * 500;
                f->picture_at = now_ms();
            } else {
                hang_up(f);
            }
            if (f->s.ctl < 0) {
                backoff = backoff ? (backoff * 2 > 60000 ? 60000 : backoff * 2) : 2000;
                next_try = now_ms() + backoff;
            }
            continue;
        }
        struct pollfd p[5] = { { .fd = f->wake[0], .events = POLLIN }, { .fd = f->s.data, .events = POLLIN }, { .fd = f->s.ctl, .events = POLLIN },
                               { .fd = f->pid && f->feed_len ? f->in : -1, .events = POLLOUT }, { .fd = f->pid ? f->out : -1, .events = POLLIN } };
        if (poll(p, 5, 500) < 0 && errno != EINTR)
            break;
        if (f->pid && (p[3].revents & (POLLOUT | POLLERR))) {
            ssize_t k = write(f->in, f->feed, f->feed_len);
            if (k > 0) {
                f->feed_len -= (size_t)k;
                memmove(f->feed, f->feed + k, f->feed_len);
            } else if (k < 0 && errno != EAGAIN && errno != EINTR) {
                look_stop(f);
            }
        }
        if (f->pid && (p[4].revents & (POLLIN | POLLHUP))) {
            ssize_t k = read(f->out, f->grey + f->got, PIX - f->got);
            if (k > 0) {
                f->got += (size_t)k;
                if (f->got == PIX) {
                    f->got = 0;
                    picture(f);
                }
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                look_stop(f);
            }
        }
        if (f->s.ctl < 0)
            continue;
        if (p[1].revents) {
            ssize_t k = recv(f->s.data, buf, (size_t)CHUNK, 0);
            if (k > 0) {
                if (!dv_packets_feed(&f->packets, buf, (size_t)k, on_packet, f))
                    f->broken = true;
                backoff = 0;
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                f->broken = true;
            }
        }
        if (p[2].revents) {             /* (the answers to the start and the keep alives) */
            ssize_t k = recv(f->s.ctl, buf, (size_t)CHUNK, 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR))
                f->broken = true;
        }
        now = now_ms();
        if (now >= next_alive) {
            next_alive = now + f->s.alive_s * 500;
            if (dv_keepalive(&f->s) < 0)
                f->broken = true;
        }
        if (f->broken || now - f->picture_at > 15000) {
            f->broken = false;
            hang_up(f);
            backoff = backoff ? (backoff * 2 > 60000 ? 60000 : backoff * 2) : 2000;
            next_try = now + backoff;
        }
    }
    free(buf);
    hang_up(f);
    dv_packets_free(&f->packets);
    return NULL;
}

struct cctv_follow *cctv_follow_start(const struct cctv_target *t, const int path[CCTV_PATH_N], const char *ffmpeg)
{
    struct cctv_follow *f = ffmpeg ? calloc(1, sizeof(*f)) : NULL;
    if (!f)
        return NULL;
    snprintf(f->name, sizeof(f->name), "%s", t->name);
    snprintf(f->host, sizeof(f->host), "%s", t->host);
    snprintf(f->user, sizeof(f->user), "%s", t->user);
    snprintf(f->pass, sizeof(f->pass), "%s", t->password);
    snprintf(f->ffmpeg, sizeof(f->ffmpeg), "%s", ffmpeg);
    f->port = t->port;
    memcpy(f->path, path, sizeof(f->path));
    dv_init(&f->s);
    if (pipe2(f->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(f);
        return NULL;
    }
    pthread_mutex_init(&f->lock, NULL);
    if (pthread_create(&f->thread, NULL, follow_thread, f) != 0) {
        close(f->wake[0]);
        close(f->wake[1]);
        free(f);
        return NULL;
    }
    return f;
}

static void poke(struct cctv_follow *f)
{
    if (write(f->wake[1], "x", 1) < 0) {}
}

unsigned cctv_follow_take(struct cctv_follow *f)
{
    pthread_mutex_lock(&f->lock);
    unsigned x = f->seen;
    f->seen = 0;
    pthread_mutex_unlock(&f->lock);
    return x;
}

void cctv_follow_free(struct cctv_follow *f)
{
    if (!f)
        return;
    pthread_mutex_lock(&f->lock);
    f->quit = true;
    pthread_mutex_unlock(&f->lock);
    poke(f);
    pthread_join(f->thread, NULL);
    close(f->wake[0]);
    close(f->wake[1]);
    pthread_mutex_destroy(&f->lock);
    free(f);
}
