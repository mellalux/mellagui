#include "dvrip.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "md5.h"

#define HDR 20
#define WAIT_MS 6000

enum { MSG_LOGIN = 1000, MSG_KEEPALIVE = 1006, MSG_SET = 1040, MSG_GET = 1042, MSG_PTZ = 1400, MSG_MONITOR = 1410, MSG_CLAIM = 1413, MSG_PLAYBACK = 1420,
       MSG_PLAY_CLAIM = 1424, MSG_SUBSCRIBE = 1500, MSG_FILES = 1440, MSG_TALK = 1430, MSG_TALK_DATA = 1432, MSG_TALK_CLAIM = 1434,
       MSG_INFO = 1020, MSG_DO = 1450, MSG_TIME = 1452 };

void dv_hash(const char *password, char out[9])
{
    static const char set[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    uint8_t d[LM_MD5_LEN];
    lm_md5(password, strlen(password), d);
    for (int i = 0; i < 8; i++)
        out[i] = set[(d[2 * i] + d[2 * i + 1]) % 62];
    out[8] = 0;
}

static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static bool append(uint8_t **buf, size_t *len, size_t *cap, const void *data, size_t n)
{
    if (!n)
        return true;
    if (*len + n > *cap) {
        size_t want = *cap ? *cap : 65536;
        while (want < *len + n)
            want *= 2;
        uint8_t *b = realloc(*buf, want);
        if (!b)
            return false;
        *buf = b;
        *cap = want;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    return true;
}

/* ---- frames ----------------------------------------------------------------------------------------------------------- */

/* The frame at p (n bytes there): its whole size, 0 = more bytes are needed, -1 = no frame starts here. */
static long frame_at(const uint8_t *p, size_t n, struct dv_frame *f)
{
    static const uint8_t start[3] = { 0, 0, 1 };
    if (memcmp(p, start, n < 3 ? n : 3))
        return -1;
    if (n < 4)
        return 0;
    size_t head, len;
    memset(f, 0, sizeof(*f));
    switch (p[3]) {
    case 0xfc: case 0xfe:                   /* a key frame: codec, rate, width / 8, height / 8, time, length */
        head = 16;
        if (n < head)
            return 0;
        f->kind = DV_VIDEO_KEY;
        f->codec = p[4] & 0x0f;
        f->w = (p[6] + ((p[4] >> 4) & 3) * 256) * 8;        /* (pictures wider than 2040 carry the high bits beside the codec) */
        f->h = (p[7] + ((p[4] >> 6) & 3) * 256) * 8;
        f->time = le32(p + 8);
        len = le32(p + 12);
        break;
    case 0xfd:
        head = 8;
        if (n < head)
            return 0;
        f->kind = DV_VIDEO;
        len = le32(p + 4);
        break;
    case 0xfa: case 0xf9:
        head = 8;
        if (n < head)
            return 0;
        f->kind = p[3] == 0xfa ? DV_AUDIO : DV_INFO;
        if (p[3] == 0xfa)
            f->codec = p[4];                /* the kind of sound: 14 = G.711 A-law, 8000 samples a second */
        len = (size_t)p[6] | (size_t)p[7] << 8;
        break;
    default:
        return -1;
    }
    if (len > DV_MAX_BODY)
        return -1;
    if (n < head + len)
        return 0;
    f->data = p + head;
    f->len = len;
    return (long)(head + len);
}

bool dv_demux_feed(struct dv_demux *d, const void *data, size_t len, dv_frame_fn fn, void *ud)
{
    if (!append(&d->buf, &d->len, &d->cap, data, len))
        return false;
    size_t at = 0;
    while (at < d->len) {
        struct dv_frame f;
        long n = frame_at(d->buf + at, d->len - at, &f);
        if (n == 0)
            break;
        if (n < 0) {                        /* lost our place: look for the next start */
            at++;
            d->skipped++;
            continue;
        }
        fn(ud, &f);
        at += (size_t)n;
    }
    if (at)
        memmove(d->buf, d->buf + at, d->len - at);
    d->len -= at;
    return true;
}

void dv_demux_free(struct dv_demux *d)
{
    free(d->buf);
    memset(d, 0, sizeof(*d));
}

bool dv_packets_feed(struct dv_packets *p, const void *data, size_t len, dv_packet_fn fn, void *ud)
{
    if (!append(&p->buf, &p->len, &p->cap, data, len))
        return false;
    size_t at = 0;
    while (p->len - at >= HDR) {
        const uint8_t *h = p->buf + at;
        uint32_t n = le32(h + 16);
        if (h[0] != 0xff || n > DV_MAX_BODY)
            return false;
        if (p->len - at < HDR + (size_t)n)
            break;
        fn(ud, h[14] | h[15] << 8, h + HDR, n);
        at += HDR + (size_t)n;
    }
    if (at)
        memmove(p->buf, p->buf + at, p->len - at);
    p->len -= at;
    return true;
}

void dv_packets_free(struct dv_packets *p)
{
    free(p->buf);
    memset(p, 0, sizeof(*p));
}

/* ---- the connection --------------------------------------------------------------------------------------------------- */

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Waits for `events` on fd until the deadline; false when it passes or the caller wakes us. */
static bool wait_fd(int fd, short events, int64_t deadline, int wake_fd)
{
    for (;;) {
        struct pollfd p[2] = { { .fd = fd, .events = events }, { .fd = wake_fd, .events = POLLIN } };
        int64_t left = deadline - now_ms();
        if (left <= 0)
            return false;
        int n = poll(p, wake_fd >= 0 ? 2 : 1, (int)left);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0 || (wake_fd >= 0 && p[1].revents))
            return false;
        return true;
    }
}

static int dial(const char *host, int port, int wake_fd, char *err, size_t errsz)
{
    struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM }, *list = NULL;
    char service[16];
    snprintf(service, sizeof(service), "%d", port);
    int g = getaddrinfo(host, service, &hints, &list);
    if (g) {
        snprintf(err, errsz, "%s: %s", host, gai_strerror(g));
        return -1;
    }
    int fd = -1, e = 0;
    for (struct addrinfo *a = list; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC | SOCK_NONBLOCK, a->ai_protocol);
        if (fd < 0) {
            e = errno;
            continue;
        }
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0)
            break;
        if (errno == EINPROGRESS && wait_fd(fd, POLLOUT, now_ms() + WAIT_MS, wake_fd)) {
            socklen_t l = sizeof(e);
            if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &l) == 0 && e == 0)
                break;
        } else {
            e = errno == EINPROGRESS ? ETIMEDOUT : errno;
        }
        close(fd);
        fd = -1;
    }
    freeaddrinfo(list);
    if (fd < 0)
        snprintf(err, errsz, "cannot connect to %s: %s", host, strerror(e ? e : ETIMEDOUT));
    return fd;
}

