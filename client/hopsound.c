/* The music and the sounds of Nine Lives: see hopsound.h. */
#include "hopsound.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ---- the tunes: a word is an eighth; a note ("C5", "F#4"), "-" holds the note before, "." is a rest ---- */

struct tune {
    int bpm;
    const char *lead, *bass;
    bool hat;
};

static const struct tune TUNES[HS_TUNES] = {
    [HS_MAP] = { 104,
        "E5 - G5 - C6 - G5 -  A5 - G5 - E5 - - .  F5 - A5 - D6 - A5 -  G5 - F5 - D5 - - . "
        "E5 - G5 - C6 - E6 -  D6 - C6 - A5 - - .  F5 - E5 - D5 - G5 -  C5 - - - - - . . ",
        "C3 - G3 - C3 - G3 -  A2 - E3 - A2 - E3 -  D3 - A3 - D3 - A3 -  G2 - D3 - G2 - D3 - "
        "C3 - G3 - C3 - G3 -  A2 - E3 - A2 - E3 -  F2 - C3 - G2 - D3 -  C3 - G2 - C3 - - . ", false },
    [HS_DAY] = { 148,
        "C5 . E5 G5 . E5 G5 .  A5 . G5 E5 . C5 D5 .  F5 . A5 C6 . A5 C6 .  B5 . A5 G5 . E5 D5 . "
        "C5 . E5 G5 . E5 G5 .  A5 . C6 E6 . D6 C6 .  A5 G5 F5 E5 D5 E5 F5 D5  C5 - G4 . C5 - - . ",
        "C3 . G3 . C3 . G3 .  A2 . E3 . A2 . E3 .  F2 . C3 . F2 . C3 .  G2 . D3 . G2 . D3 . "
        "C3 . G3 . C3 . G3 .  A2 . E3 . A2 . E3 .  F2 . C3 . G2 . D3 .  C3 . G2 . C3 - - . ", true },
    [HS_EVENING] = { 118,
        "A4 - C5 E5 - - D5 C5  D5 - F5 A5 - - G5 F5  E5 - G5 B5 - - A5 G5  A5 - E5 - C5 - - . "
        "A4 - C5 E5 - - D5 C5  D5 - F5 A5 - - C6 A5  B5 - G#5 E5 - B4 D5 -  A4 - - - - - . . ",
        "A2 - E3 - A2 - E3 -  D3 - A3 - D3 - A3 -  E3 - B3 - E3 - B3 -  A2 - E3 - A2 - E3 - "
        "A2 - E3 - A2 - E3 -  D3 - A3 - D3 - A3 -  E2 - B2 - E2 - B2 -  A2 - E3 - A2 - - . ", true },
    [HS_NIGHT] = { 96,
        "D5 - - F5 A5 - - -  G5 - - E5 C5 - - -  A#4 - - D5 F5 - - -  E5 - - C#5 A4 - - - "
        "D5 - - F5 A5 - D6 -  C6 - - G5 E5 - - -  A#5 - A5 - F5 - E5 -  D5 - - - - - . . ",
        "D3 - - - A2 - - -  C3 - - - G2 - - -  A#2 - - - F2 - - -  A2 - - - E2 - - - "
        "D3 - - - A2 - - -  C3 - - - G2 - - -  A#2 - - - A2 - - -  D3 - - - - - . . ", false },
    [HS_BOSS] = { 164,
        "E5 E5 . E5 F5 . E5 .  E5 E5 . E5 G5 . F5 .  A5 A5 . A5 A#5 . A5 .  G5 F5 E5 D5 D#5 . B4 . "
        "E5 E5 . E5 F5 . E5 .  E5 E5 . G5 A#5 . A5 .  C6 B5 A#5 A5 G#5 G5 F#5 F5  E5 - . B4 E5 - . . ",
        "E2 E2 E3 E2 E2 E2 E3 E2  E2 E2 E3 E2 E2 E2 E3 E2  A2 A2 A3 A2 A2 A2 A3 A2  B2 B2 B3 B2 B2 B2 B3 B2 "
        "E2 E2 E3 E2 E2 E2 E3 E2  E2 E2 E3 E2 E2 E2 E3 E2  C3 C3 C4 C3 B2 B2 B3 B2  E2 E2 E3 E2 E2 E2 . . ", true },
    [HS_ROOFS] = { 136,
        "G5 . B5 D6 . B5 A5 G5  A5 . C6 E6 . C6 B5 A5  B5 . D6 G6 . F#6 E6 D6  E6 D6 C6 B5 A5 - - . "
        "G5 . B5 D6 . B5 A5 G5  C6 . E6 G6 . E6 D6 C6  B5 A5 G5 F#5 E5 F#5 A5 F#5  G5 - D5 . G5 - - . ",
        "G2 . D3 . G2 . D3 .  A2 . E3 . A2 . E3 .  G2 . D3 . E3 . B3 .  C3 . G3 . D3 . A3 . "
        "G2 . D3 . G2 . D3 .  C3 . G3 . C3 . G3 .  G2 . D3 . D3 . A3 .  G2 . D3 . G2 - - . ", true },
    [HS_WATER_TUNE] = { 84,
        "F5 - - A5 C6 - - -  A#5 - - D6 F6 - - -  E6 - - C6 A5 - - -  G5 - - A#5 D6 - C6 - "
        "F5 - - A5 C6 - F6 -  D6 - - A#5 G5 - - -  A5 - C6 - E5 - G5 -  F5 - - - - - . . ",
        "F2 - C3 - F3 - C3 -  A#2 - F3 - A#3 - F3 -  A2 - E3 - A3 - E3 -  G2 - D3 - C3 - G3 - "
        "F2 - C3 - F3 - C3 -  G2 - D3 - G3 - D3 -  C3 - G3 - C3 - E3 -  F2 - C3 - F2 - - . ", false },
    [HS_CELLAR] = { 112,
        "C5 . D#5 . G5 . F#5 G5  G#5 . G5 . D#5 . C5 .  F5 . G#5 . C6 . B5 C6  D6 . B5 . G5 . F5 . "
        "C5 . D#5 . G5 . F#5 G5  G#5 . C6 . D#6 . D6 C6  B5 . G5 . F5 . D5 .  C5 - G4 . C5 - . . ",
        "C3 . . C3 G2 . . .  G#2 . . G#2 D#3 . . .  F2 . . F2 C3 . . .  G2 . . G2 D3 . . . "
        "C3 . . C3 G2 . . .  G#2 . . G#2 D#3 . . .  G2 . . G2 B2 . . .  C3 . G2 . C3 - . . ", true },
    [HS_TOM] = { 92,     /* Rooftop Tom: a slow night prowl, a walking bass under a tune with room in it */
        "D5 . . F5 . . A5 .  G#5 A5 - . F5 . D5 .  E5 . . G5 . . A#5 .  A5 - - . . . . . "
        "D5 . . F5 . . A5 .  C6 . A#5 . A5 . F5 .  G5 . E5 . C#5 . E5 .  D5 - - . . . A4 . ",
        "D3 - F3 - G3 - G#3 -  A3 - F3 - E3 - D3 -  C3 - E3 - G3 - A#3 -  A3 - E3 - C#3 - A2 - "
        "D3 - F3 - A3 - F3 -  A#2 - D3 - F3 - A3 -  G2 - A#2 - A2 - C#3 -  D3 - A2 - D3 - - . ", true },
    [HS_CEL1] = { 108,   /* Tom's Cellar: something ticks in the dark */
        "E4 . . G4 . . B4 .  A#4 - . . . . . .  E4 . . G4 . . C5 .  B4 - . . . . . . "
        "E4 . . G4 . . B4 .  D5 . C#5 . C5 . B4 .  A4 . . F#4 . . D#4 .  E4 - - - . . . . ",
        "E2 . E2 . E3 . E2 .  E2 . E2 . A#2 . B2 .  C2 . C2 . C3 . C2 .  B1 . B1 . B2 . B1 . "
        "E2 . E2 . E3 . E2 .  G2 . G2 . G3 . G2 .  A2 . A2 . B2 . B2 .  E2 . E2 . E2 . . . ", true },
    [HS_CEL2] = { 126,   /* the wine vaults: a crooked waltz of a march */
        "A4 . C5 . E5 . D#5 E5  F5 - E5 - C5 - . .  D5 . F5 . A5 . G#5 A5  B5 - G#5 - E5 - . . "
        "A4 . C5 . E5 . A5 .  G5 . F5 . E5 . D5 .  C5 . E5 . B4 . D5 .  A4 - - - . . . . ",
        "A2 . E3 . A2 . E3 .  F2 . C3 . F2 . C3 .  D2 . A2 . D2 . A2 .  E2 . B2 . E2 . B2 . "
        "A2 . E3 . A2 . E3 .  C3 . G3 . B2 . F3 .  A2 . E3 . E2 . B2 .  A2 . E2 . A2 . . . ", true },
    [HS_CEL3] = { 150,   /* the boiler works: pistons */
        "D5 D5 . D5 . F5 . D5  G#5 - G5 - F5 - . .  D5 D5 . D5 . F5 . A5  G#5 - - - . . . . "
        "C5 C5 . C5 . D#5 . C5  F#5 - F5 - D#5 - . .  D5 . F5 . G#5 . C#6 .  D6 - - - . . . . ",
        "D2 D3 D2 D3 D2 D3 D2 D3  D2 D3 D2 D3 G#2 G#3 A2 A3  D2 D3 D2 D3 D2 D3 D2 D3  G#2 G#3 G#2 G#3 A2 A3 A2 A3 "
        "C2 C3 C2 C3 C2 C3 C2 C3  C2 C3 C2 C3 F#2 F#3 G2 G3  D2 D3 D2 D3 G#2 G#3 A2 A3  D2 D3 D2 D3 D2 . . . ", true },
};

