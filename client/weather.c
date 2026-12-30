/*
 * weather.c - see weather.h.
 */
#include "weather.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "json.h"
#include "smartsun.h"
#include "theme.h"
#include "util.h"
#include "wlrail.h"
#include "wlwin.h"
#include "xmltree.h"
#include "../src/lang.h"

#define WX_UA "MellaGUI-weather/1.0"

/* how long each part stays fresh, and the wait after a failure (seconds) */
static const int FRESH[WXS_N] = { 600, 1800, 3600, 900 };
#define RETRY_S 300

/* ---------------------------------------------------------------- small things ---------------------------------------------------------------- */

static double num_of(const struct json *obj, const char *key)
{
    const char *s = json_str(obj, key, NULL);
    if (!s || !*s)
        return NAN;
    char *end;
    double v = strtod(s, &end);
    return end == s ? NAN : v;
}

static void copy(char *dst, size_t n, const char *s)
{
    snprintf(dst, n, "%s", s ? s : "");
}

double wx_distance(double lat1, double lon1, double lat2, double lon2)
{
    double p1 = lat1 * M_PI / 180, p2 = lat2 * M_PI / 180, dp = p2 - p1, dl = (lon2 - lon1) * M_PI / 180;
    double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
    return 6371.0 * 2 * atan2(sqrt(a), sqrt(1 - a));
}