/* One message with a body of `n` bytes (as they are: sound goes this way; a command is send_msg's text with a line end). */
static bool send_bin(int fd, uint32_t session, uint32_t seq, int msg, const void *body, size_t n, int wake_fd)
{
    size_t total = HDR + n, done = 0;
    uint8_t *m = calloc(1, total);
    if (!m)
        return false;
    m[0] = 0xff;
    put32(m + 4, session);
    put32(m + 8, seq);
    m[14] = (uint8_t)msg;
    m[15] = (uint8_t)(msg >> 8);
    put32(m + 16, (uint32_t)n);
    memcpy(m + HDR, body, n);
    int64_t deadline = now_ms() + WAIT_MS;
    while (done < total) {
        ssize_t k = send(fd, m + done, total - done, MSG_NOSIGNAL);
        if (k > 0)
            done += (size_t)k;
        else if (!(k < 0 && (errno == EAGAIN || errno == EINTR) && wait_fd(fd, POLLOUT, deadline, wake_fd)))
            break;
    }
    free(m);
    return done == total;
}

static bool send_msg(int fd, uint32_t session, uint32_t seq, int msg, const char *body, int wake_fd)
{
    size_t len = strlen(body);
    char *t = malloc(len + 2);
    if (!t)
        return false;
    memcpy(t, body, len);
    t[len] = '\n';
    t[len + 1] = 0;
    bool ok = send_bin(fd, session, seq, msg, t, len + 2, wake_fd);
    free(t);
    return ok;
}

