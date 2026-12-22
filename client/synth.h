/*
 * synth.h - the sound of mellagui-synth: a polyphonic synthesizer of three instruments, no files and no libraries. Pure: no threads, no clock, no
 * output of its own; the caller sends notes and asks for frames (48 kHz stereo, signed 16 bit).
 */
#ifndef LM_SYNTH_H
#define LM_SYNTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYNTH_RATE 48000
#define SYNTH_VOICES 96             /* a recorded stereo piano takes two a key */

enum synth_inst { SYNTH_EPIANO, SYNTH_PIANO, SYNTH_ORGAN, SYNTH_INSTRUMENTS,   /* made by the program */
                  SYNTH_SAMPLED = SYNTH_INSTRUMENTS,                             /* a program of the SoundFont */
                  SYNTH_DRUMS,                                                   /* a drum kit made by the program (General MIDI keys) */
                  SYNTH_LAB };                                                   /* the sound one makes oneself (synth_set_patch) */

/* The sound of SYNTH_LAB: every value 0 .. 100, but the waves (LAB_SINE ..) and where the LFO goes (0 pitch, 1 filter). */
enum { LAB_WAVE1, LAB_WAVE2, LAB_MIX, LAB_DETUNE, LAB_CUTOFF, LAB_RESO, LAB_ATTACK, LAB_DECAY, LAB_SUSTAIN, LAB_RELEASE,
       LAB_LFO_RATE, LAB_LFO_DEPTH, LAB_LFO_TO, LAB_ECHO_TIME, LAB_ECHO_FB, LAB_PARAMS };
enum { LAB_SINE, LAB_SAW, LAB_SQUARE, LAB_TRIANGLE, LAB_NOISE, LAB_WAVES };
struct synth_patch { uint8_t p[LAB_PARAMS]; };

struct sf2;
struct synth;

struct synth *synth_new(void);
void synth_free(struct synth *s);
const char *synth_inst_name(int inst);
void synth_set_font(struct synth *s, const struct sf2 *font);   /* the caller keeps it and closes it after the synth */
void synth_set_program(struct synth *s, int program);          /* which of the font's sounds SYNTH_SAMPLED plays */
void synth_set_instrument(struct synth *s, int inst);       /* sounding notes keep their own */
void synth_set_patch(struct synth *s, const struct synth_patch *patch);   /* also what sounds now changes; values out of range are pulled in */
double synth_lab_seconds(int what, int value);              /* the time (LAB_ATTACK, DECAY, RELEASE, ECHO_TIME) a value stands for */
void synth_note_on(struct synth *s, int note, int velocity);    /* MIDI numbers; velocity 0 = off */
void synth_note_on_program(struct synth *s, int note, int velocity, int program);   /* a note of another program of the font than the chosen one (nothing without a font) */
void synth_note_off(struct synth *s, int note);                 /* (not the backing's notes) */
void synth_back_on(struct synth *s, int note, int velocity, int program);    /* a note of the automatic backing: the pedal and synth_note_off leave it alone */
void synth_back_off(struct synth *s, int note);
void synth_drum(struct synth *s, int note, int velocity);      /* a drum hit, whatever the instrument is */
void synth_pan(struct synth *s, int pan);                    /* the place of the notes and drums that start from now on: -100 left .. 100 right, 0 as the sound has it */
void synth_sustain(struct synth *s, bool down);             /* the pedal: released keys go on sounding while it is down */
void synth_bend(struct synth *s, int value);                /* MIDI pitch bend, -8192 .. 8191 = two semitones each way */
void synth_mod(struct synth *s, int value);                 /* modulation wheel 0 .. 127: vibrato */
void synth_volume(struct synth *s, int percent);            /* 0 .. 100 */
void synth_reverb(struct synth *s, bool on);
void synth_all_off(struct synth *s);
int synth_sounding(const struct synth *s);                  /* voices that still make a sound */
void synth_render(struct synth *s, int16_t *out, size_t frames);    /* interleaved left, right */

#endif