#define MAX_WORDS 128

struct part {
    int n;
    int16_t midi[MAX_WORDS];    /* -1 = a rest */
    uint8_t age[MAX_WORDS];     /* eighths since the note began (a held note keeps going) */
};

static struct part g_lead[HS_TUNES], g_bass[HS_TUNES];
static const char *g_bad;

static void read_part(struct part *p, const char *s)
{
    static const int base[7] = { 9, 11, 0, 2, 4, 5, 7 };
    int last = -1, age = 0;
    while (*s) {
        while (*s == ' ')
            s++;
        if (!*s)
            break;
        if (p->n == MAX_WORDS) {
            g_bad = "a tune is too long";
            return;
        }
        if (*s == '.') {
            last = -1;
            age = 0;
            s++;
        } else if (*s == '-') {
            age++;
            s++;
        } else if (*s >= 'A' && *s <= 'G') {
            int semi = base[*s++ - 'A'];
            if (*s == '#') {
                semi++;
                s++;
            }
            if (*s < '0' || *s > '8') {
                g_bad = "a note without its octave";
                return;
            }
            last = (*s++ - '0' + 1) * 12 + semi;
            age = 0;
        } else {
            g_bad = "a word that is no note";
            return;
        }
        p->midi[p->n] = (int16_t)last;
        p->age[p->n++] = (uint8_t)age;
    }
}

