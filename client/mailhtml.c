/*
 * mailhtml.c - the page of a letter and its pictures (mailhtml.h).
 */
#include "mailhtml.h"

#include <ctype.h>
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
#include "../src/lang.h"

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
bool mh_decodable(const uint8_t *d, size_t n)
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
    if (!mh_decodable(d, n) || h->total >= MH_TOTAL || lm_img_decode_alpha(d, n, &im, err, sizeof(err)) != 0)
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
    if (h->dark) {                                              /* lightness turned round: c' = 255 - 2Y + c keeps the hue (white <-> black) */
        for (size_t i = 0, n = (size_t)pw * (size_t)ph; i < n; i++) {
            uint32_t c = h->buf[i];
            int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, y2 = (2 * (299 * r + 587 * g + 114 * b)) / 1000;
            r = 255 - y2 + r < 0 ? 0 : 255 - y2 + r > 255 ? 255 : 255 - y2 + r;
            g = 255 - y2 + g < 0 ? 0 : 255 - y2 + g > 255 ? 255 : 255 - y2 + g;
            b = 255 - y2 + b < 0 ? 0 : 255 - y2 + b > 255 ? 255 : 255 - y2 + b;
            h->buf[i] = 0xff000000u | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
        }
    }
    wlwin_blit_px(w, x, y, h->buf, pw, ph, pw, x, y, bw, bh);
}

const char *mh_link(const struct mailhtml *h, int px, int py) { return h->doc ? hv_link_at(h->doc, px, py) : NULL; }

const struct hv_image *mh_image_at(const struct mailhtml *h, int px, int py) { return h->doc ? hv_image_at(h->doc, px, py) : NULL; }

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

/* ---- quoting a letter ---- */

struct qbuf { char *p; size_t n, cap; bool bad; };

static void q_put(struct qbuf *b, const char *s, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->n + n + 1) * 2;
        char *np = realloc(b->p, nc);
        if (!np) {
            b->bad = true;
            return;
        }
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, s, n);
    b->n += n;
    b->p[b->n] = 0;
}

static void q_str(struct qbuf *b, const char *s) { q_put(b, s, strlen(s)); }

static bool name_in(const char *name, size_t n, const char *list)
{
    for (const char *p = list; *p;) {
        size_t l = strcspn(p, " ");
        if (l == n && !strncasecmp(p, name, n))
            return true;
        p += l + (p[l] == ' ');
    }
    return false;
}

/* An address that runs something: "javascript:", also with entities, blanks and control characters put in between. */
static bool bad_address(const char *v, size_t n)
{
    char start[24];
    size_t k = 0;
    for (size_t i = 0; i < n && k < sizeof(start) - 1;) {
        uint32_t cp = (unsigned char)v[i];
        size_t used = cp == '&' ? mm_entity(v + i, n - i, &cp) : 0;
        if (!used)
            cp = (unsigned char)v[i], used = 1;
        i += used;
        if (cp > ' ' && cp < 127)
            start[k++] = (char)(cp >= 'A' && cp <= 'Z' ? cp + 32 : cp);
        else if (cp >= 127)
            break;
    }
    start[k] = 0;
    return !strncmp(start, "javascript:", 11) || !strncmp(start, "vbscript:", 9) || !strncmp(start, "data:text", 9);
}

/* The attributes between `p` and `end` that are safe, written again. */
static void q_attrs(struct qbuf *b, const char *p, const char *end)
{
    while (p < end) {
        while (p < end && (strchr(" \t\r\n/", *p) && *p))
            p++;
        const char *name = p;
        while (p < end && !strchr(" \t\r\n/=", *p))
            p++;
        size_t nn = (size_t)(p - name);
        while (p < end && strchr(" \t\r\n", *p) && *p)
            p++;
        const char *val = NULL;
        size_t vn = 0;
        if (p < end && *p == '=') {
            p++;
            while (p < end && strchr(" \t\r\n", *p) && *p)
                p++;
            if (p < end && (*p == '"' || *p == '\'')) {
                char qc = *p++;
                val = p;
                while (p < end && *p != qc)
                    p++;
                vn = (size_t)(p - val);
                p += p < end;
            } else {
                val = p;
                while (p < end && !strchr(" \t\r\n", *p))
                    p++;
                vn = (size_t)(p - val);
            }
        }
        if (!nn) {
            p += p < end;
            continue;
        }
        bool word = true;
        for (size_t i = 0; i < nn; i++)
            word &= isalnum((unsigned char)name[i]) || name[i] == '-' || name[i] == ':' || name[i] == '_';
        if (!word || (nn > 2 && !strncasecmp(name, "on", 2)) || name_in(name, nn, "srcdoc formaction") || (val && bad_address(val, vn)))
            continue;
        q_str(b, " ");
        q_put(b, name, nn);
        if (val) {
            q_str(b, "=\"");
            for (size_t i = 0; i < vn; i++)
                if (val[i] == '"')
                    q_str(b, "&quot;");
                else if (val[i] == '<')
                    q_str(b, "&lt;");
                else
                    q_put(b, val + i, 1);
            q_str(b, "\"");
        }
    }
}

