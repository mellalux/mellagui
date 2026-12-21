/* score.c - see score.h. */
#include "score.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct score_meter score_meters[SCORE_METERS] = { { 4, 4 }, { 3, 4 }, { 2, 4 }, { 6, 8 }, { 3, 8 } };

bool score_init(struct score *s)
{
    memset(s, 0, sizeof(*s));
    s->bpm = 100;
    s->vel = SCORE_MF;
    s->n = malloc(SCORE_MAX * sizeof(*s->n));
    return s->n != NULL;
}

void score_free(struct score *s)
{
    for (int i = 0; i < s->undos; i++)
        free(s->undo[i].n);
    for (int i = 0; i < s->redos; i++)
        free(s->redo[i].n);
    free(s->n);
    memset(s, 0, sizeof(*s));
}

void score_clear(struct score *s)
{
    s->count = 0;
    s->cursor = 0;
    s->key = 0;
}

/* the piece as it is onto a stack; the oldest goes when it is full */
static void keep(const struct score *s, struct score_step *stack, int *depth)
{
    struct score_step st = { malloc((size_t)(s->count ? s->count : 1) * sizeof(*s->n)), s->count, s->meter, s->cursor, s->key };
    if (!st.n)
        return;
    memcpy(st.n, s->n, (size_t)s->count * sizeof(*s->n));
    if (*depth == SCORE_UNDO) {
        free(stack[0].n);
        memmove(stack, stack + 1, (SCORE_UNDO - 1) * sizeof(stack[0]));
        (*depth)--;
    }
    stack[(*depth)++] = st;
}

static void bring_back(struct score *s, struct score_step st)
{
    memcpy(s->n, st.n, (size_t)st.count * sizeof(*s->n));
    s->count = st.count;
    s->meter = st.meter;
    s->cursor = st.cursor;
    s->key = st.key;
    free(st.n);
}

void score_snapshot(struct score *s)
{
    keep(s, s->undo, &s->undos);
    while (s->redos)                                    /* a new change: what was undone is gone */
        free(s->redo[--s->redos].n);
}

bool score_undo(struct score *s)
{
    if (!s->undos)
        return false;
    keep(s, s->redo, &s->redos);
    bring_back(s, s->undo[--s->undos]);
    return true;
}

bool score_redo(struct score *s)
{
    if (!s->redos)
        return false;
    keep(s, s->undo, &s->undos);
    bring_back(s, s->redo[--s->redos]);
    return true;
}

static bool put_note(struct score *s, struct score_note in)
{
    int32_t tick = in.tick;
    int len = in.len, note = in.note;
    if (tick < 0 || len <= 0 || note < 21 || note > 108)
        return false;
    int at = 0;
    while (at < s->count && s->n[at].tick <= tick) {
        if (s->n[at].tick == tick && s->n[at].note == note && s->n[at].voice == in.voice) {
            s->n[at] = in;
            return true;
        }
        at++;
    }
    if (s->count >= SCORE_MAX)
        return false;
    memmove(s->n + at + 1, s->n + at, (size_t)(s->count - at) * sizeof(*s->n));
    s->n[at] = in;
    s->count++;
    return true;
}

bool score_add(struct score *s, int32_t tick, int len, int note, int hand, bool flat)
{
    if (len > 30000)
        return false;
    return put_note(s, (struct score_note){ tick, (int16_t)len, (uint8_t)note, (uint8_t)hand, flat, (uint8_t)(s->vel > 0 ? s->vel : SCORE_MF), (uint8_t)s->art, (uint8_t)s->voice });
}

const char *const score_dynamic_name[6] = { "pp", "p", "mp", "mf", "f", "ff" };

int score_dynamic(int vel)
{
    static const int level[6] = { SCORE_PP, SCORE_P, SCORE_MP, SCORE_MF, SCORE_F, SCORE_FF };
    int best = 0;
    for (int i = 1; i < 6; i++)
        if (abs(vel - level[i]) < abs(vel - level[best]))
            best = i;
    return best;
}

/* how long and how hard a note really sounds: a staccato one half as long, an accented one stronger */
static int play_len(const struct score_note *n) { return n->art & SCORE_STACCATO ? (n->len > 24 ? n->len / 2 : n->len * 2 / 3) : n->len; }
static int play_vel(const struct score_note *n)
{
    int v = n->vel ? n->vel : SCORE_MF;
    return n->art & SCORE_ACCENT ? (v + 25 > 127 ? 127 : v + 25) : v;
}