static bool read_all(int fd, uint8_t *buf, size_t n, int64_t deadline, int wake_fd)
{
    size_t done = 0;
    while (done < n) {
        if (!wait_fd(fd, POLLIN, deadline, wake_fd))
            return false;
        ssize_t k = recv(fd, buf + done, n - done, 0);
        if (k > 0)
            done += (size_t)k;
        else if (!(k < 0 && (errno == EAGAIN || errno == EINTR)))
            return false;
    }
    return true;
}

/* The next message: its id and its text (zeros and the line end taken off), to be freed. NULL when there is none. */
static char *read_text(int fd, int *msg, int wake_fd)
{
    int64_t deadline = now_ms() + WAIT_MS;
    uint8_t h[HDR];
    if (!read_all(fd, h, HDR, deadline, wake_fd))
        return NULL;
    uint32_t n = le32(h + 16);
    if (h[0] != 0xff || n > 1u << 20)
        return NULL;
    uint8_t *body = malloc((size_t)n + 1);
    if (!body || !read_all(fd, body, n, deadline, wake_fd)) {
        free(body);
        return NULL;
    }
    size_t len = n;
    while (len && (body[len - 1] == 0 || body[len - 1] == '\n'))
        len--;
    body[len] = 0;
    if (msg)
        *msg = h[14] | h[15] << 8;
    return (char *)body;
}

/* One answer's JSON (exactly one message is read, so a stream behind it stays in the socket). NULL when there is none. */
static struct json *read_reply(int fd, int wake_fd)
{
    char *t = read_text(fd, NULL, wake_fd);
    struct json *j = t ? json_parse(t) : NULL;
    free(t);
    return j;
}

void dv_init(struct dv_session *s)
{
    memset(s, 0, sizeof(*s));
    s->ctl = s->data = -1;
}

static void quote(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 7 < cap; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c < 0x20) {
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x", c);
        } else {
            out[n++] = (char)c;
        }
    }
    out[n] = 0;
}

int dv_login(struct dv_session *s, const char *host, int port, const char *user, const char *password, int wake_fd, char *err, size_t errsz)
{
    dv_close(s);
    snprintf(s->host, sizeof(s->host), "%s", host);
    s->port = port;
    s->ctl = dial(host, port, wake_fd, err, errsz);
    if (s->ctl < 0)
        return -1;
    char body[512], u[200], hash[9];
    quote(u, sizeof(u), user);
    dv_hash(password, hash);
    snprintf(body, sizeof(body), "{\"EncryptType\":\"MD5\",\"LoginType\":\"DVRIP-Web\",\"UserName\":\"%s\",\"PassWord\":\"%s\"}", u, hash);
    struct json *j = send_msg(s->ctl, 0, s->seq++, MSG_LOGIN, body, wake_fd) ? read_reply(s->ctl, wake_fd) : NULL;
    long long ret = j ? (long long)json_num(j, "Ret", -1) : -1;
    if (ret != 100) {
        if (ret > 0)
            snprintf(err, errsz, "%s (code %lld)", ret == 203 ? "wrong password" : ret == 204 ? "unknown user" : ret == 205 ? "unknown user, or the account is locked" :
                     ret == 206 ? "this computer is blocked by the camera" : "the camera refused the login", ret);
        else
            snprintf(err, errsz, "no answer to the login");
        json_free(j);
        dv_close(s);
        return ret > 0 && ret < 100000 ? (int)ret : -1;
    }
    snprintf(s->idtext, sizeof(s->idtext), "%s", json_str(j, "SessionID", "0x00000000"));
    s->id = (uint32_t)strtoul(s->idtext, NULL, 16);
    long long alive = (long long)json_num(j, "AliveInterval", 30);
    s->alive_s = alive < 4 ? 4 : alive > 300 ? 300 : (int)alive;
    json_free(j);
    /* the id goes back into JSON: only the characters of a hexadecimal number */
    if (strspn(s->idtext, "0123456789abcdefABCDEFx") != strlen(s->idtext))
        snprintf(s->idtext, sizeof(s->idtext), "0x%08x", s->id);
    return 0;
}

