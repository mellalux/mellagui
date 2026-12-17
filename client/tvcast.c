/* Google Cast for mellagui-tv: see tvcast.h. */
#include "tvcast.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "util.h"

#define NS "urn:x-cast:com.google.cast."
#define NS_CONN NS "tp.connection"
#define NS_BEAT NS "tp.heartbeat"
#define NS_RECV NS "receiver"
#define NS_MEDIA NS "media"
#define APP_ID "CC1AD845"               /* the Default Media Receiver */
#define RECEIVER "receiver-0"

#define PING_MS 5000
#define SILENT_MS 20000                 /* nothing heard for this long: the line is dead */
#define START_MS 40000                  /* a stream that does not play in this time does not play */
#define VOLUME_MS 120                   /* a dragged slider sends the volume this often at most */
#define MSG_MAX (1 << 20)

static int64_t clock_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ================================================================ looking for the devices ================================================================ */

/* a name from the network goes into menus: no control characters, no leading mark of a menu entry */
static void clean_name(char *s)
{
    for (char *p = s; *p; p++)
        if ((unsigned char)*p < 32 || *p == 127)
            *p = ' ';
    while (*s == '~' || *s == '*' || *s == ' ')
        memmove(s, s + 1, strlen(s));
}

static int tcp_start(uint32_t host, int port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port), .sin_addr.s_addr = htonl(host) };
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) < 0 && errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    return fd;
}

/* (in the search's child: waiting is fine) */
static void ask_name(uint32_t host, const char *ip, char *out, size_t n)
{
    snprintf(out, n, "%s", ip);
    int fd = tcp_start(host, 8008);
    if (fd < 0)
        return;
    struct pollfd p = { .fd = fd, .events = POLLOUT };
    char req[160], buf[16384];
    int rn = snprintf(req, sizeof(req), "GET /setup/eureka_info HTTP/1.1\r\nHost: %s:8008\r\nConnection: close\r\n\r\n", ip);
    if (poll(&p, 1, 1500) == 1 && send(fd, req, (size_t)rn, MSG_NOSIGNAL) == rn) {
        size_t got = 0;
        int64_t end = clock_ms() + 2500;
        p.events = POLLIN;
        while (got < sizeof(buf) - 1 && clock_ms() < end && poll(&p, 1, (int)LM_MAX(1, end - clock_ms())) == 1) {
            ssize_t r = read(fd, buf + got, sizeof(buf) - 1 - got);
            if (r <= 0)
                break;
            got += (size_t)r;
            buf[got] = 0;                                   /* (it may keep the line open: the answer's own length says when it is whole) */
            char *h = strstr(buf, "\r\n\r\n"), *cl = strcasestr(buf, "\r\nContent-Length:");
            if (h && cl && cl < h && got >= (size_t)(h + 4 - buf) + strtoul(cl + 17, NULL, 10))
                break;
        }
        buf[got] = 0;
        char *body = strstr(buf, "\r\n\r\n");
        struct json *j = body ? json_parse(body + 4) : NULL;
        const char *name = json_str(j, "name", "");
        if (name[0]) {
            snprintf(out, n, "%s", name);
            clean_name(out);
            if (!out[0])
                snprintf(out, n, "%s", ip);
        }
        json_free(j);
    }
    close(fd);
}

