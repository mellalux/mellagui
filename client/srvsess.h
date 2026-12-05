/*
 * srvsess.h - mellagui-server's side of its root helper (the protocol is in srvrules.h) and the line differences it shows before a change.
 *
 *   srvsess_init(&s, epfd)               the pipes are added to the program's epoll fd
 *   srvsess_login(&s, password)          starts `sudo -S ... mellagui-server-helper` and gives sudo the password (the caller wipes its copy);
 *                                        the answer is an event
 *   srvsess_send(&s, tag, data, n, fmt)  one request (a line, then `n` bytes of data); false while another waits for its answer
 *   srvsess_poll(&s, event, user)        reads what came; events: SE_LOGIN, SE_LOGIN_FAILED (text), SE_REPLY (tag of the request, word =
 *                                        ok / err / guard, text), SE_REVERTED (text), SE_CLOSED
 *   srvsess_logout(&s)                   closes the pipe: the helper ends (and takes back a change nobody confirmed)
 *
 * $MELLAGUI_SUDO and $MELLAGUI_SERVER_HELPER name other programs (the tests).
 */
#ifndef LM_SRVSESS_H
#define LM_SRVSESS_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

enum srv_state { SS_OFF, SS_AUTH, SS_ON };
enum srv_event { SE_LOGIN, SE_LOGIN_FAILED, SE_REPLY, SE_REVERTED, SE_CLOSED };

struct srvsess {
    int epfd;
    enum srv_state state;
    pid_t pid, old[4];                  /* the sudo that runs; ended ones that are still to be reaped */
    int in, out, err;
    char *buf;                          /* what the helper said and has not been taken yet */
    size_t len, cap;
    char said[1024];                    /* what sudo wrote to its standard error */
    size_t nsaid;
    long long t0;
    int busy;                           /* the tag of the request that waits for its answer, 0 = none */
};

typedef void (*srv_event_fn)(void *user, enum srv_event ev, int tag, const char *word, const char *text, size_t len);

void srvsess_init(struct srvsess *s, int epfd);
bool srvsess_login(struct srvsess *s, const char *password, char *why, size_t n);
bool srvsess_send(struct srvsess *s, int tag, const void *data, size_t n, const char *fmt, ...) __attribute__((format(printf, 5, 6)));
void srvsess_poll(struct srvsess *s, srv_event_fn event, void *user);
void srvsess_logout(struct srvsess *s);

/* ---- differences ---- */
struct srv_dline {
    char tag;                           /* ' ' the same, '-' only before, '+' only after, '@' lines left out */
    const char *text;                   /* not NUL terminated */
    int len;
    int line;                           /* its number (before for '-', else after), 1 = the first */
};
/* The lines of `a` and `b` that differ, with `context` unchanged lines around them; the array is malloc'd (NULL and 0: no difference). */
struct srv_dline *srv_diff(const char *a, size_t na, const char *b, size_t nb, int context, int *count);

#endif
