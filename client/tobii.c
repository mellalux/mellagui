#include "tobii.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/*
 * The wire: every bulk transfer starts with 8 bytes ([dir, 0, 0, 0][u32 LE length]); dir 0 = to the tracker (the length is what follows), 1 = from it. Then a
 * frame: six big-endian u32 (magic 0x51 request / 0x52 reply / 0x53 notification, sequence, 0, operation, status, payload length) and the payload, which is
 * two bytes and a row of fields [type u8][size u32 BE][body]. A gaze notification (operation 0x500) is a list of columns: a tag (type 5, 0x020bb9), the
 * column's number (type 2), its values.
 */
#define EP_IN 0x83
#define EP_OUT 0x05
#define OP_HELLO 0x3e8
#define OP_SUBSCRIBE 0x4c4
#define OP_GAZE 0x500
#define ACC_CAP 65536

static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = v >> 16;
    p[2] = v >> 8;
    p[3] = v;
}

bool tobii_parse_gaze(const uint8_t *p, size_t n, struct tobii_state *s)
{
    struct { double v[3]; int n; } col[2][6] = {0};      /* per eye: origin, box, pupil, validity, origin validity, ray hit */
    static const int ids[2][6] = { { 0x02, 0x03, 0x06, 0x07, 0x16, 0x04 }, { 0x08, 0x09, 0x0c, 0x0d, 0x15, 0x0a } };
    bool want_id = false, any = false;
    int eye = -1, what = -1;
    for (size_t i = 2; i + 5 <= n;) {
        int type = p[i];
        uint32_t size = be32(p + i + 1);
        const uint8_t *b = p + i + 5;
        if (size > n - i - 5)
            return false;
        i += 5 + size;
        if (type == 5) {                                /* a tag: a column's (its number follows) or a point's (its values follow) */
            want_id = size == 4 && be32(b) == 0x020bb9;
            continue;
        }
        uint64_t raw = 0;
        for (uint32_t k = 0; k < size && k < 8; k++)
            raw = raw << 8 | b[k];
        if (want_id) {
            want_id = false;
            eye = what = -1;
            for (int e = 0; e < 2; e++)
                for (int w = 0; w < 6; w++)
                    if (raw == (uint64_t)ids[e][w])
                        eye = e, what = w, any = true;
            continue;
        }
        if (eye < 0 || col[eye][what].n >= 3)
            continue;
        double v = type == 3 && size == 4 ? (int32_t)raw / 65536.0 : type == 4 && size == 8 ? (double)(int64_t)raw / 4398046511104.0 : (double)raw;
        col[eye][what].v[col[eye][what].n++] = v;
    }
    if (!any)
        return false;
    for (int e = 0; e < 2; e++) {
        struct tobii_eye *o = &s->eye[e];
        memset(o, 0, sizeof(*o));
        o->gaze = col[e][3].n == 1 && col[e][3].v[0] == 0;
        o->seen = col[e][1].n == 3 && col[e][0].n == 3 && col[e][0].v[2] > 0 && (o->gaze || (col[e][4].n == 1 && col[e][4].v[0] == 1));
        if (!o->seen) {
            o->gaze = false;
            continue;
        }
        for (int k = 0; k < 3; k++)
            o->box[k] = col[e][1].v[k];
        o->x_mm = col[e][0].v[0];
        o->y_mm = col[e][0].v[1];
        o->dist_mm = col[e][0].v[2];
        if (o->gaze && col[e][5].n == 3) {
            double dx = col[e][5].v[0] - o->x_mm, dy = col[e][5].v[1] - o->y_mm, dz = col[e][5].v[2] - o->dist_mm;
            o->hit_x_mm = col[e][5].v[0];
            o->hit_y_mm = col[e][5].v[1];
            o->az = atan2(dx, -dz) * 180 / M_PI;
            o->el = atan2(dy, hypot(dx, dz)) * 180 / M_PI;
        }
        o->pupil_mm = col[e][2].n == 1 && col[e][2].v[0] > 0 ? col[e][2].v[0] : 0;
    }
    return true;
}

/* ---- the reassembly of transfers into frames ----------------------------------------------------------------------------------------------------------- */

static struct {
    pthread_t thread;
    bool running;
    atomic_bool quit;
    pthread_mutex_t lock;
    struct tobii_state state;
    uint8_t acc[ACC_CAP];
    size_t len;
    int frames;
    int64_t frames_since;
    uint32_t seq;
} T = { .lock = PTHREAD_MUTEX_INITIALIZER };

