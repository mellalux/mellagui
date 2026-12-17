/* A camera's picture on a TV: see cctvcast.h. */
#include "cctvcast.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "dvrip.h"
#include "util.h"

#define SILENT_MS 15000                 /* no picture from the camera for this long: it is gone */
#define AHEAD 2                         /* the TV is told the address when segment s2.ts is there, six seconds: with less it runs dry at the start */
#define WAIT_SOUND_MS 1000              /* a stream that has had no sound in this time is shown without */
#define KNOCK_MS 15000                  /* the TV was told the address and has not come for it in this time: something is in between */

static volatile sig_atomic_t g_end;
static void on_end(int sig) { (void)sig; g_end = 1; }

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

struct job {
    const char *ffmpeg;
    char dir[PATH_MAX];                 /* the segments */
    char token[33];
    pid_t enc;                          /* ffmpeg, 0 = not started yet */
    int enc_in, enc_sound;              /* its pictures and (-1 = none) its sound */
    uint8_t *held;                      /* the pictures from the first key frame on, until it is known whether there is sound */
    size_t held_len;
    int64_t held_since;
    int codec, w;                       /* of that key frame */
    bool sound;
    int64_t last_picture;
    char why[240];
};

static bool write_all(int fd, const void *p, size_t n)
{
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR && !g_end)
            continue;
        if (w <= 0)
            return false;
        p = (const char *)p + w;
        n -= (size_t)w;
    }
    return true;
}

static bool enc_start(struct job *j)
{
    int fds[2], snd[2] = { -1, -1 };
    if (pipe2(fds, O_CLOEXEC) < 0)
        return false;
    if (j->sound && pipe2(snd, O_CLOEXEC) < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    char list[PATH_MAX + 16], seg[PATH_MAX + 16];
    snprintf(list, sizeof(list), "%s/live.m3u8", j->dir);
    snprintf(seg, sizeof(seg), "%s/s%%d.ts", j->dir);
    /* the small stream of these cameras is squeezed (704 x 576 of a 4:3 picture) */
    const char *scale = j->w == 704 || j->w == 352 ? "scale=960:720,setsar=1,fps=12,format=yuv420p" : "scale=trunc(iw/2)*2:trunc(ih/2)*2,fps=12,format=yuv420p";
    const char *argv[64];
    int n = 0;
#define ARG(...) do { const char *more[] = { __VA_ARGS__ }; for (size_t i_ = 0; i_ < LM_ARRAY_LEN(more); i_++) argv[n++] = more[i_]; } while (0)
    ARG(j->ffmpeg, "-hide_banner", "-loglevel", "error", "-use_wallclock_as_timestamps", "1", "-flags", "low_delay", "-probesize", "32",
        "-analyzeduration", "0", "-f", j->codec == DV_CODEC_H265 ? "hevc" : "h264", "-i", "pipe:0");
    if (j->sound)
        ARG("-use_wallclock_as_timestamps", "1", "-probesize", "32", "-analyzeduration", "0", "-f", "alaw", "-ar", "8000", "-ac", "1", "-i", "pipe:3",
            "-af", "aresample=48000:async=1000,volume=20dB,alimiter=limit=0.9:level=false", "-c:a", "aac", "-ac", "2", "-b:a", "64k");
    else
        ARG("-an");
    ARG("-vf", scale, "-c:v", "libx264", "-preset", "ultrafast", "-tune", "zerolatency", "-g", "24", "-keyint_min", "24", "-sc_threshold", "0",
        "-f", "hls", "-hls_time", "2", "-hls_list_size", "6", "-hls_flags", "delete_segments", "-hls_segment_filename", seg, list);
#undef ARG
    argv[n] = NULL;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        if (j->sound) {
            close(snd[0]);
            close(snd[1]);
        }
        return false;
    }
    if (pid == 0) {
        dup2(fds[0], 0);
        if (j->sound) {
            if (snd[0] == 3)
                fcntl(3, F_SETFD, 0);
            else
                dup2(snd[0], 3);
        }
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0)
            dup2(nul, 1);
        signal(SIGPIPE, SIG_DFL);
        execvp(j->ffmpeg, (char *const *)argv);
        _exit(127);
    }
    close(fds[0]);
    if (j->sound)
        close(snd[0]);
    j->enc = pid;
    j->enc_in = fds[1];
    j->enc_sound = j->sound ? snd[1] : -1;
    return true;
}