static void read_tunes(void)
{
    static bool done;
    if (done)
        return;
    done = true;
    for (int i = 1; i < HS_TUNES; i++) {
        read_part(&g_lead[i], TUNES[i].lead);
        read_part(&g_bass[i], TUNES[i].bass);
        if (!g_bad && (g_lead[i].n != 64 || g_bass[i].n != 64))
            g_bad = "a part is not eight bars";
    }
}

const char *hs_check(void)
{
    read_tunes();
    return g_bad;
}

/* ---- the effects: up to four notes after each other, each gliding from f0 to f1 Hz ---- */

struct note {
    float f0, f1;
    int ms;
    bool noise;
};

static const struct note SFX[HS_SFX][4] = {
    [HS_JUMP] =   { { 260, 620, 130, false } },
    [HS_FISH] =   { { 988, 988, 60, false }, { 1319, 1319, 140, false } },
    [HS_BOX] =    { { 3000, 900, 50, true }, { 330, 520, 110, false } },
    [HS_STOMP] =  { { 2600, 600, 70, true }, { 520, 150, 110, false } },
    [HS_HURT] =   { { 620, 420, 140, false }, { 420, 180, 260, false } },
    [HS_FELL] =   { { 700, 90, 600, false } },
    [HS_POWER] =  { { 523, 523, 90, false }, { 659, 659, 90, false }, { 784, 784, 90, false }, { 1047, 1047, 220, false } },
    [HS_SHRINK] = { { 784, 784, 90, false }, { 587, 587, 90, false }, { 392, 392, 200, false } },
    [HS_POST] =   { { 784, 784, 110, false }, { 1175, 1175, 280, false } },
    [HS_KICK] =   { { 1800, 500, 40, true }, { 200, 340, 90, false } },
    [HS_THROW] =  { { 480, 900, 90, false } },
    [HS_KING] =   { { 1500, 300, 90, true }, { 180, 90, 260, false } },
    [HS_LIFE] =   { { 659, 659, 100, false }, { 784, 784, 100, false }, { 1319, 1319, 100, false }, { 1568, 1568, 260, false } },
    [HS_WON] =    { { 523, 523, 160, false }, { 659, 659, 160, false }, { 784, 784, 160, false }, { 1047, 1047, 620, false } },
    [HS_OVER] =   { { 392, 392, 280, false }, { 330, 330, 280, false }, { 262, 262, 280, false }, { 196, 180, 800, false } },
    [HS_C_CORK] =   { { 4000, 1200, 25, true }, { 420, 110, 90, false } },
    [HS_C_DOUBLE] = { { 3000, 500, 110, true }, { 260, 70, 140, false } },
    [HS_C_CLAW] =   { { 5000, 2000, 70, true } },
    [HS_C_FIZZ] =   { { 300, 900, 60, false }, { 2500, 1500, 120, true } },
    [HS_C_BURST] =  { { 1200, 200, 220, true }, { 140, 50, 260, false } },
    [HS_C_DOOR] =   { { 90, 130, 180, false }, { 130, 80, 200, false } },
    [HS_C_LIFT] =   { { 110, 110, 90, false }, { 165, 165, 90, false }, { 110, 110, 90, false } },
    [HS_C_SQUEAK] = { { 1700, 2600, 60, false }, { 2400, 1500, 80, false } },
    [HS_C_BREAK] =  { { 2400, 400, 90, true }, { 900, 240, 90, false }, { 1400, 200, 160, false } },
    [HS_C_NUT] =    { { 700, 1400, 100, false } },
    [HS_C_BITE] =   { { 3500, 800, 40, true }, { 300, 140, 160, false } },
    [HS_C_ITEM] =   { { 880, 880, 50, false }, { 1175, 1175, 90, false } },
    [HS_C_KEY] =    { { 784, 784, 70, false }, { 988, 988, 70, false }, { 1319, 1319, 70, false }, { 1568, 1568, 180, false } },
};

