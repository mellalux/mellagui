/*
 * tvsubs.c - subtitles of an HLS channel (see tvsubs.h).
 */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#include <unistd.h>

#include "tvlist.h"
#include "tvsubs.h"
#include "util.h"

#define MAX_CUES 160
#define KEEP_SEGS 8                 /* segments of the playlist kept (the newest) */
#define WRAP (8589934592.0 / 90000.0)   /* the 90 kHz clock wraps after this many seconds */
#define REREAD_PREDICTED 30000      /* ms between playlist reads when the segments' addresses are guessed */

struct track {
    char uri[1024];
    struct tvfetch f;
    int what;                       /* 0 nothing running, 1 the playlist, 2 a segment */
    char out[PATH_MAX];
    struct tvsubs_seg seg[KEEP_SEGS];
    int nseg;
    double target;                  /* #EXT-X-TARGETDURATION */
    bool have_pl, guess;            /* a playlist was read; the segments' addresses can be guessed */
    long long next;                 /* the next segment to read (0 = from the playlist's end) */
    double next_pdt, next_dur;
    int64_t pl_at, retry_at;        /* when the playlist was read; not before this again */
    int fails;
};

struct tvsubs {
    double pos, wall;                /* what is shown now (tvsubs_poll's), and the wall clock then */
    char dir[PATH_MAX - 64];
    struct track t[TVSUBS_TRACKS];
    int nt;
    struct tv_cue cue[MAX_CUES];
    int ncue, nsegs;
    unsigned gen;                   /* (makes the files of an earlier following never taken for this one's) */
};

/* ---- parsing ---- */

double tvsubs_pdt(const char *s)
{
    int y, mo, d, h, mi, used = 0;
    double sec;
    if (sscanf(s, "%d-%d-%dT%d:%d:%lf%n", &y, &mo, &d, &h, &mi, &sec, &used) != 6 || y < 1970 || mo < 1 || mo > 12 || d < 1 || d > 31)
        return 0;
    struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = d, .tm_hour = h, .tm_min = mi };
    double t = (double)timegm(&tm) + sec;
    const char *z = s + used;
    int zh, zm;
    if ((*z == '+' || *z == '-') && sscanf(z + 1, "%d:%d", &zh, &zm) == 2)
        t -= (*z == '+' ? 1 : -1) * (zh * 3600.0 + zm * 60.0);
    else if ((*z == '+' || *z == '-') && strlen(z + 1) >= 4 && sscanf(z + 1, "%2d%2d", &zh, &zm) == 2)
        t -= (*z == '+' ? 1 : -1) * (zh * 3600.0 + zm * 60.0);
    return t;
}

int tvsubs_parse_playlist(const char *text, const char *base, struct tvsubs_seg *segs, int max, double *target, double from)
{
    long long seq = 0;
    double pdt = 0, dur = 0;
    bool have_dur = false;
    int n = 0;                      /* the last `max` in a ring */
    long long total = 0;
    *target = 0;
    for (const char *s = text; s && *s;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r' || s[len - 1] == ' '))
            len--;
        char line[1200];
        snprintf(line, sizeof(line), "%.*s", (int)len, s);
        if (!strncmp(line, "#EXT-X-MEDIA-SEQUENCE:", 22)) {
            seq = atoll(line + 22);
        } else if (!strncmp(line, "#EXT-X-TARGETDURATION:", 22)) {
            *target = atof(line + 22);
        } else if (!strncmp(line, "#EXT-X-PROGRAM-DATE-TIME:", 25)) {
            pdt = tvsubs_pdt(line + 25);
        } else if (!strncmp(line, "#EXTINF:", 8)) {
            dur = atof(line + 8);
            have_dur = true;
        } else if (len && line[0] != '#' && have_dur) {
            if (from > 0 && pdt > 0 && pdt + dur <= from) {     /* (before the time asked for) */
                seq++;
                pdt += dur;
                have_dur = false;
                s = e ? e + 1 : NULL;
                continue;
            }
            if (from > 0 && total == max)                   /* (the first `max` from there are enough) */
                break;
            struct tvsubs_seg *g = &segs[total % max];
            g->seq = seq;
            g->pdt = pdt;
            g->dur = dur;
            tvlist_absolute(base, line, g->uri, sizeof(g->uri));
            total++;
            seq++;
            if (pdt > 0)
                pdt += dur;
            have_dur = false;
        }
        s = e ? e + 1 : NULL;
    }
    n = total < max ? (int)total : max;
    if (total > max) {                                      /* the ring in order, oldest first */
        struct tvsubs_seg *tmp = malloc((size_t)max * sizeof(*tmp));
        if (tmp) {
            for (int i = 0; i < max; i++)
                tmp[i] = segs[(total + i) % max];
            memcpy(segs, tmp, (size_t)max * sizeof(*tmp));
            free(tmp);
        }
    }
    return n;
}

