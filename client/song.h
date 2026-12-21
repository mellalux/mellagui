/*
 * song.h - a song of mellagui-synth as a list of notes with their times: the built-in ones (public domain only) and Standard MIDI Files.
 */
#ifndef LM_SONG_H
#define LM_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SONG_MAX_NOTES 20000
enum { HAND_RIGHT, HAND_LEFT };

struct song_note { int32_t start, dur; uint8_t note, vel, hand; };      /* milliseconds at the song's own tempo */

struct song_beat { int32_t ms; uint8_t first, per; };     /* a beat: is it the first of its bar, how many the bar has */

#define SONG_MAX_TEXTS 512
#define SONG_TEXT_BREAK 1                /* a lyric that starts a new line (karaoke files mark it with / or \) */
#define SONG_TEXT_JOIN 2                 /* a lyric that goes on in the next one: no space between them */
struct song_text { int32_t ms; uint8_t kind, flags; char s[22]; };   /* a lyric (kind 0) or a chord name (1, written as "chord:Am" in a text event) of a MIDI file */

struct song {
    char title[64];
    struct song_note *notes;        /* by start */
    int n;
    int32_t length;                 /* where the last note ends */
    struct song_beat *beats;        /* by ms, from about 0 past the end */
    int nbeats;
    int unit;                       /* what a beat is: 8 = an eighth (6/8), else a quarter */
    int key;                        /* the key signature of a MIDI file: sharps (+) or flats (-) */
    struct song_text *texts;        /* by ms */
    int ntexts;
};

int song_builtins(void);
const char *song_builtin_name(int i);
bool song_builtin(int i, struct song *s);
/* A Standard MIDI File (format 0 or 1) in memory. Drums (channel 10) are left out. Two tracks with notes are the two hands (the higher one the
 * right), otherwise the hands part at middle C. */
bool song_midi_parse(const uint8_t *p, size_t len, struct song *s, char *err, size_t en);
bool song_midi_load(const char *path, struct song *s, char *err, size_t en);
void song_free(struct song *s);
const char *song_note_name(int note);       /* "C#4" (a static buffer of the caller's thread) */

#endif
