#include "tvplay.h"

#include <ctype.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ffaudio.h"
#include "ffpipe.h"
#include "util.h"

#define NBUF 18                         /* picture buffers: the queue, the one shown, the one being filled */
#define AUD_CAP 8192                    /* sound held here between ffmpeg and the player (~43 ms) */
#define PIPE_AUD 16384                  /* the two sound pipes are made this small: every byte in them is delay the pictures must wait for */
#define PLAYER_MS 100                   /* the players are asked for 100 ms of latency (ffaudio.c) */
#define CONNECT_MS 30000                /* no picture and no sound this long after the start: no answer */
#define STALL_MS 15000                  /* nothing more for this long while playing: the stream stopped */
#define BYTES_PER_MS 192.0              /* 48000 Hz * 2 channels * 2 bytes / 1000 */

struct tvplay {
    char url[4096], ua[256], ref[1024];
    bool want_video, want_audio;        /* what was asked for */
    bool out_video, out_audio;          /* what the ffmpeg that runs writes */
    int player;
    int w, h;
    size_t fbytes;
    pid_t ff, pl;
    int vfd, afd, efd, pfd;             /* pictures and sound from ffmpeg, its messages, the player's input */
    /* the pictures */
    uint32_t *buf[NBUF];
    int queue[NBUF], qn;                /* filled buffers in order, with the time each arrived */
    int64_t qt[NBUF];
    int fill, shown;                    /* the buffer being read into, the one shown (-1 = none) */
    size_t fhave;
    unsigned serial, frames;
    double delay;                       /* ms, smoothed */
    /* the sound */
    uint8_t aud[AUD_CAP];
    size_t an, ascaled;                 /* bytes held, of them already scaled to the volume (the first ascaled) */
    int volume;
    int audio;                          /* 0:a:N */
    char amap[16];
    float lvl_l, lvl_r, peak_l, peak_r;
    int64_t lvl_ms;
    uint64_t audio_bytes;
    uint64_t audio_base;                /* audio_bytes and frames when this ffmpeg started (tvplay_position counts from there) */
    unsigned frames_base;
    bool player_dead;
    /* the state */
    enum tvplay_state state;
    char err[256];
    struct tvplay_info info;
    char line[1024];
    size_t llen;
    int missing;                        /* 3: ffmpeg found no picture, 4: no sound (tvplay_parse_line) */
    int64_t t0, last_data;
    bool got_data;
    double seek;
    char seek_s[32];
    bool drain;
    int64_t drain_ms;                   /* when ffmpeg ended and the player was left to play out what it has (0 = not yet) */
    double drain_heard;                 /* tvplay_heard then */
    /* the next file, without a gap (tvplay_append): its ffmpeg is started at once and waits on its full pipe until this one ends */
    char next_url[4096];
    pid_t nff;
    int nafd, nefd;
    uint64_t bound;                     /* audio_bytes where the sound of the next file begins (valid when bound_ok) */
    bool bound_ok, seg_data;            /* the next file gave sound; this ffmpeg (since the switch) gave sound */
    int seg;                            /* the files heard so far after the first (tvplay_segment) */
    double seg_start;                   /* tvplay_heard() where the file heard now began */
};

static void set_cloexec_nb(int fd, bool nb)
{
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (nb)
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
}

static bool is_http(const char *url) { return !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8); }

static bool is_hls(const char *url)
{
    const char *q = strchr(url, '?');
    size_t n = q ? (size_t)(q - url) : strlen(url);
    return n >= 5 && !strncasecmp(url + n - 5, ".m3u8", 5);
}

/* ---- the processes ---- */

static void close_fd(int *fd)
{
    if (*fd >= 0)
        close(*fd);
    *fd = -1;
}

static void kill_next(struct tvplay *p)
{
    close_fd(&p->nafd);
    close_fd(&p->nefd);
    if (p->nff > 0) {
        kill(p->nff, SIGKILL);
        waitpid(p->nff, NULL, 0);
        p->nff = 0;
    }
    p->next_url[0] = 0;
}

static void kill_all(struct tvplay *p)
{
    kill_next(p);
    close_fd(&p->vfd);
    close_fd(&p->afd);
    close_fd(&p->efd);
    close_fd(&p->pfd);
    if (p->ff > 0) {
        kill(p->ff, SIGKILL);
        waitpid(p->ff, NULL, 0);
        p->ff = 0;
    }
    if (p->pl > 0) {
        kill(p->pl, SIGKILL);
        waitpid(p->pl, NULL, 0);
        p->pl = 0;
    }
}

