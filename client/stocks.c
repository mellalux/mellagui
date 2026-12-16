#include "stocks.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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

#define ST_UA "Mozilla/5.0 (X11; Linux x86_64) MellaGUI-stocks/1.0"

static const char *const RANGE_NAME[ST_RANGES] = { "1D", "5D", "1M", "6M", "1Y", "5Y" };
static const char *const RANGE_Q[ST_RANGES] = { "range=1d&interval=5m", "range=5d&interval=15m", "range=1mo&interval=60m", "range=6mo&interval=1d",
                                                "range=1y&interval=1d", "range=5y&interval=1wk" };
static const int RANGE_FRESH[ST_RANGES] = { 300, 600, 1800, 6 * 3600, 6 * 3600, 6 * 3600 };

const char *st_range_name(int range)
{
    return range >= 0 && range < ST_RANGES ? RANGE_NAME[range] : "?";
}

static const char *base_url(void)
{
    const char *u = getenv("MELLAGUI_STOCKS_URL");
    return u && *u ? u : "https://query1.finance.yahoo.com";
}

static void dir_of(char *out, size_t n, const char *xdg, const char *home_sub, const char *tail)
{
    const char *x = getenv(xdg), *h = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%s/mellagui%s", x, tail);
    else
        snprintf(out, n, "%s/%s/mellagui%s", h && *h ? h : "/tmp", home_sub, tail);
}

static void make_dirs(const char *path)                         /* every folder of `path` (a folder itself) */
{
    char p[600];
    snprintf(p, sizeof(p), "%s/", path);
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

/* A symbol as Yahoo writes them: letters, digits and . - = ^ (no spaces, no slashes: it goes into a URL and a file name). */
static bool good_symbol(const char *s)
{
    size_t n = strlen(s);
    if (!n || n >= 24)
        return false;
    for (const char *c = s; *c; c++)
        if (!isalnum((unsigned char)*c) && !strchr(".-=^", *c))
            return false;
    return true;
}

static void upper(char *s)
{
    for (; *s; s++)
        *s = (char)toupper((unsigned char)*s);
}

/* ---------------------------------------------------------------- parsers ---------------------------------------------------------------- */

/* Numbers of a JSON array into floats, the nulls left out together with their times. */
static int points(const struct json *ts, const struct json *cs, time_t *t, float *c, int max)
{
    int n = 0;
    const struct json *a = ts ? ts->child : NULL, *b = cs ? cs->child : NULL;
    for (; a && b && n < max; a = a->next, b = b->next) {
        if (a->type != JSON_NUM || b->type != JSON_NUM || !isfinite(b->num))
            continue;
        t[n] = (time_t)a->num;
        c[n] = (float)b->num;
        n++;
    }
    return n;
}

int st_parse_spark(const char *text, struct st_quote *q, int max)
{
    struct json *j = json_parse(text);
    if (!j || j->type != JSON_OBJ) {
        json_free(j);
        return 0;
    }
    int n = 0;
    for (const struct json *e = j->child; e && n < max; e = e->next) {
        if (e->type != JSON_OBJ || !e->key || !good_symbol(e->key))
            continue;
        struct st_quote *o = &q[n];
        memset(o, 0, sizeof(*o));
        snprintf(o->sym, sizeof(o->sym), "%s", e->key);
        o->n = points(json_get(e, "timestamp"), json_get(e, "close"), o->t, o->c, ST_SPARK);
        o->prev = json_num(e, "previousClose", NAN);
        if (!isfinite(o->prev))
            o->prev = json_num(e, "chartPreviousClose", NAN);
        o->price = o->n ? o->c[o->n - 1] : NAN;
        double full = json_num(e, "fulldayPrice", NAN);
        if (isfinite(full))
            o->price = full;
        o->time = o->n ? o->t[o->n - 1] : 0;
        if (!isfinite(o->price) && !isfinite(o->prev))
            continue;
        n++;
    }
    json_free(j);
    return n;
}

bool st_parse_chart(const char *text, struct st_chart *c, struct st_meta *m)
{
    struct json *j = json_parse(text);
    const struct json *res = json_get(json_get(j, "chart"), "result"), *r = res && res->type == JSON_ARR ? res->child : NULL;
    const struct json *meta = json_get(r, "meta");
    if (!meta) {
        json_free(j);
        return false;
    }
    if (m) {
        memset(m, 0, sizeof(*m));
        snprintf(m->sym, sizeof(m->sym), "%s", json_str(meta, "symbol", ""));
        const char *name = json_str(meta, "longName", NULL);
        if (!name || !*name)
            name = json_str(meta, "shortName", "");
        snprintf(m->name, sizeof(m->name), "%s", name);
        for (size_t k = strlen(m->name); k > 0 && m->name[k - 1] == ' '; k--)
            m->name[k - 1] = 0;                                         /* (Yahoo pads some short names) */
        snprintf(m->currency, sizeof(m->currency), "%s", json_str(meta, "currency", ""));
        snprintf(m->exchange, sizeof(m->exchange), "%s", json_str(meta, "fullExchangeName", json_str(meta, "exchangeName", "")));
        snprintf(m->type, sizeof(m->type), "%s", json_str(meta, "instrumentType", ""));
        const struct json *reg = json_get(json_get(meta, "currentTradingPeriod"), "regular");
        m->open_from = (time_t)json_num(reg, "start", 0);
        m->open_to = (time_t)json_num(reg, "end", 0);
        m->day_hi = json_num(meta, "regularMarketDayHigh", NAN);
        m->day_lo = json_num(meta, "regularMarketDayLow", NAN);
        m->hi52 = json_num(meta, "fiftyTwoWeekHigh", NAN);
        m->lo52 = json_num(meta, "fiftyTwoWeekLow", NAN);
        m->volume = json_num(meta, "regularMarketVolume", NAN);
        m->decimals = (int)json_num(meta, "priceHint", 2);
        m->decimals = m->decimals < 0 ? 0 : m->decimals > 6 ? 6 : m->decimals;
    }
    if (c) {
        c->n = 0;
        const struct json *q = json_get(json_get(r, "indicators"), "quote");
        c->n = points(json_get(r, "timestamp"), json_get(q && q->type == JSON_ARR ? q->child : NULL, "close"), c->t, c->c, ST_POINTS);
        c->prev = json_num(meta, "chartPreviousClose", json_num(meta, "previousClose", NAN));
        c->ok = true;
    }
    json_free(j);
    return true;
}

int st_parse_search(const char *text, struct st_found *f, int max)
{
    struct json *j = json_parse(text);
    const struct json *qs = json_get(j, "quotes");
    int n = 0;
    for (const struct json *e = qs && qs->type == JSON_ARR ? qs->child : NULL; e && n < max; e = e->next) {
        const char *sym = json_str(e, "symbol", "");
        if (!good_symbol(sym))
            continue;
        const char *name = json_str(e, "longname", NULL);
        if (!name || !*name)
            name = json_str(e, "shortname", "");
        snprintf(f[n].sym, sizeof(f[n].sym), "%s", sym);
        snprintf(f[n].name, sizeof(f[n].name), "%s", name);
        snprintf(f[n].exchange, sizeof(f[n].exchange), "%s", json_str(e, "exchDisp", json_str(e, "exchange", "")));
        snprintf(f[n].type, sizeof(f[n].type), "%s", json_str(e, "typeDisp", json_str(e, "quoteType", "")));
        n++;
    }
    json_free(j);
    return n;
}

/* ---------------------------------------------------------------- the list ---------------------------------------------------------------- */

static void conf_read(struct stocks *s)
{
    s->n = 0;
    FILE *f = fopen(s->conf, "r");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof(line), f) && s->n < ST_MAX) {
        if (line[0] == '#')
            continue;
        char *save = NULL, *tok = strtok_r(line, " \t\r\n", &save);
        if (!tok || strlen(tok) >= 64)
            continue;
        char sym[64];
        snprintf(sym, sizeof(sym), "%s", tok);
        upper(sym);
        if (!good_symbol(sym) || st_find(s, sym) >= 0)
            continue;
        struct st_item *it = &s->item[s->n++];
        memset(it, 0, sizeof(*it));
        snprintf(it->sym, sizeof(it->sym), "%.23s", sym);
        int nums = 0;
        while ((tok = strtok_r(NULL, " \t\r\n", &save))) {
            char *eq = strchr(tok, '=');
            double v = strtod(eq ? eq + 1 : tok, NULL);
            if (!isfinite(v) || v < 0.0)
                v = 0.0;
            if (!eq) {                                                  /* QUANTITY, then PRICE_PAID */
                if (nums == 0)
                    it->qty = v;
                else if (nums == 1)
                    it->cost = v;
                nums++;
            } else if (!strncmp(tok, "above=", 6)) {
                it->above = v;
            } else if (!strncmp(tok, "below=", 6)) {
                it->below = v;
            } else if (!strncmp(tok, "move=", 5)) {
                it->move = v;
            }
        }
        if (it->qty <= 0.0)
            it->qty = it->cost = 0.0;
    }
    fclose(f);
}

