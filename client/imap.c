/*
 * imap.c - IMAP4rev1 for mellagui-mail (imap.h says how it is used). The reader cuts the server's bytes into responses (a line, and the literals that the
 * line announces with {N}), the parser turns a response into a tree, the tag of a response tells which command it ends.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "imap.h"
#include "mailoauth.h"
#include "mailmsg.h"
#include "mailnet.h"

#define IMAP_RMAX (96u << 20)           /* the most one response may be */
#define IMAP_IDLE_MS 90000              /* a command that gets no word for this long: the line is dead */
#define IMAP_LOGIN_MS 40000

struct imap_cmd {
    char tag[12];
    char *line;
    char *cont;                         /* sent when the server answers "+" */
    bool idle;                          /* IDLE: its "+" starts the waiting */
    imap_done_fn done;
    void *ud;
    struct imap_reply reply;
    struct imap_cmd *next;
};

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ================================================================ the tree ================================================================ */

static struct imap_node *mk(enum imap_nt t)
{
    struct imap_node *n = calloc(1, sizeof(*n));
    if (n)
        n->t = t;
    return n;
}

void imap_node_free(struct imap_node *n)
{
    while (n) {
        struct imap_node *nx = n->next;
        imap_node_free(n->kid);
        free(n->s);
        free(n);
        n = nx;
    }
}

static struct imap_node *parse_item(const char *p, size_t n, size_t *i, int depth)
{
    while (*i < n && p[*i] == ' ')
        (*i)++;
    if (*i >= n || p[*i] == '\r' || p[*i] == '\n')
        return NULL;
    char c = p[*i];
    if (c == '(') {
        if (depth > 16)
            return NULL;
        struct imap_node *l = mk(IN_LIST);
        if (!l)
            return NULL;
        (*i)++;
        struct imap_node **tail = &l->kid;
        for (;;) {
            while (*i < n && p[*i] == ' ')
                (*i)++;
            if (*i >= n || p[*i] == '\r' || p[*i] == '\n')
                break;                                          /* broken: what there is */
            if (p[*i] == ')') {
                (*i)++;
                break;
            }
            struct imap_node *k = parse_item(p, n, i, depth + 1);
            if (!k)
                break;
            *tail = k;
            tail = &k->next;
        }
        return l;
    }
    if (c == ')')
        return NULL;
    if (c == '"') {
        struct imap_node *s = mk(IN_STR);
        char *o = s ? malloc(n - *i + 1) : NULL;
        if (!o) {
            free(s);
            return NULL;
        }
        size_t l = 0;
        (*i)++;
        while (*i < n && p[*i] != '"' && p[*i] != '\r' && p[*i] != '\n') {
            if (p[*i] == '\\' && *i + 1 < n)
                (*i)++;
            o[l++] = p[(*i)++];
        }
        if (*i < n && p[*i] == '"')
            (*i)++;
        o[l] = 0;
        s->s = o;
        s->len = l;
        return s;
    }
    if (c == '{') {
        size_t j = *i + 1, len = 0;
        while (j < n && isdigit((unsigned char)p[j]) && len < IMAP_RMAX)
            len = len * 10 + (size_t)(p[j++] - '0');
        if (j < n && p[j] == '+')
            j++;
        if (j >= n || p[j] != '}')
            return NULL;
        j++;
        if (j < n && p[j] == '\r')
            j++;
        if (j >= n || p[j] != '\n')
            return NULL;
        j++;
        if (len > n - j)
            len = n - j;                                        /* cut short: what there is */
        struct imap_node *s = mk(IN_STR);
        char *o = s ? malloc(len + 1) : NULL;
        if (!o) {
            free(s);
            return NULL;
        }
        memcpy(o, p + j, len);
        o[len] = 0;
        s->s = o;
        s->len = len;
        *i = j + len;
        return s;
    }
    struct imap_node *a = mk(IN_ATOM);                          /* an atom; BODY[HEADER.FIELDS (FROM TO)] and [UIDNEXT 4] keep their blanks */
    if (!a)
        return NULL;
    size_t b = *i, j = *i;
    int br = 0;
    while (j < n) {
        char d = p[j];
        if (d == '[')
            br++;
        else if (d == ']' && br)
            br--;
        else if (!br && (d == ' ' || d == '(' || d == ')' || d == '\r' || d == '\n' || d == '"'))
            break;
        else if (br && (d == '\r' || d == '\n'))
            break;
        j++;
    }
    a->s = malloc(j - b + 1);
    if (!a->s) {
        free(a);
        return NULL;
    }
    memcpy(a->s, p + b, j - b);
    a->s[j - b] = 0;
    a->len = j - b;
    *i = j > b ? j : j + 1;
    return a;
}

struct imap_node *imap_parse(const char *p, size_t n, size_t *used)
{
    struct imap_node *top = mk(IN_LIST);
    if (!top)
        return NULL;
    size_t i = 0;
    struct imap_node **tail = &top->kid;
    for (;;) {
        struct imap_node *k = parse_item(p, n, &i, 0);
        if (!k)
            break;
        *tail = k;
        tail = &k->next;
    }
    while (i < n && p[i] != '\n')
        i++;
    if (i < n)
        i++;
    if (used)
        *used = i;
    return top;
}

bool imap_is(const struct imap_node *n, const char *atom)
{
    return n && n->t == IN_ATOM && n->s && !strcasecmp(n->s, atom);
}

const struct imap_node *imap_key(const struct imap_node *list, const char *key)
{
    if (!list || list->t != IN_LIST)
        return NULL;
    size_t kl = strlen(key);
    bool prefix = kl && key[kl - 1] == '[';
    for (const struct imap_node *k = list->kid; k; k = k->next)
        if (k->t == IN_ATOM && k->s && (prefix ? !strncasecmp(k->s, key, kl) : !strcasecmp(k->s, key)))
            return k->next;
    return NULL;
}