static void scan(int out)
{
    uint32_t nets[4], self[4];
    int nnets = 0;
    struct ifaddrs *all = NULL;
    if (getifaddrs(&all) < 0)
        return;
    for (struct ifaddrs *i = all; i && nnets < 4; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || i->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT))
            continue;
        const char *d = i->ifa_name;
        if (!strncmp(d, "docker", 6) || !strncmp(d, "br-", 3) || !strncmp(d, "veth", 4) || !strncmp(d, "virbr", 5))
            continue;
        uint32_t a = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        if (a >> 24 != 10 && a >> 20 != 0xac1 && a >> 16 != 0xc0a8)        /* a home network's addresses only */
            continue;
        bool seen = false;
        for (int k = 0; k < nnets; k++)
            seen |= nets[k] == (a & 0xffffff00u);
        if (!seen) {
            self[nnets] = a;
            nets[nnets++] = a & 0xffffff00u;
        }
    }
    freeifaddrs(all);
    int found = 0;
    for (int k = 0; k < nnets; k++) {
        struct pollfd p[254];
        int left = 0;
        for (int h = 0; h < 254; h++) {
            uint32_t host = nets[k] | (uint32_t)(h + 1);
            p[h] = (struct pollfd){ .fd = host == self[k] ? -1 : tcp_start(host, 8009), .events = POLLOUT };
            left += p[h].fd >= 0;
        }
        int64_t end = clock_ms() + 1500;
        while (left > 0 && clock_ms() < end) {
            if (poll(p, 254, (int)LM_MAX(1, end - clock_ms())) <= 0)
                continue;
            for (int h = 0; h < 254; h++) {
                if (p[h].fd < 0 || !p[h].revents)
                    continue;
                int err = 0;
                socklen_t el = sizeof(err);
                bool open = getsockopt(p[h].fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && !err && !(p[h].revents & (POLLERR | POLLHUP));
                close(p[h].fd);
                p[h].fd = -1;
                left--;
                if (!open || found >= TVCAST_DEVS)
                    continue;
                uint32_t host = nets[k] | (uint32_t)(h + 1);
                char ip[16], name[96], line[160];
                snprintf(ip, sizeof(ip), "%u.%u.%u.%u", host >> 24, host >> 16 & 255, host >> 8 & 255, host & 255);
                ask_name(host, ip, name, sizeof(name));
                int ln = snprintf(line, sizeof(line), "%s\t8009\t%s\n", ip, name);
                if (write(out, line, (size_t)ln) == ln)
                    found++;
            }
        }
        for (int h = 0; h < 254; h++)
            if (p[h].fd >= 0)
                close(p[h].fd);
    }
}

bool tvcast_find_start(struct tvcast_find *f)
{
    if (f->pid)
        return true;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        close(fds[0]);
        const char *file = getenv("MELLAGUI_TV_CAST_DEVICES");
        if (file && *file) {
            char buf[2048];
            int in = open(file, O_RDONLY);
            ssize_t r = in >= 0 ? read(in, buf, sizeof(buf)) : -1;
            if (r > 0 && write(fds[1], buf, (size_t)r) != r)
                _exit(1);
        } else {
            scan(fds[1]);
        }
        _exit(0);
    }
    close(fds[1]);
    fcntl(fds[0], F_SETFL, O_NONBLOCK);
    f->pid = pid;
    f->fd = fds[0];
    f->len = 0;
    return true;
}

void tvcast_find_cancel(struct tvcast_find *f)
{
    if (!f->pid)
        return;
    kill(f->pid, SIGKILL);
    waitpid(f->pid, NULL, 0);
    close(f->fd);
    f->pid = 0;
}

int tvcast_find_poll(struct tvcast_find *f, struct tvcast_dev *dev, int max, int *n)
{
    if (!f->pid)
        return 0;
    for (;;) {
        int room = (int)sizeof(f->buf) - 1 - f->len;
        char drop[256];
        ssize_t r = read(f->fd, room ? f->buf + f->len : drop, room ? (size_t)room : sizeof(drop));
        if (r > 0) {
            if (room)
                f->len += (int)r;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            return 0;
        break;                                              /* the child closed its end: it is done */
    }
    f->buf[f->len] = 0;
    waitpid(f->pid, NULL, 0);
    close(f->fd);
    f->pid = 0;
    *n = 0;
    for (char *line = f->buf, *nl; *n < max && (nl = strchr(line, '\n')); line = nl + 1) {
        *nl = 0;
        char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2)
            continue;
        *t1 = *t2 = 0;
        struct tvcast_dev d = { .port = atoi(t1 + 1) };
        struct in_addr ia;
        if (inet_pton(AF_INET, line, &ia) != 1 || d.port <= 0 || d.port > 65535)
            continue;
        snprintf(d.ip, sizeof(d.ip), "%.15s", line);
        snprintf(d.name, sizeof(d.name), "%s", t2 + 1);
        clean_name(d.name);
        if (!d.name[0])
            snprintf(d.name, sizeof(d.name), "%s", d.ip);
        int k = (*n)++;                                     /* by name */
        while (k > 0 && strcasecmp(dev[k - 1].name, d.name) > 0) {
            dev[k] = dev[k - 1];
            k--;
        }
        dev[k] = d;
    }
    return 1;
}

/* ================================================================ one device ================================================================ */

