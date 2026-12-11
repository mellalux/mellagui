#ifndef MELLAGUI_STOCKS_H
#define MELLAGUI_STOCKS_H

/*
 * stocks - shares, funds and crypto for the stocks window (mellagui-stocks) and its desktop card (mellagui-gadget stocks): the list the user watches,
 * the holdings (how many, at what price), the prices and their curves, searching for a name.
 *
 * Source: Yahoo Finance's public JSON (no key, not an official service: it can change or refuse; $MELLAGUI_STOCKS_URL replaces
 * https://query1.finance.yahoo.com, $MELLAGUI_STOCKS_CURL replaces curl - the tests):
 *   /v8/finance/spark?symbols=A,B,...&range=1d&interval=15m    the prices of up to ST_BATCH symbols at once: {"SYM":{"timestamp":[..],"close":[..],
 *                                                              "previousClose":X,"chartPreviousClose":X,...},...}
 *   /v8/finance/chart/SYM?range=R&interval=I                  one symbol's curve and its meta (name, currency, exchange, the trading hours, the day's
 *                                                              high and low, 52 weeks): {"chart":{"result":[{"meta":{..},"timestamp":[..],
 *                                                              "indicators":{"quote":[{"close":[..],...}]}}],"error":null}}
 *   /v1/finance/search?q=TEXT&quotesCount=12&newsCount=0      {"quotes":[{"symbol","shortname","longname","exchDisp","typeDisp","quoteType"},...]}
 * Symbols are Yahoo's: AAPL (USA), SAP.DE (Xetra), NOKIA.HE (Helsinki), LHV1T.TL (Tallinn), BTC-USD (crypto); USDEUR=X is a currency's rate.
 *
 * Fetching never waits: curl in the background into $XDG_CACHE_HOME/mellagui/stocks/ (`.PID.part` + rename when it ended well); the window and the card
 * share that folder and read a file again when another one fetched it. The prices are fetched again after `spark_every` seconds (60 in the window, 120 on
 * the card), a curve by its range (5 minutes for a day .. 6 hours for years), the name and currency of a symbol once a day (meta.txt).
 *
 * The list: $XDG_CONFIG_HOME/mellagui/stocks.conf, a line a symbol in the list's order: `SYMBOL [QUANTITY [PRICE_PAID]] [above=X] [below=Y] [move=P]`
 * (the holding, 0 = only watched; the price alerts).
 *
 * Price alerts: "the price is at or above X", "at or below Y", "today's change is P % or more, up or down". One process fires them,
 * `mellagui-stocks --alerts` (st_alerts_daemon): it fetches the prices like the window (a round another process made just now counts), shows a
 * notification card through mellagui-notify and writes what fired into the cache's alerts-fired (`SYM above X`, `SYM below Y`, `SYM move P DATE`):
 * an above / below alert fires once for its level (another level arms it again), a move alert once a day. Only prices fetched in the last 15 minutes
 * count. It ends when no alert waits or the session has ended. The window starts it when alerts wait (st_alerts_spawn), the card at its start too
 * (so the alerts outlive a restart of MellaGUI when the card is on the desktop). Its pid: $XDG_RUNTIME_DIR/mellagui-stocks-alerts.pid.
 */

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <time.h>

#define ST_MAX 40                       /* symbols in the list */
#define ST_QMAX (ST_MAX + 12)           /* prices known: the list's and the rates of its currencies */
#define ST_SPARK 128                    /* points of the day's curve */
#define ST_POINTS 1600                  /* points of a chart */
#define ST_BATCH 20                     /* symbols a spark request */
#define ST_FOUND 12

enum st_range { ST_1D, ST_5D, ST_1M, ST_6M, ST_1Y, ST_5Y, ST_RANGES };

struct st_item {
    char sym[24];
    double qty, cost;                   /* the holding: how many, the mean price paid a piece (in the symbol's currency); qty 0 = only watched */
    double above, below, move;          /* the alerts (0 = none): the price at or above, at or below; today's change in per cent, either way */
};

enum st_alert { ST_ABOVE, ST_BELOW, ST_MOVE, ST_ALERTS };

struct st_fired { char sym[24]; int kind; double level; char day[11]; };

struct st_quote {                       /* the day, from the spark */
    char sym[24];
    double price, prev;                 /* NAN = not known */
    time_t time;                        /* of the last price */
    int n;
    time_t t[ST_SPARK];
    float c[ST_SPARK];
};

struct st_meta {                        /* what a symbol is (meta.txt, from its chart) */
    char sym[24], name[64], currency[8], exchange[32], type[20];
    time_t fetched;                     /* when */
    time_t open_from, open_to;          /* the regular trading hours of its last day */
    double day_hi, day_lo, hi52, lo52, volume;
    int decimals;                       /* the price's (priceHint) */
};

struct st_chart {
    char sym[24];
    int range;
    int n;
    time_t t[ST_POINTS];
    float c[ST_POINTS];
    double prev;                        /* the close before the range (chartPreviousClose) */
    bool ok;
};

struct st_found { char sym[24], name[64], exchange[32], type[20]; };

struct st_fetch {
    pid_t pid;
    char out[600], tmp[640];
    time_t began;
};

