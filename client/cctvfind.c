#include "cctvfind.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "dvrip.h"

/* ---- one try of a login ------------------------------------------------------------------------------------------------- */

struct cctv_try {
    pthread_t thread;
    pthread_mutex_t lock;
    int wake[2];
    struct cctv_entry e;
    bool done, good;
    char msg[240];
};

static void *try_thread(void *ud)
{
    struct cctv_try *t = ud;
    struct dv_session s;
    dv_init(&s);
    char err[200] = "";
    int r = dv_login(&s, t->e.host, t->e.port, t->e.user, t->e.pass, t->wake[0], err, sizeof(err));
    dv_close(&s);
    pthread_mutex_lock(&t->lock);
    t->done = true;
    t->good = r == 0;
    snprintf(t->msg, sizeof(t->msg), "%s", r == 0 ? "It works: the camera let us in." : err[0] ? err : "The connection failed");
    pthread_mutex_unlock(&t->lock);
    return NULL;
}

struct cctv_try *cctv_try_start(const struct cctv_entry *e)
{
    struct cctv_try *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->e = *e;
    pthread_mutex_init(&t->lock, NULL);
    if (pipe2(t->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(t);
        return NULL;
    }
    if (pthread_create(&t->thread, NULL, try_thread, t) != 0) {
        close(t->wake[0]);
        close(t->wake[1]);
        free(t);
        return NULL;
    }
    return t;
}

bool cctv_try_done(struct cctv_try *t, bool *good, char *msg, size_t cap)
{
    pthread_mutex_lock(&t->lock);
    bool done = t->done;
    if (done) {
        *good = t->good;
        snprintf(msg, cap, "%s", t->msg);
    }
    pthread_mutex_unlock(&t->lock);
    return done;
}

void cctv_try_free(struct cctv_try *t)
{
    if (!t)
        return;
    if (write(t->wake[1], "x", 1) < 0) {}
    pthread_join(t->thread, NULL);
    close(t->wake[0]);
    close(t->wake[1]);
    pthread_mutex_destroy(&t->lock);
    explicit_bzero(t->e.pass, sizeof(t->e.pass));
    free(t);
}

/* ---- looking over the network --------------------------------------------------------------------------------------------- */

#define NETS 4
#define AT_ONCE 64
#define ANSWER_MS 2000                      /* (a camera on a weak radio link may take a while) */

struct range {
    uint32_t first, last;                   /* host byte order */
};

struct cctv_scan {
    pthread_t thread;
    pthread_mutex_t lock;
    int wake[2];
    struct cctv_scan_status st;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool private_address(uint32_t a)
{
    return a >> 24 == 10 || a >> 20 == 0xac1 || a >> 16 == 0xc0a8 || a >> 16 == 0xa9fe;
}

/* The usable addresses of the net of `a` with `bits` (24..32) bits. */
static struct range range_of(uint32_t a, int bits)
{
    uint32_t mask = bits >= 32 ? 0xffffffffu : ~(0xffffffffu >> bits);
    struct range r = { a & mask, a | ~mask };
    if (bits < 31) {
        r.first++;
        r.last--;
    }
    return r;
}

static int ranges(struct range *r, int *port, char *msg, size_t cap)
{
    const char *env = getenv("MELLAGUI_CCTV_SCAN");
    if (env && *env) {
        char text[64], junk;
        int a, b, c, d, bits, p = DV_PORT;
        snprintf(text, sizeof(text), "%s", env);
        int k = sscanf(text, "%d.%d.%d.%d/%d:%d%c", &a, &b, &c, &d, &bits, &p, &junk);
        if ((k != 5 && k != 6) || (a | b | c | d) < 0 || a > 255 || b > 255 || c > 255 || d > 255 || bits < 24 || bits > 32 || p < 1 || p > 65535) {
            snprintf(msg, cap, "MELLAGUI_CCTV_SCAN is not understood");
            return 0;
        }
        *port = p;
        r[0] = range_of((uint32_t)a << 24 | (uint32_t)b << 16 | (uint32_t)c << 8 | (uint32_t)d, bits);
        return 1;
    }
    struct ifaddrs *list = NULL;
    int n = 0;
    if (getifaddrs(&list) != 0) {
        snprintf(msg, cap, "The network cannot be looked at: %s", strerror(errno));
        return 0;
    }
    for (struct ifaddrs *i = list; i && n < NETS; i = i->ifa_next) {
        if (!i->ifa_addr || !i->ifa_netmask || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK))
            continue;
        uint32_t a = ntohl(((struct sockaddr_in *)(void *)i->ifa_addr)->sin_addr.s_addr);
        uint32_t m = ntohl(((struct sockaddr_in *)(void *)i->ifa_netmask)->sin_addr.s_addr);
        if (!private_address(a))
            continue;
        int bits = __builtin_popcount(m);
        struct range one = range_of(a, bits < 24 ? 24 : bits);
        int k = 0;
        while (k < n && (r[k].first != one.first || r[k].last != one.last))     /* two ways into the same net: looked at once */
            k++;
        if (k == n)
            r[n++] = one;
    }
    freeifaddrs(list);
    if (!n)
        snprintf(msg, cap, "This computer is on no local network");
    return n;
}

static void found(struct cctv_scan *s, uint32_t a)
{
    char text[16];
    snprintf(text, sizeof(text), "%u.%u.%u.%u", a >> 24, a >> 16 & 255, a >> 8 & 255, a & 255);
    pthread_mutex_lock(&s->lock);
    if (s->st.n < CCTV_FOUND_MAX) {
        int at = s->st.n;
        while (at > 0) {                    /* kept in the order of the addresses */
            struct in_addr o;
            if (inet_pton(AF_INET, s->st.host[at - 1], &o) != 1 || ntohl(o.s_addr) <= a)
                break;
            memcpy(s->st.host[at], s->st.host[at - 1], sizeof(s->st.host[0]));
            at--;
        }
        memcpy(s->st.host[at], text, sizeof(text));
        s->st.n++;
        s->st.serial++;
    }
    pthread_mutex_unlock(&s->lock);
}

/* AT_ONCE addresses side by side. False when the window gave up. */
static bool batch(struct cctv_scan *s, uint32_t first, int n, int port)
{
    struct pollfd p[AT_ONCE + 1];
    int left = 0;
    for (int i = 0; i < n; i++) {
        p[i] = (struct pollfd){ .fd = -1, .events = POLLOUT };
        int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
        if (fd < 0)
            continue;
        struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(first + (uint32_t)i) };
        if (connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0) {
            found(s, first + (uint32_t)i);
            close(fd);
        } else if (errno == EINPROGRESS) {
            p[i].fd = fd;
            left++;
        } else {
            close(fd);
        }
    }
    p[n] = (struct pollfd){ .fd = s->wake[0], .events = POLLIN };
    int64_t until = now_ms() + ANSWER_MS;
    bool on = true;
    while (left > 0 && on) {
        int64_t wait = until - now_ms();
        if (wait <= 0)
            break;
        int k = poll(p, (nfds_t)n + 1, (int)wait);
        if (k < 0 && errno != EINTR)
            break;
        if (k <= 0)
            continue;
        if (p[n].revents)
            on = false;
        for (int i = 0; i < n; i++) {
            if (p[i].fd < 0 || !p[i].revents)
                continue;
            int e = 0;
            socklen_t l = sizeof(e);
            if (getsockopt(p[i].fd, SOL_SOCKET, SO_ERROR, &e, &l) == 0 && e == 0)
                found(s, first + (uint32_t)i);
            close(p[i].fd);
            p[i].fd = -1;
            left--;
        }
    }
    for (int i = 0; i < n; i++)
        if (p[i].fd >= 0)
            close(p[i].fd);
    return on;
}

