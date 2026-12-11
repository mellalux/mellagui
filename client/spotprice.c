#include "spotprice.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "json.h"

#define SP_UA "MellaGUI-price/1.0"

static void base_dir(char *out, size_t n, const char *xdg_var, const char *home_sub, const char *tail)
{
    const char *x = getenv(xdg_var), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui%s", x, tail);
    else
        snprintf(out, n, "%s/%s/mellagui%s", h && *h ? h : "/tmp", home_sub, tail);
}

static void make_dirs_for(const char *file)
{
    char p[1024];
    snprintf(p, sizeof(p), "%s", file);
    for (char *c = p + 1; *c; c++)
        if (*c == '/') {
            *c = 0;
            mkdir(p, 0700);
            *c = '/';
        }
}

static char *read_all(const char *path, size_t max)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *buf = malloc(max + 1);
    size_t n = buf ? fread(buf, 1, max, f) : 0;
    fclose(f);
    if (!buf)
        return NULL;
    buf[n] = 0;
    return buf;
}

/* ---------------------------------------------------------------- reading ---------------------------------------------------------------- */

static int cmp_unit(const void *x, const void *y)
{
    const time_t *a = x, *b = y;
    return *a < *b ? -1 : *a > *b;
}

int sp_parse(const char *text, const char *area, struct sp_data *d)
{
    memset(d, 0, sizeof(*d));
    struct json *j = json_parse(text);
    if (!j)
        return 0;
    const struct json *arr = json_get(json_get(j, "data"), area);
    struct { time_t t; float p; } u[SP_MAX];
    int n = 0;
    if (json_bool(j, "success", false) && arr && arr->type == JSON_ARR)
        for (const struct json *e = arr->child; e && n < SP_MAX; e = e->next) {
            double t = json_num(e, "timestamp", NAN), p = json_num(e, "price", NAN);
            if (isnan(t) || isnan(p) || t < 946684800.0 || fabs(p) > 100000.0)
                continue;
            u[n].t = (time_t)t;
            u[n].p = (float)p;
            n++;
        }
    json_free(j);
    qsort(u, (size_t)n, sizeof(u[0]), cmp_unit);                       /* (time_t first in the struct) */
    int step = 0;
    for (int i = 0; i < n; i++) {
        if (d->n && u[i].t == d->t[d->n - 1])
            continue;                                                   /* the same unit twice */
        if (d->n) {
            int gap = (int)(u[i].t - d->t[d->n - 1]);
            if (gap > 0 && (!step || gap < step))
                step = gap;
        }
        d->t[d->n] = u[i].t;
        d->eur_mwh[d->n] = u[i].p;
        d->n++;
    }
    d->step = step == 900 || step == 3600 ? step : d->n == 1 ? 3600 : step > 0 && step <= 3600 ? step : 0;
    if (!d->step)
        d->n = 0;
    return d->n;
}