const char *wx_compass(double deg)
{
    static const char *const N[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
    if (isnan(deg))
        return "";
    int k = (int)floor(fmod(deg + 22.5 + 360.0, 360.0) / 45.0);
    return N[k & 7];
}

double wx_feels(double t, double v)
{
    if (isnan(t))
        return NAN;
    if (isnan(v) || t > 10 || v <= 1.3)
        return t;
    double k = pow(v * 3.6, 0.16);
    return 13.12 + 0.6215 * t - 11.37 * k + 0.3965 * t * k;
}

void wx_temp_text(double t, char *out, size_t n)
{
    if (isnan(t)) {
        snprintf(out, n, "-");
        return;
    }
    long r = lround(t);
    if (r == 0)
        snprintf(out, n, "0\xc2\xb0");
    else
        snprintf(out, n, "%+ld\xc2\xb0", r);
}

/* a local time "2026-12-11T13:00:00" (the service's: Estonian time, taken to be this computer's) */
static time_t local_time(const char *s)
{
    struct tm tm = { 0 };
    if (!s || sscanf(s, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

enum wx_icon wx_icon_of(const char *phen, int *strength)
{
    char s[64];
    size_t i = 0;
    for (; phen && phen[i] && i + 1 < sizeof(s); i++)
        s[i] = (char)((phen[i] >= 'A' && phen[i] <= 'Z') ? phen[i] + 32 : phen[i]);
    s[i] = 0;
    int st = strstr(s, "heavy") || strstr(s, "storm") || strstr(s, "strong") ? 3 : strstr(s, "moderate") ? 2 : 1;
    if (strength)
        *strength = st;
    if (!s[0])
        return WXI_NONE;
    if (strstr(s, "thunder"))
        return WXI_THUNDER;
    if (strstr(s, "hail"))
        return WXI_HAIL;
    if (strstr(s, "glaze"))
        return WXI_GLAZE;
    if (strstr(s, "blizzard") || strstr(s, "snowstorm") || strstr(s, "blowing") || strstr(s, "drifting")) {
        if (strength)
            *strength = 3;
        return WXI_BLIZZARD;
    }
    if (strstr(s, "sleet"))
        return WXI_SLEET;
    if (strstr(s, "snow shower"))
        return WXI_SNOWSHOWER;
    if (strstr(s, "snow"))
        return WXI_SNOW;
    if (strstr(s, "shower"))
        return WXI_SHOWER;
    if (strstr(s, "rain") || strstr(s, "drizzle"))
        return WXI_RAIN;
    if (strstr(s, "fog") || strstr(s, "mist") || strstr(s, "haze"))
        return WXI_FOG;
    if (strstr(s, "clear spells") || strstr(s, "variable"))
        return WXI_PARTLY;
    if (strstr(s, "few clouds"))
        return WXI_FEW;
    if (strstr(s, "overcast") || strstr(s, "cloud"))
        return WXI_CLOUDY;
    if (strstr(s, "clear") || strstr(s, "sun"))
        return WXI_CLEAR;
    return WXI_CLOUDY;
}

/* the meteogram's className ("light_snowfall", "cloudy_with_clear_spells") as words */
static void class_words(const char *cls, char *out, size_t n)
{
    size_t i = 0;
    for (; cls && cls[i] && i + 1 < n; i++)
        out[i] = cls[i] == '_' ? ' ' : cls[i];
    out[i] = 0;
    if (out[0] >= 'a' && out[0] <= 'z')
        out[0] = (char)(out[0] - 32);
}

/* ---------------------------------------------------------------- the parsers ---------------------------------------------------------------- */

bool wx_parse_observations(const char *xml, double lat, double lon, struct wx_data *d)
{
    struct json *root = xml ? xml_parse(xml) : NULL;
    if (!root || root->type != JSON_OBJ || !root->key || strcmp(root->key, "observations")) {
        json_free(root);
        return false;
    }
    time_t t = (time_t)strtoll(json_str(root, "@timestamp", "0"), NULL, 10);
    double best = 1e9, best_phen = 1e9;
    struct wx_obs o = { 0 };
    char phen[48] = "";
    d->nst = 0;
    for (struct json *st = root->child; st; st = st->next) {
        if (!st->key || strcmp(st->key, "station") || st->type != JSON_OBJ)
            continue;
        const char *name = json_str(st, "name", "");
        double la = num_of(st, "latitude"), lo = num_of(st, "longitude");
        if (isnan(la) || isnan(lo) || !*name)
            continue;
        if (d->nst < WX_STATIONS) {
            struct wx_station *s = &d->st[d->nst++];
            copy(s->name, sizeof(s->name), name);
            s->lat = la;
            s->lon = lo;
        }
        double km = wx_distance(lat, lon, la, lo);
        const char *ph = json_str(st, "phenomenon", "");
        if (*ph && km < best_phen && km <= 60) {
            best_phen = km;
            copy(phen, sizeof(phen), ph);
        }
        double temp = num_of(st, "airtemperature");
        if (isnan(temp) || km >= best)
            continue;
        best = km;
        memset(&o, 0, sizeof(o));
        copy(o.station, sizeof(o.station), name);
        o.dist_km = km;
        o.t = t;
        o.temp = temp;
        o.hum = num_of(st, "relativehumidity");
        o.wind = num_of(st, "windspeed");
        o.gust = num_of(st, "windspeedmax");
        o.wdir = num_of(st, "winddirection");
        o.pressure = num_of(st, "airpressure");
        o.precip = num_of(st, "precipitations");
        o.vis = num_of(st, "visibility");
        o.water = num_of(st, "watertemperature");
        o.uv = num_of(st, "uvindex");
    }
    json_free(root);
    if (best > 1e8)
        return d->nst > 0;
    copy(o.phen, sizeof(o.phen), phen);
    d->obs = o;
    d->has_obs = true;
    return true;
}

static void half_of(const struct json *h, struct wx_half *out)
{
    memset(out, 0, sizeof(*out));
    if (!h || h->type != JSON_OBJ)
        return;
    out->has = true;
    copy(out->phen, sizeof(out->phen), json_str(h, "phenomenon", ""));
    out->tmin = num_of(h, "tempmin");
    out->tmax = num_of(h, "tempmax");
    copy(out->text, sizeof(out->text), json_str(h, "text", ""));
}

bool wx_parse_forecast(const char *xml, struct wx_data *d)
{
    struct json *root = xml ? xml_parse(xml) : NULL;
    if (!root || root->type != JSON_OBJ || !root->key || strcmp(root->key, "forecasts")) {
        json_free(root);
        return false;
    }
    d->nday = 0;
    for (struct json *f = root->child; f && d->nday < WX_DAYS; f = f->next) {
        if (!f->key || strcmp(f->key, "forecast") || f->type != JSON_OBJ)
            continue;
        struct wx_day *day = &d->day[d->nday++];
        copy(day->date, sizeof(day->date), json_str(f, "@date", ""));
        half_of(json_get(f, "night"), &day->night);
        half_of(json_get(f, "day"), &day->day);
    }
    json_free(root);
    return d->nday > 0;
}

static const struct json *attrs(const struct json *obj, const char *key)
{
    return json_get(json_get(obj, key), "@attributes");
}

bool wx_parse_meteogram(const char *text, struct wx_data *d)
{
    struct json *root = text ? json_parse(text) : NULL;
    const struct json *list = json_get(json_get(json_get(root, "forecast"), "tabular"), "time");
    if (!list || list->type != JSON_ARR) {
        json_free(root);
        return false;
    }
    d->nhour = 0;
    for (const struct json *h = list->child; h && d->nhour < WX_HOURS; h = h->next) {
        time_t t = local_time(json_str(json_get(h, "@attributes"), "from", NULL));
        if (!t)
            continue;
        struct wx_hour *o = &d->hour[d->nhour++];
        o->t = t;
        o->temp = num_of(attrs(h, "temperature"), "value");
        o->precip = num_of(attrs(h, "precipitation"), "value");
        o->wind = num_of(attrs(h, "windSpeed"), "mps");
        o->gust = num_of(attrs(h, "windGust"), "mps");
        o->wdir = num_of(attrs(h, "windDirection"), "deg");
        o->pressure = num_of(attrs(h, "pressure"), "value");
        const struct json *ph = attrs(h, "phenomen");
        const char *en = json_str(ph, "en", "");
        if (*en)
            copy(o->phen, sizeof(o->phen), en);
        else
            class_words(json_str(ph, "className", ""), o->phen, sizeof(o->phen));
    }
    d->nlevel = 0;
    const char *by = json_str(root, "warningsByDate", NULL);         /* JSON in a string */
    struct json *w = by ? json_parse(by) : NULL;
    for (const struct json *e = w ? w->child : NULL; e && d->nlevel < 6; e = e->next) {
        if (!e->key)
            continue;
        copy(d->level_date[d->nlevel], sizeof(d->level_date[0]), e->key);
        d->level[d->nlevel++] = LM_CLAMP((int)strtol(json_str(e, "MAX_LEVEL", "0"), NULL, 10), 0, 3);      /* "2" or 2 */
    }
    json_free(w);
    json_free(root);
    return d->nhour > 0;
}

int wx_level(const struct wx_data *d, const char *date)
{
    for (int i = 0; i < d->nlevel; i++)
        if (!strcmp(d->level_date[i], date))
            return d->level[i];
    return 0;
}

static bool sea_area(const char *a)
{
    static const char *const W[] = { "gulf", "sea", "lake", "bay", "strait", "sound", "v\xc3\xa4inameri", "peipus", "harbour", "coastal waters", "moonsund" };
    char s[96];
    size_t i = 0;
    for (; a[i] && i + 1 < sizeof(s); i++)
        s[i] = (char)((a[i] >= 'A' && a[i] <= 'Z') ? a[i] + 32 : a[i]);
    s[i] = 0;
    for (size_t k = 0; k < sizeof(W) / sizeof(W[0]); k++)
        if (strstr(s, W[k]))
            return true;
    return false;
}

bool wx_parse_warnings(const char *xml, struct wx_data *d)
{
    struct json *root = xml ? xml_parse(xml) : NULL;
    if (!root || !root->key || strcmp(root->key, "warnings")) {
        json_free(root);
        return false;
    }
    d->nwarn = 0;
    for (struct json *w = root->type == JSON_OBJ ? root->child : NULL; w && d->nwarn < WX_WARN; w = w->next) {
        if (!w->key || strcmp(w->key, "warning") || w->type != JSON_OBJ)
            continue;
        struct wx_warn *o = &d->warn[d->nwarn];
        memset(o, 0, sizeof(*o));
        o->t = (time_t)strtoll(json_str(w, "timestamp", "0"), NULL, 10);
        const char *area = json_str(w, "area_eng", "");
        copy(o->area, sizeof(o->area), *area ? area : json_str(w, "area_est", ""));
        const char *txt = json_str(w, "content_eng", "");
        copy(o->text, sizeof(o->text), *txt ? txt : json_str(w, "content_est", ""));
        if (!o->area[0] && !o->text[0])
            continue;
        o->sea = sea_area(o->area);
        d->nwarn++;
    }
    for (int i = 1; i < d->nwarn; i++)                                  /* the land first, then the sea; each newest first */
        for (int j = i; j > 0; j--) {
            struct wx_warn *a = &d->warn[j - 1], *b = &d->warn[j];
            if (a->sea > b->sea || (a->sea == b->sea && a->t < b->t)) {
                struct wx_warn t = *a;
                *a = *b;
                *b = t;
            } else {
                break;
            }
        }
    json_free(root);
    return true;
}

/* ---------------------------------------------------------------- the place ---------------------------------------------------------------- */

static void conf_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/weather.conf", x);
    else
        snprintf(out, n, "%s/.config/mellagui/weather.conf", h && *h ? h : ".");
}

bool wx_place_load(struct wx_place *p)
{
    memset(p, 0, sizeof(*p));
    char path[PATH_MAX], line[256];
    conf_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    bool la = false, lo = false;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = 0;
            char *v = strchr(line, '=');
            if (!v || line[0] == '#')
                continue;
            *v++ = 0;
            while (*v == ' ')
                v++;
            char *k = line;
            while (*k == ' ')
                k++;
            char *e = k + strlen(k);
            while (e > k && e[-1] == ' ')
                *--e = 0;
            if (!strcmp(k, "place"))
                copy(p->name, sizeof(p->name), v);
            else if (!strcmp(k, "lat"))
                la = sscanf(v, "%lf", &p->lat) == 1;
            else if (!strcmp(k, "lon"))
                lo = sscanf(v, "%lf", &p->lon) == 1;
        }
        fclose(f);
    }
    if (la && lo && fabs(p->lat) <= 90 && fabs(p->lon) <= 180) {
        if (!p->name[0])
            snprintf(p->name, sizeof(p->name), "%.3f, %.3f", p->lat, p->lon);
        p->ok = true;
        return true;
    }
    char name[64] = "";
    if (sun_place(&p->lat, &p->lon, name, sizeof(name))) {
        const char *slash = strrchr(name, '/');
        copy(p->name, sizeof(p->name), slash ? slash + 1 : name);
        for (char *c = p->name; *c; c++)
            if (*c == '_')
                *c = ' ';
        p->ok = true;
        return true;
    }
    p->lat = 59.437;                                                    /* nothing says: the middle of Tallinn */
    p->lon = 24.745;
    copy(p->name, sizeof(p->name), tr("Tallinn"));
    p->ok = true;
    return false;
}

bool wx_place_save(const struct wx_place *p)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_path(path, sizeof(path));
    for (char *c = path + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(path, 0700);
            *c = '/';
        }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-weather: the place whose weather is shown (written by the program)\nplace = %s\nlat = %.5f\nlon = %.5f\n", p->name, p->lat, p->lon);
    if (fclose(f) != 0 || rename(tmp, path) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

/* ---------------------------------------------------------------- fetching ---------------------------------------------------------------- */

void wx_cache_path(char *out, size_t n, const char *file)
{
    const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
    char dir[PATH_MAX];
    if (x && *x)
        snprintf(dir, sizeof(dir), "%s/mellagui/weather", x);
    else
        snprintf(dir, sizeof(dir), "%s/.cache/mellagui/weather", h && *h ? h : ".");
    for (char *c = dir + 1;; c++) {
        if (*c == '/' || !*c) {
            char keep = *c;
            *c = 0;
            mkdir(dir, 0700);
            *c = keep;
            if (!keep)
                break;
        }
    }
    snprintf(out, n, "%s/%s", dir, file);
}

const char *wx_base_url(void)
{
    const char *u = getenv("MELLAGUI_WEATHER_URL");
    return u && *u ? u : "https://www.ilmateenistus.ee";
}

char *wx_read_file(const char *path, size_t max, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 65536, n = 0;
    char *buf = malloc(cap + 1);
    while (buf) {
        if (n == cap) {
            if (cap >= max)
                break;
            cap = LM_MIN(cap * 2, max);
            char *nb = realloc(buf, cap + 1);
            if (!nb) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = nb;
        }
        size_t r = fread(buf + n, 1, cap - n, f);
        if (!r)
            break;
        n += r;
    }
    fclose(f);
    if (!buf)
        return NULL;
    buf[n] = 0;
    if (len)
        *len = n;
    return buf;
}

void wx_fetch_cancel(struct wx_fetch *f)
{
    if (f->pid > 0) {
        kill(-f->pid, SIGKILL);
        kill(f->pid, SIGKILL);
        waitpid(f->pid, NULL, 0);
        unlink(f->tmp);
    }
    f->pid = 0;
}

bool wx_fetch_start(struct wx_fetch *f, const char *url, const char *out, int max_seconds)
{
    wx_fetch_cancel(f);
    snprintf(f->out, sizeof(f->out), "%s", out);
    snprintf(f->tmp, sizeof(f->tmp), "%s.part", out);
    char secs[16];
    snprintf(secs, sizeof(secs), "%d", max_seconds);
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0)
        return false;
    if (pid == 0) {
        setpgid(0, 0);
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDWR);
        dup2(nul, 0);
        dup2(nul, 1);
        dup2(nul, 2);
        signal(SIGCHLD, SIG_DFL);
        const char *curl = getenv("MELLAGUI_WEATHER_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-s", "-f", "-L", "--compressed", "--max-time", secs, "-A", WX_UA, "-o", f->tmp, "--", url, (char *)NULL);
        _exit(127);
    }
    f->pid = pid;
    return true;
}