static int64_t now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void set_status(enum tobii_status st)
{
    pthread_mutex_lock(&T.lock);
    memset(&T.state, 0, sizeof(T.state));
    T.state.status = st;
    pthread_mutex_unlock(&T.lock);
}

static void feed(const uint8_t *p, size_t n)
{
    /* a long frame goes on in further transfers, each with an envelope of its own */
    if (T.len >= 32 && T.len < 32 + (size_t)be32(T.acc + 28) && n >= 8 && p[0] == 1 && !p[1] && !p[2] && !p[3])
        p += 8, n -= 8;
    if (n > ACC_CAP - T.len) {
        T.len = 0;
        return;
    }
    memcpy(T.acc + T.len, p, n);
    T.len += n;
    while (T.len >= 32) {
        size_t plen = be32(T.acc + 28);
        if (T.acc[0] != 1 || plen > ACC_CAP - 32) {
            T.len = 0;
            return;
        }
        if (T.len < 32 + plen)
            return;
        if (be32(T.acc + 8) == 0x53 && be32(T.acc + 20) == OP_GAZE) {
            pthread_mutex_lock(&T.lock);
            if (tobii_parse_gaze(T.acc + 32, plen, &T.state)) {
                T.state.status = TOBII_STREAMING;
                T.frames++;
            }
            pthread_mutex_unlock(&T.lock);
        }
        T.len -= 32 + plen;
        memmove(T.acc, T.acc + 32 + plen, T.len);
    }
}

/* Once a second: the rate. A second without a single frame = the tracker is silent. */
static void count_rate(void)
{
    int64_t t = now_ms();
    if (t - T.frames_since < 1000)
        return;
    pthread_mutex_lock(&T.lock);
    T.state.hz = (int)(T.frames * 1000 / (t - T.frames_since));
    if (!T.frames && T.state.status == TOBII_STREAMING) {
        memset(T.state.eye, 0, sizeof(T.state.eye));
        T.state.status = TOBII_SILENT;
    }
    pthread_mutex_unlock(&T.lock);
    T.frames = 0;
    T.frames_since = t;
}

/* ---- the device ----------------------------------------------------------------------------------------------------------------------------------------- */

static int read_attr(const char *dev, const char *name, char *out, size_t cap)
{
    char path[512];
    snprintf(path, sizeof(path), "/sys/bus/usb/devices/%s/%s", dev, name);
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (ok)
        out[strcspn(out, "\n")] = 0;
    return ok;
}