int sp_at(const struct sp_data *d, time_t t)
{
    int lo = 0, hi = d->n - 1, found = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (d->t[mid] <= t) {
            found = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return found >= 0 && t < d->t[found] + d->step ? found : -1;
}

double sp_cents(const struct spot *s, double eur_mwh)
{
    return eur_mwh / 10.0 * (1.0 + s->vat / 100.0);
}

time_t sp_day_start(time_t t, int days_on)
{
    struct tm tm;
    localtime_r(&t, &tm);
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_mday += days_on;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

bool sp_cheapest(const struct spot *sp, time_t from, time_t to, int minutes, bool block, bool *chosen)
{
    const struct sp_data *d = &sp->d;
    for (int i = 0; i < d->n; i++)
        chosen[i] = false;
    if (!d->n || to <= from || minutes <= 0)
        return false;
    int first = -1, last = -1;
    for (int i = 0; i < d->n; i++)
        if (d->t[i] + d->step > from && d->t[i] < to) {
            if (first < 0)
                first = i;
            last = i;
        }
    if (first < 0 || d->t[first] > from || d->t[last] + d->step < to)
        return false;                                                   /* not all of it is known yet */
    for (int i = first; i < last; i++)
        if (d->t[i + 1] - d->t[i] != d->step)
            return false;                                               /* a hole */
    int count = last - first + 1, k = (minutes * 60 + d->step - 1) / d->step;
    if (k > count)
        k = count;
    static double cost[SP_MAX];
    for (int i = first; i <= last; i++)
        cost[i] = sp_cost(sp, i);
    if (block) {
        int best = first;
        double sum = 0.0, min = 0.0;
        for (int i = first; i < first + k; i++)
            sum += cost[i];
        min = sum;
        for (int st = first + 1; st + k - 1 <= last; st++) {
            sum += cost[st + k - 1] - cost[st - 1];
            if (sum < min - 1e-6) {
                min = sum;
                best = st;
            }
        }
        for (int i = best; i < best + k; i++)
            chosen[i] = true;
        return true;
    }
    for (int n = 0; n < k; n++) {                                       /* k times the cheapest not yet chosen (k is at most a few hundred) */
        int pick = -1;
        for (int i = first; i <= last; i++)
            if (!chosen[i] && (pick < 0 || cost[i] < cost[pick] - 1e-9))
                pick = i;
        chosen[pick] = true;
    }
    return true;
}

/* ---------------------------------------------------------------- the network and the fees ---------------------------------------------------------------- */

/* Elektrilevi's packages from 1 June 2026, cents a kWh without VAT: flat, day, night, peak, rest day peak (-1 = the package has none). */
static const double NET_FEES[SP_NET_COUNT][SP_PERIODS] = {
    [SP_NET_NONE] = { 0.0, -1, -1, -1, -1 },
    [SP_NET_1] = { 7.72, -1, -1, -1, -1 },
    [SP_NET_2] = { -1, 6.07, 3.51, -1, -1 },
    [SP_NET_4] = { -1, 3.69, 2.10, -1, -1 },
    [SP_NET_5] = { -1, 5.29, 3.03, 8.18, 4.74 },
};
static const char *const NET_WORD[SP_NET_COUNT] = { "none", "vork1", "vork2", "vork4", "vork5" };
static const char *const NET_NAME[SP_NET_COUNT] = { "No network fee", "V\xc3\xb5rk 1", "V\xc3\xb5rk 2", "V\xc3\xb5rk 4", "V\xc3\xb5rk 5" };
static const char *const FEE_KEY[SP_PERIODS] = { "net-flat", "net-day", "net-night", "net-peak", "net-rest-peak" };

const char *sp_net_name(int net)
{
    return net >= 0 && net < SP_NET_COUNT ? NET_NAME[net] : "?";
}

const char *sp_net_word(int net)
{
    return net >= 0 && net < SP_NET_COUNT ? NET_WORD[net] : "none";
}

/* Easter Sunday of a year (the Gregorian computus): month 3 or 4, day. */
static void easter(int y, int *mon, int *day)
{
    int a = y % 19, b = y / 100, c = y % 100, d = b / 4, e = b % 4, f = (b + 8) / 25, g = (b - f + 1) / 3, h = (19 * a + b - d - g + 15) % 30;
    int i = c / 4, k = c % 4, l = (32 + 2 * e + 2 * i - h - k) % 7, m = (a + 11 * h + 22 * l) / 451;
    *mon = (h + l - 7 * m + 114) / 31;
    *day = (h + l - 7 * m + 114) % 31 + 1;
}

bool sp_holiday(time_t t)
{
    struct tm tm;
    localtime_r(&t, &tm);
    int m = tm.tm_mon + 1, d = tm.tm_mday;
    static const int fixed[][2] = { { 1, 1 }, { 2, 24 }, { 5, 1 }, { 6, 23 }, { 6, 24 }, { 8, 20 }, { 12, 24 }, { 12, 25 }, { 12, 26 } };
    for (size_t i = 0; i < sizeof(fixed) / sizeof(fixed[0]); i++)
        if (fixed[i][0] == m && fixed[i][1] == d)
            return true;
    int em, ed;
    easter(tm.tm_year + 1900, &em, &ed);
    struct tm e = { .tm_year = tm.tm_year, .tm_mon = em - 1, .tm_mday = ed, .tm_hour = 12, .tm_isdst = -1 };
    time_t es = mktime(&e);
    struct tm x = tm;
    x.tm_hour = 12;
    x.tm_min = x.tm_sec = 0;
    x.tm_isdst = -1;
    long days = lround(difftime(mktime(&x), es) / 86400.0);
    return days == -2 || days == 0 || days == 49;                       /* Good Friday, Easter, Whitsunday */
}

enum sp_period sp_period_at(const struct spot *s, time_t t)
{
    if (s->fee[SP_DAY] < 0.0)
        return SP_FLAT;
    struct tm tm;
    localtime_r(&t, &tm);
    bool workday = tm.tm_wday >= 1 && tm.tm_wday <= 5 && !sp_holiday(t), winter = tm.tm_mon >= 10 || tm.tm_mon <= 2;
    int h = tm.tm_hour;
    if (winter && s->fee[SP_PEAK] >= 0.0 && workday && ((h >= 9 && h < 12) || (h >= 16 && h < 20)))
        return SP_PEAK;
    if (winter && s->fee[SP_REST_PEAK] >= 0.0 && !workday && h >= 16 && h < 20)
        return SP_REST_PEAK;
    return workday && h >= 7 && h < 22 ? SP_DAY : SP_NIGHT;
}

double sp_net_fee(const struct spot *s, time_t t)
{
    double f = s->fee[sp_period_at(s, t)];
    return f > 0.0 ? f : 0.0;
}

double sp_cost(const struct spot *s, int i)
{
    return s->d.eur_mwh[i] / 10.0 + s->margin + sp_net_fee(s, s->d.t[i]) + s->renewable + s->supply + s->excise;
}

double sp_shown(const struct spot *s, int i)
{
    return s->exchange_only ? sp_cents(s, s->d.eur_mwh[i]) : sp_cost(s, i) * (1.0 + s->vat / 100.0);
}

double sp_fixed_shown(const struct spot *s, int i)
{
    return s->exchange_only ? 0.0 : (s->margin + sp_net_fee(s, s->d.t[i]) + s->renewable + s->supply + s->excise) * (1.0 + s->vat / 100.0);
}

static void set_net(struct spot *s, int net)
{
    s->net = net >= 0 && net < SP_NET_COUNT ? net : SP_NET_2;
    for (int p = 0; p < SP_PERIODS; p++)
        if (!(s->fee_set & (1u << p)))
            s->fee[p] = NET_FEES[s->net][p];
}

static void read_conf(struct spot *s)
{
    char old_area[4];
    memcpy(old_area, s->area, sizeof(old_area));
    snprintf(s->area, sizeof(s->area), "ee");
    s->vat = 24.0;
    s->exchange_only = false;
    s->margin = 0.0;
    s->renewable = 0.84;
    s->supply = 0.758;
    s->excise = 0.21;
    s->fee_set = 0;
    int net = SP_NET_2;
    double fee[SP_PERIODS];
    char line[256];
    FILE *f = fopen(s->conf, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char k[32], v[64];
            if (line[0] == '#' || sscanf(line, " %31[a-z-] = %63s", k, v) != 2)
                continue;
            double x = atof(v);
            if (!strcmp(k, "area") && (!strcmp(v, "ee") || !strcmp(v, "fi") || !strcmp(v, "lv") || !strcmp(v, "lt")))
                memcpy(s->area, v, 3);                                  /* (two letters and the end) */
            else if (!strcmp(k, "vat"))
                s->vat = x < 0.0 ? 0.0 : x > 100.0 ? 100.0 : x;
            else if (!strcmp(k, "show"))
                s->exchange_only = !strcmp(v, "exchange");
            else if (!strcmp(k, "network"))
                for (int n = 0; n < SP_NET_COUNT; n++)
                    if (!strcmp(v, NET_WORD[n]))
                        net = n;
            if (x < -100.0 || x > 100.0)
                continue;
            if (!strcmp(k, "margin"))
                s->margin = x;
            else if (!strcmp(k, "renewable"))
                s->renewable = x;
            else if (!strcmp(k, "supply"))
                s->supply = x;
            else if (!strcmp(k, "excise"))
                s->excise = x;
            for (int p = 0; p < SP_PERIODS; p++)
                if (!strcmp(k, FEE_KEY[p])) {
                    fee[p] = x;
                    s->fee_set |= 1u << p;
                }
        }
        fclose(f);
    }
    set_net(s, net);
    for (int p = 0; p < SP_PERIODS; p++)
        if (s->fee_set & (1u << p))
            s->fee[p] = fee[p];
    if (old_area[0] && strcmp(old_area, s->area))
        s->cache_mtime = 0;                                             /* another area: the cache is read again for it */
}

bool sp_save(struct spot *s)
{
    char tmp[1100];
    make_dirs_for(s->conf);
    snprintf(tmp, sizeof(tmp), "%s.new", s->conf);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# The electricity price of the desktop card and of the smart home's cheapest hours (client/spotprice.h).\n"
               "# Cents a kWh without VAT; the network fees are Elektrilevi's of 1 June 2026 unless net-day = ... and the like replace them.\n");
    fprintf(f, "area = %s\nvat = %g\nshow = %s\nnetwork = %s\nmargin = %g\nrenewable = %g\nsupply = %g\nexcise = %g\n", s->area, s->vat,
            s->exchange_only ? "exchange" : "all", NET_WORD[s->net], s->margin, s->renewable, s->supply, s->excise);
    for (int p = 0; p < SP_PERIODS; p++)
        if (s->fee_set & (1u << p))
            fprintf(f, "%s = %g\n", FEE_KEY[p], s->fee[p]);
    bool ok = fclose(f) == 0 && rename(tmp, s->conf) == 0;
    if (!ok)
        unlink(tmp);
    struct stat st;
    if (ok && stat(s->conf, &st) == 0) {
        s->conf_mtime = st.st_mtime;
        s->conf_size = st.st_size;
    }
    return ok;
}