uint32_t imap_u32(const struct imap_node *n)
{
    if (!n || (n->t != IN_ATOM && n->t != IN_STR) || !n->s || !isdigit((unsigned char)n->s[0]))
        return 0;
    unsigned long v = strtoul(n->s, NULL, 10);
    return v > 0xffffffffu ? 0 : (uint32_t)v;
}

/* ================================================================ the line ================================================================ */

static void fail(struct imap *c, const char *why);

static bool buf_grow(char **b, size_t *cap, size_t need)
{
    if (need <= *cap)
        return true;
    size_t nc = *cap ? *cap : 4096;
    while (nc < need)
        nc *= 2;
    char *nb = realloc(*b, nc);
    if (!nb)
        return false;
    *b = nb;
    *cap = nc;
    return true;
}

static void flush(struct imap *c)
{
    if (c->wfd < 0 || c->connecting)
        return;
    while (c->woff < c->wlen) {
        ssize_t w = write(c->wfd, c->wbuf + c->woff, c->wlen - c->woff);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN)
                fail(c, "Writing to the server failed");
            return;
        }
        c->woff += (size_t)w;
        c->last_io_ms = now_ms();                 /* (a long upload is not a silent line) */
    }
    c->woff = c->wlen = 0;
}

static void send_bytes(struct imap *c, const char *s, size_t n)
{
    if (c->wfd < 0 && c->state != IMAP_OFF && c->rfd < 0)
        return;                                                 /* (the checks of imap_selftest have no line) */
    if (buf_grow(&c->wbuf, &c->wcap, c->wlen + n)) {
        memcpy(c->wbuf + c->wlen, s, n);
        c->wlen += n;
    }
    flush(c);
}

static void send_next(struct imap *c)
{
    if (c->infl || !c->head || c->state == IMAP_DEAD || c->state == IMAP_OFF)
        return;
    struct imap_cmd *k = c->head;
    c->head = k->next;
    if (!c->head)
        c->tail = NULL;
    k->next = NULL;
    c->infl = k;
    snprintf(k->tag, sizeof(k->tag), "A%04u", ++c->tagno % 10000);
    send_bytes(c, k->tag, strlen(k->tag));
    send_bytes(c, " ", 1);
    send_bytes(c, k->line, strlen(k->line));
    send_bytes(c, "\r\n", 2);
}

static void cmd_free(struct imap_cmd *k)
{
    if (!k)
        return;
    imap_reply_free(&k->reply);
    if (k->cont) {
        explicit_bzero(k->cont, strlen(k->cont));
        free(k->cont);
    }
    free(k->line);
    free(k);
}

void imap_reply_free(struct imap_reply *r)
{
    for (int i = 0; i < r->n; i++)
        imap_node_free(r->line[i]);
    free(r->line);
    memset(r, 0, sizeof(*r));
}

static bool enqueue(struct imap *c, imap_done_fn done, void *ud, const char *cont, const char *line, bool front)
{
    if (strpbrk(line, "\r\n") || c->state == IMAP_DEAD || c->state == IMAP_OFF)
        return false;
    struct imap_cmd *k = calloc(1, sizeof(*k));
    if (!k)
        return false;
    k->line = strdup(line);
    k->cont = cont ? strdup(cont) : NULL;
    k->done = done;
    k->ud = ud;
    k->idle = !strcmp(line, "IDLE");
    if (!k->line) {
        cmd_free(k);
        return false;
    }
    if (front || !c->tail) {
        k->next = c->head;
        c->head = k;
        if (!c->tail)
            c->tail = k;
    } else {
        c->tail->next = k;
        c->tail = k;
    }
    send_next(c);
    return true;
}

static bool vcmd(struct imap *c, imap_done_fn done, void *ud, const char *cont, const char *fmt, va_list ap)
{
    char line[4096];
    int l = vsnprintf(line, sizeof(line), fmt, ap);
    if (l < 0 || (size_t)l >= sizeof(line))
        return false;
    return enqueue(c, done, ud, cont, line, false);
}

bool imap_cmd(struct imap *c, imap_done_fn done, void *ud, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bool r = vcmd(c, done, ud, NULL, fmt, ap);
    va_end(ap);
    return r;
}

bool imap_cmd_cont(struct imap *c, imap_done_fn done, void *ud, const char *cont, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bool r = vcmd(c, done, ud, cont, fmt, ap);
    va_end(ap);
    return r;
}

bool imap_has(const struct imap *c, const char *cap)
{
    char t[64];
    snprintf(t, sizeof(t), " %s ", cap);
    for (char *p = t; *p; p++)
        *p = (char)toupper((unsigned char)*p);
    return strstr(c->caps, t) != NULL;
}

bool imap_idle(struct imap *c, imap_done_fn done, void *ud)
{
    return imap_cmd(c, done, ud, "IDLE");
}

void imap_idle_done(struct imap *c)
{
    if (!c->idling)
        return;
    c->idling = false;
    c->last_io_ms = now_ms();                                   /* (the answer is waited for from now on) */
    send_bytes(c, "DONE\r\n", 6);
}

bool imap_busy(const struct imap *c) { return c->infl || c->head || c->wlen || c->connecting || c->state == IMAP_LOGIN; }

int imap_fd(const struct imap *c) { return c->rfd; }

/* "CAPABILITY A B C" or "[CAPABILITY A B C]" tokens into c->caps. */
static void caps_from(struct imap *c, const struct imap_node *first)
{
    char t[1024] = " ";
    for (const struct imap_node *k = first; k; k = k->next) {
        if (k->t != IN_ATOM || !k->s)
            continue;
        const char *s = k->s;
        if (*s == '[')
            s++;
        size_t l = strlen(s);
        if (l && s[l - 1] == ']')
            l--;
        if (strlen(t) + l + 2 >= sizeof(t))
            break;
        size_t o = strlen(t);
        for (size_t j = 0; j < l; j++)
            t[o + j] = (char)toupper((unsigned char)s[j]);
        t[o + l] = ' ';
        t[o + l + 1] = 0;
    }
    snprintf(c->caps, sizeof(c->caps), "%s", t);
}

