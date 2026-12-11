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
 * $XDG_CONFIG_HOME/mellagui/price.conf (read again when it changes; sp_save writes it):
 *   area = ee|fi|lv|lt        the exchange's price area (ee)
 *   vat = 24                  per cent on everything
 *   show = all|exchange       what the card shows: the price all in (the default) or the exchange's price with the VAT
 *   network = none|vork1|vork2|vork4|vork5    the network package (Elektrilevi's packages of 1.6.2026; vork2 by default)
 *   net-flat|net-day|net-night|net-peak|net-rest-peak = CENTS     the package's fees replaced (cents a kWh without VAT)
 *   margin = 0                the seller's margin, cents a kWh without VAT
 *   renewable = 0.84, supply = 0.758, excise = 0.21     the fees of 2026 on every kWh (renewable energy, security of supply, excise), without VAT
 * Elektrilevi's times: "day" Monday to Friday 7:00-22:00 except the public holidays, "night" the rest; Võrk 5 has a peak November to March, working days
 * 9-12 and 16-20, and a rest day peak, Saturdays, Sundays and holidays 16-20 (local time). Prices are kept in EUR/MWh as published (they can be below 0).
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

enum sp_net { SP_NET_NONE, SP_NET_1, SP_NET_2, SP_NET_4, SP_NET_5, SP_NET_COUNT };
enum sp_period { SP_FLAT, SP_DAY, SP_NIGHT, SP_PEAK, SP_REST_PEAK, SP_PERIODS };

struct spot {
    char area[4];                       /* "ee" */
    double vat;                         /* per cent */
    bool exchange_only;                 /* show = exchange */
    int net;                            /* enum sp_net */
    double fee[SP_PERIODS];             /* the network fee of each period, cents a kWh without VAT (the package's, or the file's) */
    unsigned fee_set;                   /* which of them the file gave (1 << period) */
    double margin, renewable, supply, excise;   /* cents a kWh without VAT */
    char conf[1024];                    /* price.conf */
    time_t conf_mtime;
    off_t conf_size;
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
/* Writes the settings into price.conf (the others that use it read it again). False when it could not. */
bool sp_save(struct spot *s);
/* The network package's name ("Võrk 2", "No network fee") and its word in the file ("vork2"). */
const char *sp_net_name(int net);
const char *sp_net_word(int net);
/* Another package chosen in the settings (its own fees; those the file gave for the old one are dropped). */
void sp_set_network(struct spot *s, int net);
/* Is the day of `t` (local) a public holiday of Estonia? */
bool sp_holiday(time_t t);
/* Which network period holds `t`, and the fee then (cents a kWh, no VAT). */
enum sp_period sp_period_at(const struct spot *s, time_t t);
double sp_net_fee(const struct spot *s, time_t t);
/* What a kWh costs in unit i, cents without VAT: the exchange + margin + the network + the fees (what the cheap hours are chosen by). */
double sp_cost(const struct spot *s, int i);
/* What the card shows for unit i: all in or the exchange's, with the VAT. The fixed part of it (all but the exchange; 0 for exchange only). */
double sp_shown(const struct spot *s, int i);
double sp_fixed_shown(const struct spot *s, int i);
/* Keeps the prices fresh (call it often: it costs a stat): reads the cache again when another program fetched it, starts curl when the prices are old
 * or tomorrow's are due, takes its answer. True when the prices changed or a fetch ended (well or not). */
bool sp_tick(struct spot *s, time_t now);
void sp_free(struct spot *s);
/* Is a fetch running? */
bool sp_busy(const struct spot *s);

/* The unit that holds `t`, -1 when none does. */
int sp_at(const struct sp_data *d, time_t t);
/* The exchange's price in cents a kWh with the VAT of the settings. */
double sp_cents(const struct spot *s, double eur_mwh);
/* Midnight (local) of the day that holds `t`, and of the next one (a day can be 23 or 25 hours long). */
time_t sp_day_start(time_t t, int days_on);

/* Which units of [from, to) are the cheapest `minutes` of it by sp_cost: chosen[i] for the unit s->d.t[i]. `block`: in one run (the cheapest run of
 * that length), else any units. False when the prices do not cover [from, to) yet (chosen is then all false). Units of equal cost: the earlier. */
bool sp_cheapest(const struct spot *s, time_t from, time_t to, int minutes, bool block, bool *chosen);

/* The answer of the price service for one area: the number of units read (0 = not an answer). */
int sp_parse(const char *json, const char *area, struct sp_data *d);
/* $XDG_RUNTIME_DIR/mellagui-price-plan: the background process writes "START END DEVICE CODE" there for every run of units its price rules take
 * (the window of now or the next one), the price card marks them. */
void sp_plan_path(char *out, size_t n);
/* $XDG_CACHE_HOME/mellagui/smart-names: "ID<TAB>NAME" of the devices, written by the window when it has their list (the card's labels). */
void sp_names_path(char *out, size_t n);
int sp_selftest(void);

#endif
