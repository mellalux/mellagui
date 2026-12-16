#include "cctvlapse.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "dvrip.h"

static volatile sig_atomic_t g_quit;
static void on_quit(int sig) { (void)sig; g_quit = 1; }

struct lapse {
    int out, codec;
    int64_t next, every_ms;
    int kept, every_s, lock;
    bool full;
    struct dv_demux demux;
    struct dv_packets packets;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The camera's name as a part of a file name. */
static void safe_name(const char *name, char *out, size_t cap)
{
    snprintf(out, cap, "%s", name);
    for (char *p = out; *p; p++)
        if (*p == '/' || (unsigned char)*p < 0x20 || (p == out && (*p == '.' || *p == '-')))
            *p = '_';
}

static bool lock_path(const char *name, char *out, size_t cap)
{
    const char *run = getenv("XDG_RUNTIME_DIR");
    char safe[64];
    safe_name(name, safe, sizeof(safe));
    return run && *run && snprintf(out, cap, "%s/mellagui-cctv.lapse-%s", run, safe) < (int)cap;
}

/* The pid, the interval and the number of pictures are in the lock's file; true when somebody holds the lock. */
static bool read_lock(const char *name, int *pid, int *every_s, int *pictures)
{
    char path[PATH_MAX], text[64] = "";
    if (!lock_path(name, path, sizeof(path)))
        return false;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return false;
    bool held = flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    ssize_t n = held ? pread(fd, text, sizeof(text) - 1, 0) : 0;
    close(fd);
    return held && n > 0 && sscanf(text, "%d %d %d", pid, every_s, pictures) == 3 && *pid > 1;
}

bool cctv_lapse_running(const char *name, int *every_s, int *pictures)
{
    int pid, e = 0, n = 0;
    bool r = read_lock(name, &pid, &e, &n);
    if (every_s)
        *every_s = r ? e : 0;
    if (pictures)
        *pictures = r ? n : 0;
    return r;
}

void cctv_lapse_stop(const char *name)
{
    int pid, e, n;
    if (read_lock(name, &pid, &e, &n))
        kill(pid, SIGTERM);
}

static void tell_lock(const struct lapse *l)
{
    char text[64];
    int n = snprintf(text, sizeof(text), "%d %d %d\n", (int)getpid(), l->every_s, l->kept);
    if (pwrite(l->lock, text, (size_t)n, 0) != n || ftruncate(l->lock, n) < 0) {}
}

static bool write_all(int fd, const void *p, size_t n)
{
    for (size_t at = 0; at < n;) {
        ssize_t k = write(fd, (const char *)p + at, n - at);
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0)
            return false;
        at += (size_t)k;
    }
    return true;
}

static void on_frame(void *ud, const struct dv_frame *f)
{
    struct lapse *l = ud;
    if (f->kind != DV_VIDEO_KEY || (f->codec != DV_CODEC_H264 && f->codec != DV_CODEC_H265) || (l->codec && f->codec != l->codec))
        return;
    int64_t now = now_ms();
    if (now < l->next || l->full)
        return;
    l->codec = f->codec;
    if (!write_all(l->out, f->data, f->len)) {
        l->full = true;
        return;
    }
    l->kept++;
    l->next = l->next && now - l->next < l->every_ms ? l->next + l->every_ms : now + l->every_ms;
    tell_lock(l);
}

static void on_packet(void *ud, int msg, const uint8_t *body, size_t len)
{
    struct lapse *l = ud;
    if (msg == DV_MSG_STREAM)
        dv_demux_feed(&l->demux, body, len, on_frame, l);
}

