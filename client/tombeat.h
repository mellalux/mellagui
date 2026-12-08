#ifndef MELLAGUI_TOMBEAT_H
#define MELLAGUI_TOMBEAT_H

/*
 * The beat of whatever plays, for Tom to dance to: how loud it is, how fast its beat goes and where in a beat it is now. It takes the PCM that
 * client/audiocap.c delivers (44.1 kHz stereo 16 bit). The sound is looked at in slices of ~12 ms: a sudden rise of the low end (a drum, a bass) or of the
 * whole is an onset; the tempo is the lag at which the onsets of the last seconds repeat best (70 .. 180 beats a minute), the place in the beat is where
 * a comb of that lag catches the most. A beat is STEADY (something to dance to) when the same tempo has been clear for 3 s; talk and noise now and then
 * repeat for a moment, but not like that. Nothing is kept but those numbers.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TOMBEAT_SLICE 512                       /* samples of one slice */
#define TOMBEAT_HISTORY 516                     /* slices remembered: 6 s */

struct tombeat {
    float onset[TOMBEAT_HISTORY];               /* a ring */
    int head, filled;
    float low1, low2;                           /* the low pass */
    float sum_low, sum_all;                     /* the slice being gathered */
    int gathered;
    float last_low, last_all;                   /* the loudness (log) of the slice before */
    float level;                                /* RMS of the last ~0.5 s, 0 .. 32767 */
    float period;                               /* slices a beat, 0 = no beat found */
    float sure;                                 /* 0 .. 1: how clearly it repeats */
    int since;                                  /* slices since the tempo was worked out */
    float held;                                 /* the period being waited for or held, 0 = none */
    int run, missed;                            /* times in a row it was found again / not found again (at every working out: twice a second) */
    bool steady;
};

void tombeat_reset(struct tombeat *t);
/* `frames` stereo frames (2 x frames samples). */
void tombeat_feed(struct tombeat *t, const int16_t *pcm, size_t frames);
/* Beats a minute and how far into a beat the end of what was fed is (0 .. 1, 0 = on the beat). Returns how sure it is, 0 = no beat. */
float tombeat_get(const struct tombeat *t, float *bpm, float *phase);
/* Is there a steady beat? `bpm` = its tempo (also while it is not heard for a moment: then t->missed is not 0 and the phase is not to be trusted). */
bool tombeat_steady(const struct tombeat *t, float *bpm);

#endif