int score_set_voice(struct score *s, int32_t from, int32_t to, int voice)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            s->n[i].voice = (uint8_t)(voice != 0);
            count++;
        }
    return count;
}

int score_set_art(struct score *s, int32_t from, int32_t to, int mask, bool on)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            s->n[i].art = (uint8_t)(on ? s->n[i].art | mask : s->n[i].art & ~mask);
            count++;
        }
    return count;
}

int score_set_vel(struct score *s, int32_t from, int32_t to, int vel)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            s->n[i].vel = (uint8_t)(vel < 1 ? 1 : vel > 127 ? 127 : vel);
            count++;
        }
    return count;
}

const char *score_key_name(int key, char *out, size_t size)
{
    static const char *const major[15] = { "Cb", "Gb", "Db", "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#" };
    static const char *const minor[15] = { "Ab", "Eb", "Bb", "F", "C", "G", "D", "A", "E", "B", "F#", "C#", "G#", "D#", "A#" };
    key = key < -7 ? -7 : key > 7 ? 7 : key;
    snprintf(out, size, "%s major / %s minor", major[key + 7], minor[key + 7]);
    return out;
}

int score_find(const struct score *s, int32_t from, int32_t to, int note)
{
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick <= to && s->n[i].note == note)
            return i;
    return -1;
}

void score_remove(struct score *s, int i)
{
    if (i < 0 || i >= s->count)
        return;
    memmove(s->n + i, s->n + i + 1, (size_t)(s->count - i - 1) * sizeof(*s->n));
    s->count--;
}

bool score_delete_back(struct score *s)
{
    int32_t last = -1;
    for (int i = 0; i < s->count && s->n[i].tick < s->cursor; i++)
        last = s->n[i].tick;
    if (last < 0) {
        s->cursor = 0;
        return false;
    }
    for (int i = s->count - 1; i >= 0; i--)
        if (s->n[i].tick == last)
            score_remove(s, i);
    s->cursor = last;
    return true;
}

int score_move(struct score *s, int32_t from, int32_t to, int semis)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            int note = s->n[i].note + semis;
            if (note < 21 || note > 108)
                return -1;
            count++;
        }
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to)
            s->n[i].note = (uint8_t)(s->n[i].note + semis);
    return count;
}

int score_copy(const struct score *s, int32_t from, int32_t to, struct score_clip *clip)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        count += s->n[i].tick >= from && s->n[i].tick < to;
    if (!count)
        return 0;                                       /* (what was copied before stays) */
    struct score_note *n = malloc((size_t)count * sizeof(*n));
    if (!n)
        return 0;
    int k = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            n[k] = s->n[i];
            n[k++].tick -= from;
        }
    free(clip->n);
    *clip = (struct score_clip){ n, count, to - from };
    return count;
}

void score_erase(struct score *s, int32_t from, int32_t to)
{
    for (int i = s->count - 1; i >= 0; i--)
        if (s->n[i].tick >= from && s->n[i].tick < to)
            score_remove(s, i);
}

void score_paste(struct score *s, int32_t at, const struct score_clip *clip)
{
    score_erase(s, at, at + clip->span);
    for (int i = 0; i < clip->count; i++) {
        const struct score_note *n = &clip->n[i];
        put_note(s, (struct score_note){ at + n->tick, n->len, n->note, n->hand, n->flat, n->vel, n->art, n->voice });
    }
}

int score_bar(const struct score *s) { return score_meters[s->meter].num * SCORE_PPQ * 4 / score_meters[s->meter].den; }

int32_t score_end(const struct score *s)
{
    int32_t end = 0;
    for (int i = 0; i < s->count; i++)
        end = s->n[i].tick + s->n[i].len > end ? s->n[i].tick + s->n[i].len : end;
    return end;
}

double score_ms(const struct score *s, int32_t tick) { return tick * 60000.0 / (s->bpm * SCORE_PPQ); }

