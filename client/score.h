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
#define SCORE_FERMATA 8                 /* a hold sign over the note: it sounds longer */
#define SCORE_TRILL 16                  /* "tr" over the note: it alternates with the note above */
#define SCORE_MORDENT 32                /* the note, the one below and the note again, quickly */
#define SCORE_TURN 128                  /* the note above, the note, the one below and the note again (a gruppetto) */
#define SCORE_IMORDENT 256              /* an inverted mordent: the note, the one above and the note again, quickly */
#define SCORE_ITURN 512                 /* an inverted turn: the note below, the note, the one above and the note again */
#define SCORE_TREM 1024                 /* a tremolo: the note struck again and again, as quick as a thirty-second */
#define SCORE_ARPEGGIO 2048             /* the notes of a chord (same start, part and hand) with it flagged are struck one after the other, the lowest first */
#define SCORE_GLISS 4096                /* a glissando: from this note a quick run (a semitone at a time) to the next note of the part, hand and voice */
#define SCORE_GRACE 64                  /* a small note before the beat: it takes no time of its own (it is written at the tick of the note it leans on) */
#define SCORE_PARTS 8                   /* the parts of a piece: each has a sound of its own and a colour */
#define SCORE_DRUMS 0xFFFE              /* a part's sound: the program's own drum kit (the notes are the drums of General MIDI, drawn with crosses, written on channel 10) */
/* The ids of the sounds of a font: 0..127 the programs of bank 0; 128 + n program n (0..127) of the drum bank (a kit); (b + 1) * 128 + n program n of bank b (1..509 but 128:
 * the variations, 8, 9, 16 in FluidR3). SCORE_DRUMS and SCORE_SAME are not ids. */
#define SCORE_ID_MAX 0xFFF0
#define SCORE_IS_VARIATION(p) ((p) >= 256 && (p) < SCORE_ID_MAX)
#define SCORE_KIT 128                   /* a part's sound: 128 + n is program n of the font's drum bank (a kit of the font: Standard 0, Room 8, Power 16, Electronic 24, TR-808 25, Jazz 32, Brush 40, Orchestra 48) */
#define SCORE_IS_DRUMS(p) ((p) == SCORE_DRUMS || ((p) >= SCORE_KIT && (p) < 256))
#define SCORE_SAME 0xFFFF               /* a part's sound: the one chosen on the keyboard */
struct score_note { int32_t tick; int16_t len; uint8_t note, hand, flat, vel; uint16_t art; uint8_t voice, part; };     /* hand: HAND_RIGHT / HAND_LEFT; flat: written as one; vel: how hard, 1..127; voice: 0 (stems up) or 1 (stems down) when a hand has two */

#define SCORE_TEXT_MAX 512
#define SCORE_LYRIC 0                   /* a syllable under a note */
#define SCORE_CHORD 1                   /* a chord name over a bar */
struct score_text { int32_t tick; uint8_t kind; char s[23]; };

#define SCORE_CHG 32                    /* changes of the time signature or the tempo inside a piece */
#define SCORE_MARKS 48                  /* repeat signs and endings */
struct score_chg { int32_t tick; uint8_t meter; uint16_t bpm; uint8_t ramp; };   /* ramp: the tempo glides from this bpm to that of the next change (rit. / accel.) */      /* from the bar that starts at tick on: this time signature (an index of score_meters) and tempo */
enum { MARK_END, MARK_START, MARK_VOLTA1, MARK_VOLTA2,                /* (in the order they are met at one bar line) :| |: 1. 2. */
       MARK_SEGNO, MARK_CODA,                                          /* at the start of a bar: the place D.S. goes to, the coda */
       MARK_FINE, MARK_DC, MARK_DS, MARK_TOCODA };                     /* at the end of a bar: where D.C. / D.S. ends, goes back to the start / the segno, goes on to the coda */
struct score_mark { int32_t tick; uint8_t kind; };                    /* END at the bar line that closes the repeat; the others at the start of their bar */

#define SCORE_SPANS 48
enum { SPAN_SLUR, SPAN_CRESC, SPAN_DIM };                              /* a slur over notes, a hairpin that opens (louder) or closes (softer) */
struct score_span { int32_t from, to; uint8_t kind, hand; };          /* from the first note's tick to the last note's tick, in one hand's staff */

#define SCORE_PCH 32
struct score_pch { int32_t tick; uint8_t part; uint16_t prog; };               /* a part changes its sound at a tick (prog as in score.prog) */

struct score_step { struct score_note *n; int count, meter; int32_t cursor; int key; struct score_text *t; int ntext;
                    int bpm, nchg, nmark, ramp, nspan; struct score_chg chg[SCORE_CHG]; struct score_mark mark[SCORE_MARKS]; struct score_span span[SCORE_SPANS];
                    uint16_t prog[SCORE_PARTS]; uint8_t vol[SCORE_PARTS]; int8_t pan[SCORE_PARTS]; int npch; struct score_pch pch[SCORE_PCH]; };

