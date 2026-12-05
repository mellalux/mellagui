/*
 * fsearch.h - looking for files below a folder, in a thread of its own (the file manager's search): by a part of the name, or also by what is
 * inside the files. The caller never waits: it takes what has been found so far, and may walk away at any moment.
 *
 *   what      a part of the name, without regard to case (ASCII, Latin with its accents, Greek, Cyrillic). With * or ? in it: a pattern the
 *             WHOLE name has to fit ("*.jpg", "report-??").
 *   contents  files that hold `what` (as it is, * and ? too) are found as well; the hit's note says on which line. Files over
 *             FSEARCH_BIG bytes and files with a NUL byte near the start are not read.
 *
 * The walk goes level by level (what is near comes first), does not follow links to folders, leaves /proc, /sys, /dev and /run alone unless
 * it starts inside one, and stops after FSEARCH_MAX hits.
 */
#ifndef LM_FSEARCH_H
#define LM_FSEARCH_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define FSEARCH_MAX 5000
#define FSEARCH_BIG (4 << 20)

struct fsearch;

struct fsearch_hit {
    char *name;                         /* relative to the folder searched ("a/b/c.txt") */
    char *note;                         /* "line 3: ..." of a hit in the contents, else NULL */
    bool dir, broken, exec;
    long long size;
    time_t mtime;
};

struct fsearch_stats {
    long folders, files;                /* looked at */
    long unread;                        /* folders that could not be opened */
    bool cut;                           /* it stopped at FSEARCH_MAX hits */
};

/* NULL when `what` is empty or the thread cannot be started. */
struct fsearch *fsearch_start(const char *root, const char *what, bool contents, bool hidden);
/* Up to `max` new hits; the strings are the caller's to free. */
int fsearch_take(struct fsearch *s, struct fsearch_hit *out, int max);
/* The walk is over and everything it found has been taken. */
bool fsearch_done(struct fsearch *s);
void fsearch_stats(struct fsearch *s, struct fsearch_stats *st);
/* Ends it (without waiting) and gives `s` up; NULL is allowed. */
void fsearch_stop(struct fsearch *s);

/* Does the name fit `what` the way described above? */
bool fsearch_name_fits(const char *name, const char *what);

#endif
