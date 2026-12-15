/*
 * events.c - appointments (events.h).
 */
#include "events.h"

#include <ctype.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define EV_MAX 5000

static void put_time(FILE *f, const char *key, time_t t, bool allday);

void ev_free(struct evlist *l)
{
    free(l->v);
    memset(l, 0, sizeof(*l));
}

static int day_minutes(const struct ev *e)
{
    if (e->allday)
        return -1;
    struct tm tm;
    localtime_r(&e->start, &tm);
    return tm.tm_hour * 60 + tm.tm_min;
}

static int cmp_ev(const void *x, const void *y)
{
    const struct ev *a = x, *b = y;
    int p = day_minutes(a), q = day_minutes(b);
    if (p != q)
        return p < q ? -1 : 1;
    return strcmp(a->title, b->title);
}

static bool put(struct evlist *l, const struct ev *e)
{
    int at = -1;
    for (int i = 0; e->uid[0] && i < l->n; i++)
        if (!strcmp(l->v[i].uid, e->uid))
            at = i;
    if (at < 0) {
        if (l->n >= EV_MAX)
            return false;
        if (l->n == l->cap) {
            int nc = l->cap ? l->cap * 2 : 32;
            struct ev *nv = realloc(l->v, (size_t)nc * sizeof(*nv));
            if (!nv)
                return false;
            l->v = nv;
            l->cap = nc;
        }
        at = l->n++;
    }
    struct ev keep = *e;
    if (!keep.tag && at < l->n && l->v[at].uid[0] && !strcmp(l->v[at].uid, e->uid))
        keep.tag = l->v[at].tag;                                /* (a change of an event keeps its mark) */
    l->v[at] = keep;
    qsort(l->v, (size_t)l->n, sizeof(*l->v), cmp_ev);
    return true;
}

void ev_remove(struct evlist *l, int i)
{
    if (i < 0 || i >= l->n)
        return;
    memmove(&l->v[i], &l->v[i + 1], (size_t)(l->n - i - 1) * sizeof(*l->v));
    l->n--;
}

/* "20261214T100000Z", "20261214T100000" or "20261214". */
static time_t ics_time(const char *v, bool *allday)
{
    int y, mo, d, h = 0, mi = 0, s = 0;
    *allday = false;
    if (sscanf(v, "%4d%2d%2d", &y, &mo, &d) != 3 || y < 1970 || y > 2999 || mo < 1 || mo > 12 || d < 1 || d > 31)
        return 0;
    struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_isdst = -1 };
    if (strlen(v) < 9 || v[8] != 'T') {
        *allday = true;
        tm.tm_hour = 0;
        return mktime(&tm);
    }
    if (sscanf(v + 9, "%2d%2d%2d", &h, &mi, &s) < 2 || h > 23 || mi > 59)
        return 0;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_sec = s;
    return strchr(v + 9, 'Z') ? timegm(&tm) : mktime(&tm);
}

static void text_value(char *out, size_t n, const char *v)
{
    size_t k = 0;
    for (const char *p = v; *p && k + 1 < n; p++) {
        char c = *p;
        if (c == '\\' && p[1]) {
            p++;
            c = *p == 'n' || *p == 'N' ? ' ' : *p;
        }
        if ((unsigned char)c >= 0x20)
            out[k++] = c;
    }
    while (k && ((unsigned char)out[k - 1] & 0xc0) == 0xc0)
        k--;
    out[k] = 0;
}

static void rrule(struct ev *e, const char *v)
{
    static const char *const F[] = { "DAILY", "WEEKLY", "MONTHLY", "YEARLY" };
    for (const char *p = v; p && *p; p = strchr(p, ';'), p = p ? p + 1 : NULL) {
        if (!strncasecmp(p, "FREQ=", 5)) {
            for (int i = 0; i < 4; i++)
                if (!strncasecmp(p + 5, F[i], strlen(F[i])))
                    e->freq = i + 1;
        } else if (!strncasecmp(p, "INTERVAL=", 9)) {
            e->interval = atoi(p + 9);
        } else if (!strncasecmp(p, "COUNT=", 6)) {
            e->count = atoi(p + 6);
        } else if (!strncasecmp(p, "UNTIL=", 6)) {
            char u[20] = "";
            snprintf(u, sizeof(u), "%.*s", (int)strcspn(p + 6, ";"), p + 6);
            bool d;
            e->until = ics_time(u, &d);
            if (d && e->until)
                e->until += 86399;
        }
    }
    if (e->interval < 1 || e->interval > 1000)
        e->interval = 1;
}