struct score {
    struct score_note *n;               /* by tick */
    int count, meter, bpm;              /* meter: an index of score_meters; bpm: quarters a minute (of the start; chg holds the changes) */
    struct score_chg chg[SCORE_CHG];    /* by tick */
    int nchg, ramp;                     /* ramp: the first section glides to the tempo of the first change */
    struct score_mark mark[SCORE_MARKS];    /* by tick, then by kind */
    int nmark;
    struct score_span span[SCORE_SPANS];
    int nspan;
    int key;                            /* the key signature: sharps (+) or flats (-), -7..7 */
    int vel;                            /* how hard the notes that are written now are struck */
    int art;                            /* SCORE_* the notes that are written now get */
    int voice;                          /* the voice (0 / 1) of the notes that are written now */
    int part;                           /* the part (0 .. SCORE_PARTS - 1) of the notes that are written now */
    uint16_t prog[SCORE_PARTS];         /* the sound id (see above) of each part, or SCORE_SAME; the General MIDI program of each part, or SCORE_SAME */
    uint8_t vol[SCORE_PARTS];           /* each part's loudness, per cent (100 at first; the notes of the song are struck so much softer, MIDI gets it as volume) */
    int8_t pan[SCORE_PARTS];            /* each part's place, -100 (left) .. 100 (right) */
    struct score_pch pch[SCORE_PCH];    /* sound changes in the middle of the piece, by tick */
    int npch;
    struct score_text *t;               /* the words and chords, by tick; not moved by what is done to the notes */
    int ntext;
    int32_t cursor;
    struct score_step undo[SCORE_UNDO];
    int undos;
    struct score_step redo[SCORE_UNDO];
    int redos;
};

extern const struct score_meter { int num, den; } score_meters[SCORE_METERS];

/* Bars: the first starts at tick 0 with s->meter; a change in chg starts a new bar there (the bar before it is cut short when it does not fit). */
int score_meter_at(const struct score *s, int32_t tick);
int score_bpm_at(const struct score *s, int32_t tick);                /* (the tempo of that moment, a gliding one too) */
const struct score_note *score_gliss_next(const struct score *s, const struct score_note *n);     /* the note a glissando from n runs to (NULL: none) */
int score_prog_at(const struct score *s, int part, int32_t tick);    /* the sound the part has at that tick (its own, or a change before it) */
bool score_prog_set_at(struct score *s, int part, int32_t tick, int prog);   /* a change at the tick (at 0 it is the part's own sound); one that is there is replaced */
bool score_prog_clear_at(struct score *s, int part, int32_t tick);   /* the change that is exactly there goes */
int score_ramp_at(const struct score *s, int32_t tick);               /* 1: this bar is in a glide to a faster tempo, -1: to a slower, 0: none */
bool score_ramp(struct score *s, int32_t tick, int bars, int percent);   /* a glide from the bar of `tick`, over `bars`, to percent of its tempo */
int32_t score_bar_start(const struct score *s, int32_t tick);       /* where the bar of `tick` starts, how long it is, where the next starts */
int32_t score_bar_len(const struct score *s, int32_t tick);
int32_t score_bar_next(const struct score *s, int32_t tick);
int score_bar_index(const struct score *s, int32_t tick);            /* from 0 */
int32_t score_bar_tick(const struct score *s, int index);
bool score_set_meter_at(struct score *s, int32_t tick, int meter);   /* from the bar of `tick` on */
bool score_set_bpm_at(struct score *s, int32_t tick, int bpm);
bool score_mark_toggle(struct score *s, int32_t tick, int kind);     /* put the sign at the bar of `tick`, or take it away when it is there */
bool score_insert_bar(struct score *s, int32_t tick);                /* an empty bar at the bar of `tick`: all that is after it moves on */
bool score_delete_bar(struct score *s, int32_t tick);                /* the bar of `tick` is cut out: all that is after it moves back */
bool score_span_toggle(struct score *s, int32_t from, int32_t to, int kind, int hand);   /* put it there, or take away the one that is exactly there */
int score_span_clear(struct score *s, int32_t from, int32_t to);     /* every span that touches the stretch goes; their number */
int score_clear_bar(struct score *s, int32_t tick);                  /* the changes and signs of that bar go; their number */
/* The order the piece is played in: the repeats unrolled. Every run is a stretch of ticks; a MARK_END repeats once, a MARK_VOLTA1 is left out the second time. */
struct score_run { int32_t from, to; };
#define SCORE_RUNS 64
int score_runs(const struct score *s, struct score_run *r, int max);
double score_play_ms(const struct score *s, int32_t tick);           /* when `tick` is played the first time, in ms of the played piece */
int32_t score_play_tick(const struct score *s, double ms);            /* which tick is sounding at `ms` of the played piece */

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
