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
        if (s->n[at].tick == tick && s->n[at].note == note) {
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
    return put_note(s, (struct score_note){ tick, (int16_t)len, (uint8_t)note, (uint8_t)hand, flat, (uint8_t)(s->vel > 0 ? s->vel : SCORE_MF) });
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
        put_note(s, (struct score_note){ at + n->tick, n->len, n->note, n->hand, n->flat, n->vel });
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
        int32_t start = (int32_t)score_ms(s, n->tick), dur = (int32_t)score_ms(s, n->len);
        out->notes[i] = (struct song_note){ start, dur, n->note, n->vel ? n->vel : 80, n->hand };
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
    for (int i = 0; i < in->n && s->count < SCORE_MAX; i++) {
        const struct song_note *n = &in->notes[i];
        double a = tick_of(in, n->start, beat), b = tick_of(in, n->start + n->dur, beat);
        int32_t tick = (int32_t)((a + 6) / 12) * 12;
        int len = (int)((b - a + 6) / 12) * 12;
        int keep_vel = s->vel;
        s->vel = n->vel ? n->vel : SCORE_MF;
        score_add(s, tick < 0 ? 0 : tick, len < 12 ? 12 : len > 30000 ? 30000 : len, n->note, n->hand, false);
        s->vel = keep_vel;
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
            ev[k++] = (struct event){ s->n[i].tick, 1, s->n[i].note, s->n[i].vel ? s->n[i].vel : 80 };
            ev[k++] = (struct event){ s->n[i].tick + s->n[i].len, 0, s->n[i].note, 0 };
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
