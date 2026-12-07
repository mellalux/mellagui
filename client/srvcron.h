/*
 * srvcron.h - mellagui-server's cron jobs: the lines of /etc/crontab and of the files in /etc/cron.d (the system crontabs, which name the person each job
 * runs as). Nothing here reads a file.
 *
 *   srv_cron_parse(text, n, file, out, max)   the jobs of one file (comments, blank lines and NAME=value lines are left out); how many
 *   srv_cron_describe(when, out, n)           the five fields (or @daily ...) in words: "every day at 03:30", "every 5 minutes"; the fields as
 *                                             they are when no short way to say it is known
 */
#ifndef LM_SRVCRON_H
#define LM_SRVCRON_H

#include <stddef.h>

#define SRV_CRON_MAX 120

struct srv_cron {
    char file[100];                     /* /etc/cron.d/backup */
    int lineno;                         /* 1 = the first line */
    char when[64];                      /* "30 3 * * *" or "@daily" */
    char user[32];
    char cmd[200];
};

int srv_cron_parse(const char *text, size_t n, const char *file, struct srv_cron *out, int max);
void srv_cron_describe(const char *when, char *out, size_t n);

#endif
