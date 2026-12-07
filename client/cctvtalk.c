#include "cctvtalk.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "audiocap.h"
#include "dvrip.h"
#include "ffpipe.h"

#define CHUNK 320                       /* samples of one message: 40 ms */
#define CAMERA_RATE 8000

struct cctv_talk {
    pthread_t thread;
    pthread_mutex_t lock;
    int wake[2];
    char host[128], user[64], pass[96];
    int port;
    struct cctv_talk_state st;          /* under the lock */
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* G.711 A-law of one 16 bit sample. */
static uint8_t alaw(int pcm)
{
    int mask = 0xd5;
    if (pcm < 0) {
        mask = 0x55;
        pcm = -pcm - 1;
    }
    if (pcm > 32767)
        pcm = 32767;
    int seg = 0;
    for (int t = pcm >> 8; t; t >>= 1)
        seg++;
    if (seg > 7)
        seg = 7;
    return (uint8_t)(((seg << 4) | (seg < 2 ? (pcm >> 4) & 15 : (pcm >> (seg + 3)) & 15)) ^ mask);
}

static void finish(struct cctv_talk *t, bool failed, const char *msg)
{
    pthread_mutex_lock(&t->lock);
    t->st.state = CCTV_TALK_ENDED;
    t->st.failed = failed;
    t->st.level = 0;
    if (msg)
        snprintf(t->st.msg, sizeof(t->st.msg), "%s", msg);
    pthread_mutex_unlock(&t->lock);
}

static bool quitting(struct cctv_talk *t)
{
    struct pollfd p = { .fd = t->wake[0], .events = POLLIN };
    return poll(&p, 1, 0) > 0;
}

static void *talk_thread(void *ud)
{
    struct cctv_talk *t = ud;
    char err[160] = "";
    struct audiocap *cap = audiocap_start(NULL, ffpipe_audio_source(true), err, sizeof(err));
    if (!cap) {
        finish(t, true, !err[0] || !strcmp(err, "no sound source") ? "There is no microphone to use (the input is off in the settings?)" : err);
        return NULL;
    }
    struct dv_session s;
    dv_init(&s);
    int r = dv_login(&s, t->host, t->port, t->user, t->pass, t->wake[0], err, sizeof(err));
    if (r == 0 && dv_talk_start(&s, t->wake[0], err, sizeof(err)) != 0)
        r = -1;
    if (r != 0) {
        audiocap_stop(cap);
        dv_close(&s);
        finish(t, !quitting(t), err[0] ? err : "The camera did not answer");
        return NULL;
    }
    pthread_mutex_lock(&t->lock);
    t->st.state = CCTV_TALK_ON;
    pthread_mutex_unlock(&t->lock);

    int64_t begin = now_ms(), alive = begin + s.alive_s * 500;
    uint8_t out[CHUNK];
    size_t have = 0;
    long sum = 0, cnt = 0, phase = 0;
    int peak = 0;
    bool failed = false, heard = false;
    const char *why = NULL;
    for (;;) {
        struct pollfd p[2] = { { .fd = t->wake[0], .events = POLLIN }, { .fd = s.ctl, .events = POLLIN } };
        poll(p, 2, 15);
        if (p[0].revents & POLLIN)
            break;
        if (p[1].revents & (POLLIN | POLLHUP | POLLERR)) {     /* the answers to the commands are of no use: read and throw away */
            char junk[1024];
            ssize_t k = recv(s.ctl, junk, sizeof(junk), MSG_DONTWAIT);
            if (k == 0) {
                failed = true;
                why = "The camera ended the connection";
                break;
            }
        }
        int16_t pcm[1024 * AUDIOCAP_CHANNELS];
        size_t frames = audiocap_read(cap, pcm, 1024);
        heard |= frames > 0;
        for (size_t i = 0; i < frames; i++) {
            int m = (pcm[2 * i] + pcm[2 * i + 1]) / 2;
            sum += m;
            cnt++;
            if (abs(m) > peak)
                peak = abs(m);
            phase += CAMERA_RATE;
            if (phase >= AUDIOCAP_RATE) {                      /* one sample of the camera's rate: the mean of the ones that went by */
                phase -= AUDIOCAP_RATE;
                out[have++] = alaw((int)(sum / cnt));
                sum = cnt = 0;
                if (have == CHUNK) {
                    if (!dv_talk_send(&s, out, have, t->wake[0])) {
                        failed = !quitting(t);
                        why = "The sound could not be sent to the camera";
                        break;
                    }
                    have = 0;
                }
            }
        }
        if (why)
            break;
        if (frames) {
            pthread_mutex_lock(&t->lock);
            t->st.level = peak * 100 / 12000 > 100 ? 100 : peak * 100 / 12000;
            pthread_mutex_unlock(&t->lock);
            peak = 0;
        }
        int64_t now = now_ms();
        if (now >= alive) {
            alive = now + s.alive_s * 500;
            if (dv_keepalive(&s) < 0) {
                failed = true;
                why = "The camera ended the connection";
                break;
            }
        }
        if (!heard && now - begin >= 3000) {                   /* a microphone gives sound all the time, a silent one's source gives none */
            failed = true;
            why = "No sound comes from the microphone (is one connected and chosen as the input?)";
            break;
        }
        if (now - begin >= CCTV_TALK_MAX_MS) {
            why = "The microphone was switched off after 5 minutes";
            break;
        }
    }
    audiocap_stop(cap);
    dv_talk_stop(&s, -1);
    dv_close(&s);
    finish(t, failed, why);
    return NULL;
}

struct cctv_talk *cctv_talk_start(const struct cctv_target *target)
{
    struct cctv_talk *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    snprintf(t->host, sizeof(t->host), "%s", target->host);
    snprintf(t->user, sizeof(t->user), "%s", target->user);
    snprintf(t->pass, sizeof(t->pass), "%s", target->password);
    t->port = target->port;
    t->st.state = CCTV_TALK_STARTING;
    pthread_mutex_init(&t->lock, NULL);
    if (pipe2(t->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(t);
        return NULL;
    }
    if (pthread_create(&t->thread, NULL, talk_thread, t) != 0) {
        close(t->wake[0]);
        close(t->wake[1]);
        free(t);
        return NULL;
    }
    return t;
}

void cctv_talk_state(struct cctv_talk *t, struct cctv_talk_state *out)
{
    pthread_mutex_lock(&t->lock);
    *out = t->st;
    pthread_mutex_unlock(&t->lock);
}

void cctv_talk_free(struct cctv_talk *t)
{
    if (!t)
        return;
    if (write(t->wake[1], "x", 1) < 0) {}
    pthread_join(t->thread, NULL);
    close(t->wake[0]);
    close(t->wake[1]);
    pthread_mutex_destroy(&t->lock);
    free(t);
}