int wx_fetch_poll(struct wx_fetch *f)
{
    if (f->pid <= 0)
        return -1;
    int status;
    pid_t r = waitpid(f->pid, &status, WNOHANG);
    if (r == 0)
        return 0;
    f->pid = 0;
    struct stat st;
    if (r < 0 && errno == ECHILD && stat(f->tmp, &st) == 0 && st.st_size > 0 && rename(f->tmp, f->out) == 0)
        return 1;                                                       /* SIGCHLD ignored by the program: no status, the file says it */
    if (r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 && stat(f->tmp, &st) == 0 && st.st_size > 0 && rename(f->tmp, f->out) == 0)
        return 1;
    unlink(f->tmp);
    return -1;
}

/* ---------------------------------------------------------------- keeping it fresh ---------------------------------------------------------------- */

static void source_file(const struct wx *w, int s, char *out, size_t n)
{
    char name[96];
    switch (s) {
    case WXS_OBS: snprintf(name, sizeof(name), "observations.xml"); break;
    case WXS_HOURS: snprintf(name, sizeof(name), "hours-%.3f-%.3f.json", w->place.lat, w->place.lon); break;
    case WXS_DAYS: snprintf(name, sizeof(name), "forecast.xml"); break;
    default: snprintf(name, sizeof(name), "warnings.xml"); break;
    }
    wx_cache_path(out, n, name);
}

