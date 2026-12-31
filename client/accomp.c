/* accomp.c - see accomp.h */
#include "accomp.h"
#include "../src/lang.h"

#include <string.h>

const char *const accomp_quality_names[CH_QUALITIES] = { N_("MAJOR"), N_("MINOR"), "7", N_("MAJ7"), N_("MIN7"), N_("DIM"), N_("AUG"), N_("SUS2"), N_("SUS4") };
const char *const accomp_pattern_names[PAT_COUNT] = { N_("BLOCK"), N_("BEATS"), N_("ALBERTI"), N_("ARPEGGIO"), N_("OOM-PAH"), N_("PAH-PAH") };
const char *const accomp_bass_names[BASS_COUNT] = { N_("NONE"), N_("ROOT"), N_("ROOT-FIFTH"), N_("OCTAVES"), N_("WALKING") };

static const int intervals[CH_QUALITIES][4] = {
    { 0, 4, 7, -1 }, { 0, 3, 7, -1 }, { 0, 4, 7, 10 }, { 0, 4, 7, 11 }, { 0, 3, 7, 10 }, { 0, 3, 6, -1 }, { 0, 4, 8, -1 }, { 0, 2, 7, -1 }, { 0, 5, 7, -1 },
};

static int letter_pc(char c)
{
    switch (c) {
    case 'C': return 0;
    case 'D': return 2;
    case 'E': return 4;
    case 'F': return 5;
    case 'G': return 7;
    case 'A': return 9;
    case 'B': return 11;
    default: return -1;
    }
}

/* a note name at p (a capital letter, then # or b): its pitch class and the length of the name, -1 when there is none */
static int note_name(const char *p, int *len)
{
    int pc = letter_pc(p[0]);
    if (pc < 0)
        return -1;
    *len = 1;
    if (p[1] == '#')
        pc = (pc + 1) % 12, *len = 2;
    else if (p[1] == 'b')
        pc = (pc + 11) % 12, *len = 2;
    return pc;
}

bool accomp_parse(const char *name, struct chord *c)
{
    int len = 0;
    if (!name || !*name || (name[0] < 'A' || name[0] > 'G'))
        return false;
    int root = note_name(name, &len);
    if (root < 0)
        return false;
    const char *q = name + len;
    char qual[12] = "";
    size_t n = 0;
    while (q[n] && q[n] != '/' && n < sizeof(qual) - 1)
        qual[n] = q[n], n++;
    qual[n] = 0;
    int quality;
    if (!*qual || !strcmp(qual, "maj") || !strcmp(qual, "M"))
        quality = CH_MAJOR;
    else if (!strcmp(qual, "m") || !strcmp(qual, "min") || !strcmp(qual, "-"))
        quality = CH_MINOR;
    else if (!strcmp(qual, "7"))
        quality = CH_7;
    else if (!strcmp(qual, "maj7") || !strcmp(qual, "M7"))
        quality = CH_MAJ7;
    else if (!strcmp(qual, "m7") || !strcmp(qual, "min7") || !strcmp(qual, "-7"))
        quality = CH_MIN7;
    else if (!strcmp(qual, "dim") || !strcmp(qual, "o"))
        quality = CH_DIM;
    else if (!strcmp(qual, "aug") || !strcmp(qual, "+"))
        quality = CH_AUG;
    else if (!strcmp(qual, "sus2"))
        quality = CH_SUS2;
    else if (!strcmp(qual, "sus4") || !strcmp(qual, "sus"))
        quality = CH_SUS4;
    else
        return false;
    int bass = -1;
    if (q[n] == '/') {
        int bl = 0;
        bass = note_name(q + n + 1, &bl);
        if (bass < 0 || q[n + 1 + bl])
            return false;
    }
    c->root = root, c->quality = quality, c->bass = bass;
    return true;
}

const char *accomp_root_name(int root)
{
    static const char *const names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    return names[((root % 12) + 12) % 12];
}

int accomp_notes(const struct chord *c, int base, int inversion, int *out)
{
    int n = 0;
    for (int i = 0; i < 4 && intervals[c->quality][i] >= 0; i++)
        out[n++] = base + c->root + intervals[c->quality][i];
    for (int k = 0; k < inversion && k < n - 1; k++) {
        int low = out[0];
        memmove(out, out + 1, (size_t)(n - 1) * sizeof(*out));
        out[n - 1] = low + 12;
    }
    return n;
}

