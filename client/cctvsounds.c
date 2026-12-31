#include "cctvsounds.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "meow.h"
#include "../src/lang.h"

static const char *const BUILTIN[CCTV_SOUND_BUILTIN] = { N_("Meow"), N_("Kiss-kiss"), N_("Bell"), N_("Whistle"), N_("Siren") };

static bool is_sound_name(const char *name)
{
    static const char *const EXT[] = { ".wav", ".mp3", ".ogg", ".oga", ".opus", ".flac", ".m4a", ".aac", ".wma", ".webm" };
    const char *dot = strrchr(name, '.');
    if (name[0] == '.' || !dot)
        return false;
    for (size_t i = 0; i < sizeof(EXT) / sizeof(EXT[0]); i++)
        if (!strcasecmp(dot, EXT[i]))
            return true;
    return false;
}

static int by_name(const void *a, const void *b)
{
    return strcasecmp(((const struct cctv_sound *)a)->path, ((const struct cctv_sound *)b)->path);
}

void cctv_sounds_dir(const char *conf_path, char *out, size_t cap)
{
    const char *e = getenv("MELLAGUI_CCTV_SOUNDS"), *slash = strrchr(conf_path, '/');
    if (e && *e)
        snprintf(out, cap, "%s", e);
    else
        snprintf(out, cap, "%.*scctv-sounds", slash ? (int)(slash - conf_path + 1) : 0, conf_path);
}

int cctv_sounds_list(const char *dir, struct cctv_sound *out, int max)
{
    int n = 0;
    if (max > CCTV_SOUNDS_MAX)
        max = CCTV_SOUNDS_MAX;
    for (int k = 0; k < CCTV_SOUND_BUILTIN && n < max; k++, n++) {
        memset(&out[n], 0, sizeof(out[n]));
        out[n].kind = k;
        snprintf(out[n].name, sizeof(out[n].name), "%s", BUILTIN[k]);
    }
    DIR *d = dir ? opendir(dir) : NULL;
    if (!d)
        return n;
    struct cctv_sound found[64];
    int nf = 0;
    for (struct dirent *e; nf < 64 && (e = readdir(d));) {
        if (!is_sound_name(e->d_name))
            continue;
        struct cctv_sound *s = &found[nf];
        memset(s, 0, sizeof(*s));
        s->kind = CCTV_SOUND_FILE;
        struct stat st;
        if (snprintf(s->path, sizeof(s->path), "%s/%s", dir, e->d_name) >= (int)sizeof(s->path) || stat(s->path, &st) != 0 || !S_ISREG(st.st_mode))
            continue;
        int len = (int)(strrchr(e->d_name, '.') - e->d_name);
        if (len > (int)sizeof(s->name) - 1)
            len = (int)sizeof(s->name) - 1;
        while (len > 0 && ((unsigned char)e->d_name[len] & 0xc0) == 0x80)    /* (not in the middle of a letter) */
            len--;
        memcpy(s->name, e->d_name, (size_t)len);
        nf++;
    }
    closedir(d);
    qsort(found, (size_t)nf, sizeof(found[0]), by_name);
    for (int i = 0; i < nf && n < max; i++)
        out[n++] = found[i];
    return n;
}

/* ---- the sounds made in code ---- */

struct tone {
    int16_t *p;
    size_t n, cap;
};

static void add(struct tone *t, double v)
{
    if (t->n < t->cap)
        t->p[t->n++] = (int16_t)(v > 32000 ? 32000 : v < -32000 ? -32000 : v);
}

static void silence(struct tone *t, double secs)
{
    for (int i = 0; i < (int)(secs * CCTV_SOUND_RATE); i++)
        add(t, 0);
}

/* A sine that goes from `f0` to `f1` Hz, fading in quickly and out at the end (or dying away like a bell). */
static void sweep(struct tone *t, double secs, double f0, double f1, double amp, double decay)
{
    int n = (int)(secs * CCTV_SOUND_RATE);
    double ph = 0;
    for (int i = 0; i < n; i++) {
        double x = (double)i / n, f = f0 + (f1 - f0) * x;
        double env = i < 40 ? i / 40.0 : 1;
        env *= decay > 0 ? exp(-decay * x) : x > 0.85 ? (1 - x) / 0.15 : 1;
        add(t, amp * env * sin(ph));
        ph += 2 * M_PI * f / CCTV_SOUND_RATE;
    }
}

