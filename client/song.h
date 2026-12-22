/*
 * song.h - a song of mellagui-synth as a list of notes with their times: the built-in ones (public domain only) and Standard MIDI Files.
 */
#ifndef LM_SONG_H
#define LM_SONG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SONG_MAX_NOTES 20000
enum { HAND_RIGHT, HAND_LEFT, HAND_PEDAL };         /* (the pedal staff, a third one under the left hand, only in the note writer: a song plays it as the left hand) */

#define SONG_DRUMS 0xFFFE               /* prog of a note on the drum channel with the program's own kit: not for the person to play, not drawn, only heard */
#define SONG_IS_DRUM(p) ((p) == SONG_DRUMS || ((p) >= 128 && (p) < 256))      /* prog of a drum: SONG_DRUMS, or 128 + n for program n of the font's drum bank (the ids of score.h) */
#define SONG_OWN 0xFFFF                    /* prog: no sound of its own: the one chosen on the keyboard */
/* milliseconds at the song's own tempo; prog: the General MIDI program of its channel; col: which of the sounds it is, 0 .. 7, for its colour */
struct song_note { int32_t start, dur; uint8_t note, vel, hand; uint16_t prog; uint8_t col; int8_t pan; uint8_t ch, vol, pedal; };       /* pan: -100 (left) .. 100 (right), 0 as the sound has it; ch: the MIDI channel of a file (0 .. 15); vol: the channel's volume per cent, 0 when the file says none; pedal: the pedal track of a file (its hand is the left) */
/* the colour of a note on the staff and the falling notes: the first sound has the hand's, the others one each */
static inline uint32_t song_colour(int col, int hand)
{
    static const uint32_t c[8] = { 0, 0x8a6d00u, 0x7a3fb0u, 0x0f8a8au, 0xc03a8au, 0x7a5230u, 0x7a8a1fu, 0x4a5a70u };
    if (col > 0 && col < 8) {                           /* a sound of its own: its colour, the left hand's a darker shade of it */
        uint32_t x = c[col];
        return hand ? ((x >> 16 & 0xff) * 55 / 100) << 16 | ((x >> 8 & 0xff) * 55 / 100) << 8 | (x & 0xff) * 55 / 100 : x;
    }
    return hand ? 0x17653au : 0x2f6fe0u;                /* the left hand: dark green; the right: a lighter blue */
}

struct song_beat { int32_t ms; uint8_t first, per, den; };     /* a beat: is it the first of its bar, how many the bar has, and what a beat is (4 a quarter, 8 an eighth; 0: the song's unit) */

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
    bool multi;                     /* a MIDI file with more than one sound (programs, drums): it can be heard as the file has it */
};

int song_builtins(void);
const char *song_builtin_name(int i);
bool song_builtin(int i, struct song *s);
/* A Standard MIDI File (format 0 or 1) in memory. Drums (channel 10) are in, as notes with prog SONG_DRUMS. Two tracks with notes are the two hands (the higher one the
 * right), otherwise the hands part at middle C. */
bool song_midi_parse(const uint8_t *p, size_t len, struct song *s, char *err, size_t en);
bool song_midi_load(const char *path, struct song *s, char *err, size_t en);
void song_free(struct song *s);
const char *song_note_name(int note);       /* "C#4" (a static buffer of the caller's thread) */

#endif
