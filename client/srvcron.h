/*
 * srvcron.h - mellagui-server's cron jobs: the lines of /etc/crontab and of the files in /etc/cron.d (the system crontabs, which name the person each job
 * runs as). Nothing here reads a file.
 *
 *   srv_cron_parse(text, n, file, out, max)   the jobs of one file (comments, blank lines and NAME=value lines are left out); how many
 *   srv_cron_parse_spool(text, out, max)      the answer of the helper's `crontab list`: sections "@@USER" (a line that begins with @@), each the text of
 *                                             that person's own crontab (five fields and the command: no user column); the file of a job is
 *                                             "crontab of USER", its `user` is USER; how many
 *   srv_cron_hash(line)                       a number of the text of one line (the helper takes a job away only when the line still has it)
 *   srv_cron_user_ok(user)                    letters, digits, . _ - (31 at most)
 *   srv_cron_describe(when, out, n)           the five fields (or @daily ...) in words: "every day at 03:30", "every 5 minutes"; the fields as
 *                                             they are when no short way to say it is known
 */
#ifndef LM_SRVCRON_H
#define LM_SRVCRON_H

#include <stddef.h>

#define SRV_CRON_MAX 120
#define SRV_UCRON_MAX 80

struct srv_cron {
    char file[100];                     /* /etc/cron.d/backup */
    int lineno;                         /* 1 = the first line */
    char when[64];                      /* "30 3 * * *" or "@daily" */
    char user[32];
    char cmd[200];
    unsigned hash;                      /* srv_cron_hash of the line as it was in the file */
};

int srv_cron_parse(const char *text, size_t n, const char *file, struct srv_cron *out, int max);
int srv_cron_parse_spool(const char *text, struct srv_cron *out, int max);
unsigned srv_cron_hash(const char *line, size_t len);
int srv_cron_user_ok(const char *user);
void srv_cron_describe(const char *when, char *out, size_t n);

#endif