static void on_frame(void *ud, const struct dv_frame *f)
{
    struct job *j = ud;
    if (j->why[0])
        return;
    if (f->kind == DV_AUDIO) {
        if (f->codec != DV_SOUND_ALAW)
            return;
        if (!j->enc)
            j->sound = j->held != NULL;
        else if (j->enc_sound >= 0 && !write_all(j->enc_sound, f->data, f->len) && !g_end)
            snprintf(j->why, sizeof(j->why), "ffmpeg stopped");
        return;
    }
    if (f->kind != DV_VIDEO_KEY && f->kind != DV_VIDEO)
        return;
    int64_t now = now_ms();
    j->last_picture = now;
    if (!j->enc) {
        if (!j->held) {
            if (f->kind != DV_VIDEO_KEY || !(j->held = malloc(DV_MAX_BODY)))
                return;
            j->held_len = 0;
            j->held_since = now;
            j->codec = f->codec;
            j->w = f->w;
        }
        if (j->held_len + f->len <= DV_MAX_BODY) {
            memcpy(j->held + j->held_len, f->data, f->len);
            j->held_len += f->len;
        }
        if (!j->sound && now - j->held_since < WAIT_SOUND_MS)
            return;
        if (!enc_start(j))
            snprintf(j->why, sizeof(j->why), "ffmpeg could not be started");
        else if (!write_all(j->enc_in, j->held, j->held_len) && !g_end)
            snprintf(j->why, sizeof(j->why), "ffmpeg stopped (is libx264 in it?)");
        free(j->held);
        j->held = NULL;
        return;
    }
    if (!write_all(j->enc_in, f->data, f->len) && !g_end)
        snprintf(j->why, sizeof(j->why), "ffmpeg stopped (is libx264 in it?)");
}

struct feed {
    struct dv_demux demux;
    struct job *j;
};

static void on_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct feed *fd = ud;
    if (msg == DV_MSG_STREAM && !dv_demux_feed(&fd->demux, body, len, on_frame, fd->j) && !fd->j->why[0])
        snprintf(fd->j->why, sizeof(fd->j->why), "out of memory");
}

/* What the TV asked for and what it says it does: $XDG_RUNTIME_DIR/mellagui-cctv-cast.log, the last showing only. */
static FILE *g_log;
static int64_t g_log_from;

