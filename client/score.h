/* score.h - the piece being written in the synth: notes in ticks on a grand staff, undo, and its ways to a song (to be played), from a song
 * (to be edited) and to a MIDI file. Pure but for score_save. */
#ifndef MELLAGUI_SCORE_H
#define MELLAGUI_SCORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "song.h"

#define SCORE_PPQ 48                    /* ticks of a quarter note */
#define SCORE_MAX 6000
#define SCORE_UNDO 40
#define SCORE_METERS 5

#define SCORE_STACCATO 1                /* art: a short note, with a dot over or under it */
#define SCORE_ACCENT 2                  /* stronger, with a > over it */
#define SCORE_TRIPLET 4                 /* a note of a triplet: its len is two thirds of what it looks like */
#define SCORE_PARTS 8                   /* the parts of a piece: each has a sound of its own and a colour */
#define SCORE_SAME 255                  /* a part's sound: the one chosen on the keyboard */
struct score_note { int32_t tick; int16_t len; uint8_t note, hand, flat, vel, art, voice, part; };     /* hand: HAND_RIGHT / HAND_LEFT; flat: written as one; vel: how hard, 1..127; voice: 0 (stems up) or 1 (stems down) when a hand has two */

#define SCORE_TEXT_MAX 512
#define SCORE_LYRIC 0                   /* a syllable under a note */
#define SCORE_CHORD 1                   /* a chord name over a bar */
struct score_text { int32_t tick; uint8_t kind; char s[23]; };

struct score_step { struct score_note *n; int count, meter; int32_t cursor; int key; struct score_text *t; int ntext; };

struct score {
    struct score_note *n;               /* by tick */
    int count, meter, bpm;              /* meter: an index of score_meters; bpm: quarters a minute */
    int key;                            /* the key signature: sharps (+) or flats (-), -7..7 */
    int vel;                            /* how hard the notes that are written now are struck */
    int art;                            /* SCORE_* the notes that are written now get */
    int voice;                          /* the voice (0 / 1) of the notes that are written now */
    int part;                           /* the part (0 .. SCORE_PARTS - 1) of the notes that are written now */
    uint8_t prog[SCORE_PARTS];          /* the General MIDI program of each part, or SCORE_SAME */
    struct score_text *t;               /* the words and chords, by tick; not moved by what is done to the notes */
    int ntext;
    int32_t cursor;
    struct score_step undo[SCORE_UNDO];
    int undos;
    struct score_step redo[SCORE_UNDO];
    int redos;
};

extern const struct score_meter { int num, den; } score_meters[SCORE_METERS];

struct score_clip { struct score_note *n; int count; int32_t span; };       /* what was copied, ticks from 0 */

/* the notes that start in [from, to) up or down by `semis`; their number, or -1 (nothing moved) when one would leave the keyboard */
int score_move(struct score *s, int32_t from, int32_t to, int semis);
#define SCORE_PP 33
#define SCORE_P 49
#define SCORE_MP 64
#define SCORE_MF 80
#define SCORE_F 96
#define SCORE_FF 112
int score_dynamic(int vel);                              /* 0..5: the nearest of pp p mp mf f ff */
extern const char *const score_dynamic_name[6];
int score_set_vel(struct score *s, int32_t from, int32_t to, int vel);                      /* the notes that start in [from, to); their number */
const char *score_key_name(int key, char *out, size_t size);                                /* "G major / E minor" */
/* The words of `text` (separated by spaces; "_" skips a note) go under the right hand's notes from tick `from` on, one to each place a note starts; the number set.
 * Chord names go one to a bar from the bar `from` is in. */
int score_lyrics(struct score *s, int32_t from, const char *text);
int score_chords(struct score *s, int32_t from, const char *text);
int score_clear_text(struct score *s, int32_t from, int32_t to);                           /* to <= from: all of it; the number removed */
int score_set_part(struct score *s, int32_t from, int32_t to, int part);                            /* the notes that start in [from, to); their number */
int score_set_voice(struct score *s, int32_t from, int32_t to, int voice);                           /* the notes that start in [from, to); their number */
int score_set_art(struct score *s, int32_t from, int32_t to, int mask, bool on);           /* the notes that start in [from, to); their number */
bool score_save_xml(const struct score *s, const char *title, const char *path);          /* MusicXML (partwise, one part of two staves) */
int score_copy(const struct score *s, int32_t from, int32_t to, struct score_clip *clip);   /* the notes that start in [from, to); their number */
void score_erase(struct score *s, int32_t from, int32_t to);                                /* the notes that start in [from, to) go */
void score_paste(struct score *s, int32_t at, const struct score_clip *clip);               /* in place of what starts in the same stretch */
bool score_init(struct score *s);
void score_free(struct score *s);
void score_clear(struct score *s);
void score_snapshot(struct score *s);                   /* before a change, so it can be undone */
bool score_undo(struct score *s);
bool score_redo(struct score *s);                        /* what was undone, until the next change */
bool score_add(struct score *s, int32_t tick, int len, int note, int hand, bool flat);   /* the same pitch at the same tick is replaced */
int score_find(const struct score *s, int32_t from, int32_t to, int note);              /* -1 none */
void score_remove(struct score *s, int i);
bool score_delete_back(struct score *s);                /* what starts last before the cursor goes, the cursor to there */
int score_bar(const struct score *s);                   /* ticks */
int32_t score_end(const struct score *s);
double score_ms(const struct score *s, int32_t tick);   /* at its tempo */
bool score_to_song(const struct score *s, const char *title, struct song *out);
bool score_from_song(struct score *s, const struct song *in);                            /* rounded to sixteenths */
bool score_save(const struct score *s, const char *path);                                /* a MIDI file, a track a hand */

#endif