/* A new network package from the settings: the file's own fees go (they were for the old one). */
void sp_set_network(struct spot *s, int net)
{
    s->fee_set = 0;
    set_net(s, net);
}

/* ---------------------------------------------------------------- keeping it fresh ---------------------------------------------------------------- */

static bool load_cache(struct spot *s)
{
    struct stat st;
    if (stat(s->cache, &st) < 0 || (st.st_mtime == s->cache_mtime && st.st_size == s->cache_size))
        return false;
    s->cache_mtime = st.st_mtime;
    s->cache_size = st.st_size;
    char *text = read_all(s->cache, 2u << 20);
    if (!text)
        return false;
    static struct sp_data d;
    bool ok = sp_parse(text, s->area, &d) > 0;
    free(text);
    if (ok)
        s->d = d;
    return ok;
}

void sp_init(struct spot *s)
{
    memset(s, 0, sizeof(*s));
    base_dir(s->conf, sizeof(s->conf), "XDG_CONFIG_HOME", ".config", "/price.conf");
    struct stat st;
    if (stat(s->conf, &st) == 0) {
        s->conf_mtime = st.st_mtime;
        s->conf_size = st.st_size;
    }
    read_conf(s);
    base_dir(s->cache, sizeof(s->cache), "XDG_CACHE_HOME", ".cache", "/price/nps.json");
    load_cache(s);
}

