/* score.c - see score.h. */
#include "score.h"
#include "../src/lang.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const struct score_meter score_meters[SCORE_METERS] = { { 4, 4 }, { 3, 4 }, { 2, 4 }, { 6, 8 }, { 3, 8 } };

const struct score_note *score_gliss_next(const struct score *s, const struct score_note *n)
{
    const struct score_note *best = NULL;
    for (int i = 0; i < s->count; i++) {
        const struct score_note *o = &s->n[i];
        if (o->tick > n->tick && o->part == n->part && o->hand == n->hand && o->voice == n->voice && !(o->art & SCORE_GRACE) && (!best || o->tick < best->tick))
            best = o;
    }
    return best;
}

int score_prog_at(const struct score *s, int part, int32_t tick)
{
    int prog = s->prog[part % SCORE_PARTS];
    int32_t at = -1;
    for (int i = 0; i < s->npch; i++)
        if (s->pch[i].part == part % SCORE_PARTS && s->pch[i].tick <= tick && s->pch[i].tick >= at) {
            prog = s->pch[i].prog;
            at = s->pch[i].tick;
        }
    return prog;
}

bool score_prog_clear_at(struct score *s, int part, int32_t tick)
{
    for (int i = 0; i < s->npch; i++)
        if (s->pch[i].part == part && s->pch[i].tick == tick) {
            memmove(s->pch + i, s->pch + i + 1, (size_t)(s->npch - i - 1) * sizeof(s->pch[0]));
            s->npch--;
            return true;
        }
    return false;
}

/* the song prog of a sound id: a drum is SONG_DRUMS (the program's own kit) or 129 + n (a kit of the font); the others keep their id (SONG_OWN is the keyboard's) */
static uint16_t song_prog_of(int p)
{
    return (uint16_t)p;                                         /* (the same ids: SCORE_DRUMS is SONG_DRUMS, SCORE_SAME is SONG_OWN, 128 + n a kit) */
}

bool score_prog_set_at(struct score *s, int part, int32_t tick, int prog)
{
    part %= SCORE_PARTS;
    if (tick <= 0) {
        s->prog[part] = (uint16_t)prog;
        score_prog_clear_at(s, part, 0);
        return true;
    }
    for (int i = 0; i < s->npch; i++)
        if (s->pch[i].part == part && s->pch[i].tick == tick) {
            s->pch[i].prog = (uint16_t)prog;
            return true;
        }
    if (s->npch >= SCORE_PCH)
        return false;
    int i = s->npch++;
    for (; i > 0 && s->pch[i - 1].tick > tick; i--)
        s->pch[i] = s->pch[i - 1];
    s->pch[i] = (struct score_pch){ tick, (uint8_t)part, (uint16_t)prog };
    return true;
}

bool score_init(struct score *s)
{
    memset(s, 0, sizeof(*s));
    s->bpm = 100;
    s->vel = SCORE_MF;
    for (int q = 0; q < SCORE_PARTS; q++)
        s->prog[q] = SCORE_SAME;
    memset(s->vol, 100, sizeof(s->vol));
    s->n = malloc(SCORE_MAX * sizeof(*s->n));
    s->t = malloc(SCORE_TEXT_MAX * sizeof(*s->t));
    return s->n != NULL && s->t != NULL;
}

static void step_free(struct score_step *st)
{
    free(st->n);
    free(st->t);
}

void score_free(struct score *s)
{
    for (int i = 0; i < s->undos; i++)
        step_free(&s->undo[i]);
    for (int i = 0; i < s->redos; i++)
        step_free(&s->redo[i]);
    free(s->n);
    free(s->t);
    memset(s, 0, sizeof(*s));
}

void score_clear(struct score *s)
{
    s->count = 0;
    s->ntext = 0;
    s->cursor = 0;
    s->key = 0;
    s->nchg = s->nmark = s->ramp = s->nspan = s->npch = 0;
    for (int q = 0; q < SCORE_PARTS; q++)
        s->prog[q] = SCORE_SAME;
    memset(s->vol, 100, sizeof(s->vol));
    memset(s->pan, 0, sizeof(s->pan));
}

