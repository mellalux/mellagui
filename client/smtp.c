/*
 * smtp.c - sending one mail (smtp.h says how).
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "mailnet.h"
#include "smtp.h"
#include "mailoauth.h"

#define SMTP_IDLE_MS 60000
#define SMTP_OPEN_MS 40000

enum { ST_GREET, ST_EHLO, ST_AUTH, ST_AUTH_USER, ST_AUTH_PASS, ST_FROM, ST_RCPT, ST_DATA, ST_BODY, ST_QUIT };

static int64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool grow(char **b, size_t *cap, size_t need)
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

static void wipe(char **p)
{
    if (*p) {
        explicit_bzero(*p, strlen(*p));
        free(*p);
        *p = NULL;
    }
}

static void fail(struct smtp *s, const char *why)
{
    if (s->state == SMTP_FAILED || s->state == SMTP_DONE)
        return;
    s->state = SMTP_FAILED;
    snprintf(s->err, sizeof(s->err), "%s", why);
    wipe(&s->pass);
}

static void flush(struct smtp *s)
{
    if (s->wfd < 0 || s->connecting)
        return;
    while (s->woff < s->wlen) {
        ssize_t w = write(s->wfd, s->wbuf + s->woff, s->wlen - s->woff);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            if (errno != EAGAIN)
                fail(s, "Writing to the server failed");
            return;
        }
        s->woff += (size_t)w;
        s->last_io_ms = now_ms();                 /* (a long upload is not a silent line) */
    }
    s->woff = s->wlen = 0;
}

static void put(struct smtp *s, const char *d, size_t n)
{
    if (s->wfd < 0 && s->rfd < 0)
        return;
    if (grow(&s->wbuf, &s->wcap, s->wlen + n)) {
        memcpy(s->wbuf + s->wlen, d, n);
        s->wlen += n;
    }
}

