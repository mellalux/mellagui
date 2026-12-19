/* lesson.c - see lesson.h. */
#include "lesson.h"

#include <stdlib.h>
#include <string.h>

void lesson_init(struct lesson *l, lesson_out out, void *data)
{
    memset(l, 0, sizeof(*l));
    l->out = out;
    l->data = data;
    l->mode = LESSON_WAIT;
    l->tempo = 100;
    l->hi = 127;
    l->loop_a = l->loop_b = -1;
}

bool lesson_yours(const struct lesson *l, int i)
{
    int hand = l->song->notes[i].hand, note = l->song->notes[i].note;
    return l->mode != LESSON_LISTEN && note >= l->lo && note <= l->hi && (l->hands == HANDS_BOTH || (l->hands == HANDS_RIGHT ? hand == HAND_RIGHT : hand == HAND_LEFT));
}

static void hush(struct lesson *l)
{
    for (int i = 0; l->song && i < l->song->n; i++)
        if (l->state[i] == NOTE_SOUNDING) {
            l->state[i] = NOTE_DONE;
            l->out(l->data, l->song->notes[i].note, 0);
        }
}

/* everything from `from` on waits again; what is before it is over */
static void rewind_to(struct lesson *l, double from, double lead)
{
    hush(l);
    for (int i = 0; l->song && i < l->song->n; i++)
        l->state[i] = l->song->notes[i].start >= from ? NOTE_PENDING : NOTE_DONE;
    l->pos = from - lead;
}

void lesson_restart(struct lesson *l)
{
    l->running = l->done = false;
    l->hits = l->misses = l->wrong = 0;
    rewind_to(l, l->loop_a >= 0 ? l->loop_a : 0, LESSON_LEAD_MS);
}

bool lesson_load(struct lesson *l, const struct song *s)
{
    hush(l);
    free(l->state);
    l->state = NULL;
    l->song = NULL;
    l->loop_a = l->loop_b = -1;
    l->running = l->done = false;
    if (!s || !(l->state = calloc((size_t)s->n + 1, 1)))
        return !s;
    l->song = s;
    lesson_restart(l);
    return true;
}

void lesson_free(struct lesson *l)
{
    free(l->state);
    l->state = NULL;
    l->song = NULL;
}

void lesson_toggle(struct lesson *l)
{
    if (!l->song)
        return;
    if (l->done)
        lesson_restart(l);
    l->running = !l->running;
    if (!l->running)
        hush(l);
}

void lesson_loop(struct lesson *l)
{
    if (!l->song)
        return;
    int32_t here = l->pos > 0 ? (int32_t)l->pos : 0;
    if (l->loop_a < 0)
        l->loop_a = here;
    else if (l->loop_b < 0 && here > l->loop_a + 500)
        l->loop_b = here;
    else
        l->loop_a = l->loop_b = -1;
}

/* the start of the first of the person's notes that still waits, -1 none */
static double next_due(const struct lesson *l)
{
    for (int i = 0; i < l->song->n; i++)
        if (l->state[i] == NOTE_PENDING && lesson_yours(l, i))
            return l->song->notes[i].start;
    return -1;
}

void lesson_advance(struct lesson *l, double real_ms)
{
    if (!l->song || !l->running)
        return;
    double to = l->pos + real_ms * l->tempo / 100.0;
    if (l->mode == LESSON_WAIT) {
        double due = next_due(l);
        if (due >= 0 && to > due)
            to = due > l->pos ? due : l->pos;
    }
    l->pos = to;
    double late = LESSON_WINDOW_MS * l->tempo / 100.0;
    for (int i = 0; i < l->song->n; i++) {
        const struct song_note *n = &l->song->notes[i];
        if (l->state[i] == NOTE_SOUNDING && l->pos >= n->start + n->dur) {
            l->state[i] = NOTE_DONE;
            l->out(l->data, n->note, 0);
        }
        if (n->start > l->pos)
            continue;                               /* (not `break`: a longer note that began earlier may still have to end) */
        if (l->state[i] != NOTE_PENDING)
            continue;
        if (!lesson_yours(l, i)) {
            l->state[i] = NOTE_SOUNDING;
            l->out(l->data, n->note, n->vel);
        } else if (l->mode == LESSON_PLAY && l->pos > n->start + late) {
            l->state[i] = NOTE_MISSED;
            l->misses++;
        }
    }
    if (l->loop_b >= 0 && l->pos >= l->loop_b) {
        rewind_to(l, l->loop_a, 600);
    } else if (l->pos > l->song->length + 600 && !(l->mode == LESSON_WAIT && next_due(l) >= 0)) {
        hush(l);
        l->running = false;
        l->done = true;
    }
}

void lesson_press(struct lesson *l, int note)
{
    if (!l->song || !l->running || l->mode == LESSON_LISTEN)
        return;
    double window = LESSON_WINDOW_MS * l->tempo / 100.0;
    for (int i = 0; i < l->song->n; i++) {
        const struct song_note *n = &l->song->notes[i];
        if (n->start > l->pos + window)
            break;
        if (l->state[i] == NOTE_PENDING && n->note == note && lesson_yours(l, i) && n->start >= l->pos - window) {
            l->state[i] = NOTE_HIT;
            l->hits++;
            return;
        }
    }
    l->wrong++;
}