bool st_save(struct stocks *s)
{
    char tmp[600];
    char dir[512];
    snprintf(dir, sizeof(dir), "%s", s->conf);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        make_dirs(dir);
    }
    snprintf(tmp, sizeof(tmp), "%s.new", s->conf);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# The stocks the stocks window and its card show, in this order: SYMBOL [QUANTITY [PRICE PAID A PIECE]] [above=PRICE] [below=PRICE] "
               "[move=PER CENT] (Yahoo's symbols; the last three are the price alerts).\n");
    for (int i = 0; i < s->n; i++) {
        const struct st_item *it = &s->item[i];
        fprintf(f, "%s", it->sym);
        if (it->qty > 0.0)
            fprintf(f, " %.10g %.10g", it->qty, it->cost);
        if (it->above > 0.0)
            fprintf(f, " above=%.10g", it->above);
        if (it->below > 0.0)
            fprintf(f, " below=%.10g", it->below);
        if (it->move > 0.0)
            fprintf(f, " move=%.10g", it->move);
        fputc('\n', f);
    }
    bool ok = fclose(f) == 0 && rename(tmp, s->conf) == 0;
    if (!ok)
        unlink(tmp);
    struct stat st;
    if (ok && stat(s->conf, &st) == 0) {
        s->conf_ns = (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
        s->conf_size = st.st_size;
    }
    return ok;
}

int st_find(const struct stocks *s, const char *sym)
{
    for (int i = 0; i < s->n; i++)
        if (!strcmp(s->item[i].sym, sym))
            return i;
    return -1;
}

bool st_add(struct stocks *s, const char *sym)
{
    char u[64];
    snprintf(u, sizeof(u), "%s", sym);
    upper(u);
    if (!good_symbol(u) || st_find(s, u) >= 0 || s->n >= ST_MAX)
        return false;
    memset(&s->item[s->n], 0, sizeof(s->item[0]));
    snprintf(s->item[s->n].sym, sizeof(s->item[0].sym), "%.23s", u);
    s->n++;
    s->spark_tried = 0;                                                 /* (its price at once) */
    return true;
}

void st_remove(struct stocks *s, int i)
{
    if (i < 0 || i >= s->n)
        return;
    memmove(&s->item[i], &s->item[i + 1], sizeof(s->item[0]) * (size_t)(s->n - i - 1));
    s->n--;
}

void st_move(struct stocks *s, int i, int dir)
{
    int j = i + dir;
    if (i < 0 || i >= s->n || j < 0 || j >= s->n)
        return;
    struct st_item t = s->item[i];
    s->item[i] = s->item[j];
    s->item[j] = t;
}

/* ---------------------------------------------------------------- what is known ---------------------------------------------------------------- */

const struct st_quote *st_quote_of(const struct stocks *s, const char *sym)
{
    for (int i = 0; i < s->nq; i++)
        if (!strcmp(s->q[i].sym, sym))
            return &s->q[i];
    return NULL;
}

const struct st_meta *st_meta_of(const struct stocks *s, const char *sym)
{
    for (int i = 0; i < s->nmeta; i++)
        if (!strcmp(s->meta[i].sym, sym))
            return &s->meta[i];
    return NULL;
}

const char *st_name(const struct stocks *s, const char *sym)
{
    const struct st_meta *m = st_meta_of(s, sym);
    return m && m->name[0] ? m->name : sym;
}

/* The rate symbol of a currency: "USDEUR=X" (GBp = GBP, in pence). */
static bool fx_symbol(const char *cur, char *out, size_t n)
{
    if (!cur[0] || !strcmp(cur, "EUR"))
        return false;
    char c[8];
    snprintf(c, sizeof(c), "%s", cur);
    if (!strcmp(c, "GBp") || !strcmp(c, "GBX"))
        snprintf(c, sizeof(c), "GBP");
    if (!strcmp(c, "ILA"))
        snprintf(c, sizeof(c), "ILS");
    if (!strcmp(c, "ZAc"))
        snprintf(c, sizeof(c), "ZAR");
    upper(c);
    snprintf(out, n, "%sEUR=X", c);
    return good_symbol(out);
}

double st_eur(const struct stocks *s, const char *cur)
{
    if (!strcmp(cur, "EUR"))
        return 1.0;
    char fx[24];
    if (!fx_symbol(cur, fx, sizeof(fx)))
        return NAN;
    const struct st_quote *q = st_quote_of(s, fx);
    double r = q && isfinite(q->price) && q->price > 0.0 ? q->price : NAN;
    bool minor = !strcmp(cur, "GBp") || !strcmp(cur, "GBX") || !strcmp(cur, "ILA") || !strcmp(cur, "ZAc");
    return minor ? r / 100.0 : r;
}

/* ---------------------------------------------------------------- the currency of the totals ---------------------------------------------------------------- */

static long long ns_of(const char *path, off_t *size);

bool st_wconf_get(const struct stocks *s, const char *key, char *out, size_t n)
{
    FILE *f = fopen(s->wconf, "r");
    if (!f)
        return false;
    char line[256];
    size_t kl = strlen(key);
    bool found = false;
    while (!found && fgets(line, sizeof(line), f))
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            snprintf(out, n, "%s", line + kl + 1);
            out[strcspn(out, "\r\n")] = 0;
            found = true;
        }
    fclose(f);
    return found;
}

bool st_wconf_put(struct stocks *s, const char *key, const char *value)
{
    char lines[40][256];
    int nl = 0;
    FILE *f = fopen(s->wconf, "r");
    size_t kl = strlen(key);
    if (f) {
        while (nl < 38 && fgets(lines[nl], sizeof(lines[0]), f))
            if (!(!strncmp(lines[nl], key, kl) && lines[nl][kl] == '=') && lines[nl][0] != '#')
                nl++;
        fclose(f);
    }
    char tmp[560], dir[512];
    snprintf(dir, sizeof(dir), "%s", s->wconf);
    char *sl = strrchr(dir, '/');
    if (sl) {
        *sl = 0;
        make_dirs(dir);
    }
    snprintf(tmp, sizeof(tmp), "%s.%d.part", s->wconf, (int)getpid());
    f = fopen(tmp, "w");
    if (!f)
        return false;
    fputs("# mellagui-stocks: the window and the totals\n", f);
    for (int i = 0; i < nl; i++)
        fputs(lines[i], f);
    fprintf(f, "%s=%s\n", key, value);
    if (fclose(f) != 0 || rename(tmp, s->wconf) != 0) {
        unlink(tmp);
        return false;
    }
    s->wconf_ns = ns_of(s->wconf, NULL);
    return true;
}

static void total_read(struct stocks *s)
{
    char v[16];
    s->total[0] = 0;
    if (st_wconf_get(s, "total", v, sizeof(v)) && (!strcmp(v, "EUR") || !strcmp(v, "USD")))
        memcpy(s->total, v, 4);
}