struct tvcast {
    struct tvcast_dev dev;
    pid_t pid;                          /* openssl, 0 = no line */
    int fd;
    int64_t heard, ping_at;
    char *in, *out;
    size_t in_len, in_cap, out_len, out_cap;
    int req;                            /* the last requestId */
    bool changed;
    enum tvcast_state st;
    char err[200];
    /* the receiver app */
    char session[64], transport[64];    /* "" = not running (as far as we know) */
    bool joined;                        /* CONNECT was sent to its transport */
    bool ours;                          /* we asked it to play: it is ours to stop */
    bool launching, stop_wanted;
    int64_t deadline;                   /* until when it must play, 0 = none */
    /* what is to be played */
    char url[1100], ctype[48], title[200];
    bool fmp4, load_wanted;
    int load_req;                       /* the LOAD that is out */
    char image[1024];                   /* tvcast_set_image */
    bool load_seen;                     /* its own status has come (before that an IDLE is the previous stream's) */
    /* the volume */
    int vol, vol_want;                  /* 0 .. 100, -1 = none */
    bool muted;
    int64_t vol_at;
};

static void line_drop(struct tvcast *c)
{
    if (c->pid) {
        kill(c->pid, SIGKILL);
        waitpid(c->pid, NULL, 0);
        close(c->fd);
    }
    c->pid = 0;
    c->fd = -1;
    c->in_len = c->out_len = 0;
    c->session[0] = c->transport[0] = 0;
    c->joined = c->launching = false;
}

static void fail(struct tvcast *c, const char *why)
{
    snprintf(c->err, sizeof(c->err), "%s", why);
    c->st = TVC_FAILED;
    c->deadline = 0;
    c->load_wanted = false;
    c->changed = true;
}

static void put(struct tvcast *c, const void *p, size_t n)
{
    if (c->out_len + n > c->out_cap) {
        size_t cap = (c->out_len + n) * 2;
        char *nb = realloc(c->out, cap);
        if (!nb)
            return;
        c->out = nb;
        c->out_cap = cap;
    }
    memcpy(c->out + c->out_len, p, n);
    c->out_len += n;
}

static size_t varint(uint8_t *p, size_t v)
{
    size_t n = 0;
    for (; v > 127; v >>= 7)
        p[n++] = (uint8_t)(v | 128);
    p[n++] = (uint8_t)v;
    return n;
}

static void msg(struct tvcast *c, const char *dest, const char *ns, const char *json)
{
    if (!c->pid)
        return;
    uint8_t m[4096];
    size_t o = 4, jl = strlen(json);
    if (jl + strlen(dest) + strlen(ns) + 64 > sizeof(m))
        return;
    const char *s[3] = { "sender-0", dest, ns };
    m[o++] = 0x08;                                          /* 1: protocol_version = 0 */
    m[o++] = 0;
    for (int i = 0; i < 3; i++) {                           /* 2: source_id, 3: destination_id, 4: namespace */
        m[o++] = (uint8_t)((i + 2) << 3 | 2);
        o += varint(m + o, strlen(s[i]));
        memcpy(m + o, s[i], strlen(s[i]));
        o += strlen(s[i]);
    }
    m[o++] = 0x28;                                          /* 5: payload_type = STRING */
    m[o++] = 0;
    m[o++] = 0x32;                                          /* 6: payload_utf8 */
    o += varint(m + o, jl);
    memcpy(m + o, json, jl);
    o += jl;
    uint32_t len = htonl((uint32_t)(o - 4));
    memcpy(m, &len, 4);
    put(c, m, o);
}

static bool flush_out(struct tvcast *c)
{
    while (c->pid && c->out_len) {
        ssize_t w = send(c->fd, c->out, c->out_len, MSG_NOSIGNAL);
        if (w < 0)
            return errno == EAGAIN || errno == EINTR;
        memmove(c->out, c->out + w, c->out_len - (size_t)w);
        c->out_len -= (size_t)w;
    }
    return true;
}

static void ask_status(struct tvcast *c)
{
    char j[96];
    snprintf(j, sizeof(j), "{\"type\":\"GET_STATUS\",\"requestId\":%d}", ++c->req);
    msg(c, RECEIVER, NS_RECV, j);
}

