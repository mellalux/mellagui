/* convert.c - the unit converter's tables, the conversion, the exchange rates and their fetching (see convert.h). */
#include "convert.h"
#include "../src/lang.h"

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

#define F59 (5.0 / 9.0)

static struct cv_unit u_currency[CV_MAX_UNITS];

static struct cv_unit u_length[] = {
    { "mm", "millimetre", 0.001, 0, false },        { "cm", "centimetre", 0.01, 0, false },     { "m", "metre", 1, 0, false },
    { "km", "kilometre", 1000, 0, false },          { "\xc2\xb5m", "micrometre", 1e-6, 0, false },
    { "in", "inch", 0.0254, 0, false },             { "ft", "foot", 0.3048, 0, false },          { "yd", "yard", 0.9144, 0, false },
    { "mi", "mile", 1609.344, 0, false },           { "nmi", N_("nautical mile"), 1852, 0, false },
    { "au", N_("astronomical unit"), 149597870700.0, 0, false }, { "ly", "light-year", 9460730472580800.0, 0, false },
};
static struct cv_unit u_area[] = {
    { "mm\xc2\xb2", N_("square millimetre"), 1e-6, 0, false }, { "cm\xc2\xb2", N_("square centimetre"), 1e-4, 0, false },
    { "m\xc2\xb2", N_("square metre"), 1, 0, false },          { "a", "are", 100, 0, false },               { "ha", "hectare", 1e4, 0, false },
    { "km\xc2\xb2", N_("square kilometre"), 1e6, 0, false },   { "in\xc2\xb2", N_("square inch"), 6.4516e-4, 0, false },
    { "ft\xc2\xb2", N_("square foot"), 0.09290304, 0, false }, { "yd\xc2\xb2", N_("square yard"), 0.83612736, 0, false },
    { "acre", "acre", 4046.8564224, 0, false },            { "mi\xc2\xb2", N_("square mile"), 2589988.110336, 0, false },
};
static struct cv_unit u_volume[] = {
    { "mL", "millilitre", 0.001, 0, false },      { "cL", "centilitre", 0.01, 0, false },     { "dL", "decilitre", 0.1, 0, false },
    { "L", "litre", 1, 0, false },                { "m\xc2\xb3", N_("cubic metre"), 1000, 0, false }, { "cm\xc2\xb3", N_("cubic centimetre"), 0.001, 0, false },
    { "tsp", N_("teaspoon (US)"), 0.00492892159375, 0, false },   { "tbsp", N_("tablespoon (US)"), 0.01478676478125, 0, false },
    { N_("fl oz"), N_("fluid ounce (US)"), 0.0295735295625, 0, false }, { "cup", N_("cup (US)"), 0.2365882365, 0, false },
    { N_("pt US"), N_("pint (US)"), 0.473176473, 0, false },  { N_("qt US"), N_("quart (US)"), 0.946352946, 0, false },
    { N_("gal US"), N_("gallon (US)"), 3.785411784, 0, false }, { N_("pt UK"), N_("pint (UK)"), 0.56826125, 0, false },
    { N_("gal UK"), N_("gallon (UK)"), 4.54609, 0, false },    { "ft\xc2\xb3", N_("cubic foot"), 28.316846592, 0, false },
    { "in\xc2\xb3", N_("cubic inch"), 0.016387064, 0, false },
};
static struct cv_unit u_mass[] = {
    { "mg", "milligram", 1e-6, 0, false },        { "g", "gram", 0.001, 0, false },          { "kg", "kilogram", 1, 0, false },
    { "t", "tonne", 1000, 0, false },             { "ct", "carat", 0.0002, 0, false },       { "oz", "ounce", 0.028349523125, 0, false },
    { "lb", "pound", 0.45359237, 0, false },      { "st", "stone", 6.35029318, 0, false },   { N_("oz t"), N_("troy ounce"), 0.0311034768, 0, false },
    { N_("ton US"), N_("short ton"), 907.18474, 0, false }, { N_("ton UK"), N_("long ton"), 1016.0469088, 0, false },
};
static struct cv_unit u_temp[] = {
    { "\xc2\xb0" "C", N_("degree Celsius"), 1, 273.15, false }, { "\xc2\xb0" "F", N_("degree Fahrenheit"), F59, 459.67 * F59, false },
    { "K", "kelvin", 1, 0, false },                         { "\xc2\xb0" "R", N_("degree Rankine"), F59, 0, false },
};
static struct cv_unit u_speed[] = {
    { "m/s", N_("metre per second"), 1, 0, false },   { "km/h", N_("kilometre per hour"), 1 / 3.6, 0, false },
    { "mph", N_("mile per hour"), 0.44704, 0, false }, { "kn", "knot", 1852.0 / 3600.0, 0, false },
    { "ft/s", N_("foot per second"), 0.3048, 0, false }, { N_("Mach"), N_("speed of sound (sea level)"), 340.29, 0, false },
};
static struct cv_unit u_time[] = {
    { "\xc2\xb5s", "microsecond", 1e-6, 0, false }, { "ms", "millisecond", 0.001, 0, false }, { "s", "second", 1, 0, false },
    { "min", "minute", 60, 0, false },             { "h", "hour", 3600, 0, false },          { "d", "day", 86400, 0, false },
    { "wk", "week", 604800, 0, false },            { "mo", N_("month (average)"), 2629746, 0, false },
    { "yr", N_("year (365.2425 days)"), 31556952, 0, false },
};
static struct cv_unit u_data[] = {
    { "bit", "bit", 0.125, 0, false },            { "B", "byte", 1, 0, false },             { "kB", "kilobyte", 1e3, 0, false },
    { "MB", "megabyte", 1e6, 0, false },          { "GB", "gigabyte", 1e9, 0, false },      { "TB", "terabyte", 1e12, 0, false },
    { "PB", "petabyte", 1e15, 0, false },         { N_("KiB"), "kibibyte", 1024.0, 0, false },  { N_("MiB"), "mebibyte", 1048576.0, 0, false },
    { N_("GiB"), "gibibyte", 1073741824.0, 0, false }, { N_("TiB"), "tebibyte", 1099511627776.0, 0, false },
    { "kbit", "kilobit", 125, 0, false },          { N_("Mbit"), "megabit", 125e3, 0, false },  { N_("Gbit"), "gigabit", 125e6, 0, false },
};
static struct cv_unit u_energy[] = {
    { "J", "joule", 1, 0, false },                { "kJ", "kilojoule", 1e3, 0, false },     { "MJ", "megajoule", 1e6, 0, false },
    { "cal", "calorie", 4.184, 0, false },        { "kcal", "kilocalorie", 4184, 0, false }, { N_("Wh"), "watt-hour", 3600, 0, false },
    { "kWh", "kilowatt-hour", 3.6e6, 0, false },  { "BTU", N_("British thermal unit"), 1055.05585262, 0, false },
    { "eV", "electronvolt", 1.602176634e-19, 0, false }, { N_("ft lbf"), "foot-pound", 1.3558179483314, 0, false },
};
static struct cv_unit u_power[] = {
    { "W", "watt", 1, 0, false },                 { "kW", "kilowatt", 1e3, 0, false },      { "MW", "megawatt", 1e6, 0, false },
    { "hp", N_("horsepower (mechanical)"), 745.69987158227, 0, false }, { "PS", N_("horsepower (metric)"), 735.49875, 0, false },
    { "BTU/h", N_("BTU per hour"), 0.29307107017, 0, false }, { "kcal/h", N_("kilocalorie per hour"), 1.1622222222, 0, false },
};
static struct cv_unit u_pressure[] = {
    { N_("Pa"), "pascal", 1, 0, false },              { "hPa", "hectopascal", 100, 0, false },  { "kPa", "kilopascal", 1e3, 0, false },
    { "MPa", "megapascal", 1e6, 0, false },       { "bar", "bar", 1e5, 0, false },          { "mbar", "millibar", 100, 0, false },
    { "atm", "atmosphere", 101325, 0, false },    { "psi", N_("pound per square inch"), 6894.757293168, 0, false },
    { "mmHg", N_("millimetre of mercury"), 133.322387415, 0, false }, { "inHg", N_("inch of mercury"), 3386.389, 0, false },
};
static struct cv_unit u_angle[] = {
    { "deg", "degree", 1, 0, false },             { "rad", "radian", 180.0 / M_PI, 0, false }, { "grad", "gradian", 0.9, 0, false },
    { "arcmin", N_("minute of arc"), 1.0 / 60, 0, false }, { "arcsec", N_("second of arc"), 1.0 / 3600, 0, false }, { "turn", N_("full turn"), 360, 0, false },
};
static struct cv_unit u_freq[] = {
    { N_("Hz"), "hertz", 1, 0, false },               { "kHz", "kilohertz", 1e3, 0, false },    { "MHz", "megahertz", 1e6, 0, false },
    { "GHz", "gigahertz", 1e9, 0, false },        { "rpm", N_("revolution per minute"), 1.0 / 60, 0, false },
};
static struct cv_unit u_fuel[] = {
    { "L/100km", N_("litres per 100 km"), 100, 0, true }, { "km/L", N_("kilometres per litre"), 1, 0, false },
    { N_("mpg US"), N_("miles per gallon (US)"), 1.609344 / 3.785411784, 0, false }, { N_("mpg UK"), N_("miles per gallon (UK)"), 1.609344 / 4.54609, 0, false },
};