static void log_open(void)
{
    const char *run = getenv("XDG_RUNTIME_DIR");
    char file[PATH_MAX];
    snprintf(file, sizeof(file), "%s/mellagui-cctv-cast.log", run && *run ? run : "/tmp");
    g_log = fopen(file, "we");
    g_log_from = now_ms();
}

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...)
{
    if (!g_log || ftell(g_log) > (4 << 20))
        return;
    fprintf(g_log, "%9.3f ", (double)(now_ms() - g_log_from) / 1000);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

/* One request of the TV: GET /TOKEN/live.m3u8 or /TOKEN/sN.ts. True when it was for us. */
static bool serve(struct job *j, int fd)
{
    struct timeval tv = { .tv_sec = 2 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    char req[4096];
    size_t got = 0;
    int64_t end = now_ms() + 2000;
    req[0] = 0;
    while (got < sizeof(req) - 1 && !strstr(req, "\r\n\r\n") && now_ms() < end) {
        ssize_t r = read(fd, req + got, sizeof(req) - 1 - got);
        if (r <= 0)
            return false;
        got += (size_t)r;
        req[got] = 0;
    }
    char method[8], path[256];
    if (sscanf(req, "%7s %255s", method, path) != 2 || path[0] != '/' || strncmp(path + 1, j->token, 32) || path[33] != '/')
        return false;
    const char *name = path + 34;
    bool list = !strcmp(name, "live.m3u8"), seg = false;
    int n = 0, used = 0;
    if (!list && sscanf(name, "s%9d.ts%n", &n, &used) == 1 && used > 0 && !name[used])
        seg = true;
    FILE *f = NULL;
    if (list || seg) {
        char file[PATH_MAX + 32];
        if (list)
            snprintf(file, sizeof(file), "%s/live.m3u8", j->dir);
        else
            snprintf(file, sizeof(file), "%s/s%d.ts", j->dir, n);
        f = fopen(file, "rb");
    }
    char *body = NULL;
    size_t len = 0;
    if (f) {
        size_t cap = 0, r;
        do {
            if (len == cap) {
                cap = cap ? cap * 2 : 65536;
                char *nb = cap <= (16u << 20) ? realloc(body, cap) : NULL;
                if (!nb)
                    break;
                body = nb;
            }
            r = fread(body + len, 1, cap - len, f);
            len += r;
        } while (r > 0);
        fclose(f);
    }
    char head[400];
    int hn = snprintf(head, sizeof(head),
                      "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Headers: *\r\n"
                      "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                      !strcmp(method, "OPTIONS") ? "204 No Content" : f ? "200 OK" : "404 Not Found",
                      list ? "application/x-mpegURL" : "video/mp2t", !strcmp(method, "OPTIONS") ? 0 : len);
    bool sent = write_all(fd, head, (size_t)hn);
    if (sent && f && !strcmp(method, "GET"))
        sent = write_all(fd, body, len);
    say("%s %s %s %zu bytes%s", method, name, f ? "200" : "404", len, sent ? "" : " NOT SENT");
    free(body);
    return true;
}

/* A listening socket on the address this computer has towards the TV; `url` gets "http://IP:PORT". -1 with j->why. */
static int listen_for(struct job *j, const struct tvcast_dev *tv, char *url, size_t cap)
{
    int u = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(9) }, me = { 0 };
    socklen_t ml = sizeof(me);
    inet_pton(AF_INET, tv->ip, &to.sin_addr);
    bool ok = u >= 0 && connect(u, (struct sockaddr *)&to, sizeof(to)) == 0 && getsockname(u, (struct sockaddr *)&me, &ml) == 0;
    if (u >= 0)
        close(u);
    if (!ok) {
        snprintf(j->why, sizeof(j->why), "This computer is not on the TV's network");
        return -1;
    }
    const char *env = getenv("MELLAGUI_CCTV_CAST_PORT");
    int port = env && atoi(env) > 0 ? atoi(env) : CCTV_CAST_PORT, one = 1;
    me.sin_port = htons((uint16_t)port);
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0)
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (fd < 0 || bind(fd, (struct sockaddr *)&me, sizeof(me)) < 0 || listen(fd, 8) < 0) {
        snprintf(j->why, sizeof(j->why), "Port %d is taken (is a camera on a TV already?)", port);
        if (fd >= 0)
            close(fd);
        return -1;
    }
    char ip[16];
    inet_ntop(AF_INET, &me.sin_addr, ip, sizeof(ip));
    snprintf(url, cap, "http://%s:%d", ip, port);
    return fd;
}

static bool ready(const struct job *j)
{
    char file[PATH_MAX + 16];
    snprintf(file, sizeof(file), "%s/s%d.ts", j->dir, AHEAD);
    if (access(file, F_OK))
        return false;
    snprintf(file, sizeof(file), "%s/live.m3u8", j->dir);
    return access(file, F_OK) == 0;
}

static void clean(struct job *j)
{
    if (j->enc) {
        close(j->enc_in);
        if (j->enc_sound >= 0)
            close(j->enc_sound);
        kill(j->enc, SIGKILL);
        waitpid(j->enc, NULL, 0);
    }
    free(j->held);
    DIR *d = opendir(j->dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)))
            if (e->d_name[0] != '.')
                unlinkat(dirfd(d), e->d_name, 0);
        closedir(d);
    }
    rmdir(j->dir);
}

