/*
 * sf2.h - SoundFont 2 files: recorded sounds with the rules which of them a key plays and how. Read without a library; the file is mapped, not
 * loaded. What is used: key and velocity ranges, sample offsets and loops, tuning, root key, attenuation, pan, the volume envelope and the filter's
 * cutoff. Modulators and the other envelope are not.
 */
#ifndef LM_SF2_H
#define LM_SF2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SF2_LAYERS 4            /* at most this many sounds for one key */

struct sf2_region {
    const int16_t *data;        /* the sample: data[0 .. length - 1] */
    uint32_t length, loop_start, loop_end;
    int loop;                   /* 0 none, 1 for ever, 3 until the key is let go */
    double step;                /* sample frames per output frame at 1 Hz output; divide by the output rate */
    float gain, pan;            /* pan: -1 left .. 1 right */
    float delay, attack, hold, decay, release;     /* seconds; decay and release: the time for 100 dB */
    float sustain;              /* level 0 .. 1 */
    float cutoff;               /* Hz */
};

struct sf2;

struct sf2 *sf2_open(const char *path);                         /* NULL: not there or not a SoundFont */
struct sf2 *sf2_parse(const void *mem, size_t len);             /* the memory stays the caller's */
void sf2_close(struct sf2 *f);
/* A sound id: 0..127 the programs of bank 0; 128 + n program n of the drum bank (bank 128); (b + 1) * 128 + n program n of bank b (1..509 but 128, the variations). */
const char *sf2_preset_name(const struct sf2 *f, int id);  /* NULL when there is none */
int sf2_preset_ids(const struct sf2 *f, int *ids, int max);   /* the ids of all the presets of the font, in order; their number */
int sf2_regions(const struct sf2 *f, int program, int note, int velocity, struct sf2_region *out, int max);

#endif