/* The settings again when the file changed (another program saved them, or a hand). */
static bool conf_changed(struct spot *s)
{
    struct stat st;
    time_t mt = 0;
    off_t sz = -1;
    if (stat(s->conf, &st) == 0) {
        mt = st.st_mtime;
        sz = st.st_size;
    }
    if (mt == s->conf_mtime && sz == s->conf_size)
        return false;
    s->conf_mtime = mt;
    s->conf_size = sz;
    read_conf(s);
    return true;
}

bool sp_busy(const struct spot *s)
{
    return s->pid > 0;
}

void sp_free(struct spot *s)
{
    if (s->pid > 0) {
        kill(-s->pid, SIGKILL);
        kill(s->pid, SIGKILL);
        waitpid(s->pid, NULL, 0);
        char tmp[1100];
        snprintf(tmp, sizeof(tmp), "%s.%d.part", s->cache, (int)getpid());
        unlink(tmp);
    }
    s->pid = 0;
}

static void iso_utc(time_t t, const char *frac, char *out, size_t n)
{
    struct tm tm;
    gmtime_r(&t, &tm);
    char b[32];
    strftime(b, sizeof(b), "%Y-%m-%dT%H:%M:%S", &tm);
    snprintf(out, n, "%s%sZ", b, frac);
}