/* "01:02:03.456" or "02:03.456" -> seconds; -1 when it is not a time */
static double vtt_time(const char *s, const char **end)
{
    int a, b, used = 0;
    double c;
    if (sscanf(s, "%d:%d:%lf%n", &a, &b, &c, &used) == 3 && used > 0) {
        *end = s + used;
        return a * 3600.0 + b * 60.0 + c;
    }
    if (sscanf(s, "%d:%lf%n", &a, &c, &used) == 2 && used > 0) {
        *end = s + used;
        return a * 60.0 + c;
    }
    return -1;
}

/* the text of a cue line: tags (<c.yellow>, <i>, <00:01.000>) away, entities read; appended to out */
static void cue_text(char *out, size_t n, const char *s)
{
    size_t o = strlen(out);
    if (o && o + 1 < n)
        out[o++] = '\n';
    for (; *s && o + 1 < n; s++) {
        if (*s == '<') {
            const char *gt = strchr(s, '>');
            if (gt) {
                s = gt;
                continue;
            }
        }
        if (*s == '&') {
            static const struct { const char *e, *t; } ent[] = { { "&amp;", "&" }, { "&lt;", "<" }, { "&gt;", ">" }, { "&nbsp;", " " },
                                                                 { "&quot;", "\"" }, { "&apos;", "'" }, { "&lrm;", "" }, { "&rlm;", "" } };
            bool done = false;
            for (size_t i = 0; i < sizeof(ent) / sizeof(ent[0]) && !done; i++)
                if (!strncmp(s, ent[i].e, strlen(ent[i].e))) {
                    for (const char *t = ent[i].t; *t && o + 1 < n; t++)
                        out[o++] = *t;
                    s += strlen(ent[i].e) - 1;
                    done = true;
                }
            if (done)
                continue;
        }
        out[o++] = *s;
    }
    while (o && (out[o - 1] == ' ' || out[o - 1] == '\n'))
        o--;
    out[o] = 0;
}

int tvsubs_parse_vtt(const char *text, double pdt, struct tv_cue *out, int max)
{
    double local = 0, mpegts = -1;
    int n = 0;
    struct tv_cue cur = { 0 };             /* (a blank line may come before any cue, as after the header) */
    bool in_cue = false, skip_block = false;
    for (const char *s = text; s;) {
        const char *e = strchr(s, '\n');
        size_t len = e ? (size_t)(e - s) : strlen(s);
        while (len && (s[len - 1] == '\r'))
            len--;
        char line[1200];
        snprintf(line, sizeof(line), "%.*s", (int)len, s);
        if (!len) {                                         /* a blank line ends a block */
            bool words = false;                             /* ("-", "..." alone are not shown) */
            for (const unsigned char *q = (const unsigned char *)cur.text; *q && !words; q++)
                words = *q >= 0x80 || (*q >= '0' && *q <= '9') || ((*q | 32) >= 'a' && (*q | 32) <= 'z');
            if (in_cue && words && n < max)
                out[n++] = cur;
            in_cue = skip_block = false;
        } else if (in_cue) {
            cue_text(cur.text, sizeof(cur.text), line);
        } else if (skip_block) {
        } else if (!strncmp(line, "X-TIMESTAMP-MAP=", 16)) {
            const char *m = strstr(line, "MPEGTS:"), *l = strstr(line, "LOCAL:"), *end;
            if (m)
                mpegts = (double)(strtoull(m + 7, NULL, 10) % 8589934592ull) / 90000.0;
            if (l) {
                double v = vtt_time(l + 6, &end);
                local = v >= 0 ? v : 0;
            }
        } else if (!strncmp(line, "NOTE", 4) || !strncmp(line, "STYLE", 5) || !strncmp(line, "REGION", 6)) {
            skip_block = true;
        } else if (strstr(line, "-->")) {
            const char *end;
            double a = vtt_time(line, &end);
            const char *arrow = strstr(line, "-->");
            double b = arrow ? vtt_time(arrow + 3 + strspn(arrow + 3, " \t"), &end) : -1;
            if (a < 0 || b < a)
                continue;
            memset(&cur, 0, sizeof(cur));
            cur.t0 = pdt > 0 ? pdt + a - local : 0;
            cur.t1 = pdt > 0 ? pdt + b - local : 0;
            cur.m0 = mpegts >= 0 ? fmod(mpegts + a - local + WRAP, WRAP) : 0;
            cur.m1 = mpegts >= 0 ? cur.m0 + (b - a) : -1;
            cur.line = -1;
            const char *ln = strstr(end, "line:");
            if (ln) {
                int v = atoi(ln + 5);
                const char *pc = strchr(ln, '%');
                cur.line = pc && pc < ln + 10 ? LM_CLAMP(v, 0, 100) : v < 0 ? 100 : LM_CLAMP(v * 6, 0, 100);   /* (a line number: some 16 lines) */
            }
            in_cue = true;
        }
        s = e ? e + 1 : NULL;
    }
    return n;
}