struct stocks {
    struct st_item item[ST_MAX];
    int n;
    struct st_quote q[ST_QMAX];
    int nq;
    struct st_meta meta[ST_QMAX];
    int nmeta;
    struct st_chart chart;              /* the curve being looked at (st_want_chart) */
    char want_sym[24];
    int want_range;
    struct st_found found[ST_FOUND];
    int nfound;
    char query[64];                     /* what was searched for (found[] is its answer) */
    bool search_failed;
    int spark_every;                    /* seconds */
    bool failed;                        /* the last fetch of the prices gave nothing */
    char dir[512], conf[512], wconf[512];       /* wconf: stocks-window.conf, the settings of the window and the totals (KEY=VALUE lines) */
    long long conf_ns, wconf_ns;
    char total[4];                      /* the currency of the totals: "EUR" or "USD", empty = chosen by what is held */
    off_t conf_size;
    /* (inside: the fetches and what was read) */
    struct st_fetch f_spark, f_meta, f_chart, f_search;
    int spark_batch;                    /* the batch being fetched */
    time_t spark_mtime[4], chart_mtime;
    long long spark_ns[4], meta_ns;      /* the files' times in nanoseconds (a file written twice in a second is seen twice) */
    off_t meta_size;
    time_t spark_tried, meta_tried;
    char chart_file[600], meta_sym[24], search_sym[64];
    bool chart_force, spark_force;
    struct st_fired fired[ST_MAX * ST_ALERTS];      /* alerts-fired */
    int nfired;
    long long fired_ns;
    unsigned spark_hash;                /* the symbols of the last round of prices (one more round when they change) */
};

/* The list, what is in the cache. `spark_every`: seconds between the fetches of the prices. */
void st_init(struct stocks *s, int spark_every);
/* Keeps it fresh (call it often: it costs a few stats): reads the cache again when it changed, starts the fetches that are due, takes their answers.
 * True when anything shown may have changed. */
bool st_tick(struct stocks *s, time_t now);
void st_free(struct stocks *s);
bool st_busy(const struct stocks *s);
/* The curve to keep: `sym` in `range` (st_tick fetches it, chart holds it when it is there). */
void st_want_chart(struct stocks *s, const char *sym, int range);
/* Fetches the prices and the curve again now. */
void st_refresh(struct stocks *s);
/* Starts a search (the answer comes into found[] through st_tick; "" clears). */
void st_search(struct stocks *s, const char *query);

/* The list: writes stocks.conf (false when it could not). */
bool st_save(struct stocks *s);
/* Adds a symbol at the end (false: there already, the list is full or not a symbol). */
bool st_add(struct stocks *s, const char *sym);
void st_remove(struct stocks *s, int i);
void st_move(struct stocks *s, int i, int dir);
int st_find(const struct stocks *s, const char *sym);

const struct st_quote *st_quote_of(const struct stocks *s, const char *sym);
const struct st_meta *st_meta_of(const struct stocks *s, const char *sym);
/* How many euros a unit of `currency` is (1 for EUR; GBp = pence), NAN when the rate is not known yet. */
double st_eur(const struct stocks *s, const char *currency);

/* The currency the totals are shown in: "EUR" or "USD". Set with st_total_set (kept as `total=` in stocks-window.conf, so the window and the card
 * agree); not set: USD when most of the holdings are quoted in USD, else EUR. st_total_rate = euros in one unit of it (NAN while its rate is unknown),
 * which the totals divide the euros by; `st_total_sign` = "\xe2\x82\xac" or "$". */
const char *st_total_cur(const struct stocks *s);
double st_total_rate(const struct stocks *s);
const char *st_total_sign(const struct stocks *s);
bool st_total_set(struct stocks *s, const char *currency);
/* A line KEY=VALUE of stocks-window.conf: read (false when there is none) and written (the other lines stay). */
bool st_wconf_get(const struct stocks *s, const char *key, char *out, size_t n);
bool st_wconf_put(struct stocks *s, const char *key, const char *value);
/* Is the symbol's market open at `now` (from its trading hours; crypto always)? -1 = not known. */
int st_open(const struct stocks *s, const char *sym, time_t now);
/* A price with the symbol's decimals ("181.56", "0.0123", "46 341.57"). */
void st_price_text(const struct stocks *s, const char *sym, double v, char *out, size_t n);
/* The symbol's name ("Apple Inc."), else the symbol. */
const char *st_name(const struct stocks *s, const char *sym);
/* The range's label ("1D" .. "5Y"). */
const char *st_range_name(int range);

/* Has this alert of the i-th symbol fired (for its level; a move alert today)? */
bool st_alert_fired(const struct stocks *s, int i, int kind, time_t now);
/* Does any alert of the list wait (set and not fired)? */
bool st_alerts_armed(const struct stocks *s, time_t now);
/* The next alert that is due now: its symbol's index and kind, the notification's title and text, and it is written as fired. False = none. */
bool st_alert_take(struct stocks *s, time_t now, int *i, int *kind, char *title, size_t tn, char *body, size_t bn);
/* The pid of a running `mellagui-stocks --alerts`, 0 = none. */
int st_alerts_pid(void);
/* Starts it (detached) unless it runs; the program is mellagui-stocks beside this one, else on the PATH. */
void st_alerts_spawn(void);
/* The process of `mellagui-stocks --alerts`; returns the exit code. */
int st_alerts_daemon(void);

/* The parsers (the selftest and the tests use them too). */
int st_parse_spark(const char *json, struct st_quote *q, int max);
bool st_parse_chart(const char *json, struct st_chart *c, struct st_meta *m);
int st_parse_search(const char *json, struct st_found *f, int max);
int st_selftest(void);

#endif