static void fetch_start(struct spot *s, time_t now)
{
    char url[512], a[40], b[40], tmp[1100];
    const char *base = getenv("MELLAGUI_PRICE_URL");
    iso_utc(sp_day_start(now, -1), ".000", a, sizeof(a));
    iso_utc(sp_day_start(now, 2) - 1, ".999", b, sizeof(b));
    snprintf(url, sizeof(url), "%s/api/nps/price?start=%s&end=%s", base && *base ? base : "https://dashboard.elering.ee", a, b);
    make_dirs_for(s->cache);
    snprintf(tmp, sizeof(tmp), "%s.%d.part", s->cache, (int)getpid());
    s->tried = now;
    pid_t parent = getpid(), pid = fork();
    if (pid < 0)
        return;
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
        const char *curl = getenv("MELLAGUI_PRICE_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-s", "-f", "-L", "--compressed", "--max-time", "30", "-A", SP_UA, "-o", tmp, "--", url, (char *)NULL);
        _exit(127);
    }
    s->pid = pid;
}

/* The curl's end: its file becomes the cache when it holds prices. */
static bool fetch_poll(struct spot *s)
{
    int status = 0;
    pid_t r = waitpid(s->pid, &status, WNOHANG);
    if (r == 0)
        return false;
    s->pid = 0;
    char tmp[1100];
    snprintf(tmp, sizeof(tmp), "%s.%d.part", s->cache, (int)getpid());
    bool exited_ok = (r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) || (r < 0 && errno == ECHILD);
    char *text = exited_ok ? read_all(tmp, 2u << 20) : NULL;
    static struct sp_data d;
    bool ok = text && sp_parse(text, s->area, &d) > 0 && rename(tmp, s->cache) == 0;
    free(text);
    if (!ok)
        unlink(tmp);
    s->failed = !ok;
    if (ok)
        load_cache(s);
    return true;                                                        /* (the fetch is over: "Fetching" or the prices change what is shown) */
}

bool sp_tick(struct spot *s, time_t now)
{
    bool changed = conf_changed(s);
    changed |= load_cache(s);
    if (s->pid > 0)
        return fetch_poll(s) || changed;
    time_t have = s->d.n ? s->d.t[s->d.n - 1] + s->d.step : 0;
    struct tm tm;
    localtime_r(&now, &tm);
    long since = (long)(now - s->tried);
    bool want = false;
    if (have < sp_day_start(now, 1))                                    /* today's are not all there */
        want = !s->tried || since >= (s->failed ? 300 : 600);
    else if (tm.tm_hour >= 13 && have < sp_day_start(now, 2))           /* tomorrow's come out about 14:00 */
        want = !s->tried || since >= (s->failed ? 600 : 1200);
    if (want && s->tried && since < 0)
        want = true;                                                    /* (the clock went back) */
    if (want)
        fetch_start(s, now);
    return changed;
}

void sp_names_path(char *out, size_t n)
{
    const char *x = getenv("XDG_CACHE_HOME"), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui/smart-names", x);
    else
        snprintf(out, n, "%s/.cache/mellagui/smart-names", h && *h ? h : "/tmp");
}

void sp_plan_path(char *out, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/mellagui-price-plan", rt && *rt ? rt : "/tmp");
}

/* ---------------------------------------------------------------- selftest ---------------------------------------------------------------- */