static void source_url(const struct wx *w, int s, char *out, size_t n)
{
    const char *b = wx_base_url();
    switch (s) {
    case WXS_OBS: snprintf(out, n, "%s/ilma_andmed/xml/observations.php", b); break;
    case WXS_HOURS: snprintf(out, n, "%s/wp-content/themes/ilm2020/meteogram.php?coordinates=%.4f;%.4f", b, w->place.lat, w->place.lon); break;
    case WXS_DAYS: snprintf(out, n, "%s/ilma_andmed/xml/forecast.php?lang=eng", b); break;
    default: snprintf(out, n, "%s/ilma_andmed/xml/hoiatus.php", b); break;
    }
}

void wx_init(struct wx *w)
{
    memset(w, 0, sizeof(*w));
    wx_place_load(&w->place);
}

void wx_free(struct wx *w)
{
    for (int s = 0; s < WXS_N; s++)
        wx_fetch_cancel(&w->f[s]);
}

void wx_refresh(struct wx *w)
{
    w->force = true;
    memset(w->failed, 0, sizeof(w->failed));
}

void wx_set_place(struct wx *w, const struct wx_place *p)
{
    w->place = *p;
    wx_fetch_cancel(&w->f[WXS_HOURS]);
    w->data.nhour = 0;
    w->data.nlevel = 0;
    w->data.has_obs = false;
    w->data.hours_failed = false;
    w->loaded[WXS_HOURS] = w->loaded[WXS_OBS] = 0;
    w->failed[WXS_HOURS] = 0;
}

bool wx_busy(const struct wx *w)
{
    for (int s = 0; s < WXS_N; s++)
        if (w->f[s].pid > 0)
            return true;
    return false;
}