int ev_import(struct evlist *l, const char *ics, size_t len, struct ev *first)
{
    char *t = malloc(len + 1);
    if (!t)
        return 0;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {                          /* lines unfolded */
        if (ics[i] == '\r')
            continue;
        if (ics[i] == '\n' && i + 1 < len && (ics[i + 1] == ' ' || ics[i + 1] == '\t')) {
            i++;
            continue;
        }
        t[n++] = ics[i];
    }
    t[n] = 0;
    struct ev e;
    bool in = false, cancel = false, gone = false;
    int nested = 0, count = 0;
    for (char *line = t, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        char *colon = NULL;
        for (char *p = line, q = 0; *p; p++) {                  /* (a ':' inside a quoted parameter is not the one) */
            if (*p == '"')
                q = !q;
            else if (*p == ':' && !q) {
                colon = p;
                break;
            }
        }
        if (!colon)
            continue;
        *colon = 0;
        const char *v = colon + 1;
        size_t kn = strcspn(line, ";");
#define KEY(s) (kn == sizeof(s) - 1 && !strncasecmp(line, s, kn))
        if (KEY("METHOD")) {
            cancel = !strcasecmp(v, "CANCEL");
        } else if (KEY("BEGIN")) {
            if (!in && !strcasecmp(v, "VEVENT")) {
                memset(&e, 0, sizeof(e));
                e.interval = 1;
                e.tag = l->import_tag;
                in = true;
                gone = cancel;
                nested = 0;
            } else if (in) {
                nested++;                                       /* (a VALARM has a SUMMARY of its own) */
            }
        } else if (KEY("END")) {
            if (in && nested) {
                nested--;
            } else if (in && !strcasecmp(v, "VEVENT")) {
                in = false;
                if (!e.start)
                    continue;
                if (gone) {
                    for (int i = 0; e.uid[0] && i < l->n; i++)
                        if (!strcmp(l->v[i].uid, e.uid)) {
                            ev_remove(l, i);
                            count++;
                            break;
                        }
                    continue;
                }
                if (!e.uid[0])
                    snprintf(e.uid, sizeof(e.uid), "%lld-%zu@mellagui", (long long)e.start, strlen(e.title));
                if (put(l, &e) && !count++ && first)
                    *first = e;
            }
        } else if (in && !nested) {
            if (KEY("UID"))
                text_value(e.uid, sizeof(e.uid), v);
            else if (KEY("SUMMARY"))
                text_value(e.title, sizeof(e.title), v);
            else if (KEY("LOCATION"))
                text_value(e.where, sizeof(e.where), v);
            else if (KEY("DTSTART"))
                e.start = ics_time(v, &e.allday);
            else if (KEY("DTEND")) {
                bool d;
                e.end = ics_time(v, &d);
            } else if (KEY("RRULE"))
                rrule(&e, v);
            else if (KEY("STATUS"))
                gone |= !strcasecmp(v, "CANCELLED");
            else if (KEY("X-MELLAGUI-COLOR"))
                e.tag = atoi(v) >= 1 && atoi(v) <= 8 ? atoi(v) : 0;
        }
#undef KEY
    }
    free(t);
    return count;
}

