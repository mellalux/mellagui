/*
 * meow: a cat's meow made in code (no sound files), for Tom, the cat of the Matrix room (client/matrixcat.c).
 *
 * A voice model in the usual way: a glottal source (a pulse train with a little jitter, vibrato and breath noise) whose pitch rises and falls, through three
 * resonators (formants) that move from "m" (nasal, quiet) through "ee" and "a" to "oo" - which is what makes it "mee-aow". `lm_meow_render` is deterministic for
 * a seed (every meow of a day is a little different: the length, the pitch, how high it rises). Mono, signed 16 bit, `LM_MEOW_RATE` Hz.
 */
#ifndef LM_MEOW_H
#define LM_MEOW_H

#include <stddef.h>
#include <stdint.h>

#define LM_MEOW_RATE 44100
#define LM_MEOW_MAX (LM_MEOW_RATE * 3 / 2)      /* at most 1.5 s */

/* Writes one meow into buf (room for `cap` samples, at least LM_MEOW_MAX) and returns the number of samples. */
size_t lm_meow_render(int16_t *buf, size_t cap, uint32_t seed);

/* Plays one meow of that seed in a detached child (paplay, else aplay; `MELLAGUI_MEOW_PLAYER` = another program that reads raw S16_LE mono 44100 Hz on its
 * standard input, `none` = silent; `MELLAGUI_MEOW_WAV=FILE` writes a WAV file there instead). Never blocks, never fails loudly. */
void lm_meow_play(uint32_t seed);

/* A purr, about 1.5 s (a rumble of ~26 pulses a second, breathing out and in), and playing it, with the same environment variables as the meow. */
size_t lm_purr_render(int16_t *buf, size_t cap, uint32_t seed);
void lm_purr_play(uint32_t seed);

/* A mouse's squeak (two quick chirps around 3 kHz, ~0.25 s) and a cat's growl (a gravelly rumble of ~55 pulses a second through two low formants, ~0.9 s,
 * louder in the middle), and playing them, with the same environment variables as the meow. */
size_t lm_squeak_render(int16_t *buf, size_t cap, uint32_t seed);
void lm_squeak_play(uint32_t seed);
size_t lm_growl_render(int16_t *buf, size_t cap, uint32_t seed);
void lm_growl_play(uint32_t seed);

/* An angry cat: a hiss (a spit, then breath forced through the teeth: noise between ~2 and 8 kHz, ~0.7 s) and a yowl (a long, low, rough "rrrOWWW":
 * the meow's voice lower and slower, with a rattle in it, ~1.2 s), and playing them, with the same environment variables as the meow. */
size_t lm_hiss_render(int16_t *buf, size_t cap, uint32_t seed);
void lm_hiss_play(uint32_t seed);
size_t lm_yowl_render(int16_t *buf, size_t cap, uint32_t seed);
void lm_yowl_play(uint32_t seed);

/* Writes the meow as a WAV file (the test and `mellagui-matrix --meow-wav`); true on success. */
int lm_meow_write_wav(const char *path, uint32_t seed);

#endif