bool score_to_song(const struct score *s, const char *title, struct song *out)
{
    memset(out, 0, sizeof(*out));
    if (!s->count)
        return false;
    snprintf(out->title, sizeof(out->title), "%s", title);
    out->notes = malloc((size_t)s->count * sizeof(*out->notes));
    int beat = SCORE_PPQ * 4 / score_meters[s->meter].den, per = score_meters[s->meter].num;
    int beats = score_end(s) / beat + 2 * per + 1;
    out->beats = malloc((size_t)beats * sizeof(*out->beats));
    if (!out->notes || !out->beats) {
        song_free(out);
        return false;
    }
    for (int i = 0; i < s->count; i++) {
        const struct score_note *n = &s->n[i];
        int32_t start = (int32_t)score_ms(s, n->tick), dur = (int32_t)score_ms(s, play_len(n));
        out->notes[i] = (struct song_note){ start, dur, n->note, (uint8_t)play_vel(n), n->hand };
        out->length = start + dur > out->length ? start + dur : out->length;
    }
    out->n = s->count;
    for (int i = 0; i < beats; i++)
        out->beats[i] = (struct song_beat){ (int32_t)score_ms(s, i * beat), i % per == 0, (uint8_t)per };
    out->nbeats = beats;
    out->unit = score_meters[s->meter].den;
    return true;
}

/* where `ms` of a song lies, in ticks: by its beats */
static double tick_of(const struct song *s, int32_t ms, int beat)
{
    if (s->nbeats < 2)
        return ms * (double)SCORE_PPQ / 500.0;
    int k = 0;
    while (k + 2 < s->nbeats && s->beats[k + 1].ms <= ms)
        k++;
    double len = s->beats[k + 1].ms - s->beats[k].ms;
    return (k + (ms - s->beats[k].ms) / (len > 0 ? len : 500)) * beat;
}

bool score_from_song(struct score *s, const struct song *in)
{
    if (!in || !in->n)
        return false;
    int per = in->nbeats ? in->beats[0].per : 4, den = in->unit == 8 ? 8 : 4;
    s->meter = 0;
    for (int i = 0; i < SCORE_METERS; i++)
        if (score_meters[i].num == per && score_meters[i].den == den)
            s->meter = i;
    int beat = SCORE_PPQ * 4 / score_meters[s->meter].den;
    if (in->nbeats > 1) {
        int ms = in->beats[1].ms - in->beats[0].ms;
        s->bpm = ms > 0 ? (int)(60000.0 * beat / SCORE_PPQ / ms + 0.5) : 100;
    }
    s->bpm = s->bpm < 30 ? 30 : s->bpm > 260 ? 260 : s->bpm;
    score_clear(s);
    s->key = in->key < -7 ? -7 : in->key > 7 ? 7 : in->key;                      /* (a key signature of the file) */
    for (int i = 0; i < in->n && s->count < SCORE_MAX; i++) {
        const struct song_note *n = &in->notes[i];
        double a = tick_of(in, n->start, beat), b = tick_of(in, n->start + n->dur, beat);
        int32_t tick = (int32_t)((a + 6) / 12) * 12;
        int len = (int)((b - a + 6) / 12) * 12;
        int keep_vel = s->vel, keep_art = s->art, keep_voice = s->voice;
        static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
        s->vel = n->vel ? n->vel : SCORE_MF;
        s->art = 0;
        s->voice = 0;
        score_add(s, tick < 0 ? 0 : tick, len < 12 ? 12 : len > 30000 ? 30000 : len, n->note, n->hand, s->key < 0 && black[n->note % 12]);
        s->vel = keep_vel;
        s->art = keep_art;
        s->voice = keep_voice;
    }
    return s->count > 0;
}

struct mid { uint8_t *p; size_t len, cap; };

static void put(struct mid *m, const void *data, size_t n)
{
    if (m->len + n <= m->cap)
        memcpy(m->p + m->len, data, n);
    m->len += n;
}

static void byte(struct mid *m, int b) { put(m, &(uint8_t){ (uint8_t)b }, 1); }

static void varnum(struct mid *m, uint32_t v)
{
    for (int shift = 28; shift > 0; shift -= 7)
        if (v >> shift)
            byte(m, 0x80 | ((v >> shift) & 0x7f));
    byte(m, v & 0x7f);
}

struct event { int32_t tick; uint8_t on, note, vel; };

static int by_time(const void *x, const void *y)
{
    const struct event *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : (int)a->on - (int)b->on;      /* a key is let go before it is struck again */
}

