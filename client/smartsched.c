#include "smartsched.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "json.h"
#include "smartscene.h"
#include "smartsun.h"
#include "spotprice.h"
#include "tuya.h"
#include "../src/lang.h"

static bool sched_path(char *out, size_t n)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int w;
    if (xdg && *xdg)
        w = snprintf(out, n, "%s/mellagui/smart-schedule.conf", xdg);
    else if (home && *home)
        w = snprintf(out, n, "%s/.config/mellagui/smart-schedule.conf", home);
    else
        return false;
    return w > 0 && (size_t)w < n;
}

/* "07:30", "sunrise", "sunset-20", "sunrise+15", "cheap:180@22:00-07:00", "block:120@00:00-07:00". */
static bool parse_time(const char *t, struct sched_rule *r)
{
    char *end;
    if (!strncmp(t, "cheap:", 6) || !strncmp(t, "block:", 6)) {
        int m, h1, m1, h2, m2;
        char tail;
        if (sscanf(t + 6, "%d@%d:%d-%d:%d%c", &m, &h1, &m1, &h2, &m2, &tail) != 5 || m < 15 || m > 1440 || h1 < 0 || h1 > 23 || h2 < 0 || h2 > 23 ||
            m1 < 0 || m1 > 59 || m2 < 0 || m2 > 59)
            return false;
        r->cheap = t[0] == 'c' ? 1 : 2;
        r->cmin = m;
        r->from = h1 * 60 + m1;
        r->to = h2 * 60 + m2;
        return true;
    }
    if (!strncmp(t, "sunrise", 7) || !strncmp(t, "sunset", 6)) {
        r->sun = t[3] == 'r' ? 1 : 2;
        const char *o = t + (r->sun == 1 ? 7 : 6);
        r->offset = 0;
        if (*o) {
            long v = strtol(o, &end, 10);
            if ((*o != '+' && *o != '-') || *end || v < -180 || v > 180)
                return false;
            r->offset = (int)v;
        }
        return true;
    }
    return sscanf(t, "%d:%d", &r->hour, &r->min) == 2 && strchr(t, ':') && r->hour >= 0 && r->hour <= 23 && r->min >= 0 && r->min <= 59;
}

bool sched_parse(const char *line, struct sched_rule *r)
{
    char state[8], when[24], days[16];
    memset(r, 0, sizeof(*r));
    if (sscanf(line, "%7s %23s %15s %39s %39s %23s", state, when, days, r->dev, r->code, r->value) != 6)
        return false;
    if ((strcmp(state, "on") && strcmp(state, "off")) || !parse_time(when, r) || strlen(days) != 7)
        return false;
    r->on = !strcmp(state, "on");
    for (int i = 0; i < 7; i++)
        if (days[i] != '-')
            r->days |= 1u << i;
    return true;
}

int sched_load(struct sched_rule *r, int max)
{
    char path[1024], line[256];
    int n = 0;
    if (!sched_path(path, sizeof(path)))
        return 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    while (n < max && fgets(line, sizeof(line), f))
        if (line[0] != '#' && sched_parse(line, &r[n]))
            n++;
    fclose(f);
    return n;
}