static bool start_player(struct tvplay *p)
{
    int pp[2];
    if (pipe2(pp, O_CLOEXEC) < 0)
        return false;
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        close(pp[0]);
        close(pp[1]);
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        dup2(pp[0], 0);
        dup2(nul, 1);
        dup2(nul, 2);
        ffaudio_exec_player(p->player);
        _exit(127);
    }
    close(pp[0]);
    p->pl = pid;
    p->pfd = pp[1];
    set_cloexec_nb(p->pfd, true);
#ifdef F_SETPIPE_SZ
    if (fcntl(p->pfd, F_SETPIPE_SZ, PIPE_AUD) < 0) {}
#endif
    return true;
}

static bool start_ffmpeg(struct tvplay *p, char *err, size_t errsz)
{
    const char *ff = ffpipe_ffmpeg_path();
    if (!ff) {
        snprintf(err, errsz, "ffmpeg is not installed");
        return false;
    }
    int vp[2] = { -1, -1 }, ap[2] = { -1, -1 }, ep[2];
    if ((p->out_video && pipe2(vp, O_CLOEXEC) < 0) || (p->out_audio && pipe2(ap, O_CLOEXEC) < 0) || pipe2(ep, O_CLOEXEC) < 0) {
        snprintf(err, errsz, "pipe: %s", strerror(errno));
        for (int i = 0; i < 2; i++) {
            if (vp[i] >= 0)
                close(vp[i]);
            if (ap[i] >= 0)
                close(ap[i]);
        }
        return false;
    }
    char vf[256];
    snprintf(vf, sizeof(vf), "scale=%d:%d:force_original_aspect_ratio=decrease:flags=bilinear,pad=%d:%d:-1:-1:color=black,setsar=1", p->w, p->h, p->w, p->h);
    const char *av[64];
    int n = 0;
    av[n++] = ff;
    av[n++] = "-hide_banner";
    av[n++] = "-nostdin";
    av[n++] = "-nostats";
    av[n++] = "-loglevel";
    av[n++] = "info";
    if (is_http(p->url)) {
        if (p->ua[0]) {
            av[n++] = "-user_agent";
            av[n++] = p->ua;
        }
        if (p->ref[0]) {
            av[n++] = "-referer";
            av[n++] = p->ref;
        }
        av[n++] = "-rw_timeout";
        av[n++] = "20000000";
        if (!is_hls(p->url)) {                              /* an endless HTTP stream (Icecast): over again when the connection breaks */
            av[n++] = "-reconnect";
            av[n++] = "1";
            av[n++] = "-reconnect_streamed";
            av[n++] = "1";
            av[n++] = "-reconnect_delay_max";
            av[n++] = "5";
        }
    }
    if (!is_http(p->url) && is_hls(p->url)) {               /* our own playlist of a channel's parts */
        av[n++] = "-protocol_whitelist";
        av[n++] = "file,http,https,tcp,tls,crypto";
    }
    if (p->seek > 0) {
        snprintf(p->seek_s, sizeof(p->seek_s), "%.3f", p->seek);
        av[n++] = "-ss";
        av[n++] = p->seek_s;
    }
    av[n++] = "-re";
    av[n++] = "-i";
    av[n++] = p->url;
    if (p->out_video) {
        av[n++] = "-map";
        av[n++] = "0:v:0";
        av[n++] = "-vf";
        av[n++] = vf;
        av[n++] = "-fps_mode";
        av[n++] = "passthrough";
        av[n++] = "-f";
        av[n++] = "rawvideo";
        av[n++] = "-pix_fmt";
        av[n++] = "bgr0";
        av[n++] = "pipe:1";
    }
    if (p->out_audio) {
        snprintf(p->amap, sizeof(p->amap), "0:a:%d", p->audio);
        av[n++] = "-map";
        av[n++] = p->amap;
        av[n++] = "-f";
        av[n++] = "s16le";
        av[n++] = "-ar";
        av[n++] = "48000";
        av[n++] = "-ac";
        av[n++] = "2";
        av[n++] = "pipe:3";
    }
    av[n] = NULL;
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, errsz, "fork: %s", strerror(errno));
        for (int i = 0; i < 2; i++) {
            if (vp[i] >= 0)
                close(vp[i]);
            if (ap[i] >= 0)
                close(ap[i]);
            close(ep[i]);
        }
        return false;
    }
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        /* (the pipes' write ends are moved out of the way of 0..3 first, so that no dup2 overwrites another) */
        int v = vp[1] >= 0 ? fcntl(vp[1], F_DUPFD, 10) : -1, a = ap[1] >= 0 ? fcntl(ap[1], F_DUPFD, 10) : -1, e = fcntl(ep[1], F_DUPFD, 10);
        dup2(nul, 0);
        dup2(v >= 0 ? v : nul, 1);
        dup2(e, 2);
        dup2(a >= 0 ? a : nul, 3);
        execv(ff, (char *const *)av);
        _exit(127);
    }
    if (vp[1] >= 0)
        close(vp[1]);
    if (ap[1] >= 0)
        close(ap[1]);
    close(ep[1]);
    p->ff = pid;
    p->vfd = vp[0];
    p->afd = ap[0];
    p->efd = ep[0];
    if (p->vfd >= 0) {
        set_cloexec_nb(p->vfd, true);
#ifdef F_SETPIPE_SZ
        if (fcntl(p->vfd, F_SETPIPE_SZ, 1 << 20) < 0) {}
#endif
    }
    if (p->afd >= 0) {
        set_cloexec_nb(p->afd, true);
#ifdef F_SETPIPE_SZ
        if (fcntl(p->afd, F_SETPIPE_SZ, PIPE_AUD) < 0) {}
#endif
    }
    set_cloexec_nb(p->efd, true);
    return true;
}

