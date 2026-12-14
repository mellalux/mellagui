/* The equalizer of the whole computer: the state, the presets, the curve, and the PipeWire filter process (eq.h). */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "eq.h"

const int eq_freq[EQ_BANDS] = { 31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };

#define BAND_Q 1.41                     /* about an octave wide: ten bands of a graphic equalizer */
#define SHELF_Q 0.707
#define RATE 48000.0
#define NODE_NAME "mellagui_eq"

static const struct { const char *name; double g[EQ_BANDS]; } builtin[] = {
    { "Flat",             {  0,  0,  0,  0,  0,  0,  0,  0,  0,  0 } },
    { "Bass boost",       {  6,  5,  4,  2,  1,  0,  0,  0,  0,  0 } },
    { "Bass reducer",     { -6, -5, -4, -2, -1,  0,  0,  0,  0,  0 } },
    { "Treble boost",     {  0,  0,  0,  0,  0,  1,  2,  4,  5,  6 } },
    { "Treble reducer",   {  0,  0,  0,  0,  0, -1, -2, -4, -5, -6 } },
    { "Vocal",            { -3, -3, -2,  1,  4,  4,  3,  1,  0, -1 } },
    { "Spoken word",      { -4, -3, -1,  1,  3,  4,  4,  3,  1, -1 } },
    { "Rock",             {  5,  4,  3,  1, -1, -1,  1,  3,  4,  5 } },
    { "Pop",              { -1,  1,  3,  4,  3,  0, -1, -1,  1,  2 } },
    { "Jazz",             {  3,  2,  1,  2, -2, -2,  0,  1,  2,  3 } },
    { "Classical",        {  4,  3,  2,  2, -1, -1,  0,  2,  3,  4 } },
    { "Electronic",       {  5,  4,  1,  0, -2,  2,  1,  1,  4,  5 } },
    { "Hip-hop",          {  5,  4,  1,  3, -1, -1,  1, -1,  2,  3 } },
    { "Dance",            {  6,  5,  3,  0,  1,  3,  4,  3,  1,  0 } },
    { "Loudness",         {  5,  3,  0,  0, -1,  0,  0, -1,  3,  5 } },
    { "Small speakers",   {  3,  4,  4,  3,  2,  0, -1, -1,  0,  0 } },
    { "Headphones",       {  2,  3,  2,  1,  0, -1,  0,  2,  3,  2 } },
};
#define NBUILTIN ((int)(sizeof(builtin) / sizeof(builtin[0])))

/* ================================================================ files ================================================================ */

static void conf_dir(char *out, size_t n)
{
    const char *x = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    if (x && *x)
        snprintf(out, n, "%.3000s/mellagui", x);
    else
        snprintf(out, n, "%.3000s/.config/mellagui", home ? home : "/tmp");
}

static void runtime_file(const char *name, char *out, size_t n)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, n, "%.3000s/%s", rt && *rt ? rt : "/tmp", name);
}

static void make_dirs(const char *path)
{
    char p[PATH_MAX];
    snprintf(p, sizeof(p), "%s", path);
    for (char *s = p + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0700);
            *s = '/';
        }
    mkdir(p, 0700);
}

static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

void eq_default(struct eq *e)
{
    memset(e, 0, sizeof(*e));
    e->noclip = true;
    e->width = 100;
    e->spin = 1;
    snprintf(e->preset, sizeof(e->preset), "Flat");
}

static void parse_gains(const char *v, double g[EQ_BANDS])
{
    char *end;
    for (int i = 0; i < EQ_BANDS; i++) {
        double d = strtod(v, &end);
        if (end == v)
            break;
        g[i] = clampd(d, -EQ_MAX_DB, EQ_MAX_DB);
        v = end;
    }
}

bool eq_load(struct eq *e)
{
    eq_default(e);
    char d[PATH_MAX - 64], path[PATH_MAX];
    conf_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/equalizer.conf", d);
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#')
            continue;
        *eq = 0;
        char *k = line, *v = eq + 1;
        while (*v == ' ')
            v++;
        for (char *t = eq - 1; t >= k && *t == ' '; t--)
            *t = 0;
        if (!strcmp(k, "enabled"))
            e->enabled = !strcmp(v, "yes");
        else if (!strcmp(k, "noclip"))
            e->noclip = strcmp(v, "no") != 0;
        else if (!strcmp(k, "preamp"))
            e->preamp = clampd(atof(v), -EQ_MAX_DB, EQ_MAX_DB);
        else if (!strcmp(k, "balance"))
            e->balance = (int)clampd(atof(v), -100, 100);
        else if (!strcmp(k, "colors"))
            e->colors = !strcmp(v, "theme") ? 1 : !strcmp(v, "screen") ? 2 : !strcmp(v, "silver") ? 3 : !strcmp(v, "gold") ? 4 : 0;
        else if (!strcmp(k, "spin"))
            e->spin = !strcmp(v, "slow") ? 0 : !strcmp(v, "fast") ? 2 : 1;
        else if (!strcmp(k, "disco"))
            e->disco = !strcmp(v, "yes");
        else if (!strcmp(k, "width"))
            e->width = (int)clampd(atof(v), 0, 200);
        else if (!strcmp(k, "mono"))
            e->mono = !strcmp(v, "yes");
        else if (!strcmp(k, "gains"))
            parse_gains(v, e->gain);
        else if (!strcmp(k, "preset"))
            snprintf(e->preset, sizeof(e->preset), "%s", v);
    }
    fclose(f);
    return true;
}

