/* song.c - see song.h. */
#include "song.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct song_raw { int32_t start, dur; uint8_t note, vel, hand; };      /* (the built-in pieces' table: a program of 0 and no drums) */
#include "song_data.h"
#include "../src/lang.h"
#define COUNT(x) ((int)(sizeof(x) / sizeof((x)[0])))

/* The built-in songs: "C4:1" = the note and its length in beats, "R:1" a rest, "C3+E3:2" a chord. */
static const struct { const char *name; int bpm; const char *right, *left; const struct song_raw *data; int count; const struct song_beat *beats; int nbeats; } g_builtin[] = {
    { N_("Ode to Joy (Beethoven)"), 100,
      "E4:1 E4:1 F4:1 G4:1 G4:1 F4:1 E4:1 D4:1 C4:1 C4:1 D4:1 E4:1 E4:1.5 D4:.5 D4:2 "
      "E4:1 E4:1 F4:1 G4:1 G4:1 F4:1 E4:1 D4:1 C4:1 C4:1 D4:1 E4:1 D4:1.5 C4:.5 C4:2 "
      "D4:1 D4:1 E4:1 C4:1 D4:1 E4:.5 F4:.5 E4:1 C4:1 D4:1 E4:.5 F4:.5 E4:1 D4:1 C4:1 D4:1 G3:2 "
      "E4:1 E4:1 F4:1 G4:1 G4:1 F4:1 E4:1 D4:1 C4:1 C4:1 D4:1 E4:1 D4:1.5 C4:.5 C4:2",
      "C3:4 G3:4 C3:4 G3:4 C3:4 G3:4 C3:4 G3:2 C3:2 G3:4 G3:4 G3:4 C3:2 G2:2 C3:4 G3:4 C3:4 G3:2 C3:2", NULL, 0, NULL, 0 },
    { N_("Twinkle, Twinkle, Little Star"), 96,
      "C4:1 C4:1 G4:1 G4:1 A4:1 A4:1 G4:2 F4:1 F4:1 E4:1 E4:1 D4:1 D4:1 C4:2 "
      "G4:1 G4:1 F4:1 F4:1 E4:1 E4:1 D4:2 G4:1 G4:1 F4:1 F4:1 E4:1 E4:1 D4:2 "
      "C4:1 C4:1 G4:1 G4:1 A4:1 A4:1 G4:2 F4:1 F4:1 E4:1 E4:1 D4:1 D4:1 C4:2",
      "C3:2 C3:2 F3:2 C3:2 F3:2 C3:2 G3:2 C3:2 C3:2 F3:2 C3:2 G3:2 C3:2 F3:2 C3:2 G3:2 C3:2 C3:2 F3:2 C3:2 F3:2 C3:2 G3:2 C3:2", NULL, 0, NULL, 0 },
    { N_("Frere Jacques"), 100,
      "C4:1 D4:1 E4:1 C4:1 C4:1 D4:1 E4:1 C4:1 E4:1 F4:1 G4:2 E4:1 F4:1 G4:2 "
      "G4:.5 A4:.5 G4:.5 F4:.5 E4:1 C4:1 G4:.5 A4:.5 G4:.5 F4:.5 E4:1 C4:1 C4:1 G3:1 C4:2 C4:1 G3:1 C4:2 "
      "C4:1 D4:1 E4:1 C4:1 C4:1 D4:1 E4:1 C4:1 E4:1 F4:1 G4:2 E4:1 F4:1 G4:2 "
      "G4:.5 A4:.5 G4:.5 F4:.5 E4:1 C4:1 G4:.5 A4:.5 G4:.5 F4:.5 E4:1 C4:1 C4:1 G3:1 C4:2 C4:1 G3:1 C4:2",
      "C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4 C3:4", NULL, 0, NULL, 0 },
    { N_("Jingle Bells (Pierpont)"), 130,
      "G3:1 E4:1 D4:1 C4:1 G3:3 G3:.5 G3:.5 G3:1 E4:1 D4:1 C4:1 A3:4 A3:1 F4:1 E4:1 D4:1 B3:4 G4:1 G4:1 F4:1 D4:1 E4:4 "
      "G3:1 E4:1 D4:1 C4:1 G3:4 G3:1 E4:1 D4:1 C4:1 A3:3 A3:1 A3:1 F4:1 E4:1 D4:1 G4:1 G4:1 G4:1 G4:1 A4:1 G4:1 F4:1 D4:1 C4:2 G4:2 "
      "E4:1 E4:1 E4:2 E4:1 E4:1 E4:2 E4:1 G4:1 C4:1.5 D4:.5 E4:4 F4:1 F4:1 F4:1.5 F4:.5 F4:1 E4:1 E4:1 E4:.5 E4:.5 E4:1 D4:1 D4:1 E4:1 D4:2 G4:2 "
      "E4:1 E4:1 E4:2 E4:1 E4:1 E4:2 E4:1 G4:1 C4:1.5 D4:.5 E4:4 F4:1 F4:1 F4:1.5 F4:.5 F4:1 E4:1 E4:1 E4:.5 E4:.5 G4:1 G4:1 F4:1 D4:1 C4:4",
      "C3:4 C3:4 C3:4 F3:4 F3:4 G3:4 G3:4 C3:4 C3:4 C3:4 C3:4 F3:4 F3:4 C3:4 G3:4 C3:4 "
      "C3:4 C3:4 C3:4 C3:4 F3:4 C3:4 D3:4 G3:4 C3:4 C3:4 C3:4 C3:4 F3:4 C3:4 G3:4 C3:4", NULL, 0, NULL, 0 },
    { N_("Fur Elise (Beethoven)"), 0, NULL, NULL, g_elise, COUNT(g_elise), g_elise_beats, COUNT(g_elise_beats) },
    { N_("Minuet in G (Petzold, Anna Magdalena)"), 0, NULL, NULL, g_minuet, COUNT(g_minuet), g_minuet_beats, COUNT(g_minuet_beats) },
    { N_("Greensleeves"), 0, NULL, NULL, g_greensleeves, COUNT(g_greensleeves), g_greensleeves_beats, COUNT(g_greensleeves_beats) },
    { N_("Old French Song (Tchaikovsky)"), 0, NULL, NULL, g_french, COUNT(g_french), g_french_beats, COUNT(g_french_beats) },
    { N_("Gymnopedie No. 1 (Satie)"), 0, NULL, NULL, g_gymnopedie, COUNT(g_gymnopedie), g_gymnopedie_beats, COUNT(g_gymnopedie_beats) },
    { N_("Prelude in C (Bach)"), 0, NULL, NULL, g_prelude, COUNT(g_prelude), g_prelude_beats, COUNT(g_prelude_beats) },
    { N_("Traumerei (Schumann)"), 0, NULL, NULL, g_traumerei, COUNT(g_traumerei), g_traumerei_beats, COUNT(g_traumerei_beats) },
    { N_("Rondo alla Turca (Mozart)"), 0, NULL, NULL, g_turca, COUNT(g_turca), g_turca_beats, COUNT(g_turca_beats) },
    { N_("The Entertainer (Joplin)"), 0, NULL, NULL, g_entertainer, COUNT(g_entertainer), g_entertainer_beats, COUNT(g_entertainer_beats) },
    /* pop-style practice pieces written for this program (common chord progressions, tunes of their own) */
    { N_("Summer Road (practice pop)"), 96,
      "E4:1 G4:1 G4:1.5 E4:.5 D4:1 G4:1 G4:2 C4:1 E4:1 A4:1.5 G4:.5 F4:2 R:2 "
      "E4:1 G4:1 C5:1.5 B4:.5 A4:1 G4:1 D4:2 C4:1 E4:1 A4:1 C5:1 A4:1 G4:1 F4:2 "
      "A4:.5 A4:.5 A4:1 G4:1 F4:1 G4:1.5 D4:.5 D4:2 E4:.5 E4:.5 E4:1 G4:1 C5:1 C5:1.5 A4:.5 A4:2 "
      "A4:.5 A4:.5 A4:1 C5:1 A4:1 B4:1 G4:1 D4:1 G4:1 E4:2 D4:1 C4:1 C4:4",
      "C3+E3+G3:4 D3+G3+B3:4 C3+E3+A3:4 C3+F3+A3:4 C3+E3+G3:4 D3+G3+B3:4 C3+E3+A3:4 C3+F3+A3:4 C3+F3+A3:4 D3+G3+B3:4 C3+E3+G3:4 C3+E3+A3:4 C3+F3+A3:4 D3+G3+B3:4 C3+E3+G3:4 C3+E3+G3:4", NULL, 0, NULL, 0 },
    { N_("Night Lights (practice pop)"), 84,
      "A4:1.5 B4:.5 C5:1 A4:1 A4:1.5 G4:.5 F4:2 E4:1 G4:1 C5:1 B4:1 B4:3 R:1 "
      "A4:1.5 B4:.5 C5:1 E5:1 C5:1.5 A4:.5 A4:2 G4:1 E4:1 G4:1 C5:1 D5:2 B4:2 "
      "R:.5 E4:.5 A4:.5 B4:.5 C5:1 B4:1 A4:.5 A4:.5 G4:.5 F4:.5 F4:2 R:.5 E4:.5 G4:.5 A4:.5 G4:1 E4:1 D4:1 G4:1 B4:2 "
      "C5:1 B4:1 A4:1 E4:1 F4:1 G4:1 A4:2 G4:1 E4:1 C4:1 E4:1 D4:1 B4:1 A4:2",
      "C3+E3+A3:2 C3+E3+A3:2 C3+F3+A3:2 C3+F3+A3:2 C3+E3+G3:2 C3+E3+G3:2 D3+G3+B3:2 D3+G3+B3:2 C3+E3+A3:2 C3+E3+A3:2 C3+F3+A3:2 C3+F3+A3:2 C3+E3+G3:2 C3+E3+G3:2 D3+G3+B3:2 D3+G3+B3:2 C3+E3+A3:2 C3+E3+A3:2 C3+F3+A3:2 C3+F3+A3:2 C3+E3+G3:2 C3+E3+G3:2 D3+G3+B3:2 D3+G3+B3:2 C3+E3+A3:2 C3+E3+A3:2 C3+F3+A3:2 C3+F3+A3:2 C3+E3+G3:2 C3+E3+G3:2 D3+G3+B3:2 D3+G3+B3:2", NULL, 0, NULL, 0 },
    { N_("Old Radio (practice pop)"), 112,
      "G4:.5 G4:.5 E4:1 G4:1 C5:1 A4:1.5 G4:.5 E4:2 F4:.5 F4:.5 A4:1 C5:1 A4:1 B4:1 A4:1 G4:2 "
      "G4:.5 G4:.5 E4:1 G4:1 C5:1 E5:1.5 D5:.5 C5:2 A4:1 C5:1 A4:1 F4:1 G4:3 R:1 "
      "E4:1.5 F4:.5 G4:1 E4:1 A4:1.5 B4:.5 C5:2 F4:1.5 G4:.5 A4:1 F4:1 G4:1.5 A4:.5 B4:2 "
      "C5:1 B4:.5 A4:.5 G4:1 E4:1 A4:1 G4:.5 F4:.5 E4:1 C4:1 F4:1 A4:1 G4:1 B4:1 C5:4",
      "C3:1 C3+E3+G3:1 C3:1 C3+E3+G3:1 A3:1 C3+E3+A3:1 A3:1 C3+E3+A3:1 F3:1 C3+F3+A3:1 F3:1 C3+F3+A3:1 G3:1 D3+G3+B3:1 G3:1 D3+G3+B3:1 C3:1 C3+E3+G3:1 C3:1 C3+E3+G3:1 A3:1 C3+E3+A3:1 A3:1 C3+E3+A3:1 F3:1 C3+F3+A3:1 F3:1 C3+F3+A3:1 G3:1 D3+G3+B3:1 G3:1 D3+G3+B3:1 C3:1 C3+E3+G3:1 C3:1 C3+E3+G3:1 A3:1 C3+E3+A3:1 A3:1 C3+E3+A3:1 F3:1 C3+F3+A3:1 F3:1 C3+F3+A3:1 G3:1 D3+G3+B3:1 G3:1 D3+G3+B3:1 C3:1 C3+E3+G3:1 C3:1 C3+E3+G3:1 A3:1 C3+E3+A3:1 A3:1 C3+E3+A3:1 F3:1 C3+F3+A3:1 F3:1 C3+F3+A3:1 G3:1 D3+G3+B3:1 G3:1 D3+G3+B3:1", NULL, 0, NULL, 0 },
    { N_("Snow Day (practice pop)"), 118,
      "R:1 E4:.5 G4:.5 C5:1 G4:1 R:1 E4:.5 A4:.5 C5:1.5 A4:.5 R:1 F4:.5 A4:.5 D5:1 A4:1 B4:1.5 A4:1.5 G4:1 "
      "E5:1 D5:.5 C5:.5 R:.5 G4:1.5 C5:1 B4:.5 A4:.5 R:.5 E4:1.5 D4:.5 F4:.5 A4:.5 D5:.5 C5:1 A4:1 B4:2 R:2 "
      "G4:1.5 G4:1.5 E4:1 A4:1.5 A4:1.5 E4:1 F4:1.5 F4:1.5 A4:1 G4:1.5 B4:1.5 D5:1 "
      "E5:1.5 D5:1.5 C5:1 C5:1.5 B4:1.5 A4:1 A4:.5 A4:.5 D5:1 C5:1 A4:1 B4:1 D5:1 C5:2",
      "C3+E3+G3:1.5 C3+E3+G3:1.5 C3+E3+G3:1 C3+E3+A3:1.5 C3+E3+A3:1.5 C3+E3+A3:1 D3+F3+A3:1.5 D3+F3+A3:1.5 D3+F3+A3:1 D3+G3+B3:1.5 D3+G3+B3:1.5 D3+G3+B3:1 C3+E3+G3:1.5 C3+E3+G3:1.5 C3+E3+G3:1 C3+E3+A3:1.5 C3+E3+A3:1.5 C3+E3+A3:1 D3+F3+A3:1.5 D3+F3+A3:1.5 D3+F3+A3:1 D3+G3+B3:1.5 D3+G3+B3:1.5 D3+G3+B3:1 C3+E3+G3:1.5 C3+E3+G3:1.5 C3+E3+G3:1 C3+E3+A3:1.5 C3+E3+A3:1.5 C3+E3+A3:1 D3+F3+A3:1.5 D3+F3+A3:1.5 D3+F3+A3:1 D3+G3+B3:1.5 D3+G3+B3:1.5 D3+G3+B3:1 C3+E3+G3:1.5 C3+E3+G3:1.5 C3+E3+G3:1 C3+E3+A3:1.5 C3+E3+A3:1.5 C3+E3+A3:1 D3+F3+A3:1.5 D3+F3+A3:1.5 D3+F3+A3:1 D3+G3+B3:1.5 D3+G3+B3:1.5 D3+G3+B3:1", NULL, 0, NULL, 0 },
};
#define N_BUILTIN ((int)(sizeof(g_builtin) / sizeof(g_builtin[0])))

