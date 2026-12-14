/*
 * mailhtml.c - the page of a letter and its pictures (mailhtml.h).
 */
#include "mailhtml.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

#include "htmlview.h"
#include "img.h"
#include "mailmsg.h"
#include "util.h"
#include "webp.h"
#include "wlwin.h"

#define MH_PICS 120
#define MH_AT_ONCE 4
#define MH_FILE_MAX (5u << 20)
#define MH_PIXELS (12u << 20)           /* one picture */
#define MH_TOTAL (96u << 20)            /* all of a letter's, decoded */

enum { P_WAIT, P_FETCH, P_OK, P_BAD };

struct mh_pic {
    char *url;
    struct hv_image im;
    uint32_t *px;
    int state;
    pid_t pid;
    int fd;
    uint8_t *buf;
    size_t len, cap;
};

/* Only the usual pictures of letters reach a decoder, and not one that says it is huge. */
static bool decodable(const uint8_t *d, size_t n)
{
    if (n >= 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        uint64_t w = (uint64_t)d[16] << 24 | (uint64_t)d[17] << 16 | (uint64_t)d[18] << 8 | d[19];
        uint64_t h = (uint64_t)d[20] << 24 | (uint64_t)d[21] << 16 | (uint64_t)d[22] << 8 | d[23];
        return w * h <= MH_PIXELS;
    }
    if (n >= 10 && !memcmp(d, "GIF8", 4))
        return (uint64_t)(d[6] | d[7] << 8) * (uint64_t)(d[8] | d[9] << 8) <= MH_PIXELS;
    if (n >= 3 && d[0] == 0xff && d[1] == 0xd8 && d[2] == 0xff)
        return true;
    return n >= 12 && lm_webp_sniff(d, n);
}

static void decode(struct mailhtml *h, struct mh_pic *p, const uint8_t *d, size_t n)
{
    struct lm_image im = { 0 };
    char err[80];
    p->state = P_BAD;
    if (!decodable(d, n) || h->total >= MH_TOTAL || lm_img_decode_alpha(d, n, &im, err, sizeof(err)) != 0)
        return;
    if (im.w < 1 || im.h < 1 || (uint64_t)im.w * (uint64_t)im.h > MH_PIXELS) {
        lm_img_free(&im);
        return;
    }
    h->total += (size_t)im.w * (size_t)im.h * 4;
    p->px = im.px;
    p->im = (struct hv_image){ im.w, im.h, im.px };
    p->state = P_OK;
}

static const struct hv_image *image(void *ud, const char *url)
{
    struct mailhtml *h = ud;
    for (int i = 0; i < h->npic; i++)
        if (!strcmp(h->pic[i]->url, url))
            return h->pic[i]->state == P_OK ? &h->pic[i]->im : NULL;
    bool cid = !strncasecmp(url, "cid:", 4), data = !strncasecmp(url, "data:image/", 11);
    bool net = !strncasecmp(url, "http://", 7) || !strncasecmp(url, "https://", 8);
    if ((!cid && !data && !net) || h->npic >= MH_PICS)
        return NULL;
    if (h->npic == h->cappic) {
        int nc = h->cappic ? h->cappic * 2 : 16;
        struct mh_pic **np = realloc(h->pic, (size_t)nc * sizeof(*np));
        if (!np)
            return NULL;
        h->pic = np;
        h->cappic = nc;
    }
    struct mh_pic *p = calloc(1, sizeof(*p));
    if (!p || !(p->url = strdup(url))) {
        free(p);
        return NULL;
    }
    p->fd = -1;
    h->pic[h->npic++] = p;
    if (cid) {
        p->state = P_BAD;
        for (int i = 0; h->m && i < h->m->npart; i++)
            if (h->m->part[i].cid[0] && !strcmp(h->m->part[i].cid, url + 4)) {
                decode(h, p, h->m->part[i].data, h->m->part[i].len);
                break;
            }
    } else if (data) {
        const char *c = strchr(url, ',');
        p->state = P_BAD;
        if (c && c - url > 7 && !strncasecmp(c - 7, ";base64", 7)) {
            size_t l = strlen(c + 1);
            uint8_t *raw = malloc(l + 8);
            if (raw) {
                decode(h, p, raw, mm_base64(c + 1, l, raw));
                free(raw);
            }
        }
    } else {
        p->state = P_WAIT;
    }
    return p->state == P_OK ? &p->im : NULL;
}

static void stop(struct mh_pic *p)
{
    if (p->fd >= 0) {
        close(p->fd);
        p->fd = -1;
    }
    if (p->pid > 0) {
        kill(p->pid, SIGKILL);
        waitpid(p->pid, NULL, 0);
        p->pid = 0;
    }
    free(p->buf);
    p->buf = NULL;
    p->len = p->cap = 0;
}

void mh_close(struct mailhtml *h)
{
    for (int i = 0; i < h->npic; i++) {
        stop(h->pic[i]);
        free(h->pic[i]->px);
        free(h->pic[i]->url);
        free(h->pic[i]);
    }
    free(h->pic);
    hv_free(h->doc);
    free(h->buf);
    memset(h, 0, sizeof(*h));
}