void hs_mix_init(struct hs_mix *m)
{
    read_tunes();
    memset(m, 0, sizeof(*m));
    m->music = m->sounds = true;
    m->noise = 0x2545f491u;
    for (int i = 0; i < 8; i++)
        m->voice[i].sfx = -1;
}

void hs_mix_tune(struct hs_mix *m, int tune)
{
    if (tune == m->tune)
        return;
    m->tune = tune;
    m->at = 0;
}

void hs_mix_sfx(struct hs_mix *m, int sfx)
{
    if (!m->sounds || sfx < 0 || sfx >= HS_SFX)
        return;
    int slot = 0;
    for (int i = 0; i < 8; i++) {
        if (m->voice[i].sfx < 0) {
            slot = i;
            break;
        }
        if (m->voice[i].at > m->voice[slot].at)
            slot = i;
    }
    m->voice[slot] = (struct hs_voice){ .sfx = sfx, .noise = 0x9e3779b9u };
}

static uint32_t roll(uint32_t *s)
{
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}

static uint32_t phase_step(double hz) { return (uint32_t)(hz * 4294967296.0 / HS_RATE); }
static double midi_hz(int m) { return 440.0 * pow(2.0, (m - 69) / 12.0); }

static int music_sample(struct hs_mix *m)
{
    if (!m->music || m->tune <= HS_QUIET || m->tune >= HS_TUNES)
        return 0;
    const struct tune *t = &TUNES[m->tune];
    int eighth = HS_RATE * 30 / t->bpm;
    int64_t pos = m->at++ % ((int64_t)eighth * 64);
    int w = (int)(pos / eighth), in = (int)(pos % eighth), out = 0;
    const struct part *l = &g_lead[m->tune], *b = &g_bass[m->tune];
    if (l->midi[w] >= 0) {
        int age = l->age[w] * eighth + in;
        int amp = 2600 - (age < HS_RATE ? age * 1500 / HS_RATE : 1500);
        if (age < 80)
            amp = amp * age / 80;
        m->lead_ph += phase_step(midi_hz(l->midi[w]));
        out += m->lead_ph < 0x50000000u ? amp : -amp * 5 / 11;
    }
    if (b->midi[w] >= 0) {
        int age = b->age[w] * eighth + in;
        m->bass_ph += phase_step(midi_hz(b->midi[w]));
        int tri = (int)(m->bass_ph >> 16);
        tri = (tri < 32768 ? tri : 65535 - tri) - 16384;
        int amp = age < 80 ? age * 256 / 80 : 256;
        out += tri * amp / 1100;
    }
    if (t->hat && in < HS_RATE / 40)
        out += ((int)(roll(&m->noise) >> 20) - 2048) * (HS_RATE / 40 - in) / (HS_RATE / 40) / (w & 1 ? 3 : 2);
    return out;
}