static void track(struct mid *m, const struct score *s, int hand, struct event *ev)
{
    put(m, "MTrk\0\0\0\0", 8);
    size_t from = m->len;
    const char *name = hand == HAND_LEFT ? "Left hand" : "Right hand";
    varnum(m, 0);
    byte(m, 0xff), byte(m, 3), byte(m, (int)strlen(name));
    put(m, name, strlen(name));
    if (hand == HAND_RIGHT) {                                   /* the tempo and the time signature */
        uint32_t us = 60000000u / (uint32_t)s->bpm;
        int den = score_meters[s->meter].den;
        uint8_t head[] = { 0, 0xff, 0x51, 3, (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us,
                           0, 0xff, 0x58, 4, (uint8_t)score_meters[s->meter].num, (uint8_t)(den == 8 ? 3 : 2), 24, 8,
                           0, 0xff, 0x59, 2, (uint8_t)(int8_t)s->key, 0 };
        put(m, head, sizeof(head));
    }
    int k = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].hand == hand) {
            ev[k++] = (struct event){ s->n[i].tick, 1, s->n[i].note, (uint8_t)play_vel(&s->n[i]) };
            ev[k++] = (struct event){ s->n[i].tick + play_len(&s->n[i]), 0, s->n[i].note, 0 };
        }
    qsort(ev, (size_t)k, sizeof(*ev), by_time);
    int32_t at = 0;
    for (int i = 0; i < k; i++) {
        varnum(m, (uint32_t)(ev[i].tick - at));
        at = ev[i].tick;
        byte(m, ev[i].on ? 0x90 : 0x80), byte(m, ev[i].note), byte(m, ev[i].on ? ev[i].vel : 0);
    }
    put(m, "\0\xff\x2f\0", 4);
    uint32_t size = (uint32_t)(m->len - from);
    if (m->len <= m->cap)
        for (int i = 0; i < 4; i++)
            m->p[from - 4 + i] = (uint8_t)(size >> (24 - 8 * i));
}

bool score_save(const struct score *s, const char *path)
{
    struct mid m = { malloc(SCORE_MAX * 16 + 256), 0, SCORE_MAX * 16 + 256 };
    struct event *ev = malloc(2 * SCORE_MAX * sizeof(*ev));
    bool ok = false;
    if (m.p && ev && s->count) {
        static const uint8_t head[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0, SCORE_PPQ };
        put(&m, head, sizeof(head));
        track(&m, s, HAND_RIGHT, ev);
        track(&m, s, HAND_LEFT, ev);
        FILE *f = fopen(path, "wb");
        if (f) {
            ok = fwrite(m.p, 1, m.len, f) == m.len;
            ok = fclose(f) == 0 && ok;
        }
    }
    free(m.p);
    free(ev);
    return ok;
}

/* ---- MusicXML ---- */

static const int xml_std[] = { 192, 144, 96, 72, 48, 36, 24, 12, 6 };

static const char *xml_type(int d, bool *dot)
{
    *dot = false;
    switch (d) {
    case 192: return "whole";
    case 144: *dot = true; return "half";
    case 96: return "half";
    case 72: *dot = true; return "quarter";
    case 48: return "quarter";
    case 36: *dot = true; return "eighth";
    case 24: return "eighth";
    case 18: *dot = true; return "16th";
    case 12: return "16th";
    case 6: return "32nd";
    default: return NULL;
    }
}

struct xev { int32_t tick; int dur, nominal; uint8_t tie_in, tie_out, trip; int nn; const struct score_note *nt[12]; };
#define XEV_MAX 600

static int by_xev(const void *x, const void *y)
{
    const struct xev *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : a->dur - b->dur;
}

static void xml_escape(FILE *f, const char *s)
{
    for (; *s; s++)
        switch (*s) {
        case '<': fputs("&lt;", f); break;
        case '>': fputs("&gt;", f); break;
        case '&': fputs("&amp;", f); break;
        case '"': fputs("&quot;", f); break;
        default: fputc(*s, f);
        }
}

static void xml_rest(FILE *f, int dur, int voice, int staff, bool whole_measure)
{
    bool dot = false;
    const char *type = whole_measure ? NULL : xml_type(dur, &dot);
    fprintf(f, "      <note>\n        <rest%s/>\n        <duration>%d</duration>\n        <voice>%d</voice>\n", whole_measure ? " measure=\"yes\"" : "", dur, voice);
    if (type)
        fprintf(f, "        <type>%s</type>\n%s", type, dot ? "        <dot/>\n" : "");
    fprintf(f, "        <staff>%d</staff>\n      </note>\n", staff);
}

static void xml_gap(FILE *f, int from, int to, int voice, int staff)
{
    while (to - from >= 6) {
        int d = 6;
        for (size_t q = 0; q < sizeof(xml_std) / sizeof(xml_std[0]); q++)
            if (xml_std[q] <= to - from) {
                d = xml_std[q];
                break;
            }
        xml_rest(f, d, voice, staff, false);
        from += d;
    }
}