bool tvsubs_guess_uri(const char *uri, long long known, long long seq, char *out, size_t n)
{
    char num[32];
    snprintf(num, sizeof(num), "%lld", known);
    const char *q = strchr(uri, '?'), *hit = NULL;
    size_t limit = q ? (size_t)(q - uri) : strlen(uri);    /* (the number in the path, not in the query) */
    for (const char *p = uri; (p = strstr(p, num)) && (size_t)(p - uri) + strlen(num) <= limit; p++)
        if ((p == uri || p[-1] < '0' || p[-1] > '9') && (p[strlen(num)] < '0' || p[strlen(num)] > '9'))
            hit = p;
    if (!hit)
        return false;
    int w = snprintf(out, n, "%.*s%lld%s", (int)(hit - uri), uri, seq, hit + strlen(num));
    return w > 0 && (size_t)w < n;
}

static bool same_time(const struct tv_cue *a, const struct tv_cue *b, double slack)
{
    if (a->t1 > 0 && b->t1 > 0)
        return b->t0 <= a->t1 + slack && b->t1 >= a->t0 - slack;
    if (a->m1 >= 0 && b->m1 >= 0) {
        double d0 = remainder(b->m0 - a->m1, WRAP), d1 = remainder(b->m1 - a->m0, WRAP);
        return d0 <= slack && d1 >= -slack;
    }
    return false;
}

int tvsubs_merge(struct tv_cue *v, int n, int cap, const struct tv_cue *c)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(v[i].text, c->text) && same_time(&v[i], c, 0.15)) {
            v[i].track = LM_MIN(v[i].track, c->track);
            if (v[i].t1 > 0 && c->t1 > 0) {
                v[i].t0 = fmin(v[i].t0, c->t0);
                v[i].t1 = fmax(v[i].t1, c->t1);
            }
            if (v[i].m1 >= 0 && c->m1 >= 0) {
                if (remainder(c->m0 - v[i].m0, WRAP) < 0)
                    v[i].m0 = c->m0;
                double end = v[i].m0 + fmax(remainder(c->m1 - v[i].m0, WRAP), remainder(v[i].m1 - v[i].m0, WRAP));
                v[i].m1 = end;
            }
            return n;
        }
    if (n == cap) {                                         /* full: the oldest goes */
        memmove(v, v + 1, (size_t)(n - 1) * sizeof(*v));
        n--;
    }
    v[n++] = *c;
    return n;
}

/* ---- fetching ---- */

struct tvsubs *tvsubs_new(const char *dir)
{
    struct tvsubs *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    if (dir)
        snprintf(s->dir, sizeof(s->dir), "%s", dir);
    else
        tvcache_path(s->dir, sizeof(s->dir), "subs/");
    size_t l = strlen(s->dir);
    if (l && s->dir[l - 1] == '/')
        s->dir[l - 1] = 0;
    mkdir(s->dir, 0700);                                    /* (a folder of its own: made here when it is not there) */
    return s;
}

static void stop_all(struct tvsubs *s)
{
    for (int i = 0; i < s->nt; i++) {
        tvfetch_cancel(&s->t[i].f);
        s->t[i].what = 0;
    }
}

void tvsubs_free(struct tvsubs *s)
{
    if (!s)
        return;
    stop_all(s);
    free(s);
}

void tvsubs_follow(struct tvsubs *s, const char *const *uris, int n)
{
    if (!s)
        return;
    stop_all(s);
    memset(s->t, 0, sizeof(s->t));
    s->nt = 0;
    s->ncue = s->nsegs = 0;
    s->gen++;
    for (int i = 0; i < n && s->nt < TVSUBS_TRACKS; i++)
        if (uris[i] && uris[i][0]) {
            struct track *t = &s->t[s->nt];
            char u[sizeof(t->uri)];                        /* (uris may be our own tracks' addresses) */
            snprintf(u, sizeof(u), "%s", uris[i]);
            memcpy(t->uri, u, sizeof(u));
            char o[sizeof(t->out)];
            snprintf(o, sizeof(o), "%s/t%d-%u", s->dir, s->nt, s->gen);
            memcpy(t->out, o, sizeof(o));
            s->nt++;
        }
}