char *ev_reply(const char *ics, size_t len, const char *me, const char *partstat, char *organizer, size_t on, char *title, size_t tn)
{
    static const char *const KEEP[] = { "UID", "SEQUENCE", "RECURRENCE-ID", "DTSTART", "DTEND", "SUMMARY", "ORGANIZER" };
    char *t = malloc(len + 1), *kept[7] = { 0 }, *out = NULL;
    if (!t)
        return NULL;
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {                          /* lines unfolded */
        if (ics[i] == '\r')
            continue;
        if (ics[i] == '\n' && i + 1 < len && (ics[i + 1] == ' ' || ics[i + 1] == '\t')) {
            i++;
            continue;
        }
        t[n++] = ics[i] ? ics[i] : ' ';
    }
    t[n] = 0;
    bool request = false, in = false, done = false;
    int nested = 0;
    for (char *line = t, *next; line && *line && !done; line = next) {
        next = strchr(line, '\n');
        if (next)
            *next++ = 0;
        size_t kn = strcspn(line, ";:");
        if (!strcasecmp(line, "METHOD:REQUEST")) {
            request = true;
        } else if (!strncasecmp(line, "BEGIN:", 6)) {
            if (!in && !strcasecmp(line + 6, "VEVENT"))
                in = true;
            else if (in)
                nested++;
        } else if (!strncasecmp(line, "END:", 4)) {
            if (in && nested)
                nested--;
            else if (in && !strcasecmp(line + 4, "VEVENT"))
                done = true;
        } else if (in && !nested) {
            for (int k = 0; k < 7; k++)
                if (strlen(KEEP[k]) == kn && !strncasecmp(line, KEEP[k], kn) && !kept[k])
                    kept[k] = line;
        }
    }
    const char *m = NULL;
    for (const char *p = kept[6]; p && *p; p++)
        if (!strncasecmp(p, ":mailto:", 8))
            m = p + 8;
    bool good = request && done && kept[0] && kept[3] && m && strchr(m, '@') && strlen(m) < on;
    for (const char *p = m; good && *p; p++)                    /* one plain address: it becomes the receiver */
        good = (unsigned char)*p > 0x20 && !strchr(",;<>\"\\()", *p);
    if (good) {
        snprintf(organizer, on, "%s", m);
        const char *sum = kept[5] ? strchr(kept[5], ':') : NULL;
        text_value(title, tn, sum ? sum + 1 : "");
        if (!partstat) {
            out = strdup("");
        } else {
            size_t size = 0;
            FILE *f = open_memstream(&out, &size);
            if (f) {
                time_t now = time(NULL);
                fputs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//mellagui//EN\r\nMETHOD:REPLY\r\nBEGIN:VEVENT\r\n", f);
                for (int k = 0; k < 7; k++)
                    if (kept[k])
                        fprintf(f, "%s\r\n", kept[k]);
                put_time(f, "DTSTAMP", now, false);
                fprintf(f, "ATTENDEE;PARTSTAT=%s:mailto:%s\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n", partstat, me);
                if (fclose(f) != 0) {
                    free(out);
                    out = NULL;
                }
            }
        }
    }
    free(t);
    return out;
}

bool ev_add_typed(struct evlist *l, int year, int month0, int day, const char *typed)
{
    struct ev e = { .interval = 1, .allday = true };
    while (*typed == ' ')
        typed++;
    int h = 0, m = 0, h2 = -1, m2 = 0, used = 0;
    if (sscanf(typed, "%2d%*1[:.]%2d%n", &h, &m, &used) == 2 && used && h < 24 && m < 60) {
        e.allday = false;
        typed += used;
        if (sscanf(typed, " - %2d%*1[:.]%2d%n", &h2, &m2, &used) == 2 && h2 < 24 && m2 < 60)
            typed += used;
        else
            h2 = -1;
        while (*typed == ' ')
            typed++;
    } else {
        h = 0;
        m = 0;
    }
    if (!*typed)
        return false;
    snprintf(e.title, sizeof(e.title), "%s", typed);
    struct tm tm = { .tm_year = year - 1900, .tm_mon = month0, .tm_mday = day, .tm_hour = h, .tm_min = m, .tm_isdst = -1 };
    e.start = mktime(&tm);
    if (h2 >= 0) {
        struct tm te = { .tm_year = year - 1900, .tm_mon = month0, .tm_mday = day, .tm_hour = h2, .tm_min = m2, .tm_isdst = -1 };
        e.end = mktime(&te);
    }
    static unsigned serial;
    snprintf(e.uid, sizeof(e.uid), "%llx-%x-%u@mellagui", (unsigned long long)time(NULL), (unsigned)getpid(), ++serial);
    return put(l, &e);
}