int dv_start(struct dv_session *s, bool sub, int wake_fd, char *err, size_t errsz)
{
    if (s->ctl < 0) {
        snprintf(err, errsz, "not logged in");
        return -1;
    }
    s->data = dial(s->host, s->port, wake_fd, err, errsz);
    if (s->data < 0)
        return -1;
    char body[512];
    const char *fmt = "{\"Name\":\"OPMonitor\",\"SessionID\":\"%s\",\"OPMonitor\":{\"Action\":\"%s\",\"Parameter\":"
                      "{\"Channel\":0,\"CombinMode\":\"NONE\",\"StreamType\":\"%s\",\"TransMode\":\"TCP\"}}}";
    const char *type = sub ? "Extra1" : "Main";
    snprintf(body, sizeof(body), fmt, s->idtext, "Claim", type);
    struct json *j = send_msg(s->data, s->id, 0, MSG_CLAIM, body, wake_fd) ? read_reply(s->data, wake_fd) : NULL;
    long long ret = j ? (long long)json_num(j, "Ret", -1) : -1;
    json_free(j);
    if (ret != 100) {
        snprintf(err, errsz, "the camera did not give the %s stream (code %lld)", sub ? "second" : "main", ret);
        return -1;
    }
    snprintf(body, sizeof(body), fmt, s->idtext, "Start", type);
    if (!send_msg(s->ctl, s->id, s->seq++, MSG_MONITOR, body, wake_fd)) {
        snprintf(err, errsz, "the connection was lost");
        return -1;
    }
    return 0;
}

int dv_talk_start(struct dv_session *s, int wake_fd, char *err, size_t errsz)
{
    if (s->ctl < 0) {
        snprintf(err, errsz, "not logged in");
        return -1;
    }
    s->data = dial(s->host, s->port, wake_fd, err, errsz);
    if (s->data < 0)
        return -1;
    char body[512];
    const char *fmt = "{\"Name\":\"OPTalk\",\"SessionID\":\"%s\",\"OPTalk\":{\"Action\":\"%s\",\"AudioFormat\":"
                      "{\"BitRate\":128,\"EncodeType\":\"G711_ALAW\",\"SampleBit\":8,\"SampleRate\":8}}}";
    snprintf(body, sizeof(body), fmt, s->idtext, "Claim");
    struct json *j = send_msg(s->data, s->id, 0, MSG_TALK_CLAIM, body, wake_fd) ? read_reply(s->data, wake_fd) : NULL;
    long long ret = j ? (long long)json_num(j, "Ret", -1) : -1;
    json_free(j);
    if (ret != 100) {
        snprintf(err, errsz, "the camera did not take the sound (code %lld)", ret);
        return -1;
    }
    snprintf(body, sizeof(body), fmt, s->idtext, "Start");
    if (!send_msg(s->ctl, s->id, s->seq++, MSG_TALK, body, wake_fd)) {
        snprintf(err, errsz, "the connection was lost");
        return -1;
    }
    return 0;
}

bool dv_talk_send(struct dv_session *s, const uint8_t *alaw, size_t n, int wake_fd)
{
    if (s->data < 0 || n == 0 || n > 0xffff)
        return false;
    uint8_t *b = malloc(8 + n);
    if (!b)
        return false;
    b[0] = 0; b[1] = 0; b[2] = 1; b[3] = 0xfa;
    b[4] = DV_SOUND_ALAW;
    b[5] = 2;                               /* 8000 samples a second, as in the sound the camera sends */
    b[6] = (uint8_t)n;
    b[7] = (uint8_t)(n >> 8);
    memcpy(b + 8, alaw, n);
    bool ok = send_bin(s->data, s->id, 0, MSG_TALK_DATA, b, 8 + n, wake_fd);
    free(b);
    return ok;
}