#define CAT(name, arr, f, t) { name, arr, (int)(sizeof(arr) / sizeof(arr[0])), f, t }

struct cv_cat cv_cats[] = {
    { N_("Currency"), u_currency, 0, 0, 0 },
    CAT(N_("Length"), u_length, 3, 8),
    CAT(N_("Area"), u_area, 2, 7),
    CAT(N_("Volume"), u_volume, 3, 12),
    CAT(N_("Mass"), u_mass, 2, 6),
    CAT(N_("Temperature"), u_temp, 0, 1),
    CAT(N_("Speed"), u_speed, 1, 2),
    CAT(N_("Time"), u_time, 4, 3),
    CAT(N_("Data"), u_data, 4, 9),
    CAT(N_("Energy"), u_energy, 4, 1),
    CAT(N_("Power"), u_power, 1, 3),
    CAT(N_("Pressure"), u_pressure, 4, 7),
    CAT(N_("Angle"), u_angle, 0, 1),
    CAT(N_("Frequency"), u_freq, 0, 4),
    CAT(N_("Fuel economy"), u_fuel, 0, 2),
};
const int cv_ncats = (int)(sizeof(cv_cats) / sizeof(cv_cats[0]));

int cv_currency_cat(void)
{
    return 0;
}

int cv_find_cat(const char *name)
{
    for (int i = 0; i < cv_ncats; i++)
        if (!strcmp(cv_cats[i].name, name))
            return i;
    return -1;
}

