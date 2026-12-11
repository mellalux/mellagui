#ifndef MELLAGUI_SMARTSCHED_H
#define MELLAGUI_SMARTSCHED_H

/*
 * smartsched - mellagui-smart's own timetable: "at 07:30 on weekdays tell the blind position 30". The rules are lines of
 * $XDG_CONFIG_HOME/mellagui/smart-schedule.conf:
 *
 *     on 07:30 MTWTF-- DEVICE_ID percent_control 30        (on | off, the time, the seven days from Monday with '-' for "not", device, code, value)
 *     on sunrise+15 MTWTFSS DEVICE_ID control open         (the time can be `sunrise` or `sunset`, with minutes before (-) or after (+): smartsun.h)
 *     on 22:00 MTWTFSS DEVICE_ID switch_1 toggle           (a switch: the other way from what it is then)
 *     on sunset MTWTFSS @scene s1 run                      (a rule can run one of the program's scenes: SCHED_SCENE, the scene's id: smartscene.h)
 *     on cheap:180@22:00-07:00 MTWTFSS DEVICE_ID switch_1 true    (the cheapest 180 minutes between 22:00 and 07:00 by the exchange's price, spotprice.h:
 *                                                          the switch is on in those units and off again after each run of them; `block:` = in one go)
 *
 * One window-less process carries them out (`mellagui-smart --background`, started with the compositor and by the window when a rule is saved; it
 * holds a lock in $XDG_RUNTIME_DIR, so there is only one, and ends when no rule is on or the Wayland session is gone). It looks at the clock every
 * 15 s and sends a rule's command through the cloud in the minute it is due - so it needs this computer to be on and awake at that minute; a missed
 * minute is not made up for. A command that fails is tried three times, then a notification says so.
 * A price rule is not due at a minute: every tick the process works out whether the price unit of now is one of the window's cheapest (the window that
 * began on one of the rule's days) and sends the value when that changes - `value` when a run of cheap units begins, the other truth value when it ends
 * (and at the window's end). It does not send "off" when it starts and finds the device in a dear unit, so a plug switched on by hand stays on until a
 * run of its own ends. While a fetch of the prices is under way nothing is decided; when the prices of the window are still not known after it (no
 * network) the first minutes of the window are taken instead. ($MELLAGUI_SMART_NOW=HH:MM, or the path of a file that holds HH:MM, is the tests' clock.)
 * $MELLAGUI_SMART_NOW=HH:MM stands in for the clock and $MELLAGUI_SMART_TICK_MS for the 15 s (tests).
 */

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#define SCHED_MAX 64
#define SCHED_SCENE "@scene"            /* the "device" of a rule that runs a scene; its code is the scene's id */

struct sched_rule {
    bool on;
    int cheap;                          /* 0 = a rule at a time; 1 = the cheapest units of a window, 2 = the cheapest run of them */
    int cmin;                           /* how many minutes of the window (cheap) ... */
    int from, to;                       /* ... the window: minutes of the day; `to` <= `from` = it ends the next day */
    int hour, min;                      /* the time of day (when `sun` is 0) */
    int sun;                            /* 0 = at hour:min, 1 = at sunrise, 2 = at sunset ... */
    int offset;                         /* ... plus this many minutes (-180..180) */
    unsigned days;                      /* bit 0 = Monday ... bit 6 = Sunday */
    char dev[40], code[40], value[24];
};

int sched_load(struct sched_rule *r, int max);
bool sched_save(const struct sched_rule *r, int n);
/* "07:30", "sunrise", "sunset + 15 min" (spaces as the window shows it). */
void sched_time_text(const struct sched_rule *r, char *out, size_t n);
/* The minute of the day (0..1439) the rule is due on the day that holds `when`; false when it has none that day (the sun does not rise, the place is
 * not known, the offset takes it out of the day). */
bool sched_minute(const struct sched_rule *r, time_t when, int *minute);
/* The window of a price rule that holds `now`, else the next one (within a week): its start and end. False for a rule that is not a price rule or has
 * no day. *inside: `now` is in it. */
bool sched_window(const struct sched_rule *r, time_t now, time_t *from, time_t *to, bool *inside);
/* "every day", "weekdays", "weekends" or "Mon Wed Fri". */
void sched_days_text(unsigned days, char *out, size_t n);
/* One line of the file: false when it is not a rule. */
bool sched_parse(const char *line, struct sched_rule *r);
/* The loop of the window-less process; returns its exit status. */
int sched_background(void);
/* Starts that process (it ends at once when another one runs). Not when $MELLAGUI_SMART_NO_BACKGROUND is set (tests). */
void sched_spawn_background(void);
/* A notification card (mellagui-notify), when there is a Wayland session to show it. */
void sched_notify(const char *body);
int sched_selftest(void);

#endif