/* one note of the backing, in the chosen part: the hand is the left one (the backing lies below the middle) */
static void put(struct score *s, int part, int32_t tick, int len, int note)
{
    if (note < 21 || note > 108 || len < 1)
        return;
    int keep = s->part;
    s->part = part;
    score_add(s, tick, len, note, HAND_LEFT, false);
    s->part = keep;
}

static int third_of(int quality)
{
    return quality == CH_MINOR || quality == CH_MIN7 || quality == CH_DIM ? 3 : quality == CH_SUS2 ? 2 : quality == CH_SUS4 ? 5 : 4;
}

static int fifth_of(int quality) { return quality == CH_DIM ? 6 : quality == CH_AUG ? 8 : 7; }

/* the pattern of one stretch [t, t + len) of a chord (a bar or less) */
static void pattern(struct score *s, int part, int pat, const int *ct, int n, int32_t t, int len, int beat, bool first_bar)
{
    (void)first_bar;
    int beats = len / beat > 0 ? len / beat : 1, eighth = beat >= 48 ? beat / 2 : beat;
    switch (pat) {
    case PAT_BLOCK:
        for (int i = 0; i < n; i++)
            put(s, part, t, len, ct[i]);
        break;
    case PAT_BEATS:
        for (int b = 0; b < beats; b++)
            for (int i = 0; i < n; i++)
                put(s, part, t + b * beat, beat, ct[i]);
        break;
    case PAT_ALBERTI: {                                         /* low, high, middle, high */
        static const int order3[4] = { 0, 2, 1, 2 }, order4[4] = { 0, 3, 1, 2 };
        const int *o = n >= 4 ? order4 : order3;
        for (int k = 0; k * eighth < len; k++)
            put(s, part, t + k * eighth, eighth, ct[o[k % 4]]);
        break;
    }
    case PAT_ARPEGGIO: {                                        /* up and down through the chord */
        int cycle = n > 1 ? 2 * n - 2 : 1;
        for (int k = 0; k * eighth < len; k++) {
            int j = k % cycle;
            put(s, part, t + k * eighth, eighth, ct[j < n ? j : cycle - j]);
        }
        break;
    }
    case PAT_PAH:                                               /* nothing on the first beat (the bass has it), the chord on the others */
        for (int b = 1; b < beats; b++)
            for (int i = 0; i < n; i++)
                put(s, part, t + b * beat, beat, ct[i]);
        break;
    case PAT_OOMPAH:                                            /* the root on the strong beats, the chord on the others */
        for (int b = 0; b < beats; b++) {
            int32_t at = t + b * beat;
            if (b % 2 == 0)
                put(s, part, at, beat, ct[0] - (b == 0 ? 12 : 5));              /* the root; on the third beat the fifth below it */
            else
                for (int i = 1; i < n; i++)
                    put(s, part, at, beat, ct[i]);
        }
        break;
    }
}

/* the bass of one stretch: `root` is the bass note in 36 .. 47; `next` the root of the next chord (-1: none) */
static void bassline(struct score *s, int part, int style, const struct chord *c, int root, int next, int32_t t, int len, int beat)
{
    int beats = len / beat > 0 ? len / beat : 1;
    switch (style) {
    case BASS_ROOT:
        put(s, part, t, len, root);
        break;
    case BASS_FIFTH: {
        int half = beats >= 2 ? (beats / 2) * beat : len;
        put(s, part, t, half, root);
        if (half < len)
            put(s, part, t + half, len - half, root + fifth_of(c->quality));
        break;
    }
    case BASS_OCTAVES:
        for (int b = 0; b < beats; b++)
            put(s, part, t + b * beat, beat, root + (b % 2 ? 12 : 0));
        break;
    case BASS_WALKING:
        for (int b = 0; b < beats; b++) {
            int note;
            if (b == beats - 1 && beats >= 2)                   /* the way into the next chord: a semitone under its root (the fifth when there is none) */
                note = next >= 0 ? next - 1 : root + fifth_of(c->quality);
            else
                note = b == 0 ? root : b == 1 ? root + third_of(c->quality) : root + fifth_of(c->quality);
            put(s, part, t + b * beat, beat, note);
        }
        break;
    }
}