static bool line_open(struct tvcast *c, int64_t now)
{
    if (c->pid)
        return true;
    int sv[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sv) < 0)
        return false;
    char addr[32];
    snprintf(addr, sizeof(addr), "%s:%d", c->dev.ip, c->dev.port);
    const char *prog = getenv("MELLAGUI_TV_CAST_OPENSSL");
    if (!prog || !*prog)
        prog = "openssl";
    pid_t pid = fork();
    if (pid < 0) {
        close(sv[0]);
        close(sv[1]);
        return false;
    }
    if (pid == 0) {
        dup2(sv[1], 0);
        dup2(sv[1], 1);
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0)
            dup2(nul, 2);
        signal(SIGPIPE, SIG_DFL);
        signal(SIGCHLD, SIG_DFL);
        execlp(prog, prog, "s_client", "-quiet", "-connect", addr, (char *)NULL);
        _exit(127);
    }
    close(sv[1]);
    fcntl(sv[0], F_SETFL, O_NONBLOCK);
    c->pid = pid;
    c->fd = sv[0];
    c->in_len = c->out_len = 0;
    c->heard = now;
    c->ping_at = now + PING_MS;
    msg(c, RECEIVER, NS_CONN, "{\"type\":\"CONNECT\"}");
    ask_status(c);
    return true;
}

static void send_load(struct tvcast *c)
{
    char url[2300], title[500], image[1200] = "", images[1240] = "", j[4800];
    json_quote(c->url, url, sizeof(url));
    json_quote(c->title, title, sizeof(title));
    if (c->image[0]) {
        json_quote(c->image, image, sizeof(image));
        snprintf(images, sizeof(images), ",\"images\":[{\"url\":%s}]", image);
    }
    c->load_req = ++c->req;
    c->load_seen = false;
    c->load_wanted = false;
    snprintf(j, sizeof(j),
             "{\"type\":\"LOAD\",\"requestId\":%d,\"autoplay\":true,\"media\":{\"contentId\":%s,\"contentType\":\"%s\",\"streamType\":\"LIVE\",%s"
             "\"metadata\":{\"metadataType\":0,\"title\":%s%s}}}",
             c->load_req, url, c->ctype, c->fmp4 ? "\"hlsSegmentFormat\":\"fmp4\",\"hlsVideoSegmentFormat\":\"fmp4\"," : "", title, images);
    msg(c, c->transport, NS_MEDIA, j);
}

static void send_stop(struct tvcast *c)
{
    char sid[140], j[220];
    json_quote(c->session, sid, sizeof(sid));
    snprintf(j, sizeof(j), "{\"type\":\"STOP\",\"sessionId\":%s,\"requestId\":%d}", sid, ++c->req);
    msg(c, RECEIVER, NS_RECV, j);
    c->ours = c->stop_wanted = false;
    c->session[0] = c->transport[0] = 0;
    c->joined = false;
}

static void on_receiver_status(struct tvcast *c, const struct json *j)
{
    const struct json *status = json_get(j, "status");
    if (!status)
        return;
    const struct json *v = json_get(status, "volume");
    if (v) {
        if (json_get(v, "level") && c->vol_want < 0) {
            int lv = (int)(json_num(v, "level", 0) * 100 + 0.5);
            c->changed |= lv != c->vol;
            c->vol = LM_CLAMP(lv, 0, 100);
        }
        bool m = json_bool(v, "muted", c->muted);
        c->changed |= m != c->muted;
        c->muted = m;
    }
    const struct json *apps = json_get(status, "applications"), *app = NULL;
    for (const struct json *a = apps ? apps->child : NULL; a && !app; a = a->next)
        if (!strcmp(json_str(a, "appId", ""), APP_ID))
            app = a;
    if (!app) {
        bool had = c->session[0] != 0;
        c->session[0] = c->transport[0] = 0;
        c->joined = false;
        if (c->load_wanted && !c->launching) {
            char l[96];
            snprintf(l, sizeof(l), "{\"type\":\"LAUNCH\",\"appId\":\"" APP_ID "\",\"requestId\":%d}", ++c->req);
            msg(c, RECEIVER, NS_RECV, l);
            c->launching = true;
        } else if (had && c->ours && !c->load_wanted) {     /* it was there and is gone: the TV's remote, or another app */
            c->ours = false;
            c->st = TVC_ENDED;
            c->deadline = 0;
            c->changed = true;
        }
        return;
    }
    c->launching = false;
    snprintf(c->session, sizeof(c->session), "%s", json_str(app, "sessionId", ""));
    snprintf(c->transport, sizeof(c->transport), "%s", json_str(app, "transportId", ""));
    if (!c->session[0] || !c->transport[0])
        return;
    if (c->stop_wanted) {
        send_stop(c);
        return;
    }
    if ((c->load_wanted || c->ours) && !c->joined) {
        msg(c, c->transport, NS_CONN, "{\"type\":\"CONNECT\"}");
        c->joined = true;
    }
    if (c->load_wanted) {
        c->ours = true;
        send_load(c);
    }
}

