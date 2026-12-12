#ifndef MELLAGUI_EQSPEC_H
#define MELLAGUI_EQSPEC_H

/*
 * The level of the computer's sound in the equalizer's ten bands (the "fireworks" behind the sliders). The sound of the default output is read through
 * audiocap.c (parec on `pulse:@DEFAULT_MONITOR@`, so it is what is heard, after the equalizer; $MELLAGUI_EQ_SOURCE names another source, "none" = no
 * picture); every eqspec_update takes what has come, makes a 4096-point FFT of the last 93 ms and adds up the power of each band (its centre / sqrt 2 ..
 * centre * sqrt 2). Levels are 0 .. 1 (-70 dB .. -10 dB), rising fast and falling slowly; the peaks fall more slowly still.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define EQSPEC_BANDS 10

struct eqspec;

/* Starts the capture; NULL when there is no parec (or the source is "none"). */
struct eqspec *eqspec_start(void);
/* A analyzer with no capture (the sound is given with eqspec_feed): for the self test. */
struct eqspec *eqspec_create(void);
void eqspec_free(struct eqspec *s);
/* Interleaved stereo 44.1 kHz frames in. */
void eqspec_feed(struct eqspec *s, const int16_t *frames, size_t n);
/* Reads what the capture has (if any) and updates level[] and peak[]; true when some value changed noticeably. */
bool eqspec_update(struct eqspec *s);
/* One band's level now / its peak (0 .. 1); the whole sound's level. */
double eqspec_level(const struct eqspec *s, int band);
double eqspec_peak(const struct eqspec *s, int band);
double eqspec_total(const struct eqspec *s);
/* The level of the left (0) / right (1) channel on its own (the peaks of the samples, -60 dB .. 0 dB = 0 .. 1; fast up, slow down) and its peak hold. */
double eqspec_channel(const struct eqspec *s, int ch);
double eqspec_channel_peak(const struct eqspec *s, int ch);
/* Is there something to show (a level or a peak still up)? */
bool eqspec_alive(const struct eqspec *s);

/* A colour of the rainbow (h in degrees, s and v 0 .. 1) and the colour of a band's bar: cyan low, violet high (-1 = the preamp / the whole sound). */
uint32_t eqspec_hue_rgb(double h, double sat, double val);
double eqspec_band_hue(int band);

int eqspec_selftest(void);

#endif
