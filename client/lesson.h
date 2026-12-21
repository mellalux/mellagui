/*
 * lesson.h - playing a song with somebody: where it is, which notes the program plays, which the person has to play and how they did. Pure: the
 * caller gives the passing time and the pressed keys and takes the program's own notes through a callback.
 *
 *   LISTEN  the program plays both hands
 *   WAIT    the song stands at every note of the person's until all the keys of that moment are pressed
 *   PLAY    the song goes on; a key within LESSON_WINDOW_MS of its note counts
 */
#ifndef LM_LESSON_H
#define LM_LESSON_H

#include <stdbool.h>
#include <stdint.h>

#include "song.h"

#define LESSON_WINDOW_MS 250        /* how early or late a key may be (real time) */
#define LESSON_LEAD_MS 2000         /* the notes fall this long before the first one is due */

enum lesson_mode { LESSON_LISTEN, LESSON_WAIT, LESSON_PLAY };
enum { HANDS_BOTH, HANDS_RIGHT, HANDS_LEFT };
enum { NOTE_PENDING, NOTE_HIT, NOTE_MISSED, NOTE_SOUNDING /* by the program */, NOTE_DONE };

typedef void (*lesson_out)(void *data, int note, int velocity, int prog, int pan);     /* velocity 0 = the key is let go; prog: the song note's program (SONG_DRUMS: a drum); pan as in song_note */
typedef void (*lesson_tick)(void *data, bool first);                /* a beat of the song went by; `first` of its bar */

struct lesson {
    const struct song *song;
    uint8_t *state;                 /* NOTE_* per note */
    int lo, hi;                     /* the keys the person has: a note outside them is the program's */
    int mode, hands, tempo;         /* tempo: per cent of the song's own */
    bool running, done;
    double pos;                     /* song time, ms (negative during the lead) */
    int32_t loop_a, loop_b;         /* -1 = not set */
    int hits, misses, wrong;
    lesson_out out;
    lesson_tick tick;               /* NULL: no metronome */
    int next_beat;                  /* (counted from the song's first; negative: the count-in) */
    void *data;
};

void lesson_init(struct lesson *l, lesson_out out, void *data);
bool lesson_load(struct lesson *l, const struct song *s);       /* NULL: no song */
void lesson_free(struct lesson *l);
void lesson_restart(struct lesson *l);                          /* to the start (of the loop), stopped */
void lesson_seek(struct lesson *l, double ms);                  /* to `ms` of the song: what is before it is over, what is after it waits again (running or not stays) */
void lesson_toggle(struct lesson *l);                           /* start / pause */
void lesson_loop(struct lesson *l);                             /* sets A here, then B here, then removes both */
void lesson_advance(struct lesson *l, double real_ms);
void lesson_press(struct lesson *l, int note);
/* The metronome on (NULL: off). On, a lesson starts with a bar counted in (two when one is shorter than a second and a half). */
void lesson_metronome(struct lesson *l, lesson_tick tick);
bool lesson_yours(const struct lesson *l, int i);               /* is note i for the person to play */

#endif