void dv_talk_stop(struct dv_session *s, int wake_fd)
{
    if (s->ctl >= 0) {
        char body[512];
        snprintf(body, sizeof(body), "{\"Name\":\"OPTalk\",\"SessionID\":\"%s\",\"OPTalk\":{\"Action\":\"Stop\"}}", s->idtext);
        send_msg(s->ctl, s->id, s->seq++, MSG_TALK, body, wake_fd);
    }
    if (s->data >= 0) {
        close(s->data);
        s->data = -1;
    }
}

int dv_keepalive(struct dv_session *s)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"Name\":\"KeepAlive\",\"SessionID\":\"%s\"}", s->idtext);
    return s->ctl >= 0 && send_msg(s->ctl, s->id, s->seq++, MSG_KEEPALIVE, body, -1) ? 0 : -1;
}

void dv_close(struct dv_session *s)
{
    if (s->data >= 0)
        close(s->data);
    if (s->ctl >= 0)
        close(s->ctl);                      /* (the camera ends the session with the connection) */
    s->ctl = s->data = -1;
    s->seq = 0;
}

/* Sends a command on the first connection and waits for its answer (the id after the command's; other messages are passed over). */
static int ask(struct dv_session *s, int msg, const char *body, char **reply, int wake_fd)
{
    if (reply)
        *reply = NULL;
    if (s->ctl < 0 || !send_msg(s->ctl, s->id, s->seq++, msg, body, wake_fd))
        return -1;
    for (int i = 0; i < 8; i++) {
        int got = 0;
        char *t = read_text(s->ctl, &got, wake_fd);
        if (!t)
            return -1;
        if (got != msg + 1) {
            free(t);
            continue;
        }
        struct json *j = json_parse(t);
        long long ret = j ? (long long)json_num(j, "Ret", -1) : -1;
        json_free(j);
        if (ret == 100 && reply)
            *reply = t;
        else
            free(t);
        return ret == 100 ? 0 : ret > 0 && ret < 100000 ? (int)ret : -1;
    }
    return -1;
}

int dv_ptz(struct dv_session *s, const char *command, int preset, int step, int wake_fd)
{
    char body[640];
    snprintf(body, sizeof(body), "{\"Name\":\"OPPTZControl\",\"SessionID\":\"%s\",\"OPPTZControl\":{\"Command\":\"%s\",\"Parameter\":{\"AUX\":{\"Number\":0,\"Status\":\"On\"},"
             "\"Channel\":0,\"MenuOpts\":\"Enter\",\"POINT\":{\"bottom\":0,\"left\":0,\"right\":0,\"top\":0},\"Pattern\":\"SetBegin\",\"Preset\":%d,\"Step\":%d,\"Tour\":0}}}",
             s->idtext, command, preset, step);
    return ask(s, MSG_PTZ, body, NULL, wake_fd);
}

int dv_config_get(struct dv_session *s, const char *name, char **reply, int wake_fd)
{
    char body[200];
    snprintf(body, sizeof(body), "{\"Name\":\"%s\",\"SessionID\":\"%s\"}", name, s->idtext);
    return ask(s, MSG_GET, body, reply, wake_fd);
}

int dv_config_set(struct dv_session *s, const char *name, const char *value, int wake_fd)
{
    size_t cap = strlen(value) + 2 * strlen(name) + 80;
    char *body = malloc(cap);
    if (!body)
        return -1;
    snprintf(body, cap, "{\"Name\":\"%s\",\"SessionID\":\"%s\",\"%s\":%s}", name, s->idtext, name, value);
    int r = ask(s, MSG_SET, body, NULL, wake_fd);
    free(body);
    return r;
}