int accomp_fill(struct score *s, int32_t from, int32_t to, int pat, int bass, int chords_part, int bass_part)
{
    int32_t limit = score_end(s);
    limit = limit > 0 ? score_bar_next(s, limit - 1) : 0;
    to = to <= 0 || to > limit ? limit : to;
    struct { int32_t tick; struct chord c; } list[64];
    int n = 0;
    for (int i = 0; i < s->ntext && n < 64; i++)
        if (s->t[i].kind == SCORE_CHORD && s->t[i].tick >= from && s->t[i].tick < to && accomp_parse(s->t[i].s, &list[n].c))
            list[n++].tick = s->t[i].tick;
    for (int i = 1; i < n; i++) {                                /* (by tick) */
        typeof(list[0]) x = list[i];
        int j = i;
        for (; j > 0 && list[j - 1].tick > x.tick; j--)
            list[j] = list[j - 1];
        list[j] = x;
    }
    int keep_art = s->art, keep_voice = s->voice;
    s->art = 0;
    s->voice = 0;
    for (int i = 0; i < n; i++) {
        int32_t end = i + 1 < n ? list[i + 1].tick : to, t = list[i].tick;
        int ct[4], nt = accomp_notes(&list[i].c, 48, 0, ct);
        int root = 36 + (list[i].c.bass >= 0 ? list[i].c.bass : list[i].c.root);
        int next = i + 1 < n ? 36 + (list[i + 1].c.bass >= 0 ? list[i + 1].c.bass : list[i + 1].c.root) : -1;
        while (t < end) {
            int32_t len = score_bar_len(s, t);
            len = t + len > end ? end - t : len;
            if (len < 1)
                break;
            const struct score_meter *m = &score_meters[score_meter_at(s, t)];
            int beat = m->den == 8 ? SCORE_PPQ / 2 : SCORE_PPQ;
            if (chords_part >= 0)
                pattern(s, chords_part, pat, ct, nt, t, len, beat, t == list[i].tick);
            if (bass != BASS_OFF && bass_part >= 0)
                bassline(s, bass_part, bass, &list[i].c, root, t + len >= end ? next : -1, t, len, beat);
            t += len;
        }
    }
    s->art = keep_art;
    s->voice = keep_voice;
    return n;
}

const char *const accomp_drum_names[DR_COUNT] = { N_("ROCK"), N_("DISCO"), N_("WALTZ"), N_("BOSSA NOVA"), N_("SHUFFLE"), N_("BALLAD") };

/* a pattern: the length of a step in ticks, and for each drum a line of steps: x a hit, o a soft one, . nothing; a bar longer than the lines cycles them */
struct drum_line { int note; const char *steps; };
static const struct drum_pattern { int step; struct drum_line line[5]; } drum_patterns[DR_COUNT] = {
    [DR_ROCK] = { 12, { { 36, "x.......x.o....." }, { 38, "....x.......x..." }, { 42, "x.o.x.o.x.o.x.o." }, { 0, 0 } } },
    [DR_DISCO] = { 12, { { 36, "x...x...x...x..." }, { 38, "....x.......x..." }, { 46, "..x...x...x...x." }, { 42, "o.o.o.o.o.o.o.o." }, { 0, 0 } } },
    [DR_WALTZ] = { 12, { { 36, "x..........." }, { 37, "....x...x..." }, { 42, "o.o.o.o.o.o." }, { 0, 0 } } },
    [DR_BOSSA] = { 12, { { 36, "x..x..x.x..x..x." }, { 37, "x..x..x...x..x.." }, { 42, "o.o.o.o.o.o.o.o." }, { 0, 0 } } },
    [DR_SHUFFLE] = { 16, { { 36, "x.....x....." }, { 38, "...x.....x.." }, { 42, "x.xx.xx.xx.x" }, { 0, 0 } } },
    [DR_BALLAD] = { 12, { { 36, "x.....x......." }, { 37, "....x.......x..." }, { 42, "o.o.o.o.o.o.o.o." }, { 0, 0 } } },
};

static void drum_bar(struct score *s, const struct drum_pattern *p, int32_t t, int32_t len, int32_t to)
{
    for (int l = 0; l < 5 && p->line[l].steps; l++) {
        int n = (int)strlen(p->line[l].steps);
        for (int k = 0; k * p->step < len && t + k * p->step < to; k++) {
            char ch = p->line[l].steps[k % n];
            if (ch == '.')
                continue;
            s->vel = ch == 'o' ? SCORE_P : SCORE_MF;
            score_add(s, t + k * p->step, p->step, p->line[l].note, HAND_LEFT, false);
        }
    }
}