int cv_find_unit(int cat, const char *sym)
{
    if (cat < 0 || cat >= cv_ncats)
        return -1;
    for (int i = 0; i < cv_cats[cat].n; i++)
        if (!strcmp(cv_cats[cat].units[i].sym, sym))
            return i;
    return -1;
}

bool cv_convert(const struct cv_unit *from, const struct cv_unit *to, double value, double *out)
{
    double base;
    if (from->recip) {
        if (value == 0)
            return false;
        base = from->factor / value;
    } else {
        base = value * from->factor + from->offset;
    }
    double r;
    if (to->recip) {
        if (base == 0)
            return false;
        r = to->factor / base;
    } else {
        if (to->factor == 0)
            return false;
        r = (base - to->offset) / to->factor;
    }
    if (from == to)
        r = value;                                      /* (no rounding on the way) */
    if (!isfinite(r))
        return false;
    *out = r;
    return true;
}

void cv_format(int cat, const struct cv_unit *u, double v, char *out, size_t n)
{
    if (v == 0)
        v = 0;                                          /* no "-0" */
    double a = fabs(v);
    if (cat == cv_currency_cat() && cv_is_crypto(u->sym))
        snprintf(out, n, "%.8g", v);
    else if (cat == cv_currency_cat() && a >= 1 && a < 1e15)
        snprintf(out, n, "%.2f", v);
    else if (cat == cv_currency_cat())
        snprintf(out, n, "%.4g", v);
    else
        snprintf(out, n, "%.10g", v);
}

/* ---- exchange rates ------------------------------------------------------------------------------------------------------- */