bool eq_save(const struct eq *e)
{
    char d[PATH_MAX - 64], path[PATH_MAX], tmp[PATH_MAX + 8];
    conf_dir(d, sizeof(d));
    make_dirs(d);
    snprintf(path, sizeof(path), "%s/equalizer.conf", d);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-equalizer\nenabled = %s\nnoclip = %s\npreamp = %.2f\ngains =", e->enabled ? "yes" : "no", e->noclip ? "yes" : "no", e->preamp);
    for (int i = 0; i < EQ_BANDS; i++)
        fprintf(f, " %.2f", e->gain[i]);
    fprintf(f, "\nbalance = %d\nwidth = %d\nmono = %s\ndisco = %s\nspin = %s\ncolors = %s\npreset = %s\n", e->balance, e->width, e->mono ? "yes" : "no", e->disco ? "yes" : "no",
            e->spin == 0 ? "slow" : e->spin == 2 ? "fast" : "normal", e->colors == 1 ? "theme" : e->colors == 2 ? "screen" : e->colors == 3 ? "silver" : e->colors == 4 ? "gold" : "equalizer", e->preset);
    if (fclose(f) != 0) {
        unlink(tmp);
        return false;
    }
    return rename(tmp, path) == 0;
}

long long eq_conf_stamp(void)
{
    char d[PATH_MAX - 64], path[PATH_MAX];
    conf_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/equalizer.conf", d);
    struct stat st;
    if (stat(path, &st) < 0)
        return 0;
    return ((long long)st.st_mtim.tv_sec * 1000000000LL + st.st_mtim.tv_nsec) * 2 + (st.st_size & 1);
}

/* ================================================================ presets ================================================================ */

int eq_builtin_count(void) { return NBUILTIN; }
const char *eq_builtin_name(int i) { return i >= 0 && i < NBUILTIN ? builtin[i].name : ""; }

static void user_dir(char *out, size_t n)
{
    char d[PATH_MAX - 64];
    conf_dir(d, sizeof(d));
    snprintf(out, n, "%.3900s/equalizer", d);
}

static bool user_read(const char *name, double gain[EQ_BANDS], double *preamp)
{
    char d[PATH_MAX - 128], path[PATH_MAX];
    user_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/%.100s.eq", d, name);
    FILE *f = fopen(path, "r");
    if (!f)
        return false;
    char line[512];
    double p = 0;
    for (int i = 0; i < EQ_BANDS; i++)
        gain[i] = 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "preamp =", 8))
            p = clampd(atof(line + 8), -EQ_MAX_DB, EQ_MAX_DB);
        else if (!strncmp(line, "gains =", 7))
            parse_gains(line + 7, gain);
    }
    fclose(f);
    if (preamp)
        *preamp = p;
    return true;
}

bool eq_preset_find(const char *name, double gain[EQ_BANDS], double *preamp, bool *user)
{
    if (!name || !*name)
        return false;
    for (int i = 0; i < NBUILTIN; i++)
        if (!strcasecmp(builtin[i].name, name)) {
            if (gain)
                memcpy(gain, builtin[i].g, sizeof(builtin[i].g));
            if (preamp)
                *preamp = 0;
            if (user)
                *user = false;
            return true;
        }
    double g[EQ_BANDS], p = 0;
    char names[EQ_USER_MAX][EQ_NAME];
    int have = strchr(name, '/') ? 0 : eq_user_list(names, EQ_USER_MAX);
    const char *exact = NULL;                                           /* (the file is named as it was saved: find it whatever the case) */
    for (int i = 0; i < have && !exact; i++)
        if (!strcasecmp(names[i], name))
            exact = names[i];
    if (!exact || !user_read(exact, g, &p))
        return false;
    if (gain)
        memcpy(gain, g, sizeof(g));
    if (preamp)
        *preamp = p;
    if (user)
        *user = true;
    return true;
}

static int cmp_name(const void *a, const void *b) { return strcasecmp((const char *)a, (const char *)b); }

int eq_user_list(char names[][EQ_NAME], int max)
{
    char d[PATH_MAX];
    user_dir(d, sizeof(d));
    DIR *dir = opendir(d);
    int n = 0;
    struct dirent *de;
    while (dir && (de = readdir(dir)) && n < max) {
        size_t l = strlen(de->d_name);
        if (de->d_name[0] == '.' || l < 4 || strcmp(de->d_name + l - 3, ".eq") || l - 3 >= EQ_NAME)
            continue;
        snprintf(names[n], EQ_NAME, "%.*s", (int)(l - 3), de->d_name);
        n++;
    }
    if (dir)
        closedir(dir);
    qsort(names, (size_t)n, EQ_NAME, cmp_name);
    return n;
}

static void clean_name(const char *in, char *out, size_t n)
{
    size_t k = 0;
    while (*in == ' ')
        in++;
    for (; *in && k + 1 < n && k < 40; in++) {
        unsigned char c = (unsigned char)*in;
        if (c < 32 || c == 127)
            continue;
        out[k++] = c == '/' || c == '\\' ? '-' : (char)c;
    }
    while (k > 0 && out[k - 1] == ' ')
        k--;
    out[k] = 0;
    while (out[0] == '.')
        memmove(out, out + 1, strlen(out));
}

