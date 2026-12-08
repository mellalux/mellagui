/* cctvwho.c - see cctvwho.h. One loop: the camera's stream goes to ffmpeg, its pictures come back as PPM; the newest is looked at, older ones are let go. */
#include "cctvwho.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "cctvpeople.h"
#include "dvrip.h"

#define FEED_MAX (8u << 20)
#define PIC_MAX (1296u * 1296 * 3 + 64)

struct who {
    const char *ffmpeg;
    struct dv_demux demux;
    int codec;
    pid_t pid;                          /* ffmpeg, 0 = it waits for a key frame */
    int in, out;
    uint8_t *feed;
    size_t feed_len, feed_cap;
    uint8_t *pic, *last;                /* what is being read from ffmpeg; the newest whole picture */
    size_t pic_len;
    int w, h;                           /* of `last`, 0 = none */
    bool broken;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool decoder(struct who *q)
{
    int to[2], from[2];
    if (pipe2(to, O_CLOEXEC) < 0 || pipe2(from, O_CLOEXEC) < 0)
        return false;
    q->pid = fork();
    if (q->pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        dup2(to[0], 0);
        dup2(from[1], 1);
        /* (one thread: more of them hold pictures back) */
        execlp(q->ffmpeg, q->ffmpeg, "-hide_banner", "-loglevel", "quiet", "-threads", "1", "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0",
               "-f", q->codec == DV_CODEC_H265 ? "hevc" : "h264", "-i", "pipe:0", "-an", "-sn", "-vf", "scale='min(1296,iw)':-2", "-fps_mode", "passthrough",
               "-c:v", "ppm", "-f", "image2pipe", "-flush_packets", "1", "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(to[0]);
    close(from[1]);
    if (q->pid < 0) {
        close(to[1]);
        close(from[0]);
        q->pid = 0;
        return false;
    }
    q->in = to[1];
    q->out = from[0];
    fcntl(q->in, F_SETFL, O_NONBLOCK);
    fcntl(q->out, F_SETFL, O_NONBLOCK);
    return true;
}

static void on_video(void *ud, const struct dv_frame *v)
{
    struct who *q = ud;
    if ((v->kind != DV_VIDEO_KEY && v->kind != DV_VIDEO) || !v->len)
        return;
    if (!q->pid) {
        if (v->kind != DV_VIDEO_KEY)
            return;
        q->codec = v->codec;
        if (!decoder(q)) {
            q->broken = true;
            return;
        }
    }
    if (q->feed_len + v->len > q->feed_cap) {
        size_t cap = q->feed_cap ? q->feed_cap : 1u << 20;
        while (cap < q->feed_len + v->len && cap < FEED_MAX)
            cap *= 2;
        uint8_t *b = cap >= q->feed_len + v->len ? realloc(q->feed, cap) : NULL;
        if (!b) {
            q->broken = true;           /* hopelessly behind */
            return;
        }
        q->feed = b;
        q->feed_cap = cap;
    }
    memcpy(q->feed + q->feed_len, v->data, v->len);
    q->feed_len += v->len;
}

static void on_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct who *q = ud;
    if (msg == DV_MSG_STREAM && !dv_demux_feed(&q->demux, body, len, on_video, q))
        q->broken = true;
}

/* Takes the whole pictures out of what was read. */
static void pictures(struct who *q)
{
    for (;;) {
        int w, h, max, head = 0;
        char text[40];
        size_t n = q->pic_len < sizeof(text) - 1 ? q->pic_len : sizeof(text) - 1;
        memcpy(text, q->pic, n);
        text[n] = 0;
        if (sscanf(text, "P6 %d %d %d%n", &w, &h, &max, &head) != 3 || (size_t)head + 1 > q->pic_len) {
            if (q->pic_len >= sizeof(text))
                q->broken = true;
            return;
        }
        size_t size = (size_t)w * (size_t)h * 3;
        if (max != 255 || w < 1 || h < 1 || w > 1296 || h > 1296 || size + sizeof(text) > PIC_MAX) {
            q->broken = true;
            return;
        }
        size_t all = (size_t)head + 1 + size;
        if (q->pic_len < all)
            return;
        memcpy(q->last, q->pic + head + 1, size);
        q->w = w;
        q->h = h;
        q->pic_len -= all;
        memmove(q->pic, q->pic + all, q->pic_len);
    }
}

int cctv_who(const struct cctv_target *t, const char *people_dir, const char *ffmpeg)
{
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    char dir[1024], err[1300];
    struct faceid *f = ffmpeg ? faceid_open(faceid_dir(dir, sizeof(dir)), err, sizeof(err)) : NULL;
    struct cctv_people *p = f ? cctv_people_load(f, people_dir, ffmpeg) : NULL;
    struct who q = { .ffmpeg = ffmpeg, .pic = malloc(PIC_MAX), .last = malloc(PIC_MAX) };
    struct dv_session s;
    struct dv_packets packets = { 0 };
    static uint8_t buf[65536];
    dv_init(&s);
    int ret = 1;
    if (!p || !p->n || !q.pic || !q.last)
        goto out;
    const char *env = getenv("MELLAGUI_CCTV_WHO_MS");
    int64_t end = now_ms() + (env && atoi(env) > 0 ? atoi(env) : CCTV_WHO_MS);
    int r = dv_login(&s, t->host, t->port, t->user, t->password, -1, err, sizeof(err));
    if (r > 0)
        ret = CCTV_WHO_REFUSED;
    if (r != 0 || dv_start(&s, false, -1, err, sizeof(err)) != 0)
        goto out;
    fcntl(s.ctl, F_SETFL, O_NONBLOCK);
    fcntl(s.data, F_SETFL, O_NONBLOCK);
    int64_t alive = now_ms() + s.alive_s * 500;
    struct cctv_tally tally = { 0 };
    int named = -1, looked = 0, wide = 0, high = 0;
    int64_t began = now_ms(), first = 0;
    while (named < 0 && tally.faces < CCTV_WHO_FACES && !q.broken && now_ms() < end) {
        struct pollfd w[4] = { { .fd = s.data, .events = POLLIN }, { .fd = s.ctl, .events = POLLIN },
                               { .fd = q.pid && q.feed_len ? q.in : -1, .events = POLLOUT }, { .fd = q.pid ? q.out : -1, .events = POLLIN } };
        int k = poll(w, 4, q.w ? 20 : 200);
        if (k < 0 && errno != EINTR)
            break;
        if (w[0].revents) {
            ssize_t got = recv(s.data, buf, sizeof(buf), 0);
            if (got > 0) {
                if (!dv_packets_feed(&packets, buf, (size_t)got, on_packet, &q))
                    q.broken = true;
            } else if (!(got < 0 && (errno == EAGAIN || errno == EINTR))) {
                break;
            }
        }
        if (w[1].revents) {
            ssize_t got = recv(s.ctl, buf, sizeof(buf), 0);
            if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR))
                break;
        }
        if (w[2].revents) {
            ssize_t put = write(q.in, q.feed, q.feed_len);
            if (put > 0) {
                q.feed_len -= (size_t)put;
                memmove(q.feed, q.feed + put, q.feed_len);
            } else if (put < 0 && errno != EAGAIN && errno != EINTR) {
                break;
            }
        }
        if (w[3].revents) {
            ssize_t got = read(q.out, q.pic + q.pic_len, PIC_MAX - q.pic_len);
            if (got > 0) {
                q.pic_len += (size_t)got;
                pictures(&q);
                continue;               /* (all that is waiting first: only the newest is looked at) */
            }
            if (!(got < 0 && (errno == EAGAIN || errno == EINTR)))
                break;
        }
        if (q.w) {
            if (!looked++)
                first = now_ms() - began;
            wide = q.w;
            high = q.h;
            struct faceid_face face[4];
            int n = faceid_find(f, q.last, q.w, q.h, face, 4);
            for (int i = 0; i < n; i++) {
                float print[FACEID_PRINT];
                if (faceid_print(f, q.last, q.w, q.h, &face[i], print))
                    cctv_tally_add(&tally, p, print);
            }
            q.w = 0;
            named = cctv_tally_who(&tally, p);
        }
        if (now_ms() >= alive) {
            alive = now_ms() + s.alive_s * 500;
            if (dv_keepalive(&s) < 0)
                break;
        }
    }
    fprintf(stderr, "mellagui-cctv: %s: %d pictures of %dx%d (%s, the first after %.1f s) in %.1f s, %d faces", t->name, looked, wide, high,
            !q.pid ? "no key frame" : q.codec == DV_CODEC_H265 ? "H.265" : "H.264", first / 1000.0, (now_ms() - began) / 1000.0, tally.faces);
    for (int i = 0; i < p->n; i++)
        fprintf(stderr, ", %d %s", tally.votes[i], p->who[i].name);
    fprintf(stderr, "\n");
    printf("%s\n", named >= 0 ? p->who[named].name : tally.faces ? "?" : "-");
    fflush(stdout);
    ret = 0;
out:
    if (q.pid) {
        close(q.in);
        close(q.out);
        kill(q.pid, SIGKILL);
        waitpid(q.pid, NULL, 0);
    }
    dv_close(&s);
    dv_packets_free(&packets);
    dv_demux_free(&q.demux);
    free(q.feed);
    free(q.pic);
    free(q.last);
    free(p);
    faceid_close(f);
    return ret;
}