int accomp_drums(struct score *s, int32_t from, int32_t to, int style, int part)
{
    if (style < 0 || style >= DR_COUNT || part < 0 || part >= SCORE_PARTS)
        return 0;
    int32_t limit = score_end(s);
    limit = limit > 0 ? score_bar_next(s, limit - 1) : 0;
    to = to <= 0 || to > limit ? limit : to;
    const struct drum_pattern *p = &drum_patterns[style];
    int keep_part = s->part, keep_art = s->art, keep_voice = s->voice, keep_vel = s->vel, bars = 0;
    s->part = part, s->art = 0, s->voice = 0;
    for (int32_t t = from; t < to;) {
        int32_t len = score_bar_len(s, t);
        if (len < 1)
            break;
        drum_bar(s, p, t, len, to);
        t += len;
        bars++;
    }
    s->part = keep_part, s->art = keep_art, s->voice = keep_voice, s->vel = keep_vel;
    return bars;
}

/* ---- the backing that plays by itself ---- */

const char *const accomp_style_names[ST_COUNT] = { N_("ROCK"), N_("DISCO"), N_("WALTZ"), N_("BOSSA"), N_("SHUFFLE"), N_("BALLAD") };

static const struct { int drums, pattern, bass, beats; } styles[ST_COUNT] = {
    [ST_ROCK] = { DR_ROCK, PAT_BLOCK, BASS_ROOT, 4 },
    [ST_DISCO] = { DR_DISCO, PAT_BEATS, BASS_OCTAVES, 4 },
    [ST_WALTZ] = { DR_WALTZ, PAT_PAH, BASS_ROOT, 3 },
    [ST_BOSSA] = { DR_BOSSA, PAT_ALBERTI, BASS_FIFTH, 4 },
    [ST_SHUFFLE] = { DR_SHUFFLE, PAT_BEATS, BASS_WALKING, 4 },
    [ST_BALLAD] = { DR_BALLAD, PAT_ARPEGGIO, BASS_ROOT, 4 },
};

int accomp_style_beats(int style) { return style >= 0 && style < ST_COUNT ? styles[style].beats : 4; }

void accomp_bar(struct score *s, int style, const struct chord *c, int next_root)
{
    if (style < 0 || style >= ST_COUNT)
        return;
    int ct[4], nt = accomp_notes(c, 48, 0, ct), len = styles[style].beats * SCORE_PPQ;
    int root = 36 + (c->bass >= 0 ? c->bass : c->root);
    int keep_art = s->art, keep_voice = s->voice, keep_vel = s->vel;
    s->art = 0, s->voice = 0, s->vel = SCORE_MP;
    pattern(s, 0, styles[style].pattern, ct, nt, 0, len, SCORE_PPQ, true);
    s->vel = SCORE_MF;
    bassline(s, 1, styles[style].bass, c, root, next_root, 0, len, SCORE_PPQ);
    int keep_part = s->part;
    s->part = 2;
    drum_bar(s, &drum_patterns[styles[style].drums], 0, len, len);
    s->part = keep_part, s->art = keep_art, s->voice = keep_voice, s->vel = keep_vel;
}

bool accomp_detect(const int *notes, int n, struct chord *c)
{
    static const struct { unsigned mask; int quality; } shapes[] = {
        { 0x091, CH_MAJOR }, { 0x089, CH_MINOR }, { 0x491, CH_7 }, { 0x891, CH_MAJ7 }, { 0x489, CH_MIN7 }, { 0x049, CH_DIM }, { 0x111, CH_AUG }, { 0x085, CH_SUS2 }, { 0x0A1, CH_SUS4 },
        { 0x411, CH_7 }, { 0x409, CH_MIN7 }, { 0x811, CH_MAJ7 },                   /* (the fifth left out) */
        { 0x011, CH_MAJOR }, { 0x009, CH_MINOR }, { 0x081, CH_MAJOR },   /* two notes: a major third, a minor third, a fifth */
    };
    if (n < 1 || n > 8)
        return false;
    unsigned pcs = 0;
    for (int i = 0; i < n; i++)
        pcs |= 1u << (notes[i] % 12);
    if (n == 1 || !(pcs & (pcs - 1))) {                                         /* one note (or one note's octaves) */
        c->root = notes[0] % 12, c->quality = CH_MAJOR, c->bass = -1;
        return true;
    }
    for (int i = 0; i < n; i++) {
        int root = notes[i] % 12;
        unsigned rel = ((pcs >> root) | (pcs << (12 - root))) & 0xFFF;
        for (size_t k = 0; k < sizeof(shapes) / sizeof(shapes[0]); k++)
            if (shapes[k].mask == rel) {
                c->root = root, c->quality = shapes[k].quality;
                c->bass = notes[0] % 12 != root ? notes[0] % 12 : -1;
                return true;
            }
    }
    return false;
}
