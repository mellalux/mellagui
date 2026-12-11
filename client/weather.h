#ifndef MELLAGUI_WEATHER_H
#define MELLAGUI_WEATHER_H

/*
 * weather - the weather of one place, from the Estonian Weather Service (Keskkonnaagentuur, www.ilmateenistus.ee), for mellagui-weather and the
 * desktop card (mellagui-gadget weather). No key, no library: curl fetches, the parsers below read.
 *
 * Sources (all public, the service's own pages use them):
 *   ilma_andmed/xml/observations.php   every station's last measurement (temperature, wind, humidity, pressure, sometimes the weather in words)
 *   ilma_andmed/xml/forecast.php       four days, night and day: the weather in words, min .. max, a text (?lang=eng: in English)
 *   ilma_andmed/xml/hoiatus.php        the warnings in force, by area (land and sea areas), in English too
 *   wp-content/themes/ilm2020/meteogram.php?coordinates=LAT;LON   hour by hour for about three days at any place in Estonia, and the warning level
 *                                      of each day there (a place outside Estonia gets "Query failed": only the other three are shown then)
 * The radar is not here: mellagui-weather fetches its pictures (WMS) itself.
 *
 * Everything fetched is kept in $XDG_CACHE_HOME/mellagui/weather/ (observations 10 minutes, the hours 30, the days 60, warnings 15): a second program
 * (the card and the window) reads what the first one fetched. The files are written whole (curl into NAME.part, renamed). Nothing ever waits: wx_tick
 * starts a curl and looks whether it ended.
 *
 * $MELLAGUI_WEATHER_CURL replaces curl (the tests: a fake that copies files); $MELLAGUI_WEATHER_URL replaces https://www.ilmateenistus.ee.
 * now.txt in the cache folder is a short summary for other programs (temp=, phen=, icon=, wind=, gust=, warn=, time=).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define WX_HOURS 96
#define WX_DAYS 4
#define WX_WARN 24
#define WX_STATIONS 200

/* What the weather looks like, for the icons (from the service's words in English: "Light snow shower", "Cloudy with clear spells" ...). */
enum wx_icon { WXI_NONE, WXI_CLEAR, WXI_FEW, WXI_PARTLY, WXI_CLOUDY, WXI_SHOWER, WXI_RAIN, WXI_SNOWSHOWER, WXI_SNOW, WXI_SLEET, WXI_BLIZZARD, WXI_HAIL,
               WXI_THUNDER, WXI_FOG, WXI_GLAZE };

struct wx_place {
    char name[64];                      /* "Tallinn-Harku", "Europe/Tallinn" ... */
    double lat, lon;
    bool ok;
};

struct wx_obs {                         /* a station's last measurement; NAN = the station does not measure it */
    char station[64];
    double dist_km;
    time_t t;
    double temp, hum, wind, gust, wdir, pressure, precip, vis, water, uv;
    char phen[48];                      /* the weather in words, from the nearest station that says it (else empty) */
};

struct wx_hour {
    time_t t;                           /* the hour's start */
    double temp, precip, wind, gust, wdir, pressure;
    char phen[48];                      /* in English */
};

struct wx_half {                        /* a night or a day of the four days' forecast */
    bool has;
    char phen[48];
    double tmin, tmax;
    char text[800];
};

struct wx_day {
    char date[11];                      /* YYYY-MM-DD */
    struct wx_half night, day;
};

struct wx_warn {
    time_t t;
    char area[80];
    char text[480];
    bool sea;                           /* a sea or lake area (Gulf of Finland, Lake Peipus ...) */
};

struct wx_station {
    char name[64];
    double lat, lon;
};

struct wx_data {
    bool has_obs;
    struct wx_obs obs;
    int nhour;
    struct wx_hour hour[WX_HOURS];
    int nday;
    struct wx_day day[WX_DAYS];
    int nwarn;
    struct wx_warn warn[WX_WARN];
    int nlevel;                         /* the meteogram's warning level of the place, by day (0 = none, 1 yellow, 2 orange, 3 red) */
    char level_date[6][11];
    int level[6];
    int nst;                            /* every station of the observations, for choosing a place */
    struct wx_station st[WX_STATIONS];
    time_t got_obs, got_hours, got_days, got_warn;      /* when each part was fetched (the cache file's time), 0 = never */
    bool hours_failed;                  /* the meteogram said no (a place outside Estonia) */
};

