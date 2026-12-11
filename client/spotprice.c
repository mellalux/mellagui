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

bool sp_cheapest(const struct sp_data *d, time_t from, time_t to, int minutes, bool block, bool *chosen)
{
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
    if (block) {
        int best = first;
        double sum = 0.0, min = 0.0;
        for (int i = first; i < first + k; i++)
            sum += d->eur_mwh[i];
        min = sum;
        for (int s = first + 1; s + k - 1 <= last; s++) {
            sum += d->eur_mwh[s + k - 1] - d->eur_mwh[s - 1];
            if (sum < min - 1e-6) {
                min = sum;
                best = s;
            }
        }
        for (int i = best; i < best + k; i++)
            chosen[i] = true;
        return true;
    }
    for (int n = 0; n < k; n++) {                                       /* k times the cheapest not yet chosen (k is at most a few hundred) */
        int pick = -1;
        for (int i = first; i <= last; i++)
            if (!chosen[i] && (pick < 0 || d->eur_mwh[i] < d->eur_mwh[pick]))
                pick = i;
        chosen[pick] = true;
    }
    return true;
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
    snprintf(s->area, sizeof(s->area), "ee");
    s->vat = 24.0;
    char conf[1024], line[256];
    base_dir(conf, sizeof(conf), "XDG_CONFIG_HOME", ".config", "/price.conf");
    FILE *f = fopen(conf, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char k[32], v[64];
            if (line[0] == '#' || sscanf(line, " %31[a-z] = %63s", k, v) != 2)
                continue;
            if (!strcmp(k, "area") && (!strcmp(v, "ee") || !strcmp(v, "fi") || !strcmp(v, "lv") || !strcmp(v, "lt")))
                memcpy(s->area, v, 3);                                  /* (two letters and the end) */
            else if (!strcmp(k, "vat")) {
                double x = atof(v);
                s->vat = x < 0.0 ? 0.0 : x > 100.0 ? 100.0 : x;
            }
        }
        fclose(f);
    }
    base_dir(s->cache, sizeof(s->cache), "XDG_CACHE_HOME", ".cache", "/price/nps.json");
    load_cache(s);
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
    bool changed = load_cache(s);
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

/* ---------------------------------------------------------------- selftest ---------------------------------------------------------------- */

int sp_selftest(void)
{
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "spotprice selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)
    static struct sp_data d;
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
    CHECK(sp_parse(json, "ee", &d) == 12 && d.step == 900 && d.t[0] == t0 && d.t[11] == t0 + 11 * 900 && d.eur_mwh[9] == -3.0f);
    CHECK(sp_parse(json, "fi", &d) == 1 && d.step == 3600);
    CHECK(sp_parse(json, "lv", &d) == 0 && sp_parse("{\"success\":false,\"data\":{}}", "ee", &d) == 0 && sp_parse("nonsense", "ee", &d) == 0);
    sp_parse(json, "ee", &d);
    CHECK(sp_at(&d, t0) == 0 && sp_at(&d, t0 + 899) == 0 && sp_at(&d, t0 + 900) == 1 && sp_at(&d, t0 + 12 * 900) == -1 && sp_at(&d, t0 - 1) == -1);
    /* the cheapest 45 minutes of the whole: units 9 (-3), 6 (5), 3 (10) */
    CHECK(sp_cheapest(&d, t0, t0 + 12 * 900, 45, false, ch) && ch[9] && ch[6] && ch[3] && !ch[4] && !ch[0]);
    int nch = 0;
    for (int i = 0; i < d.n; i++)
        nch += ch[i];
    CHECK(nch == 3);
    /* in one run of 30 minutes: 3+4 (10+20 = 30) against 9+10 (-3+30 = 27): 9 and 10 */
    CHECK(sp_cheapest(&d, t0, t0 + 12 * 900, 30, true, ch) && ch[9] && ch[10] && !ch[3]);
    /* a window of units 2..5 only, 20 minutes = two units: 3 and 4 */
    CHECK(sp_cheapest(&d, t0 + 2 * 900, t0 + 6 * 900, 20, false, ch) && ch[3] && ch[4] && !ch[6] && !ch[9]);
    /* more than is known: not yet; longer than the window: all of it */
    CHECK(!sp_cheapest(&d, t0, t0 + 13 * 900, 30, false, ch) && !ch[9]);
    CHECK(!sp_cheapest(&d, t0 - 900, t0 + 900, 30, false, ch));
    CHECK(sp_cheapest(&d, t0, t0 + 2 * 900, 300, false, ch) && ch[0] && ch[1] && !ch[2]);
    /* hourly prices with a hole */
    CHECK(sp_parse("{\"success\":true,\"data\":{\"ee\":[{\"timestamp\":1796940000,\"price\":1},{\"timestamp\":1796943600,\"price\":2},"
                   "{\"timestamp\":1796950800,\"price\":3}]}}", "ee", &d) == 3 && d.step == 3600);
    CHECK(!sp_cheapest(&d, 1796940000, 1796954400, 60, false, ch));
    CHECK(sp_cheapest(&d, 1796940000, 1796947200, 60, false, ch) && ch[0] && !ch[1]);
    struct spot s;
    memset(&s, 0, sizeof(s));
    s.vat = 24.0;
    CHECK(fabs(sp_cents(&s, 100.0) - 12.4) < 1e-9);
#undef CHECK
    return bad;
}