static void reply_add(struct imap_reply *r, struct imap_node *line)
{
    if (r->n == r->cap) {
        int nc = r->cap ? r->cap * 2 : 16;
        struct imap_node **nl = realloc(r->line, sizeof(*nl) * (size_t)nc);
        if (!nl) {
            imap_node_free(line);
            return;
        }
        r->line = nl;
        r->cap = nc;
    }
    r->line[r->n++] = line;
}

static void fail_all(struct imap *c, const char *why)
{
    struct imap_cmd *k = c->infl;
    c->infl = NULL;
    c->idling = false;
    struct imap_cmd *list = k;
    if (list)
        list->next = c->head;
    else
        list = c->head;
    c->head = c->tail = NULL;
    while (list) {
        struct imap_cmd *nx = list->next;
        list->next = NULL;
        imap_done_fn d = list->done;
        void *ud = list->ud;
        struct imap_reply r = list->reply;
        memset(&list->reply, 0, sizeof(list->reply));
        cmd_free(list);
        if (d)
            d(c, false, why, &r, ud);
        imap_reply_free(&r);
        if (c->state == IMAP_OFF)
            return;
        list = nx;
    }
}

static void fail(struct imap *c, const char *why)
{
    if (c->state == IMAP_DEAD || c->state == IMAP_OFF)
        return;
    c->state = IMAP_DEAD;
    snprintf(c->err, sizeof(c->err), "%s", why);
    if (c->pass) {
        explicit_bzero(c->pass, strlen(c->pass));
        free(c->pass);
        c->pass = NULL;
    }
    fail_all(c, why);
}


static void got_line(struct imap *c, const char *p, size_t n)
{
    c->last_io_ms = now_ms();
    if (n == 0)
        return;
    if (p[0] == '+') {
        if (c->infl && c->infl->idle) {
            c->idling = true;
        } else if (c->infl && c->infl->cont) {
            send_bytes(c, c->infl->cont, strlen(c->infl->cont));
            send_bytes(c, "\r\n", 2);
            explicit_bzero(c->infl->cont, strlen(c->infl->cont));
            free(c->infl->cont);
            c->infl->cont = NULL;
        } else if (c->infl) {
            send_bytes(c, "\r\n", 2);                           /* nothing to say: ends the dialogue */
        }
        return;
    }
    if (p[0] == '*') {
        size_t used;
        struct imap_node *t = imap_parse(p, n, &used);
        if (!t || !t->kid)
            return imap_node_free(t);
        const struct imap_node *a = t->kid->next;
        if (imap_is(a, "CAPABILITY"))
            caps_from(c, a->next);
        else if ((imap_is(a, "OK") || imap_is(a, "PREAUTH")) && a->next && a->next->t == IN_ATOM && !strncasecmp(a->next->s, "[CAPABILITY", 11))
            caps_from(c, a->next);
        else if (imap_is(a, "BYE")) {
            char bye[300] = "";
            for (const struct imap_node *k = a->next; k; k = k->next)
                if (k->t == IN_ATOM && strlen(bye) + strlen(k->s) + 2 < sizeof(bye))
                    snprintf(bye + strlen(bye), sizeof(bye) - strlen(bye), "%s%s", bye[0] ? " " : "", k->s);
            snprintf(c->err, sizeof(c->err), "%s", bye);
        }
        if (c->infl && !c->infl->idle)
            reply_add(&c->infl->reply, t);
        else {
            if (c->unsol)
                c->unsol(c, t, c->unsol_ud);
            imap_node_free(t);
        }
        return;
    }
    if (!c->infl)
        return;
    size_t tl = strlen(c->infl->tag);                           /* A0007 OK text */
    if (n < tl + 3 || strncmp(p, c->infl->tag, tl) || p[tl] != ' ')
        return;
    const char *st = p + tl + 1;
    size_t e = n;
    while (e > 0 && (p[e - 1] == '\r' || p[e - 1] == '\n'))
        e--;
    bool ok = !strncasecmp(st, "OK", 2);
    const char *tx = st + (ok ? 2 : strncasecmp(st, "NO", 2) == 0 ? 2 : 3);
    while (tx < p + e && *tx == ' ')
        tx++;
    char text[400];
    snprintf(text, sizeof(text), "%.*s", (int)(p + e - tx), tx);
    struct imap_cmd *k = c->infl;
    c->infl = NULL;
    c->idling = false;
    imap_done_fn d = k->done;
    void *ud = k->ud;
    struct imap_reply r = k->reply;
    memset(&k->reply, 0, sizeof(k->reply));
    cmd_free(k);
    if (d)
        d(c, ok, text, &r, ud);
    imap_reply_free(&r);
    if (c->state != IMAP_OFF)
        send_next(c);
}

/* The end of the response that starts at rstart, searching on from where the last look stopped. */
static bool response_end(struct imap *c, size_t *end)
{
    for (;;) {
        if (c->lit_left) {
            size_t avail = c->rlen - c->scan;
            if (avail < c->lit_left) {
                c->lit_left -= avail;
                c->scan = c->rlen;
                return false;
            }
            c->scan += c->lit_left;
            c->lit_left = 0;
        }
        char *nl = memchr(c->rbuf + c->scan, '\n', c->rlen - c->scan);
        if (!nl) {
            c->scan = c->rlen;
            return false;
        }
        size_t e = (size_t)(nl - c->rbuf);
        size_t le = e > c->rstart && c->rbuf[e - 1] == '\r' ? e - 1 : e;
        if (le > c->rstart && c->rbuf[le - 1] == '}') {                 /* a line that ends in {N}: N bytes follow */
            size_t b = le - 1;
            while (b > c->rstart && isdigit((unsigned char)c->rbuf[b - 1]))
                b--;
            size_t dl = le - 1 - b;
            if (dl && dl < 10 && b > c->rstart && c->rbuf[b - 1] == '{') {
                size_t v = (size_t)strtoul(c->rbuf + b, NULL, 10);
                if (v > IMAP_RMAX) {
                    fail(c, "The server sent a message that is too big");
                    return false;
                }
                c->lit_left = v;
                c->scan = e + 1;
                continue;
            }
        }
        *end = e + 1;
        return true;
    }
}