static bool launch(struct tvplay *p, char *err, size_t errsz)
{
    p->missing = 0;
    p->info.start = 0;                                      /* (a new ffmpeg joins the stream where it is now) */
    p->info.forbidden = 0;
    p->info.offline = false;
    p->info.naudio = 0;
    p->audio_base = p->audio_bytes;
    p->frames_base = p->frames;
    p->llen = 0;
    p->fhave = 0;
    p->an = p->ascaled = 0;
    if (!start_ffmpeg(p, err, errsz))
        return false;
    if (p->out_audio && p->player >= 0 && !p->player_dead && p->pfd < 0 && !start_player(p))
        p->player_dead = true;
    return true;
}

struct tvplay *tvplay_open(const struct tvplay_req *req, char *err, size_t errsz)
{
    if (!req->url || !*req->url) {
        snprintf(err, errsz, "no address");
        return NULL;
    }
    struct tvplay *p = calloc(1, sizeof(*p));
    if (!p) {
        snprintf(err, errsz, "out of memory");
        return NULL;
    }
    snprintf(p->url, sizeof(p->url), "%s", req->url);
    snprintf(p->ua, sizeof(p->ua), "%s", req->user_agent ? req->user_agent : "");
    snprintf(p->ref, sizeof(p->ref), "%s", req->referer ? req->referer : "");
    p->want_video = p->out_video = req->video;
    p->want_audio = p->out_audio = true;
    p->player = req->player;
    p->player_dead = req->player < 0;
    p->w = (req->w < 64 ? 64 : req->w) & ~1;
    p->h = (req->h < 36 ? 36 : req->h) & ~1;
    p->fbytes = (size_t)p->w * (size_t)p->h * 4;
    p->vfd = p->afd = p->efd = p->pfd = -1;
    p->nafd = p->nefd = -1;
    p->fill = p->shown = -1;
    p->volume = req->volume < 0 ? 0 : req->volume > 150 ? 150 : req->volume;
    p->audio = req->audio < 0 || req->audio > 7 ? 0 : req->audio;
    p->seek = req->seek > 0 ? req->seek : 0;
    p->drain = req->drain;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    p->t0 = p->last_data = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
    if (!launch(p, err, errsz)) {
        tvplay_close(p);
        return NULL;
    }
    return p;
}

void tvplay_close(struct tvplay *p)
{
    if (!p)
        return;
    kill_all(p);
    for (int i = 0; i < NBUF; i++)
        free(p->buf[i]);
    free(p);
}

/* ---- ffmpeg's messages ---- */

static void copy_trim(char *dst, size_t n, const char *s, size_t len)
{
    while (len && isspace((unsigned char)*s)) {
        s++;
        len--;
    }
    while (len && isspace((unsigned char)s[len - 1]))
        len--;
    if (len >= n)
        len = n - 1;
    memcpy(dst, s, len);
    dst[len] = 0;
}

/* "h264 (High) ([27][0][0][0] / 0x001B), yuv420p ..." -> "h264 (High)" */
static void codec_name(char *dst, size_t n, const char *s)
{
    size_t len = strcspn(s, ",\n");
    const char *cut = strstr(s, " (["), *cut2 = strstr(s, " / 0x");
    if (cut && (size_t)(cut - s) < len)
        len = (size_t)(cut - s);
    if (cut2 && (size_t)(cut2 - s) < len) {
        const char *open = s + len;
        while (open > s && *open != '(')                     /* "aac (LC) (mp4a / 0x6134)": back to the bracket that holds it */
            open--;
        if (open > s && open < cut2)
            len = (size_t)(open - s);
    }
    copy_trim(dst, n, s, len);
}