int dv_info_get(struct dv_session *s, const char *name, char **reply, int wake_fd)
{
    char body[200];
    snprintf(body, sizeof(body), "{\"Name\":\"%s\",\"SessionID\":\"%s\"}", name, s->idtext);
    return ask(s, !strcmp(name, "OPTimeQuery") ? MSG_TIME : MSG_INFO, body, reply, wake_fd);
}

int dv_command(struct dv_session *s, const char *name, const char *value, int wake_fd)
{
    char body[300];
    if (snprintf(body, sizeof(body), "{\"Name\":\"%s\",\"SessionID\":\"%s\",\"%s\":%s}", name, s->idtext, name, value) >= (int)sizeof(body))
        return -1;
    return ask(s, MSG_DO, body, NULL, wake_fd);
}

/* The end of the JSON value that begins at p (behind it); NULL when it does not end. */
static const char *value_end(const char *p)
{
    int depth = 0;
    bool text = false;
    for (; *p; p++) {
        if (text) {
            if (*p == '\\' && p[1])
                p++;
            else if (*p == '"') {
                text = false;
                if (!depth)
                    return p + 1;
            }
        } else if (*p == '"') {
            text = true;
        } else if (*p == '{' || *p == '[') {
            depth++;
        } else if (*p == '}' || *p == ']') {
            if (--depth <= 0)
                return depth ? NULL : p + 1;
        } else if (!depth && (*p == ',')) {
            return p;
        }
    }
    return NULL;
}

/* Where the value of the member `key` begins, looking from p up to `end` (a text that only looks like the key, as a value, has no colon behind it). */
static const char *member(const char *p, const char *end, const char *key)
{
    size_t n = strlen(key);
    for (; (p = strchr(p, '"')) && p < end; p++) {
        if (strncmp(p + 1, key, n) || p[n + 1] != '"')
            continue;
        const char *q = p + n + 2;
        q += strspn(q, " \t\r\n");
        if (*q != ':')
            continue;
        q++;
        return q + strspn(q, " \t\r\n");
    }
    return NULL;
}

/* The end of any value, also of a number or word that ends its object. */
static const char *any_end(const char *p)
{
    if (*p == '"' || *p == '{' || *p == '[')
        return value_end(p);
    const char *e = p + strcspn(p, ",}] \t\r\n");
    return e > p ? e : NULL;
}

char *dv_config_put(const char *reply, const char *name, const char *key, const char *raw, char *old, size_t oldsz)
{
    const char *v = member(reply, reply + strlen(reply), name), *end = v ? value_end(v) : NULL;
    if (!end)
        return NULL;
    const char *p = v;
    if (*p == '[')                          /* (a setting of every channel: the first) */
        p += 1 + strspn(p + 1, " \t\r\n");
    if (*p++ != '{')
        return NULL;
    size_t kn = strlen(key);
    while (p < end) {                       /* the object's own members only: the same name deeper inside is another thing */
        p += strspn(p, " \t\r\n,");
        if (*p != '"')
            return NULL;
        const char *ke = value_end(p);
        if (!ke)
            return NULL;
        bool mine = (size_t)(ke - p) == kn + 2 && !strncmp(p + 1, key, kn);
        p = ke + strspn(ke, " \t\r\n");
        if (*p++ != ':')
            return NULL;
        p += strspn(p, " \t\r\n");
        const char *e = any_end(p);
        if (!e || e > end)
            return NULL;
        if (mine) {
            if (old)
                snprintf(old, oldsz, "%.*s", (int)(e - p), p);
            if (!raw)
                return strdup("");
            size_t cap = (size_t)(end - v) + strlen(raw) + 1;
            char *out = malloc(cap);
            if (out)
                snprintf(out, cap, "%.*s%s%.*s", (int)(p - v), v, raw, (int)(end - e), e);
            return out;
        }
        p = e;
    }
    return NULL;
}