static void login_cap_done(struct imap *c, bool ok, const char *text, const struct imap_reply *r, void *ud);

static void login_done(struct imap *c, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)r;
    (void)ud;
    if (c->state != IMAP_LOGIN)
        return;
    if (c->pass) {
        explicit_bzero(c->pass, strlen(c->pass));
        free(c->pass);
        c->pass = NULL;
    }
    if (!ok) {
        char t[360];
        snprintf(t, sizeof(t), "The server refused the login%s%s", *text ? ": " : "", text);
        fail(c, t);
        return;
    }
    c->state = IMAP_READY;
    enqueue(c, NULL, NULL, NULL, "CAPABILITY", true);           /* (what is allowed now may be more) */
}


static void login_cap_done(struct imap *c, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)r;
    (void)ud;
    if (!ok) {
        char t[400];
        snprintf(t, sizeof(t), "The server did not answer properly: %s", text);
        fail(c, t);
        return;
    }
    if (!c->user || !c->pass)
        return;
    if (imap_has(c, "LOGINDISABLED")) {
        fail(c, "The server does not allow a login without encryption (use SSL/TLS or STARTTLS)");
        return;
    }
    const char *tok = oauth_token_of(c->pass);
    if (tok) {                                                  /* a Microsoft account: SASL XOAUTH2 with the access token */
        if (!imap_has(c, "AUTH=XOAUTH2")) {
            fail(c, "The server does not take a sign-in with a Microsoft account");
            return;
        }
        size_t rl = 0;
        char *raw = oauth_xoauth2(c->user, tok, &rl);
        char *b = raw ? malloc(rl * 2 + 16) : NULL;
        if (!b) {
            free(raw);
            fail(c, "Out of memory");
            return;
        }
        mailnet_b64((const uint8_t *)raw, rl, b);
        enqueue(c, login_done, NULL, b, "AUTHENTICATE XOAUTH2", true);
        explicit_bzero(raw, rl);
        explicit_bzero(b, strlen(b));
        free(raw);
        free(b);
        return;
    }
    if (imap_has(c, "AUTH=PLAIN")) {
        size_t ul = strlen(c->user), pl = strlen(c->pass);
        uint8_t *raw = malloc(ul + pl + 3);
        char *b = raw ? malloc((ul + pl + 3) * 2 + 8) : NULL;
        if (!b) {
            free(raw);
            fail(c, "Out of memory");
            return;
        }
        raw[0] = 0;
        memcpy(raw + 1, c->user, ul);
        raw[ul + 1] = 0;
        memcpy(raw + ul + 2, c->pass, pl);
        mailnet_b64(raw, ul + pl + 2, b);
        enqueue(c, login_done, NULL, b, "AUTHENTICATE PLAIN", true);
        explicit_bzero(raw, ul + pl + 2);
        explicit_bzero(b, strlen(b));
        free(raw);
        free(b);
        return;
    }
    char qu[512], qp[1024];
    if (!imap_quote(c->user, qu, sizeof(qu)) || !imap_quote(c->pass, qp, sizeof(qp))) {
        fail(c, "The user name or the password has a character that cannot be sent");
        return;
    }
    char line[1700];
    snprintf(line, sizeof(line), "LOGIN %s %s", qu, qp);
    enqueue(c, login_done, NULL, NULL, line, true);
    explicit_bzero(line, sizeof(line));
    explicit_bzero(qp, sizeof(qp));
}

static void start_login(struct imap *c)
{
    c->state = IMAP_LOGIN;
    enqueue(c, login_cap_done, NULL, NULL, "CAPABILITY", true);
}

/* ================================================================ the connection ================================================================ */



bool imap_open(struct imap *c, const char *host, int port, enum imap_security sec, const char *user, const char *pass)
{
    memset(c, 0, sizeof(*c));
    c->rfd = c->wfd = c->efd = -1;
    c->sec = sec;
    c->user = strdup(user ? user : "");
    c->pass = strdup(pass ? pass : "");
    c->open_ms = c->last_io_ms = now_ms();
    if (!c->user || !c->pass)
        return false;
    if (port <= 0)
        port = sec == IMAP_SSL ? 993 : 143;
    bool ok;
    if (sec == IMAP_PLAIN) {
        ok = mailnet_connect_plain(host, port, &c->rfd, &c->connecting, c->err, sizeof(c->err));
        c->wfd = c->rfd;
    } else {
        ok = mailnet_spawn_tls(host, port, sec == IMAP_STARTTLS, "imap", &c->rfd, &c->wfd, &c->efd, &c->pid);
    }
    if (!ok) {
        if (!c->err[0])
            snprintf(c->err, sizeof(c->err), "Cannot start the connection");
        c->state = IMAP_DEAD;
        return false;
    }
    int fl = fcntl(c->rfd, F_GETFL);
    fcntl(c->rfd, F_SETFL, fl | O_NONBLOCK);
    if (c->wfd != c->rfd) {
        fl = fcntl(c->wfd, F_GETFL);
        fcntl(c->wfd, F_SETFL, fl | O_NONBLOCK);
    }
    if (c->efd >= 0) {
        fl = fcntl(c->efd, F_GETFL);
        fcntl(c->efd, F_SETFL, fl | O_NONBLOCK);
    }
    start_login(c);
    return true;
}