const char *st_total_cur(const struct stocks *s)
{
    if (s->total[0])
        return s->total;
    int usd = 0, other = 0;
    for (int i = 0; i < s->n; i++) {
        if (s->item[i].qty <= 0.0)
            continue;
        const struct st_meta *m = st_meta_of(s, s->item[i].sym);
        if (!m || !m->currency[0])                                      /* (its currency is not known yet: it does not count) */
            continue;
        if (!strcmp(m->currency, "USD"))
            usd++;
        else
            other++;
    }
    return usd > other ? "USD" : "EUR";
}

double st_total_rate(const struct stocks *s)
{
    return st_eur(s, st_total_cur(s));
}

const char *st_total_sign(const struct stocks *s)
{
    return strcmp(st_total_cur(s), "USD") ? "\xe2\x82\xac" : "$";
}

bool st_total_set(struct stocks *s, const char *currency)
{
    if (strcmp(currency, "EUR") && strcmp(currency, "USD"))
        return false;
    if (!st_wconf_put(s, "total", currency))
        return false;
    snprintf(s->total, sizeof(s->total), "%s", currency);
    return true;
}

int st_open(const struct stocks *s, const char *sym, time_t now)
{
    const struct st_meta *m = st_meta_of(s, sym);
    if (m && !strcmp(m->type, "CRYPTOCURRENCY"))
        return 1;
    if (!m || !m->open_to)
        return -1;
    if (now >= m->open_from && now < m->open_to)
        return 1;
    if (now >= m->open_to)                                              /* (the period is of the day the meta was fetched: a later day is not known) */
        return now - m->open_to < 18 * 3600 ? 0 : -1;
    return 0;
}

void st_price_text(const struct stocks *s, const char *sym, double v, char *out, size_t n)
{
    if (!isfinite(v)) {
        snprintf(out, n, "-");
        return;
    }
    const struct st_meta *m = st_meta_of(s, sym);
    int d = m ? m->decimals : (fabs(v) < 1.0 ? 4 : 2);
    if (fabs(v) >= 1000.0 && d > 2)
        d = 2;
    char raw[64];
    snprintf(raw, sizeof(raw), "%.*f", d, v);
    for (size_t k = strlen(raw); d > 2 && k > 0 && raw[k - 1] == '0'; k--, d--)   /* "3.1300" -> "3.13" (the service's hint is often more than the price has) */
        raw[k - 1] = 0;
    /* thin groups of three in the whole part: "46 341.57" */
    char *dot = strchr(raw, '.');
    int whole = (int)(dot ? dot - raw : (long)strlen(raw)), start = raw[0] == '-' ? 1 : 0;
    size_t o = 0;
    for (int i = 0; raw[i] && o + 2 < n; i++) {
        if (i > start && i < whole && (whole - i) % 3 == 0)
            out[o++] = ' ';
        out[o++] = raw[i];
    }
    out[o] = 0;
}

/* ---------------------------------------------------------------- fetching ---------------------------------------------------------------- */

static void fetch_cancel(struct st_fetch *f)
{
    if (f->pid > 0) {
        kill(-f->pid, SIGKILL);
        kill(f->pid, SIGKILL);
        waitpid(f->pid, NULL, 0);
        unlink(f->tmp);
    }
    f->pid = 0;
}

static bool fetch_start(struct st_fetch *f, const char *url, const char *out, int max_seconds)
{
    fetch_cancel(f);
    snprintf(f->out, sizeof(f->out), "%s", out);
    snprintf(f->tmp, sizeof(f->tmp), "%s.%d.part", out, (int)getpid());
    char secs[16];
    snprintf(secs, sizeof(secs), "%d", max_seconds);
    f->began = time(NULL);
    pid_t parent = getpid(), pid = fork();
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
        const char *curl = getenv("MELLAGUI_STOCKS_CURL");
        if (!curl || !*curl)
            curl = "curl";
        execlp(curl, curl, "-s", "-f", "-L", "--compressed", "--max-time", secs, "-A", ST_UA, "-o", f->tmp, "--", url, (char *)NULL);
        _exit(127);
    }
    f->pid = pid;
    return true;
}

/* 0 runs, 1 the file is written, -1 failed (never waits). `check` says whether the answer is one (it is renamed only then). */
static int fetch_poll(struct st_fetch *f, bool (*check)(const char *))
{
    if (f->pid <= 0)
        return -1;
    int status;
    pid_t r = waitpid(f->pid, &status, WNOHANG);
    if (r == 0)
        return 0;
    f->pid = 0;
    bool ended = (r > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0) || (r < 0 && errno == ECHILD);
    char *text = ended ? read_all(f->tmp, 8u << 20) : NULL;
    bool ok = text && text[0] && (!check || check(text)) && rename(f->tmp, f->out) == 0;
    free(text);
    if (!ok)
        unlink(f->tmp);
    return ok ? 1 : -1;
}

static bool is_spark(const char *t)
{
    static struct st_quote q[ST_BATCH];
    return st_parse_spark(t, q, ST_BATCH) > 0;
}

static bool is_chart(const char *t)
{
    struct st_meta m;
    return st_parse_chart(t, NULL, &m);
}

static bool is_search(const char *t)
{
    return strstr(t, "\"quotes\"") != NULL;
}

static time_t mtime_of(const char *path, off_t *size)
{
    struct stat st;
    if (stat(path, &st) < 0)
        return 0;
    if (size)
        *size = st.st_size;
    return st.st_mtime;
}