/* Days since 1970 of a date. */
static long day_number(int y, int m0, int d)
{
    struct tm tm = { .tm_year = y - 1900, .tm_mon = m0, .tm_mday = d, .tm_hour = 12 };
    return (long)(timegm(&tm) / 86400);
}

bool ev_on(const struct ev *e, int year, int month0, int day)
{
    struct tm s;
    localtime_r(&e->start, &s);
    long first = day_number(s.tm_year + 1900, s.tm_mon, s.tm_mday), want = day_number(year, month0, day), last = first;
    if (e->end > e->start) {                                    /* over several days (an all-day end is the day after) */
        time_t t = e->end - 1;
        struct tm n;
        localtime_r(&t, &n);
        last = day_number(n.tm_year + 1900, n.tm_mon, n.tm_mday);
    }
    if (want < first)
        return false;
    if (!e->freq)
        return want <= last;
    long step = 0;                                              /* which repeat this day would be */
    if (e->freq <= 2) {
        long len = (e->freq == 2 ? 7 : 1) * (long)e->interval;
        if ((want - first) % len)
            return false;
        step = (want - first) / len;
    } else {
        int months = (year - (s.tm_year + 1900)) * 12 + month0 - s.tm_mon;
        int len = (e->freq == 4 ? 12 : 1) * e->interval;
        if (day != s.tm_mday || months % len)
            return false;
        step = months / len;
    }
    if (e->count > 0 && step >= e->count)
        return false;
    if (e->until) {
        struct tm u;
        localtime_r(&e->until, &u);
        if (want > day_number(u.tm_year + 1900, u.tm_mon, u.tm_mday))
            return false;
    }
    return true;
}

bool ev_due(const struct ev *e, time_t now, int lead, time_t *occ)
{
    struct tm s;
    localtime_r(&e->start, &s);
    for (int off = 0; off < 2; off++) {                         /* today, and tomorrow for what starts right after midnight */
        struct tm d;
        localtime_r(&now, &d);
        d.tm_mday += off;
        d.tm_hour = e->allday ? 9 : s.tm_hour;
        d.tm_min = e->allday ? 0 : s.tm_min;
        d.tm_sec = 0;
        d.tm_isdst = -1;
        time_t t = mktime(&d);
        if (e->freq) {
            if (!ev_on(e, d.tm_year + 1900, d.tm_mon, d.tm_mday))
                continue;
        } else if (e->allday) {                                 /* (only its first day) */
            if (d.tm_year != s.tm_year || d.tm_yday != s.tm_yday)
                continue;
        } else {
            t = e->start;
        }
        if (e->allday ? !off && now >= t : now >= t - lead && now < t + 60) {
            *occ = t;
            return true;
        }
    }
    return false;
}

int ev_day(const struct evlist *l, int year, int month0, int day, int *out, int max)
{
    int n = 0;
    for (int i = 0; i < l->n && n < max; i++)
        if (ev_on(&l->v[i], year, month0, day))
            out[n++] = i;
    return n;
}

static bool file_path(char *out, size_t n)
{
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    int k = x && x[0] == '/' ? snprintf(out, n, "%s/mellagui/events.ics", x) : h && h[0] == '/' ? snprintf(out, n, "%s/.local/share/mellagui/events.ics", h) : -1;
    return k > 0 && (size_t)k < n;
}

void ev_load(struct evlist *l)
{
    ev_free(l);
    char path[PATH_MAX];
    int fd = file_path(path, sizeof(path)) ? open(path, O_RDONLY | O_CLOEXEC) : -1;
    struct stat st;
    char *d = NULL;
    if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size < 8 << 20 && (d = malloc((size_t)st.st_size + 1))) {
        ssize_t r = read(fd, d, (size_t)st.st_size);
        if (r > 0)
            ev_import(l, d, (size_t)r, NULL);
    }
    free(d);
    if (fd >= 0)
        close(fd);
}

static void put_text(FILE *f, const char *key, const char *s)
{
    if (!*s)
        return;
    fprintf(f, "%s:", key);
    for (; *s; s++) {
        if (*s == '\\' || *s == ';' || *s == ',')
            fputc('\\', f);
        fputc(*s, f);
    }
    fputs("\r\n", f);
}