void imap_close(struct imap *c)
{
    if (c->state == IMAP_OFF && c->rfd < 0 && c->pid <= 0)
        return;
    if (c->pid > 0) {
        kill(-c->pid, SIGTERM);
        kill(c->pid, SIGTERM);
        int st;
        for (int i = 0; i < 20; i++) {
            if (waitpid(c->pid, &st, WNOHANG) != 0)
                break;
            usleep(5000);
        }
        if (waitpid(c->pid, &st, WNOHANG) == 0) {
            kill(c->pid, SIGKILL);
            waitpid(c->pid, &st, 0);
        }
    }
    if (c->rfd >= 0)
        close(c->rfd);
    if (c->wfd >= 0 && c->wfd != c->rfd)
        close(c->wfd);
    if (c->efd >= 0)
        close(c->efd);
    c->rfd = c->wfd = c->efd = -1;                              /* (a callback below may call imap_close again) */
    c->pid = 0;
    enum imap_state was = c->state;
    c->state = IMAP_OFF;
    if (was != IMAP_DEAD && was != IMAP_OFF)
        fail_all(c, "closed");
    else
        fail_all(c, c->err);
    for (struct imap_cmd *k = c->head; k;) {
        struct imap_cmd *nx = k->next;
        cmd_free(k);
        k = nx;
    }
    cmd_free(c->infl);
    if (c->pass) {
        explicit_bzero(c->pass, strlen(c->pass));
        free(c->pass);
    }
    free(c->user);
    free(c->rbuf);
    free(c->wbuf);
    memset(c, 0, sizeof(*c));
    c->rfd = c->wfd = c->efd = -1;
}

static void reap(struct imap *c)
{
    if (c->pid > 0) {
        int st;
        if (waitpid(c->pid, &st, WNOHANG) == c->pid)
            c->pid = 0;
    }
}

static void drain_err(struct imap *c)
{
    if (c->efd < 0)
        return;
    for (;;) {
        ssize_t r = read(c->efd, c->ebuf + c->elen, sizeof(c->ebuf) - 1 - c->elen);
        if (r <= 0)
            break;
        c->elen += (size_t)r;
        c->ebuf[c->elen] = 0;
        if (c->elen >= sizeof(c->ebuf) - 1)
            c->elen = sizeof(c->ebuf) / 2;                      /* keep the tail */
    }
}

/* The bytes in rbuf [rstart, rlen) are taken apart. */
static void feed(struct imap *c)
{
    size_t end;
    while (c->state != IMAP_OFF && c->state != IMAP_DEAD && c->rstart < c->rlen && response_end(c, &end)) {
        got_line(c, c->rbuf + c->rstart, end - c->rstart);
        if (c->state == IMAP_OFF)
            return;
        c->rstart = end;
        c->scan = end;
    }
    if (c->rstart && c->state != IMAP_OFF) {
        memmove(c->rbuf, c->rbuf + c->rstart, c->rlen - c->rstart);
        c->rlen -= c->rstart;
        c->scan -= c->rstart;
        c->rstart = 0;
    }
}

static bool put_in(struct imap *c, const char *d, size_t n)
{
    if (c->rlen + n > IMAP_RMAX + 8192) {
        fail(c, "The server sent a message that is too big");
        return false;
    }
    if (!buf_grow(&c->rbuf, &c->rcap, c->rlen + n + 1)) {
        fail(c, "Out of memory");
        return false;
    }
    memcpy(c->rbuf + c->rlen, d, n);
    c->rlen += n;
    return true;
}

bool imap_pump(struct imap *c)
{
    bool changed = false;
    if (c->state == IMAP_OFF || c->state == IMAP_DEAD)
        return false;
    if (c->connecting) {
        struct pollfd p = { .fd = c->wfd, .events = POLLOUT };
        if (poll(&p, 1, 0) > 0) {
            int e = 0;
            socklen_t l = sizeof(e);
            getsockopt(c->wfd, SOL_SOCKET, SO_ERROR, &e, &l);
            if (e || (p.revents & (POLLERR | POLLHUP))) {
                fail(c, "The server refused the connection (is the port right?)");
                return true;
            }
            c->connecting = false;
            changed = true;
        }
    }
    flush(c);
    if (c->state == IMAP_DEAD)
        return true;
    if (!c->connecting && c->rfd >= 0) {
        for (int round = 0; round < 64; round++) {
            char tmp[65536];
            ssize_t r = read(c->rfd, tmp, sizeof(tmp));
            if (r > 0) {
                changed = true;
                c->last_io_ms = now_ms();
                if (!put_in(c, tmp, (size_t)r))
                    return true;
                feed(c);
                if (c->state == IMAP_OFF || c->state == IMAP_DEAD)
                    return true;
                continue;
            }
            if (r < 0 && (errno == EAGAIN || errno == EINTR))
                break;
            drain_err(c);                                       /* 0 or an error: the line is gone */
            reap(c);
            char why[400];
            if (c->err[0] && c->state != IMAP_DEAD) {
                snprintf(why, sizeof(why), "The server closed the connection: %s", c->err);
                c->err[0] = 0;
            } else {
                mailnet_explain(c->ebuf, why, sizeof(why));
                if (!c->pid && !c->ebuf[0])
                    snprintf(why, sizeof(why), "The server closed the connection");
            }
            fail(c, why);
            return true;
        }
    }
    drain_err(c);
    int64_t t = now_ms();
    if (c->state == IMAP_LOGIN && t - c->open_ms > IMAP_LOGIN_MS) {
        drain_err(c);
        char why[400];
        if (c->ebuf[0])
            mailnet_explain(c->ebuf, why, sizeof(why));
        else
            snprintf(why, sizeof(why), "The server did not answer");
        fail(c, why);
        return true;
    }
    if (c->infl && !c->idling && t - c->last_io_ms > IMAP_IDLE_MS) {
        fail(c, "The server stopped answering");
        return true;
    }
    send_next(c);
    return changed;
}

/* ================================================================ arguments ================================================================ */