char *dv_config_change(const char *reply, const char *name, const char *key, const char *to)
{
    const char *v = member(reply, reply + strlen(reply), name), *end = v ? value_end(v) : NULL;
    const char *old = end ? member(v, end, key) : NULL;
    if (!old || old >= end || *old != '"')
        return NULL;
    const char *old_end = value_end(old);
    if (!old_end || old_end > end)
        return NULL;
    size_t cap = (size_t)(end - v) + strlen(to) + 3;
    char *out = malloc(cap);
    if (out)
        snprintf(out, cap, "%.*s\"%s\"%.*s", (int)(old - v), v, to, (int)(end - old_end), old_end);
    return out;
}

int dv_alarm_subscribe(struct dv_session *s, int wake_fd)
{
    char body[96];
    snprintf(body, sizeof(body), "{\"Name\":\"\",\"SessionID\":\"%s\"}", s->idtext);
    return ask(s, MSG_SUBSCRIBE, body, NULL, wake_fd);
}

bool dv_alarm_parse(const char *body, size_t len, char *event, size_t cap, bool *begins)
{
    while (len && (body[len - 1] == 0 || body[len - 1] == '\n'))
        len--;
    char *t = strndup(body, len);
    struct json *j = t ? json_parse(t) : NULL;
    struct json *a = json_get(j, json_str(j, "Name", "AlarmInfo"));
    if (!a)
        a = json_get(j, "AlarmInfo");
    const char *e = json_str(a, "Event", NULL);
    bool ok = e != NULL;
    if (ok) {
        size_t n = 0;
        for (; e[n] && n + 1 < cap; n++)                 /* the name goes on cards: plain letters only */
            event[n] = (unsigned char)e[n] < 0x20 ? ' ' : e[n];
        event[n] = 0;
        *begins = strcmp(json_str(a, "Status", "Start"), "Stop") != 0;
    }
    json_free(j);
    free(t);
    return ok;
}

int dv_files(struct dv_session *s, const char *begin, const char *end, struct dv_file **files, int *n, int max, int wake_fd)
{
    *files = NULL;
    *n = 0;
    char from[20];
    snprintf(from, sizeof(from), "%s", begin);
    int cap = 0;
    for (int page = 0; page < 64 && *n < max; page++) {
        char body[400], f_[44], e_[44];
        quote(f_, sizeof(f_), from);
        quote(e_, sizeof(e_), end);
        snprintf(body, sizeof(body), "{\"Name\":\"OPFileQuery\",\"SessionID\":\"%s\",\"OPFileQuery\":{\"BeginTime\":\"%s\",\"EndTime\":\"%s\",\"Channel\":0,"
                 "\"DriverTypeMask\":\"0x0000FFFF\",\"Event\":\"*\",\"Type\":\"h264\",\"StreamType\":\"0x00000000\"}}", s->idtext, f_, e_);
        char *reply = NULL;
        int r = ask(s, MSG_FILES, body, &reply, wake_fd);
        if (r != 0)
            return *n ? 0 : r;
        struct json *j = json_parse(reply), *list = json_get(j, "OPFileQuery");
        free(reply);
        int got = 0, added = 0;
        for (struct json *i = list ? list->child : NULL; i; i = i->next, got++) {
            struct dv_file f;
            memset(&f, 0, sizeof(f));
            snprintf(f.name, sizeof(f.name), "%s", json_str(i, "FileName", ""));
            snprintf(f.begin, sizeof(f.begin), "%s", json_str(i, "BeginTime", ""));
            snprintf(f.end, sizeof(f.end), "%s", json_str(i, "EndTime", ""));
            f.kb = (uint32_t)strtoul(json_str(i, "FileLength", "0"), NULL, 16);
            if (!f.name[0] || strlen(json_str(i, "FileName", "")) >= sizeof(f.name))
                continue;
            bool have = false;                           /* a page begins with the last file of the one before */
            for (int k = *n - 1; k >= 0 && k >= *n - 80 && !have; k--)
                have = !strcmp((*files)[k].name, f.name);
            if (have || *n >= max)
                continue;
            if (*n == cap) {
                cap = cap ? cap * 2 : 128;
                struct dv_file *q = realloc(*files, (size_t)cap * sizeof(*q));
                if (!q) {
                    json_free(j);
                    return 0;
                }
                *files = q;
            }
            (*files)[(*n)++] = f;
            added++;
        }
        json_free(j);
        if (got < 64 || !added)
            break;
        snprintf(from, sizeof(from), "%s", (*files)[*n - 1].begin);
    }
    return 0;
}