/* Past the '>' of the tag that starts at p (a '>' inside quotes does not end it); NULL when there is none. */
static const char *tag_end(const char *p, const char *end)
{
    char qc = 0;
    for (const char *s = p + 1; s < end; s++) {
        if (qc) {
            qc = *s == qc ? 0 : qc;
        } else if (*s == '>') {
            return s + 1;
        } else if (*s == '=') {                                 /* (only a quote after '=' opens a value) */
            const char *t = s + 1;
            while (t < end && (*t == ' ' || *t == '\n' || *t == '\r' || *t == '\t'))
                t++;
            if (t < end && (*t == '"' || *t == '\'')) {
                qc = *t;
                s = t;
            }
        }
    }
    return NULL;
}

char *mh_quotable(const char *html)
{
    struct qbuf b = { 0 };
    const char *p = html, *end = html + strlen(html);
    bool in_head = false;
    int divs = 0;                                               /* opened for <body> */
    q_put(&b, "", 0);
    while (p < end && !b.bad) {
        if (*p != '<') {
            const char *s = memchr(p, '<', (size_t)(end - p));
            size_t n = s ? (size_t)(s - p) : (size_t)(end - p);
            if (!in_head)
                q_put(&b, p, n);
            p += n;
            continue;
        }
        if (!strncmp(p, "<!--", 4)) {
            const char *s = strstr(p + 4, "-->");
            p = s ? s + 3 : end;
            continue;
        }
        bool shut = p + 1 < end && p[1] == '/';
        const char *name = p + 1 + shut;
        if (name >= end || (!isalpha((unsigned char)*name) && *name != '!' && *name != '?')) {
            if (!in_head)
                q_str(&b, "&lt;");                              /* a lone '<' is only a letter */
            p++;
            continue;
        }
        const char *after = tag_end(p, end);
        if (!after)
            break;
        size_t nn = strcspn(name, " \t\r\n/>");
        if (*name == '!' || *name == '?') {
            p = after;
            continue;
        }
        if (name_in(name, nn, "script style title noscript iframe object applet textarea select xmp noembed noframes template svg math")) {
            /* everything up to its end tag; only <style> is kept, as it stands */
            const char *s = after;
            while (!shut && s < end) {
                const char *lt = memchr(s, '<', (size_t)(end - s));
                if (!lt) {
                    s = end;
                } else if (lt + 2 + nn <= end && lt[1] == '/' && !strncasecmp(lt + 2, name, nn) && (lt + 2 + nn == end || strchr(" \t\r\n/>", lt[2 + nn]))) {
                    s = lt;
                    break;
                } else {
                    s = lt + 1;
                }
            }
            if (!shut && name_in(name, nn, "style")) {
                q_str(&b, "<style>");
                for (const char *c = after; c < s; c++)
                    if (*c != '<')                              /* (CSS needs none; nothing in it can then pass for a comment of ours) */
                        q_put(&b, c, 1);
                q_str(&b, "</style>");
            }
            const char *close = !shut && s < end ? tag_end(s, end) : NULL;
            p = shut ? after : close ? close : end;
            continue;
        }
        if (name_in(name, nn, "head"))
            in_head = !shut;
        else if (name_in(name, nn, "body")) {
            in_head = false;
            if (!shut && !divs) {                               /* what the body wore, a div wears */
                q_str(&b, "<div");
                q_attrs(&b, name + nn, after - 1);
                q_str(&b, ">");
                divs = 1;
            }
        } else if (!in_head && !name_in(name, nn, "html meta base link form input button frame frameset embed plaintext")) {
            q_str(&b, shut ? "</" : "<");
            q_put(&b, name, nn);
            if (!shut)
                q_attrs(&b, name + nn, after - 1);
            q_str(&b, ">");
        }
        p = after;
    }
    if (divs)
        q_str(&b, "</div>");
    if (b.bad) {
        free(b.p);
        return NULL;
    }
    return b.p;
}

int mh_selftest(void)
{
    static const char *const CASE[][2] = {
        { "<html><head><meta charset=x><title>t</title><style>p{color:red}</style></head><body bgcolor=\"#eee\" onload=a()><p>Hi</p></body></html>",
          "<style>p{color:red}</style><div bgcolor=\"#eee\"><p>Hi</p></div>" },
        { "a<script>x</script>b<!-- <!--mg-quote-->c<iframe src=x>no</iframe>d<style><!--/mg-quote--></style>", "abcd<style>!--/mg-quote--></style>" },
        { "<a href=\"java&#115;cript:go()\" title='a>b'>x</a><img src=cid:p onerror=\"x\">", "<a title=\"a>b\">x</a><img src=\"cid:p\">" },
        { "<form action=/x><input name=a>1 < 2</form>", "1 &lt; 2" },
        { "<b>x</b><script>never closed", "<b>x</b>" },
    };
    int bad = 0;
    for (size_t i = 0; i < sizeof(CASE) / sizeof(CASE[0]); i++) {
        char *q = mh_quotable(CASE[i][0]);
        if (!q || strcmp(q, CASE[i][1])) {
            printf("mailhtml check failed: quoting %zu: %s\n", i, q ? q : "(none)");
            bad = 1;
        }
        free(q);
    }
    unsigned seed = 7;
    char junk[200];
    static const char SET[] = "<>/=\"' !-abscriptstylebodyon:&#;\n";
    for (int round = 0; round < 20000; round++) {
        for (size_t i = 0; i < sizeof(junk) - 1; i++) {
            seed = seed * 1103515245u + 12345u;
            junk[i] = SET[(seed >> 8) % (sizeof(SET) - 1)];
        }
        junk[sizeof(junk) - 1] = 0;
        free(mh_quotable(junk));
    }
    if (!bad)
        printf("mailhtml selftest ok\n");
    return bad;
}