static void xml_event(FILE *f, const struct xev *e, int voice, int staff, bool key_flats)
{
    static const char *const sharp_step[12] = { "C", "C", "D", "D", "E", "F", "F", "G", "G", "A", "A", "B" };
    static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
    (void)key_flats;
    for (int k = 0; k < e->nn; k++) {
        const struct score_note *n = e->nt[k];
        int pc = n->note % 12, flat = black[pc] && n->flat;
        const char *step = flat ? sharp_step[pc + 1] : sharp_step[pc];
        bool dot = false;
        const char *type = xml_type(e->nominal, &dot);
        fprintf(f, "      <note>\n");
        if (k)
            fprintf(f, "        <chord/>\n");
        fprintf(f, "        <pitch>\n          <step>%s</step>\n", step);
        if (black[pc])
            fprintf(f, "          <alter>%d</alter>\n", flat ? -1 : 1);
        fprintf(f, "          <octave>%d</octave>\n        </pitch>\n        <duration>%d</duration>\n", n->note / 12 - 1, e->dur);
        if (e->tie_in)
            fprintf(f, "        <tie type=\"stop\"/>\n");
        if (e->tie_out)
            fprintf(f, "        <tie type=\"start\"/>\n");
        fprintf(f, "        <voice>%d</voice>\n", voice);
        if (type)
            fprintf(f, "        <type>%s</type>\n%s", type, dot ? "        <dot/>\n" : "");
        if (e->trip)
            fprintf(f, "        <time-modification>\n          <actual-notes>3</actual-notes>\n          <normal-notes>2</normal-notes>\n        </time-modification>\n");
        fprintf(f, "        <staff>%d</staff>\n", staff);
        if (e->tie_in || e->tie_out || (n->art & (SCORE_STACCATO | SCORE_ACCENT))) {
            fprintf(f, "        <notations>\n");
            if (e->tie_in)
                fprintf(f, "          <tied type=\"stop\"/>\n");
            if (e->tie_out)
                fprintf(f, "          <tied type=\"start\"/>\n");
            if (n->art & (SCORE_STACCATO | SCORE_ACCENT)) {
                fprintf(f, "          <articulations>\n");
                if (n->art & SCORE_STACCATO)
                    fprintf(f, "            <staccato/>\n");
                if (n->art & SCORE_ACCENT)
                    fprintf(f, "            <accent/>\n");
                fprintf(f, "          </articulations>\n");
            }
            fprintf(f, "        </notations>\n");
        }
        fprintf(f, "      </note>\n");
    }
}

/* the events of one hand in one bar, cut at the bar lines and into the lengths a note can have */
static int xml_events(const struct score *s, int hand, int voice, int32_t from, int32_t to, struct xev *ev)
{
    int count = 0;
    for (int i = 0; i < s->count; i++) {
        const struct score_note *n = &s->n[i];
        if (n->hand != hand || n->voice != voice || n->tick >= to || n->tick + n->len <= from)
            continue;
        int32_t st = n->tick > from ? n->tick : from, en = n->tick + n->len < to ? n->tick + n->len : to;
        int pieces[64], np = 0;
        bool trip = n->art & SCORE_TRIPLET;
        if (trip) {
            pieces[np++] = en - st;
        } else {
            for (int32_t rest = en - st; rest >= 6 && np < 64;) {
                int d = 6;
                for (size_t q = 0; q < sizeof(xml_std) / sizeof(xml_std[0]); q++)
                    if (xml_std[q] <= rest) {
                        d = xml_std[q];
                        break;
                    }
                pieces[np++] = d;
                rest -= d;
            }
        }
        int32_t at = st;
        for (int p = 0; p < np; p++) {
            int nominal = trip ? pieces[p] * 3 / 2 : pieces[p];
            uint8_t tie_in = n->tick < st || p > 0, tie_out = en < n->tick + n->len || p + 1 < np;
            int e = -1;
            for (int k = 0; k < count; k++)
                if (ev[k].tick == at && ev[k].dur == pieces[p] && ev[k].trip == trip && ev[k].tie_in == tie_in && ev[k].tie_out == tie_out && ev[k].nn < 12)
                    e = k;
            if (e < 0 && count < XEV_MAX) {
                e = count++;
                ev[e] = (struct xev){ at, pieces[p], nominal, tie_in, tie_out, trip, 0, { NULL } };
            }
            if (e >= 0 && ev[e].nn < 12)
                ev[e].nt[ev[e].nn++] = n;
            at += pieces[p];
        }
    }
    qsort(ev, (size_t)count, sizeof(*ev), by_xev);
    return count;
}