int tvplay_parse_line(const char *line, bool out_video, struct tvplay_info *info, char *err, size_t errsz)
{
    const char *m;
    if ((m = strstr(line, "matches no streams"))) {
        const char *map = strstr(line, "map '");
        if (map && strstr(map, ":v"))
            return 3;
        if (map && strstr(map, ":a"))
            return 4;
    }
    if ((m = strstr(line, "Failed to set value '0:")) && strstr(line, "option 'map'")) {     /* ffmpeg 7 / 8 */
        if (m[23] == 'v')
            return 3;
        if (m[23] == 'a')
            return 4;
    }
    if (strstr(line, "does not contain any stream")) {
        if (strstr(line, "out#1"))
            return 4;
        if (strstr(line, "out#0"))
            return out_video ? 3 : 4;
    }
    if ((m = strstr(line, "Stream #")) && (strstr(m, ": Video: ") || strstr(m, ": Audio: "))) {
        bool video = strstr(m, ": Video: ") != NULL;
        const char *d = strstr(m, video ? ": Video: " : ": Audio: ") + 9;
        if (!strncmp(d, "rawvideo", 8) || !strncmp(d, "pcm_s16le", 9))
            return 0;                                        /* (what we asked ffmpeg to write: the output's lines) */
        if (!video && !strncmp(m, "Stream #0:", 10) && info->naudio < 8) {   /* the input's sounds, in order (0:a:N) */
            const char *l = strchr(m, '('), *r = l ? strchr(l, ')') : NULL;
            char *dst = info->alang[info->naudio++];
            dst[0] = 0;
            if (l && r && r < d && r - l - 1 < 8)
                snprintf(dst, 8, "%.*s", (int)(r - l - 1), l + 1);
        }
        if (video && !info->vcodec[0]) {
            codec_name(info->vcodec, sizeof(info->vcodec), d);
            for (const char *p = d; *p; p++) {
                if (isdigit((unsigned char)*p) && (p[-1] == ' ' || p[-1] == ',')) {
                    int w, h, used = 0;
                    if (sscanf(p, "%dx%d%n", &w, &h, &used) == 2 && w >= 16 && h >= 16 && w <= 16384 && h <= 16384 &&
                        (p[used] == ' ' || p[used] == ',' || p[used] == '[' || p[used] == 0)) {
                        info->src_w = w;
                        info->src_h = h;
                        break;
                    }
                }
            }
            const char *f = strstr(d, " fps");
            if (f) {
                const char *b = f;
                while (b > d && (isdigit((unsigned char)b[-1]) || b[-1] == '.'))
                    b--;
                info->fps = atof(b);
            }
            return 1;
        }
        if (!video && !info->acodec[0]) {
            codec_name(info->acodec, sizeof(info->acodec), d);
            const char *hz = strstr(d, " Hz");
            if (hz) {
                const char *b = hz;
                while (b > d && isdigit((unsigned char)b[-1]))
                    b--;
                info->rate = atoi(b);
            }
            return 1;
        }
        return 0;
    }
    if (strstr(line, "Temporary failure in name resolution") || strstr(line, "Network is unreachable") || strstr(line, "No route to host"))
        info->offline = true;
    if (strstr(line, "HTTP error 403"))
        info->forbidden++;                                  /* (and below it is the error to show, as any other) */
    /* "  Duration: N/A, start: 1796924679.389313, bitrate: 1157 kb/s" (the input's; an output's has no start) */
    if ((m = strstr(line, "Duration: ")) && (m = strstr(m, ", start: ")) && !info->start) {
        double v = strtod(m + 9, NULL);
        if (v > 0 && isfinite(v)) {
            info->start = v;
            return 1;
        }
    }
    /* metadata: "    icy-name        : Vikerraadio" */
    const char *colon = strstr(line, " : ");
    if (colon && line[0] == ' ') {
        char key[32];
        copy_trim(key, sizeof(key), line, (size_t)(colon - line));
        const char *val = colon + 3;
        struct { const char *k; char *dst; size_t n; } keys[] = {
            { "icy-name", info->icy_name, sizeof(info->icy_name) }, { "icy-genre", info->icy_genre, sizeof(info->icy_genre) },
            { "icy-description", info->icy_desc, sizeof(info->icy_desc) }, { "StreamTitle", info->title, sizeof(info->title) },
            { "title", info->title, sizeof(info->title) },
        };
        for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
            if (!strcmp(key, keys[i].k) && !keys[i].dst[0]) {
                copy_trim(keys[i].dst, keys[i].n, val, strlen(val));
                return keys[i].dst[0] ? 1 : 0;
            }
        return 0;
    }
    static const char *const bad[] = { "rror", "failed", "returned", "denied", "refused", "timed out", "not found", "Invalid data", "No such", "Unable",
                                       "unreachable", "Forbidden" };
    if (strstr(line, "Broken pipe") || strstr(line, "Exiting normally") || strstr(line, "received signal"))
        return 0;
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
        if (strstr(line, bad[i])) {
            const char *s = line;
            if (*s == '[') {                                 /* "[https @ 0x5555] Server returned ..." -> "Server returned ..." */
                const char *e = strchr(s, ']');
                if (e)
                    s = e + 1;
            }
            copy_trim(err, errsz, s, strlen(s));
            return err[0] ? 2 : 0;
        }
    return 0;
}

