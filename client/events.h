/*
 * events - the appointments that mellagui-calendar shows and mellagui-mail adds from an invitation: $XDG_DATA_HOME/mellagui/events.ics (iCalendar, 0600).
 *
 * Kept of a VEVENT: UID, SUMMARY, LOCATION, DTSTART, DTEND and a simple RRULE (FREQ daily ... yearly with INTERVAL, COUNT, UNTIL; BYDAY and the like are not
 * followed: the start's weekday / day of the month is what repeats). A time with "Z" is UTC, any other (with a TZID too) is read as this computer's time.
 * Owner: events.c.
 */
#ifndef MELLAGUI_EVENTS_H
#define MELLAGUI_EVENTS_H

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

struct ev {
    char uid[128], title[200], where[160];
    time_t start, end;                  /* end 0 = none */
    bool allday;
    int freq, interval, count;          /* freq 0 = once, 1 daily, 2 weekly, 3 monthly, 4 yearly; count 0 = no end by number */
    time_t until;                       /* 0 = none */
    int tag;                            /* the colour mark of the mail account it came from, 1 .. 8 (0 none); in the file as X-MELLAGUI-COLOR */
};

/* The colours of the marks (mail's accounts and the events that came from them): 0xRRGGBB of tag 1 .. 8. */
static const unsigned EV_TAG_RGB[8] = { 0xe05252, 0xe8903a, 0xd8c030, 0x4caf64, 0x3aa9a9, 0x4a8be0, 0x9068d0, 0xd870a8 };

struct evlist {
    struct ev *v;                       /* by the time of day, then the title (what a day's list is ordered by) */
    int n, cap;
    int import_tag;                     /* the mark a new event gets from ev_import (0 none) */
};

void ev_free(struct evlist *l);
void ev_load(struct evlist *l);
bool ev_save(const struct evlist *l);
/* The VEVENTs of a document: added, or put in place of the one with the same UID; a cancelled one (METHOD:CANCEL / STATUS:CANCELLED) is removed.
 * Returns how many were added or changed; *first (when not NULL) gets the first of them. */
int ev_import(struct evlist *l, const char *ics, size_t len, struct ev *first);
/* What is typed for a day: "14:00 Dentist", "14:00-15:30 Meeting", "Holiday" (all day). False = nothing to add. */
bool ev_add_typed(struct evlist *l, int year, int month0, int day, const char *typed);
void ev_remove(struct evlist *l, int i);
/* Does it happen on that day? */
bool ev_on(const struct ev *e, int year, int month0, int day);
int ev_day(const struct evlist *l, int year, int month0, int day, int *out, int max);      /* how many; out = indexes */
/* Is a reminder of this event due now? A timed one from `lead` seconds before it starts until a minute after, an all-day one from 9:00 of its day.
 * *occ = when that occurrence starts (what tells one from the next of a repeating event). */
bool ev_due(const struct ev *e, time_t now, int lead, time_t *occ);
/* An invitation (METHOD:REQUEST with an ORGANIZER that has a mail address): organizer and title are filled, and with partstat ("ACCEPTED", "TENTATIVE",
 * "DECLINED") the METHOD:REPLY document that tells the organizer what `me` answers is returned (malloc'd); with partstat NULL an empty string.
 * NULL = this is no invitation. */
char *ev_reply(const char *ics, size_t len, const char *me, const char *partstat, char *organizer, size_t on, char *title, size_t tn);
int ev_selftest(void);

#endif