bool imap_quote(const char *s, char *out, size_t cap)
{
    size_t o = 0;
    if (cap < 3)
        return false;
    out[o++] = '"';
    for (; *s; s++) {
        if (*s == '\r' || *s == '\n')
            return false;
        if (*s == '"' || *s == '\\') {
            if (o + 2 >= cap)
                return false;
            out[o++] = '\\';
        }
        if (o + 2 >= cap)
            return false;
        out[o++] = *s;
    }
    out[o++] = '"';
    out[o] = 0;
    return true;
}

bool imap_folder_arg(const char *utf8, char *out, size_t cap)
{
    char *u = mm_utf7_encode(utf8);
    if (!u)
        return false;
    bool r = imap_quote(u, out, cap);
    free(u);
    return r;
}

/* ================================================================ reading what the server says ================================================================ */

unsigned imap_flags_from(const struct imap_node *list)
{
    unsigned f = 0;
    if (!list || list->t != IN_LIST)
        return 0;
    for (const struct imap_node *k = list->kid; k; k = k->next) {
        if (k->t != IN_ATOM)
            continue;
        if (!strcasecmp(k->s, "\\Seen"))
            f |= IMAP_SEEN;
        else if (!strcasecmp(k->s, "\\Answered"))
            f |= IMAP_ANSWERED;
        else if (!strcasecmp(k->s, "\\Flagged"))
            f |= IMAP_FLAGGED;
        else if (!strcasecmp(k->s, "\\Deleted"))
            f |= IMAP_DELETED;
        else if (!strcasecmp(k->s, "\\Draft"))
            f |= IMAP_DRAFT;
        else if (!strcasecmp(k->s, "$Forwarded"))
            f |= IMAP_FORWARDED;
    }
    return f;
}

bool imap_folder_from(const struct imap_node *line, struct imap_folder *f)
{
    if (!line || line->t != IN_LIST || !line->kid)
        return false;
    const struct imap_node *k = line->kid->next;
    if (!imap_is(k, "LIST") && !imap_is(k, "LSUB"))
        return false;
    const struct imap_node *fl = k->next, *dl = fl ? fl->next : NULL, *nm = dl ? dl->next : NULL;
    if (!fl || fl->t != IN_LIST || !nm || !nm->s)
        return false;
    memset(f, 0, sizeof(*f));
    f->messages = f->unseen = -1;
    f->delim = dl->t == IN_STR && dl->s[0] ? dl->s[0] : 0;
    for (const struct imap_node *a = fl->kid; a; a = a->next) {
        if (a->t != IN_ATOM)
            continue;
        if (!strcasecmp(a->s, "\\Noselect") || !strcasecmp(a->s, "\\NonExistent"))
            f->attr |= IMAP_F_NOSELECT;
        else if (!strcasecmp(a->s, "\\Sent"))
            f->attr |= IMAP_F_SENT;
        else if (!strcasecmp(a->s, "\\Trash"))
            f->attr |= IMAP_F_TRASH;
        else if (!strcasecmp(a->s, "\\Drafts"))
            f->attr |= IMAP_F_DRAFTS;
        else if (!strcasecmp(a->s, "\\Junk"))
            f->attr |= IMAP_F_JUNK;
        else if (!strcasecmp(a->s, "\\Archive"))
            f->attr |= IMAP_F_ARCHIVE;
        else if (!strcasecmp(a->s, "\\Flagged"))
            f->attr |= IMAP_F_FLAGGED;
    }
    snprintf(f->path, sizeof(f->path), "%s", nm->s);
    if (!strcasecmp(f->path, "INBOX"))
        f->attr |= IMAP_F_INBOX;
    char *d = mm_utf7_decode(f->path);
    snprintf(f->name, sizeof(f->name), "%s", d ? d : f->path);
    free(d);
    return true;
}

static char *dup_or_empty(const char *s)
{
    char *r = strdup(s ? s : "");
    return r;
}

bool imap_msg_from(const struct imap_node *line, struct imap_msg *m)
{
    memset(m, 0, sizeof(*m));
    if (!line || line->t != IN_LIST || !line->kid)
        return false;
    const struct imap_node *k = line->kid->next;
    if (!k || !k->next || !imap_is(k->next, "FETCH") || !k->next->next || k->next->next->t != IN_LIST)
        return false;
    const struct imap_node *it = k->next->next;
    m->uid = imap_u32(imap_key(it, "UID"));
    if (!m->uid)
        return false;
    m->flags = imap_flags_from(imap_key(it, "FLAGS"));
    m->size = imap_u32(imap_key(it, "RFC822.SIZE"));
    const struct imap_node *idn = imap_key(it, "INTERNALDATE");
    time_t internal = idn && idn->t == IN_STR ? mm_date(idn->s) : 0;
    const struct imap_node *h = imap_key(it, "BODY[");
    const char *hs = h && h->t == IN_STR ? h->s : "";
    size_t hl = h && h->t == IN_STR ? h->len : 0;
    char *from = mm_header_value(hs, hl, "From"), *to = mm_header_value(hs, hl, "To"), *sj = mm_header_value(hs, hl, "Subject");
    char *dt = mm_header_value(hs, hl, "Date"), *mid = mm_header_value(hs, hl, "Message-ID");
    char nm[200], ad[256];
    mm_address(from, nm, sizeof(nm), ad, sizeof(ad));
    m->from = dup_or_empty(nm[0] ? nm : ad);
    m->from_addr = dup_or_empty(ad);
    mm_address(to, nm, sizeof(nm), ad, sizeof(ad));
    m->to = dup_or_empty(nm[0] ? nm : ad);
    char *d = sj ? mm_decode_words(sj) : NULL;
    m->subject = dup_or_empty(d);
    m->msgid = dup_or_empty(mid);
    char *refs = mm_header_value(hs, hl, "References"), *irt = mm_header_value(hs, hl, "In-Reply-To");
    size_t rl = (refs ? strlen(refs) : 0) + (irt ? strlen(irt) : 0) + 2;
    m->ref = malloc(rl);
    if (m->ref)
        snprintf(m->ref, rl, "%s %s", refs ? refs : "", irt ? irt : "");
    free(refs);
    free(irt);
    m->date = mm_date(dt);
    if (!m->date)
        m->date = internal;
    free(d);
    free(from);
    free(to);
    free(sj);
    free(dt);
    free(mid);
    return true;
}