bool eq_user_save(const char *name, const double gain[EQ_BANDS], double preamp, char *clean, char *err, size_t errsz)
{
    char nm[EQ_NAME];
    clean_name(name ? name : "", nm, sizeof(nm));
    if (!nm[0]) {
        snprintf(err, errsz, "Give the preset a name");
        return false;
    }
    for (int i = 0; i < NBUILTIN; i++)
        if (!strcasecmp(builtin[i].name, nm)) {
            snprintf(err, errsz, "%s is a built-in preset: choose another name", builtin[i].name);
            return false;
        }
    char names[EQ_USER_MAX][EQ_NAME];
    int have = eq_user_list(names, EQ_USER_MAX);
    bool known = false;
    for (int i = 0; i < have; i++)
        known |= !strcasecmp(names[i], nm);
    if (!known && have >= EQ_USER_MAX) {
        snprintf(err, errsz, "There are %d presets already: delete one first", EQ_USER_MAX);
        return false;
    }
    char d[PATH_MAX - 128], path[PATH_MAX], tmp[PATH_MAX + 8];
    user_dir(d, sizeof(d));
    make_dirs(d);
    snprintf(path, sizeof(path), "%s/%s.eq", d, nm);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) {
        snprintf(err, errsz, "Cannot write %s", path);
        return false;
    }
    fprintf(f, "preamp = %.2f\ngains =", preamp);
    for (int i = 0; i < EQ_BANDS; i++)
        fprintf(f, " %.2f", gain[i]);
    fprintf(f, "\n");
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        snprintf(err, errsz, "Cannot write %s", path);
        return false;
    }
    if (clean)
        snprintf(clean, EQ_NAME, "%s", nm);
    return true;
}

bool eq_user_delete(const char *name)
{
    char d[PATH_MAX - 128], path[PATH_MAX];
    if (!name || !*name || strchr(name, '/'))
        return false;
    user_dir(d, sizeof(d));
    snprintf(path, sizeof(path), "%s/%.100s.eq", d, name);
    return unlink(path) == 0;
}

bool eq_matches_preset(const struct eq *e)
{
    double g[EQ_BANDS], p = 0;
    if (!eq_preset_find(e->preset, g, &p, NULL))
        return false;
    if (fabs(p - e->preamp) > 0.01)
        return false;
    for (int i = 0; i < EQ_BANDS; i++)
        if (fabs(g[i] - e->gain[i]) > 0.01)
            return false;
    return true;
}

/* ================================================================ the curve ================================================================ */

/* the response of one band at hz: the biquad of the audio EQ cookbook (what PipeWire's builtin bq_* filters are), in dB */
static double band_db(int band, double gain_db, double hz)
{
    if (fabs(gain_db) < 1e-6)
        return 0;
    double f0 = eq_freq[band], A = pow(10.0, gain_db / 40.0), w0 = 2 * M_PI * f0 / RATE, c = cos(w0), s = sin(w0);
    double b0, b1, b2, a0, a1, a2;
    if (band == 0 || band == EQ_BANDS - 1) {
        double al = s / (2 * SHELF_Q), t = 2 * sqrt(A) * al;
        if (band == 0) {
            b0 = A * ((A + 1) - (A - 1) * c + t);
            b1 = 2 * A * ((A - 1) - (A + 1) * c);
            b2 = A * ((A + 1) - (A - 1) * c - t);
            a0 = (A + 1) + (A - 1) * c + t;
            a1 = -2 * ((A - 1) + (A + 1) * c);
            a2 = (A + 1) + (A - 1) * c - t;
        } else {
            b0 = A * ((A + 1) + (A - 1) * c + t);
            b1 = -2 * A * ((A - 1) + (A + 1) * c);
            b2 = A * ((A + 1) + (A - 1) * c - t);
            a0 = (A + 1) - (A - 1) * c + t;
            a1 = 2 * ((A - 1) - (A + 1) * c);
            a2 = (A + 1) - (A - 1) * c - t;
        }
    } else {
        double al = s / (2 * BAND_Q);
        b0 = 1 + al * A;
        b1 = -2 * c;
        b2 = 1 - al * A;
        a0 = 1 + al / A;
        a1 = -2 * c;
        a2 = 1 - al / A;
    }
    double w = 2 * M_PI * hz / RATE, cw = cos(w), sw = sin(w), c2 = cos(2 * w), s2 = sin(2 * w);
    double nr = b0 + b1 * cw + b2 * c2, ni = -(b1 * sw + b2 * s2);
    double dr = a0 + a1 * cw + a2 * c2, di = -(a1 * sw + a2 * s2);
    double num = nr * nr + ni * ni, den = dr * dr + di * di;
    return 10.0 * log10(num / den);
}

double eq_response_db(const struct eq *e, double hz)
{
    double db = 0;
    for (int i = 0; i < EQ_BANDS; i++)
        db += band_db(i, e->gain[i], hz);
    return db;
}

double eq_peak_db(const struct eq *e)
{
    double peak = 0;
    for (int i = 0; i <= 240; i++) {
        double hz = 20.0 * pow(1000.0, i / 240.0);                  /* 20 Hz .. 20 kHz */
        double db = eq_response_db(e, hz);
        if (db > peak)
            peak = db;
    }
    return peak;
}