static void on_media_status(struct tvcast *c, const struct json *j)
{
    if (!c->ours || c->load_wanted || c->st == TVC_IDLE || c->st == TVC_FAILED || c->st == TVC_ENDED)
        return;
    const struct json *list = json_get(j, "status"), *s = list ? list->child : NULL;
    if (!s)
        return;
    if ((int)json_num(j, "requestId", 0) == c->load_req)
        c->load_seen = true;
    const char *ps = json_str(s, "playerState", "");
    enum tvcast_state was = c->st;
    if (!strcmp(ps, "PLAYING")) {
        c->st = TVC_PLAYING;
        c->deadline = 0;
        c->load_seen = true;
    } else if (!strcmp(ps, "PAUSED")) {
        c->st = TVC_PAUSED;
        c->deadline = 0;
    } else if (!strcmp(ps, "BUFFERING") || !strcmp(ps, "LOADING")) {
        c->st = TVC_BUFFERING;
    } else if (!strcmp(ps, "IDLE") && c->load_seen) {
        const char *why = json_str(s, "idleReason", "");
        if (!strcmp(why, "ERROR"))
            fail(c, "The TV could not play this channel");
        else if (!strcmp(why, "FINISHED") || !strcmp(why, "CANCELLED")) {
            c->st = TVC_ENDED;
            c->deadline = 0;
        }
    }
    c->changed |= c->st != was;
}

static void on_message(struct tvcast *c, const uint8_t *m, size_t len)
{
    char src[96] = "", ns[96] = "", *payload = NULL;
    size_t i = 0;
    while (i < len) {
        uint64_t key = 0, v = 0;
        int sh;
        for (sh = 0; i < len && sh < 35; sh += 7) {
            key |= (uint64_t)(m[i] & 127) << sh;
            if (!(m[i++] & 128))
                break;
        }
        for (sh = 0; i < len && sh < 35; sh += 7) {         /* a number, or the length of what follows */
            v |= (uint64_t)(m[i] & 127) << sh;
            if (!(m[i++] & 128))
                break;
        }
        if ((key & 7) == 0)
            continue;
        if ((key & 7) != 2 || v > len - i)
            break;
        if (key >> 3 == 2)
            snprintf(src, sizeof(src), "%.*s", (int)LM_MIN(v, sizeof(src) - 1), (const char *)m + i);
        else if (key >> 3 == 4)
            snprintf(ns, sizeof(ns), "%.*s", (int)LM_MIN(v, sizeof(ns) - 1), (const char *)m + i);
        else if (key >> 3 == 6 && !payload)
            payload = strndup((const char *)m + i, (size_t)v);
        i += (size_t)v;
    }
    struct json *j = payload ? json_parse(payload) : NULL;
    free(payload);
    if (!j)
        return;
    const char *type = json_str(j, "type", "");
    if (!strcmp(ns, NS_BEAT)) {
        if (!strcmp(type, "PING"))
            msg(c, src, NS_BEAT, "{\"type\":\"PONG\"}");
    } else if (!strcmp(ns, NS_CONN)) {
        if (!strcmp(type, "CLOSE") && c->transport[0] && !strcmp(src, c->transport)) {
            c->joined = false;
            ask_status(c);                                  /* (is the app still there?) */
        }
    } else if (!strcmp(ns, NS_RECV)) {
        if (!strcmp(type, "RECEIVER_STATUS"))
            on_receiver_status(c, j);
        else if (!strcmp(type, "LAUNCH_ERROR") && c->load_wanted) {
            c->launching = false;
            fail(c, "The TV could not start its player");
        }
    } else if (!strcmp(ns, NS_MEDIA)) {
        if (!strcmp(type, "MEDIA_STATUS"))
            on_media_status(c, j);
        else if ((!strcmp(type, "LOAD_FAILED") || !strcmp(type, "INVALID_REQUEST")) && c->ours && !c->load_wanted &&
                 (int)json_num(j, "requestId", 0) == c->load_req)
            fail(c, "The TV could not play this channel");
    }
    json_free(j);
}