bool sched_save(const struct sched_rule *r, int n)
{
    char path[1024], tmp[1100];
    if (!sched_path(path, sizeof(path)))
        return false;
    for (char *p = path + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = 0;
        mkdir(path, 0700);
        *p = '/';
    }
    snprintf(tmp, sizeof(tmp), "%s.%d.tmp", path, (int)getpid());
    FILE *f = fopen(tmp, "w");
    if (!f)
        return false;
    fprintf(f, "# mellagui-smart: its timetable (on|off, the time, the days from Monday, the device, what it is told). Written by the program itself.\n");
    for (int i = 0; i < n; i++) {
        char days[8];
        for (int d = 0; d < 7; d++)
            days[d] = r[i].days & (1u << d) ? "MTWTFSS"[d] : '-';
        days[7] = 0;
        char when[40];
        if (r[i].cheap)
            snprintf(when, sizeof(when), "%s:%d@%02d:%02d-%02d:%02d", r[i].cheap == 2 ? "block" : "cheap", r[i].cmin, r[i].from / 60, r[i].from % 60,
                     r[i].to / 60, r[i].to % 60);
        else if (r[i].sun && r[i].offset)
            snprintf(when, sizeof(when), "%s%+d", r[i].sun == 1 ? "sunrise" : "sunset", r[i].offset);
        else if (r[i].sun)
            snprintf(when, sizeof(when), "%s", r[i].sun == 1 ? "sunrise" : "sunset");
        else
            snprintf(when, sizeof(when), "%02d:%02d", r[i].hour, r[i].min);
        fprintf(f, "%s %s %s %s %s %s\n", r[i].on ? "on" : "off", when, days, r[i].dev, r[i].code, r[i].value);
    }
    if (fclose(f) != 0 || rename(tmp, path) < 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

void sched_time_text(const struct sched_rule *r, char *out, size_t n)
{
    if (r->cheap) {
        char len[24];
        if (r->cmin % 60 == 0)
            snprintf(len, sizeof(len), "%d h", r->cmin / 60);
        else if (r->cmin > 60)
            snprintf(len, sizeof(len), "%d h %d min", r->cmin / 60, r->cmin % 60);
        else
            snprintf(len, sizeof(len), "%d min", r->cmin);
        snprintf(out, n, tr("cheapest %s%s, %02d:%02d-%02d:%02d"), len, r->cheap == 2 ? tr(" in one go") : "", r->from / 60, r->from % 60, r->to / 60, r->to % 60);
    } else if (!r->sun)
        snprintf(out, n, "%02d:%02d", r->hour, r->min);
    else if (!r->offset)
        snprintf(out, n, "%s", r->sun == 1 ? tr("sunrise") : tr("sunset"));
    else
        snprintf(out, n, "%s %c %d min", r->sun == 1 ? tr("sunrise") : tr("sunset"), r->offset < 0 ? '-' : '+', r->offset < 0 ? -r->offset : r->offset);
}

bool sched_minute(const struct sched_rule *r, time_t when, int *minute)
{
    if (r->cheap)
        return false;                                           /* (a price rule is not due at a minute) */
    if (!r->sun) {
        *minute = r->hour * 60 + r->min;
        return true;
    }
    int rise, set;
    if (!sun_today(when, &rise, &set))
        return false;
    int m = (r->sun == 1 ? rise : set) + r->offset;
    if (m < 0 || m > 1439)
        return false;
    *minute = m;
    return true;
}

/* The moment `minute` of the day that holds `day` (local time: a day of a clock change is right too). */
static time_t at_minute(time_t day, int days_on, int minute)
{
    struct tm tm;
    localtime_r(&day, &tm);
    tm.tm_mday += days_on;
    tm.tm_hour = minute / 60;
    tm.tm_min = minute % 60;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

bool sched_window(const struct sched_rule *r, time_t now, time_t *from, time_t *to, bool *inside)
{
    if (!r->cheap || !(r->days & 0x7f))
        return false;
    for (int k = -1; k <= 7; k++) {                             /* the window that began yesterday may still be on */
        time_t f = at_minute(now, k, r->from), t = at_minute(now, k + (r->to <= r->from ? 1 : 0), r->to);
        struct tm tm;
        localtime_r(&f, &tm);
        if (!(r->days & (1u << ((tm.tm_wday + 6) % 7))) || t <= now)
            continue;
        *from = f;
        *to = t;
        *inside = f <= now;
        return true;
    }
    return false;
}

void sched_days_text(unsigned days, char *out, size_t n)
{
    static const char *const names[7] = { N_("Mon"), N_("Tue"), N_("Wed"), N_("Thu"), N_("Fri"), N_("Sat"), N_("Sun") };
    days &= 0x7f;
    if (days == 0x7f) {
        snprintf(out, n, tr("every day"));
    } else if (days == 0x1f) {
        snprintf(out, n, "%s", tr("weekdays"));
    } else if (days == 0x60) {
        snprintf(out, n, "%s", tr("weekends"));
    } else if (!days) {
        snprintf(out, n, "%s", tr("never"));
    } else {
        size_t o = 0;
        out[0] = 0;
        for (int i = 0; i < 7 && o + 5 < n; i++)
            if (days & (1u << i))
                o += (size_t)snprintf(out + o, n - o, "%s%s", o ? " " : "", tr(names[i]));
    }
}

/* ---- the process that carries the rules out ---------------------------------------------------------------------------------------------- */

static void exe_sibling(const char *name, char *out, size_t n)
{
    char exe[1024];
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    out[0] = 0;
    if (k <= 0)
        return;
    exe[k] = 0;
    char *slash = strrchr(exe, '/');
    if (!slash)
        return;
    *slash = 0;
    snprintf(out, n, "%s/%s", exe, name);
}

/* Runs a program without waiting for it (forked twice, so nobody has to reap it). */
static void run_detached(const char *path, const char *a1, const char *a2)
{
    pid_t pid = fork();
    if (pid == 0) {
        if (fork() == 0) {
            setsid();
            execl(path, path, a1, a2, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (pid > 0)
        waitpid(pid, NULL, 0);
}

void sched_spawn_background(void)
{
    char exe[1024];
    if (getenv("MELLAGUI_SMART_NO_BACKGROUND"))
        return;
    ssize_t k = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (k <= 0)
        return;
    exe[k] = 0;
    run_detached(exe, "--background", NULL);
}

void sched_notify(const char *body)
{
    char prog[1100];
    exe_sibling("mellagui-notify", prog, sizeof(prog));
    if (prog[0] && access(prog, X_OK) == 0 && getenv("WAYLAND_DISPLAY"))
        setenv("MELLAGUI_NOTIFY_FROM", tr("Smart home"), 1), run_detached(prog, tr("Smart home"), body);
}

static bool session_gone(void)
{
    const char *rt = getenv("XDG_RUNTIME_DIR"), *disp = getenv("WAYLAND_DISPLAY");
    char path[600];
    if (!rt || !disp || !*disp)
        return false;
    if (disp[0] == '/')
        snprintf(path, sizeof(path), "%s", disp);
    else
        snprintf(path, sizeof(path), "%s/%s", rt, disp);
    return access(path, F_OK) != 0;
}

/* One command through the cloud (the value as JSON: a truth value or a number as it is, anything else as a string). */
static bool cloud_set(const char *dev, const char *code, const char *value, char *json, size_t jn, char *err, size_t en)
{
    static struct tuya_session s;
    char *end;
    strtod(value, &end);
    if (!strcmp(value, "true") || !strcmp(value, "false") || (value[0] && !*end))
        snprintf(json, jn, "%s", value);
    else
        json_quote(value, json, jn);
    bool ok = tuya_session_load(&s) && tuya_command(&s, dev, code, json, err, en);
    if (!ok && !err[0])
        snprintf(err, en, tr("not logged in"));
    return ok;
}

/* The price rules' state: what was sent last (-1 = nothing yet: the process has just begun) and the tries of a command that did not go out. */
struct cheap_state {
    char key[200];
    int last, tries;
};

/* Every tick: is the unit of now one of the cheapest of the rule's window? A change sends the value (on) or its opposite (off). */
/* The plan for the price card: a line "START END DEVICE CODE" (unix times) for every run of units the price rules take in their window of now or the
 * next one; written only when it changes, removed when there is nothing. */
static void write_plan(const struct spot *sp, const struct sched_rule *rules, int n, time_t now)
{
    static char last[4096] = "-";
    static bool chosen[SP_MAX];
    char buf[4096];
    size_t o = 0;
    buf[0] = 0;
    for (int i = 0; i < n; i++) {
        const struct sched_rule *r = &rules[i];
        time_t f, t;
        bool inside;
        if (!r->on || !r->cheap || !sched_window(r, now, &f, &t, &inside) || !sp_cheapest(sp, f, t, r->cmin, r->cheap == 2, chosen))
            continue;
        for (int k = 0; k < sp->d.n; k++) {
            if (!chosen[k] || (k && chosen[k - 1]))
                continue;
            int j = k;
            while (j + 1 < sp->d.n && chosen[j + 1])
                j++;
            int w = snprintf(buf + o, sizeof(buf) - o, "%ld %ld %s %s\n", (long)sp->d.t[k], (long)(sp->d.t[j] + sp->d.step), r->dev, r->code);
            if (w < 0 || (size_t)w >= sizeof(buf) - o) {
                buf[o] = 0;
                break;
            }
            o += (size_t)w;
        }
    }
    if (!strcmp(buf, last))
        return;
    snprintf(last, sizeof(last), "%s", buf);
    char path[600], tmp[620];
    sp_plan_path(path, sizeof(path));
    if (!buf[0]) {
        unlink(path);
        return;
    }
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp)
        return;
    fputs(buf, fp);
    if (fclose(fp) != 0 || rename(tmp, path) != 0)
        unlink(tmp);
}

static void cheap_rules(const struct sched_rule *rules, int n, time_t now, int h, int m)
{
    static struct spot sp;
    static bool sp_ready;
    static struct cheap_state st[SCHED_MAX];
    static int nst;
    static bool chosen[SP_MAX];
    bool any = false;
    for (int i = 0; i < n; i++)
        any |= rules[i].on && rules[i].cheap;
    if (!any) {
        if (sp_ready)
            write_plan(&sp, rules, 0, now);                     /* (the plan goes) */
        return;
    }
    if (!sp_ready) {
        sp_init(&sp);
        sp_ready = true;
    }
    sp_tick(&sp, now);
    write_plan(&sp, rules, n, now);
    for (int i = 0; i < n; i++) {
        const struct sched_rule *r = &rules[i];
        if (!r->on || !r->cheap)
            continue;
        char key[200];
        snprintf(key, sizeof(key), "%d:%d@%d-%d %u %s %s %s", r->cheap, r->cmin, r->from, r->to, r->days, r->dev, r->code, r->value);
        struct cheap_state *s = NULL;
        for (int k = 0; k < nst; k++)
            if (!strcmp(st[k].key, key))
                s = &st[k];
        if (!s) {
            s = &st[nst < SCHED_MAX ? nst++ : 0];
            snprintf(s->key, sizeof(s->key), "%s", key);
            s->last = -1;
            s->tries = 0;
        }
        time_t f, t;
        bool inside = false;
        int want = 0;
        const char *how = tr("outside its hours");
        if (sched_window(r, now, &f, &t, &inside) && inside) {
            int u = sp_at(&sp.d, now);
            if (u >= 0 && sp_cheapest(&sp, f, t, r->cmin, r->cheap == 2, chosen)) {
                want = chosen[u];
                how = want ? tr("a cheap unit") : tr("a dear unit");
            } else if (sp_busy(&sp)) {
                continue;                                       /* the prices are on their way: no guess before them */
            } else {
                want = now < f + (time_t)r->cmin * 60;          /* the prices are not known: the first minutes of the window */
                how = tr("no prices: the window's first minutes");
            }
        }
        if (want == s->last || (s->last < 0 && !want)) {
            s->last = want;
            s->tries = 0;
            continue;
        }
        const char *value = r->value;
        if (!want)
            value = !strcmp(r->value, "true") ? "false" : !strcmp(r->value, "false") ? "true" : NULL;
        if (!value) {                                           /* (no opposite to a value that is not a truth value) */
            s->last = want;
            continue;
        }
        char json[64], err[200] = "";
        bool ok = cloud_set(r->dev, r->code, value, json, sizeof(json), err, sizeof(err));
        s->tries++;
        printf("%02d:%02d %s %s = %s (%s): %s\n", h, m, r->dev, r->code, json, how, ok ? "sent" : err);
        fflush(stdout);
        if (ok || s->tries >= 3) {
            if (!ok) {
                char body[300];
                snprintf(body, sizeof(body), tr("The cheap hours' command (%s %s) did not go out: %s"), r->code, value, err);
                sched_notify(body);
            }
            s->last = want;
            s->tries = 0;
        }
    }
}

struct fired {
    char key[160];
    long stamp;                         /* the minute it belongs to */
    int tries;
    bool done;
};

int sched_background(void)
{
    const char *rt = getenv("XDG_RUNTIME_DIR"), *te = getenv("MELLAGUI_SMART_TICK_MS");
    char lock[600];
    snprintf(lock, sizeof(lock), "%s/mellagui-smart.duty", rt && *rt ? rt : "/tmp");
    int lfd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) != 0)
        return 0;                                               /* another one is at it */
    int tick_ms = te && atoi(te) >= 20 ? atoi(te) : 15000;
    static struct fired fired[SCHED_MAX];
    static struct sched_rule rules[SCHED_MAX];
    int nfired = 0;
    for (;;) {
        int n = sched_load(rules, SCHED_MAX), enabled = 0;
        for (int i = 0; i < n; i++)
            enabled += rules[i].on;
        if (!enabled || session_gone()) {
            char plan[600];
            sp_plan_path(plan, sizeof(plan));
            unlink(plan);
            return 0;
        }
        time_t t = time(NULL);
        struct tm tm;
        localtime_r(&t, &tm);
        const char *now = getenv("MELLAGUI_SMART_NOW");
        char now_file[16];
        if (now && now[0] == '/') {                             /* (the tests: a file that holds the minute, so that the clock can go on) */
            FILE *nf = fopen(now, "r");
            now_file[0] = 0;
            if (nf) {
                if (!fgets(now_file, sizeof(now_file), nf))
                    now_file[0] = 0;
                fclose(nf);
            }
            now = now_file;
        }
        int h = tm.tm_hour, m = tm.tm_min;
        if (now && sscanf(now, "%d:%d", &h, &m) != 2) {
            h = tm.tm_hour;
            m = tm.tm_min;
        }
        long stamp = ((long)tm.tm_year * 366 + tm.tm_yday) * 1440 + h * 60 + m;
        time_t nowt = t;
        if (now) {                                              /* (the tests' clock: today at that minute) */
            struct tm tn = tm;
            tn.tm_hour = h;
            tn.tm_min = m;
            tn.tm_sec = 0;
            tn.tm_isdst = -1;
            nowt = mktime(&tn);
        }
        cheap_rules(rules, n, nowt, h, m);
        unsigned today = 1u << ((tm.tm_wday + 6) % 7);
        for (int i = 0; i < n; i++) {
            struct sched_rule *r = &rules[i];
            char key[160], err[200] = "", json[64];
            int due;
            if (!r->on || !(r->days & today) || !sched_minute(r, t, &due) || due != h * 60 + m)
                continue;
            snprintf(key, sizeof(key), "%s %s %s", r->dev, r->code, r->value);
            struct fired *f = NULL;
            for (int k = 0; k < nfired; k++)
                if (!strcmp(fired[k].key, key) && fired[k].stamp == stamp)
                    f = &fired[k];
            if (f && f->done)
                continue;
            if (!f) {
                f = &fired[nfired < SCHED_MAX ? nfired++ : 0];  /* (a full table starts over: the stamps tell old entries apart) */
                snprintf(f->key, sizeof(f->key), "%s", key);
                f->stamp = stamp;
                f->tries = 0;
                f->done = false;
            }
            bool toggle = !strcmp(r->value, "toggle");
            if (toggle || !strcmp(r->dev, SCHED_SCENE)) {       /* a scene (or a toggle, a scene of one thing): tried again only while nothing at all
                                                                 * went out (a feeder must not feed twice, a switch not flip back) */
                static struct scene scene[SCENE_MAX], one;
                const struct scene *run = &one;
                if (toggle) {
                    memset(&one, 0, sizeof(one));
                    sched_time_text(r, one.name, sizeof(one.name));
                    scene_act_set(&one, r->dev, r->code, r->value);
                } else {
                    int ns = scene_load(scene, SCENE_MAX), at = scene_find(scene, ns, r->code);
                    if (at < 0) {
                        printf("%02d:%02d the scene %s is gone\n", h, m, r->code);
                        fflush(stdout);
                        f->done = true;
                        continue;
                    }
                    run = &scene[at];
                }
                char summary[300];
                int res = scene_run_cloud(run, summary, sizeof(summary));
                f->tries++;
                f->done = res >= 0 || f->tries >= 3;
                printf("%02d:%02d %s %s\n", h, m, toggle ? "toggle" : "scene", summary);
                fflush(stdout);
                if (f->done && res)
                    sched_notify(summary);
                continue;
            }
            bool ok = cloud_set(r->dev, r->code, r->value, json, sizeof(json), err, sizeof(err));
            f->tries++;
            printf("%02d:%02d %s %s = %s: %s\n", h, m, r->dev, r->code, json, ok ? "sent" : err);
            fflush(stdout);
            if (ok) {
                f->done = true;
            } else if (f->tries >= 3) {
                char body[300];
                char at[40];
                sched_time_text(r, at, sizeof(at));
                snprintf(body, sizeof(body), tr("The %s command (%s) did not go out (%02d:%02d): %s"), at, r->code, h, m, err);
                sched_notify(body);
                f->done = true;
            }
        }
        struct timespec ts = { .tv_sec = tick_ms / 1000, .tv_nsec = (long)(tick_ms % 1000) * 1000000L };
        nanosleep(&ts, NULL);
    }
}

int sched_selftest(void)
{
    int bad = 0;
    struct sched_rule r;
    char text[64];
#define CHECK(cond, what) do { if (!(cond)) { fprintf(stderr, "smartsched selftest: %s\n", what); bad++; } } while (0)
    CHECK(sched_parse("on 07:30 MTWTF-- dev1 percent_control 30\n", &r) && r.on && r.hour == 7 && r.min == 30 && r.days == 0x1f && !strcmp(r.dev, "dev1") &&
          !strcmp(r.code, "percent_control") && !strcmp(r.value, "30"), "a rule line");
    CHECK(sched_parse("off 23:05 -----SS d switch_1 false", &r) && !r.on && r.days == 0x60, "an off rule");
    CHECK(!sched_parse("on 24:00 MTWTFSS d c v", &r) && !sched_parse("on 07:30 MTW d c v", &r) && !sched_parse("maybe 07:30 MTWTFSS d c v", &r) &&
          !sched_parse("on 07:30 MTWTFSS d c", &r), "bad lines are accepted");
    CHECK(sched_parse("on sunrise+15 MTWTFSS d control open\n", &r) && r.on && r.sun == 1 && r.offset == 15 && !strcmp(r.value, "open"), "a sunrise rule");
    CHECK(sched_parse("off sunset-20 -----SS d switch_1 false", &r) && r.sun == 2 && r.offset == -20 && r.days == 0x60, "a sunset rule");
    CHECK(sched_parse("on sunrise MTWTFSS d c v", &r) && r.sun == 1 && r.offset == 0, "sunrise without an offset");
    CHECK(!sched_parse("on sunrise+999 MTWTFSS d c v", &r) && !sched_parse("on sunrisee MTWTFSS d c v", &r) && !sched_parse("on sunset15 MTWTFSS d c v", &r) &&
          !sched_parse("on 7 MTWTFSS d c v", &r), "bad times are accepted");
    sched_time_text(&r, text, sizeof(text));
    CHECK(sched_parse("on sunset+10 MTWTFSS d c v", &r), "sunset+10");
    sched_time_text(&r, text, sizeof(text));
    CHECK(!strcmp(text, "sunset + 10 min"), "the text of a sunset rule");
    CHECK(sched_parse("on cheap:180@22:00-07:00 MTWTFSS d switch_1 true", &r) && r.cheap == 1 && r.cmin == 180 && r.from == 22 * 60 && r.to == 7 * 60 &&
          !strcmp(r.value, "true"), "a price rule");
    sched_time_text(&r, text, sizeof(text));
    CHECK(!strcmp(text, "cheapest 3 h, 22:00-07:00"), "the text of a price rule");
    int dm;
    CHECK(!sched_minute(&r, time(NULL), &dm), "a price rule has no minute");
    CHECK(sched_parse("off block:90@00:00-06:30 -----SS d switch_1 true", &r) && r.cheap == 2 && r.cmin == 90 && !r.on, "a price rule in one go");
    sched_time_text(&r, text, sizeof(text));
    CHECK(!strcmp(text, "cheapest 1 h 30 min in one go, 00:00-06:30"), "the text of a run");
    CHECK(!sched_parse("on cheap:5@22:00-07:00 MTWTFSS d c true", &r) && !sched_parse("on cheap:180@25:00-07:00 MTWTFSS d c true", &r) &&
          !sched_parse("on cheap:180@22:00 MTWTFSS d c true", &r) && !sched_parse("on cheap:180@22:00-07:00x MTWTFSS d c true", &r), "bad price rules");
    {                                                           /* the window: one that began yesterday evening holds the night */
        struct tm tm = { .tm_year = 126, .tm_mon = 11, .tm_mday = 11, .tm_hour = 3, .tm_min = 0, .tm_isdst = -1 };     /* Fri 11.12.2026 03:00 */
        time_t now = mktime(&tm), f, t;
        bool in;
        sched_parse("on cheap:180@22:00-07:00 MTWTFSS d c true", &r);
        CHECK(sched_window(&r, now, &f, &t, &in) && in && t - f == 9 * 3600 && t > now && f < now, "inside the night's window");
        sched_parse("on cheap:180@22:00-07:00 ---T--- d c true", &r);  /* only the window that begins on Thursday evening */
        CHECK(sched_window(&r, now, &f, &t, &in) && in, "Thursday's window holds Friday morning");
        sched_parse("on cheap:180@22:00-07:00 ----F-- d c true", &r);
        CHECK(sched_window(&r, now, &f, &t, &in) && !in && f > now && f - now == 19 * 3600, "Friday's begins in the evening");
        sched_parse("on cheap:60@08:00-16:00 MTWTFSS d c true", &r);
        CHECK(sched_window(&r, now, &f, &t, &in) && !in && f - now == 5 * 3600 && t - f == 8 * 3600, "a day's window is ahead");
    }
    sched_days_text(0x7f, text, sizeof(text));
    CHECK(!strcmp(text, "every day"), "every day");
    sched_days_text(0x1f, text, sizeof(text));
    CHECK(!strcmp(text, "weekdays"), "weekdays");
    sched_days_text(0x15, text, sizeof(text));
    CHECK(!strcmp(text, "Mon Wed Fri"), "single days");
#undef CHECK
    return bad;
}