void imap_msg_free(struct imap_msg *m)
{
    free(m->subject);
    free(m->from);
    free(m->from_addr);
    free(m->to);
    free(m->msgid);
    free(m->ref);
    memset(m, 0, sizeof(*m));
}

bool imap_status_from(const struct imap_node *line, char *path, size_t pn, int *messages, int *unseen)
{
    if (!line || line->t != IN_LIST || !line->kid)
        return false;
    const struct imap_node *k = line->kid->next;
    if (!imap_is(k, "STATUS") || !k->next || !k->next->s || !k->next->next || k->next->next->t != IN_LIST)
        return false;
    snprintf(path, pn, "%s", k->next->s);
    const struct imap_node *l = k->next->next;
    const struct imap_node *m = imap_key(l, "MESSAGES"), *u = imap_key(l, "UNSEEN");
    *messages = m ? (int)imap_u32(m) : -1;
    *unseen = u ? (int)imap_u32(u) : -1;
    return true;
}

bool imap_body_from(const struct imap_node *line, uint32_t *uid, const char **data, size_t *len)
{
    if (!line || line->t != IN_LIST || !line->kid)
        return false;
    const struct imap_node *k = line->kid->next;
    if (!k || !k->next || !imap_is(k->next, "FETCH") || !k->next->next || k->next->next->t != IN_LIST)
        return false;
    const struct imap_node *it = k->next->next, *b = imap_key(it, "BODY[");
    if (!b || b->t != IN_STR)
        return false;
    *uid = imap_u32(imap_key(it, "UID"));
    *data = b->s;
    *len = b->len;
    return true;
}

long imap_reply_exists(const struct imap_reply *r)
{
    long v = -1;
    for (int i = 0; i < r->n; i++) {
        const struct imap_node *k = r->line[i]->kid;
        if (k && k->next && k->next->next && imap_is(k->next->next, "EXISTS") && isdigit((unsigned char)k->next->s[0]))
            v = atol(k->next->s);
    }
    return v;
}

long imap_reply_code(const struct imap_reply *r, const char *code)
{
    size_t cl = strlen(code);
    for (int i = 0; i < r->n; i++) {
        const struct imap_node *k = r->line[i]->kid;
        if (!k || !k->next || !imap_is(k->next, "OK") || !k->next->next || k->next->next->t != IN_ATOM)
            continue;
        const char *s = k->next->next->s;
        if (s[0] == '[' && !strncasecmp(s + 1, code, cl) && s[1 + cl] == ' ')
            return atol(s + 2 + cl);
    }
    return -1;
}

/* ================================================================ checks ================================================================ */

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "imap selftest: line %d: %s\n", __LINE__, #c); \
            bad++; \
        } \
    } while (0)

struct st_got {
    bool ok;
    int calls;
    char text[100];
    int lines;
    struct imap_msg msg[4];
    int nmsg;
    long exists, uidnext;
    char *body;
    size_t blen;
};

static void st_done(struct imap *c, bool ok, const char *text, const struct imap_reply *r, void *ud)
{
    (void)c;
    struct st_got *g = ud;
    g->ok = ok;
    g->calls++;
    snprintf(g->text, sizeof(g->text), "%s", text);
    g->lines = r->n;
    g->exists = imap_reply_exists(r);
    g->uidnext = imap_reply_code(r, "UIDNEXT");
    for (int i = 0; i < r->n; i++) {
        struct imap_msg m;
        if (g->nmsg < 4 && imap_msg_from(r->line[i], &m))
            g->msg[g->nmsg++] = m;
        uint32_t uid;
        const char *d;
        size_t l;
        if (imap_body_from(r->line[i], &uid, &d, &l)) {
            free(g->body);
            g->body = malloc(l + 1);
            if (g->body) {
                memcpy(g->body, d, l);
                g->body[l] = 0;
                g->blen = l;
            }
        }
    }
}

#define PARSE(lit) imap_parse(lit, strlen(lit), &used)