void mh_open(struct mailhtml *h, const struct mm_msg *m)
{
    mh_close(h);
    if (!m->html)
        return;
    h->m = m;
    h->doc = hv_parse(m->html, strlen(m->html));
}

void mh_layout(struct mailhtml *h, int width, int scale)
{
    if (!h->doc || (h->width == width && h->scale == scale))
        return;
    h->width = width;
    h->scale = scale;
    hv_layout(h->doc, width, scale, image, h);
}

int mh_height(const struct mailhtml *h) { return h->doc ? hv_height(h->doc) : 0; }

void mh_paint(struct mailhtml *h, struct wlwin *w, int x, int y, int bw, int bh, int scroll)
{
    if (!h->doc || bw < 1 || bh < 1)
        return;
    int s = wlwin_scale(w), pw = bw * s, ph = bh * s;
    size_t need = (size_t)pw * (size_t)ph * 4;
    if (need > h->bufcap) {
        uint32_t *nb = realloc(h->buf, need);
        if (!nb)
            return;
        h->buf = nb;
        h->bufcap = need;
    }
    hv_paint(h->doc, h->buf, pw, ph, scroll);
    wlwin_blit_px(w, x, y, h->buf, pw, ph, pw, x, y, bw, bh);
}

const char *mh_link(const struct mailhtml *h, int px, int py) { return h->doc ? hv_link_at(h->doc, px, py) : NULL; }

bool mh_has_remote(const struct mailhtml *h) { return h->doc && !h->asked && hv_nremote(h->doc) > 0; }

/* One curl, its output on a pipe. */
static void start(struct mh_pic *p)
{
    int fd[2];
    p->state = P_BAD;
    if (pipe(fd) != 0)
        return;
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 2);
        }
        dup2(fd[1], 1);
        close(fd[0]);
        close(fd[1]);
        const char *curl = getenv("MELLAGUI_MAIL_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-sfLg", "--proto", "=http,https", "--proto-redir", "=http,https", "--max-redirs", "5", "--max-time", "20", "--max-filesize",
               "5242880", "-A", "mellagui-mail", "--", p->url, (char *)NULL);
        _exit(127);
    }
    close(fd[1]);
    if (pid < 0) {
        close(fd[0]);
        return;
    }
    fcntl(fd[0], F_SETFL, O_NONBLOCK);
    fcntl(fd[0], F_SETFD, FD_CLOEXEC);
    p->pid = pid;
    p->fd = fd[0];
    p->state = P_FETCH;
}

static void start_more(struct mailhtml *h)
{
    int running = 0;
    for (int i = 0; i < h->npic; i++)
        running += h->pic[i]->state == P_FETCH;
    for (int i = 0; i < h->npic && running < MH_AT_ONCE; i++)
        if (h->pic[i]->state == P_WAIT) {
            start(h->pic[i]);
            running += h->pic[i]->state == P_FETCH;
        }
}

void mh_load(struct mailhtml *h)
{
    if (!h->doc || h->asked)
        return;
    h->asked = true;
    for (int i = 0; i < hv_nremote(h->doc); i++)        /* (also those the layout has not come to) */
        image(h, hv_remote(h->doc, i));
    start_more(h);
}

bool mh_busy(const struct mailhtml *h)
{
    for (int i = 0; h->asked && i < h->npic; i++)
        if (h->pic[i]->state == P_FETCH || h->pic[i]->state == P_WAIT)
            return true;
    return false;
}

bool mh_poll(struct mailhtml *h)
{
    bool came = false;
    for (int i = 0; h->asked && i < h->npic; i++) {
        struct mh_pic *p = h->pic[i];
        if (p->state != P_FETCH)
            continue;
        for (;;) {
            if (p->len == p->cap) {
                size_t nc = p->cap ? p->cap * 2 : 1 << 16;
                uint8_t *nb = nc <= 2 * MH_FILE_MAX ? realloc(p->buf, nc) : NULL;
                if (!nb) {
                    stop(p);
                    p->state = P_BAD;
                    break;
                }
                p->buf = nb;
                p->cap = nc;
            }
            ssize_t r = read(p->fd, p->buf + p->len, p->cap - p->len);
            if (r > 0) {
                p->len += (size_t)r;
                if (p->len <= MH_FILE_MAX)
                    continue;
                stop(p);                                /* (curl's own limit needs the server to say the size) */
                p->state = P_BAD;
                break;
            }
            if (r < 0 && errno == EINTR)
                continue;
            if (r < 0 && errno == EAGAIN)
                break;
            int st = 0;
            waitpid(p->pid, &st, 0);
            p->pid = 0;
            p->state = P_BAD;
            if (r == 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0)
                decode(h, p, p->buf, p->len);
            stop(p);
            came = true;
            break;
        }
    }
    if (h->asked)
        start_more(h);
    if (came)
        h->width = 0;                                   /* laid out again: the pictures have their sizes now */
    return came;
}

void mh_dump(const struct mailhtml *h, FILE *f)
{
    if (h->doc)
        hv_dump(h->doc, f, 80);
}
