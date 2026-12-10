/*
 * convert.h - the unit converter of mellagui-calc: the categories and their units, and the exchange rates.
 *
 * Every unit says how it goes to the base unit of its category: base = value * factor + offset (lengths, temperatures ...), or, for a
 * unit that runs the other way (litres per 100 km), base = factor / value. A conversion goes from one unit to the base and back out.
 *
 * Currencies are a category whose units come from the exchange rates (struct cv_rates): the European Central Bank's daily reference
 * rates (euro based) and the price of a few crypto currencies in euros from CoinGecko. The rates are fetched with curl in the background
 * (cv_fetch_*: the window never waits) and kept in $XDG_CACHE_HOME/mellagui/rates.txt (else ~/.cache/...), so they are there without a
 * network too, with the date they are of.
 *   $MELLAGUI_RATES_URLS   space-separated URLs in place of the two real ones (tests: file:// URLs)
 *   $MELLAGUI_CURL         the curl program
 */
#ifndef MELLAGUI_CONVERT_H
#define MELLAGUI_CONVERT_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

struct cv_unit {
    char sym[12];               /* what the button shows: "km", "USD" */
    char name[40];              /* the long name: "kilometre", "US dollar" */
    double factor, offset;
    bool recip;                 /* base = factor / value */
};

#define CV_MAX_UNITS 48

struct cv_cat {
    const char *name;
    struct cv_unit *units;
    int n;
    int def_from, def_to;       /* the units shown before the user chose others */
};

extern struct cv_cat cv_cats[];
extern const int cv_ncats;
int cv_currency_cat(void);       /* the index of the currencies */

int cv_find_cat(const char *name);                       /* -1 when there is none */
int cv_find_unit(int cat, const char *sym);              /* -1 when there is none */
/* value in `from` -> *out in `to`; false when it has no answer (0 litres per 100 km, a rate that is not there) */
bool cv_convert(const struct cv_unit *from, const struct cv_unit *to, double value, double *out);
/* the number as the "to" box shows it: money with cents, crypto with 8 digits, the rest with up to 10 */
void cv_format(int cat, const struct cv_unit *u, double v, char *out, size_t n);

/* ---- exchange rates ------------------------------------------------------------------------------------------------------- */

#define CV_MAX_RATES 44

struct cv_rates {
    int n;
    char code[CV_MAX_RATES][8];
    double per_eur[CV_MAX_RATES];           /* how many of it one euro buys */
    char date[16];                          /* the day the ECB rates are of, "" when not known */
    time_t fetched;                         /* when they were fetched (0: never) */
};

/* Reads what curl printed (the ECB XML, then CoinGecko's JSON, in any order) into r (r->fetched is not touched); false when it held no rate */
bool cv_rates_parse(struct cv_rates *r, const char *text);
bool cv_rates_load(struct cv_rates *r);     /* the cache file */
bool cv_rates_save(const struct cv_rates *r);
void cv_rates_apply(const struct cv_rates *r);   /* make them the units of the currency category (EUR first, the ECB's next, crypto last) */
const char *cv_currency_name(const char *code);  /* "US dollar", or "" */
bool cv_is_crypto(const char *code);

/* One fetch with curl, without waiting. */
struct cv_fetch {
    pid_t pid;                  /* 0: not running */
    int fd;                     /* curl's output (and its complaints), -1 when closed */
    char *buf;
    size_t len, cap;
    time_t started;
};

bool cv_fetch_start(struct cv_fetch *f);
/* Reads what there is: false while curl runs; true when it ended: then r has the new rates (and true in *ok), or *ok is false and err says why. */
bool cv_fetch_poll(struct cv_fetch *f, struct cv_rates *r, bool *ok, char *err, size_t en);
void cv_fetch_stop(struct cv_fetch *f);

#endif