static void notify(const char *title, const char *body)
{
    const char *own = getenv("MELLAGUI_CCTV_NOTIFY");
    char prog[PATH_MAX + 32] = "mellagui-notify";
    if (own && !strcmp(own, "none"))
        return;
    if (own && *own) {
        snprintf(prog, sizeof(prog), "%s", own);
    } else {
        ssize_t n = readlink("/proc/self/exe", prog, PATH_MAX - 1);
        char *slash = n > 0 ? (prog[n] = 0, strrchr(prog, '/')) : NULL;
        strcpy(slash ? slash + 1 : prog, "mellagui-notify");
    }
    pid_t pid = fork();
    if (pid == 0) {
        setenv("MELLAGUI_NOTIFY_FROM", "CCTV", 1);
        execlp(prog, prog, title, body, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

/* The frames into a video, 25 of them a second. */
static bool make_video(const char *ffmpeg, int codec, const char *frames, const char *video)
{
    pid_t pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        umask(077);
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
        execl(ffmpeg, ffmpeg, "-hide_banner", "-loglevel", "quiet", "-r", "25", "-f", codec == DV_CODEC_H265 ? "hevc" : "h264", "-i", frames, "-an",
              "-vf", "scale=trunc(iw/2)*2:trunc(ih/2)*2", "-c:v", "libx264", "-preset", "veryfast", "-crf", "23", "-pix_fmt", "yuv420p", "-movflags", "+faststart",
              "-n", video, (char *)NULL);
        _exit(127);
    }
    int st = 0;
    while (pid > 0 && waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    return pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

int cctv_lapse_run(const struct cctv_target *t, int every_s, const char *dir, const char *ffmpeg)
{
    const char *run = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY"), *unit = getenv("MELLAGUI_CCTV_LAPSE_UNIT_MS");
    char lock[PATH_MAX], socket_path[PATH_MAX] = "";
    if (every_s < 1 || every_s > 3600 || !ffmpeg || !lock_path(t->name, lock, sizeof(lock)))
        return 1;
    struct lapse l = { .every_s = every_s, .every_ms = (int64_t)every_s * (unit && atoi(unit) > 0 ? atoi(unit) : 1000) };
    l.lock = open(lock, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (l.lock < 0 || flock(l.lock, LOCK_EX | LOCK_NB) < 0)
        return 1;                           /* one is being made already */
    if (display && *display)
        snprintf(socket_path, sizeof(socket_path), "%s%s%s", display[0] == '/' ? "" : run, display[0] == '/' ? "" : "/", display);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);
    struct sigaction sa = { .sa_handler = on_quit };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    tell_lock(&l);

    char safe[64], stamp[32], frames[PATH_MAX], video[PATH_MAX];
    safe_name(t->name, safe, sizeof(safe));
    time_t clock = time(NULL);
    struct tm tm;
    localtime_r(&clock, &tm);
    strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm);
    char title[96];
    snprintf(title, sizeof(title), "Camera %s: timelapse", t->name);
    if ((mkdir(dir, 0700) < 0 && errno != EEXIST) || snprintf(frames, sizeof(frames), "%s/%s-lapse-%s.frames", dir, safe, stamp) >= (int)sizeof(frames) ||
        snprintf(video, sizeof(video), "%s/%s-lapse-%s.mp4", dir, safe, stamp) >= (int)sizeof(video) ||
        (l.out = open(frames, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600)) < 0) {
        notify(title, "No file can be made in the folder of the recordings");
        close(l.lock);
        return 1;
    }

    struct dv_session s;
    dv_init(&s);
    int64_t begin = now_ms(), next_try = 0, alive = 0, heard = 0;
    static uint8_t buf[1 << 16];
    bool refused = false;
    while (!g_quit && !l.full && !refused && now_ms() - begin < (int64_t)CCTV_LAPSE_LONGEST_S * 1000) {
        struct stat st;
        if (socket_path[0] && stat(socket_path, &st) != 0)
            break;
        int64_t now = now_ms();
        if (s.ctl < 0) {
            if (now < next_try) {
                poll(NULL, 0, 200);
                continue;
            }
            char err[160] = "";
            int r = dv_login(&s, t->host, t->port, t->user, t->password, -1, err, sizeof(err));
            if (r > 0) {
                refused = true;             /* (not tried again: cameras lock accounts) */
                notify(title, err);
                continue;
            }
            if (r != 0 || dv_start(&s, false, -1, err, sizeof(err)) != 0) {
                dv_close(&s);
                next_try = now_ms() + 5000;
                continue;
            }
            l.packets.len = l.demux.len = 0;
            fcntl(s.data, F_SETFL, O_NONBLOCK);
            fcntl(s.ctl, F_SETFL, O_NONBLOCK);
            heard = now_ms();
            alive = heard + s.alive_s * 500;
        }
        struct pollfd p[2] = { { .fd = s.data, .events = POLLIN }, { .fd = s.ctl, .events = POLLIN } };
        poll(p, 2, 300);
        bool lost = false;
        if (p[0].revents) {
            ssize_t k = recv(s.data, buf, sizeof(buf), 0);
            if (k > 0) {
                heard = now_ms();
                lost = !dv_packets_feed(&l.packets, buf, (size_t)k, on_packet, &l);
            } else if (!(k < 0 && (errno == EAGAIN || errno == EINTR))) {
                lost = true;
            }
        }
        if (p[1].revents && recv(s.ctl, buf, sizeof(buf), 0) == 0)
            lost = true;
        now = now_ms();
        if (!lost && now >= alive) {
            alive = now + s.alive_s * 500;
            lost = dv_keepalive(&s) < 0;
        }
        if (lost || now - heard > 20000) {
            dv_close(&s);
            next_try = now + 3000;
        }
    }
    dv_close(&s);
    dv_demux_free(&l.demux);
    dv_packets_free(&l.packets);
    bool ok = close(l.out) == 0 && l.kept >= 2 && make_video(ffmpeg, l.codec, frames, video);
    char text[PATH_MAX + 64];
    if (ok) {
        unlink(frames);
        snprintf(text, sizeof(text), "Ready: %s (%d pictures)", strrchr(video, '/') + 1, l.kept);
    } else if (l.kept < 2) {
        unlink(frames);
        snprintf(text, sizeof(text), "Stopped before there were two pictures: no video");
    } else {
        unlink(video);
        snprintf(text, sizeof(text), "The video could not be made; the pictures are kept in %s", strrchr(frames, '/') + 1);
    }
    notify(title, text);
    close(l.lock);
    return ok ? 0 : 1;
}