static bool read_messages(struct tvplay *p)
{
    bool changed = false;
    char tmp[4096];
    for (;;) {
        ssize_t k = read(p->efd, tmp, sizeof(tmp));
        if (k < 0 && errno == EINTR)
            continue;
        if (k <= 0) {
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
                close_fd(&p->efd);
            break;
        }
        for (ssize_t i = 0; i < k; i++) {
            char c = tmp[i];
            if (c == '\n' || c == '\r') {
                p->line[p->llen] = 0;
                if (p->llen) {
                    char e[256] = "";
                    int r = tvplay_parse_line(p->line, p->out_video, &p->info, e, sizeof(e));
                    if (r == 1)
                        changed = true;
                    else if (r == 2)
                        snprintf(p->err, sizeof(p->err), "%s", e);
                    else if (r >= 3)
                        p->missing = r;
                }
                p->llen = 0;
            } else if (p->llen + 1 < sizeof(p->line)) {
                p->line[p->llen++] = c;
            }
        }
    }
    return changed;
}

/* ---- the sound ---- */

void tvplay_scale(int16_t *s, size_t frames, int volume, float *peak_l, float *peak_r)
{
    int pl = 0, pr = 0;
    int v = volume * 1024 / 100;
    for (size_t i = 0; i < frames; i++) {
        for (int c = 0; c < 2; c++) {
            int x = s[2 * i + c];
            if (v != 1024) {
                x = (x * v) / 1024;
                x = x > 32767 ? 32767 : x < -32768 ? -32768 : x;
                s[2 * i + c] = (int16_t)x;
            }
            int a = x < 0 ? -x : x;
            if (c == 0 && a > pl)
                pl = a;
            if (c == 1 && a > pr)
                pr = a;
        }
    }
    *peak_l = pl / 32768.0f;
    *peak_r = pr / 32768.0f;
}

static void note_level(struct tvplay *p, float l, float r)
{
    if (l > p->peak_l)
        p->peak_l = l;
    if (r > p->peak_r)
        p->peak_r = r;
}

static bool pump_audio(struct tvplay *p, int64_t now)
{
    bool moved = false;
    for (int guard = 0; guard < 64; guard++) {
        bool any = false;
        if (p->afd >= 0 && p->an < AUD_CAP) {               /* from ffmpeg */
            ssize_t k = read(p->afd, p->aud + p->an, AUD_CAP - p->an);
            if (k > 0) {
                p->an += (size_t)k;
                size_t whole = p->an & ~(size_t)3;
                if (whole > p->ascaled) {
                    float l, r;
                    tvplay_scale((int16_t *)(void *)(p->aud + p->ascaled), (whole - p->ascaled) / 4, p->volume, &l, &r);
                    note_level(p, l, r);
                    p->ascaled = whole;
                }
                p->last_data = now;
                p->got_data = true;
                if (!p->seg_data && p->bound) {
                    p->bound_ok = true;                     /* the next file really gave sound: the switch is where it begins */
                }
                p->seg_data = true;
                any = moved = true;
            } else if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close_fd(&p->afd);
            }
        }
        if (p->ascaled) {                                   /* to the player, or away when there is none */
            ssize_t k;
            if (p->pfd >= 0) {
                k = write(p->pfd, p->aud, p->ascaled);
                if (k < 0 && (errno == EPIPE || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))) {
                    close_fd(&p->pfd);                      /* the player died: from now on the sound is thrown away */
                    p->player_dead = true;
                    k = (ssize_t)p->ascaled;
                }
            } else {
                k = (ssize_t)p->ascaled;
            }
            if (k > 0) {
                memmove(p->aud, p->aud + k, p->an - (size_t)k);
                p->an -= (size_t)k;
                p->ascaled -= (size_t)k;
                p->audio_bytes += (uint64_t)k;
                any = moved = true;
            }
        }
        if (!any)
            break;
    }
    bool level = false;
    if (now - p->lvl_ms >= 40) {                            /* the meter: the peak of the last 40 ms, falling slowly */
        p->lvl_l = p->peak_l > p->lvl_l * 0.82f ? p->peak_l : p->lvl_l * 0.82f;
        p->lvl_r = p->peak_r > p->lvl_r * 0.82f ? p->peak_r : p->lvl_r * 0.82f;
        p->peak_l = p->peak_r = 0;
        p->lvl_ms = now;
        level = true;
    }
    (void)moved;
    return level && !p->out_video;                          /* (only a radio shows the level: a picture is painted for its own pictures) */
}