bool score_save_xml(const struct score *s, const char *title, const char *path)
{
    if (!s->count)
        return false;
    FILE *f = fopen(path, "w");
    struct xev *ev = malloc(XEV_MAX * sizeof(*ev));
    if (!f || !ev) {
        if (f)
            fclose(f);
        free(ev);
        return false;
    }
    int bar = score_bar(s), bars = (score_end(s) + bar - 1) / bar, prev_level = -1;
    bars = bars < 1 ? 1 : bars;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 3.1 Partwise//EN\" "
               "\"http://www.musicxml.org/dtds/partwise.dtd\">\n<score-partwise version=\"3.1\">\n  <work><work-title>");
    xml_escape(f, title);
    fprintf(f, "</work-title></work>\n  <part-list>\n    <score-part id=\"P1\"><part-name>Piano</part-name></score-part>\n  </part-list>\n  <part id=\"P1\">\n");
    for (int m = 0; m < bars; m++) {
        int32_t from = m * bar, to = from + bar;
        fprintf(f, "    <measure number=\"%d\">\n", m + 1);
        if (!m) {
            fprintf(f, "      <attributes>\n        <divisions>%d</divisions>\n        <key><fifths>%d</fifths></key>\n", SCORE_PPQ, s->key);
            fprintf(f, "        <time><beats>%d</beats><beat-type>%d</beat-type></time>\n        <staves>2</staves>\n", score_meters[s->meter].num, score_meters[s->meter].den);
            fprintf(f, "        <clef number=\"1\"><sign>G</sign><line>2</line></clef>\n        <clef number=\"2\"><sign>F</sign><line>4</line></clef>\n      </attributes>\n");
            fprintf(f, "      <direction placement=\"above\"><direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>%d</per-minute></metronome></direction-type>"
                       "<sound tempo=\"%d\"/></direction>\n", s->bpm, s->bpm);
        }
        for (int h = 0; h < 2; h++) {
            int hand = h ? HAND_LEFT : HAND_RIGHT, staff = h + 1;
            bool wrote = false;
            for (int v = 0; v < 2; v++) {                           /* the hand's voices: 1 and 2, each with a lane or two for overlaps */
                int n = xml_events(s, hand, v, from, to, ev);
                if (!n) {
                    if (!v && !xml_events(s, hand, 1, from, to, ev)) {
                        xml_rest(f, bar, staff * 4 - 3, staff, true);
                        wrote = true;
                    }
                    continue;
                }
                int32_t lane_end[2] = { from, from };
                int lane_of[XEV_MAX];
                for (int i = 0; i < n; i++) {
                    int l = lane_end[0] > ev[i].tick ? 1 : 0;
                    lane_of[i] = l;
                    lane_end[l] = ev[i].tick + ev[i].dur;
                }
                for (int l = 0; l < 2; l++) {
                    int pos = from, voice = staff * 4 - 3 + v * 2 + l;
                    bool used = false;
                    for (int i = 0; i < n; i++)
                        if (lane_of[i] == l) {
                            if (wrote && !used)
                                fprintf(f, "      <backup><duration>%d</duration></backup>\n", bar);
                            used = true;
                            if (ev[i].tick > pos)
                                xml_gap(f, pos, ev[i].tick, voice, staff);
                            if (!h && !v && !l) {
                                int level = score_dynamic(ev[i].nt[0]->vel);
                                if (level != prev_level) {
                                    fprintf(f, "      <direction placement=\"below\"><direction-type><dynamics><%s/></dynamics></direction-type><sound dynamics=\"%d\"/></direction>\n",
                                            score_dynamic_name[level], ev[i].nt[0]->vel);
                                    prev_level = level;
                                }
                            }
                            xml_event(f, &ev[i], voice, staff, s->key < 0);
                            pos = ev[i].tick + ev[i].dur;
                        }
                    if (used) {
                        if (pos < to)
                            xml_gap(f, pos, to, voice, staff);
                        wrote = true;
                    }
                }
            }
            if (!h)
                fprintf(f, "      <backup><duration>%d</duration></backup>\n", bar);
        }
        fprintf(f, "    </measure>\n");
    }
    fprintf(f, "  </part>\n</score-partwise>\n");
    free(ev);
    return fclose(f) == 0;
}
