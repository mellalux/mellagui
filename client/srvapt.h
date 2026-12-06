/*
 * srvapt.h - mellagui-server's software updates (apt): what is read of apt's answers. No window, no processes.
 *
 *   srv_apt_parse(text, &l)       reads the output of `apt-get -s upgrade`: a line "Inst NAME [OLD] (NEW SUITE [ARCH])" is an update (security when the suite
 *                                 says so), "Remv NAME" counts what would go, and the lines under "The following packages have been kept back:" are the names
 *                                 apt will not upgrade by itself; returns false when the text is not apt's
 *   srv_apt_free(&l)
 *   srv_apt_name_ok(name)         a package name as dpkg has it (lower case letters, digits and + - . : after the first character)
 *   srv_apt_log(text, &st)        reads the log the helper writes (see srvrules.h): "== start PID VERB" first, "== exit N" last when it is over
 */
#ifndef LM_SRVAPT_H
#define LM_SRVAPT_H

#include <stdbool.h>
#include <stddef.h>

struct srv_pkg {
    char name[64], from[48], to[48], suite[40];
    bool security;
};

struct srv_apt_list {
    struct srv_pkg *p;
    int n, cap, security;               /* the updates, and how many of them are security updates */
    int removes, news;                  /* what the plan would remove / install as new */
    char **kept;                        /* kept back */
    int nkept;
};

bool srv_apt_parse(const char *text, struct srv_apt_list *l);
void srv_apt_free(struct srv_apt_list *l);
bool srv_apt_name_ok(const char *name);

struct srv_apt_state {
    bool started, over;                 /* a start line is there, an exit line is there */
    int pid, status;                    /* the helper's apt job and how it ended (-1 = not known) */
    char verb[16];
    int lines;                          /* lines of output (after the start line, not counting the exit line) */
};
void srv_apt_log(const char *text, struct srv_apt_state *st);
/* The last `max` lines of the output (not the "==" lines), each at most `w` bytes, into `out` (NUL terminated, one per line). */
void srv_apt_tail(const char *text, int max, char *out, size_t n);

#endif