static int voice_sample(struct hs_voice *v)
{
    int64_t at = v->at++;
    for (int k = 0; k < 4; k++) {
        const struct note *n = &SFX[v->sfx][k];
        if (!n->ms)
            break;
        int64_t len = (int64_t)n->ms * HS_RATE / 1000;
        if (at >= len) {
            at -= len;
            continue;
        }
        double u = (double)at / (double)len;
        double env = (at < 60 ? at / 60.0 : 1.0) * (1.0 - u * u);
        v->phase += phase_step(n->f0 + (n->f1 - n->f0) * u);
        int s;
        if (n->noise)
            s = (int)(roll(&v->noise) >> 19) - 4096;
        else
            s = v->phase < 0x80000000u ? 3600 : -3600;
        return (int)(s * env);
    }
    v->sfx = -1;
    return 0;
}

void hs_mix_render(struct hs_mix *m, int16_t *out, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int s = music_sample(m);
        for (int k = 0; k < 8; k++)
            if (m->voice[k].sfx >= 0)
                s += voice_sample(&m->voice[k]);
        out[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : s);
    }
}

/* ---- the thread and the player ---- */

static pthread_t g_thread;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_wake = PTHREAD_COND_INITIALIZER;
static struct hs_mix g_mix;
static bool g_running, g_quit, g_active;