/* the position on the wall clock (ERR's), else 0 */
static double clock_pos(const struct tvsubs *s) { return s->pos > 0 && fabs(s->pos - s->wall) < 86400 ? s->pos : 0; }

/* the playlist just read: where to go on from */
static void took_playlist(const struct tvsubs *s, struct track *t, const char *text, int64_t now)
{
    double target, from = clock_pos(s);
    struct tvsubs_seg seg[KEEP_SEGS];
    int n = tvsubs_parse_playlist(text, t->uri, seg, KEEP_SEGS, &target, from > 0 ? from - 4 : 0);
    if (n <= 0 && from > 0)                                 /* (the position is past its end: its last ones) */
        n = tvsubs_parse_playlist(text, t->uri, seg, KEEP_SEGS, &target, 0);
    t->pl_at = now;
    if (n <= 0)
        return;
    memcpy(t->seg, seg, sizeof(seg));
    t->nseg = n;
    t->target = target > 0 ? target : 6;
    t->have_pl = true;
    char g[1024];
    t->guess = tvsubs_guess_uri(seg[n - 1].uri, seg[n - 1].seq, seg[n - 1].seq + 1, g, sizeof(g));
    if (from > 0)
        t->next = seg[0].seq;                               /* (from a little before what is shown) */
    else if (!t->next || t->next < seg[0].seq || t->next > seg[n - 1].seq + 50)
        t->next = seg[LM_MAX(0, n - 5)].seq;                /* (ffmpeg starts some three segments back: the cues from a little before) */
}

/* where segment t->next is and when it starts; false when it is not known */
static bool locate(struct track *t, char *uri, size_t n, double *pdt, double *dur)
{
    for (int i = 0; i < t->nseg; i++)
        if (t->seg[i].seq == t->next) {
            snprintf(uri, n, "%s", t->seg[i].uri);
            *pdt = t->seg[i].pdt;
            *dur = t->seg[i].dur;
            return true;
        }
    const struct tvsubs_seg *last = &t->seg[t->nseg - 1];
    if (!t->guess || t->next <= last->seq)
        return false;
    if (!tvsubs_guess_uri(last->uri, last->seq, t->next, uri, n))
        return false;
    *dur = last->dur > 0 ? last->dur : t->target;
    *pdt = last->pdt > 0 ? last->pdt + (double)(t->next - last->seq) * *dur : 0;
    return true;
}

static void start_track(const struct tvsubs *s, struct track *t, int64_t now)
{
    if (t->what || now < t->retry_at)
        return;
    double wall = (double)time(NULL), from = clock_pos(s);
    if (from <= 0 && s->pos <= 0 && !t->have_pl && now < t->pl_at)
        return;
    int64_t reread = t->guess ? REREAD_PREDICTED : (int64_t)(t->target * 1000);
    char uri[1024];
    double pdt = 0, dur = 0;
    bool known = t->have_pl && locate(t, uri, sizeof(uri), &pdt, &dur);
    if (known && from > 0 && pdt > 0 && (pdt > from + 60 || pdt + dur < from - 30)) {
        t->have_pl = false;                                 /* (what is shown went elsewhere - a new start: from the playlist again) */
        t->next = 0;
        known = false;
    }
    if (known && from > 0 && pdt > from + 20)
        return;                                             /* (far enough ahead of the picture: no hurry) */
    if (known && (pdt <= 0 || wall >= pdt + dur + 0.4 || t->next < t->seg[t->nseg - 1].seq + 1)) {   /* a segment that is there */
        char out[PATH_MAX + 8];
        snprintf(out, sizeof(out), "%s.vtt", t->out);
        if (tvfetch_start(&t->f, uri, out, 10)) {
            t->what = 2;
            t->next_pdt = pdt;
            t->next_dur = dur;
        } else {
            t->retry_at = now + 5000;
        }
        return;
    }
    if (!t->have_pl || now >= t->pl_at + reread || (!known && t->have_pl)) {
        if (t->have_pl && !known && now < t->pl_at + (int64_t)(t->target * 500))
            return;                                         /* (not in the playlist yet: wait half a segment) */
        char out[PATH_MAX + 8];
        snprintf(out, sizeof(out), "%s.m3u8", t->out);
        if (tvfetch_start(&t->f, t->uri, out, 15))
            t->what = 1;
        else
            t->retry_at = now + 5000;
    }
}