/* the piece as it is onto a stack; the oldest goes when it is full */
static void keep(const struct score *s, struct score_step *stack, int *depth)
{
    struct score_step st = { malloc((size_t)(s->count ? s->count : 1) * sizeof(*s->n)), s->count, s->meter, s->cursor, s->key, NULL, 0, s->bpm, s->nchg, s->nmark, s->ramp, s->nspan, { { 0, 0, 0, 0 } }, { { 0, 0 } }, { { 0, 0, 0, 0 } }, { 0 }, { 0 }, { 0 }, 0, { { 0, 0, 0 } } };
    memcpy(st.span, s->span, sizeof(st.span));
    memcpy(st.prog, s->prog, sizeof(st.prog));
    memcpy(st.vol, s->vol, sizeof(st.vol));
    memcpy(st.pan, s->pan, sizeof(st.pan));
    memcpy(st.pch, s->pch, sizeof(st.pch));
    st.npch = s->npch;
    memcpy(st.chg, s->chg, sizeof(st.chg));
    memcpy(st.mark, s->mark, sizeof(st.mark));
    st.t = malloc((size_t)(s->ntext ? s->ntext : 1) * sizeof(*s->t));
    st.ntext = s->ntext;
    if (!st.n || !st.t) {
        free(st.n);
        free(st.t);
        return;
    }
    memcpy(st.n, s->n, (size_t)s->count * sizeof(*s->n));
    memcpy(st.t, s->t, (size_t)s->ntext * sizeof(*s->t));
    if (*depth == SCORE_UNDO) {
        step_free(&stack[0]);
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
    s->bpm = st.bpm;
    s->nchg = st.nchg;
    s->nmark = st.nmark;
    s->ramp = st.ramp;
    s->nspan = st.nspan;
    memcpy(s->span, st.span, sizeof(s->span));
    memcpy(s->chg, st.chg, sizeof(s->chg));
    memcpy(s->mark, st.mark, sizeof(s->mark));
    memcpy(s->prog, st.prog, sizeof(s->prog));
    memcpy(s->vol, st.vol, sizeof(s->vol));
    memcpy(s->pan, st.pan, sizeof(s->pan));
    memcpy(s->pch, st.pch, sizeof(s->pch));
    s->npch = st.npch;
    s->cursor = st.cursor;
    s->key = st.key;
    memcpy(s->t, st.t, (size_t)st.ntext * sizeof(*s->t));
    s->ntext = st.ntext;
    step_free(&st);
}

void score_snapshot(struct score *s)
{
    keep(s, s->undo, &s->undos);
    while (s->redos)                                    /* a new change: what was undone is gone */
        step_free(&s->redo[--s->redos]);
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
        if (s->n[at].tick == tick && s->n[at].note == note && s->n[at].voice == in.voice && s->n[at].part == in.part) {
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
    return put_note(s, (struct score_note){ tick, (int16_t)len, (uint8_t)note, (uint8_t)hand, flat, (uint8_t)(s->vel > 0 ? s->vel : SCORE_MF), (uint16_t)s->art, (uint8_t)s->voice, (uint8_t)s->part });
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

/* how a note really sounds: a hairpin over it makes it louder or softer, a fermata longer, a trill or mordent a few quick notes, a grace note a short one
 * just before the beat (the pieces: when, how long, which, how hard) */
static uint8_t channel_of(const struct score *s, int part) { return SCORE_IS_DRUMS(s->prog[part % SCORE_PARTS]) ? 9 : (uint8_t)(part % SCORE_PARTS); }

struct pnote { int32_t tick, len; uint8_t note, vel; };
#define PNOTES 70

static int expand(const struct score *s, const struct score_note *orig, struct pnote *out)
{
    struct score_note m = *orig;                                /* (an arpeggio starts a note later: the copy has the later start) */
    const struct score_note *n = &m;
    if (m.art & SCORE_ARPEGGIO) {
        int rank = 0, count = 0;
        for (int i = 0; i < s->count; i++)
            if (s->n[i].tick == m.tick && s->n[i].part == m.part && s->n[i].hand == m.hand && s->n[i].voice == m.voice && (s->n[i].art & SCORE_ARPEGGIO)) {
                count++;
                rank += s->n[i].note < m.note || (s->n[i].note == m.note && &s->n[i] < orig);
            }
        int step = m.len / (count * 2 > 0 ? count * 2 : 1);          /* the chord is rolled over its first half: a long chord rolls slower (a sixteenth at most, a 32nd of a tick or two at least) */
        step = step < 2 ? 2 : step > 12 ? 12 : step;
        int shift = rank * step;
        shift = shift > m.len / 2 ? m.len / 2 : shift;
        m.tick += shift;
        m.len = (int16_t)(m.len - shift);
    }
    int v = play_vel(n), len = play_len(n);
    for (int i = 0; i < s->nspan; i++) {
        const struct score_span *sp = &s->span[i];
        if (sp->kind != SPAN_SLUR && sp->hand == n->hand && n->tick >= sp->from && n->tick <= sp->to && sp->to > sp->from) {
            int d = (int)((int64_t)(n->tick - sp->from) * 30 / (sp->to - sp->from));
            v += sp->kind == SPAN_CRESC ? d : -d;
        }
    }
    v = v < 1 ? 1 : v > 127 ? 127 : v;
    if (n->art & SCORE_GRACE) {
        out[0] = (struct pnote){ n->tick > 6 ? n->tick - 6 : 0, 6, n->note, (uint8_t)v };
        return 1;
    }
    if (n->art & SCORE_FERMATA)
        len = len * 3 / 2;
    const struct score_note *gl = n->art & SCORE_GLISS ? score_gliss_next(s, n) : NULL;
    if (gl && gl->note != n->note && len >= 12) {               /* the note sounds, and in the end of it a run to the next one (3 ticks a semitone at most, half of the note at most) */
        int steps = gl->note > n->note ? gl->note - n->note : n->note - gl->note, dir = gl->note > n->note ? 1 : -1;
        steps = steps > 24 ? 24 : steps;
        int run = steps * 3 > len / 2 ? len / 2 : steps * 3, k = 0, each = run / steps > 0 ? run / steps : 1;
        out[k++] = (struct pnote){ n->tick, len - run, n->note, (uint8_t)v };
        for (int q = 1; q < steps && k < PNOTES - 1; q++)
            out[k++] = (struct pnote){ n->tick + len - run + (q - 1) * each, each, (uint8_t)(n->note + dir * q), (uint8_t)v };
        return k;
    }
    if (len >= 24 && (n->art & SCORE_TREM)) {                  /* the note again and again, thirty-seconds */
        int k = 0;
        for (int32_t t = n->tick; t < n->tick + len && k < PNOTES - 1; t += 6)
            out[k++] = (struct pnote){ t, t + 12 > n->tick + len ? n->tick + len - t : 6, n->note, (uint8_t)v };
        return k;
    }
    if (len >= 24 && (n->art & (SCORE_TURN | SCORE_ITURN))) {  /* above, the note, below, the note (inverted: below, the note, above, the note): four quick notes, the last one holds */
        static const int off[4] = { 2, 0, -1, 0 }, inv[4] = { -1, 0, 2, 0 };
        const int *off_use = n->art & SCORE_ITURN ? inv : off;
        int k = 0;
        int32_t t = n->tick, end = n->tick + len;
        for (int q = 0; q < 4 && t + 6 <= end; q++, t += 6) {
            int x = n->note + off_use[q];
            out[k++] = (struct pnote){ t, q == 3 ? end - t : 6, (uint8_t)(x < 21 ? 21 : x > 108 ? 108 : x), (uint8_t)v };
        }
        return k;
    }
    if (len >= 24 && (n->art & (SCORE_TRILL | SCORE_MORDENT | SCORE_IMORDENT))) {
        int k = 0, other = n->art & (SCORE_TRILL | SCORE_IMORDENT) ? n->note + 2 : n->note - 1;
        other = other < 21 ? 21 : other > 108 ? 108 : other;
        int32_t t = n->tick, end = n->tick + len;
        for (int q = 0; t + 6 <= end && k < PNOTES - 1; q++, t += 6) {
            bool up = n->art & SCORE_TRILL ? q & 1 : q == 1;
            if (!(n->art & SCORE_TRILL) && q >= 3)
                break;
            out[k++] = (struct pnote){ t, 6, (uint8_t)(up ? other : n->note), (uint8_t)v };
        }
        if (t < end)                                            /* (a trill ends on its note; a mordent holds it) */
            out[k++] = (struct pnote){ t, end - t, n->note, (uint8_t)v };
        else if (k && n->art & SCORE_TRILL && out[k - 1].note != n->note)
            out[k - 1].note = n->note;
        return k;
    }
    out[0] = (struct pnote){ n->tick, len, n->note, (uint8_t)v };
    return 1;
}

static void text_add(struct score *s, int32_t tick, int kind, const char *word, size_t n)
{
    if (s->ntext >= SCORE_TEXT_MAX || !n)
        return;
    struct score_text t = { tick, (uint8_t)kind, { 0 } };
    if (n > sizeof(t.s) - 1) {                          /* a UTF-8 character is not cut in two */
        n = sizeof(t.s) - 1;
        while (n && ((unsigned char)word[n] & 0xc0) == 0x80)
            n--;
    }
    memcpy(t.s, word, n);
    int at = s->ntext;
    while (at > 0 && s->t[at - 1].tick > tick)
        at--;
    memmove(s->t + at + 1, s->t + at, (size_t)(s->ntext - at) * sizeof(*s->t));
    s->t[at] = t;
    s->ntext++;
}

static void text_remove(struct score *s, int kind, int32_t from, int32_t to)
{
    int k = 0;
    for (int i = 0; i < s->ntext; i++)
        if (!(s->t[i].kind == kind && s->t[i].tick >= from && s->t[i].tick < to))
            s->t[k++] = s->t[i];
    s->ntext = k;
}

/* the next word of text: its start and length, NULL at the end */
static const char *text_word(const char **p, size_t *n)
{
    while (**p == ' ' || **p == '\t')
        (*p)++;
    if (!**p)
        return NULL;
    const char *w = *p;
    while (**p && **p != ' ' && **p != '\t')
        (*p)++;
    *n = (size_t)(*p - w);
    return w;
}

int score_lyrics(struct score *s, int32_t from, const char *text)
{
    bool melody = false;                                /* the right hand's first voice, when it has notes there: the others do not sing */
    for (int i = 0; i < s->count; i++)
        melody = melody || (s->n[i].tick >= from && s->n[i].hand == HAND_RIGHT && !s->n[i].voice);
    int set = 0, used = 0;
    int32_t last = -1, first = -1;
    struct { int32_t tick; const char *w; size_t n; } put[SCORE_TEXT_MAX];
    const char *p = text, *w;
    size_t n;
    for (int i = 0; i < s->count; i++) {
        const struct score_note *nt = &s->n[i];
        if (nt->tick < from || nt->tick == last || (melody && (nt->hand != HAND_RIGHT || nt->voice)))
            continue;
        if (!(w = text_word(&p, &n)))
            break;
        last = nt->tick;
        if (first < 0)
            first = last;
        if (!(n == 1 && *w == '_') && used < SCORE_TEXT_MAX) {
            put[used].tick = last, put[used].w = w, put[used].n = n;
            used++;
        }
        set++;
    }
    if (first >= 0)
        text_remove(s, SCORE_LYRIC, first, last + 1);
    for (int i = 0; i < used; i++)
        text_add(s, put[i].tick, SCORE_LYRIC, put[i].w, put[i].n);
    return set;
}

int score_chords(struct score *s, int32_t from, const char *text)
{
    int b0 = score_bar_index(s, from), k = 0;
    const char *p = text, *w;
    size_t n;
    int words = 0;
    while (text_word(&p, &n))
        words++;
    text_remove(s, SCORE_CHORD, score_bar_tick(s, b0), score_bar_tick(s, b0 + words));
    p = text;
    while ((w = text_word(&p, &n))) {
        if (!(n == 1 && *w == '_'))
            text_add(s, score_bar_tick(s, b0 + k), SCORE_CHORD, w, n);
        k++;
    }
    return k;
}

int score_clear_text(struct score *s, int32_t from, int32_t to)
{
    int before = s->ntext;
    for (int kind = 0; kind < 2; kind++)
        text_remove(s, kind, to > from ? from : 0, to > from ? to : 1 << 30);
    return before - s->ntext;
}

int score_set_part(struct score *s, int32_t from, int32_t to, int part)
{
    int count = 0;
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= from && s->n[i].tick < to) {
            s->n[i].part = (uint8_t)(part < 0 ? 0 : part >= SCORE_PARTS ? SCORE_PARTS - 1 : part);
            count++;
        }
    return count;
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
            s->n[i].art = (uint16_t)(on ? s->n[i].art | mask : s->n[i].art & ~mask);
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
        put_note(s, (struct score_note){ at + n->tick, n->len, n->note, n->hand, n->flat, n->vel, n->art, n->voice, n->part });
    }
}

int score_bar(const struct score *s) { return score_meters[s->meter].num * SCORE_PPQ * 4 / score_meters[s->meter].den; }

/* the section of `tick`: where it starts, its time signature, its tempo and where the next one starts */
static void section(const struct score *s, int32_t tick, int32_t *start, int *meter, int *bpm, int32_t *limit)
{
    int k = -1;
    for (int i = 0; i < s->nchg && s->chg[i].tick <= tick; i++)
        k = i;
    *start = k < 0 ? 0 : s->chg[k].tick;
    *meter = k < 0 ? s->meter : s->chg[k].meter;
    *bpm = k < 0 ? s->bpm : s->chg[k].bpm;
    *limit = k + 1 < s->nchg ? s->chg[k + 1].tick : 0x7fffffff;
}

/* the glide of the section of `tick` (if it has one): its start, its end, the tempo it starts at and the one it ends at */
static bool glide(const struct score *s, int32_t tick, int32_t *st, int32_t *lim, int *b0, int *b1)
{
    int k = -1;
    for (int i = 0; i < s->nchg && s->chg[i].tick <= tick; i++)
        k = i;
    int ramp = k < 0 ? s->ramp : s->chg[k].ramp;
    if (!ramp || k + 1 >= s->nchg)
        return false;
    *st = k < 0 ? 0 : s->chg[k].tick;
    *lim = s->chg[k + 1].tick;
    *b0 = k < 0 ? s->bpm : s->chg[k].bpm;
    *b1 = s->chg[k + 1].bpm;
    return *lim > *st;
}

static int nominal(int meter) { return score_meters[meter].num * SCORE_PPQ * 4 / score_meters[meter].den; }

int score_meter_at(const struct score *s, int32_t tick)
{
    int32_t st, lim;
    int m, b;
    section(s, tick, &st, &m, &b, &lim);
    return m;
}

int score_bpm_at(const struct score *s, int32_t tick)
{
    int32_t st, lim;
    int m, b, b0, b1;
    section(s, tick, &st, &m, &b, &lim);
    if (glide(s, tick, &st, &lim, &b0, &b1))
        return b0 + (int)((int64_t)(b1 - b0) * (tick - st) / (lim - st));
    return b;
}

int score_ramp_at(const struct score *s, int32_t tick)
{
    int32_t st, lim;
    int b0, b1;
    return glide(s, tick, &st, &lim, &b0, &b1) ? (b1 > b0 ? 1 : b1 < b0 ? -1 : 0) : 0;
}

int32_t score_bar_start(const struct score *s, int32_t tick)
{
    int32_t st, lim;
    int m, b;
    section(s, tick < 0 ? 0 : tick, &st, &m, &b, &lim);
    int L = nominal(m);
    return st + (tick < st ? 0 : (tick - st) / L * L);
}

int32_t score_bar_next(const struct score *s, int32_t tick)
{
    int32_t st, lim;
    int m, b;
    section(s, tick < 0 ? 0 : tick, &st, &m, &b, &lim);
    int32_t next = score_bar_start(s, tick) + nominal(m);
    return next > lim ? lim : next;
}

int32_t score_bar_len(const struct score *s, int32_t tick) { return score_bar_next(s, tick) - score_bar_start(s, tick); }

int score_bar_index(const struct score *s, int32_t tick)
{
    int index = 0;
    for (int k = -1; k < s->nchg; k++) {
        int32_t st = k < 0 ? 0 : s->chg[k].tick, lim = k + 1 < s->nchg ? s->chg[k + 1].tick : 0x7fffffff;
        int L = nominal(k < 0 ? s->meter : s->chg[k].meter);
        if (tick < lim)
            return index + (tick < st ? 0 : (tick - st) / L);
        index += (lim - st + L - 1) / L;
    }
    return index;
}

int32_t score_bar_tick(const struct score *s, int index)
{
    for (int k = -1; k < s->nchg; k++) {
        int32_t st = k < 0 ? 0 : s->chg[k].tick, lim = k + 1 < s->nchg ? s->chg[k + 1].tick : 0x7fffffff;
        int L = nominal(k < 0 ? s->meter : s->chg[k].meter);
        int64_t nb = ((int64_t)lim - st + L - 1) / L;
        if (index < nb)
            return st + index * L;
        index -= (int)nb;
    }
    return 0;
}

/* the changes: one for each bar start, and one that only repeats the state before it is not kept */
static void tidy_chg(struct score *s)
{
    int meter = s->meter, bpm = s->bpm, ramp = s->ramp;
    for (int i = 0; i < s->nchg;) {
        if (s->chg[i].meter == meter && s->chg[i].bpm == bpm && s->chg[i].ramp == ramp) {
            memmove(s->chg + i, s->chg + i + 1, (size_t)(s->nchg - i - 1) * sizeof(s->chg[0]));
            s->nchg--;
            continue;
        }
        meter = s->chg[i].meter;
        bpm = s->chg[i].bpm;
        ramp = s->chg[i].ramp;
        i++;
    }
}

static bool change_at(struct score *s, int32_t tick, int meter, int bpm, int ramp)
{
    int32_t at = score_bar_start(s, tick);
    if (at == 0) {
        if (meter >= 0)
            s->meter = meter;
        if (bpm > 0)
            s->bpm = bpm;
        if (ramp >= 0)
            s->ramp = ramp;
        tidy_chg(s);
        return true;
    }
    int i = 0;
    while (i < s->nchg && s->chg[i].tick < at)
        i++;
    if (i == s->nchg || s->chg[i].tick != at) {
        if (s->nchg >= SCORE_CHG)
            return false;
        memmove(s->chg + i + 1, s->chg + i, (size_t)(s->nchg - i) * sizeof(s->chg[0]));
        s->chg[i] = (struct score_chg){ at, (uint8_t)score_meter_at(s, at - 1), (uint16_t)score_bpm_at(s, at - 1), 0 };
        s->nchg++;
    }
    if (meter >= 0)
        s->chg[i].meter = (uint8_t)meter;
    if (bpm > 0)
        s->chg[i].bpm = (uint16_t)bpm;
    if (ramp >= 0)
        s->chg[i].ramp = (uint8_t)ramp;
    tidy_chg(s);
    return true;
}

bool score_set_meter_at(struct score *s, int32_t tick, int meter) { return meter >= 0 && meter < SCORE_METERS && change_at(s, tick, meter, 0, -1); }
bool score_set_bpm_at(struct score *s, int32_t tick, int bpm) { return change_at(s, tick, -1, bpm < 30 ? 30 : bpm > 260 ? 260 : bpm, -1); }

/* signs of the end of a bar (they stand at the bar line that closes it) */
static bool closes(int kind) { return kind == MARK_END || kind == MARK_FINE || kind == MARK_DC || kind == MARK_DS || kind == MARK_TOCODA; }

bool score_mark_toggle(struct score *s, int32_t tick, int kind)
{
    int32_t at = closes(kind) ? score_bar_next(s, tick) : score_bar_start(s, tick);
    int i = 0;
    while (i < s->nmark && (s->mark[i].tick < at || (s->mark[i].tick == at && s->mark[i].kind < kind)))
        i++;
    if (i < s->nmark && s->mark[i].tick == at && s->mark[i].kind == kind) {
        memmove(s->mark + i, s->mark + i + 1, (size_t)(s->nmark - i - 1) * sizeof(s->mark[0]));
        s->nmark--;
        return true;
    }
    if (s->nmark >= SCORE_MARKS)
        return false;
    memmove(s->mark + i + 1, s->mark + i, (size_t)(s->nmark - i) * sizeof(s->mark[0]));
    s->mark[i] = (struct score_mark){ at, (uint8_t)kind };
    s->nmark++;
    return true;
}

bool score_insert_bar(struct score *s, int32_t tick)
{
    int32_t at = score_bar_start(s, tick), len = score_bar_len(s, tick);
    for (int i = 0; i < s->count; i++)
        if (s->n[i].tick >= at)
            s->n[i].tick += len;
    for (int i = 0; i < s->ntext; i++)
        if (s->t[i].tick >= at)
            s->t[i].tick += len;
    for (int i = 0; i < s->nchg; i++)
        if (s->chg[i].tick > at)
            s->chg[i].tick += len;
    for (int i = 0; i < s->nmark; i++)
        if (s->mark[i].tick > at || (s->mark[i].tick == at && !closes(s->mark[i].kind)))
            s->mark[i].tick += len;
    for (int i = 0; i < s->npch; i++)
        if (s->pch[i].tick >= at)
            s->pch[i].tick += len;
    for (int i = 0; i < s->nspan; i++) {
        if (s->span[i].from >= at)
            s->span[i].from += len;
        if (s->span[i].to >= at)
            s->span[i].to += len;
    }
    return true;
}

bool score_delete_bar(struct score *s, int32_t tick)
{
    int32_t a = score_bar_start(s, tick), b = score_bar_next(s, tick), len = b - a;
    if (len <= 0 || (!s->count && !s->ntext && !s->nchg && !s->nmark))
        return false;
    int k = 0;
    for (int i = 0; i < s->count; i++) {
        struct score_note n = s->n[i];
        if (n.tick >= a && n.tick < b)
            continue;                                           /* the notes of the bar go */
        if (n.tick < a && n.tick + n.len > a)
            n.len = (int16_t)(a - n.tick);                      /* what sounded into it ends before it */
        if (n.tick >= b)
            n.tick -= len;
        s->n[k++] = n;
    }
    s->count = k;
    k = 0;
    for (int i = 0; i < s->ntext; i++) {
        struct score_text t = s->t[i];
        if (t.tick >= a && t.tick < b)
            continue;
        if (t.tick >= b)
            t.tick -= len;
        s->t[k++] = t;
    }
    s->ntext = k;
    for (int i = 0; i < s->nchg; i++)
        if (s->chg[i].tick >= b)
            s->chg[i].tick -= len;
    for (int i = 0; i < s->nchg;)                               /* two changes at one place: the later one holds */
        if (i + 1 < s->nchg && s->chg[i].tick == s->chg[i + 1].tick) {
            memmove(s->chg + i, s->chg + i + 1, (size_t)(s->nchg - i - 1) * sizeof(s->chg[0]));
            s->nchg--;
        } else
            i++;
    for (int i = 0; i < s->npch;) {                             /* a change in the bar goes, the rest moves back */
        if (s->pch[i].tick >= a && s->pch[i].tick < b) {
            memmove(s->pch + i, s->pch + i + 1, (size_t)(s->npch - i - 1) * sizeof(s->pch[0]));
            s->npch--;
            continue;
        }
        if (s->pch[i].tick >= b)
            s->pch[i].tick -= len;
        i++;
    }
    for (int i = 0; i < s->nspan;) {                            /* what lay in the bar is gone, the rest moves back */
        struct score_span *sp = &s->span[i];
        if (sp->from >= a && sp->to < b) {
            memmove(sp, sp + 1, (size_t)(s->nspan - i - 1) * sizeof(*sp));
            s->nspan--;
            continue;
        }
        if (sp->from >= b)
            sp->from -= len;
        else if (sp->from >= a)
            sp->from = a;
        if (sp->to >= b)
            sp->to -= len;
        else if (sp->to >= a)
            sp->to = a > sp->from ? a - 1 : a;
        if (sp->to <= sp->from) {
            memmove(sp, sp + 1, (size_t)(s->nspan - i - 1) * sizeof(*sp));
            s->nspan--;
            continue;
        }
        i++;
    }
    k = 0;
    for (int i = 0; i < s->nmark; i++) {
        struct score_mark m = s->mark[i];
        if (m.tick > a && m.tick < b)
            continue;
        if (m.tick >= b)
            m.tick -= len;
        s->mark[k++] = m;
    }
    s->nmark = k;
    tidy_chg(s);
    return true;
}

bool score_span_toggle(struct score *s, int32_t from, int32_t to, int kind, int hand)
{
    for (int i = 0; i < s->nspan; i++)
        if (s->span[i].from == from && s->span[i].to == to && s->span[i].kind == kind && s->span[i].hand == hand) {
            memmove(s->span + i, s->span + i + 1, (size_t)(s->nspan - i - 1) * sizeof(s->span[0]));
            s->nspan--;
            return true;
        }
    if (s->nspan >= SCORE_SPANS || to <= from)
        return false;
    s->span[s->nspan++] = (struct score_span){ from, to, (uint8_t)kind, (uint8_t)hand };
    return true;
}

int score_span_clear(struct score *s, int32_t from, int32_t to)
{
    int n = 0;
    for (int i = 0; i < s->nspan;)
        if (s->span[i].to >= from && s->span[i].from <= to) {
            memmove(s->span + i, s->span + i + 1, (size_t)(s->nspan - i - 1) * sizeof(s->span[0]));
            s->nspan--;
            n++;
        } else
            i++;
    return n;
}

int score_clear_bar(struct score *s, int32_t tick)
{
    int32_t a = score_bar_start(s, tick), b = score_bar_next(s, tick), n = 0;
    if (a == 0 && s->ramp) {
        s->ramp = 0;
        n++;
    }
    for (int i = 0; i < s->nchg;)
        if (s->chg[i].tick == a) {                          /* what the bar changes goes back to what was before it */
            memmove(s->chg + i, s->chg + i + 1, (size_t)(s->nchg - i - 1) * sizeof(s->chg[0]));
            s->nchg--;
            n++;
        } else
            i++;
    for (int i = 0; i < s->nmark;)
        if (s->mark[i].tick == a || (closes(s->mark[i].kind) && s->mark[i].tick == b)) {
            memmove(s->mark + i, s->mark + i + 1, (size_t)(s->nmark - i - 1) * sizeof(s->mark[0]));
            s->nmark--;
            n++;
        } else
            i++;
    return n;
}

int32_t score_end(const struct score *s)
{
    int32_t end = 0;
    for (int i = 0; i < s->count; i++)
        end = s->n[i].tick + s->n[i].len > end ? s->n[i].tick + s->n[i].len : end;
    return end;
}

/* time from the start to `tick`, the tempo changes in it (the piece as written, not as played); a glide is summed in steps of a thirty-second */
double score_ms(const struct score *s, int32_t tick)
{
    double ms = 0;
    int32_t at = 0;
    while (at < tick) {
        int32_t st, lim, gs, gl;
        int m, bpm, b0, b1;
        section(s, at, &st, &m, &bpm, &lim);
        int32_t to = tick < lim ? tick : lim;
        if (glide(s, at, &gs, &gl, &b0, &b1)) {
            for (int32_t t = at; t < to; t += 6) {
                int32_t w = to - t < 6 ? to - t : 6;
                double v = b0 + (b1 - b0) * ((t + w / 2.0) - gs) / (double)(gl - gs);
                ms += w * 60000.0 / (v * SCORE_PPQ);
            }
        } else
            ms += (to - at) * 60000.0 / (bpm * SCORE_PPQ);
        at = to;
    }
    return ms;
}

/* the tick that `ms` of the written piece is at */
static double tick_at_ms(const struct score *s, double ms)
{
    double t = 0;
    for (int guard = 0; guard < 100000; guard++) {
        int32_t st, lim, gs, gl;
        int m, bpm, b0, b1;
        section(s, (int32_t)t, &st, &m, &bpm, &lim);
        if (glide(s, (int32_t)t, &gs, &gl, &b0, &b1)) {
            while (t < lim) {
                double v = b0 + (b1 - b0) * (t + 3 - gs) / (double)(gl - gs), step = 6 * 60000.0 / (v * SCORE_PPQ);
                if (ms < step)
                    return t + 6 * ms / step;
                ms -= step;
                t += 6;
            }
            t = lim;
            continue;
        }
        double per = 60000.0 / (bpm * SCORE_PPQ), room = (lim - t) * per;
        if (lim == 0x7fffffff || ms < room)
            return t + ms / per;
        ms -= room;
        t = lim;
    }
    return t;
}

bool score_ramp(struct score *s, int32_t tick, int bars, int percent)
{
    int32_t at = score_bar_start(s, tick), end = at;
    for (int i = 0; i < bars; i++)
        end = score_bar_next(s, end);
    int b0 = score_bpm_at(s, at), b1 = b0 * percent / 100;
    b1 = b1 < 30 ? 30 : b1 > 260 ? 260 : b1;
    if (!score_set_bpm_at(s, end, b1) || !change_at(s, at, -1, b0, 1))
        return false;
    return true;
}

/* The order a piece is played in: bar by bar, a repeat sign sends it back once, the first ending is left out the second time, and D.C. / D.S. go back
 * once (the repeats are not taken again) to play on to Fine, or to the sign "to coda" that jumps to the coda. */
int score_runs(const struct score *s, struct score_run *r, int max)
{
    int32_t total = score_end(s);
    if (total > 0)
        total = score_bar_next(s, total - 1);
    for (int i = 0; i < s->ntext; i++)                          /* (words and chords may lie past the last note) */
        if (s->t[i].tick >= total)
            total = score_bar_next(s, s->t[i].tick);
    for (int i = 0; i < s->nmark; i++)
        if (s->mark[i].tick > total)
            total = s->mark[i].tick;
    int n = 0;
    int32_t t = 0, start = 0;
    int pass = 1;
    bool jumped = false;
    for (int guard = 0; t < total && guard < 4000; guard++) {
        int32_t next = score_bar_next(s, t);
        int32_t jump = -1;
        for (int i = 0; i < s->nmark && jump < 0; i++) {
            const struct score_mark *k = &s->mark[i];
            if (k->tick != t)
                continue;
            if (k->kind == MARK_START && !jumped) {
                if (!(pass == 2 && start == t))                 /* (coming back to the sign is not a new repeat) */
                    start = t, pass = 1;
            }
            else if (k->kind == MARK_VOLTA1 && (pass == 2 || jumped)) {      /* the first ending is left out: on to the end of it */
                for (int j = i + 1; j < s->nmark; j++)
                    if (s->mark[j].kind == MARK_END) {
                        jump = s->mark[j].tick;
                        break;
                    }
                if (jump < 0)
                    jump = total;
                pass = 1;
            }
        }
        if (jump >= 0) {
            t = jump;
            continue;
        }
        if (n && r[n - 1].to == t)                              /* (a run goes on where the last one ended) */
            r[n - 1].to = next;
        else if (n < max)
            r[n++] = (struct score_run){ t, next };
        int32_t go = next;
        bool stop = false;
        for (int i = 0; i < s->nmark; i++) {
            const struct score_mark *k = &s->mark[i];
            if (k->tick != next)
                continue;
            if (k->kind == MARK_END && !jumped && pass == 1) {
                go = start;
                pass = 2;
                break;
            }
            if (k->kind == MARK_END && pass == 2)
                pass = 1;
            else if (k->kind == MARK_FINE && jumped)
                stop = true;
            else if (k->kind == MARK_TOCODA && jumped) {
                for (int j = 0; j < s->nmark; j++)
                    if (s->mark[j].kind == MARK_CODA) {
                        go = s->mark[j].tick;
                        break;
                    }
            } else if ((k->kind == MARK_DC || k->kind == MARK_DS) && !jumped) {
                int32_t to = 0;
                if (k->kind == MARK_DS)
                    for (int j = 0; j < s->nmark; j++)
                        if (s->mark[j].kind == MARK_SEGNO) {
                            to = s->mark[j].tick;
                            break;
                        }
                jumped = true;
                go = to;
                break;
            }
        }
        if (stop)
            break;
        t = go;
    }
    return n;
}

double score_play_ms(const struct score *s, int32_t tick)
{
    struct score_run r[SCORE_RUNS];
    int n = score_runs(s, r, SCORE_RUNS);
    double base = 0;
    for (int i = 0; i < n; i++) {
        if (tick >= r[i].from && tick < r[i].to)
            return base + score_ms(s, tick) - score_ms(s, r[i].from);
        base += score_ms(s, r[i].to) - score_ms(s, r[i].from);
    }
    return tick <= 0 ? 0 : base;
}

int32_t score_play_tick(const struct score *s, double ms)
{
    struct score_run r[SCORE_RUNS];
    int n = score_runs(s, r, SCORE_RUNS);
    double base = 0;
    for (int i = 0; i < n; i++) {
        double len = score_ms(s, r[i].to) - score_ms(s, r[i].from);
        if (ms < base + len)
            return (int32_t)tick_at_ms(s, score_ms(s, r[i].from) + (ms < base ? 0 : ms - base));
        base += len;
    }
    return n ? r[n - 1].to : 0;
}

/* by start, and as they were for the same start (the notes are almost in order: an insertion sort is stable and quick) */
static void sort_by_start(struct song_note *n, int count)
{
    for (int i = 1; i < count; i++) {
        struct song_note x = n[i];
        int j = i;
        for (; j > 0 && n[j - 1].start > x.start; j--)
            n[j] = n[j - 1];
        n[j] = x;
    }
}

bool score_to_song(const struct score *s, const char *title, struct song *out)
{
    memset(out, 0, sizeof(*out));
    if (!s->count)
        return false;
    struct score_run runs[SCORE_RUNS];
    int nruns = score_runs(s, runs, SCORE_RUNS);
    int played = 0;                                             /* the notes the repeats play, and the beats of the played piece */
    int32_t played_ticks = 0;
    for (int r = 0; r < nruns; r++) {
        played_ticks += runs[r].to - runs[r].from;
        for (int i = 0; i < s->count; i++)
            if (s->n[i].tick >= runs[r].from && s->n[i].tick < runs[r].to) {
                struct pnote pn[PNOTES];
                played += expand(s, &s->n[i], pn);
            }
    }
    snprintf(out->title, sizeof(out->title), "%s", title);
    out->notes = malloc((size_t)(played ? played : 1) * sizeof(*out->notes));
    int beats = played_ticks / (SCORE_PPQ / 2) + 2;             /* (an eighth note is the shortest beat) */
    out->beats = malloc((size_t)beats * sizeof(*out->beats));
    if (!out->notes || !out->beats) {
        song_free(out);
        return false;
    }
    bool used[SCORE_PARTS] = { false }, drums = false;
    double base = 0;
    int k = 0, nb = 0;
    for (int r = 0; r < nruns; r++) {
        double from_ms = score_ms(s, runs[r].from);
        for (int i = 0; i < s->count; i++) {
            const struct score_note *n = &s->n[i];
            if (n->tick < runs[r].from || n->tick >= runs[r].to)
                continue;
            struct pnote pn[PNOTES];
            int np = expand(s, n, pn);
            for (int q = 0; q < np; q++) {
                int32_t end = pn[q].tick + pn[q].len > runs[r].to ? runs[r].to : pn[q].tick + pn[q].len;
                int32_t start = (int32_t)(base + score_ms(s, pn[q].tick) - from_ms), dur = (int32_t)(score_ms(s, end) - score_ms(s, pn[q].tick));
                start = start < 0 ? 0 : start;
                out->notes[k++] = (struct song_note){ start, dur, pn[q].note, (uint8_t)(pn[q].vel * s->vol[n->part % SCORE_PARTS] / 100 < 1 ? 1 : pn[q].vel * s->vol[n->part % SCORE_PARTS] / 100), n->hand == HAND_PEDAL ? HAND_LEFT : n->hand,
                                                     song_prog_of(score_prog_at(s, n->part, pn[q].tick)), n->part % SCORE_PARTS, s->pan[n->part % SCORE_PARTS], 0, 0, (uint8_t)(n->hand == HAND_PEDAL) };
                out->length = start + dur > out->length ? start + dur : out->length;
            }
            used[n->part % SCORE_PARTS] = true;
        }
        for (int32_t bar = runs[r].from; bar < runs[r].to; bar = score_bar_next(s, bar)) {      /* the beats: a bar line starts each bar */
            int m = score_meter_at(s, bar), beat = SCORE_PPQ * 4 / score_meters[m].den, per = score_meters[m].num;
            int32_t next = score_bar_next(s, bar);
            for (int32_t t = bar, q = 0; t < next && t < runs[r].to && nb < beats; t += beat, q++)
                out->beats[nb++] = (struct song_beat){ (int32_t)(base + score_ms(s, t) - from_ms), q == 0, (uint8_t)per, (uint8_t)score_meters[m].den };
        }
        base += score_ms(s, runs[r].to) - from_ms;
    }
    out->n = k;
    sort_by_start(out->notes, k);           /* (a grace note comes before the beat) */
    static __thread bool seen[65536];
    memset(seen, 0, sizeof(seen));                                 /* more than one sound among the parts in use: it can be heard as it is written */
    int sounds = 0;
    for (int q = 0; q < SCORE_PARTS; q++)
        if (used[q] && !seen[s->prog[q]]) {
            seen[s->prog[q]] = true;
            sounds++;
        }
    for (int q = 0; q < SCORE_PARTS; q++)
        drums = drums || (used[q] && SCORE_IS_DRUMS(s->prog[q]));
    bool placed = s->npch > 0;                                  /* sound changes and places between the speakers are heard in the band's way too */
    for (int q = 0; q < SCORE_PARTS; q++)
        placed = placed || (used[q] && s->pan[q]);
    out->multi = sounds > 1 || drums || placed;                           /* (drums are heard with the sounds of the file only) */
    out->nbeats = nb;
    out->unit = score_meters[s->meter].den;
    return true;
}

/* where `ms` of a song lies, in ticks: by its beats */
static int beat_den(const struct song *s, int k)
{
    int d = s->beats[k].den ? s->beats[k].den : s->unit;
    return d == 8 ? 8 : d == 2 ? 2 : 4;
}

/* `bt` holds the tick of every beat of the song (a beat of an eighth is half as long as one of a quarter) */
static double tick_of(const struct song *s, const double *bt, int32_t ms)
{
    if (s->nbeats < 2 || !bt)
        return ms * (double)SCORE_PPQ / 500.0;
    int k = 0;
    while (k + 2 < s->nbeats && s->beats[k + 1].ms <= ms)
        k++;
    double len = s->beats[k + 1].ms - s->beats[k].ms;
    return bt[k] + (ms - s->beats[k].ms) / (len > 0 ? len : 500) * (bt[k + 1] - bt[k]);
}

bool score_from_song(struct score *s, const struct song *in)
{
    if (!in || !in->n)
        return false;
    int per = in->nbeats ? in->beats[0].per : 4, den = in->nbeats ? beat_den(in, 0) : 4;
    double *bt = in->nbeats > 1 ? malloc((size_t)in->nbeats * sizeof(*bt)) : NULL;
    for (int k = 0; bt && k < in->nbeats; k++)
        bt[k] = k ? bt[k - 1] + SCORE_PPQ * 4.0 / beat_den(in, k - 1) : 0;
    s->meter = 0;
    s->ntext = 0;
    for (int i = 0; i < SCORE_METERS; i++)
        if (score_meters[i].num == per && score_meters[i].den == den)
            s->meter = i;
    int beat = SCORE_PPQ * 4 / score_meters[s->meter].den;
    if (in->nbeats > 1) {
        int ms = in->beats[1].ms - in->beats[0].ms;
        s->bpm = ms > 0 ? (int)(60000.0 * beat / SCORE_PPQ / ms + 0.5) : 100;
    }
    s->bpm = s->bpm < 30 ? 30 : s->bpm > 260 ? 260 : s->bpm;
    int meter0 = s->meter, bpm0 = s->bpm;
    score_clear(s);
    s->meter = meter0;                                          /* (what a file starts with) */
    s->bpm = bpm0;
    /* a file with several sounds: each channel is a part of its own (the first eight; a channel that changes its sound gets sound changes) */
    int part_of[16], nparts = 0;
    memset(part_of, -1, sizeof(part_of));
    uint16_t cur[SCORE_PARTS] = { 0 };
    if (in->multi)
        for (int i = 0; i < in->n; i++) {
            const struct song_note *n = &in->notes[i];
            if (!SONG_IS_DRUM(n->prog) && n->prog != SONG_OWN && part_of[n->ch & 15] < 0 && nparts < SCORE_PARTS) {
                part_of[n->ch & 15] = nparts;
                cur[nparts] = s->prog[nparts] = n->prog;
                nparts++;
            }
        }
    int drum_part = -1;                                         /* the drums of the file: a part of their own */
    for (int i = 0; i < in->n && drum_part < 0; i++)
        if (SONG_IS_DRUM(in->notes[i].prog)) {
            drum_part = in->multi ? nparts : 1;
            if (drum_part < SCORE_PARTS)
            {
                s->prog[drum_part] = in->notes[i].prog;
                cur[drum_part] = 0xffff;                        /* (the first kit is the part's own sound, not a change) */
            }
            else
                drum_part = -2;
        }
    s->key = in->key < -7 ? -7 : in->key > 7 ? 7 : in->key;                      /* (a key signature of the file) */
    bool placed[SCORE_PARTS] = { false };                       /* volume and place of a part: those of its first note */
    for (int i = 0; i < in->n && s->count < SCORE_MAX; i++) {
        const struct song_note *n = &in->notes[i];
        if (SONG_IS_DRUM(n->prog) && drum_part < 0)
            continue;
        double a = tick_of(in, bt, n->start), b = tick_of(in, bt, n->start + n->dur);
        int32_t tick = (int32_t)((a + 6) / 12) * 12;
        int len = (int)((b - a + 6) / 12) * 12;
        int keep_vel = s->vel, keep_art = s->art, keep_voice = s->voice;
        static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
        s->vel = n->vel ? n->vel : SCORE_MF;
        s->art = 0;
        s->voice = 0;
        int keep_part = s->part;
        s->part = SONG_IS_DRUM(n->prog) ? drum_part : in->multi && !SONG_IS_DRUM(n->prog) && n->prog != SONG_OWN && part_of[n->ch & 15] >= 0 ? part_of[n->ch & 15] : in->multi && nparts ? nparts - 1 : 0;
        int part = s->part;
        if (part >= 0 && part < SCORE_PARTS && !placed[part]) {
            placed[part] = true;
            if (n->vol)
                s->vol[part] = n->vol > 100 ? 100 : n->vol;
            s->pan[part] = n->pan;
        }
        if (SONG_IS_DRUM(n->prog) && part >= 0 && part < SCORE_PARTS && n->prog != cur[part]) {
            if (cur[part] != 0xffff)                            /* the drum channel changes its kit here */
                score_prog_set_at(s, part, tick < 1 ? 1 : tick, n->prog);
            cur[part] = n->prog;
        }
        if (in->multi && !SONG_IS_DRUM(n->prog) && n->prog != SONG_OWN && part >= 0 && part < SCORE_PARTS && part_of[n->ch & 15] == part && cur[part] != n->prog) {
            cur[part] = n->prog;                                /* the channel changes its sound here */
            score_prog_set_at(s, part, tick < 1 ? 1 : tick, n->prog);
        }
        score_add(s, tick < 0 ? 0 : tick, len < 12 ? 12 : len > 30000 ? 30000 : len, n->note, n->pedal ? HAND_PEDAL : n->hand, s->key < 0 && black[n->note % 12]);
        s->part = keep_part;
        s->vel = keep_vel;
        s->art = keep_art;
        s->voice = keep_voice;
    }
    if (in->nbeats > 1 && bt) {                                 /* changes of the time signature and the tempo: at the start of a bar, what its beats say */
        int cm = s->meter, cb = s->bpm;
        for (int k = 1; k + 1 < in->nbeats; k++) {
            if (!in->beats[k].first)
                continue;
            int d = beat_den(in, k), m = -1;
            for (int i = 0; i < SCORE_METERS; i++)
                if (score_meters[i].num == in->beats[k].per && score_meters[i].den == d)
                    m = i;
            int ms = in->beats[k + 1].ms - in->beats[k].ms;
            int bpm = ms > 0 ? (int)(60000.0 * (4.0 / d) / ms + 0.5) : cb;
            bpm = bpm < 30 ? 30 : bpm > 260 ? 260 : bpm;
            int32_t at = (int32_t)(bt[k] + 0.5);
            if (m >= 0 && m != cm && score_set_meter_at(s, at, m))
                cm = m;
            if (abs(bpm - cb) >= 3 && score_set_bpm_at(s, at, bpm))
                cb = bpm;
        }
    }
    for (int i = 0; i < in->ntexts; i++) {                      /* the words and chords of the file, on the same grid as the notes */
        int32_t tick = (int32_t)((tick_of(in, bt, in->texts[i].ms) + 6) / 12) * 12;
        if (in->texts[i].kind == SCORE_CHORD)
            tick = score_bar_start(s, tick);
        char word[24];
        snprintf(word, sizeof(word), "%s%s", in->texts[i].s, in->texts[i].kind == SCORE_LYRIC && (in->texts[i].flags & SONG_TEXT_JOIN) ? "-" : "");
        text_add(s, tick < 0 ? 0 : tick, in->texts[i].kind, word, strlen(word));
    }
    free(bt);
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

struct event { int32_t tick; uint8_t on, note, vel, ch, hi; };     /* on: 0 a key let go, 1 the sound of the channel changes (note: the program, vel: the bank's controller 0 (0 = no bank), hi: its controller 32), 2 a key struck */

static int by_time(const void *x, const void *y)
{
    const struct event *a = x, *b = y;
    return a->tick != b->tick ? (a->tick < b->tick ? -1 : 1) : (int)a->on - (int)b->on;      /* a key is let go before it is struck again */
}

static void track(struct mid *m, const struct score *s, int hand, struct event *ev)
{
    put(m, "MTrk\0\0\0\0", 8);
    size_t from = m->len;
    const char *name = hand == HAND_LEFT ? tr("Left hand") : hand == HAND_PEDAL ? tr("Pedal") : tr("Right hand");
    varnum(m, 0);
    byte(m, 0xff), byte(m, 3), byte(m, (int)strlen(name));
    put(m, name, strlen(name));
    if (hand == HAND_RIGHT) {                                   /* the key (the tempo and the time signature come with the other events) */
        uint8_t head[] = { 0, 0xff, 0x59, 2, (uint8_t)(int8_t)s->key, 0 };
        put(m, head, sizeof(head));
    }
    struct score_run runs[SCORE_RUNS];                          /* a piece with repeats is written as it is played */
    int nruns = score_runs(s, runs, SCORE_RUNS);
    struct meta { int32_t tick; uint8_t kind; int a, b; const struct score_text *t; } *meta = NULL;
    int nmeta = 0;
    int32_t span = 0;
    for (int r = 0; r < nruns; r++)
        span += runs[r].to - runs[r].from;
    if (hand == HAND_RIGHT)
        meta = malloc(((size_t)nruns * (size_t)(s->ntext + s->nchg + 2) + (size_t)span / 24 + 2) * sizeof(*meta));
    bool in_use[SCORE_PARTS] = { false };                       /* each part has a channel, and its sound is set at the start */
    for (int i = 0; i < s->count; i++)
        if (s->n[i].hand == hand)
            in_use[s->n[i].part % SCORE_PARTS] = true;
    for (int part = 0; part < SCORE_PARTS; part++)              /* volume and place of each part (the sound comes with the events: it can change) */
        if (in_use[part] && !SCORE_IS_DRUMS(s->prog[part])) {
            varnum(m, 0);
            byte(m, 0xb0 | part), byte(m, 7), byte(m, s->vol[part] * 127 / 100);
            varnum(m, 0);
            byte(m, 0xb0 | part), byte(m, 10), byte(m, 64 + s->pan[part] * 63 / 100);
        }
    int ti = 0;                                                 /* the words and chords: lyric and text events of the right hand's track */
    int32_t at = 0, off = 0;
    int k = 0;
    for (int r = 0; r < nruns; r++) {
        for (int i = 0; i < s->count; i++) {
            const struct score_note *n = &s->n[i];
            if (n->hand != hand || n->tick < runs[r].from || n->tick >= runs[r].to || k + 2 > 2 * SCORE_MAX)
                continue;
            struct pnote pn[PNOTES];
            int np = expand(s, n, pn);
            for (int q = 0; q < np && k + 2 <= 2 * SCORE_MAX; q++) {
                int32_t end = pn[q].tick + pn[q].len > runs[r].to ? runs[r].to : pn[q].tick + pn[q].len, at = pn[q].tick < runs[r].from ? runs[r].from : pn[q].tick;
                ev[k++] = (struct event){ off + at - runs[r].from, 2, pn[q].note, pn[q].vel, channel_of(s, n->part), 0 };
                ev[k++] = (struct event){ off + end - runs[r].from, 0, pn[q].note, 0, channel_of(s, n->part), 0 };
            }
        }
        for (int part = 0; part < SCORE_PARTS; part++) {        /* the sounds: those of the run's start, and the changes in it */
            if (!in_use[part] || k + 1 > 2 * SCORE_MAX)
                continue;
            int p0 = score_prog_at(s, part, runs[r].from);
            if (p0 < 128)
                ev[k++] = (struct event){ off, 1, (uint8_t)p0, 0, (uint8_t)part, 0 };
            else if (SCORE_IS_VARIATION(p0))
                ev[k++] = (struct event){ off, 1, (uint8_t)(p0 & 127), (uint8_t)(((p0 >> 7) - 1) & 127), (uint8_t)part, (uint8_t)(((p0 >> 7) - 1) >> 7) };
            else if (p0 >= SCORE_KIT && p0 < 256)                  /* a kit of the font: the program of the drum channel */
                ev[k++] = (struct event){ off, 1, (uint8_t)(p0 - SCORE_KIT), 0, 9, 0 };
            else if (p0 == SCORE_DRUMS) {                                  /* the own kit, when the part also has kits of the font: bank 127 says it */
                bool kits = false;
                for (int i = 0; i < s->npch; i++)
                    kits = kits || (s->pch[i].part == part && s->pch[i].prog >= SCORE_KIT && s->pch[i].prog < 256);
                if (kits)
                    ev[k++] = (struct event){ off, 1, 0, 127, 9, 0 };
            }
            for (int i = 0; i < s->npch; i++)
                if (s->pch[i].part == part && s->pch[i].tick > runs[r].from && s->pch[i].tick < runs[r].to && SCORE_IS_DRUMS(s->pch[i].prog) && k + 1 <= 2 * SCORE_MAX)
                    ev[k++] = s->pch[i].prog == SCORE_DRUMS ? (struct event){ off + s->pch[i].tick - runs[r].from, 1, 0, 127, 9, 0 }      /* a kit changes on the drum channel (127: the own one) */
                                                            : (struct event){ off + s->pch[i].tick - runs[r].from, 1, (uint8_t)(s->pch[i].prog - SCORE_KIT), 0, 9, 0 };
                else if (s->pch[i].part == part && s->pch[i].tick > runs[r].from && s->pch[i].tick < runs[r].to && (s->pch[i].prog < 128 || SCORE_IS_VARIATION(s->pch[i].prog)) && k + 1 <= 2 * SCORE_MAX)
                    ev[k++] = (struct event){ off + s->pch[i].tick - runs[r].from, 1, (uint8_t)(s->pch[i].prog & 127), s->pch[i].prog < 128 ? 0 : (uint8_t)(((s->pch[i].prog >> 7) - 1) & 127), (uint8_t)part, s->pch[i].prog < 128 ? 0 : (uint8_t)(((s->pch[i].prog >> 7) - 1) >> 7) };
        }
        if (meta) {
            meta[nmeta++] = (struct meta){ off, 1, score_meter_at(s, runs[r].from), score_bpm_at(s, runs[r].from), NULL };
            for (int i = 0; i < s->nchg; i++)
                if (s->chg[i].tick > runs[r].from && s->chg[i].tick < runs[r].to)
                    meta[nmeta++] = (struct meta){ off + s->chg[i].tick - runs[r].from, 1, s->chg[i].meter, s->chg[i].bpm, NULL };
            for (int32_t t = runs[r].from / 24 * 24 + 24; t < runs[r].to; t += 24)          /* a glide of the tempo: a step each half beat */
                if (score_ramp_at(s, t))
                    meta[nmeta++] = (struct meta){ off + t - runs[r].from, 1, score_meter_at(s, t), score_bpm_at(s, t), NULL };
            for (int i = 0; i < s->ntext; i++)
                if (s->t[i].tick >= runs[r].from && s->t[i].tick < runs[r].to)
                    meta[nmeta++] = (struct meta){ off + s->t[i].tick - runs[r].from, 2, 0, 0, &s->t[i] };
        }
        off += runs[r].to - runs[r].from;
    }
    qsort(ev, (size_t)k, sizeof(*ev), by_time);
    if (meta) {                                                 /* (a stable order: by tick, and as they were met) */
        for (int i = 1; i < nmeta; i++) {
            struct meta x = meta[i];
            int j = i;
            for (; j > 0 && meta[j - 1].tick > x.tick; j--)
                meta[j] = meta[j - 1];
            meta[j] = x;
        }
    }
    for (int i = 0; i <= k; i++) {
        while (meta && ti < nmeta && (i == k || meta[ti].tick <= ev[i].tick)) {
            const struct meta *mt = &meta[ti++];
            varnum(m, (uint32_t)(mt->tick - at));
            at = mt->tick;
            if (mt->kind == 1) {
                uint32_t us = 60000000u / (uint32_t)(mt->b > 0 ? mt->b : 100);
                int den = score_meters[mt->a].den;
                uint8_t head[] = { 0xff, 0x51, 3, (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us,
                                   0, 0xff, 0x58, 4, (uint8_t)score_meters[mt->a].num, (uint8_t)(den == 8 ? 3 : 2), 24, 8 };
                put(m, head, sizeof(head));
                continue;
            }
            const struct score_text *t = mt->t;
            const char *tag = t->kind == SCORE_CHORD ? "chord:" : "";
            size_t n = strlen(tag) + strlen(t->s);
            byte(m, 0xff), byte(m, t->kind == SCORE_CHORD ? 1 : 5), byte(m, (int)n);
            put(m, tag, strlen(tag));
            put(m, t->s, strlen(t->s));
        }
        if (i == k)
            break;
        varnum(m, (uint32_t)(ev[i].tick - at));
        at = ev[i].tick;
        if (ev[i].on == 1) {
            if (ev[i].vel || ev[i].hi) {                        /* a variation: the bank first (controller 0, and 32 for a bank above 127) */
                byte(m, 0xb0 | ev[i].ch), byte(m, 0), byte(m, ev[i].vel), varnum(m, 0);
                if (ev[i].hi)
                    byte(m, 0xb0 | ev[i].ch), byte(m, 32), byte(m, ev[i].hi), varnum(m, 0);
            }
            byte(m, 0xc0 | ev[i].ch), byte(m, ev[i].note);
            continue;
        }
        byte(m, (ev[i].on ? 0x90 : 0x80) | ev[i].ch), byte(m, ev[i].note), byte(m, ev[i].on ? ev[i].vel : 0);
    }
    free(meta);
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
        bool pedal = false;                                          /* a third track when there is a pedal staff */
        for (int i = 0; i < s->count; i++)
            pedal = pedal || s->n[i].hand == HAND_PEDAL;
        uint8_t head[] = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, (uint8_t)(pedal ? 3 : 2), 0, SCORE_PPQ };
        put(&m, head, sizeof(head));
        track(&m, s, HAND_RIGHT, ev);
        track(&m, s, HAND_LEFT, ev);
        if (pedal)
            track(&m, s, HAND_PEDAL, ev);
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

/* the syllable that goes with the note at `tick`: the text, and begin / middle / end / single */
static const char *xml_syllable(const struct score *s, int32_t tick, char *word, size_t size)
{
    for (int i = 0; i < s->ntext; i++) {
        if (s->t[i].kind != SCORE_LYRIC || s->t[i].tick != tick)
            continue;
        size_t n = strlen(s->t[i].s);
        bool before = false, after = n && s->t[i].s[n - 1] == '-';
        for (int k = i - 1; k >= 0; k--)
            if (s->t[k].kind == SCORE_LYRIC) {
                before = s->t[k].s[strlen(s->t[k].s) - 1] == '-';
                break;
            }
        snprintf(word, size, "%.*s", (int)(after ? n - 1 : n), s->t[i].s);
        return after ? (before ? "middle" : "begin") : (before ? "end" : "single");
    }
    return NULL;
}

/* is `n` the note a glissando of another note runs to */
static bool is_gliss_stop(const struct score *sc, const struct score_note *n)
{
    for (int i = 0; i < sc->count; i++)
        if ((sc->n[i].art & SCORE_GLISS) && score_gliss_next(sc, &sc->n[i]) == n)
            return true;
    return false;
}

static void xml_event(FILE *f, const struct xev *e, int voice, int staff, bool key_flats, const struct score *sc)
{
    static const char *const sharp_step[12] = { "C", "C", "D", "D", "E", "F", "F", "G", "G", "A", "A", "B" };
    static const int black[12] = { 0, 1, 0, 1, 0, 0, 1, 0, 1, 0, 1, 0 };
    (void)key_flats;
    if (!e->tie_in && e->nn)                                        /* the grace notes that lean on this one come first */
        for (int q = 0; q < sc->count; q++) {
            const struct score_note *g = &sc->n[q];
            if (!(g->art & SCORE_GRACE) || g->tick != e->tick || g->hand != e->nt[0]->hand)
                continue;
            int pc = g->note % 12, flat = black[pc] && g->flat;
            fprintf(f, "      <note>\n        <grace slash=\"yes\"/>\n        <pitch>\n          <step>%s</step>\n", flat ? sharp_step[pc + 1] : sharp_step[pc]);
            if (black[pc])
                fprintf(f, "          <alter>%d</alter>\n", flat ? -1 : 1);
            fprintf(f, "          <octave>%d</octave>\n        </pitch>\n        <voice>%d</voice>\n        <type>eighth</type>\n        <staff>%d</staff>\n      </note>\n", g->note / 12 - 1, voice, staff);
        }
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
        int slur_start = 0, slur_stop = 0;                          /* the curves that begin or end at this note (one of its hand) */
        for (int q = 0; q < sc->nspan && !k; q++)
            if (sc->span[q].kind == SPAN_SLUR && sc->span[q].hand == n->hand) {
                slur_start += sc->span[q].from == n->tick && !e->tie_in;
                slur_stop += sc->span[q].to == n->tick && !e->tie_out;
            }
        if (e->tie_in || e->tie_out || slur_start || slur_stop || (n->art & (SCORE_STACCATO | SCORE_ACCENT | SCORE_FERMATA | SCORE_TRILL | SCORE_MORDENT | SCORE_TURN | SCORE_IMORDENT | SCORE_ITURN | SCORE_TREM | SCORE_ARPEGGIO | SCORE_GLISS)) || is_gliss_stop(sc, n)) {
            fprintf(f, "        <notations>\n");
            if (slur_stop)
                fprintf(f, "          <slur type=\"stop\" number=\"1\"/>\n");
            if (slur_start)
                fprintf(f, "          <slur type=\"start\" number=\"1\"/>\n");
            if (n->art & SCORE_FERMATA)
                fprintf(f, "          <fermata/>\n");
            if (n->art & (SCORE_TRILL | SCORE_MORDENT | SCORE_TURN | SCORE_IMORDENT | SCORE_ITURN | SCORE_TREM))
                fprintf(f, "          <ornaments>%s</ornaments>\n", n->art & SCORE_TRILL ? "<trill-mark/>" : n->art & SCORE_TURN ? "<turn/>" : n->art & SCORE_ITURN ? "<inverted-turn/>" :
                        n->art & SCORE_IMORDENT ? "<inverted-mordent/>" : n->art & SCORE_TREM ? "<tremolo type=\"single\">3</tremolo>" : "<mordent/>");
            if (n->art & SCORE_ARPEGGIO)
                fprintf(f, "          <arpeggiate/>\n");
            if (is_gliss_stop(sc, n))
                fprintf(f, "          <glissando type=\"stop\" number=\"1\"/>\n");
            if ((n->art & SCORE_GLISS) && score_gliss_next(sc, n))
                fprintf(f, "          <glissando type=\"start\" number=\"1\" line-type=\"solid\"/>\n");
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
        char word[32];
        const char *syll = staff == 1 && voice == 1 && !k && !e->tie_in ? xml_syllable(sc, e->tick, word, sizeof(word)) : NULL;
        if (syll) {
            fprintf(f, "        <lyric number=\"1\"><syllabic>%s</syllabic><text>", syll);
            xml_escape(f, word);
            fprintf(f, "</text></lyric>\n");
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
        if (n->hand != hand || n->voice != voice || n->tick >= to || n->tick + n->len <= from || (n->art & SCORE_GRACE))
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
    int bar = score_bar(s), bars = 0, prev_level = -1;
    for (int32_t t = 0; t < score_end(s); t = score_bar_next(s, t))
        bars++;
    bars = bars < 1 ? 1 : bars;
    int prev_meter = -1, prev_bpm = -1, prev_ramp = 0;
    bool pedal = false;                                         /* a third staff when notes are written for the pedal */
    for (int i = 0; i < s->count; i++)
        pedal = pedal || s->n[i].hand == HAND_PEDAL;
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE score-partwise PUBLIC \"-//Recordare//DTD MusicXML 3.1 Partwise//EN\" "
               "\"http://www.musicxml.org/dtds/partwise.dtd\">\n<score-partwise version=\"3.1\">\n  <work><work-title>");
    xml_escape(f, title);
    fprintf(f, "</work-title></work>\n  <part-list>\n    <score-part id=\"P1\"><part-name>Piano</part-name></score-part>\n  </part-list>\n  <part id=\"P1\">\n");
    int32_t from = 0;
    for (int m = 0; m < bars; m++, from += bar) {
        int32_t to = score_bar_next(s, from);
        int meter = score_meter_at(s, from), bpm = score_bpm_at(s, from);
        bar = to - from;
        fprintf(f, "    <measure number=\"%d\">\n", m + 1);
        for (int i = 0; i < s->nmark; i++) {                        /* the repeat signs and endings of the bar */
            const struct score_mark *k = &s->mark[i];
            if (k->tick != from)
                continue;
            if (k->kind == MARK_START)
                fprintf(f, "      <barline location=\"left\"><repeat direction=\"forward\"/></barline>\n");
            else if (k->kind == MARK_SEGNO)
                fprintf(f, "      <direction placement=\"above\"><direction-type><segno/></direction-type><sound segno=\"segno\"/></direction>\n");
            else if (k->kind == MARK_CODA)
                fprintf(f, "      <direction placement=\"above\"><direction-type><coda/></direction-type><sound coda=\"coda\"/></direction>\n");
            else if (k->kind == MARK_VOLTA1 || k->kind == MARK_VOLTA2)
                fprintf(f, "      <barline location=\"left\"><ending number=\"%d\" type=\"start\"/></barline>\n", k->kind == MARK_VOLTA1 ? 1 : 2);
        }
        if (!m || meter != prev_meter) {
            fprintf(f, "      <attributes>\n        <divisions>%d</divisions>\n", SCORE_PPQ);
            if (!m)
                fprintf(f, "        <key><fifths>%d</fifths></key>\n", s->key);
            fprintf(f, "        <time><beats>%d</beats><beat-type>%d</beat-type></time>\n", score_meters[meter].num, score_meters[meter].den);
            if (!m) {
                fprintf(f, "        <staves>%d</staves>\n", pedal ? 3 : 2);
                fprintf(f, "        <clef number=\"1\"><sign>G</sign><line>2</line></clef>\n        <clef number=\"2\"><sign>F</sign><line>4</line></clef>\n");
                if (pedal)
                    fprintf(f, "        <clef number=\"3\"><sign>F</sign><line>4</line></clef>\n");
            }
            fprintf(f, "      </attributes>\n");
        }
        int ramp = score_ramp_at(s, from);
        if (ramp && !prev_ramp)
            fprintf(f, "      <direction placement=\"above\"><direction-type><words>%s</words></direction-type><sound tempo=\"%d\"/></direction>\n", ramp > 0 ? "accel." : "rit.", bpm);
        else if (ramp)
            fprintf(f, "      <direction><sound tempo=\"%d\"/></direction>\n", bpm);
        else if (!m || bpm != prev_bpm)
            fprintf(f, "      <direction placement=\"above\"><direction-type><metronome><beat-unit>quarter</beat-unit><per-minute>%d</per-minute></metronome></direction-type>"
                       "<sound tempo=\"%d\"/></direction>\n", bpm, bpm);
        prev_ramp = ramp;
        prev_meter = meter;
        prev_bpm = bpm;
        for (int i = 0; i < s->nspan; i++)                          /* a hairpin begins in the bar its first note is in */
            if (s->span[i].kind != SPAN_SLUR && s->span[i].from >= from && s->span[i].from < to)
                fprintf(f, "      <direction placement=\"below\"><direction-type><wedge type=\"%s\" number=\"%d\"/></direction-type><staff>%d</staff></direction>\n",
                        s->span[i].kind == SPAN_CRESC ? "crescendo" : "diminuendo", 1 + s->span[i].hand, 1 + s->span[i].hand);
        for (int i = 0; i < s->ntext; i++)                          /* the chord names of the bar, over the first staff */
            if (s->t[i].kind == SCORE_CHORD && s->t[i].tick == from) {
                fprintf(f, "      <direction placement=\"above\"><direction-type><words>");
                xml_escape(f, s->t[i].s);
                fprintf(f, "</words></direction-type><staff>1</staff></direction>\n");
            }
        for (int h = 0; h < (pedal ? 3 : 2); h++) {
            int hand = h == 0 ? HAND_RIGHT : h == 1 ? HAND_LEFT : HAND_PEDAL, staff = h + 1;
            bool wrote = false;
            for (int v = 0; v < 4; v++) {                           /* the hand's voices 1 to 4, each with a lane or two for overlaps */
                int n = xml_events(s, hand, v, from, to, ev);
                if (!n) {
                    if (!v && !xml_events(s, hand, 1, from, to, ev) && !xml_events(s, hand, 2, from, to, ev) && !xml_events(s, hand, 3, from, to, ev)) {
                        xml_rest(f, bar, staff * 10 - 9, staff, true);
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
                    int pos = from, voice = staff * 10 - 9 + v * 2 + l;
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
                            xml_event(f, &ev[i], voice, staff, s->key < 0, s);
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
        for (int i = 0; i < s->nmark; i++)
            if (s->mark[i].kind == MARK_END && s->mark[i].tick == to) {
                bool volta = false;                                 /* is the repeat closed by a first ending? */
                for (int j = i - 1; j >= 0 && s->mark[j].kind != MARK_START && s->mark[j].kind != MARK_END; j--)
                    volta = volta || s->mark[j].kind == MARK_VOLTA1;
                fprintf(f, "      <barline location=\"right\">%s<repeat direction=\"backward\"/></barline>\n", volta ? "<ending number=\"1\" type=\"stop\"/>" : "");
            }
        for (int i = 0; i < s->nspan; i++)                          /* ... and ends in the bar of its last note */
            if (s->span[i].kind != SPAN_SLUR && s->span[i].to >= from && s->span[i].to < to)
                fprintf(f, "      <direction placement=\"below\"><direction-type><wedge type=\"stop\" number=\"%d\"/></direction-type><staff>%d</staff></direction>\n",
                        1 + s->span[i].hand, 1 + s->span[i].hand);
        for (int i = 0; i < s->nmark; i++) {                        /* the jumps that close the bar */
            const struct score_mark *k = &s->mark[i];
            if (k->tick != to || k->kind < MARK_FINE)
                continue;
            static const char *const words[] = { N_("Fine"), "D.C.", "D.S.", N_("To Coda") };
            static const char *const sound[] = { "fine=\"yes\"", "dacapo=\"yes\"", "dalsegno=\"segno\"", "tocoda=\"coda\"" };
            fprintf(f, "      <direction placement=\"below\"><direction-type><words>%s</words></direction-type><sound %s/></direction>\n", words[k->kind - MARK_FINE], sound[k->kind - MARK_FINE]);
        }
        fprintf(f, "    </measure>\n");
    }
    fprintf(f, "  </part>\n</score-partwise>\n");
    free(ev);
    return fclose(f) == 0;
}