static pid_t player_start(int *fd)
{
    const char *own = getenv("MELLAGUI_HOP_PLAYER");
    if (own && !strcmp(own, "none"))
        return -1;
    int p[2];
    if (pipe2(p, O_CLOEXEC) < 0)
        return -1;
    fcntl(p[1], F_SETPIPE_SZ, 4096);
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[0], 0);
        if (own && *own)
            execlp(own, own, (char *)NULL);
        execlp("pw-cat", "pw-cat", "--playback", "--raw", "--format=s16", "--rate=22050", "--channels=1", "--latency=50ms", "-", (char *)NULL);
        execlp("paplay", "paplay", "--raw", "--format=s16le", "--rate=22050", "--channels=1", "--latency-msec=50", (char *)NULL);
        execlp("aplay", "aplay", "-q", "-t", "raw", "-f", "S16_LE", "-r", "22050", "-c", "1", (char *)NULL);
        _exit(127);
    }
    close(p[0]);
    if (pid < 0) {
        close(p[1]);
        return -1;
    }
    *fd = p[1];
    return pid;
}

static void player_stop(pid_t *pid, int *fd)
{
    if (*pid <= 0)
        return;
    close(*fd);
    kill(*pid, SIGTERM);
    while (waitpid(*pid, NULL, 0) < 0 && errno == EINTR)
        ;
    *pid = -1;
    *fd = -1;
}

static int64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void *run(void *arg)
{
    (void)arg;
    pid_t pid = -1;
    int fd = -1;
    int64_t began = 0, written = 0, retry = 0;
    int16_t buf[256];
    pthread_mutex_lock(&g_lock);
    while (!g_quit) {
        if (!g_active || (!g_mix.music && !g_mix.sounds)) {
            pthread_mutex_unlock(&g_lock);
            player_stop(&pid, &fd);
            pthread_mutex_lock(&g_lock);
            for (int i = 0; i < 8; i++)
                g_mix.voice[i].sfx = -1;
            if (!g_quit && (!g_active || (!g_mix.music && !g_mix.sounds)))
                pthread_cond_wait(&g_wake, &g_lock);
            continue;
        }
        hs_mix_render(&g_mix, buf, 256);
        pthread_mutex_unlock(&g_lock);
        if (pid <= 0 && now_us() >= retry) {
            pid = player_start(&fd);
            began = now_us();
            written = 0;
            retry = began + 5000000;            /* a player that will not stay is not started in a loop */
        }
        if (pid > 0 && write(fd, buf, sizeof(buf)) != (ssize_t)sizeof(buf))
            player_stop(&pid, &fd);
        if (pid > 0) {
            written += 256;
            int64_t ahead = written * 1000000 / HS_RATE - (now_us() - began) - 60000;
            if (ahead > 0)
                usleep((useconds_t)ahead);
            else if (ahead < -500000) {         /* the machine slept or stalled: no rush to catch up */
                began = now_us();
                written = 0;
            }
        } else {
            usleep(50000);
        }
        pthread_mutex_lock(&g_lock);
    }
    pthread_mutex_unlock(&g_lock);
    player_stop(&pid, &fd);
    return NULL;
}

void hs_open(void)
{
    if (g_running)
        return;
    hs_mix_init(&g_mix);
    g_quit = g_active = false;
    g_running = pthread_create(&g_thread, NULL, run, NULL) == 0;
}

void hs_close(void)
{
    if (!g_running)
        return;
    pthread_mutex_lock(&g_lock);
    g_quit = true;
    pthread_cond_signal(&g_wake);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_thread, NULL);
    g_running = false;
}

void hs_set(bool music, bool sounds, bool active)
{
    if (!g_running)
        return;
    pthread_mutex_lock(&g_lock);
    g_mix.music = music;
    g_mix.sounds = sounds;
    g_active = active;
    pthread_cond_signal(&g_wake);
    pthread_mutex_unlock(&g_lock);
}

void hs_tune(int tune)
{
    if (!g_running)
        return;
    pthread_mutex_lock(&g_lock);
    hs_mix_tune(&g_mix, tune);
    pthread_mutex_unlock(&g_lock);
}

void hs_play(int sfx)
{
    if (!g_running)
        return;
    pthread_mutex_lock(&g_lock);
    if (g_active)
        hs_mix_sfx(&g_mix, sfx);
    pthread_mutex_unlock(&g_lock);
}