int imap_selftest(void)
{
    int bad = 0;
    size_t used;
    static const char L1[] = "* 12 FETCH (UID 4 FLAGS (\\Seen \\Flagged) BODY[HEADER.FIELDS (FROM SUBJECT)] {13}\r\nFrom: a@b.c\r\n)\r\n";
    struct imap_node *t = imap_parse(L1, sizeof(L1) - 1, &used);
    CHECK(t && used == sizeof(L1) - 1);
    const struct imap_node *it = t && t->kid && t->kid->next && t->kid->next->next ? t->kid->next->next->next : NULL;
    CHECK(it && it->t == IN_LIST && imap_u32(imap_key(it, "UID")) == 4);
    CHECK((imap_flags_from(imap_key(it, "FLAGS")) & (IMAP_SEEN | IMAP_FLAGGED)) == (IMAP_SEEN | IMAP_FLAGGED));
    const struct imap_node *b = imap_key(it, "BODY[");
    CHECK(b && b->t == IN_STR && b->len == 13 && !memcmp(b->s, "From: a@b.c\r\n", 13));
    imap_node_free(t);

    t = PARSE("* LIST (\\HasNoChildren \\Sent) \"/\" \"Saadetud &AOQ-\"\r\n");
    struct imap_folder f;
    CHECK(imap_folder_from(t, &f) && (f.attr & IMAP_F_SENT) && f.delim == '/' && !strcmp(f.path, "Saadetud &AOQ-") && !strcmp(f.name, "Saadetud \xc3\xa4"));
    imap_node_free(t);
    t = PARSE("* LIST (\\Noselect) NIL INBOX\r\n");
    CHECK(imap_folder_from(t, &f) && (f.attr & (IMAP_F_NOSELECT | IMAP_F_INBOX)) == (IMAP_F_NOSELECT | IMAP_F_INBOX) && !f.delim);
    imap_node_free(t);
    char p[100];
    int m1, u1;
    t = PARSE("* STATUS \"INBOX\" (MESSAGES 231 UNSEEN 7)\r\n");
    CHECK(imap_status_from(t, p, sizeof(p), &m1, &u1) && !strcmp(p, "INBOX") && m1 == 231 && u1 == 7);
    imap_node_free(t);
    t = PARSE("* OK [UIDNEXT 4392] Predicted next UID\r\n* broken ((((\r\n");
    CHECK(t && t->kid && used == 40);
    imap_node_free(t);
    t = PARSE("* 1 FETCH (BODY[] {99999}\r\nshort");                /* a literal cut short: no crash */
    imap_node_free(t);

    char q[40];
    CHECK(imap_quote("a\"b\\c", q, sizeof(q)) && !strcmp(q, "\"a\\\"b\\\\c\""));
    CHECK(!imap_quote("a\nb", q, sizeof(q)) && !imap_quote("0123456789012345678901234567890123456789", q, sizeof(q)));
    CHECK(imap_folder_arg("R\xc3\xa4mps", q, sizeof(q)) && !strcmp(q, "\"R&AOQ-mps\""));

    /* the reader: a command, answers cut anywhere, a literal that holds a "line end" and a "{3}" */
    struct imap c;
    memset(&c, 0, sizeof(c));
    c.rfd = c.wfd = c.efd = -1;
    c.state = IMAP_READY;
    struct st_got g;
    memset(&g, 0, sizeof(g));
    CHECK(imap_cmd(&c, st_done, &g, "UID FETCH 4 (UID BODY.PEEK[])"));
    CHECK(c.infl && !strcmp(c.infl->tag, "A0001"));
    static const char ANS[] = "* 3 EXISTS\r\n* OK [UIDNEXT 77] x\r\n* 3 FETCH (UID 4 BODY[] {20}\r\nline {3}\r\nnot lit {2}\r\n)\r\nA0001 OK Fetch completed\r\n";
    for (size_t i = 0; i < sizeof(ANS) - 1; i += 7) {                                /* seven bytes at a time */
        size_t l = sizeof(ANS) - 1 - i < 7 ? sizeof(ANS) - 1 - i : 7;
        CHECK(put_in(&c, ANS + i, l));
        feed(&c);
    }
    CHECK(g.calls == 1 && g.ok && !strcmp(g.text, "Fetch completed") && g.exists == 3 && g.uidnext == 77);
    CHECK(g.body && g.blen == 20 && !strncmp(g.body, "line {3}\r\nnot lit {", 19));
    free(g.body);
    for (int i = 0; i < g.nmsg; i++)
        imap_msg_free(&g.msg[i]);

    memset(&g, 0, sizeof(g));
    CHECK(imap_cmd(&c, st_done, &g, "UID FETCH 1:2 (UID FLAGS RFC822.SIZE INTERNALDATE BODY.PEEK[HEADER.FIELDS (FROM SUBJECT DATE)])"));
    static const char H[] = "From: =?utf-8?Q?J=C3=A4rve?= <j@x.ee>\r\nSubject: =?utf-8?B?VMOkbmF2YQ==?= kiri\r\nDate: Tue, 1 Jul 2003 10:52:37 +0200\r\n\r\n";
    char big[800];
    int bl = snprintf(big, sizeof(big), "* 1 FETCH (UID 9 FLAGS () RFC822.SIZE 1234 INTERNALDATE \"17-Jul-1996 02:44:25 -0700\" BODY[HEADER.FIELDS (FROM SUBJECT DATE)] {%zu}\r\n%s)\r\n"
                      "* 2 FETCH (UID 10 FLAGS (\\Seen) BODY[HEADER.FIELDS (FROM)] {0}\r\n)\r\nA0002 OK done\r\n", sizeof(H) - 1, H);
    CHECK(put_in(&c, big, (size_t)bl));
    feed(&c);
    CHECK(g.calls == 1 && g.nmsg == 2 && g.msg[0].uid == 9 && g.msg[0].size == 1234 && !(g.msg[0].flags & IMAP_SEEN) && (g.msg[1].flags & IMAP_SEEN));
    CHECK(!strcmp(g.msg[0].from, "J\xc3\xa4rve") && !strcmp(g.msg[0].from_addr, "j@x.ee") && !strcmp(g.msg[0].subject, "T\xc3\xa4nava kiri") && g.msg[0].date == 1057049557);
    CHECK(g.msg[1].subject && !g.msg[1].subject[0] && g.msg[1].date == 0);
    for (int i = 0; i < g.nmsg; i++)
        imap_msg_free(&g.msg[i]);
    free(g.body);

    memset(&g, 0, sizeof(g));
    CHECK(imap_cmd(&c, st_done, &g, "NOOP") && imap_cmd(&c, st_done, &g, "NOOP"));
    CHECK(put_in(&c, "A0003 NO sorry\r\nA0004 BAD what\r\n", strlen("A0003 NO sorry\r\nA0004 BAD what\r\n")));
    feed(&c);
    CHECK(g.calls == 2 && !g.ok && !strcmp(g.text, "what"));
    CHECK(!imap_cmd(&c, NULL, NULL, "NOOP\r\nDELE 1"));

    snprintf(c.caps, sizeof(c.caps), " IMAP4REV1 IDLE MOVE ");
    CHECK(imap_has(&c, "move") && !imap_has(&c, "NAMESPACE"));
    c.infl = NULL;
    free(c.rbuf);
    free(c.wbuf);
    printf("imap selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