int cctv_cast_run(const struct cctv_target *camera, const struct tvcast_dev *tv, const char *ffmpeg)
{
    struct sigaction sa = { .sa_handler = on_end };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    if (!ffmpeg) {
        printf("error ffmpeg is not installed\n");
        return 1;
    }
    struct job j = { .ffmpeg = ffmpeg };
    uint8_t rnd[16];
    int ur = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    bool have = ur >= 0 && read(ur, rnd, sizeof(rnd)) == sizeof(rnd);
    if (ur >= 0)
        close(ur);
    const char *run = getenv("XDG_RUNTIME_DIR");
    snprintf(j.dir, sizeof(j.dir), "%s/mellagui-cctv-cast-XXXXXX", run && *run ? run : "/tmp");
    if (!have || !mkdtemp(j.dir)) {
        printf("error no place for the stream\n");
        return 1;
    }
    for (int i = 0; i < 16; i++)
        snprintf(j.token + 2 * i, 3, "%02x", rnd[i]);
    char base[64];
    int ls = listen_for(&j, tv, base, sizeof(base));
    struct dv_session s;
    dv_init(&s);
    if (ls >= 0) {                                          /* ONE login: a refused one is not tried again */
        char err[200] = "";
        int r = dv_login(&s, camera->host, camera->port, camera->user, camera->password, -1, err, sizeof(err));
        if (r || dv_start(&s, true, -1, err, sizeof(err)) < 0)
            snprintf(j.why, sizeof(j.why), "The camera: %s", err);
    }
    log_open();
    struct feed feed = { .j = &j };
    struct dv_packets packets = { 0 };
    struct tvcast *cast = NULL;
    bool loaded = false, knocked = false, said = false;
    int64_t alive_at = 0, load_at = 0;
    int told = -1;
    j.last_picture = now_ms();
    while (!j.why[0] && !g_end) {
        int64_t now = now_ms();
        int timeout = 300;
        struct pollfd p[5] = { { .fd = 0, .events = POLLIN }, { .fd = ls, .events = POLLIN }, { .fd = s.data, .events = POLLIN },
                               { .fd = s.ctl, .events = POLLIN }, { .fd = -1 } };
        if (cast)
            tvcast_poll(cast, &p[4], now, &timeout);
        if (poll(p, 5, timeout) < 0 && errno != EINTR)
            break;
        now = now_ms();
        char buf[16384];
        if (p[0].revents && read(0, buf, sizeof(buf)) <= 0)
            break;                                          /* the window is gone, or wants it over */
        if (p[1].revents) {
            struct sockaddr_in peer;
            socklen_t pl = sizeof(peer);
            int fd = accept4(ls, (struct sockaddr *)&peer, &pl, SOCK_CLOEXEC);
            if (fd >= 0) {
                char who[16] = "";
                inet_ntop(AF_INET, &peer.sin_addr, who, sizeof(who));
                if (!strcmp(who, tv->ip) && serve(&j, fd))  /* the chosen TV only */
                    knocked = true;
                close(fd);
            }
        }
        if (p[2].revents) {
            ssize_t k = recv(s.data, buf, sizeof(buf), 0);
            if (k > 0) {
                if (!dv_packets_feed(&packets, buf, (size_t)k, on_packet, &feed) && !j.why[0])
                    snprintf(j.why, sizeof(j.why), "The camera sent something that is not understood");
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                snprintf(j.why, sizeof(j.why), "The connection to the camera was lost");
            }
        }
        if (p[3].revents) {
            ssize_t k = recv(s.ctl, buf, sizeof(buf), 0);
            if (k == 0 || (k < 0 && errno != EAGAIN && errno != EINTR))
                snprintf(j.why, sizeof(j.why), "The connection to the camera was lost");
        }
        if (j.why[0])
            break;
        if (now >= alive_at) {
            alive_at = now + LM_MAX(1, s.alive_s) * 500;
            if (dv_keepalive(&s) < 0) {
                snprintf(j.why, sizeof(j.why), "The connection to the camera was lost");
                break;
            }
        }
        if (now - j.last_picture > SILENT_MS) {
            snprintf(j.why, sizeof(j.why), "No picture comes from the camera");
            break;
        }
        if (!loaded && ready(&j)) {
            if (!(cast = tvcast_open(tv, now)))
                break;
            char url[160];
            snprintf(url, sizeof(url), "%s/%s/live.m3u8", base, j.token);
            tvcast_load(cast, url, "application/x-mpegURL", camera->name, false, now);
            loaded = true;
            load_at = now;
        }
        if (cast) {
            tvcast_pump(cast, now);
            enum tvcast_state st = tvcast_state(cast);
            if ((int)st != told)
                say("TV state %d %s", told = (int)st, st == TVC_FAILED ? tvcast_error(cast) : "");
            if (!knocked && (st == TVC_FAILED || now - load_at > KNOCK_MS)) {
                snprintf(j.why, sizeof(j.why), "The TV could not reach this computer. The firewall must let it in: sudo ufw allow from %s to any port %s proto tcp",
                         tv->ip, strrchr(base, ':') + 1);
            } else if (st == TVC_FAILED) {
                snprintf(j.why, sizeof(j.why), "%s", tvcast_error(cast));
            } else if (st == TVC_ENDED) {
                break;                                      /* stopped on the TV */
            } else if (st == TVC_PLAYING && !said) {
                printf("playing\n");
                fflush(stdout);
                said = true;
            }
        }
    }
    tvcast_close(cast);
    dv_close(&s);
    dv_demux_free(&feed.demux);
    dv_packets_free(&packets);
    if (ls >= 0)
        close(ls);
    clean(&j);
    if (j.why[0] && !g_end) {
        printf("error %s\n", j.why);
        fflush(stdout);
        return 1;
    }
    return 0;
}
