/*
 * accomp.h - chords and a backing, made from names: the notes of a chord (a name like C, Am, F#m7, Bbmaj7, Dsus4, G/B), and a left hand pattern with a bass line for the chord
 * names a piece has over its bars. Pure: it writes into a struct score only through score_add (the part, the hand and the loudness are the score's now).
 */
#ifndef MELLAGUI_ACCOMP_H
#define MELLAGUI_ACCOMP_H

#include <stdbool.h>

#include "score.h"

enum { CH_MAJOR, CH_MINOR, CH_7, CH_MAJ7, CH_MIN7, CH_DIM, CH_AUG, CH_SUS2, CH_SUS4, CH_QUALITIES };
enum { PAT_BLOCK, PAT_BEATS, PAT_ALBERTI, PAT_ARPEGGIO, PAT_OOMPAH, PAT_PAH, PAT_COUNT };
enum { BASS_OFF, BASS_ROOT, BASS_FIFTH, BASS_OCTAVES, BASS_WALKING, BASS_COUNT };

struct chord { int root, quality, bass; };               /* root, bass: 0 (C) .. 11 (B); bass -1: the root */

extern const char *const accomp_quality_names[CH_QUALITIES];      /* "MAJOR", "MINOR", "7", ... as a button says them */
extern const char *const accomp_pattern_names[PAT_COUNT];
extern const char *const accomp_bass_names[BASS_COUNT];

/* a chord name: a letter, # or b, then major (nothing), m / min / -, 7, maj7 / M7, m7 / min7, dim, aug / +, sus2, sus4 / sus; then /X for another bass note */
bool accomp_parse(const char *name, struct chord *c);
const char *accomp_root_name(int root);                           /* "C", "C#", "D" ... */

/* the notes of the chord with its root in the octave of `base` (the root is `base + root`), turned `inversion` times (the lowest note goes an octave up); up to 4 */
int accomp_notes(const struct chord *c, int base, int inversion, int *out);

/* the backing of the chord names (SCORE_CHORD texts) that start in [from, to) (to <= 0: to the end of the piece): in `chords_part` a pattern of the chords (left hand), in `bass_part`
 * a bass line (PAT_* and BASS_*; BASS_OFF: none). The chord of a name goes on to the next name. Returns how many chords it used (0: no chord names). */
int accomp_fill(struct score *s, int32_t from, int32_t to, int pattern, int bass, int chords_part, int bass_part);

enum { DR_ROCK, DR_DISCO, DR_WALTZ, DR_BOSSA, DR_SHUFFLE, DR_BALLAD, DR_COUNT };
extern const char *const accomp_drum_names[DR_COUNT];

/* a drum pattern (General MIDI drum notes) in `part`, bar after bar from `from` to `to` (to <= 0: the end of the piece); the bar's length chooses how much of the pattern is used
 * (a waltz is made for three beats). Returns the number of bars. */
int accomp_drums(struct score *s, int32_t from, int32_t to, int style, int part);

/* The backing that plays by itself while the keys are played (outside the writer): the chord the left hand holds, and a style. */
enum { ST_ROCK, ST_DISCO, ST_WALTZ, ST_BOSSA, ST_SHUFFLE, ST_BALLAD, ST_COUNT };
extern const char *const accomp_style_names[ST_COUNT];
int accomp_style_beats(int style);                                  /* beats to a bar: 4, a waltz 3 */

/* The chord that the held notes (ascending, up to 8) mean: one note a major chord; two a minor third, a major third or a fifth above the lowest a minor, major or power chord (major); three or four a triad, a seventh chord, dim, aug, sus; a chord turned over keeps its root; the lowest note under another root is the slash bass.
 * False: not a chord of ours (the caller keeps the one it had). */
bool accomp_detect(const int *notes, int n, struct chord *c);

/* one bar of a style over the chord in `s` (an empty score): chords in part 0, the bass in part 1, the drums in part 2, ticks 0 .. bar - 1. */
void accomp_bar(struct score *s, int style, const struct chord *c, int next_root);

#endif
