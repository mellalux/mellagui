#ifndef MELLAGUI_SMTP_H
#define MELLAGUI_SMTP_H

/*
 * SMTP (RFC 5321) for sending a mail from mellagui-mail: one message, one connection, no waiting. The line is mailnet.h's (openssl s_client with the certificate
 * checked, `-starttls smtp`, or a plain socket for the tests); the dialogue is EHLO, AUTH PLAIN (or LOGIN when only that is offered), MAIL FROM, one RCPT TO
 * for every receiver, DATA, QUIT. With implicit TLS (port 465) and with no encryption the server speaks first (220); with STARTTLS openssl has done that part
 * already and the stream starts clean after the handshake, so EHLO goes at once.
 *
 *   smtp_start(&s, ...)        begins (false and s->err when it cannot even be started); the message is copied: lines end CRLF, dot-stuffing is done here
 *   smtp_pump(&s)              once per loop turn and when smtp_fd() is readable: true when something changed; s->state is SMTP_DONE or SMTP_FAILED at the end
 *   smtp_close(&s)             frees everything and ends the child (also after DONE / FAILED)
 * A refused receiver, a refused sender or a refused message fails the whole send with the server's words in s->err; nothing is sent twice.
 * The password is kept only until the login is answered. Owner: smtp.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#include "imap.h"

enum smtp_state { SMTP_IDLE, SMTP_RUNNING, SMTP_DONE, SMTP_FAILED };

struct smtp {
    enum smtp_state state;
    char err[400];
    int rfd, wfd, efd;
    pid_t pid;
    bool connecting;
    char *rbuf, *wbuf;
    size_t rlen, rcap, wlen, wcap, woff;       /* (woff: what of wbuf has gone) */
    char ebuf[2048];
    size_t elen;
    char *user, *pass, *from, *msg;
    char **rcpt;
    int nrcpt, rcpt_i;
    size_t msglen;
    int step;                           /* where the dialogue is (smtp.c) */
    char caps[600];                     /* the EHLO lines, upper case */
    enum imap_security sec;
    int64_t open_ms, last_io_ms;
};

/* from / rcpt[i]: bare addresses ("a@b.c"). msg: the whole message with its headers, LF or CRLF line ends. */
bool smtp_start(struct smtp *s, const char *host, int port, enum imap_security sec, const char *user, const char *pass, const char *from, const char *const *rcpt, int nrcpt,
                const char *msg, size_t msglen);
int smtp_fd(const struct smtp *s);
bool smtp_pump(struct smtp *s);
void smtp_close(struct smtp *s);

/* The message as it goes over the line: LF -> CRLF, a line that starts with "." gets another, a CRLF at the end, then ".\r\n". malloc'd. */
char *smtp_stuff(const char *msg, size_t n, size_t *outlen);

int smtp_selftest(void);

#endif