static int pipe_bytes(int fd)
{
    int n = 0;
    if (fd < 0 || ioctl(fd, FIONREAD, &n) < 0)
        return 0;
    return n;
}

/* How long the sound now leaving ffmpeg takes to be heard. */
static double audio_delay_now(const struct tvplay *p)
{
    if (p->pfd < 0)
        return 0;
    return (pipe_bytes(p->afd) + (double)p->an + pipe_bytes(p->pfd)) / BYTES_PER_MS + PLAYER_MS;
}

/* ---- the pictures ---- */

static int free_buf(struct tvplay *p)
{
    for (int i = 0; i < NBUF; i++) {
        if (i == p->fill || i == p->shown)
            continue;
        bool queued = false;
        for (int k = 0; k < p->qn; k++)
            queued |= p->queue[k] == i;
        if (queued)
            continue;
        if (!p->buf[i] && !(p->buf[i] = malloc(p->fbytes)))
            return -1;
        return i;
    }
    return -1;
}

static bool pump_video(struct tvplay *p, int64_t now)
{
    bool got = false;
    while (p->vfd >= 0) {
        if (p->fill < 0) {
            if (p->qn >= NBUF - 2) {                        /* the queue is full (the pictures come faster than they are due): the oldest goes */
                memmove(p->queue, p->queue + 1, (size_t)(p->qn - 1) * sizeof(p->queue[0]));
                memmove(p->qt, p->qt + 1, (size_t)(p->qn - 1) * sizeof(p->qt[0]));
                p->qn--;
            }
            p->fill = free_buf(p);
            p->fhave = 0;
            if (p->fill < 0)
                break;
        }
        ssize_t k = read(p->vfd, (uint8_t *)p->buf[p->fill] + p->fhave, p->fbytes - p->fhave);
        if (k > 0) {
            p->fhave += (size_t)k;
            p->last_data = now;
            p->got_data = true;
            if (p->fhave == p->fbytes) {
                double d = audio_delay_now(p);
                p->delay = p->frames == 0 && p->qn == 0 ? d : p->delay * 0.9 + d * 0.1;
                p->queue[p->qn] = p->fill;
                p->qt[p->qn] = now;
                p->qn++;
                p->fill = -1;
                got = true;
            }
            continue;
        }
        if (k < 0 && errno == EINTR)
            continue;
        if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
            close_fd(&p->vfd);
        break;
    }
    return got;
}

/* The newest picture that is due becomes the one shown. */
static bool show_due(struct tvplay *p, int64_t now)
{
    int take = -1;
    for (int k = 0; k < p->qn; k++)
        if (p->qt[k] + (int64_t)p->delay <= now)
            take = k;
    if (take < 0)
        return false;
    p->shown = p->queue[take];
    p->qn -= take + 1;
    memmove(p->queue, p->queue + take + 1, (size_t)p->qn * sizeof(p->queue[0]));
    memmove(p->qt, p->qt + take + 1, (size_t)p->qn * sizeof(p->qt[0]));
    p->serial++;
    p->frames++;
    return true;
}

/* ---- the loop ---- */

int tvplay_poll(struct tvplay *p, struct pollfd *pf, int64_t now, int *timeout)
{
    int n = 0;
    if (!p)
        return 0;
    if (p->vfd >= 0)
        pf[n++] = (struct pollfd){ .fd = p->vfd, .events = POLLIN };
    if (p->afd >= 0 && p->an < AUD_CAP)
        pf[n++] = (struct pollfd){ .fd = p->afd, .events = POLLIN };
    if (p->efd >= 0)
        pf[n++] = (struct pollfd){ .fd = p->efd, .events = POLLIN };
    if (p->pfd >= 0 && p->ascaled)
        pf[n++] = (struct pollfd){ .fd = p->pfd, .events = POLLOUT };
    int t = -1;
    if (p->qn) {
        int64_t due = p->qt[0] + (int64_t)p->delay - now;
        t = due < 1 ? 1 : (int)due;
    }
    if (p->state == TVP_CONNECTING || p->state == TVP_PLAYING) {
        int tick = (p->info.has_audio && p->state == TVP_PLAYING) || p->drain_ms ? 40 : 500;      /* the meter; the checks for no answer */
        t = t < 0 || t > tick ? tick : t;
    }
    if (t >= 0 && (*timeout < 0 || *timeout > t))
        *timeout = t;
    return n;
}