static bool load(struct wx *w, int s, const char *path)
{
    char *text = wx_read_file(path, 8u << 20, NULL);
    if (!text)
        return false;
    bool ok;
    struct wx_data *d = &w->data;
    switch (s) {
    case WXS_OBS: ok = wx_parse_observations(text, w->place.lat, w->place.lon, d); break;
    case WXS_HOURS:
        ok = wx_parse_meteogram(text, d);
        d->hours_failed = !ok;
        break;
    case WXS_DAYS: ok = wx_parse_forecast(text, d); break;
    default: ok = wx_parse_warnings(text, d); break;
    }
    free(text);
    return ok;
}

bool wx_tick(struct wx *w, time_t now)
{
    bool changed = false;
    for (int s = 0; s < WXS_N; s++) {
        char path[PATH_MAX];
        source_file(w, s, path, sizeof(path));
        if (w->f[s].pid > 0) {
            int r = wx_fetch_poll(&w->f[s]);
            if (r < 0) {
                w->failed[s] = now;
                changed = true;                                         /* (the busy sign goes) */
            }
        }
        struct stat st;
        bool have = stat(path, &st) == 0;
        if (have && st.st_mtime != w->loaded[s]) {
            w->loaded[s] = st.st_mtime;
            bool ok = load(w, s, path);
            time_t *got = s == WXS_OBS ? &w->data.got_obs : s == WXS_HOURS ? &w->data.got_hours : s == WXS_DAYS ? &w->data.got_days : &w->data.got_warn;
            *got = ok ? st.st_mtime : *got;
            changed = true;
        }
        bool stale = !have || now - st.st_mtime >= FRESH[s] || w->force;
        if (s == WXS_HOURS && w->data.hours_failed && have && now - st.st_mtime < 6 * 3600 && !w->force)
            stale = false;                                              /* a place the service does not know: ask again only now and then */
        if (w->f[s].pid <= 0 && stale && (!w->failed[s] || now - w->failed[s] >= RETRY_S)) {
            char url[512];
            source_url(w, s, url, sizeof(url));
            if (wx_fetch_start(&w->f[s], url, path, 30))
                changed = true;
            else
                w->failed[s] = now;
        }
    }
    w->force = false;
    return changed;
}

int wx_hour_now(const struct wx_data *d, time_t now)
{
    for (int i = 0; i < d->nhour; i++)
        if (now >= d->hour[i].t && now < d->hour[i].t + 3600)
            return i;
    if (d->nhour && now < d->hour[0].t && d->hour[0].t - now < 3600)
        return 0;
    return -1;
}

double wx_temp_now(const struct wx_data *d, time_t now, char *phen, size_t n)
{
    int h = wx_hour_now(d, now);
    if (phen) {
        const char *p = d->has_obs && d->obs.phen[0] ? d->obs.phen : h >= 0 ? d->hour[h].phen : "";
        snprintf(phen, n, "%s", p);
    }
    if (d->has_obs && d->obs.dist_km <= 25 && !isnan(d->obs.temp))
        return d->obs.temp;
    if (h >= 0)
        return d->hour[h].temp;
    return d->has_obs ? d->obs.temp : NAN;
}