bool tvsubs_poll(struct tvsubs *s, int64_t now, double pos, double wall)
{
    if (!s)
        return false;
    s->pos = pos;
    s->wall = wall;
    bool changed = false;
    double newest = 0;
    for (int i = 0; i < s->nt; i++) {
        struct track *t = &s->t[i];
        if (t->what) {
            int r = tvfetch_poll(&t->f);
            if (r == 0)
                continue;
            int what = t->what;
            t->what = 0;
            char path[PATH_MAX + 8];
            snprintf(path, sizeof(path), "%s.%s", t->out, what == 1 ? "m3u8" : "vtt");
            char *text = r > 0 ? tvlist_read_file(path, what == 1 ? (8 << 20) : (256 << 10), NULL) : NULL;
            unlink(path);
            if (what == 1) {
                if (text)
                    took_playlist(s, t, text, now);
                else
                    t->retry_at = now + 3000;
            } else if (text && !strncmp(text + (strncmp(text, "\xEF\xBB\xBF", 3) ? 0 : 3), "WEBVTT", 6)) {
                struct tv_cue c[32];
                int n = tvsubs_parse_vtt(text, t->next_pdt, c, 32);
                for (int k = 0; k < n; k++) {
                    c[k].track = i;
                    s->ncue = tvsubs_merge(s->cue, s->ncue, MAX_CUES, &c[k]);
                }
                changed |= n > 0;
                s->nsegs++;
                t->next++;
                t->fails = 0;
                newest = fmax(newest, t->next_pdt);
            } else if (++t->fails >= 4) {                   /* not there: on to the next, and the playlist again */
                t->next++;
                t->fails = 0;
                t->pl_at = 0;
            } else {
                t->retry_at = now + 1000;
            }
            free(text);
        }
        if (s->pos > 0 || t->have_pl)                       /* (the first playlist read once the position is known) */
            start_track(s, t, now);
    }
    if (newest > 0) {                                       /* the cues long past go */
        int k = 0;
        for (int i = 0; i < s->ncue; i++)
            if (s->cue[i].t1 <= 0 || s->cue[i].t1 > newest - 300)
                s->cue[k++] = s->cue[i];
        s->ncue = k;
    }
    return changed;
}

int tvsubs_timeout(const struct tvsubs *s, int64_t now)
{
    if (!s || !s->nt)
        return -1;
    int best = 1000;
    for (int i = 0; i < s->nt; i++) {
        const struct track *t = &s->t[i];
        if (t->what)
            return 100;                                     /* (a fetch runs: reaped soon) */
        if (t->retry_at > now)
            best = LM_MIN(best, (int)(t->retry_at - now));
    }
    return LM_MAX(best, 50);
}

int tvsubs_at(const struct tvsubs *s, double pos, double wall, const struct tv_cue **out, int max)
{
    if (!s || pos <= 0)
        return 0;
    bool clock = fabs(pos - wall) < 86400;
    double pm = fmod(pos, WRAP);
    int pick = TVSUBS_TRACKS;                               /* the first rendition with a cue near: from -8 s to now */
    for (int i = 0; i < s->ncue; i++) {
        const struct tv_cue *c = &s->cue[i];
        bool near;
        if (clock)
            near = c->t1 > 0 && pos >= c->t0 && pos < c->t1 + 8;
        else
            near = c->m1 >= 0 && remainder(pm - c->m0, WRAP) >= 0 && remainder(pm - c->m0, WRAP) < c->m1 - c->m0 + 8;
        if (near)
            pick = LM_MIN(pick, c->track);
    }
    int n = 0;
    for (int i = 0; i < s->ncue && n < max; i++) {
        const struct tv_cue *c = &s->cue[i];
        bool on;
        if (clock)
            on = c->t1 > 0 && pos >= c->t0 && pos < c->t1;
        else
            on = c->m1 >= 0 && remainder(pm - c->m0, WRAP) >= 0 && remainder(pm - c->m0, WRAP) < c->m1 - c->m0;
        if (!on || c->track != pick)
            continue;
        bool dup = false;
        for (int k = 0; k < n && !dup; k++)
            dup = !strcmp(out[k]->text, c->text);
        if (!dup)
            out[n++] = c;
    }
    for (int i = 1; i < n; i++)                             /* top to bottom */
        for (int k = i; k > 0 && out[k - 1]->line > out[k]->line; k--) {
            const struct tv_cue *x = out[k];
            out[k] = out[k - 1];
            out[k - 1] = x;
        }
    return n;
}

void tvsubs_stats(const struct tvsubs *s, int *tracks, int *cues, int *segments)
{
    *tracks = s ? s->nt : 0;
    *cues = s ? s->ncue : 0;
    *segments = s ? s->nsegs : 0;
}