static const struct { const char *code, *name; } NAMES[] = {
    { "EUR", N_("Euro") },             { "USD", N_("US dollar") },          { "JPY", N_("Japanese yen") },       { "BGN", N_("Bulgarian lev") },
    { "CZK", N_("Czech koruna") },     { "DKK", N_("Danish krone") },       { "GBP", N_("Pound sterling") },     { "HUF", N_("Hungarian forint") },
    { "PLN", N_("Polish zloty") },     { "RON", N_("Romanian leu") },       { "SEK", N_("Swedish krona") },      { "CHF", N_("Swiss franc") },
    { "ISK", N_("Icelandic krona") },  { "NOK", N_("Norwegian krone") },    { "TRY", N_("Turkish lira") },       { "AUD", N_("Australian dollar") },
    { "BRL", N_("Brazilian real") },   { "CAD", N_("Canadian dollar") },    { "CNY", N_("Chinese yuan") },       { "HKD", N_("Hong Kong dollar") },
    { "IDR", N_("Indonesian rupiah") }, { "ILS", N_("Israeli shekel") },    { "INR", N_("Indian rupee") },       { "KRW", N_("South Korean won") },
    { "MXN", N_("Mexican peso") },     { "MYR", N_("Malaysian ringgit") },  { "NZD", N_("New Zealand dollar") }, { "PHP", N_("Philippine peso") },
    { "SGD", N_("Singapore dollar") }, { "THB", N_("Thai baht") },          { "ZAR", N_("South African rand") }, { "RUB", N_("Russian rouble") },
    { "HRK", N_("Croatian kuna") },    { "BTC", N_("Bitcoin") },            { "ETH", N_("Ether") },
};

static const struct { const char *id, *code; } CRYPTO[] = { { "bitcoin", "BTC" }, { "ethereum", "ETH" } };
#define N_CRYPTO ((int)(sizeof(CRYPTO) / sizeof(CRYPTO[0])))

const char *cv_currency_name(const char *code)
{
    for (size_t i = 0; i < sizeof(NAMES) / sizeof(NAMES[0]); i++)
        if (!strcmp(NAMES[i].code, code))
            return NAMES[i].name;
    return "";
}

bool cv_is_crypto(const char *code)
{
    for (int i = 0; i < N_CRYPTO; i++)
        if (!strcmp(CRYPTO[i].code, code))
            return true;
    return false;
}

static int rate_index(const struct cv_rates *r, const char *code)
{
    for (int i = 0; i < r->n; i++)
        if (!strcmp(r->code[i], code))
            return i;
    return -1;
}

static void rate_set(struct cv_rates *r, const char *code, double per_eur)
{
    if (!isfinite(per_eur) || per_eur <= 0 || strlen(code) < 3 || strlen(code) >= sizeof(r->code[0]))
        return;
    int i = rate_index(r, code);
    if (i < 0) {
        if (r->n >= CV_MAX_RATES)
            return;
        i = r->n++;
        snprintf(r->code[i], sizeof(r->code[i]), "%s", code);
    }
    r->per_eur[i] = per_eur;
}

/* The value of an XML attribute in quotes: name=' or name=" at p; copies it into out and returns the end, NULL when it is not that. */
static const char *attr_value(const char *p, char *out, size_t n)
{
    char q = *p;
    if (q != '\'' && q != '"')
        return NULL;
    const char *e = strchr(p + 1, q);
    if (!e || (size_t)(e - p - 1) >= n)
        return NULL;
    memcpy(out, p + 1, (size_t)(e - p - 1));
    out[e - p - 1] = 0;
    return e + 1;
}

bool cv_rates_parse(struct cv_rates *r, const char *text)
{
    int before = r->n;
    bool any = false;
    const char *t = strstr(text, "time=");                         /* the ECB: <Cube time='2026-12-09'> <Cube currency='USD' rate='1.0823'/> ... */
    char val[32];
    if (t && attr_value(t + 5, val, sizeof(val)) && strlen(val) == 10)
        snprintf(r->date, sizeof(r->date), "%s", val);
    for (const char *p = strstr(text, "currency="); p; p = strstr(p + 1, "currency=")) {
        char code[8];
        if (!attr_value(p + 9, code, sizeof(code)) || strlen(code) != 3)
            continue;
        const char *end = strchr(p, '>');
        const char *rp = strstr(p, "rate=");
        if (!rp || (end && rp > end) || !attr_value(rp + 5, val, sizeof(val)))
            continue;
        char *e;
        double v = strtod(val, &e);
        if (e != val && !*e && v > 0) {
            rate_set(r, code, v);
            any = true;
        }
    }
    for (int i = 0; i < N_CRYPTO; i++) {                           /* CoinGecko: {"bitcoin":{"eur":81234.5},"ethereum":{"eur":3000}} */
        char key[32];
        snprintf(key, sizeof(key), "\"%s\"", CRYPTO[i].id);
        const char *p = strstr(text, key);
        const char *e = p ? strstr(p, "\"eur\"") : NULL;
        const char *close = p ? strchr(p, '}') : NULL;
        if (!e || (close && e > close))
            continue;
        e = strchr(e + 5, ':');
        if (!e)
            continue;
        char *end;
        double price = strtod(e + 1, &end);
        if (end != e + 1 && price > 0) {
            rate_set(r, CRYPTO[i].code, 1.0 / price);
            any = true;
        }
    }
    return any || r->n > before;
}