struct tvcast *tvcast_open(const struct tvcast_dev *dev, int64_t now)
{
    struct tvcast *c = calloc(1, sizeof(*c));
    if (!c)
        return NULL;
    c->dev = *dev;
    c->fd = -1;
    c->vol = c->vol_want = -1;
    line_open(c, now);
    return c;
}

const struct tvcast_dev *tvcast_device(const struct tvcast *c) { return &c->dev; }

void tvcast_close(struct tvcast *c)
{
    if (!c)
        return;
    if (c->pid && c->ours && c->session[0]) {
        send_stop(c);
        int64_t end = clock_ms() + 1000;                    /* until the device has answered, or a second has passed */
        while (flush_out(c) && clock_ms() < end) {
            struct pollfd p = { .fd = c->fd, .events = (short)(POLLIN | (c->out_len ? POLLOUT : 0)) };
            if (poll(&p, 1, (int)LM_MAX(1, end - clock_ms())) <= 0)
                break;
            if (p.revents & (POLLIN | POLLHUP | POLLERR)) {
                char b[2048];
                ssize_t r = read(c->fd, b, sizeof(b));
                if (r == 0 || (r < 0 && errno != EAGAIN && errno != EINTR) || !c->out_len)
                    break;
            }
        }
    }
    line_drop(c);
    free(c->in);
    free(c->out);
    free(c);
}

void tvcast_load(struct tvcast *c, const char *url, const char *content_type, const char *title, bool fmp4, int64_t now)
{
    if (strlen(url) >= sizeof(c->url)) {
        fail(c, "The channel's address is too long for the TV");
        return;
    }
    snprintf(c->url, sizeof(c->url), "%s", url);
    snprintf(c->ctype, sizeof(c->ctype), "%s", content_type);
    snprintf(c->title, sizeof(c->title), "%s", title);
    c->fmp4 = fmp4;
    c->load_wanted = true;
    c->stop_wanted = false;
    c->st = TVC_CONNECTING;
    c->err[0] = 0;
    c->deadline = now + START_MS;
    c->changed = true;
    if (!c->pid) {
        if (!line_open(c, now))                             /* (its first question brings the status that goes on from here) */
            fail(c, "openssl could not be started");
    } else if (c->transport[0] && c->joined) {
        c->ours = true;
        send_load(c);
    } else {
        ask_status(c);
    }
    flush_out(c);
}

void tvcast_set_image(struct tvcast *c, const char *url)
{
    bool http = url && (!strncmp(url, "http://", 7) || !strncmp(url, "https://", 8));
    snprintf(c->image, sizeof(c->image), "%s", http && strlen(url) < sizeof(c->image) ? url : "");
}

void tvcast_stop(struct tvcast *c, int64_t now)
{
    (void)now;
    if (c->session[0] && c->ours)
        send_stop(c);
    else if (c->launching)
        c->stop_wanted = true;                              /* (stopped as soon as it is up) */
    c->ours = false;
    c->load_wanted = false;
    c->deadline = 0;
    c->st = TVC_IDLE;
    c->changed = true;
    flush_out(c);
}

const char *tvcast_content_type(const char *url, bool radio, const char *note)
{
    size_t n = strcspn(url, "?#");
    static const struct { const char *ext, *type; } by[] = {
        { ".m3u8", "application/x-mpegURL" }, { ".mpd", "application/dash+xml" }, { ".mp4", "video/mp4" },  { ".webm", "video/webm" },
        { ".ts", "video/mp2t" },              { ".mp3", "audio/mpeg" },          { ".aac", "audio/aac" },  { ".opus", "audio/ogg" },
        { ".ogg", "audio/ogg" },              { ".flac", "audio/flac" },         { ".m4a", "audio/mp4" },
    };
    for (size_t i = 0; i < LM_ARRAY_LEN(by); i++) {
        size_t e = strlen(by[i].ext);
        if (n >= e && !strncasecmp(url + n - e, by[i].ext, e))
            return by[i].type;
    }
    if (!radio)
        return "application/x-mpegURL";                     /* (most TV addresses without an ending are playlists) */
    if (strcasestr(note, "aac"))
        return "audio/aac";
    if (strcasestr(note, "ogg") || strcasestr(note, "opus"))
        return "audio/ogg";
    return "audio/mpeg";
}

enum tvcast_state tvcast_state(const struct tvcast *c) { return c->st; }
const char *tvcast_error(const struct tvcast *c) { return c->err; }
int tvcast_volume(const struct tvcast *c) { return c->vol_want >= 0 ? c->vol_want : c->vol; }
bool tvcast_muted(const struct tvcast *c) { return c->muted; }