int song_builtins(void) { return N_BUILTIN; }
const char *song_builtin_name(int i) { return i >= 0 && i < N_BUILTIN ? g_builtin[i].name : ""; }

const char *song_note_name(int note)
{
    static const char *const names[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    static __thread char s[16];
    snprintf(s, sizeof(s), "%s%d", names[(note % 12 + 12) % 12], note / 12 - 1);
    return s;
}

static bool add(struct song *s, int32_t start, int32_t dur, int note, int vel, int hand, int prog, int col)
{
    if (s->n >= SONG_MAX_NOTES)
        return false;
    if (!(s->n & (s->n + 1)) || !s->notes) {        /* at 0, 1, 3, 7 ... the room doubles */
        struct song_note *m = realloc(s->notes, (size_t)(2 * s->n + 2) * sizeof(*m));
        if (!m)
            return false;
        s->notes = m;
    }
    s->notes[s->n++] = (struct song_note){ start, dur, (uint8_t)note, (uint8_t)vel, (uint8_t)hand, (uint16_t)prog, (uint8_t)col, 0, 0, 0, 0 };
    if (start + dur > s->length)
        s->length = start + dur;
    return true;
}

#define SONG_MAX_BEATS 20000

static bool add_beat(struct song *s, int32_t ms, bool first, int per, int den)
{
    if (s->nbeats >= SONG_MAX_BEATS)
        return false;
    if (!s->beats && !(s->beats = malloc(SONG_MAX_BEATS * sizeof(*s->beats))))
        return false;
    s->beats[s->nbeats++] = (struct song_beat){ ms, first, (uint8_t)per, (uint8_t)den };
    return true;
}

static int by_start(const void *x, const void *y)
{
    const struct song_note *a = x, *b = y;
    return a->start != b->start ? (a->start < b->start ? -1 : 1) : (int)a->note - (int)b->note;
}

static bool track(struct song *s, const char *t, int bpm, int hand)
{
    static const int semis[7] = { 9, 11, 0, 2, 4, 5, 7 };       /* A .. G */
    double beat = 0;
    while (*t) {
        int notes[6], n = 0;
        while (*t == ' ')
            t++;
        if (!*t)
            break;
        for (;;) {
            if (*t == 'R') {
                t++;
            } else {
                if (*t < 'A' || *t > 'G' || n >= 6)
                    return false;
                int v = semis[*t++ - 'A'];
                if (*t == '#') {
                    v++;
                    t++;
                }
                if (*t < '0' || *t > '8')
                    return false;
                notes[n++] = (*t++ - '0' + 1) * 12 + v;
            }
            if (*t != '+')
                break;
            t++;
        }
        if (*t++ != ':')
            return false;
        char *end;
        double len = strtod(t, &end);
        if (end == t || len <= 0)
            return false;
        t = end;
        for (int i = 0; i < n; i++)
            if (!add(s, (int32_t)(beat * 60000 / bpm), (int32_t)(len * 60000 / bpm * 0.92), notes[i], hand ? 70 : 95, hand, 0, 0))
                return false;
        beat += len;
    }
    return true;
}

bool song_builtin(int i, struct song *s)
{
    memset(s, 0, sizeof(*s));
    if (i < 0 || i >= N_BUILTIN)
        return false;
    snprintf(s->title, sizeof(s->title), "%s", g_builtin[i].name);
    if (!g_builtin[i].right) {
        const struct song_raw *d = g_builtin[i].data;
        for (int k = 0; k < g_builtin[i].count; k++)
            if (!add(s, d[k].start, d[k].dur, d[k].note, d[k].vel, d[k].hand, 0, 0)) {
                song_free(s);
                return false;
            }
        for (int k = 0; k < g_builtin[i].nbeats; k++)
            add_beat(s, g_builtin[i].beats[k].ms, g_builtin[i].beats[k].first, g_builtin[i].beats[k].per, 0);
        s->unit = g_builtin[i].data == g_elise || g_builtin[i].data == g_greensleeves ? 8 : 4;     /* 3/8 and 6/8 */
        return true;
    }
    if (!track(s, g_builtin[i].right, g_builtin[i].bpm, HAND_RIGHT) || !track(s, g_builtin[i].left, g_builtin[i].bpm, HAND_LEFT)) {
        song_free(s);
        return false;
    }
    qsort(s->notes, (size_t)s->n, sizeof(s->notes[0]), by_start);
    for (int b = 0; b * 60000.0 / g_builtin[i].bpm < s->length + 4000; b++)
        if (!add_beat(s, (int32_t)(b * 60000.0 / g_builtin[i].bpm), b % 4 == 0, 4, 0))
            break;
    return true;
}

void song_free(struct song *s)
{
    free(s->notes);
    free(s->beats);
    free(s->texts);
    memset(s, 0, sizeof(*s));
}

/* ---- Standard MIDI Files ---- */

/* the prog of a note of channel `ch`: the drum channel has the program\'s own kit, or (when it has had a program change) the font\'s kit of that program, bank 127 asking for the own one;
 * another channel its program, or a variation of the font when it has a bank (not 0 and not 128, the drum bank) */
static uint16_t channel_prog(int ch, bool drum_prog, int msb, int lsb, int program)
{
    if (ch == 9)
        return drum_prog && !(msb == 127 && !lsb) ? (uint16_t)(128 + program) : SONG_DRUMS;
    int bank = msb + 128 * lsb;
    return bank > 0 && bank <= 509 && bank != 128 ? (uint16_t)((bank + 1) * 128 + program) : (uint16_t)program;
}

struct raw { uint32_t on, off; uint16_t prog; uint8_t note, vel, track, ch, vol; int8_t pan; };     /* ticks */
struct tempo { uint32_t tick, us; };
struct meter { uint32_t tick; int num, den; };     /* a time signature */

static uint32_t be(const uint8_t *p, int n)
{
    uint32_t v = 0;
    while (n--)
        v = v << 8 | *p++;
    return v;
}

static bool varlen(const uint8_t *p, size_t len, size_t *at, uint32_t *v)
{
    *v = 0;
    for (int i = 0; i < 4 && *at < len; i++) {
        uint8_t c = p[(*at)++];
        *v = *v << 7 | (c & 0x7f);
        if (!(c & 0x80))
            return true;
    }
    return false;
}

static int by_tick(const void *x, const void *y)
{
    const struct tempo *a = x, *b = y;
    return a->tick < b->tick ? -1 : a->tick > b->tick;
}

static int by_meter(const void *x, const void *y)
{
    const struct meter *a = x, *b = y;
    return a->tick < b->tick ? -1 : a->tick > b->tick;
}

static double ms_at(const struct tempo *t, int nt, uint32_t tick, int division)
{
    double ms = 0;
    uint32_t from = 0, us = 500000;
    for (int i = 0; i < nt && t[i].tick < tick; i++) {
        ms += (double)(t[i].tick - from) * us / division / 1000.0;
        from = t[i].tick;
        us = t[i].us;
    }
    return ms + (double)(tick - from) * us / division / 1000.0;
}

bool song_midi_parse(const uint8_t *p, size_t len, struct song *s, char *err, size_t en)
{
    memset(s, 0, sizeof(*s));
    if (len < 14 || memcmp(p, "MThd", 4) || be(p + 4, 4) < 6) {
        snprintf(err, en, tr("Not a MIDI file"));
        return false;
    }
    int division = (int)be(p + 12, 2);
    if (division <= 0 || (division & 0x8000)) {
        snprintf(err, en, tr("This MIDI file's timing is not supported"));
        return false;
    }
    struct raw *raw = malloc(SONG_MAX_NOTES * sizeof(*raw));
    static const int max_tempo = 4096;
    struct tempo *tempo = malloc((size_t)max_tempo * sizeof(*tempo));
    int nraw = 0, nt = 0, track_no = 0, nm = 0;
    struct meter meter[64];
    struct { uint32_t tick; uint8_t kind, flags, space_before, space_after; char s[22]; } txt[512];
    int ntx = 0;
    bool kar_header = false;            /* a karaoke file ("@KMIDI KARAOKE FILE" in a text event), or a track called Words: its text events are the words */
    uint8_t words_track[128] = { 0 };
    uint32_t last_tick = 0;
    uint8_t named[128] = { 0 };     /* 1 + the hand a track's name says */
    uint8_t program[16] = { 0 };    /* the program each channel has now */
    bool drum_prog = false;         /* the drum channel has had a program change: it names a kit of the font */
    uint8_t chmsb[16] = { 0 }, chlsb[16] = { 0 };   /* the bank of each channel: controller 0 and 32 (the bank is msb + 128 * lsb: 1 .. 509 but 128 a variation of the font; msb 127 on the drum channel: the program's own kit) */
    uint8_t chvol[16] = { 0 };      /* its volume (controller 7, 0: none yet) and place (controller 10, +1: 0 none yet, else 1 + the value) */
    uint8_t chpan[16] = { 0 };
    size_t at = 8 + (size_t)be(p + 4, 4);
    while (raw && tempo && at + 8 <= len && track_no < 128) {
        uint32_t size = be(p + at + 4, 4);
        bool is_track = !memcmp(p + at, "MTrk", 4);
        at += 8;
        size_t end = size > len - at ? len : at + size;
        if (!is_track) {
            at = end;
            continue;
        }
        static int open[16][128];           /* the raw note still sounding, +1 */
        memset(open, 0, sizeof(open));
        uint32_t tick = 0, delta, n;
        uint8_t status = 0;
        while (at < end && varlen(p, end, &at, &delta) && at < end) {
            tick += delta > 0x1000000u ? 0x1000000u : delta;
            uint8_t c = p[at];
            if (c & 0x80)
                at++;
            else
                c = status;
            if (c == 0xff) {                /* meta */
                if (at >= end)
                    break;
                uint8_t type = p[at++];
                if (!varlen(p, end, &at, &n) || n > end - at)
                    break;
                if (type == 0x03 && n == 5 && !memcmp(p + at, "Words", 5))
                    words_track[track_no] = 1;
                if (type == 0x01 && n >= 19 && !memcmp(p + at, "@KMIDI KARAOKE FILE", 19))
                    kar_header = true;
                if (type == 0x03 && n == 10 && !memcmp(p + at, "Right hand", 10))
                    named[track_no] = 1 + HAND_RIGHT;
                if (type == 0x03 && n == 9 && !memcmp(p + at, "Left hand", 9))
                    named[track_no] = 1 + HAND_LEFT;
                if (type == 0x03 && n == 5 && !memcmp(p + at, "Pedal", 5))
                    named[track_no] = 1 + HAND_PEDAL;
                if (type == 0x51 && n == 3 && nt < max_tempo && be(p + at, 3))
                    tempo[nt++] = (struct tempo){ tick, be(p + at, 3) };
                if (type == 0x59 && n >= 1)
                    s->key = (int8_t)p[at] < -7 ? -7 : (int8_t)p[at] > 7 ? 7 : (int8_t)p[at];
                bool chord = type == 0x01 && n > 6 && !memcmp(p + at, "chord:", 6);
                bool word = type == 0x05 || (type == 0x01 && !chord && n && p[at] != '@' && (words_track[track_no] || kar_header));    /* (a karaoke file's text events) */
                if ((chord || word) && n && ntx < 512) {
                    size_t skip = chord ? 6 : 0, take = n - skip;
                    const uint8_t *q = p + at + skip;
                    txt[ntx].flags = 0;
                    txt[ntx].space_before = txt[ntx].space_after = 0;
                    if (word && take && (*q == '/' || *q == '\\')) {          /* a new line or a new paragraph */
                        txt[ntx].flags |= SONG_TEXT_BREAK;
                        q++, take--;
                    }
                    if (word && take && *q == ' ')
                        txt[ntx].space_before = 1, q++, take--;
                    while (word && take && (q[take - 1] == ' ' || q[take - 1] == '\r' || q[take - 1] == '\n')) {
                        txt[ntx].space_after = q[take - 1] == ' ';
                        take--;
                    }
                    if (word && type == 0x05 && take > 1 && q[take - 1] == '-') {     /* our own way: a dash at the end goes on in the next */
                        txt[ntx].flags |= SONG_TEXT_JOIN;
                        take--;
                    } else if (word && type == 0x05) {
                        txt[ntx].space_after = 1;
                    }
                    if (take > 21) {
                        take = 21;
                        while (take && (q[take] & 0xc0) == 0x80)
                            take--;             /* not in the middle of a UTF-8 character */
                    }
                    txt[ntx].tick = tick;
                    txt[ntx].kind = chord;
                    txt[ntx].flags |= type == 0x01 && word ? 4 : 0;               /* (4: a karaoke syllable: its spaces decide the joins) */
                    memset(txt[ntx].s, 0, sizeof(txt[ntx].s));
                    memcpy(txt[ntx].s, q, take);
                    if (txt[ntx].s[0])
                        ntx++;
                }
                if (type == 0x58 && n >= 2 && nm < 64 && p[at] >= 1 && p[at] <= 32 && p[at + 1] <= 5)
                    meter[nm++] = (struct meter){ tick, p[at], 1 << p[at + 1] };
                at += n;
                continue;
            }
            if (c == 0xf0 || c == 0xf7) {
                if (!varlen(p, end, &at, &n) || n > end - at)
                    break;
                at += n;
                continue;
            }
            if (c < 0x80 || c >= 0xf0)
                break;
            status = c;
            int kind = c & 0xf0, ch = c & 0x0f, need = kind == 0xc0 || kind == 0xd0 ? 1 : 2;
            if ((size_t)need > end - at)
                break;
            int a = p[at] & 0x7f, b = need == 2 ? p[at + 1] & 0x7f : 0;
            at += (size_t)need;
            if (kind == 0xc0) {
                program[ch] = (uint8_t)a;
                drum_prog = drum_prog || ch == 9;
                continue;
            }
            if (kind == 0xb0) {
                if (a == 0)
                    chmsb[ch] = (uint8_t)b;
                else if (a == 32)
                    chlsb[ch] = b <= 3 ? (uint8_t)b : 0;                /* (more is not a bank of ours) */
                else if (a == 7)
                    chvol[ch] = (uint8_t)(b ? b : 1);
                else if (a == 10)
                    chpan[ch] = (uint8_t)(1 + b);
                continue;
            }
            if (kind != 0x80 && kind != 0x90)
                continue;
            if (open[ch][a]) {              /* an off, or the same key struck again */
                raw[open[ch][a] - 1].off = tick;
                open[ch][a] = 0;
            }
            if (kind == 0x90 && b && nraw < SONG_MAX_NOTES) {
                raw[nraw] = (struct raw){ tick, tick + (uint32_t)division, channel_prog(ch, drum_prog, chmsb[ch], chlsb[ch], program[ch]), (uint8_t)a, (uint8_t)b, (uint8_t)track_no, (uint8_t)ch, chvol[ch], 0 };
                if (chpan[ch]) {                    /* a place between the speakers, in steps of five (what a program writes is not exact) */
                    int pan = ((chpan[ch] - 1 - 64) * 100 + (chpan[ch] - 1 >= 64 ? 31 : -31)) / 63;
                    pan = (pan + (pan >= 0 ? 2 : -2)) / 5 * 5;
                    raw[nraw].pan = (int8_t)(pan < -100 ? -100 : pan > 100 ? 100 : pan);
                }
                open[ch][a] = ++nraw;
            }
        }
        at = end;
        track_no++;
    }
    if (!raw || !tempo || !nraw) {
        snprintf(err, en, tr("No notes in this file"));
        free(raw);
        free(tempo);
        return false;
    }
    qsort(tempo, (size_t)nt, sizeof(*tempo), by_tick);

    long sum[128] = { 0 }, count[128] = { 0 };
    static __thread bool seen[65536];
    memset(seen, 0, sizeof(seen));
    int sounds = 0;
    for (int i = 0; i < nraw; i++) {
        int pk = SONG_IS_DRUM(raw[i].prog) ? SONG_DRUMS : raw[i].prog;         /* (every kit is one sound here) */
        if (!seen[pk]) {
            seen[pk] = true;
            sounds++;
        }
        if (SONG_IS_DRUM(raw[i].prog))              /* (the hands are the tunes' tracks) */
            continue;
        sum[raw[i].track] += raw[i].note;
        count[raw[i].track]++;
    }
    s->multi = sounds > 1;
    for (int i = 0; i < nraw; i++)
        s->multi = s->multi || (raw[i].pan && !SONG_IS_DRUM(raw[i].prog));            /* a place between the speakers is heard in the band's way */
    static __thread uint8_t rank[65536];   /* the sounds by their first note: the colours */
    int ranks = 0;
    memset(rank, 0, sizeof(rank));
    for (int i = 0; i < nraw; i++)
        if (!SONG_IS_DRUM(raw[i].prog) && !rank[raw[i].prog])
            rank[raw[i].prog] = (uint8_t)(1 + ranks++);
    int with[2] = { -1, -1 }, nwith = 0;
    for (int t = 0; t < 128; t++)
        if (count[t]) {
            if (nwith < 2)
                with[nwith] = t;
            nwith++;
        }
    int left_track = -1;
    if (nwith == 2)
        left_track = sum[with[0]] * count[with[1]] < sum[with[1]] * count[with[0]] ? with[0] : with[1];
    uint32_t first = raw[0].on;
    for (int i = 1; i < nraw; i++)
        if (raw[i].on < first)
            first = raw[i].on;
    double lead = ms_at(tempo, nt, first, division);       /* silence before the first note is left out */
    for (int i = 0; i < nraw; i++) {
        double on = ms_at(tempo, nt, raw[i].on, division) - lead, off = ms_at(tempo, nt, raw[i].off, division) - lead;
        if (on > 3600000)
            continue;
        double dur = off - on < 40 ? 40 : off - on > 60000 ? 60000 : off - on;
        int hand = named[raw[i].track] ? named[raw[i].track] - 1 : nwith == 2 ? raw[i].track == left_track : raw[i].note < 60;
        bool pedal = hand == HAND_PEDAL;
        if (add(s, (int32_t)on, (int32_t)dur, raw[i].note, raw[i].vel, pedal ? HAND_LEFT : hand, raw[i].prog, !SONG_IS_DRUM(raw[i].prog) && rank[raw[i].prog] ? (rank[raw[i].prog] - 1) % 8 : 0)) {
            struct song_note *n = &s->notes[s->n - 1];
            n->pan = SONG_IS_DRUM(raw[i].prog) ? 0 : raw[i].pan;
            n->ch = raw[i].ch;
            n->vol = raw[i].vol ? (uint8_t)((raw[i].vol * 100 + 63) / 127) : 0;
            n->pedal = pedal;
        }
        if (raw[i].off > last_tick)
            last_tick = raw[i].off;
    }
    if (ntx && (s->texts = calloc((size_t)ntx, sizeof(*s->texts)))) {
        for (int i = 0; i < ntx; i++) {
            double ms = ms_at(tempo, nt, txt[i].tick, division) - lead;
            if (ms < 0 || ms > 3600000)
                continue;
            s->texts[s->ntexts].ms = (int32_t)ms;
            s->texts[s->ntexts].kind = txt[i].kind;
            s->texts[s->ntexts].flags = txt[i].flags & 3;
            if ((txt[i].flags & 4) && !txt[i].kind) {   /* a karaoke syllable goes on in the next unless a space is between them */
                bool next_space = i + 1 < ntx && txt[i + 1].space_before;
                if (!txt[i].space_after && !next_space && i + 1 < ntx && !(txt[i + 1].flags & SONG_TEXT_BREAK))
                    s->texts[s->ntexts].flags |= SONG_TEXT_JOIN;
            }
            memcpy(s->texts[s->ntexts].s, txt[i].s, sizeof(txt[i].s));
            s->ntexts++;
        }
    }
    s->unit = 4;
    /* the beats: of the signature's lower number (4/4 counts quarters, 3/8 eighths), bars from the start and from every new signature */
    qsort(meter, (size_t)nm, sizeof(meter[0]), by_meter);
    int num = 4, den = 4, next = 0, in_bar = 0;
    for (uint32_t tick = 0; tick <= last_tick;) {
        while (next < nm && meter[next].tick <= tick) {
            num = meter[next].num;
            den = meter[next].den;
            next++;
            in_bar = 0;
        }
        if (!add_beat(s, (int32_t)(ms_at(tempo, nt, tick, division) - lead), in_bar == 0, num, den))
            break;
        in_bar = (in_bar + 1) % num;
        if (!tick)
            s->unit = den;
        uint32_t step = (uint32_t)division * 4 / (uint32_t)den;
        tick += step ? step : 1;
    }
    free(raw);
    free(tempo);
    if (!s->n) {
        snprintf(err, en, tr("No notes in this file"));
        return false;
    }
    qsort(s->notes, (size_t)s->n, sizeof(s->notes[0]), by_start);
    return true;
}

bool song_midi_load(const char *path, struct song *s, char *err, size_t en)
{
    memset(s, 0, sizeof(*s));
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(err, en, tr("Cannot open: %s"), strerror(errno));
        return false;
    }
    enum { MAX = 4 << 20 };
    uint8_t *buf = malloc(MAX);
    size_t n = buf ? fread(buf, 1, MAX, f) : 0;
    bool bad = !buf || ferror(f);
    fclose(f);
    bool ok = !bad && song_midi_parse(buf, n, s, err, en);
    if (bad)
        snprintf(err, en, tr("Cannot read the file"));
    free(buf);
    if (ok) {
        const char *base = strrchr(path, '/');
        snprintf(s->title, sizeof(s->title), "%s", base ? base + 1 : path);
        char *dot = strrchr(s->title, '.');
        if (dot && dot != s->title)
            *dot = 0;
    }
    return ok;
}