static void finish(struct tvplay *p, enum tvplay_state st, const char *why)
{
    kill_all(p);
    p->state = st;
    if (why && (st != TVP_FAILED || !p->err[0]))
        snprintf(p->err, sizeof(p->err), "%s", why);
}

bool tvplay_pump(struct tvplay *p, int64_t now)
{
    if (!p || p->state == TVP_ENDED || p->state == TVP_FAILED)
        return false;
    bool changed = false;
    if (p->efd >= 0)
        changed |= read_messages(p);
    changed |= pump_audio(p, now);
    pump_video(p, now);
    changed |= show_due(p, now);
    if (p->got_data && p->state == TVP_CONNECTING) {
        p->state = TVP_PLAYING;
        p->info.has_video = p->out_video;
        p->info.has_audio = p->out_audio;
        changed = true;
    }
    if (p->drain_ms) {                                          /* ffmpeg is done; the player is being heard out */
        if (p->pfd >= 0 && !p->an) {
            close_fd(&p->pfd);                                  /* the end of its input: it plays what it has and ends */
            p->drain_ms = now;
        }
        if (p->pfd < 0 && (waitpid(p->pl, NULL, WNOHANG) == p->pl || now - p->drain_ms > 3000)) {
            if (now - p->drain_ms <= 3000)
                p->pl = 0;
            finish(p, TVP_ENDED, "The stream ended.");
            return true;
        }
        if (p->pfd >= 0 && now - p->drain_ms > 5000) {         /* the player takes nothing more */
            finish(p, TVP_ENDED, "The stream ended.");
            return true;
        }
        return changed;
    }
    if (p->bound_ok && tvplay_heard(p) * BYTES_PER_MS * 1000.0 >= (double)p->bound) {     /* the next file is heard now */
        p->seg++;
        p->seg_start = (double)p->bound / (BYTES_PER_MS * 1000.0);
        p->bound = 0;
        p->bound_ok = false;
        changed = true;
    }
    if (p->vfd < 0 && p->afd < 0 && p->ff > 0) {               /* ffmpeg is done */
        if (p->efd >= 0)
            read_messages(p);
        int status = 0;
        waitpid(p->ff, &status, 0);
        p->ff = 0;
        if (p->nff > 0 && p->seg_data && !p->bound) {          /* the next file goes on in the same player: no gap */
            close_fd(&p->efd);
            p->ff = p->nff;
            p->afd = p->nafd;
            p->efd = p->nefd;
            p->nff = 0;
            p->nafd = p->nefd = -1;
            snprintf(p->url, sizeof(p->url), "%s", p->next_url);
            p->next_url[0] = 0;
            p->bound = p->audio_bytes + p->an;
            p->bound_ok = false;
            p->seg_data = false;
            p->llen = 0;
            p->last_data = now;
            return true;
        }
        kill_next(p);
        if (p->missing == 3 && p->out_video && p->out_audio && !p->got_data) {      /* no picture in it (a radio): the sound alone */
            close_fd(&p->efd);
            close_fd(&p->pfd);
            if (p->pl > 0) {
                kill(p->pl, SIGKILL);
                waitpid(p->pl, NULL, 0);
                p->pl = 0;
            }
            p->out_video = false;
            p->err[0] = 0;
            if (!launch(p, p->err, sizeof(p->err)))
                finish(p, TVP_FAILED, NULL);
            return true;
        }
        if (p->missing == 4 && p->out_audio && p->out_video && !p->got_data) {      /* no sound in it: the picture alone */
            close_fd(&p->efd);
            close_fd(&p->pfd);
            if (p->pl > 0) {
                kill(p->pl, SIGKILL);
                waitpid(p->pl, NULL, 0);
                p->pl = 0;
            }
            p->out_audio = false;
            p->err[0] = 0;
            if (!launch(p, p->err, sizeof(p->err)))
                finish(p, TVP_FAILED, NULL);
            return true;
        }
        if (p->got_data && p->drain && p->pl > 0 && p->pfd >= 0) {     /* the player plays out what it has; its end ends this */
            p->drain_ms = now;
            p->drain_heard = tvplay_heard(p);
            return true;
        }
        if (p->got_data)
            finish(p, TVP_ENDED, "The stream ended.");
        else
            finish(p, TVP_FAILED, p->missing == 3 ? "There is no picture in this stream." : "ffmpeg could not open the stream.");
        return true;
    }
    if (p->state == TVP_CONNECTING && now - p->t0 > CONNECT_MS) {
        finish(p, TVP_FAILED, "No answer from the stream in 30 seconds.");
        return true;
    }
    if (p->state == TVP_PLAYING && now - p->last_data > STALL_MS) {
        finish(p, TVP_ENDED, "The stream stopped.");
        return true;
    }
    return changed;
}