static int find_device(char *out, size_t cap)
{
    DIR *d = opendir("/sys/bus/usb/devices");
    if (!d)
        return 0;
    struct dirent *e;
    int found = 0;
    while (!found && (e = readdir(d))) {
        char v[16], p[16], bus[16], num[16];
        if (e->d_name[0] != '.' && read_attr(e->d_name, "idVendor", v, sizeof(v)) && !strcmp(v, "2104") &&
            read_attr(e->d_name, "idProduct", p, sizeof(p)) && !strcmp(p, "0127") && read_attr(e->d_name, "busnum", bus, sizeof(bus)) &&
            read_attr(e->d_name, "devnum", num, sizeof(num)))
            found = snprintf(out, cap, "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(num)) < (int)cap;
    }
    closedir(d);
    return found;
}

static int bulk(int fd, unsigned ep, void *data, unsigned len, unsigned timeout_ms)
{
    struct usbdevfs_bulktransfer t = { .ep = ep, .len = len, .timeout = timeout_ms, .data = data };
    return ioctl(fd, USBDEVFS_BULK, &t);
}

static int session(int fd, int request)         /* 0x41 open, 0x42 close */
{
    struct usbdevfs_ctrltransfer t = { .bRequestType = 0x41, .bRequest = (uint8_t)request, .timeout = 1000 };
    return ioctl(fd, USBDEVFS_CONTROL, &t);
}

static int request(int fd, uint32_t op, const uint8_t *pay, size_t n)
{
    uint8_t buf[8 + 24 + 64] = {0};
    if (n > 64)
        return -1;
    buf[4] = (uint8_t)(24 + n);                 /* little-endian, under 256 */
    put_be32(buf + 8, 0x51);
    put_be32(buf + 12, ++T.seq);
    put_be32(buf + 20, op);
    put_be32(buf + 28, (uint32_t)n);
    memcpy(buf + 32, pay, n);
    return bulk(fd, EP_OUT, buf, (unsigned)(32 + n), 2000) == (int)(32 + n) ? 0 : -1;
}

static void nap(int ms)
{
    for (; ms > 0 && !atomic_load(&T.quit); ms -= 100)
        usleep(100000);
}

/* One connection, until the tracker goes, falls silent for long or we are told to stop. */
static void stream(int fd)
{
    static const uint8_t subscribe[20] = { 0, 0, 2, 0, 0, 0, 4, 0, 0, OP_GAZE >> 8, OP_GAZE & 0xff, 0x17, 0, 0, 0, 4, 0, 0, 0, 0 };
    uint8_t hello[47] = { 0, 0, 0x17, 0, 0, 0, 0x28, 0, 0, 0, 9 };
    for (int i = 0; i < 9; i++) {
        hello[11 + 4 * i + 1] = 1;
        hello[11 + 4 * i + 3] = (uint8_t)i;
    }
    if (session(fd, 0x41) < 0 || request(fd, OP_HELLO, hello, sizeof(hello)) < 0 || request(fd, OP_SUBSCRIBE, subscribe, sizeof(subscribe)) < 0)
        return;
    T.len = 0;
    T.frames = 0;
    T.frames_since = now_ms();
    int64_t last = T.frames_since;
    static uint8_t buf[16384];
    while (!atomic_load(&T.quit)) {
        int n = bulk(fd, EP_IN, buf, sizeof(buf), 200);
        if (n > 0) {
            feed(buf, (size_t)n);
            last = now_ms();
        } else if (n < 0 && errno != ETIMEDOUT) {
            break;
        } else if (now_ms() - last > 5000) {
            break;                              /* start over */
        }
        count_rate();
    }
    session(fd, 0x42);
}

static void replay(const char *path)
{
    static uint8_t buf[16384];
    while (!atomic_load(&T.quit)) {
        FILE *f = fopen(path, "rb");
        uint8_t h[4];
        size_t played = 0;
        T.len = 0;
        while (f && !atomic_load(&T.quit) && fread(h, 1, 4, f) == 4) {
            uint32_t n = (uint32_t)h[0] | (uint32_t)h[1] << 8 | (uint32_t)h[2] << 16 | (uint32_t)h[3] << 24;
            if (n > sizeof(buf) || fread(buf, 1, n, f) != n)
                break;
            feed(buf, n);
            played++;
            usleep(11000);
            count_rate();
        }
        if (f)
            fclose(f);
        if (!played) {
            set_status(TOBII_ABSENT);
            nap(500);
        }
    }
}

static void *run(void *arg)
{
    (void)arg;
    const char *file = getenv("MELLAGUI_TOBII_REPLAY");
    if (file && *file) {
        replay(file);
        return NULL;
    }
    while (!atomic_load(&T.quit)) {
        char path[64];
        if (!find_device(path, sizeof(path))) {
            set_status(TOBII_ABSENT);
        } else {
            int fd = open(path, O_RDWR | O_CLOEXEC);
            unsigned iface = 0;
            if (fd < 0) {
                set_status(errno == EACCES || errno == EPERM ? TOBII_NO_ACCESS : TOBII_ABSENT);
            } else if (ioctl(fd, USBDEVFS_CLAIMINTERFACE, &iface) < 0) {
                set_status(TOBII_BUSY);
                close(fd);
                nap(200);                       /* the other program may be letting go just now (the lock screen wants it) */
                continue;
            } else {
                stream(fd);
                ioctl(fd, USBDEVFS_RELEASEINTERFACE, &iface);
                close(fd);
                if (!atomic_load(&T.quit))
                    set_status(TOBII_SILENT);
            }
        }
        nap(2000);
    }
    return NULL;
}

void tobii_start(void)
{
    if (T.running)
        return;
    atomic_store(&T.quit, false);
    set_status(TOBII_STARTING);
    sigset_t all, old;                          /* the signals are the main thread's */
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    T.running = pthread_create(&T.thread, NULL, run, NULL) == 0;
    pthread_sigmask(SIG_SETMASK, &old, NULL);
}

void tobii_stop(void)
{
    if (!T.running)
        return;
    atomic_store(&T.quit, true);
    pthread_join(T.thread, NULL);
    T.running = false;
}

struct tobii_state tobii_get(void)
{
    pthread_mutex_lock(&T.lock);
    struct tobii_state s = T.state;
    pthread_mutex_unlock(&T.lock);
    return s;
}