static void line(struct smtp *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void line(struct smtp *s, const char *fmt, ...)
{
    char t[2200];
    va_list ap;
    va_start(ap, fmt);
    int l = vsnprintf(t, sizeof(t) - 2, fmt, ap);
    va_end(ap);
    if (l < 0)
        return;
    if ((size_t)l > sizeof(t) - 3)
        l = (int)sizeof(t) - 3;
    t[l++] = '\r';
    t[l++] = '\n';
    put(s, t, (size_t)l);
    flush(s);
}

char *smtp_stuff(const char *msg, size_t n, size_t *outlen)
{
    char *o = malloc(n * 2 + 16);
    if (!o)
        return NULL;
    size_t l = 0;
    bool bol = true;
    for (size_t i = 0; i < n; i++) {
        char c = msg[i];
        if (c == '\r' && i + 1 < n && msg[i + 1] == '\n')
            continue;                                           /* (written with the LF below) */
        if (c == '\r')
            continue;
        if (bol && c == '.')
            o[l++] = '.';
        if (c == '\n') {
            o[l++] = '\r';
            o[l++] = '\n';
            bol = true;
            continue;
        }
        o[l++] = c;
        bol = false;
    }
    if (!bol) {
        o[l++] = '\r';
        o[l++] = '\n';
    }
    memcpy(o + l, ".\r\n", 3);
    l += 3;
    o[l] = 0;
    if (outlen)
        *outlen = l;
    return o;
}

/* An address the server may be told: no blanks, brackets, quotes or control characters. */
static bool addr_ok(const char *a)
{
    if (!*a || strlen(a) > 254 || !strchr(a, '@'))
        return false;
    for (; *a; a++)
        if ((unsigned char)*a <= ' ' || strchr("<>\"\\,;()[]", *a) || (unsigned char)*a == 0x7f)
            return false;
    return true;
}

bool smtp_start(struct smtp *s, const char *host, int port, enum imap_security sec, const char *user, const char *pass, const char *from, const char *const *rcpt, int nrcpt,
                const char *msg, size_t msglen)
{
    memset(s, 0, sizeof(*s));
    s->rfd = s->wfd = s->efd = -1;
    s->sec = sec;
    s->state = SMTP_FAILED;
    if (!addr_ok(from) || nrcpt < 1) {
        snprintf(s->err, sizeof(s->err), "There is no valid sender or receiver address");
        return false;
    }
    s->rcpt = calloc((size_t)nrcpt, sizeof(char *));
    if (!s->rcpt)
        return false;
    for (int i = 0; i < nrcpt; i++) {
        if (!addr_ok(rcpt[i])) {
            snprintf(s->err, sizeof(s->err), "\"%.100s\" is not an address I can send to", rcpt[i]);
            smtp_close(s);
            s->state = SMTP_FAILED;
            return false;
        }
        s->rcpt[i] = strdup(rcpt[i]);
        s->nrcpt = i + 1;
    }
    s->from = strdup(from);
    s->user = strdup(user ? user : "");
    s->pass = strdup(pass ? pass : "");
    s->msg = smtp_stuff(msg, msglen, &s->msglen);
    s->open_ms = s->last_io_ms = now_ms();
    if (!s->from || !s->user || !s->pass || !s->msg) {
        snprintf(s->err, sizeof(s->err), "Out of memory");
        return false;
    }
    if (port <= 0)
        port = sec == IMAP_SSL ? 465 : sec == IMAP_STARTTLS ? 587 : 25;
    bool ok;
    if (sec == IMAP_PLAIN) {
        ok = mailnet_connect_plain(host, port, &s->rfd, &s->connecting, s->err, sizeof(s->err));
        s->wfd = s->rfd;
    } else {
        ok = mailnet_spawn_tls(host, port, sec == IMAP_STARTTLS, "smtp", &s->rfd, &s->wfd, &s->efd, &s->pid);
    }
    if (!ok) {
        if (!s->err[0])
            snprintf(s->err, sizeof(s->err), "Cannot start the connection");
        return false;
    }
    fcntl(s->rfd, F_SETFL, fcntl(s->rfd, F_GETFL) | O_NONBLOCK);
    if (s->wfd != s->rfd)
        fcntl(s->wfd, F_SETFL, fcntl(s->wfd, F_GETFL) | O_NONBLOCK);
    if (s->efd >= 0)
        fcntl(s->efd, F_SETFL, fcntl(s->efd, F_GETFL) | O_NONBLOCK);
    s->state = SMTP_RUNNING;
    s->err[0] = 0;
    if (sec == IMAP_STARTTLS) {                                 /* openssl did the greeting and the STARTTLS: say EHLO again inside */
        s->step = ST_EHLO;
        char hn[80] = "localhost";
        gethostname(hn, sizeof(hn) - 1);
        line(s, "EHLO %s", hn[0] && !strpbrk(hn, " \r\n") ? hn : "localhost");
    } else {
        s->step = ST_GREET;
    }
    return true;
}

int smtp_fd(const struct smtp *s) { return s->rfd; }

static bool can_plain(const struct smtp *s) { return strstr(s->caps, " AUTH ") && (strstr(s->caps, " PLAIN ") || strstr(s->caps, "=PLAIN ")); }
static bool can_login(const struct smtp *s) { return strstr(s->caps, " LOGIN ") || strstr(s->caps, "=LOGIN "); }

static void next_rcpt_or_data(struct smtp *s)
{
    if (s->rcpt_i < s->nrcpt) {
        s->step = ST_RCPT;
        line(s, "RCPT TO:<%s>", s->rcpt[s->rcpt_i]);
    } else {
        s->step = ST_DATA;
        line(s, "DATA");
    }
}

static void send_from(struct smtp *s)
{
    s->step = ST_FROM;
    line(s, "MAIL FROM:<%s>", s->from);
}

/* One whole reply (all its lines): `code`, and `text` = the last line's words. */
static void got_reply(struct smtp *s, int code, const char *text, const char *all)
{
    char why[500];
    switch (s->step) {
    case ST_GREET:
        if (code != 220) {
            snprintf(why, sizeof(why), "The server did not greet us: %d %s", code, text);
            return fail(s, why);
        }
        s->step = ST_EHLO;
        {
            char hn[80] = "localhost";
            gethostname(hn, sizeof(hn) - 1);
            line(s, "EHLO %s", hn[0] && !strpbrk(hn, " \r\n") ? hn : "localhost");
        }
        break;
    case ST_EHLO: {
        if (code != 250) {
            snprintf(why, sizeof(why), "The server refused EHLO: %d %s", code, text);
            return fail(s, why);
        }
        size_t o = 1;
        s->caps[0] = ' ';
        for (const char *p = all; *p && o + 2 < sizeof(s->caps); p++) {
            if (*p == '\n') {
                s->caps[o++] = ' ';
                continue;
            }
            if (*p != '\r')
                s->caps[o++] = (char)toupper((unsigned char)*p);
        }
        s->caps[o] = 0;
        if (s->user[0] && oauth_token_of(s->pass)) {              /* a Microsoft account */
            if (!strstr(s->caps, "XOAUTH2"))
                return fail(s, "The server does not take a sign-in with a Microsoft account");
            size_t rl = 0;
            char *raw = oauth_xoauth2(s->user, oauth_token_of(s->pass), &rl);
            char *b = raw ? malloc(rl * 2 + 16) : NULL;
            if (!b) {
                free(raw);
                return fail(s, "Out of memory");
            }
            mailnet_b64((const uint8_t *)raw, rl, b);
            s->step = ST_AUTH;
            line(s, "AUTH XOAUTH2 %s", b);
            explicit_bzero(raw, rl);
            explicit_bzero(b, strlen(b));
            free(raw);
            free(b);
        } else if (s->user[0] && (can_plain(s) || can_login(s))) {
            if (can_plain(s)) {
                size_t ul = strlen(s->user), pl = strlen(s->pass);
                uint8_t *raw = malloc(ul + pl + 3);
                char *b = raw ? malloc((ul + pl + 3) * 2 + 8) : NULL;
                if (!b) {
                    free(raw);
                    return fail(s, "Out of memory");
                }
                raw[0] = 0;
                memcpy(raw + 1, s->user, ul);
                raw[ul + 1] = 0;
                memcpy(raw + ul + 2, s->pass, pl);
                mailnet_b64(raw, ul + pl + 2, b);
                s->step = ST_AUTH;
                line(s, "AUTH PLAIN %s", b);
                explicit_bzero(raw, ul + pl + 2);
                explicit_bzero(b, strlen(b));
                free(raw);
                free(b);
            } else {
                s->step = ST_AUTH_USER;
                line(s, "AUTH LOGIN");
            }
        } else if (s->user[0] && s->sec != IMAP_PLAIN) {
            /* nothing to log in with: some servers take mail from their own network without it; the sender's refusal will say so */
            send_from(s);
        } else {
            send_from(s);
        }
        break;
    }
    case ST_AUTH_USER:
    case ST_AUTH_PASS: {
        if (code != 334) {
            snprintf(why, sizeof(why), "The server refused the login: %d %s", code, text);
            return fail(s, why);
        }
        const char *v = s->step == ST_AUTH_USER ? s->user : s->pass;
        char *b = malloc(strlen(v) * 2 + 8);
        if (!b)
            return fail(s, "Out of memory");
        mailnet_b64((const uint8_t *)v, strlen(v), b);
        s->step = s->step == ST_AUTH_USER ? ST_AUTH_PASS : ST_AUTH;
        line(s, "%s", b);
        explicit_bzero(b, strlen(b));
        free(b);
        break;
    }
    case ST_AUTH:
        wipe(&s->pass);
        if (code != 235) {
            snprintf(why, sizeof(why), "The server refused the login: %d %s", code, text);
            return fail(s, why);
        }
        send_from(s);
        break;
    case ST_FROM:
        if (code != 250) {
            snprintf(why, sizeof(why), "The server refused the sender: %d %s", code, text);
            return fail(s, why);
        }
        s->rcpt_i = 0;
        next_rcpt_or_data(s);
        break;
    case ST_RCPT:
        if (code != 250 && code != 251) {
            snprintf(why, sizeof(why), "The server refused %.100s: %d %s", s->rcpt[s->rcpt_i], code, text);
            return fail(s, why);
        }
        s->rcpt_i++;
        next_rcpt_or_data(s);
        break;
    case ST_DATA:
        if (code != 354) {
            snprintf(why, sizeof(why), "The server would not take the message: %d %s", code, text);
            return fail(s, why);
        }
        s->step = ST_BODY;
        put(s, s->msg, s->msglen);
        flush(s);
        break;
    case ST_BODY:
        if (code != 250) {
            snprintf(why, sizeof(why), "The server refused the message: %d %s", code, text);
            return fail(s, why);
        }
        s->step = ST_QUIT;
        line(s, "QUIT");
        s->state = SMTP_DONE;                                   /* (the server has it; its goodbye does not matter) */
        wipe(&s->pass);
        break;
    default:
        break;
    }
}

/* The replies in rbuf: a reply is lines "250-x" ... "250 y". */
static void feed(struct smtp *s)
{
    for (;;) {
        size_t pos = 0;
        bool whole = false;
        while (pos < s->rlen) {
            char *nl = memchr(s->rbuf + pos, '\n', s->rlen - pos);
            if (!nl)
                break;
            size_t e = (size_t)(nl - s->rbuf);
            if (e - pos >= 4 && isdigit((unsigned char)s->rbuf[pos]) && s->rbuf[pos + 3] == ' ') {
                whole = true;
                pos = e + 1;
                break;
            }
            pos = e + 1;
        }
        if (!whole)
            return;
        char *all = malloc(pos + 1);
        if (!all)
            return fail(s, "Out of memory");
        memcpy(all, s->rbuf, pos);
        all[pos] = 0;
        memmove(s->rbuf, s->rbuf + pos, s->rlen - pos);
        s->rlen -= pos;
        /* the words of every line (after "250-" / "250 ") are `words`, the last line's are `text` */
        char *words = malloc(pos + 1), *text = all;
        if (!words) {
            free(all);
            return fail(s, "Out of memory");
        }
        size_t wl = 0;
        int code = atoi(all);
        for (char *l = all; *l;) {
            char *e = strchr(l, '\n');
            size_t ll = e ? (size_t)(e - l) : strlen(l);
            if (ll >= 4) {
                memcpy(words + wl, l + 4, ll - 4);
                wl += ll - 4;
                if (words[wl - 1] == '\r')
                    wl--;
                words[wl++] = '\n';
                text = l + 4;
            }
            l = e ? e + 1 : l + ll;
        }
        words[wl] = 0;
        char last[300];
        snprintf(last, sizeof(last), "%.*s", (int)strcspn(text, "\r\n"), text);
        got_reply(s, code, last, words);
        free(words);
        free(all);
        if (s->state != SMTP_RUNNING)
            return;
    }
}

bool smtp_pump(struct smtp *s)
{
    bool changed = false;
    if (s->state != SMTP_RUNNING)
        return false;
    if (s->connecting) {
        struct pollfd p = { .fd = s->wfd, .events = POLLOUT };
        if (poll(&p, 1, 0) > 0) {
            int e = 0;
            socklen_t l = sizeof(e);
            getsockopt(s->wfd, SOL_SOCKET, SO_ERROR, &e, &l);
            if (e || (p.revents & (POLLERR | POLLHUP))) {
                fail(s, "The server refused the connection (is the port right?)");
                return true;
            }
            s->connecting = false;
            changed = true;
        }
    }
    flush(s);
    if (s->state != SMTP_RUNNING)
        return true;
    for (int round = 0; !s->connecting && round < 64; round++) {
        char tmp[16384];
        ssize_t r = read(s->rfd, tmp, sizeof(tmp));
        if (r > 0) {
            changed = true;
            s->last_io_ms = now_ms();
            if (s->rlen + (size_t)r > (1u << 20) || !grow(&s->rbuf, &s->rcap, s->rlen + (size_t)r + 1)) {
                fail(s, "The server sent too much");
                return true;
            }
            memcpy(s->rbuf + s->rlen, tmp, (size_t)r);
            s->rlen += (size_t)r;
            feed(s);
            if (s->state != SMTP_RUNNING)
                return true;
            continue;
        }
        if (r < 0 && (errno == EAGAIN || errno == EINTR))
            break;
        if (s->efd >= 0) {
            ssize_t e = read(s->efd, s->ebuf, sizeof(s->ebuf) - 1);
            s->elen = e > 0 ? (size_t)e : 0;
            s->ebuf[s->elen] = 0;
        }
        char why[400];
        if (s->ebuf[0])
            mailnet_explain(s->ebuf, why, sizeof(why));
        else
            snprintf(why, sizeof(why), "The server closed the connection");
        fail(s, why);
        return true;
    }
    int64_t t = now_ms();
    if (s->step == ST_GREET || s->step == ST_EHLO ? t - s->open_ms > SMTP_OPEN_MS : t - s->last_io_ms > SMTP_IDLE_MS) {
        char why[400];
        if (s->efd >= 0) {
            ssize_t e = read(s->efd, s->ebuf, sizeof(s->ebuf) - 1);
            if (e > 0) {
                s->ebuf[e] = 0;
                mailnet_explain(s->ebuf, why, sizeof(why));
                fail(s, why);
                return true;
            }
        }
        fail(s, "The server stopped answering");
        return true;
    }
    return changed;
}

void smtp_close(struct smtp *s)
{
    if (s->pid > 0) {
        kill(-s->pid, SIGTERM);
        kill(s->pid, SIGTERM);
        int st;
        for (int i = 0; i < 20; i++) {
            if (waitpid(s->pid, &st, WNOHANG) != 0)
                break;
            usleep(5000);
        }
        if (waitpid(s->pid, &st, WNOHANG) == 0) {
            kill(s->pid, SIGKILL);
            waitpid(s->pid, &st, 0);
        }
    }
    if (s->rfd >= 0)
        close(s->rfd);
    if (s->wfd >= 0 && s->wfd != s->rfd)
        close(s->wfd);
    if (s->efd >= 0)
        close(s->efd);
    for (int i = 0; i < s->nrcpt; i++)
        free(s->rcpt[i]);
    free(s->rcpt);
    wipe(&s->pass);
    free(s->user);
    free(s->from);
    free(s->msg);
    free(s->rbuf);
    free(s->wbuf);
    enum smtp_state was = s->state;
    char err[400];
    snprintf(err, sizeof(err), "%s", s->err);
    memset(s, 0, sizeof(*s));
    s->rfd = s->wfd = s->efd = -1;
    s->state = was == SMTP_DONE ? SMTP_DONE : was == SMTP_FAILED ? SMTP_FAILED : SMTP_IDLE;
    snprintf(s->err, sizeof(s->err), "%s", err);
}

/* ---- checks ---- */

#define CHECK(c) \
    do { \
        if (!(c)) { \
            fprintf(stderr, "smtp selftest: line %d: %s\n", __LINE__, #c); \
            bad++; \
        } \
    } while (0)

int smtp_selftest(void)
{
    int bad = 0;
    size_t n;
    static const char M1[] = "Subject: x\n\n.dot\n..two\nlast";
    char *o = smtp_stuff(M1, sizeof(M1) - 1, &n);
    CHECK(o && !strcmp(o, "Subject: x\r\n\r\n..dot\r\n...two\r\nlast\r\n.\r\n") && n == strlen(o));
    free(o);
    o = smtp_stuff("a\r\n.\r\n", 6, &n);
    CHECK(o && !strcmp(o, "a\r\n..\r\n.\r\n"));
    free(o);
    o = smtp_stuff("", 0, &n);
    CHECK(o && !strcmp(o, ".\r\n"));
    free(o);
    struct smtp s;
    const char *r[1] = { "a b@c.d" };
    CHECK(!smtp_start(&s, "127.0.0.1", 1, IMAP_PLAIN, "u", "p", "me@x.y", r, 1, "x", 1) && s.err[0]);
    smtp_close(&s);
    const char *r2[1] = { "you@x.y" };
    CHECK(!smtp_start(&s, "127.0.0.1", 1, IMAP_PLAIN, "u", "p", "me <me@x.y>", r2, 1, "x", 1));
    smtp_close(&s);
    printf("smtp selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