int sp_selftest(void)
{
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "spotprice selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)
    static struct spot sp;
    memset(&sp, 0, sizeof(sp));
    sp.net = SP_NET_NONE;
    sp.fee[SP_DAY] = sp.fee[SP_NIGHT] = sp.fee[SP_PEAK] = sp.fee[SP_REST_PEAK] = -1;
    static bool ch[SP_MAX];
    /* 12 units of 15 minutes from t0, in a scrambled order, with one twice and the other areas beside them */
    const long t0 = 1796940000;
    static const float p[12] = { 50, 40, 90, 10, 20, 70, 5, 80, 60, -3, 30, 100 };
    char json[4096];
    int o = snprintf(json, sizeof(json), "{\"success\":true,\"data\":{\"fi\":[{\"timestamp\":%ld,\"price\":1}],\"ee\":[", t0);
    static const int order[13] = { 3, 0, 1, 2, 11, 4, 5, 6, 7, 8, 9, 10, 3 };
    for (int k = 0; k < 13; k++)
        o += snprintf(json + o, sizeof(json) - (size_t)o, "%s{\"timestamp\":%ld,\"price\":%.2f}", k ? "," : "", t0 + order[k] * 900L, (double)p[order[k]]);
    snprintf(json + o, sizeof(json) - (size_t)o, "]}}");
    CHECK(sp_parse(json, "ee", &sp.d) == 12 && sp.d.step == 900 && sp.d.t[0] == t0 && sp.d.t[11] == t0 + 11 * 900 && sp.d.eur_mwh[9] == -3.0f);
    CHECK(sp_parse(json, "fi", &sp.d) == 1 && sp.d.step == 3600);
    CHECK(sp_parse(json, "lv", &sp.d) == 0 && sp_parse("{\"success\":false,\"data\":{}}", "ee", &sp.d) == 0 && sp_parse("nonsense", "ee", &sp.d) == 0);
    sp_parse(json, "ee", &sp.d);
    CHECK(sp_at(&sp.d, t0) == 0 && sp_at(&sp.d, t0 + 899) == 0 && sp_at(&sp.d, t0 + 900) == 1 && sp_at(&sp.d, t0 + 12 * 900) == -1 && sp_at(&sp.d, t0 - 1) == -1);
    /* the cheapest 45 minutes of the whole: units 9 (-3), 6 (5), 3 (10) */
    CHECK(sp_cheapest(&sp, t0, t0 + 12 * 900, 45, false, ch) && ch[9] && ch[6] && ch[3] && !ch[4] && !ch[0]);
    int nch = 0;
    for (int i = 0; i < sp.d.n; i++)
        nch += ch[i];
    CHECK(nch == 3);
    /* in one run of 30 minutes: 3+4 (10+20 = 30) against 9+10 (-3+30 = 27): 9 and 10 */
    CHECK(sp_cheapest(&sp, t0, t0 + 12 * 900, 30, true, ch) && ch[9] && ch[10] && !ch[3]);
    /* a window of units 2..5 only, 20 minutes = two units: 3 and 4 */
    CHECK(sp_cheapest(&sp, t0 + 2 * 900, t0 + 6 * 900, 20, false, ch) && ch[3] && ch[4] && !ch[6] && !ch[9]);
    /* more than is known: not yet; longer than the window: all of it */
    CHECK(!sp_cheapest(&sp, t0, t0 + 13 * 900, 30, false, ch) && !ch[9]);
    CHECK(!sp_cheapest(&sp, t0 - 900, t0 + 900, 30, false, ch));
    CHECK(sp_cheapest(&sp, t0, t0 + 2 * 900, 300, false, ch) && ch[0] && ch[1] && !ch[2]);
    /* hourly prices with a hole */
    CHECK(sp_parse("{\"success\":true,\"data\":{\"ee\":[{\"timestamp\":1796940000,\"price\":1},{\"timestamp\":1796943600,\"price\":2},"
                   "{\"timestamp\":1796950800,\"price\":3}]}}", "ee", &sp.d) == 3 && sp.d.step == 3600);
    CHECK(!sp_cheapest(&sp, 1796940000, 1796954400, 60, false, ch));
    CHECK(sp_cheapest(&sp, 1796940000, 1796947200, 60, false, ch) && ch[0] && !ch[1]);
    struct spot s;
    memset(&s, 0, sizeof(s));
    s.vat = 24.0;
    CHECK(fabs(sp_cents(&s, 100.0) - 12.4) < 1e-9);
    /* the public holidays of 2026 (Easter on 5 April) and days that are not */
    static const int hol[][2] = { { 1, 1 }, { 2, 24 }, { 4, 3 }, { 4, 5 }, { 5, 1 }, { 5, 24 }, { 6, 23 }, { 6, 24 }, { 8, 20 }, { 12, 24 }, { 12, 25 }, { 12, 26 } };
    static const int work[][2] = { { 1, 2 }, { 4, 2 }, { 4, 6 }, { 5, 25 }, { 12, 23 }, { 12, 27 } };
    for (size_t k = 0; k < sizeof(hol) / sizeof(hol[0]); k++) {
        struct tm tm = { .tm_year = 126, .tm_mon = hol[k][0] - 1, .tm_mday = hol[k][1], .tm_hour = 10, .tm_isdst = -1 };
        CHECK(sp_holiday(mktime(&tm)));
    }
    for (size_t k = 0; k < sizeof(work) / sizeof(work[0]); k++) {
        struct tm tm = { .tm_year = 126, .tm_mon = work[k][0] - 1, .tm_mday = work[k][1], .tm_hour = 10, .tm_isdst = -1 };
        CHECK(!sp_holiday(mktime(&tm)));
    }
    /* the periods: Võrk 2 and Võrk 5 on Friday 11 December 2026, Saturday 12th, and in June */
    sp_set_network(&s, SP_NET_2);
    struct tm tm = { .tm_year = 126, .tm_mon = 11, .tm_mday = 11, .tm_hour = 10, .tm_isdst = -1 };
    time_t fri10 = mktime(&tm);
    tm = (struct tm){ .tm_year = 126, .tm_mon = 11, .tm_mday = 11, .tm_hour = 6, .tm_min = 59, .tm_isdst = -1 };
    time_t fri0659 = mktime(&tm);
    tm = (struct tm){ .tm_year = 126, .tm_mon = 11, .tm_mday = 11, .tm_hour = 22, .tm_isdst = -1 };
    time_t fri22 = mktime(&tm);
    tm = (struct tm){ .tm_year = 126, .tm_mon = 11, .tm_mday = 12, .tm_hour = 17, .tm_isdst = -1 };
    time_t sat17 = mktime(&tm);
    tm = (struct tm){ .tm_year = 126, .tm_mon = 5, .tm_mday = 10, .tm_hour = 10, .tm_isdst = -1 };
    time_t jun10 = mktime(&tm);
    CHECK(sp_period_at(&s, fri10) == SP_DAY && sp_period_at(&s, fri0659) == SP_NIGHT && sp_period_at(&s, fri22) == SP_NIGHT && sp_period_at(&s, sat17) == SP_NIGHT);
    CHECK(fabs(sp_net_fee(&s, fri10) - 6.07) < 1e-9 && fabs(sp_net_fee(&s, sat17) - 3.51) < 1e-9);
    sp_set_network(&s, SP_NET_5);
    CHECK(sp_period_at(&s, fri10) == SP_PEAK && sp_period_at(&s, sat17) == SP_REST_PEAK && sp_period_at(&s, jun10) == SP_DAY && sp_period_at(&s, fri22) == SP_NIGHT);
    sp_set_network(&s, SP_NET_1);
    CHECK(sp_period_at(&s, fri10) == SP_FLAT && fabs(sp_net_fee(&s, sat17) - 7.72) < 1e-9);
    /* the cost: a cheap exchange hour by day can lose to a dearer one at night (Võrk 2: 6.07 against 3.51) */
    sp_set_network(&s, SP_NET_2);
    s.renewable = 0.84;
    s.supply = 0.758;
    s.excise = 0.21;
    s.d.n = 2;
    s.d.step = 3600;
    s.d.t[0] = fri10 - 3 * 3600;                                        /* 07:00, day: 10 + 6.07 */
    s.d.t[1] = fri10 - 3 * 3600 + 3600;
    s.d.eur_mwh[0] = 100.0f;
    s.d.eur_mwh[1] = 100.0f;
    CHECK(fabs(sp_cost(&s, 0) - (10.0 + 6.07 + 1.808)) < 1e-6 && fabs(sp_shown(&s, 0) - (10.0 + 6.07 + 1.808) * 1.24) < 1e-6);
    CHECK(fabs(sp_fixed_shown(&s, 0) - (6.07 + 1.808) * 1.24) < 1e-6);
    s.d.t[1] = fri0659 + 60;                                            /* 07:00, day: 10 + 6.07 = 16.07 ... */
    s.d.t[0] = s.d.t[1] - 3600;                                         /* ... against 06:00, night: 12 + 3.51 = 15.51 */
    s.d.eur_mwh[0] = 120.0f;
    s.d.eur_mwh[1] = 100.0f;
    bool two[2];
    CHECK(sp_cheapest(&s, s.d.t[0], s.d.t[1] + 3600, 60, false, two) && two[0] && !two[1]);
    s.exchange_only = true;
    CHECK(fabs(sp_shown(&s, 1) - 12.4) < 1e-6 && sp_fixed_shown(&s, 1) == 0.0);
#undef CHECK
    return bad;
}
