/*
 * midi.h - MIDI bytes into events. A raw ALSA device (/dev/snd/midiC*D*) gives the bytes of the cable as they come; this reads them without a
 * library: running status, real-time bytes in the middle of a message, system exclusive skipped.
 */
#ifndef LM_MIDI_H
#define LM_MIDI_H

#include <stdbool.h>
#include <stdint.h>

enum midi_kind { MIDI_NONE, MIDI_NOTE_ON, MIDI_NOTE_OFF, MIDI_SUSTAIN, MIDI_MOD, MIDI_BEND, MIDI_ALL_OFF };

struct midi_event {
    enum midi_kind kind;
    int a, b, channel;   /* 0 .. 15 (9 = the drums); note and velocity; SUSTAIN: a = 1 down, 0 up; MOD: a = 0 .. 127; BEND: a = -8192 .. 8191 */
};

struct midi_parser { uint8_t status, data[2]; int n; };     /* zero it to start */

/* One byte in; true when it completed a message that means something (*e). */
bool midi_feed(struct midi_parser *p, uint8_t byte, struct midi_event *e);

#endif