static void made(struct tone *t, int kind)
{
    if (kind == CCTV_SOUND_KISS) {                          /* the sharp squeaks one calls a cat with */
        for (int k = 0; k < 5; k++) {
            sweep(t, 0.07, 1500, 3200, 14000, 0);
            silence(t, k == 1 ? 0.35 : 0.09);
        }
    } else if (kind == CCTV_SOUND_BELL) {                   /* ding - dong, twice */
        for (int k = 0; k < 2; k++) {
            sweep(t, 0.6, 659, 659, 15000, 4);
            sweep(t, 0.9, 523, 523, 15000, 4);
            silence(t, 0.2);
        }
    } else if (kind == CCTV_SOUND_WHISTLE) {                /* two notes up, one up and down */
        sweep(t, 0.35, 1100, 2200, 13000, 0);
        silence(t, 0.12);
        sweep(t, 0.2, 1100, 2000, 13000, 0);
        sweep(t, 0.35, 2000, 1000, 13000, 0);
    } else {                                                /* the siren */
        for (int k = 0; k < 4; k++) {
            sweep(t, 0.45, 600, 1400, 16000, 0);
            sweep(t, 0.45, 1400, 600, 16000, 0);
        }
    }
}

static int16_t *meow(size_t *n)
{
    int16_t *hi = malloc(LM_MEOW_MAX * sizeof(*hi));
    int16_t *out = malloc(3 * CCTV_SOUND_RATE * 2 * sizeof(*out));
    if (!hi || !out) {
        free(hi);
        free(out);
        return NULL;
    }
    static unsigned seed;
    size_t got = lm_meow_render(hi, LM_MEOW_MAX, (uint32_t)getpid() + ++seed);      /* (each a little different) */
    long sum = 0, cnt = 0, phase = 0;
    size_t o = 0;
    for (size_t i = 0; i < got && o < 3 * CCTV_SOUND_RATE; i++) {                   /* down to the camera's rate */
        sum += hi[i];
        cnt++;
        phase += CCTV_SOUND_RATE;
        if (phase >= LM_MEOW_RATE) {
            phase -= LM_MEOW_RATE;
            out[o++] = (int16_t)(sum / cnt);
            sum = cnt = 0;
        }
    }
    free(hi);
    *n = o;
    return out;
}

/* ---- a file, through ffmpeg ---- */

static int16_t *decode(const char *path, const char *ffmpeg, int wake_fd, size_t *n, char *err, size_t errsz)
{
    size_t cap = (size_t)CCTV_SOUND_MAX_S * CCTV_SOUND_RATE * 2, len = 0;
    uint8_t *buf = malloc(cap);
    char in[560], limit[16];
    snprintf(in, sizeof(in), "file:%s", path);
    snprintf(limit, sizeof(limit), "%d", CCTV_SOUND_MAX_S);
    int out[2];
    if (!buf || !ffmpeg || pipe2(out, O_CLOEXEC) < 0) {
        snprintf(err, errsz, ffmpeg ? tr("The sound could not be read") : tr("A sound file needs ffmpeg"));
        free(buf);
        return NULL;
    }
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        dup2(out[1], 1);
        execl(ffmpeg, ffmpeg, "-hide_banner", "-loglevel", "quiet", "-nostdin", "-i", in, "-t", limit, "-vn", "-sn", "-ac", "1", "-ar", "8000",
              "-f", "s16le", "pipe:1", (char *)NULL);
        _exit(127);
    }
    close(out[1]);
    bool gave_up = pid < 0;
    while (!gave_up && len < cap) {
        struct pollfd p[2] = { { .fd = out[0], .events = POLLIN }, { .fd = wake_fd, .events = POLLIN } };
        int r = poll(p, 2, 10000);
        if (r < 0 && errno == EINTR)
            continue;
        if (r <= 0 || (p[1].revents & POLLIN)) {
            gave_up = true;
            break;
        }
        ssize_t k = read(out[0], buf + len, cap - len);
        if (k <= 0)
            break;
        len += (size_t)k;
    }
    close(out[0]);
    if (pid > 0) {
        kill(pid, SIGKILL);                     /* (it has ended already unless we stopped reading) */
        waitpid(pid, NULL, 0);
    }
    if (gave_up || len < 2) {
        snprintf(err, errsz, tr("That file holds no sound that can be read"));
        free(buf);
        return NULL;
    }
    *n = len / 2;
    return (int16_t *)(void *)buf;              /* (this machine and ffmpeg's s16le agree) */
}

int16_t *cctv_sound_load(const struct cctv_sound *s, const char *ffmpeg, int wake_fd, size_t *n, char *err, size_t errsz)
{
    *n = 0;
    if (s->kind == CCTV_SOUND_FILE)
        return decode(s->path, ffmpeg, wake_fd, n, err, errsz);
    int16_t *p;
    if (s->kind == CCTV_SOUND_MEOW) {
        p = meow(n);
    } else {
        struct tone t = { .cap = 10 * CCTV_SOUND_RATE };
        t.p = p = malloc(t.cap * sizeof(*p));
        if (p) {
            made(&t, s->kind);
            *n = t.n;
        }
    }
    if (!p)
        snprintf(err, errsz, tr("out of memory"));
    return p;
}