static void *scan_thread(void *ud)
{
    struct cctv_scan *s = ud;
    struct range r[NETS];
    int port = DV_PORT;
    char msg[160] = "";
    int n = ranges(r, &port, msg, sizeof(msg));
    pthread_mutex_lock(&s->lock);
    s->st.port = port;
    snprintf(s->st.msg, sizeof(s->st.msg), "%s", msg);
    s->st.serial++;
    pthread_mutex_unlock(&s->lock);
    bool on = true;
    for (int i = 0; i < n && on; i++)
        for (uint64_t a = r[i].first; a <= r[i].last && on; a += AT_ONCE) {
            uint64_t k = r[i].last - a + 1;
            on = batch(s, (uint32_t)a, k < AT_ONCE ? (int)k : AT_ONCE, port);
        }
    pthread_mutex_lock(&s->lock);
    s->st.done = true;
    s->st.serial++;
    pthread_mutex_unlock(&s->lock);
    return NULL;
}

struct cctv_scan *cctv_scan_start(void)
{
    struct cctv_scan *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    pthread_mutex_init(&s->lock, NULL);
    s->st.port = DV_PORT;
    if (pipe2(s->wake, O_CLOEXEC | O_NONBLOCK) < 0) {
        free(s);
        return NULL;
    }
    if (pthread_create(&s->thread, NULL, scan_thread, s) != 0) {
        close(s->wake[0]);
        close(s->wake[1]);
        free(s);
        return NULL;
    }
    return s;
}

void cctv_scan_status(struct cctv_scan *s, struct cctv_scan_status *out)
{
    pthread_mutex_lock(&s->lock);
    *out = s->st;
    pthread_mutex_unlock(&s->lock);
}

void cctv_scan_free(struct cctv_scan *s)
{
    if (!s)
        return;
    if (write(s->wake[1], "x", 1) < 0) {}
    pthread_join(s->thread, NULL);
    close(s->wake[0]);
    close(s->wake[1]);
    pthread_mutex_destroy(&s->lock);
    free(s);
}