void eq_balance_gains(const struct eq *e, double *left, double *right)
{
    double b = clampd(e->balance, -100, 100) / 100.0;
    *left = b > 0 ? 1.0 - b : 1.0;                                      /* towards the right: the left one is turned down */
    *right = b < 0 ? 1.0 + b : 1.0;
}

double eq_width_factor(const struct eq *e)
{
    return e->mono ? 0.0 : clampd(e->width, 0, 200) / 100.0;
}

double eq_effective_preamp(const struct eq *e)
{
    return e->preamp - (e->noclip ? eq_peak_db(e) : 0);
}

/* ================================================================ the filter process ================================================================ */

static const char *prog_name(const char *env, const char *dflt)
{
    const char *v = getenv(env);
    if (v && *v)
        return strcmp(v, "none") ? v : NULL;
    return dflt;
}

static bool find_exec(const char *name, char *out, size_t n)
{
    if (!name)
        return false;
    if (strchr(name, '/')) {
        if (access(name, X_OK) != 0)
            return false;
        snprintf(out, n, "%s", name);
        return true;
    }
    const char *path = getenv("PATH");
    if (!path)
        path = "/usr/local/bin:/usr/bin:/bin";
    char buf[PATH_MAX];
    while (*path) {
        size_t l = strcspn(path, ":");
        snprintf(buf, sizeof(buf), "%.*s/%s", (int)l, path, name);
        if (access(buf, X_OK) == 0) {
            snprintf(out, n, "%s", buf);
            return true;
        }
        path += l + (path[l] ? 1 : 0);
    }
    return false;
}

bool eq_engine_available(char *why, size_t n)
{
    char p[PATH_MAX];
    if (!find_exec(prog_name("MELLAGUI_PIPEWIRE", "pipewire"), p, sizeof(p))) {
        snprintf(why, n, "The equalizer needs PipeWire (pipewire is not installed)");
        return false;
    }
    if (!find_exec(prog_name("MELLAGUI_PWCLI", "pw-cli"), p, sizeof(p))) {
        snprintf(why, n, "The equalizer needs pw-cli (it comes with PipeWire)");
        return false;
    }
    return true;
}

static pid_t g_engine_child;            /* the filter process this program started (to reap it) */
static pid_t g_apply;                   /* the pw-cli that runs */
static bool g_pending;                  /* newer values wait for it */
static struct eq g_last;
static int g_node, g_sent, g_fails;
static int64_t g_lookup_ms;

static int64_t mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

int eq_engine_pid(void)
{
    char path[PATH_MAX];
    runtime_file("mellagui-eq.pid", path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1)
        pid = 0;
    fclose(f);
    if (pid <= 1)
        return 0;
    char cmd[PATH_MAX];
    snprintf(cmd, sizeof(cmd), "/proc/%d/cmdline", pid);
    f = fopen(cmd, "r");
    if (!f)
        return 0;
    char buf[4096];
    size_t k = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    for (size_t i = 0; i < k; i++)
        if (!buf[i])
            buf[i] = ' ';
    buf[k] = 0;
    return strstr(buf, "mellagui-eq.conf") ? pid : 0;
}