void tvcast_set_volume(struct tvcast *c, int percent)
{
    c->vol_want = LM_CLAMP(percent, 0, 100);
    if (!c->pid)
        line_open(c, clock_ms());
    if (c->muted)
        tvcast_set_muted(c, false);
    c->changed = true;
}

void tvcast_set_muted(struct tvcast *c, bool muted)
{
    if (!c->pid && !line_open(c, clock_ms()))
        return;
    char j[128];
    snprintf(j, sizeof(j), "{\"type\":\"SET_VOLUME\",\"volume\":{\"muted\":%s},\"requestId\":%d}", muted ? "true" : "false", ++c->req);
    msg(c, RECEIVER, NS_RECV, j);
    c->muted = muted;
    c->changed = true;
    flush_out(c);
}

bool tvcast_poll(const struct tvcast *c, struct pollfd *p, int64_t now, int *timeout)
{
    if (!c || !c->pid)
        return false;
    *p = (struct pollfd){ .fd = c->fd, .events = (short)(POLLIN | (c->out_len ? POLLOUT : 0)) };
    int64_t at = c->ping_at;
    if (c->deadline && c->deadline < at)
        at = c->deadline;
    if (c->vol_want >= 0 && c->vol_at + VOLUME_MS < at)
        at = c->vol_at + VOLUME_MS;
    int left = (int)LM_MAX(1, at - now);
    if (*timeout < 0 || *timeout > left)
        *timeout = left;
    return true;
}

bool tvcast_pump(struct tvcast *c, int64_t now)
{
    if (!c)
        return false;
    bool dead = false;
    while (c->pid && !dead) {
        if (c->in_len + 4096 > c->in_cap) {
            size_t cap = c->in_cap ? c->in_cap * 2 : 16384;
            char *nb = cap <= 4 * MSG_MAX ? realloc(c->in, cap) : NULL;
            if (!nb) {
                dead = true;
                break;
            }
            c->in = nb;
            c->in_cap = cap;
        }
        ssize_t r = read(c->fd, c->in + c->in_len, c->in_cap - c->in_len);
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            break;
        if (r <= 0) {
            dead = true;
            break;
        }
        c->in_len += (size_t)r;
        c->heard = now;
        size_t at = 0;
        while (c->in_len - at >= 4) {
            uint32_t n;
            memcpy(&n, c->in + at, 4);
            n = ntohl(n);
            if (n > MSG_MAX) {
                dead = true;
                break;
            }
            if (c->in_len - at - 4 < n)
                break;
            on_message(c, (const uint8_t *)c->in + at + 4, n);
            at += 4 + n;
        }
        memmove(c->in, c->in + at, c->in_len - at);
        c->in_len -= at;
    }
    if (c->pid && (dead || now - c->heard > SILENT_MS)) {
        bool busy = c->load_wanted || (c->ours && c->st >= TVC_CONNECTING && c->st <= TVC_PAUSED);
        line_drop(c);
        c->ours = false;
        c->vol_want = -1;
        if (busy)
            fail(c, "The TV does not answer");
    }
    if (c->pid && c->deadline && now >= c->deadline) {
        if (c->session[0] && c->ours)
            send_stop(c);
        c->ours = false;
        fail(c, "The TV did not start playing this channel");
    }
    if (c->pid && now >= c->ping_at) {
        msg(c, RECEIVER, NS_BEAT, "{\"type\":\"PING\"}");
        c->ping_at = now + PING_MS;
    }
    if (c->pid && c->vol_want >= 0 && now - c->vol_at >= VOLUME_MS) {
        char j[128];
        snprintf(j, sizeof(j), "{\"type\":\"SET_VOLUME\",\"volume\":{\"level\":%d.%02d},\"requestId\":%d}", c->vol_want / 100, c->vol_want % 100, ++c->req);
        msg(c, RECEIVER, NS_RECV, j);
        c->vol = c->vol_want;
        c->vol_want = -1;
        c->vol_at = now;
    }
    if (c->pid && !flush_out(c)) {
        bool busy = c->load_wanted || c->ours;
        line_drop(c);
        c->ours = false;
        if (busy)
            fail(c, "The TV does not answer");
    }
    bool ch = c->changed;
    c->changed = false;
    return ch;
}