void wx_write_summary(const struct wx *w, time_t now)
{
    char path[PATH_MAX], tmp[PATH_MAX + 8], phen[48];
    const struct wx_data *d = &w->data;
    if (!d->has_obs && !d->nhour)
        return;
    double t = wx_temp_now(d, now, phen, sizeof(phen));
    int h = wx_hour_now(d, now);
    double wind = d->has_obs && !isnan(d->obs.wind) ? d->obs.wind : h >= 0 ? d->hour[h].wind : NAN;
    double gust = d->has_obs && !isnan(d->obs.gust) ? d->obs.gust : h >= 0 ? d->hour[h].gust : NAN;
    int strength = 0;
    enum wx_icon ic = wx_icon_of(phen, &strength);
    static const char *const NAMES[] = { "none", "clear", "few", "partly", "cloudy", "shower", "rain", "snowshower", "snow", "sleet", "blizzard", "hail", "thunder", "fog", "glaze" };
    struct tm tm;
    char date[16];
    localtime_r(&now, &tm);
    strftime(date, sizeof(date), "%Y-%m-%d", &tm);
    wx_cache_path(path, sizeof(path), "now.txt");
    snprintf(tmp, sizeof(tmp), "%s.%d", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    fprintf(f, "# the weather now (mellagui-weather / the weather card); the Estonian Weather Service\n");
    fprintf(f, "place=%s\ntime=%lld\ntemp=%.1f\nphen=%s\nicon=%s\nstrength=%d\nwind=%.1f\ngust=%.1f\nwarn=%d\n", w->place.name, (long long)now, t, phen,
            NAMES[ic], strength, wind, gust, wx_level(d, date));
    if (fclose(f) != 0 || rename(tmp, path) < 0)
        unlink(tmp);
}

/* ---------------------------------------------------------------- drawing ---------------------------------------------------------------- */

bool wx_is_night(const struct wx_place *p, time_t t)
{
    int rise, set;
    if (!sun_events(t, p->lat, p->lon, &rise, &set)) {
        struct tm tm;
        localtime_r(&t, &tm);                                           /* polar: winter = night */
        return tm.tm_mon <= 2 || tm.tm_mon >= 9 ? p->lat > 0 : p->lat < 0;
    }
    struct tm tm;
    localtime_r(&t, &tm);
    int m = tm.tm_hour * 60 + tm.tm_min;
    return m < rise || m >= set;
}

static void disc(struct wlwin *w, double cx, double cy, double r, uint32_t c)
{
    int ri = (int)lround(r);
    if (ri < 1)
        ri = 1;
    wlwin_round_fill(w, (int)lround(cx) - ri, (int)lround(cy) - ri, 2 * ri, 2 * ri, ri, c);
}

static void line(struct wlwin *w, double x0, double y0, double x1, double y1, int t, uint32_t c)
{
    wlrail_line(w, (int)lround(x0), (int)lround(y0), (int)lround(x1), (int)lround(y1), t, c);
}

static void sun(struct wlwin *w, double cx, double cy, double r, int t)
{
    for (int k = 0; k < 8; k++) {
        double a = k * M_PI / 4;
        line(w, cx + cos(a) * r * 1.35, cy + sin(a) * r * 1.35, cx + cos(a) * r * 1.75, cy + sin(a) * r * 1.75, t, 0xf5a623);
    }
    disc(w, cx, cy, r, 0xf5a623);
    disc(w, cx - r * 0.12, cy - r * 0.12, r * 0.78, 0xffc93c);
}

static void moon(struct wlwin *w, double cx, double cy, double r, uint32_t bg)
{
    disc(w, cx, cy, r, 0xe9dfb3);
    disc(w, cx + r * 0.5, cy - r * 0.38, r * 0.86, bg);
}

/* a cloud whose flat bottom is at `y`, `wd` wide, centred on x */
static void cloud(struct wlwin *w, double x, double y, double wd, uint32_t body, uint32_t edge)
{
    double h = wd * 0.34;
    for (int pass = 0; pass < 2; pass++) {
        double e = pass ? 0 : LM_MAX(1.0, wd / 40.0);
        uint32_t c = pass ? body : edge;
        int bx = (int)lround(x - wd / 2 - e), by = (int)lround(y - h - e), bw2 = (int)lround(wd + 2 * e), bh2 = (int)lround(h + 2 * e);
        wlwin_round_fill(w, bx, by, bw2, bh2, bh2 / 2, c);
        disc(w, x - wd * 0.18, y - h * 0.95, wd * 0.21 + e, c);
        disc(w, x + wd * 0.1, y - h * 1.15, wd * 0.28 + e, c);
    }
}

static void flake(struct wlwin *w, double x, double y, double r, int t, uint32_t c)
{
    for (int k = 0; k < 3; k++) {
        double a = k * M_PI / 3 + M_PI / 2;
        line(w, x - cos(a) * r, y - sin(a) * r, x + cos(a) * r, y + sin(a) * r, t, c);
    }
}

void wx_draw_icon(struct wlwin *w, int cx, int cy, int size, enum wx_icon icon, int strength, bool night, uint32_t bg)
{
    double S = size;
    int t = LM_MAX(1, (int)lround(S / 22.0));
    const uint32_t CL = 0xe4eaf1, CL_EDGE = 0x8e9aa8, DARK = 0xa9b4c2, DARK_EDGE = 0x66717f, RAIN = 0x3d8fe0, SNOW = 0x8cc8ff, BOLT = 0xffcf33;
    bool sky = icon == WXI_CLEAR || icon == WXI_FEW || icon == WXI_PARTLY || icon == WXI_SHOWER || icon == WXI_SNOWSHOWER;
    bool wet = icon >= WXI_SHOWER && icon != WXI_FOG;
    strength = LM_CLAMP(strength, 1, 3);
    if (icon == WXI_NONE) {
        disc(w, cx, cy, S * 0.08, DARK);
        return;
    }
    if (icon == WXI_FOG) {
        cloud(w, cx, cy - S * 0.02, S * 0.7, CL, CL_EDGE);
        for (int k = 0; k < 3; k++) {
            int y = (int)lround(cy + S * (0.06 + k * 0.12)), x = (int)lround(cx - S * (0.36 - k * 0.04)), wd = (int)lround(S * (0.72 - k * 0.1));
            wlwin_round_fill(w, x, y, wd, LM_MAX(2, (int)lround(S * 0.06)), (int)lround(S * 0.03), DARK);
        }
        return;
    }
    if (sky) {
        double sx = icon == WXI_CLEAR ? cx : cx - S * 0.14, sy = icon == WXI_CLEAR ? cy : cy - S * 0.16, r = icon == WXI_CLEAR ? S * 0.24 : S * 0.18;
        if (night)
            moon(w, sx, sy, r * 1.1, bg);
        else
            sun(w, sx, sy, r, t);
        if (icon == WXI_CLEAR)
            return;
        double cw = icon == WXI_FEW ? S * 0.55 : S * 0.74;
        double cyb = wet ? cy + S * 0.08 : cy + S * 0.2;
        cloud(w, cx + S * 0.08, cyb, cw, CL, CL_EDGE);
        if (!wet)
            return;
    } else if (icon == WXI_CLOUDY) {
        cloud(w, cx + S * 0.14, cy + S * 0.02, S * 0.6, DARK, DARK_EDGE);
        cloud(w, cx - S * 0.05, cy + S * 0.2, S * 0.78, CL, CL_EDGE);
        return;
    } else {
        cloud(w, cx, cy + S * 0.08, S * 0.84, icon == WXI_THUNDER ? DARK : CL, icon == WXI_THUNDER ? DARK_EDGE : CL_EDGE);
    }
    /* what falls, under the cloud */
    double top = cy + S * 0.16, len = S * 0.16;
    int n = icon == WXI_SHOWER || icon == WXI_SNOWSHOWER ? strength + 1 : strength + 2;
    double span = S * 0.56, x0 = cx - span / 2 + (sky ? S * 0.08 : 0);
    for (int k = 0; k < n; k++) {
        double x = x0 + span * (k + 0.5) / n, y = top + ((k & 1) ? S * 0.08 : 0);
        bool snowy = icon == WXI_SNOW || icon == WXI_SNOWSHOWER || icon == WXI_BLIZZARD || (icon == WXI_SLEET && (k & 1));
        if (icon == WXI_HAIL)
            disc(w, x, y + S * 0.06, S * 0.045, 0xd6ecff);
        else if (snowy)
            flake(w, x, y + S * 0.07, S * 0.065, t, SNOW);
        else
            line(w, x + len * 0.3, y, x - len * 0.15, y + len, t, RAIN);
    }
    if (icon == WXI_THUNDER) {
        double bx = cx + S * 0.02, by = cy + S * 0.12;
        line(w, bx + S * 0.06, by, bx - S * 0.06, by + S * 0.16, t + 1, BOLT);
        line(w, bx - S * 0.06, by + S * 0.16, bx + S * 0.04, by + S * 0.16, t + 1, BOLT);
        line(w, bx + S * 0.04, by + S * 0.16, bx - S * 0.06, by + S * 0.34, t + 1, BOLT);
    } else if (icon == WXI_BLIZZARD) {
        for (int k = 0; k < 2; k++)
            line(w, cx - S * 0.38, cy + S * (0.22 + 0.12 * k), cx - S * 0.18, cy + S * (0.2 + 0.12 * k), t, DARK);
    } else if (icon == WXI_GLAZE) {
        wlwin_round_fill(w, (int)lround(cx - S * 0.32), (int)lround(cy + S * 0.4), (int)lround(S * 0.64), LM_MAX(2, t + 1), t, 0x9ad4f5);
    }
}

/* ---------------------------------------------------------------- self test ---------------------------------------------------------------- */

int wx_selftest(void)
{
    int bad = 0;
#define CHECK(c, ...) do { if (!(c)) { fprintf(stderr, "weather selftest: " __VA_ARGS__); fputc('\n', stderr); bad++; } } while (0)
    static struct wx_data d;
    const char *obs = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<observations timestamp=\"1796983778\">"
                      "<station><name>Far</name><longitude>27.0</longitude><latitude>58.0</latitude><phenomenon>Clear</phenomenon><airtemperature>5.0</airtemperature></station>"
                      "<station><name>Tallinn-Harku</name><longitude>24.6029</longitude><latitude>59.3981</latitude><phenomenon>Light snowfall</phenomenon>"
                      "<airtemperature>-0.9</airtemperature><windspeed>3.9</windspeed><windspeedmax>5.4</windspeedmax><winddirection>110</winddirection>"
                      "<relativehumidity>88.1</relativehumidity><airpressure>993.7</airpressure><waterlevel /></station>"
                      "<station><name>Pirita</name><longitude>24.83</longitude><latitude>59.47</latitude><phenomenon></phenomenon><airtemperature></airtemperature></station>"
                      "</observations>";
    CHECK(wx_parse_observations(obs, 59.437, 24.745, &d), "observations");
    CHECK(d.has_obs && !strcmp(d.obs.station, "Tallinn-Harku") && fabs(d.obs.temp + 0.9) < 1e-9 && fabs(d.obs.gust - 5.4) < 1e-9, "nearest station: %s", d.obs.station);
    CHECK(!strcmp(d.obs.phen, "Light snowfall") && isnan(d.obs.water) && d.nst == 3, "phenomenon %s, %d stations", d.obs.phen, d.nst);
    CHECK(d.obs.dist_km > 7 && d.obs.dist_km < 10, "distance %.2f", d.obs.dist_km);
    const char *fc = "<forecasts><forecast date=\"2026-12-11\"><night><phenomenon>Snowstorm</phenomenon><tempmin>-4</tempmin><tempmax>3</tempmax><text>Overcast.</text>"
                     "<place><name>Harku</name></place></night><day><phenomenon>Light snow shower</phenomenon><tempmin>-2</tempmin><tempmax>2</tempmax><text>Snow.</text></day></forecast>"
                     "<forecast date=\"2026-12-12\"><night><phenomenon>Clear</phenomenon><tempmin>-9</tempmin><tempmax>-5</tempmax><text>Cold.</text></night>"
                     "<day><phenomenon>Few clouds</phenomenon><tempmin>-6</tempmin><tempmax>-2</tempmax><text>Sunny.</text></day></forecast></forecasts>";
    CHECK(wx_parse_forecast(fc, &d) && d.nday == 2, "forecast: %d days", d.nday);
    CHECK(!strcmp(d.day[0].date, "2026-12-11") && !strcmp(d.day[0].night.phen, "Snowstorm") && d.day[0].night.tmin == -4 && !strcmp(d.day[1].day.text, "Sunny."), "forecast fields");
    const char *mg = "{\"warningsByDate\":\"{\\\"2026-12-11\\\":{\\\"MAX_LEVEL\\\":\\\"2\\\",\\\"DATA\\\":[]}}\",\"warnings\":[],\"forecast\":{\"tabular\":{\"time\":["
                     "{\"@attributes\":{\"from\":\"2026-12-11T13:00:00\",\"to\":\"2026-12-11T14:00:00\"},\"phenomen\":{\"@attributes\":{\"className\":\"overcast\",\"et\":\"Pilves\",\"en\":\"Cloudy\"}},"
                     "\"precipitation\":{\"@attributes\":{\"value\":\"0.3\"}},\"windDirection\":{\"@attributes\":{\"deg\":\"113.3\"}},\"windSpeed\":{\"@attributes\":{\"mps\":\"4.2\"}},"
                     "\"windGust\":{\"@attributes\":{\"mps\":\"8.1\"}},\"temperature\":{\"@attributes\":{\"value\":\"-1\"}},\"pressure\":{\"@attributes\":{\"value\":\"993.8\"}}},"
                     "{\"@attributes\":{\"from\":\"2026-12-11T14:00:00\"},\"phenomen\":{\"@attributes\":{\"className\":\"light_snowfall\",\"en\":\"\"}},\"temperature\":{\"@attributes\":{\"value\":\"-2\"}}}"
                     "]}}}";
    CHECK(wx_parse_meteogram(mg, &d) && d.nhour == 2, "meteogram: %d hours", d.nhour);
    CHECK(!strcmp(d.hour[0].phen, "Cloudy") && !strcmp(d.hour[1].phen, "Light snowfall") && d.hour[0].temp == -1 && fabs(d.hour[0].gust - 8.1) < 1e-9 && isnan(d.hour[1].wind),
          "meteogram fields: %s / %s", d.hour[0].phen, d.hour[1].phen);
    CHECK(d.hour[1].t - d.hour[0].t == 3600, "hour steps");
    CHECK(wx_level(&d, "2026-12-11") == 2 && wx_level(&d, "2026-12-12") == 0, "warning level %d", wx_level(&d, "2026-12-11"));
    CHECK(!wx_parse_meteogram("{\"error\":{\"message\":\"Query failed!!\"}}", &d), "a failed query");
    const char *wr = "<warnings><warning><timestamp>100</timestamp><area_est>Peipsi j\xc3\xa4rv</area_est><area_eng>Lake Peipus</area_eng><content_eng>Wind 13 m/s.</content_eng></warning>"
                     "<warning><timestamp>200</timestamp><area_eng>Harju county</area_eng><content_eng>Snowstorm.</content_eng></warning></warnings>";
    CHECK(wx_parse_warnings(wr, &d) && d.nwarn == 2 && !d.warn[0].sea && d.warn[1].sea && !strcmp(d.warn[0].area, "Harju county"), "warnings");
    CHECK(wx_parse_warnings("<warnings></warnings>", &d) && d.nwarn == 0, "no warnings");
    int s;
    CHECK(wx_icon_of("Light snow shower", &s) == WXI_SNOWSHOWER && s == 1, "snow shower");
    CHECK(wx_icon_of("Moderate snowfall", &s) == WXI_SNOW && s == 2, "snowfall");
    CHECK(wx_icon_of("Snowstorm", &s) == WXI_BLIZZARD && s == 3, "snowstorm");
    CHECK(wx_icon_of("Cloudy with clear spells", NULL) == WXI_PARTLY && wx_icon_of("Overcast", NULL) == WXI_CLOUDY && wx_icon_of("Clear", NULL) == WXI_CLEAR, "clouds");
    CHECK(wx_icon_of("Thunderstorm", NULL) == WXI_THUNDER && wx_icon_of("Heavy shower", &s) == WXI_SHOWER && s == 3 && wx_icon_of("Mist", NULL) == WXI_FOG, "others");
    CHECK(wx_icon_of("Light sleet", NULL) == WXI_SLEET && wx_icon_of("Glaze", NULL) == WXI_GLAZE && wx_icon_of("", NULL) == WXI_NONE, "sleet, glaze");
    CHECK(!strcmp(wx_compass(113.3), "SE") && !strcmp(wx_compass(350), "N") && !strcmp(wx_compass(270), "W"), "compass");
    CHECK(fabs(wx_feels(-10, 5) - (-17.4)) < 0.6 && wx_feels(15, 10) == 15, "wind chill %.1f", wx_feels(-10, 5));
    char tt[16];
    wx_temp_text(-0.4, tt, sizeof(tt));
    CHECK(!strcmp(tt, "0\xc2\xb0"), "0 degrees: %s", tt);
    wx_temp_text(12.6, tt, sizeof(tt));
    CHECK(!strcmp(tt, "+13\xc2\xb0"), "+13: %s", tt);
    CHECK(fabs(wx_distance(59.437, 24.745, 58.378, 26.729) - 160) < 10, "Tallinn - Tartu %.1f", wx_distance(59.437, 24.745, 58.378, 26.729));
    printf("weather selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
#undef CHECK
}