enum tvplay_state tvplay_state(const struct tvplay *p) { return p ? p->state : TVP_FAILED; }
const char *tvplay_error(const struct tvplay *p) { return p ? p->err : ""; }
const struct tvplay_info *tvplay_info(const struct tvplay *p) { return &p->info; }

const uint32_t *tvplay_frame(const struct tvplay *p, unsigned *serial)
{
    if (serial)
        *serial = p ? p->serial : 0;
    return p && p->shown >= 0 ? p->buf[p->shown] : NULL;
}

void tvplay_size(const struct tvplay *p, int *w, int *h)
{
    *w = p ? p->w : 0;
    *h = p ? p->h : 0;
}

void tvplay_set_volume(struct tvplay *p, int volume)
{
    if (p)
        p->volume = volume < 0 ? 0 : volume > 150 ? 150 : volume;
}

void tvplay_level(const struct tvplay *p, float *l, float *r)
{
    *l = p ? p->lvl_l : 0;
    *r = p ? p->lvl_r : 0;
}

int tvplay_delay_ms(const struct tvplay *p) { return p ? (int)p->delay : 0; }
unsigned tvplay_frames(const struct tvplay *p) { return p ? p->frames : 0; }
double tvplay_audio_seconds(const struct tvplay *p) { return p ? p->audio_bytes / (BYTES_PER_MS * 1000.0) : 0; }

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

double tvplay_heard(const struct tvplay *p)
{
    if (!p)
        return 0;
    if (p->drain_ms && p->pfd < 0)                              /* the player has its last bit: the clock goes on by itself */
        return p->drain_heard + LM_MAX(0.0, (double)(mono_ms() - p->drain_ms) / 1000.0);
    double v = (double)p->audio_bytes / (BYTES_PER_MS * 1000.0) - audio_delay_now(p) / 1000.0;
    return v > 0 ? v : 0;
}

bool tvplay_append(struct tvplay *p, const char *url)
{
    if (!p)
        return false;
    if (!url || !*url) {                                        /* take it back: only while it has not begun */
        if (p->bound)
            return false;
        kill_next(p);
        return true;
    }
    if (p->out_video || !p->drain || p->bound || p->state == TVP_ENDED || p->state == TVP_FAILED || p->drain_ms || p->ff <= 0)
        return false;
    kill_next(p);
    /* start_ffmpeg works on the fields of the one that plays: it is given the next file's for a moment */
    char keep_url[sizeof(p->url)];
    memcpy(keep_url, p->url, sizeof(keep_url));
    pid_t ff = p->ff;
    int vfd = p->vfd, afd = p->afd, efd = p->efd;
    double seek = p->seek;
    snprintf(p->url, sizeof(p->url), "%s", url);
    p->seek = 0;
    char err[128];
    bool ok = start_ffmpeg(p, err, sizeof(err));
    if (ok) {
        p->nff = p->ff;
        p->nafd = p->afd;
        p->nefd = p->efd;
        if (p->vfd >= 0)
            close_fd(&p->vfd);
        snprintf(p->next_url, sizeof(p->next_url), "%s", url);
    }
    memcpy(p->url, keep_url, sizeof(p->url));
    p->ff = ff;
    p->vfd = vfd;
    p->afd = afd;
    p->efd = efd;
    p->seek = seek;
    return ok;
}

int tvplay_segment(const struct tvplay *p, double *start)
{
    if (start)
        *start = p ? p->seg_start : 0;
    return p ? p->seg : 0;
}

bool tvplay_next_pending(const struct tvplay *p) { return p && (p->nff > 0 || p->bound); }

double tvplay_position(const struct tvplay *p)
{
    if (!p || p->info.start <= 0)
        return 0;
    if (p->out_audio && p->audio_bytes > p->audio_base)
        return p->info.start + LM_MAX(0.0, (double)(p->audio_bytes - p->audio_base) / (BYTES_PER_MS * 1000.0) - p->delay / 1000.0);
    if (p->frames > p->frames_base && p->info.fps > 1)
        return p->info.start + (p->frames - p->frames_base) / p->info.fps;
    return 0;
}