static bool cache_path(char *out, size_t n, bool make_dirs)
{
    const char *xdg = getenv("XDG_CACHE_HOME"), *home = getenv("HOME");
    char dir[900];
    if (xdg && *xdg)
        snprintf(dir, sizeof(dir), "%s/mellagui", xdg);
    else if (home && *home)
        snprintf(dir, sizeof(dir), "%s/.cache/mellagui", home);
    else
        return false;
    if (make_dirs) {
        for (char *p = dir + 1; *p; p++) {
            if (*p != '/')
                continue;
            *p = 0;
            mkdir(dir, 0755);
            *p = '/';
        }
        mkdir(dir, 0755);
    }
    int w = snprintf(out, n, "%s/rates.txt", dir);
    return w > 0 && (size_t)w < n;
}

bool cv_rates_load(struct cv_rates *r)
{
    char path[1024], line[128];
    if (!cache_path(path, sizeof(path), false))
        return false;
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    struct cv_rates t = { 0 };
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (line[0] == '#' || !eq)
            continue;
        *eq = 0;
        if (!strcmp(line, "date"))
            snprintf(t.date, sizeof(t.date), "%s", eq + 1);
        else if (!strcmp(line, "fetched"))
            t.fetched = (time_t)strtoll(eq + 1, NULL, 10);
        else
            rate_set(&t, line, strtod(eq + 1, NULL));
    }
    fclose(f);
    if (t.n == 0)
        return false;
    *r = t;
    return true;
}

