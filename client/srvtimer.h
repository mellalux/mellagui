/*
 * srvtimer.h - mellagui-server's Schedule page: the systemd timers. What `systemctl list-timers --all --output=json` says (when each runs next and
 * last ran, which service it starts) and `systemctl list-unit-files --type=timer` (whether each starts at boot). Nothing here runs a program.
 *
 *   srv_timer_parse(json, out, max)         the timers in the order systemctl lists them (the ones that run next first); how many
 *   srv_timer_states(text, t, n)            enabled = 1 (enabled), 0 (disabled), -1 (static, masked, generated ...: not for this program to turn)
 *   srv_timer_span(seconds, out, n)         "45 s", "3 min", "3 h 12 min", "2 days 4 h"
 */
#ifndef LM_SRVTIMER_H
#define LM_SRVTIMER_H

#include <stddef.h>

#define SRV_TIMER_MAX 160

struct srv_timer {
    char unit[100];                     /* backup.timer */
    char activates[100];                /* backup.service */
    long long next_us, last_us;         /* the clock's microseconds since 1970; 0 = not planned / never */
    int enabled;
};

int srv_timer_parse(const char *json, struct srv_timer *out, int max);
void srv_timer_states(const char *text, struct srv_timer *t, int n);
void srv_timer_span(long long seconds, char *out, size_t n);

#endif
