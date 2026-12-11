#ifndef MELLAGUI_SPOTPRICE_H
#define MELLAGUI_SPOTPRICE_H

/*
 * spotprice - the electricity exchange's price (Nord Pool day-ahead, as Elering publishes it) for the desktop card (mellagui-gadget price) and for
 * the smart home's timetable ("switch the plug on in the cheapest 3 hours between 22:00 and 07:00", smartsched.h).
 *
 * Source: https://dashboard.elering.ee/api/nps/price?start=ISO&end=ISO (public, no key): {"success":true,"data":{"ee":[{"timestamp":UNIX,"price":EUR_MWH},
 * ...],"fi":[...],"lv":[...],"lt":[...]}}, one entry a market time unit (15 minutes since October 2025, an hour before; both are read). The next day's
 * prices come out about 14:00 Estonian time. Fetched from yesterday 00:00 to the end of tomorrow (local time) into
 * $XDG_CACHE_HOME/mellagui/price/nps.json by curl in the background (nothing waits; $MELLAGUI_PRICE_CURL replaces curl, $MELLAGUI_PRICE_URL replaces
 * https://dashboard.elering.ee - the tests); every program that uses the prices reads that file again when another one has fetched it.
 *
 * $XDG_CONFIG_HOME/mellagui/price.conf: `area = ee|fi|lv|lt` (default ee), `vat = 24` (per cent added to the price shown; 0 = the exchange's own).
 * Prices are kept in EUR/MWh as published (they can be below zero); sp_cents gives what the card shows: cents a kWh with the VAT.
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

#define SP_MAX 480                      /* market time units kept: three days of 15 minutes, and room */

struct sp_data {
    int n;
    time_t t[SP_MAX];                   /* the unit's start (sorted, no two the same) */
    float eur_mwh[SP_MAX];
    int step;                           /* seconds a unit (900 or 3600; 0 = nothing) */
};

struct spot {
    char area[4];                       /* "ee" */
    double vat;                         /* per cent */
    struct sp_data d;
    char cache[1024];                   /* the file */
    time_t cache_mtime;                 /* of what was read */
    off_t cache_size;
    pid_t pid;                          /* a curl running */
    time_t tried;                       /* when the last fetch began */
    bool failed;                        /* and it gave nothing */
};

/* Reads the settings and what is in the cache. */
void sp_init(struct spot *s);
/* Keeps the prices fresh (call it often: it costs a stat): reads the cache again when another program fetched it, starts curl when the prices are old
 * or tomorrow's are due, takes its answer. True when the prices changed or a fetch ended (well or not). */
bool sp_tick(struct spot *s, time_t now);
void sp_free(struct spot *s);
/* Is a fetch running? */
bool sp_busy(const struct spot *s);

/* The unit that holds `t`, -1 when none does. */
int sp_at(const struct sp_data *d, time_t t);
/* Cents a kWh with the VAT of the settings. */
double sp_cents(const struct spot *s, double eur_mwh);
/* Midnight (local) of the day that holds `t`, and of the next one (a day can be 23 or 25 hours long). */
time_t sp_day_start(time_t t, int days_on);

/* Which units of [from, to) are the cheapest `minutes` of it: chosen[i] for the unit d->t[i] (indices into d). `block`: in one run (the cheapest run of
 * that length), else any units. False when the prices do not cover [from, to) yet (chosen is then all false). Units of equal price: the earlier. */
bool sp_cheapest(const struct sp_data *d, time_t from, time_t to, int minutes, bool block, bool *chosen);

/* The answer of the price service for one area: the number of units read (0 = not an answer). */
int sp_parse(const char *json, const char *area, struct sp_data *d);
int sp_selftest(void);

#endif