static long long ns_of(const char *path, off_t *size)
{
    struct stat st;
    if (stat(path, &st) < 0)
        return 0;
    if (size)
        *size = st.st_size;
    return (long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec;
}

/* Every symbol whose price is wanted: the list's, then the rates of their currencies. */
static int wanted(const struct stocks *s, char (*out)[24], int max)
{
    int n = 0;
    for (int i = 0; i < s->n && n < max; i++)
        snprintf(out[n++], 24, "%s", s->item[i].sym);
    for (int i = 0; i < s->n; i++) {
        const struct st_meta *m = st_meta_of(s, s->item[i].sym);
        char fx[24];
        if (!m || !fx_symbol(m->currency, fx, sizeof(fx)))
            continue;
        bool have = false;
        for (int k = 0; k < n; k++)
            have |= !strcmp(out[k], fx);
        if (!have && n < max)
            snprintf(out[n++], 24, "%s", fx);
    }
    char tfx[24];
    if (s->n && fx_symbol(st_total_cur(s), tfx, sizeof(tfx))) {         /* (the rate the totals are divided by) */
        bool have = false;
        for (int k = 0; k < n; k++)
            have |= !strcmp(out[k], tfx);
        if (!have && n < max)
            snprintf(out[n++], 24, "%s", tfx);
    }
    return n;
}

static void spark_path(const struct stocks *s, int batch, char *out, size_t n)
{
    snprintf(out, n, "%s/spark-%d.json", s->dir, batch);
}

/* The prices of every batch file into q[]. */
static bool read_sparks(struct stocks *s)
{
    char want[ST_QMAX][24];
    int nw = wanted(s, want, ST_QMAX), batches = (nw + ST_BATCH - 1) / ST_BATCH;
    bool changed = false;
    for (int b = 0; b < batches && b < 4; b++) {
        char path[600];
        spark_path(s, b, path, sizeof(path));
        long long ns = ns_of(path, NULL);
        if (ns != s->spark_ns[b])
            changed = true;
        s->spark_ns[b] = ns;
        s->spark_mtime[b] = (time_t)(ns / 1000000000LL);
    }
    if (!changed)
        return false;
    static struct st_quote all[ST_QMAX];
    int na = 0;
    for (int b = 0; b < batches && b < 4; b++) {
        char path[600];
        spark_path(s, b, path, sizeof(path));
        char *text = read_all(path, 4u << 20);
        if (!text)
            continue;
        static struct st_quote q[ST_BATCH * 2];
        int n = st_parse_spark(text, q, ST_BATCH * 2);
        free(text);
        for (int i = 0; i < n && na < ST_QMAX; i++) {
            bool dup = false;
            for (int k = 0; k < na; k++)
                dup |= !strcmp(all[k].sym, q[i].sym);
            if (!dup)
                all[na++] = q[i];
        }
    }
    for (int k = 0; k < s->nq && na < ST_QMAX; k++) {                  /* a wanted one another process's round left out: what we knew stays */
        bool there = false, want_it = false;
        for (int j = 0; j < na && !there; j++)
            there = !strcmp(all[j].sym, s->q[k].sym);
        for (int j = 0; j < nw && !want_it; j++)
            want_it = !strcmp(want[j], s->q[k].sym);
        if (!there && want_it)
            all[na++] = s->q[k];
    }
    memcpy(s->q, all, sizeof(all[0]) * (size_t)na);
    s->nq = na;
    return true;
}

/* meta.txt: a line a symbol, fields by tabs (sym name currency exchange type fetched open_from open_to day_hi day_lo hi52 lo52 volume decimals). */
static void meta_path(const struct stocks *s, char *out, size_t n)
{
    snprintf(out, n, "%s/meta.txt", s->dir);
}

static bool read_meta(struct stocks *s)
{
    char path[600];
    meta_path(s, path, sizeof(path));
    off_t size = -1;
    long long ns = ns_of(path, &size);
    if (ns == s->meta_ns && size == s->meta_size)
        return false;
    s->meta_ns = ns;
    s->meta_size = size;
    s->nmeta = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return true;
    char line[512];
    while (fgets(line, sizeof(line), f) && s->nmeta < ST_QMAX) {
        line[strcspn(line, "\n")] = 0;
        char *fld[14];
        int k = 0;
        for (char *p = line; k < 14; k++) {
            fld[k] = p;
            char *tab = strchr(p, '\t');
            if (!tab) {
                k++;
                break;
            }
            *tab = 0;
            p = tab + 1;
        }
        if (k < 14 || !good_symbol(fld[0]))
            continue;
        struct st_meta *m = &s->meta[s->nmeta++];
        memset(m, 0, sizeof(*m));
        snprintf(m->sym, sizeof(m->sym), "%s", fld[0]);
        snprintf(m->name, sizeof(m->name), "%s", fld[1]);
        snprintf(m->currency, sizeof(m->currency), "%s", fld[2]);
        snprintf(m->exchange, sizeof(m->exchange), "%s", fld[3]);
        snprintf(m->type, sizeof(m->type), "%s", fld[4]);
        m->fetched = (time_t)atoll(fld[5]);
        m->open_from = (time_t)atoll(fld[6]);
        m->open_to = (time_t)atoll(fld[7]);
        m->day_hi = strtod(fld[8], NULL);
        m->day_lo = strtod(fld[9], NULL);
        m->hi52 = strtod(fld[10], NULL);
        m->lo52 = strtod(fld[11], NULL);
        m->volume = strtod(fld[12], NULL);
        m->decimals = atoi(fld[13]);
    }
    fclose(f);
    return true;
}

static void clean_field(char *s)
{
    for (; *s; s++)
        if (*s == '\t' || *s == '\n' || *s == '\r')
            *s = ' ';
}

/* One symbol's meta into meta.txt (written again whole; another program's lines are kept: it is read first). */
static void put_meta(struct stocks *s, const struct st_meta *m0)
{
    read_meta(s);
    struct st_meta m = *m0;
    clean_field(m.name);
    clean_field(m.exchange);
    clean_field(m.type);
    clean_field(m.currency);
    int i = 0;
    while (i < s->nmeta && strcmp(s->meta[i].sym, m.sym))
        i++;
    if (i == s->nmeta) {
        if (s->nmeta >= ST_QMAX) {                                      /* full: the oldest goes */
            i = 0;
            for (int k = 1; k < s->nmeta; k++)
                if (s->meta[k].fetched < s->meta[i].fetched)
                    i = k;
        } else {
            s->nmeta++;
        }
    }
    s->meta[i] = m;
    char path[600], tmp[620];
    meta_path(s, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.%d.new", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    for (int k = 0; k < s->nmeta; k++) {
        const struct st_meta *x = &s->meta[k];
        fprintf(f, "%s\t%s\t%s\t%s\t%s\t%lld\t%lld\t%lld\t%.10g\t%.10g\t%.10g\t%.10g\t%.10g\t%d\n", x->sym, x->name, x->currency, x->exchange, x->type,
                (long long)x->fetched, (long long)x->open_from, (long long)x->open_to, x->day_hi, x->day_lo, x->hi52, x->lo52, x->volume, x->decimals);
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
    s->meta_ns = ns_of(path, &s->meta_size);
}

static void chart_path(const struct stocks *s, const char *sym, int range, char *out, size_t n)
{
    snprintf(out, n, "%s/chart-%s-%s.json", s->dir, sym, RANGE_NAME[range]);
}

static bool read_chart(struct stocks *s)
{
    if (!s->want_sym[0])
        return false;
    char path[600];
    chart_path(s, s->want_sym, s->want_range, path, sizeof(path));
    time_t mt = mtime_of(path, NULL);
    bool other = strcmp(s->chart_file, path) != 0;
    if (!other && mt == s->chart_mtime)
        return false;
    snprintf(s->chart_file, sizeof(s->chart_file), "%s", path);
    s->chart_mtime = mt;
    s->chart.ok = false;
    s->chart.n = 0;
    snprintf(s->chart.sym, sizeof(s->chart.sym), "%s", s->want_sym);
    s->chart.range = s->want_range;
    char *text = mt ? read_all(path, 8u << 20) : NULL;
    struct st_meta m;
    if (text && st_parse_chart(text, &s->chart, &m) && m.sym[0]) {
        const struct st_meta *old = st_meta_of(s, m.sym);
        if (!old || old->fetched < mt) {                                /* the chart is newer than what meta.txt says of it */
            m.fetched = mt;
            put_meta(s, &m);
        }
    }
    free(text);
    return true;
}

void st_init(struct stocks *s, int spark_every)
{
    memset(s, 0, sizeof(*s));
    s->spark_every = spark_every > 5 ? spark_every : 60;
    s->want_range = ST_1D;
    dir_of(s->dir, sizeof(s->dir), "XDG_CACHE_HOME", ".cache", "/stocks");
    dir_of(s->conf, sizeof(s->conf), "XDG_CONFIG_HOME", ".config", "/stocks.conf");
    dir_of(s->wconf, sizeof(s->wconf), "XDG_CONFIG_HOME", ".config", "/stocks-window.conf");
    s->conf_ns = ns_of(s->conf, &s->conf_size);
    s->wconf_ns = ns_of(s->wconf, NULL);
    total_read(s);
    conf_read(s);
    read_meta(s);
    for (int b = 0; b < 4; b++)
        s->spark_ns[b] = -1;
    read_sparks(s);
}

void st_free(struct stocks *s)
{
    fetch_cancel(&s->f_spark);
    fetch_cancel(&s->f_meta);
    fetch_cancel(&s->f_chart);
    fetch_cancel(&s->f_search);
}

bool st_busy(const struct stocks *s)
{
    return s->f_spark.pid > 0 || s->f_meta.pid > 0 || s->f_chart.pid > 0;
}

void st_want_chart(struct stocks *s, const char *sym, int range)
{
    snprintf(s->want_sym, sizeof(s->want_sym), "%s", sym ? sym : "");
    s->want_range = range >= 0 && range < ST_RANGES ? range : ST_1D;
}

void st_refresh(struct stocks *s)
{
    s->spark_tried = 0;
    s->spark_force = true;
    s->chart_force = true;
}

void st_search(struct stocks *s, const char *query)
{
    fetch_cancel(&s->f_search);
    snprintf(s->search_sym, sizeof(s->search_sym), "%s", query ? query : "");
    if (!s->search_sym[0]) {
        s->nfound = 0;
        s->query[0] = 0;
        s->search_failed = false;
        return;
    }
    char enc[200], url[400], path[600];
    size_t o = 0;
    for (const unsigned char *c = (const unsigned char *)s->search_sym; *c && o + 4 < sizeof(enc); c++) {
        if (isalnum(*c) || strchr("-._~", *c))
            enc[o++] = (char)*c;
        else
            o += (size_t)snprintf(enc + o, sizeof(enc) - o, "%%%02X", *c);
    }
    enc[o] = 0;
    snprintf(url, sizeof(url), "%s/v1/finance/search?q=%s&quotesCount=%d&newsCount=0", base_url(), enc, ST_FOUND);
    make_dirs(s->dir);
    snprintf(path, sizeof(path), "%s/search.%d.json", s->dir, (int)getpid());
    fetch_start(&s->f_search, url, path, 15);
}

static bool conf_changed(struct stocks *s)
{
    off_t size = -1;
    long long ns = ns_of(s->conf, &size);
    if (ns == s->conf_ns && size == s->conf_size)
        return false;
    s->conf_ns = ns;
    s->conf_size = size;
    conf_read(s);
    return true;
}

static void fired_read(struct stocks *s);

bool st_tick(struct stocks *s, time_t now)
{
    bool changed = conf_changed(s);
    long long wns = ns_of(s->wconf, NULL);
    if (wns != s->wconf_ns) {                                           /* (the window or the card chose the currency of the totals) */
        s->wconf_ns = wns;
        total_read(s);
        changed = true;
    }
    long long fns = s->fired_ns;
    fired_read(s);
    changed |= fns != s->fired_ns;
    changed |= read_meta(s);
    changed |= read_sparks(s);
    changed |= read_chart(s);
    /* the answers */
    if (s->f_spark.pid > 0) {
        int r = fetch_poll(&s->f_spark, is_spark);
        if (r != 0) {
            s->failed = r < 0;
            if (r > 0)
                s->spark_batch++;
            else
                s->spark_batch = 99;                                    /* (the rest waits for the next round) */
            changed |= read_sparks(s) || r < 0;
        }
    }
    if (s->f_meta.pid > 0) {
        int r = fetch_poll(&s->f_meta, is_chart);
        if (r > 0) {
            char *text = read_all(s->f_meta.out, 8u << 20);
            struct st_meta m;
            if (text && st_parse_chart(text, NULL, &m) && m.sym[0]) {
                m.fetched = now;
                put_meta(s, &m);
                changed = true;
            }
            free(text);
            unlink(s->f_meta.out);
        } else if (r < 0 && s->meta_sym[0]) {                           /* not a symbol (delisted, mistyped): remembered as such for a day */
            struct st_meta m;
            memset(&m, 0, sizeof(m));
            snprintf(m.sym, sizeof(m.sym), "%s", s->meta_sym);
            m.fetched = now;
            m.decimals = 2;
            put_meta(s, &m);
            changed = true;
        }
    }
    if (s->f_chart.pid > 0 && fetch_poll(&s->f_chart, is_chart) != 0) {
        s->chart_mtime = -1;
        changed |= read_chart(s);
        changed = true;
    }
    if (s->f_search.pid > 0) {
        int r = fetch_poll(&s->f_search, is_search);
        if (r != 0) {
            char *text = r > 0 ? read_all(s->f_search.out, 1u << 20) : NULL;
            s->nfound = text ? st_parse_search(text, s->found, ST_FOUND) : 0;
            s->search_failed = !text;
            snprintf(s->query, sizeof(s->query), "%s", s->search_sym);
            free(text);
            unlink(s->f_search.out);
            changed = true;
        }
    }
    /* what is due: the prices (batch after batch), a symbol's meta, the curve looked at */
    char want[ST_QMAX][24];
    int nw = wanted(s, want, ST_QMAX), batches = (nw + ST_BATCH - 1) / ST_BATCH;
    if (s->f_spark.pid <= 0 && nw) {
        bool missing = false;
        for (int i = 0; i < nw; i++) {
            const struct st_meta *m = st_meta_of(s, want[i]);
            bool no_symbol = m && !m->name[0] && !m->currency[0];       /* (a symbol the service did not know: not waited for) */
            missing |= !st_quote_of(s, want[i]) && !no_symbol;
        }
        unsigned hash = 2166136261u;
        for (int i = 0; i < nw; i++)
            for (const char *c = want[i]; *c; c++)
                hash = (hash ^ (unsigned char)*c) * 16777619u;
        long since = (long)(now - s->spark_tried), other = (long)(now - s->spark_mtime[0]);   /* (another process's round just now counts) */
        bool due = since >= (s->failed ? 120 : s->spark_every) || since < 0;
        if (due && !s->failed && s->spark_mtime[0] > 0 && other >= 0 && other < s->spark_every && s->spark_hash == hash)
            due = false;
        bool round = due || s->spark_force || (missing && hash != s->spark_hash && since >= 1);
        if (round)
            s->spark_force = false;
        if (round)
            s->spark_hash = hash;
        if (round)
            s->spark_batch = 0;
        if (s->spark_batch < batches && s->spark_batch < 4 && (round || s->spark_batch > 0)) {
            char url[1600], path[600];
            int o = snprintf(url, sizeof(url), "%s/v8/finance/spark?symbols=", base_url());
            for (int i = s->spark_batch * ST_BATCH; i < nw && i < (s->spark_batch + 1) * ST_BATCH && o < (int)sizeof(url) - 40; i++)
                o += snprintf(url + o, sizeof(url) - (size_t)o, "%s%s", i % ST_BATCH ? "," : "", want[i]);
            snprintf(url + o, sizeof(url) - (size_t)o, "&range=1d&interval=15m");
            make_dirs(s->dir);
            spark_path(s, s->spark_batch, path, sizeof(path));
            if (round)
                s->spark_tried = now;
            fetch_start(&s->f_spark, url, path, 20);
        }
    }
    if (s->f_meta.pid <= 0) {
        for (int i = 0; i < s->n; i++) {
            const struct st_meta *m = st_meta_of(s, s->item[i].sym);
            if (m && now - m->fetched < 86400 && now >= m->fetched)
                continue;
            char url[400], path[600];
            snprintf(url, sizeof(url), "%s/v8/finance/chart/%s?range=1d&interval=1d", base_url(), s->item[i].sym);
            snprintf(path, sizeof(path), "%s/meta-%d.json", s->dir, (int)getpid());
            snprintf(s->meta_sym, sizeof(s->meta_sym), "%s", s->item[i].sym);
            make_dirs(s->dir);
            s->meta_tried = now;
            fetch_start(&s->f_meta, url, path, 20);
            break;
        }
    }
    if (s->f_chart.pid <= 0 && s->want_sym[0]) {
        char path[600];
        chart_path(s, s->want_sym, s->want_range, path, sizeof(path));
        time_t mt = mtime_of(path, NULL);
        bool same = !strcmp(s->f_chart.out, path);
        long age = (long)(now - mt), since = (long)(now - s->f_chart.began);
        if ((!mt || age >= RANGE_FRESH[s->want_range] || age < 0 || s->chart_force) && (!same || since >= 30 || since < 0 || s->chart_force)) {
            s->chart_force = false;
            char url[400];
            snprintf(url, sizeof(url), "%s/v8/finance/chart/%s?%s", base_url(), s->want_sym, RANGE_Q[s->want_range]);
            make_dirs(s->dir);
            fetch_start(&s->f_chart, url, path, 25);
        }
    }
    return changed;
}

/* ---------------------------------------------------------------- price alerts ---------------------------------------------------------------- */

static const char *const ALERT_WORD[ST_ALERTS] = { "above", "below", "move" };

static void fired_path(const struct stocks *s, char *out, size_t n)
{
    snprintf(out, n, "%s/alerts-fired", s->dir);
}

static void day_of(time_t t, char out[11])
{
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, 11, "%Y-%m-%d", &tm);
}

static bool same_level(double a, double b)
{
    return fabs(a - b) <= 1e-9 * fmax(1.0, fabs(a));
}

static double alert_level(const struct st_item *it, int kind)
{
    return kind == ST_ABOVE ? it->above : kind == ST_BELOW ? it->below : it->move;
}

/* alerts-fired again when another process wrote it */
static void fired_read(struct stocks *s)
{
    char path[600];
    fired_path(s, path, sizeof(path));
    long long ns = ns_of(path, NULL);
    if (ns == s->fired_ns)
        return;
    s->fired_ns = ns;
    s->nfired = 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[200];
    while (fgets(line, sizeof(line), f) && s->nfired < ST_MAX * ST_ALERTS) {
        char sym[64], kind[16], day[16] = "";
        double level;
        if (sscanf(line, "%63s %15s %lf %15s", sym, kind, &level, day) < 3 || !good_symbol(sym))
            continue;
        int k = !strcmp(kind, "above") ? ST_ABOVE : !strcmp(kind, "below") ? ST_BELOW : !strcmp(kind, "move") ? ST_MOVE : -1;
        if (k < 0)
            continue;
        struct st_fired *x = &s->fired[s->nfired++];
        snprintf(x->sym, sizeof(x->sym), "%.23s", sym);
        x->kind = k;
        x->level = level;
        snprintf(x->day, sizeof(x->day), "%.10s", day);
    }
    fclose(f);
}

static bool fired_has(const struct stocks *s, const char *sym, int kind, double level, const char *today)
{
    for (int k = 0; k < s->nfired; k++) {
        const struct st_fired *x = &s->fired[k];
        if (x->kind == kind && same_level(x->level, level) && !strcmp(x->sym, sym) && (kind != ST_MOVE || !strcmp(x->day, today)))
            return true;
    }
    return false;
}

bool st_alert_fired(const struct stocks *s, int i, int kind, time_t now)
{
    if (i < 0 || i >= s->n || kind < 0 || kind >= ST_ALERTS)
        return false;
    char today[11];
    day_of(now, today);
    double level = alert_level(&s->item[i], kind);
    return level > 0.0 && fired_has(s, s->item[i].sym, kind, level, today);
}

bool st_alerts_armed(const struct stocks *s, time_t now)
{
    for (int i = 0; i < s->n; i++)
        for (int k = 0; k < ST_ALERTS; k++)
            if (alert_level(&s->item[i], k) > 0.0 && !st_alert_fired(s, i, k, now))
                return true;
    return false;
}

/* alerts-fired written again: the lines that still mean something (an alert of the list at that level; a move of today) and `add` */
static void fired_write(struct stocks *s, const struct st_fired *add, time_t now)
{
    char today[11], path[600], tmp[620];
    day_of(now, today);
    struct st_fired keep[ST_MAX * ST_ALERTS];
    int n = 0;
    for (int k = 0; k < s->nfired && n < ST_MAX * ST_ALERTS - 1; k++) {
        const struct st_fired *x = &s->fired[k];
        int i = st_find(s, x->sym);
        if (i < 0 || !same_level(alert_level(&s->item[i], x->kind), x->level) || (x->kind == ST_MOVE && strcmp(x->day, today)))
            continue;
        keep[n++] = *x;
    }
    keep[n++] = *add;
    make_dirs(s->dir);
    fired_path(s, path, sizeof(path));
    snprintf(tmp, sizeof(tmp), "%s.%d.new", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return;
    for (int k = 0; k < n; k++) {
        if (keep[k].kind == ST_MOVE)
            fprintf(f, "%s %s %.10g %s\n", keep[k].sym, ALERT_WORD[keep[k].kind], keep[k].level, keep[k].day);
        else
            fprintf(f, "%s %s %.10g\n", keep[k].sym, ALERT_WORD[keep[k].kind], keep[k].level);
    }
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return;
    }
    memcpy(s->fired, keep, sizeof(keep[0]) * (size_t)n);
    s->nfired = n;
    s->fired_ns = ns_of(path, NULL);
}

bool st_alert_take(struct stocks *s, time_t now, int *pi, int *pkind, char *title, size_t tn, char *body, size_t bn)
{
    fired_read(s);
    time_t latest = 0;
    for (int b = 0; b < 4; b++)
        if (s->spark_mtime[b] > latest)
            latest = s->spark_mtime[b];
    if (!latest || now - latest > 15 * 60 || latest - now > 60)                 /* only prices of the last 15 minutes */
        return false;
    char today[11];
    day_of(now, today);
    for (int i = 0; i < s->n; i++) {
        const struct st_item *it = &s->item[i];
        const struct st_quote *q = st_quote_of(s, it->sym);
        if (!q || !isfinite(q->price) || !st_meta_of(s, it->sym))           /* (with its meta: the currency and the decimals in the text) */
            continue;
        double chg = isfinite(q->prev) && q->prev != 0.0 ? (q->price - q->prev) / q->prev * 100.0 : NAN;
        for (int k = 0; k < ST_ALERTS; k++) {
            double level = alert_level(it, k);
            if (level <= 0.0 || fired_has(s, it->sym, k, level, today))
                continue;
            bool due = k == ST_ABOVE ? q->price >= level : k == ST_BELOW ? q->price <= level : isfinite(chg) && fabs(chg) >= level;
            if (!due)
                continue;
            struct st_fired x = { .kind = k, .level = level };
            snprintf(x.sym, sizeof(x.sym), "%s", it->sym);
            snprintf(x.day, sizeof(x.day), "%s", today);
            fired_write(s, &x, now);                                    /* (written first: a crash must not repeat it) */
            if (!fired_has(s, it->sym, k, level, today))
                return false;                                           /* (it could not be written: better none than one a second) */
            const struct st_meta *m = st_meta_of(s, it->sym);
            const char *cur = m && m->currency[0] ? m->currency : "";
            char price[40], lv[40];
            st_price_text(s, it->sym, q->price, price, sizeof(price));
            st_price_text(s, it->sym, level, lv, sizeof(lv));
            if (k == ST_MOVE) {
                snprintf(title, tn, "%s %+.2f%% today", it->sym, chg);
                snprintf(body, bn, "%s is at %s%s%s, %s %.2f%% since the last close (your alert: a move of %.10g%%).", st_name(s, it->sym), price,
                         cur[0] ? " " : "", cur, chg >= 0 ? "up" : "down", fabs(chg), level);
            } else {
                snprintf(title, tn, "%s at %s%s%s", it->sym, price, cur[0] ? " " : "", cur);
                snprintf(body, bn, "%s is %s your alert price %s.", st_name(s, it->sym), k == ST_ABOVE ? "at or above" : "at or below", lv);
            }
            *pi = i;
            *pkind = k;
            return true;
        }
    }
    return false;
}

static void alerts_pid_path(char *out, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%s/mellagui-stocks-alerts.pid", rt && *rt ? rt : "/tmp");
}

static pid_t alerts_pid_read(void)
{
    char p[PATH_MAX];
    alerts_pid_path(p, sizeof(p));
    char *t = read_all(p, 32);
    pid_t pid = t ? (pid_t)atol(t) : 0;
    free(t);
    return pid;
}

int st_alerts_pid(void)
{
    pid_t pid = alerts_pid_read();
    if (pid <= 0)
        return 0;
    char p[64], cmd[512];
    snprintf(p, sizeof(p), "/proc/%ld/cmdline", (long)pid);
    int fd = open(p, O_RDONLY | O_CLOEXEC);
    ssize_t n = fd >= 0 ? read(fd, cmd, sizeof(cmd) - 1) : -1;
    if (fd >= 0)
        close(fd);
    if (n <= 0)
        return 0;
    cmd[n] = 0;
    for (ssize_t i = 0; i < n; i++)
        if (!cmd[i])
            cmd[i] = ' ';
    if (!strstr(cmd, "mellagui-stocks") || !strstr(cmd, "--alerts"))       /* (the pid may be somebody else's by now) */
        return 0;
    snprintf(p, sizeof(p), "/proc/%ld/stat", (long)pid);
    char *st = read_all(p, 400);
    const char *rp = st ? strrchr(st, ')') : NULL;
    bool alive = rp && rp[1] == ' ' && rp[2] != 'Z' && rp[2] != 'X';
    free(st);
    return alive ? (int)pid : 0;
}

/* mellagui-NAME beside this program, else the one on the PATH */
static void sibling(const char *name, char *out, size_t n)
{
    char self[PATH_MAX];
    ssize_t len = readlink("/proc/self/exe", self, sizeof(self) - 1);
    snprintf(out, n, "%s", name);
    if (len <= 0)
        return;
    self[len] = 0;
    char *sl = strrchr(self, '/');
    if (!sl)
        return;
    *sl = 0;
    char p[PATH_MAX + 64];
    snprintf(p, sizeof(p), "%s/%s", self, name);
    if (access(p, X_OK) == 0)
        snprintf(out, n, "%s", p);
}

void st_alerts_spawn(void)
{
    if (st_alerts_pid())
        return;
    char prog[PATH_MAX + 64];
    sibling("mellagui-stocks", prog, sizeof(prog));
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        if (fork() != 0)                                                /* (the grandchild is nobody's child: no zombie) */
            _exit(0);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        for (int fd = 3; fd < 256; fd++)                                /* (the window's Wayland socket is not its) */
            close(fd);
        signal(SIGCHLD, SIG_DFL);
        execlp(prog, prog, "--alerts", (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static void notify_card(const char *title, const char *body)
{
    char prog[PATH_MAX + 64];
    sibling("mellagui-notify", prog, sizeof(prog));
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
        }
        const char *ms = getenv("MELLAGUI_STOCKS_NOTIFY_MS");            /* (how long the card stays: the tests make it short) */
        setenv("MELLAGUI_NOTIFY_FROM", "Stocks", 1);
        execlp(prog, prog, "-t", ms && atoi(ms) > 0 ? ms : "30000", title, body, (char *)NULL);
        _exit(127);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

static bool session_alive(void)
{
    const char *rt = getenv("XDG_RUNTIME_DIR"), *wd = getenv("WAYLAND_DISPLAY");
    if (!wd || !*wd)
        return false;
    char p[PATH_MAX];
    if (wd[0] == '/')
        snprintf(p, sizeof(p), "%s", wd);
    else
        snprintf(p, sizeof(p), "%s/%s", rt && *rt ? rt : "/tmp", wd);
    struct stat st;
    return stat(p, &st) == 0;
}

static volatile sig_atomic_t g_alert_stop;

static void alert_term(int sig)
{
    (void)sig;
    g_alert_stop = 1;
}

int st_alerts_daemon(void)
{
    signal(SIGTERM, alert_term);
    signal(SIGINT, alert_term);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_IGN);
    int other = st_alerts_pid();
    if (other && other != (int)getpid())
        return 0;                                                       /* (one is enough) */
    char pp[PATH_MAX];
    alerts_pid_path(pp, sizeof(pp));
    FILE *f = fopen(pp, "w");
    if (f) {
        fprintf(f, "%ld\n", (long)getpid());
        fclose(f);
    }
    static struct stocks s;
    st_init(&s, 60);
    while (!g_alert_stop && session_alive() && alerts_pid_read() == getpid()) {
        time_t now = time(NULL);
        st_tick(&s, now);
        fired_read(&s);
        int i, kind;
        char title[160], body[400];
        while (!g_alert_stop && st_alert_take(&s, now, &i, &kind, title, sizeof(title), body, sizeof(body)))
            notify_card(title, body);
        if (!st_alerts_armed(&s, now))
            break;
        usleep(500000);
    }
    st_free(&s);
    if (alerts_pid_read() == getpid())
        unlink(pp);
    return 0;
}

/* ---------------------------------------------------------------- selftest ---------------------------------------------------------------- */

int st_selftest(void)
{
    int bad = 0;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "stocks selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)
    static struct st_quote q[8];
    const char *spark = "{\"AAPL\":{\"timestamp\":[100,200,300],\"close\":[1.5,null,2.5],\"previousClose\":2.0,\"symbol\":\"AAPL\"},"
                        "\"USDEUR=X\":{\"timestamp\":[100],\"close\":[0.9],\"chartPreviousClose\":0.91},\"bad sym\":{\"close\":[1]},\"X\":{}}";
    CHECK(st_parse_spark(spark, q, 8) == 2);
    CHECK(!strcmp(q[0].sym, "AAPL") && q[0].n == 2 && q[0].t[1] == 300 && q[0].c[1] == 2.5f && q[0].price == 2.5 && q[0].prev == 2.0 && q[0].time == 300);
    CHECK(!strcmp(q[1].sym, "USDEUR=X") && fabs(q[1].prev - 0.91) < 1e-9);
    CHECK(st_parse_spark("[]", q, 8) == 0 && st_parse_spark("nonsense", q, 8) == 0);
    static struct st_chart c;
    struct st_meta m;
    const char *chart = "{\"chart\":{\"result\":[{\"meta\":{\"currency\":\"EUR\",\"symbol\":\"SAP.DE\",\"fullExchangeName\":\"XETRA\",\"instrumentType\":"
                        "\"EQUITY\",\"longName\":\"SAP SE\",\"shortName\":\"SAP SE    I\",\"chartPreviousClose\":210.95,\"priceHint\":2,"
                        "\"regularMarketDayHigh\":183.68,\"fiftyTwoWeekLow\":127.5,\"currentTradingPeriod\":{\"regular\":{\"start\":1000,\"end\":2000}}},"
                        "\"timestamp\":[10,20,30],\"indicators\":{\"quote\":[{\"close\":[1,null,3]}]}}],\"error\":null}}";
    CHECK(st_parse_chart(chart, &c, &m) && c.n == 2 && c.t[1] == 30 && c.c[1] == 3.0f && fabs(c.prev - 210.95) < 1e-9);
    CHECK(!strcmp(m.sym, "SAP.DE") && !strcmp(m.name, "SAP SE") && !strcmp(m.currency, "EUR") && !strcmp(m.exchange, "XETRA") && m.open_from == 1000 &&
          m.open_to == 2000 && m.decimals == 2 && fabs(m.day_hi - 183.68) < 1e-9 && fabs(m.lo52 - 127.5) < 1e-9);
    CHECK(!st_parse_chart("{\"chart\":{\"result\":null,\"error\":{\"code\":\"Not Found\"}}}", &c, &m));
    static struct st_found f[4];
    const char *search = "{\"quotes\":[{\"symbol\":\"TAL1T.TL\",\"shortname\":\"Tallink Grupp\",\"longname\":\"AS Tallink Grupp\",\"exchDisp\":\"TAL\","
                         "\"typeDisp\":\"Equity\"},{\"symbol\":\"a b\"},{\"symbol\":\"BTC-USD\",\"shortname\":\"Bitcoin USD\",\"quoteType\":\"CRYPTOCURRENCY\"}]}";
    CHECK(st_parse_search(search, f, 4) == 2 && !strcmp(f[0].name, "AS Tallink Grupp") && !strcmp(f[0].exchange, "TAL") && !strcmp(f[1].sym, "BTC-USD") &&
          !strcmp(f[1].type, "CRYPTOCURRENCY"));
    CHECK(good_symbol("LHV1T.TL") && good_symbol("USDEUR=X") && good_symbol("^GSPC") && !good_symbol("a/b") && !good_symbol("") && !good_symbol("A B"));
    /* the rates and the text of a price */
    static struct stocks s;
    memset(&s, 0, sizeof(s));
    s.nq = 2;
    snprintf(s.q[0].sym, sizeof(s.q[0].sym), "USDEUR=X");
    s.q[0].price = 0.9;
    snprintf(s.q[1].sym, sizeof(s.q[1].sym), "GBPEUR=X");
    s.q[1].price = 1.2;
    CHECK(st_eur(&s, "EUR") == 1.0 && fabs(st_eur(&s, "USD") - 0.9) < 1e-12 && fabs(st_eur(&s, "GBp") - 0.012) < 1e-12 && isnan(st_eur(&s, "SEK")));
    char t[32];
    st_price_text(&s, "X", 46341.567, t, sizeof(t));
    CHECK(!strcmp(t, "46 341.57"));
    st_price_text(&s, "X", -1234.5, t, sizeof(t));
    CHECK(!strcmp(t, "-1 234.50"));
    st_price_text(&s, "X", 0.01234, t, sizeof(t));
    CHECK(!strcmp(t, "0.0123"));
    st_price_text(&s, "X", 181.56, t, sizeof(t));
    CHECK(!strcmp(t, "181.56"));
    st_price_text(&s, "X", 0.6020, t, sizeof(t));
    CHECK(!strcmp(t, "0.602"));
    st_price_text(&s, "X", 0.5, t, sizeof(t));
    CHECK(!strcmp(t, "0.50"));
    /* the list */
    CHECK(st_add(&s, "aapl") && st_add(&s, "SAP.DE") && !st_add(&s, "AAPL") && !st_add(&s, "bad/one") && s.n == 2 && !strcmp(s.item[0].sym, "AAPL"));
    st_move(&s, 0, 1);
    CHECK(!strcmp(s.item[0].sym, "SAP.DE") && st_find(&s, "AAPL") == 1);
    st_remove(&s, 0);
    CHECK(s.n == 1 && !strcmp(s.item[0].sym, "AAPL"));
    /* the market's hours */
    s.nmeta = 2;
    memset(s.meta, 0, sizeof(s.meta[0]) * 2);
    snprintf(s.meta[0].sym, sizeof(s.meta[0].sym), "AAPL");
    s.meta[0].open_from = 1000;
    s.meta[0].open_to = 2000;
    snprintf(s.meta[1].sym, sizeof(s.meta[1].sym), "BTC-USD");
    snprintf(s.meta[1].type, sizeof(s.meta[1].type), "CRYPTOCURRENCY");
    CHECK(st_open(&s, "AAPL", 1500) == 1 && st_open(&s, "AAPL", 2500) == 0 && st_open(&s, "AAPL", 900) == 0 && st_open(&s, "AAPL", 2000 + 86400) == -1 &&
          st_open(&s, "BTC-USD", 5) == 1 && st_open(&s, "NONE", 5) == -1);
    /* the alerts: stocks.conf's words, fired once (a move once a day), written down */
    {
        static struct stocks t;
        memset(&t, 0, sizeof(t));
        const char *td = getenv("TMPDIR");
        char dir[256];
        snprintf(dir, sizeof(dir), "%s/stocks-selftest-XXXXXX", td && *td ? td : "/tmp");
        if (!mkdtemp(dir)) {
            CHECK(!"mkdtemp");
        } else {
            snprintf(t.dir, sizeof(t.dir), "%s", dir);
            snprintf(t.conf, sizeof(t.conf), "%s/stocks.conf", dir);
            FILE *f = fopen(t.conf, "w");
            if (f) {
                fputs("# list\naapl 10 150 above=210 below=180\nLHV1T.TL move=2\nSAP.DE 2\nBTC-USD above=1e9 move=50\nX.Y 3 4 above=bad\n", f);
                fclose(f);
            }
            conf_read(&t);
            CHECK(t.n == 5 && t.item[0].qty == 10 && t.item[0].cost == 150 && t.item[0].above == 210 && t.item[0].below == 180 && t.item[1].qty == 0 &&
                  t.item[1].move == 2 && t.item[2].qty == 2 && t.item[2].above == 0 && t.item[4].qty == 3 && t.item[4].above == 0);
            CHECK(st_save(&t));
            char *saved = read_all(t.conf, 4096);
            CHECK(saved && strstr(saved, "\nAAPL 10 150 above=210 below=180\n") && strstr(saved, "\nLHV1T.TL move=2\n") && strstr(saved, "\nSAP.DE 2 0\n"));
            free(saved);
            time_t now = time(NULL);
            t.spark_mtime[0] = now;
            t.nq = 3;
            const char *qs[3] = { "AAPL", "LHV1T.TL", "BTC-USD" };
            const double qp[3][2] = { { 211.0, 205.0 }, { 3.0, 3.1 }, { 100.0, 99.0 } };
            for (int k = 0; k < 3; k++) {
                snprintf(t.q[k].sym, sizeof(t.q[k].sym), "%s", qs[k]);
                t.q[k].price = qp[k][0];
                t.q[k].prev = qp[k][1];
            }
            t.nmeta = 3;
            for (int k = 0; k < 3; k++) {
                memset(&t.meta[k], 0, sizeof(t.meta[k]));
                snprintf(t.meta[k].sym, sizeof(t.meta[k].sym), "%s", qs[k]);
                t.meta[k].decimals = 2;
            }
            CHECK(st_alerts_armed(&t, now));
            int i, kind, nf = 0, got[ST_MAX][ST_ALERTS] = { { 0 } };
            char title[160], body[400];
            while (st_alert_take(&t, now, &i, &kind, title, sizeof(title), body, sizeof(body)) && nf < 10) {
                got[i][kind]++;
                nf++;
                if (i == 0)
                    CHECK(!strcmp(title, "AAPL at 211.00") && strstr(body, "at or above your alert price 210.00"));
                if (i == 1)
                    CHECK(!strcmp(title, "LHV1T.TL -3.23% today") && strstr(body, "down 3.23% since the last close"));
            }
            CHECK(nf == 2 && got[0][ST_ABOVE] == 1 && got[1][ST_MOVE] == 1);   /* (not AAPL below, not BTC) */
            CHECK(st_alert_fired(&t, 0, ST_ABOVE, now) && !st_alert_fired(&t, 0, ST_BELOW, now) && st_alert_fired(&t, 1, ST_MOVE, now));
            CHECK(st_alert_fired(&t, 1, ST_MOVE, now) && !st_alert_fired(&t, 1, ST_MOVE, now + 3 * 86400));   /* (a move alert is armed again the next day) */
            CHECK(st_alerts_armed(&t, now));                                    /* (AAPL below, BTC above and move wait) */
            t.item[0].above = 215;                                              /* another level arms it again: 211 < 215, nothing */
            CHECK(!st_alert_take(&t, now, &i, &kind, title, sizeof(title), body, sizeof(body)) && !st_alert_fired(&t, 0, ST_ABOVE, now));
            t.spark_mtime[0] = now - 3600;                                      /* old prices count for nothing */
            t.q[0].price = 170;
            CHECK(!st_alert_take(&t, now, &i, &kind, title, sizeof(title), body, sizeof(body)));
            t.spark_mtime[0] = now;
            CHECK(st_alert_take(&t, now, &i, &kind, title, sizeof(title), body, sizeof(body)) && i == 0 && kind == ST_BELOW);
            static struct stocks u;                                             /* another process reads what fired */
            memset(&u, 0, sizeof(u));
            snprintf(u.dir, sizeof(u.dir), "%s", dir);
            snprintf(u.conf, sizeof(u.conf), "%s", t.conf);
            conf_read(&u);
            fired_read(&u);
            CHECK(u.nfired == 2 && st_alert_fired(&u, 0, ST_BELOW, now) && st_alert_fired(&u, 1, ST_MOVE, now));
            char path[600];
            fired_path(&t, path, sizeof(path));
            unlink(path);
            unlink(t.conf);
            rmdir(dir);
        }
    }
#undef CHECK
    return bad;
}
