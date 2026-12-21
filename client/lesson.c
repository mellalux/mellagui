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
    return l->mode != LESSON_LISTEN && !SONG_IS_DRUM(l->song->notes[i].prog) && note >= l->lo && note <= l->hi && (l->hands == HANDS_BOTH || (l->hands == HANDS_RIGHT ? hand == HAND_RIGHT : hand == HAND_LEFT));
}

static void hush(struct lesson *l)
{
    for (int i = 0; l->song && i < l->song->n; i++)
        if (l->state[i] == NOTE_SOUNDING) {
            l->state[i] = NOTE_DONE;
            l->out(l->data, l->song->notes[i].note, 0, l->song->notes[i].prog, l->song->notes[i].pan);
        }
}

/* beat k of the song, also before its first and after its last (at the spacing there); false without beats */
static bool beat_at(const struct lesson *l, int k, double *ms, bool *first)
{
    const struct song_beat *b = l->song->beats;
    int n = l->song->nbeats;
    if (n < 2)
        return false;
    if (k >= 0 && k < n) {
        *ms = b[k].ms;
        *first = b[k].first;
        return true;
    }
    int end = k < 0 ? 0 : n - 1, per = b[end].per ? b[end].per : 4, anchor = end;
    double step = k < 0 ? b[1].ms - b[0].ms : b[n - 1].ms - b[n - 2].ms;
    for (int i = 0; i < n && i < per; i++) {                    /* a first beat near that end */
        int j = k < 0 ? i : n - 1 - i;
        if (b[j].first) {
            anchor = j;
            break;
        }
    }
    *ms = b[end].ms + (k - end) * (step > 20 ? step : 500);
    *first = ((k - anchor) % per + per) % per == 0;
    return true;
}

/* the first beat that has not gone by at `pos` */
static void find_beat(struct lesson *l)
{
    double ms;
    bool first;
    int k = 0;
    if (!l->song || !beat_at(l, 0, &ms, &first))
        return;
    while (k > -64 && beat_at(l, k - 1, &ms, &first) && ms >= l->pos - 1)
        k--;
    while (k < l->song->nbeats && beat_at(l, k, &ms, &first) && ms < l->pos - 1)
        k++;
    l->next_beat = k;
}

/* how long before `from` a start lies: with the metronome a bar is counted in */
static double lead_for(const struct lesson *l, double lead)
{
    if (!l->tick || !l->song || l->song->nbeats < 2)
        return lead;
    double bar = (double)(l->song->beats[1].ms - l->song->beats[0].ms) * (l->song->beats[0].per ? l->song->beats[0].per : 4);
    return bar < 1500 ? 2 * bar : bar;
}

/* everything from `from` on waits again; what is before it is over */
static void rewind_to(struct lesson *l, double from, double lead)
{
    hush(l);
    for (int i = 0; l->song && i < l->song->n; i++)
        l->state[i] = l->song->notes[i].start >= from ? NOTE_PENDING : NOTE_DONE;
    l->pos = from - lead;
    find_beat(l);
}

void lesson_seek(struct lesson *l, double ms)
{
    if (!l->song)
        return;
    ms = ms < 0 ? 0 : ms > l->song->length ? l->song->length : ms;
    l->done = false;
    rewind_to(l, ms, 0);
}

void lesson_restart(struct lesson *l)
{
    l->running = l->done = false;
    l->hits = l->misses = l->wrong = 0;
    rewind_to(l, l->loop_a >= 0 ? l->loop_a : 0, lead_for(l, LESSON_LEAD_MS));
}

void lesson_metronome(struct lesson *l, lesson_tick tick)
{
    bool waiting = l->song && !l->running && l->pos <= (l->loop_a >= 0 ? l->loop_a : 0);
    l->tick = tick;
    if (waiting)
        lesson_restart(l);              /* at the start: the lead changes with it */
    else
        find_beat(l);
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
    double at;
    bool first;
    while (l->song->nbeats > 1 && beat_at(l, l->next_beat, &at, &first) && at <= l->pos) {
        l->next_beat++;
        if (l->tick && at > l->pos - 200)
            l->tick(l->data, first);
    }
    double late = LESSON_WINDOW_MS * l->tempo / 100.0;
    for (int i = 0; i < l->song->n; i++) {
        const struct song_note *n = &l->song->notes[i];
        if (l->state[i] == NOTE_SOUNDING && l->pos >= n->start + n->dur) {
            l->state[i] = NOTE_DONE;
            l->out(l->data, n->note, 0, n->prog, n->pan);
        }
        if (n->start > l->pos)
            continue;                               /* (not `break`: a longer note that began earlier may still have to end) */
        if (l->state[i] != NOTE_PENDING)
            continue;
        if (!lesson_yours(l, i)) {
            l->state[i] = NOTE_SOUNDING;
            l->out(l->data, n->note, n->vel, n->prog, n->pan);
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