static void play_body(struct dv_session *s, const struct dv_file *f, const char *action, char *body, size_t cap)
{
    char name[420], b[44], e[44];
    quote(name, sizeof(name), f->name);
    quote(b, sizeof(b), f->begin);
    quote(e, sizeof(e), f->end);
    snprintf(body, cap, "{\"Name\":\"OPPlayBack\",\"SessionID\":\"%s\",\"OPPlayBack\":{\"Action\":\"%s\",\"Parameter\":{\"PlayMode\":\"ByName\",\"FileName\":\"%s\","
             "\"StreamType\":0,\"Value\":0,\"TransMode\":\"TCP\",\"Channel\":0},\"StartTime\":\"%s\",\"EndTime\":\"%s\"}}", s->idtext, action, name, b, e);
}

/* Claims the file on a new data connection and starts it. */
static int play_begin(struct dv_session *s, const struct dv_file *f, const char *action, int wake_fd, char *err, size_t errsz)
{
    if (s->data >= 0)
        close(s->data);
    s->data = dial(s->host, s->port, wake_fd, err, errsz);
    if (s->data < 0)
        return -1;
    char body[900];
    play_body(s, f, "Claim", body, sizeof(body));
    struct json *j = send_msg(s->data, s->id, 0, MSG_PLAY_CLAIM, body, wake_fd) ? read_reply(s->data, wake_fd) : NULL;
    long long ret = j ? (long long)json_num(j, "Ret", -1) : -1;
    json_free(j);
    if (ret == 100) {
        play_body(s, f, action, body, sizeof(body));
        ret = ask(s, MSG_PLAYBACK, body, NULL, wake_fd);
        if (ret == 0)
            return 0;
    }
    snprintf(err, errsz, "the camera did not give the file (code %lld)", ret);
    return -1;
}

int dv_play_start(struct dv_session *s, const struct dv_file *f, int wake_fd, char *err, size_t errsz)
{
    return play_begin(s, f, "DownloadStart", wake_fd, err, errsz);
}

int dv_replay_start(struct dv_session *s, const struct dv_file *f, int wake_fd, char *err, size_t errsz)
{
    return play_begin(s, f, "Start", wake_fd, err, errsz);
}

void dv_replay_stop(struct dv_session *s, const struct dv_file *f, int wake_fd)
{
    char body[900];
    play_body(s, f, "Stop", body, sizeof(body));
    ask(s, MSG_PLAYBACK, body, NULL, wake_fd);
    if (s->data >= 0)
        close(s->data);
    s->data = -1;
}

static long long seconds_of(int y, int mo, int d, int h, int mi, int s)
{
    struct tm t = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi, .tm_sec = s };
    return (long long)timegm(&t);
}

long long dv_seconds(uint32_t v)
{
    int mo = (int)(v >> 22 & 15), d = (int)(v >> 17 & 31);
    if (!mo || !d)
        return 0;
    return seconds_of(2000 + (int)(v >> 26), mo, d, (int)(v >> 12 & 31), (int)(v >> 6 & 63), (int)(v & 63));
}

long long dv_seconds_text(const char *text)
{
    int y, mo, d, h, mi, s;
    return sscanf(text, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &s) == 6 ? seconds_of(y, mo, d, h, mi, s) : 0;
}

void dv_play_stop(struct dv_session *s, const struct dv_file *f)
{
    char body[900];
    play_body(s, f, "DownloadStop", body, sizeof(body));
    ask(s, MSG_PLAYBACK, body, NULL, -1);
}