bool cv_rates_save(const struct cv_rates *r)
{
    char path[1024], tmp[1100];
    if (!cache_path(path, sizeof(path), true))
        return false;
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-calc: exchange rates (one euro buys), written by the program itself\ndate=%s\nfetched=%lld\n", r->date, (long long)r->fetched);
    for (int i = 0; i < r->n; i++)
        fprintf(f, "%s=%.12g\n", r->code[i], r->per_eur[i]);
    if (fclose(f) != 0 || rename(tmp, path) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static void add_currency(int *n, const char *code, double per_eur)
{
    if (*n >= CV_MAX_UNITS)
        return;
    struct cv_unit *u = &u_currency[(*n)++];
    snprintf(u->sym, sizeof(u->sym), "%s", code);
    snprintf(u->name, sizeof(u->name), "%s", cv_currency_name(code));
    u->factor = 1.0 / per_eur;                                     /* euros for one */
    u->offset = 0;
    u->recip = false;
}

void cv_rates_apply(const struct cv_rates *r)
{
    struct cv_cat *c = &cv_cats[cv_currency_cat()];
    int n = 0;
    add_currency(&n, "EUR", 1);
    for (int pass = 0; pass < 2; pass++)                           /* the money first, then the crypto */
        for (int i = 0; i < r->n; i++)
            if (strcmp(r->code[i], "EUR") && cv_is_crypto(r->code[i]) == (pass == 1))
                add_currency(&n, r->code[i], r->per_eur[i]);
    c->n = n;
    c->def_from = 0;
    int usd = cv_find_unit(cv_currency_cat(), "USD");
    c->def_to = usd >= 0 ? usd : n > 1 ? 1 : 0;
}

/* ---- fetching ------------------------------------------------------------------------------------------------------------- */

#define ECB_URL "https://www.ecb.europa.eu/stats/eurofxref/eurofxref-daily.xml"
#define GECKO_URL "https://api.coingecko.com/api/v3/simple/price?ids=bitcoin,ethereum&vs_currencies=eur"
#define FETCH_MAX (1u << 20)
#define FETCH_LIMIT_S 40

bool cv_fetch_start(struct cv_fetch *f)
{
    if (f->pid > 0)
        return true;
    const char *curl = getenv("MELLAGUI_CURL"), *urls = getenv("MELLAGUI_RATES_URLS");
    const char *argv[24];
    char list[2048];
    int n = 0;
    argv[n++] = curl && *curl ? curl : "curl";
    argv[n++] = "-q";
    argv[n++] = "-sS";
    argv[n++] = "-L";
    argv[n++] = "--max-time";
    argv[n++] = "20";
    argv[n++] = "-A";
    argv[n++] = "mellagui-calc";
    if (urls && *urls) {
        snprintf(list, sizeof(list), "%s", urls);
        for (char *save = NULL, *u = strtok_r(list, " \t", &save); u && n < 22; u = strtok_r(NULL, " \t", &save))
            argv[n++] = u;
    } else {
        argv[n++] = ECB_URL;
        argv[n++] = GECKO_URL;
    }
    argv[n] = NULL;
    int out[2];
    if (pipe2(out, O_CLOEXEC) < 0)
        return false;
    pid_t parent = getpid();
    pid_t pid = fork();
    if (pid < 0) {
        close(out[0]);
        close(out[1]);
        return false;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGKILL);
        if (getppid() != parent)
            _exit(1);
        int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (nul >= 0)
            dup2(nul, 0);
        dup2(out[1], 1);
        dup2(out[1], 2);
        signal(SIGPIPE, SIG_DFL);
        execvp(argv[0], (char *const *)argv);
        const char *no = tr("curl: could not be started (is it installed?)\n");
        if (write(1, no, strlen(no)) < 0) {}
        _exit(127);
    }
    close(out[1]);
    fcntl(out[0], F_SETFL, O_NONBLOCK);
    f->pid = pid;
    f->fd = out[0];
    f->len = 0;
    f->started = time(NULL);
    return true;
}

void cv_fetch_stop(struct cv_fetch *f)
{
    if (f->fd >= 0 && f->pid > 0)
        close(f->fd);
    f->fd = -1;
    if (f->pid > 0) {
        kill(f->pid, SIGKILL);
        waitpid(f->pid, NULL, 0);
    }
    f->pid = 0;
    free(f->buf);
    f->buf = NULL;
    f->len = f->cap = 0;
}

bool cv_fetch_poll(struct cv_fetch *f, struct cv_rates *r, bool *ok, char *err, size_t en)
{
    *ok = false;
    if (f->pid <= 0)
        return false;
    for (;;) {
        if (f->len + 4097 > f->cap) {
            size_t cap = f->cap ? f->cap * 2 : 16384;
            char *b = cap <= FETCH_MAX ? realloc(f->buf, cap) : NULL;
            if (!b)
                break;                                             /* far too long: what there is is read below */
            f->buf = b;
            f->cap = cap;
        }
        ssize_t k = read(f->fd, f->buf + f->len, f->cap - f->len - 1);
        if (k > 0) {
            f->len += (size_t)k;
            continue;
        }
        if (k < 0 && errno == EINTR)
            continue;
        if (k < 0 && errno == EAGAIN) {
            if (time(NULL) - f->started < FETCH_LIMIT_S)
                return false;
            snprintf(err, en, "%s", tr("The rates took too long to come"));
            cv_fetch_stop(f);
            return true;
        }
        break;                                                     /* the end */
    }
    if (f->buf)
        f->buf[f->len] = 0;
    close(f->fd);
    f->fd = -1;
    int st = 0;
    waitpid(f->pid, &st, 0);                                       /* (it has closed its output: it is ending) */
    f->pid = 0;
    struct cv_rates t = { 0 };
    if (f->buf && cv_rates_parse(&t, f->buf)) {
        for (int i = 0; i < r->n; i++)                             /* what did not come this time stays as it was */
            if (rate_index(&t, r->code[i]) < 0)
                rate_set(&t, r->code[i], r->per_eur[i]);
        if (!t.date[0])
            snprintf(t.date, sizeof(t.date), "%s", r->date);
        t.fetched = time(NULL);
        *r = t;
        *ok = true;
        err[0] = 0;
    } else {
        const char *c = f->buf ? strstr(f->buf, "curl:") : NULL;
        if (c) {
            size_t l = strcspn(c, "\r\n");
            snprintf(err, en, "%.*s", (int)(l < 120 ? l : 120), c);
        } else {
            snprintf(err, en, "%s", tr("No rates in the answer"));
        }
    }
    free(f->buf);
    f->buf = NULL;
    f->len = f->cap = 0;
    return true;
}