static void put_time(FILE *f, const char *key, time_t t, bool allday)
{
    struct tm tm;
    if (allday) {
        localtime_r(&t, &tm);
        fprintf(f, "%s;VALUE=DATE:%04d%02d%02d\r\n", key, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
    } else {
        gmtime_r(&t, &tm);
        fprintf(f, "%s:%04d%02d%02dT%02d%02d%02dZ\r\n", key, tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    }
}

bool ev_save(const struct evlist *l)
{
    static const char *const F[] = { "DAILY", "WEEKLY", "MONTHLY", "YEARLY" };
    char path[PATH_MAX], tmp[PATH_MAX + 16];
    if (!file_path(path, sizeof(path)))
        return false;
    for (char *p = path + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(path, 0700);
            *p = '/';
        }
    snprintf(tmp, sizeof(tmp), "%s.%d~", path, (int)getpid());
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    FILE *f = fd < 0 ? NULL : fdopen(fd, "w");
    if (!f) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    fputs("BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//mellagui//EN\r\n", f);
    for (int i = 0; i < l->n; i++) {
        const struct ev *e = &l->v[i];
        fputs("BEGIN:VEVENT\r\n", f);
        put_text(f, "UID", e->uid);
        put_text(f, "SUMMARY", e->title);
        put_text(f, "LOCATION", e->where);
        if (e->tag > 0 && e->tag <= 8)
            fprintf(f, "X-MELLAGUI-COLOR:%d\r\n", e->tag);
        put_time(f, "DTSTART", e->start, e->allday);
        if (e->end)
            put_time(f, "DTEND", e->end, e->allday);
        if (e->freq) {
            fprintf(f, "RRULE:FREQ=%s;INTERVAL=%d", F[e->freq - 1], e->interval);
            if (e->count)
                fprintf(f, ";COUNT=%d", e->count);
            if (e->until) {
                struct tm tm;
                gmtime_r(&e->until, &tm);
                fprintf(f, ";UNTIL=%04d%02d%02dT%02d%02d%02dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
            }
            fputs("\r\n", f);
        }
        fputs("END:VEVENT\r\n", f);
    }
    fputs("END:VCALENDAR\r\n", f);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok && rename(tmp, path) == 0;
    if (!ok)
        unlink(tmp);
    return ok;
}

int ev_selftest(void)
{
    static const char ICS[] = "BEGIN:VCALENDAR\r\nMETHOD:REQUEST\r\nBEGIN:VEVENT\r\nUID:a1\r\nSUMMARY:Team\\, weekly\r\nDTSTART;TZID=Europe/Tallinn:20261214T100000\r\n"
                              "DTEND;TZID=Europe/Tallinn:20261214T110000\r\nRRULE:FREQ=WEEKLY;COUNT=3\r\nLOCATION:Room\r\n  2\r\nBEGIN:VALARM\r\nSUMMARY:no\r\nEND:VALARM\r\n"
                              "END:VEVENT\r\nBEGIN:VEVENT\r\nUID:a2\r\nSUMMARY:Holiday\r\nDTSTART;VALUE=DATE:20261224\r\nDTEND;VALUE=DATE:20261227\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n";
    struct evlist l = { 0 };
    struct ev first;
    int bad = 0, idx[8];
    if (ev_import(&l, ICS, sizeof(ICS) - 1, &first) != 2 || strcmp(first.title, "Team, weekly") || strcmp(first.where, "Room 2"))
        bad = 1;
    if (ev_day(&l, 2026, 11, 14, idx, 8) != 1 || ev_day(&l, 2026, 11, 21, idx, 8) != 1 || ev_day(&l, 2026, 11, 28, idx, 8) != 1 || ev_day(&l, 2027, 0, 4, idx, 8) != 0 ||
        ev_day(&l, 2026, 11, 26, idx, 8) != 1 || ev_day(&l, 2026, 11, 27, idx, 8) != 0 || ev_day(&l, 2026, 11, 13, idx, 8) != 0)
        bad = 2;
    {                                                           /* the mark of an account: given at the import, read from the file, kept when an event is changed */
        struct evlist m = { 0 };
        static const char E1[] = "BEGIN:VEVENT\r\nUID:t1\r\nSUMMARY:One\r\nDTSTART:20261221T090000Z\r\nEND:VEVENT\r\n";
        static const char E2[] = "BEGIN:VEVENT\r\nUID:t2\r\nSUMMARY:Two\r\nX-MELLAGUI-COLOR:5\r\nDTSTART:20261222T090000Z\r\nEND:VEVENT\r\n";
        m.import_tag = 3;
        ev_import(&m, E1, sizeof(E1) - 1, NULL);
        m.import_tag = 0;
        ev_import(&m, E2, sizeof(E2) - 1, NULL);
        ev_import(&m, E1, sizeof(E1) - 1, NULL);                /* (the same event again, from nowhere: still marked) */
        if (m.n != 2 || m.v[0].tag != 3 || m.v[1].tag != 5)
            bad = 8;
        ev_free(&m);
    }
    if (!ev_add_typed(&l, 2026, 11, 14, "09.30-10:00 Coffee") || ev_add_typed(&l, 2026, 11, 14, "12:00 ") || ev_day(&l, 2026, 11, 14, idx, 8) != 2 ||
        strcmp(l.v[idx[0]].title, "Coffee") || l.v[idx[0]].end - l.v[idx[0]].start != 1800)
        bad = 3;
    struct tm at = { .tm_year = 126, .tm_mon = 11, .tm_mday = 21, .tm_hour = 9, .tm_min = 55, .tm_isdst = -1 };   /* the weekly one, a week on */
    time_t now = mktime(&at), occ = 0;
    int team = -1, hol = -1;
    for (int i = 0; i < l.n; i++) {
        if (!strcmp(l.v[i].uid, "a1"))
            team = i;
        if (!strcmp(l.v[i].uid, "a2"))
            hol = i;
    }
    if (team < 0 || hol < 0 || !ev_due(&l.v[team], now, 600, &occ) || occ != now + 300 || ev_due(&l.v[team], now - 600, 600, &occ) ||
        ev_due(&l.v[team], now + 400, 600, &occ) || ev_due(&l.v[hol], now, 600, &occ))
        bad = 5;
    at = (struct tm){ .tm_year = 126, .tm_mon = 11, .tm_mday = 24, .tm_hour = 9, .tm_min = 1, .tm_isdst = -1 };
    now = mktime(&at);
    if (hol >= 0 && (!ev_due(&l.v[hol], now, 600, &occ) || ev_due(&l.v[hol], now - 120, 600, &occ) || ev_due(&l.v[hol], now + 86400, 600, &occ)))
        bad = 6;
    static const char ASK[] = "BEGIN:VCALENDAR\nMETHOD:REQUEST\nBEGIN:VEVENT\nUID:q1\nSUMMARY:Lunch\nORGANIZER;CN=\"A: B\":mailto:anne@example.com\n"
                              "DTSTART:20261214T100000Z\nEND:VEVENT\nEND:VCALENDAR\n";
    char org[64], what[64];
    char *r = ev_reply(ASK, sizeof(ASK) - 1, "me@x.ee", "ACCEPTED", org, sizeof(org), what, sizeof(what));
    if (!r || strcmp(org, "anne@example.com") || strcmp(what, "Lunch") || !strstr(r, "METHOD:REPLY\r\n") || !strstr(r, "UID:q1\r\n") ||
        !strstr(r, "ATTENDEE;PARTSTAT=ACCEPTED:mailto:me@x.ee\r\n"))
        bad = 7;
    free(r);
    if (ev_reply(ICS, sizeof(ICS) - 1, "me@x.ee", NULL, org, sizeof(org), what, sizeof(what)))     /* (no organizer: nobody to answer) */
        bad = 8;
    static const char CANCEL[] = "BEGIN:VCALENDAR\nMETHOD:CANCEL\nBEGIN:VEVENT\nUID:a1\nDTSTART:20261214T100000Z\nEND:VEVENT\nEND:VCALENDAR\n";
    if (ev_import(&l, CANCEL, sizeof(CANCEL) - 1, NULL) != 1 || l.n != 2)
        bad = 4;
    ev_free(&l);
    if (bad)
        printf("events check failed: %d\n", bad);
    else
        puts("events selftest ok");
    return bad != 0;
}
