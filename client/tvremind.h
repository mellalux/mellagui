/*
 * tvremind.h - mellagui-tv's programme reminders: "tell me before it starts".
 *
 * A reminder is a programme of a channel's guide (its start, end and title) with the channel it is on. It fires `lead` minutes before the start
 * (a notification card); one opened late (the programme has started but not ended) fires at once, saying so. Kept in
 * $XDG_CONFIG_HOME/mellagui/tv-reminders, with `lead = MINUTES` (default 5, 0 .. 120).
 *
 * The window fires them while it runs. When it is closed with reminders still waiting, it starts `mellagui-tv --reminders` (tvremind_daemon): a
 * process without a window that sleeps until the next one, shows it with mellagui-notify (the program next to it), marks it fired in the file
 * and quits when none waits any more or the session has ended. A window that starts stops it first (its pid is in
 * $XDG_RUNTIME_DIR/mellagui-tv-reminders.pid), so a reminder is never shown twice.
 */
#ifndef MELLAGUI_TVREMIND_H
#define MELLAGUI_TVREMIND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct tv_reminder {
    int64_t start, stop;            /* the programme, Unix time */
    bool fired;
    int kind;                       /* the channel's enum tv_kind */
    char chan[128], url[1024], title[256];
};

struct tv_reminders {
    struct tv_reminder *v;
    int n, cap;
    int lead;                       /* minutes before the start */
};

void tvremind_free(struct tv_reminders *r);
bool tvremind_load(struct tv_reminders *r);                         /* false = no file (an empty list, lead 5) */
bool tvremind_save(const struct tv_reminders *r);
/* The reminder of that programme of that channel, or -1. */
int tvremind_find(const struct tv_reminders *r, const char *url, int64_t start);
/* Adds (true) or takes away (false) the reminder of a programme. */
bool tvremind_toggle(struct tv_reminders *r, int kind, const char *chan, const char *url, int64_t start, int64_t stop, const char *title);
/* Takes away the i-th one. */
void tvremind_remove(struct tv_reminders *r, int i);
/* Takes away the ones whose programme has ended. True when one went. */
bool tvremind_prune(struct tv_reminders *r, int64_t now);
/* A reminder to fire now (not fired, its time has come, the programme not over), or -1. */
int tvremind_due(const struct tv_reminders *r, int64_t now);
/* When the next one fires (Unix time; 0 = none waits). */
int64_t tvremind_next(const struct tv_reminders *r, int64_t now);
/* Do any wait (not fired, not over)? */
bool tvremind_pending(const struct tv_reminders *r, int64_t now);
/* The card's title and text: "ETV2 at 20:00", "Film starts in 5 minutes." / "Film started at 20:00." */
void tvremind_text(const struct tv_reminder *m, int64_t now, char *title, size_t tn, char *body, size_t bn);

/* The process of `mellagui-tv --reminders`; returns the exit code. */
int tvremind_daemon(void);
/* Starts it in the background (detached from this process). */
void tvremind_spawn_daemon(void);
/* Stops a running one (the window takes over). */
void tvremind_stop_daemon(void);

#endif