/* ---- the parsers (no I/O; each returns false when the text is not what it should be) ---- */

bool wx_parse_observations(const char *xml, double lat, double lon, struct wx_data *d);
bool wx_parse_forecast(const char *xml, struct wx_data *d);
bool wx_parse_meteogram(const char *json, struct wx_data *d);
bool wx_parse_warnings(const char *xml, struct wx_data *d);

/* The icon for the service's words ("Moderate snowfall" ...), and how strong it is (1 light, 2 moderate, 3 heavy). */
enum wx_icon wx_icon_of(const char *phen, int *strength);
/* Kilometres between two places. */
double wx_distance(double lat1, double lon1, double lat2, double lon2);
/* "SE" for 135 degrees (the direction the wind comes from). */
const char *wx_compass(double deg);
/* How cold it feels (the wind chill of Environment Canada, for -50 .. +10 C and wind over 1.3 m/s), else the temperature. */
double wx_feels(double temp, double wind_ms);
/* The warning level of a day ("YYYY-MM-DD") at the place, 0 when unknown. */
int wx_level(const struct wx_data *d, const char *date);

/* ---- the place ---- */

/* weather.conf (place = NAME, lat = , lon = ), else the place of the sun's times (smartsun.h: smart-place.conf or the time zone). */
bool wx_place_load(struct wx_place *p);
bool wx_place_save(const struct wx_place *p);

/* ---- fetching and the cache ---- */

struct wx_fetch {
    pid_t pid;
    char out[1024], tmp[1100];
};

bool wx_fetch_start(struct wx_fetch *f, const char *url, const char *out, int max_seconds);
int wx_fetch_poll(struct wx_fetch *f);          /* 0 runs, 1 written, -1 failed; never waits */
void wx_fetch_cancel(struct wx_fetch *f);
void wx_cache_path(char *out, size_t n, const char *file);     /* $XDG_CACHE_HOME/mellagui/weather/FILE (the folder is made) */
const char *wx_base_url(void);
char *wx_read_file(const char *path, size_t max, size_t *len);

enum { WXS_OBS, WXS_HOURS, WXS_DAYS, WXS_WARN, WXS_N };

struct wx {
    struct wx_place place;
    struct wx_data data;
    struct wx_fetch f[WXS_N];
    time_t failed[WXS_N];               /* the last failed fetch (tried again after 5 minutes) */
    time_t loaded[WXS_N];               /* the cache file's time when it was read last */
    bool force;                         /* wx_refresh: fetch everything now */
};

void wx_init(struct wx *w);
/* Starts the fetches that are due and reads what was fetched (by this program or another one). True when the data changed. */
bool wx_tick(struct wx *w, time_t now);
void wx_refresh(struct wx *w);                  /* fetch again now, whatever the cache says */
void wx_set_place(struct wx *w, const struct wx_place *p);
void wx_free(struct wx *w);                     /* ends the fetches */
bool wx_busy(const struct wx *w);               /* a fetch runs */
/* The hour of the forecast that contains `now` (-1 = none). */
int wx_hour_now(const struct wx_data *d, time_t now);
/* The temperature to show now: the station's (when it is close, 25 km), else the forecast hour's; NAN when neither. */
double wx_temp_now(const struct wx_data *d, time_t now, char *phen, size_t n);
/* Writes now.txt for other programs. */
void wx_write_summary(const struct wx *w, time_t now);

/* ---- drawing (in a wlwin) ---- */

struct wlwin;
/* An icon of `size` logical pixels centred on (cx, cy); `night` draws the moon where the sun would be; `bg` is the colour under it. */
void wx_draw_icon(struct wlwin *win, int cx, int cy, int size, enum wx_icon icon, int strength, bool night, uint32_t bg);
/* Is it night at `t` at the place (the sun under the horizon)? */
bool wx_is_night(const struct wx_place *p, time_t t);
/* A temperature as text: "-3°", "+12°" (whole degrees; "-" when NAN). */
void wx_temp_text(double t, char *out, size_t n);

int wx_selftest(void);

#endif
