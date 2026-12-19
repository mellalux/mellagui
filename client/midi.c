/* midi.c - see midi.h. */
#include "midi.h"

bool midi_feed(struct midi_parser *p, uint8_t byte, struct midi_event *e)
{
    e->kind = MIDI_NONE;
    e->a = e->b = e->channel = 0;
    if (byte >= 0xf8)                       /* real time (clock, active sensing): may come anywhere and changes nothing */
        return false;
    if (byte & 0x80) {
        p->status = byte < 0xf0 ? byte : 0; /* system common and exclusive end the running status; their data is skipped */
        p->n = 0;
        return false;
    }
    if (!p->status)
        return false;
    int kind = p->status & 0xf0;
    int need = kind == 0xc0 || kind == 0xd0 ? 1 : 2;
    p->data[p->n++] = byte;
    if (p->n < need)
        return false;
    p->n = 0;
    int a = p->data[0], b = p->data[1];
    e->channel = p->status & 0x0f;
    switch (kind) {
    case 0x90:
        e->kind = b ? MIDI_NOTE_ON : MIDI_NOTE_OFF;
        e->a = a;
        e->b = b;
        break;
    case 0x80:
        e->kind = MIDI_NOTE_OFF;
        e->a = a;
        break;
    case 0xb0:
        if (a == 64) {
            e->kind = MIDI_SUSTAIN;
            e->a = b >= 64;
        } else if (a == 1) {
            e->kind = MIDI_MOD;
            e->a = b;
        } else if (a == 120 || a == 123) {
            e->kind = MIDI_ALL_OFF;
        }
        break;
    case 0xe0:
        e->kind = MIDI_BEND;
        e->a = ((b << 7) | a) - 8192;
        break;
    default: break;
    }
    return e->kind != MIDI_NONE;
}