bool eq_conf_write(const struct eq *e, const char *path)
{
    char def[PATH_MAX], tmp[PATH_MAX + 8];
    if (!path) {
        runtime_file("mellagui-eq.conf", def, sizeof(def));
        path = def;
    }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    double pre = pow(10.0, eq_effective_preamp(e) / 20.0), bl, br;
    eq_balance_gains(e, &bl, &br);
    double wf = eq_width_factor(e);
    fprintf(f,
            "# written by mellagui-equalizer: the filter that the equalizer is (pipewire -c this file)\n"
            "context.properties = { log.level = 2 }\n"
            "context.spa-libs = { audio.convert.* = audioconvert/libspa-audioconvert support.* = support/libspa-support }\n"
            "context.modules = [\n"
            "  { name = libpipewire-module-rt args = { nice.level = -11 } flags = [ ifexists nofail ] }\n"
            "  { name = libpipewire-module-protocol-native }\n"
            "  { name = libpipewire-module-client-node }\n"
            "  { name = libpipewire-module-adapter }\n"
            "  { name = libpipewire-module-filter-chain\n"
            "    args = {\n"
            "      node.description = \"MellaGUI Equalizer\"\n"
            "      media.name = \"MellaGUI Equalizer\"\n"
            "      filter.graph = {\n"
            "        nodes = [\n"
            "          { type = builtin name = cpL label = copy }\n"
            "          { type = builtin name = cpR label = copy }\n"
            "          { type = builtin name = invR label = invert }\n"
            "          { type = builtin name = invS label = invert }\n"
            "          { type = builtin name = mid label = mixer control = { \"Gain 1\" = 0.5 \"Gain 2\" = 0.5 } }\n"
            "          { type = builtin name = side label = mixer control = { \"Gain 1\" = 0.5 \"Gain 2\" = 0.5 } }\n"
            "          { type = builtin name = mixL label = mixer control = { \"Gain 1\" = 1.0 \"Gain 2\" = %.3f } }\n"
            "          { type = builtin name = mixR label = mixer control = { \"Gain 1\" = 1.0 \"Gain 2\" = %.3f } }\n"
            "          { type = builtin name = preL label = linear control = { \"Mult\" = %.6f \"Add\" = 0.0 } }\n"
            "          { type = builtin name = preR label = linear control = { \"Mult\" = %.6f \"Add\" = 0.0 } }\n",
            wf, wf, pre * bl, pre * br);
    for (int i = 0; i < EQ_BANDS; i++) {
        const char *label = i == 0 ? "bq_lowshelf" : i == EQ_BANDS - 1 ? "bq_highshelf" : "bq_peaking";
        double q = i == 0 || i == EQ_BANDS - 1 ? SHELF_Q : BAND_Q;
        for (int ch = 0; ch < 2; ch++)
            fprintf(f, "          { type = builtin name = eq%c_%d label = %s control = { \"Freq\" = %d.0 \"Q\" = %.3f \"Gain\" = %.2f } }\n", ch ? 'R' : 'L', i + 1,
                    label, eq_freq[i], q, e->gain[i]);
    }
    fprintf(f, "        ]\n        links = [\n"
               "          { output = \"cpR:Out\" input = \"invR:In\" }\n"                /* M = (L + R) / 2, S = (L - R) / 2 */
               "          { output = \"cpL:Out\" input = \"mid:In 1\" }\n"
               "          { output = \"cpR:Out\" input = \"mid:In 2\" }\n"
               "          { output = \"cpL:Out\" input = \"side:In 1\" }\n"
               "          { output = \"invR:Out\" input = \"side:In 2\" }\n"
               "          { output = \"side:Out\" input = \"invS:In\" }\n"                /* L = M + w S, R = M - w S */
               "          { output = \"mid:Out\" input = \"mixL:In 1\" }\n"
               "          { output = \"side:Out\" input = \"mixL:In 2\" }\n"
               "          { output = \"mid:Out\" input = \"mixR:In 1\" }\n"
               "          { output = \"invS:Out\" input = \"mixR:In 2\" }\n"
               "          { output = \"mixL:Out\" input = \"preL:In\" }\n"
               "          { output = \"mixR:Out\" input = \"preR:In\" }\n");
    for (int ch = 0; ch < 2; ch++) {
        char c = ch ? 'R' : 'L';
        fprintf(f, "          { output = \"pre%c:Out\" input = \"eq%c_1:In\" }\n", c, c);
        for (int i = 1; i < EQ_BANDS; i++)
            fprintf(f, "          { output = \"eq%c_%d:Out\" input = \"eq%c_%d:In\" }\n", c, i, c, i + 1);
    }
    fprintf(f,
            "        ]\n"
            "        inputs = [ \"cpL:In\" \"cpR:In\" ]\n"
            "        outputs = [ \"eqL_%d:Out\" \"eqR_%d:Out\" ]\n"
            "      }\n"
            "      audio.channels = 2\n"
            "      audio.position = [ FL FR ]\n"
            "      capture.props = {\n"
            "        node.name = \"" NODE_NAME "\"\n"
            "        node.description = \"MellaGUI Equalizer\"\n"
            "        media.class = Audio/Sink\n"
            "        node.link-group = \"mellagui-eq\"\n"
            "        filter.smart = true\n"
            "        filter.smart.name = \"mellagui-eq\"\n"
            "        state.restore-props = false\n"            /* (a volume once set on the filter must not come back) */
            "      }\n"
            "      playback.props = {\n"
            "        node.name = \"" NODE_NAME "_out\"\n"
            "        node.passive = true\n"
            "        state.restore-props = false\n"
            "        node.link-group = \"mellagui-eq\"\n"
            "      }\n"
            "    }\n"
            "  }\n"
            "]\n",
            EQ_BANDS, EQ_BANDS);
    if (fclose(f) != 0 || rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

/* ---- the disco ball ------------------------------------------------------------------------------------------------------ */

int eq_disco_pid(void)
{
    char path[PATH_MAX], buf[512];
    runtime_file("mellagui-disco.pid", path, sizeof(path));
    FILE *f = fopen(path, "r");
    int pid = 0;
    if (f) {
        if (fscanf(f, "%d", &pid) != 1)
            pid = 0;
        fclose(f);
    }
    if (pid <= 1)
        return 0;
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    f = fopen(path, "r");
    if (!f)
        return 0;
    size_t k = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    for (size_t i = 0; i < k; i++)
        if (!buf[i])
            buf[i] = ' ';
    buf[k] = 0;
    return strstr(buf, "mellagui-disco") ? pid : 0;
}

/* A program of this suite on its own (nobody's child, it lives on): $env names another, else the one next to this program, else from PATH. */
static bool spawn_sibling(const char *env, const char *name, const char *arg)
{
    pid_t child = fork();
    if (child < 0)
        return false;
    if (child == 0) {
        if (fork() == 0) {                                          /* (detached) */
            setsid();
            signal(SIGCHLD, SIG_DFL);
            int nul = open("/dev/null", O_RDWR);
            if (nul >= 0) {
                dup2(nul, 0);
                dup2(nul, 1);
                dup2(nul, 2);
            }
            for (int fd = 3; fd < 256; fd++)
                close(fd);
            const char *named = getenv(env);
            if (named && *named)
                execl(named, name, arg, (char *)NULL);
            char self[4096], prog[4200];
            ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
            self[n > 0 ? n : 0] = 0;
            char *slash = strrchr(self, '/');
            if (slash) {
                *slash = 0;
                snprintf(prog, sizeof(prog), "%s/%s", self, name);
                execl(prog, name, arg, (char *)NULL);
            }
            execlp(name, name, arg, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    waitpid(child, NULL, 0);
    return true;
}

bool eq_disco_start(void)
{
    return eq_disco_pid() ? true : spawn_sibling("MELLAGUI_DISCO", "mellagui-disco", NULL);
}

/* The follower of the running filter (eqfollow.h): it puts the equalizer in front of a Bluetooth output. A second one for the same filter ends at once. */
static void follow_start(void)
{
    const char *named = getenv("MELLAGUI_EQ_FOLLOW");
    if (!named || strcmp(named, "none"))
        spawn_sibling("MELLAGUI_EQ_FOLLOW", "mellagui-equalizer", "--follow");
}

void eq_disco_stop(void)
{
    int pid = eq_disco_pid();
    if (pid > 1)
        kill(pid, SIGTERM);
}

bool eq_engine_start(const struct eq *e, char *err, size_t errsz)
{
    if (eq_engine_pid() > 0)
        return true;
    if (!eq_engine_available(err, errsz))
        return false;
    char conf[PATH_MAX], logp[PATH_MAX], pidp[PATH_MAX], prog[PATH_MAX];
    runtime_file("mellagui-eq.conf", conf, sizeof(conf));
    runtime_file("mellagui-eq.log", logp, sizeof(logp));
    runtime_file("mellagui-eq.pid", pidp, sizeof(pidp));
    find_exec(prog_name("MELLAGUI_PIPEWIRE", "pipewire"), prog, sizeof(prog));
    if (!eq_conf_write(e, conf)) {
        snprintf(err, errsz, "Cannot write %s", conf);
        return false;
    }
    pid_t pid = fork();
    if (pid < 0) {
        snprintf(err, errsz, "Cannot start the filter (fork failed)");
        return false;
    }
    if (pid == 0) {
        setsid();
        signal(SIGCHLD, SIG_DFL);
        signal(SIGTERM, SIG_DFL);
        signal(SIGHUP, SIG_DFL);
        int lf = open(logp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0)
            dup2(nul, 0);
        if (lf >= 0) {
            dup2(lf, 1);
            dup2(lf, 2);
        }
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        execl(prog, "pipewire", "-c", conf, (char *)NULL);
        _exit(127);
    }
    g_engine_child = pid;
    g_node = 0;
    g_fails = 0;
    FILE *f = fopen(pidp, "w");
    if (f) {
        fprintf(f, "%d\n", (int)pid);
        fclose(f);
    }
    for (int i = 0; i < 6; i++) {                                       /* a process that ends at once could not start */
        struct timespec ts = { 0, 25 * 1000000L };
        nanosleep(&ts, NULL);
        int st;
        if (waitpid(pid, &st, WNOHANG) == pid) {
            g_engine_child = 0;
            unlink(pidp);
            snprintf(err, errsz, "The filter could not start (see %s)", logp);
            return false;
        }
    }
    follow_start();
    return true;
}

void eq_engine_stop(void)
{
    int pid = eq_engine_pid();
    char pidp[PATH_MAX];
    runtime_file("mellagui-eq.pid", pidp, sizeof(pidp));
    if (pid > 0)
        kill(pid, SIGTERM);
    if (g_engine_child > 0) {
        for (int i = 0; i < 40; i++) {                                  /* (up to a second for it to go) */
            int st;
            if (waitpid(g_engine_child, &st, WNOHANG) != 0)
                break;
            struct timespec ts = { 0, 25 * 1000000L };
            nanosleep(&ts, NULL);
        }
        g_engine_child = 0;
    }
    unlink(pidp);
    g_node = 0;
    g_pending = false;
}

/* The output of a program (at most n - 1 bytes) in at most `ms`; false when it did not end well. */
static bool run_capture(const char *const argv[], char *out, size_t n, int ms)
{
    int fds[2];
    if (pipe(fds) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        dup2(fds[1], 1);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 2);
        }
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    size_t len = 0;
    int64_t end = mono_ms() + ms;
    bool eof = false;
    while (!eof) {
        int left = (int)(end - mono_ms());
        if (left <= 0)
            break;
        struct pollfd p = { .fd = fds[0], .events = POLLIN };
        if (poll(&p, 1, left) <= 0)
            break;
        ssize_t k = read(fds[0], out + len, n - 1 - len);
        if (k <= 0)
            eof = true;
        else
            len += (size_t)k;
        if (len >= n - 1)
            break;
    }
    out[len] = 0;
    close(fds[0]);
    if (!eof)
        kill(pid, SIGKILL);
    int st = 0;
    waitpid(pid, &st, 0);
    return eof && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

/* The filter's node in pw-dump's output: the "id" before the node.name that is ours. */
static int find_node(void)
{
    char prog[PATH_MAX];
    if (!find_exec(prog_name("MELLAGUI_PWDUMP", "pw-dump"), prog, sizeof(prog)))
        return 0;
    static char buf[1 << 20];
    const char *argv[] = { prog, NULL };
    if (!run_capture(argv, buf, sizeof(buf), 2000) && !buf[0])
        return 0;
    char *name = strstr(buf, "\"node.name\": \"" NODE_NAME "\"");
    if (!name)
        return 0;
    char *last = NULL;
    for (char *p = buf; (p = strstr(p, "\"id\":")) && p < name; p += 5)
        last = p;
    return last ? atoi(last + 5) : 0;
}

static pid_t spawn_cli(int node, const struct eq *e)
{
    char prog[PATH_MAX];
    if (!find_exec(prog_name("MELLAGUI_PWCLI", "pw-cli"), prog, sizeof(prog)))
        return -1;
    static char params[4096];
    double pre = pow(10.0, eq_effective_preamp(e) / 20.0), bl, br;
    eq_balance_gains(e, &bl, &br);
    double wf = eq_width_factor(e);
    int n = snprintf(params, sizeof(params), "{ params = [ \"preL:Mult\" %.6f \"preR:Mult\" %.6f \"mixL:Gain 2\" %.3f \"mixR:Gain 2\" %.3f", pre * bl, pre * br, wf, wf);
    for (int i = 0; i < EQ_BANDS && n < (int)sizeof(params) - 128; i++)
        n += snprintf(params + n, sizeof(params) - (size_t)n, " \"eqL_%d:Gain\" %.2f \"eqR_%d:Gain\" %.2f", i + 1, e->gain[i], i + 1, e->gain[i]);
    snprintf(params + n, sizeof(params) - (size_t)n, " ] }");
    char id[16];
    snprintf(id, sizeof(id), "%d", node);
    pid_t pid = fork();
    if (pid == 0) {
        signal(SIGCHLD, SIG_DFL);
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        for (int fd = 3; fd < 256; fd++)
            close(fd);
        execl(prog, "pw-cli", "s", id, "Props", params, (char *)NULL);
        _exit(127);
    }
    return pid;
}

static void apply_now(void)
{
    if (g_apply > 0)
        return;
    if (!g_node) {
        int64_t now = mono_ms();
        if (now - g_lookup_ms < 300)
            return;
        g_lookup_ms = now;
        g_node = find_node();
        if (!g_node)
            return;
    }
    pid_t p = spawn_cli(g_node, &g_last);
    if (p > 0) {
        g_apply = p;
        g_pending = false;
        g_sent++;
    }
}

bool eq_engine_apply(const struct eq *e)
{
    if (eq_engine_pid() <= 0)
        return false;
    g_last = *e;
    g_pending = true;
    g_fails = 0;
    apply_now();
    return true;
}

void eq_engine_tick(void)
{
    int st;
    if (g_engine_child > 0 && waitpid(g_engine_child, &st, WNOHANG) == g_engine_child)
        g_engine_child = 0;
    if (g_apply > 0 && waitpid(g_apply, &st, WNOHANG) == g_apply) {
        g_apply = 0;
        if (!(WIFEXITED(st) && WEXITSTATUS(st) == 0)) {                 /* (the node is gone or not ready: look for it again) */
            g_node = 0;
            if (++g_fails < 20)
                g_pending = true;
        } else {
            g_fails = 0;
        }
    }
    if (g_pending && g_apply <= 0) {
        if (eq_engine_pid() <= 0)
            g_pending = false;
        else
            apply_now();
    }
}

int eq_engine_node(void) { return g_node; }
int eq_engine_sent(void) { return g_sent; }

bool eq_engine_sync(const struct eq *e, char *err, size_t errsz)
{
    if (!e->enabled) {
        if (eq_engine_pid() > 0)
            eq_engine_stop();
        return true;
    }
    if (eq_engine_pid() <= 0)
        return eq_engine_start(e, err, errsz);
    char conf[PATH_MAX];
    runtime_file("mellagui-eq.conf", conf, sizeof(conf));
    eq_conf_write(e, conf);                                             /* (for the next start of the process) */
    eq_engine_apply(e);
    follow_start();                                                     /* (when the running filter has none) */
    return true;
}

/* ================================================================ self test ================================================================ */

static int bad;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "eq selftest: %s:%d: %s\n", __FILE__, __LINE__, #c); bad++; } } while (0)

int eq_selftest(void)
{
    char dir[] = "/tmp/mellagui-eq-test-XXXXXX";
    if (!mkdtemp(dir))
        return 1;
    setenv("XDG_CONFIG_HOME", dir, 1);
    setenv("XDG_RUNTIME_DIR", dir, 1);
    struct eq e;
    eq_default(&e);
    CHECK(fabs(eq_response_db(&e, 1000)) < 0.01 && eq_peak_db(&e) < 0.01);
    CHECK(!strcmp(e.preset, "Flat") && eq_matches_preset(&e));
    for (int i = 0; i < EQ_BANDS; i++) {                                /* a band's gain is what the curve says at its centre */
        struct eq t = e;
        t.gain[i] = 6;
        CHECK(fabs(eq_response_db(&t, eq_freq[i]) - 6.0) < (i == 0 || i == EQ_BANDS - 1 ? 3.2 : 0.2));
        CHECK(eq_response_db(&t, eq_freq[i]) > 2.9);
    }
    struct eq t = e;
    t.gain[5] = 6;
    CHECK(fabs(eq_response_db(&t, 100.0)) < 1.5 && fabs(eq_response_db(&t, 10000.0)) < 1.5);
    t = e;
    t.gain[0] = 6;
    CHECK(eq_response_db(&t, 20.0) > 5.0 && fabs(eq_response_db(&t, 2000.0)) < 0.3);            /* the low shelf keeps going below its band */
    t = e;
    t.gain[9] = 6;
    CHECK(eq_response_db(&t, 20000.0) > 5.0 && fabs(eq_response_db(&t, 500.0)) < 0.3);
    t = e;
    t.gain[4] = 12;
    t.noclip = true;
    CHECK(eq_peak_db(&t) > 11.5 && eq_effective_preamp(&t) < -11.0);
    t.noclip = false;
    CHECK(fabs(eq_effective_preamp(&t)) < 0.01);
    /* presets */
    CHECK(eq_builtin_count() >= 12 && !strcmp(eq_builtin_name(0), "Flat"));
    double g[EQ_BANDS], p;
    bool user;
    CHECK(eq_preset_find("rock", g, &p, &user) && !user && g[0] == 5);
    CHECK(!eq_preset_find("Nothing", g, &p, &user) && !eq_preset_find("", g, &p, &user) && !eq_preset_find("../x", g, &p, &user));
    char err[200], clean[EQ_NAME];
    CHECK(!eq_user_save("rock", g, 0, clean, err, sizeof(err)) && strstr(err, "built-in"));
    CHECK(!eq_user_save("   ", g, 0, clean, err, sizeof(err)));
    double mine[EQ_BANDS] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10 };
    CHECK(eq_user_save("  My/mix ", mine, -1.5, clean, err, sizeof(err)) && !strcmp(clean, "My-mix"));
    CHECK(eq_user_save("Another", mine, 0, clean, err, sizeof(err)));
    char names[EQ_USER_MAX][EQ_NAME];
    CHECK(eq_user_list(names, EQ_USER_MAX) == 2 && !strcmp(names[0], "Another") && !strcmp(names[1], "My-mix"));
    CHECK(eq_preset_find("my-MIX", g, &p, &user) && user && g[9] == 10 && fabs(p + 1.5) < 0.01);
    e.enabled = true;
    e.preamp = 2;
    e.gain[3] = -4.5;
    e.balance = -30;
    e.width = 150;
    e.mono = true;
    snprintf(e.preset, sizeof(e.preset), "Rock");
    CHECK(eq_save(&e));
    struct eq r;
    CHECK(eq_load(&r) && r.balance == -30 && r.width == 150 && r.mono && r.enabled && r.noclip && fabs(r.preamp - 2) < 0.01 && fabs(r.gain[3] + 4.5) < 0.01 && !strcmp(r.preset, "Rock"));
    CHECK(!eq_matches_preset(&r));
    CHECK(eq_user_delete("Another") && !eq_user_delete("Another") && eq_user_list(names, EQ_USER_MAX) == 1);
    /* the filter's configuration */
    char conf[PATH_MAX];
    snprintf(conf, sizeof(conf), "%s/c.conf", dir);
    CHECK(eq_conf_write(&e, conf));
    char text[16384] = "";
    FILE *f = fopen(conf, "r");
    size_t k = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    text[k] = 0;
    if (f)
        fclose(f);
    CHECK(strstr(text, "libpipewire-module-filter-chain") && strstr(text, "filter.smart = true") && strstr(text, "name = eqR_10 label = bq_highshelf"));
    CHECK(strstr(text, "name = mixL label = mixer control = { \"Gain 1\" = 1.0 \"Gain 2\" = 0.000 }") && strstr(text, "inputs = [ \"cpL:In\" \"cpR:In\" ]") && strstr(text, "name = invS label = invert"));
    double bl, br;
    eq_balance_gains(&e, &bl, &br);                                     /* -30: the right one is turned down to 70 % */
    CHECK(fabs(bl - 1) < 1e-9 && fabs(br - 0.7) < 1e-9);
    e.balance = 100;
    eq_balance_gains(&e, &bl, &br);
    CHECK(fabs(bl) < 1e-9 && fabs(br - 1) < 1e-9);
    e.balance = 0;
    e.mono = false;
    e.width = 200;                                                      /* the widest: the sides twice */
    CHECK(fabs(eq_width_factor(&e) - 2.0) < 1e-9);
    CHECK(eq_conf_write(&e, conf));
    f = fopen(conf, "r");
    k = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    text[k] = 0;
    if (f)
        fclose(f);
    CHECK(strstr(text, "name = mixR label = mixer control = { \"Gain 1\" = 1.0 \"Gain 2\" = 2.000 }"));
    e.width = 100;
    CHECK(fabs(eq_width_factor(&e) - 1.0) < 1e-9);
    e.mono = true;
    CHECK(fabs(eq_width_factor(&e)) < 1e-9);
    e.mono = false;
    e.enabled = true;
    e.preamp = 2;
    e.gain[3] = -4.5;
    CHECK(eq_conf_write(&e, conf));
    f = fopen(conf, "r");
    k = f ? fread(text, 1, sizeof(text) - 1, f) : 0;
    text[k] = 0;
    if (f)
        fclose(f);
    CHECK(strstr(text, "state.restore-props = false"));
    CHECK(strstr(text, "name = eqL_1 label = bq_lowshelf") && strstr(text, "\"Gain\" = -4.50") && strstr(text, "node.name = \"mellagui_eq\""));
    char cmd[PATH_MAX + 32];
    snprintf(cmd, sizeof(cmd), "rm -rf -- '%s'", dir);
    if (system(cmd) != 0) {}
    printf("eq selftest %s\n", bad ? "FAILED" : "ok");
    return bad ? 1 : 0;
}
