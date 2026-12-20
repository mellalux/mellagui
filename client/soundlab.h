/* soundlab.h - the synth's card for making a sound of one's own: two oscillators, a filter, the envelope drawn and pulled with the pointer,
 * an LFO, an echo, the wave as it sounds, ready sounds and four places for one's own. It draws and says what was done; the program acts. */
#ifndef MELLAGUI_SOUNDLAB_H
#define MELLAGUI_SOUNDLAB_H

#include <stdbool.h>
#include <stdint.h>

#include "synth.h"
#include "wlcard.h"

#define SOUNDLAB_W 640
#define SOUNDLAB_H 478
#define SOUNDLAB_SLOTS 4
#define SOUNDLAB_SCOPE 1024             /* samples given to the picture */
#define SOUNDLAB_PRESETS 4

extern const struct synth_patch soundlab_presets[SOUNDLAB_PRESETS];

enum { LABACT_NONE, LABACT_CHANGED, LABACT_PRESET, LABACT_SLOT, LABACT_SAVE, LABACT_CLOSE };

void soundlab_paint(struct wlwin *w, const struct wlcard *c, const struct synth_patch *p, const bool used[SOUNDLAB_SLOTS], int slot,
                    const int16_t scope[SOUNDLAB_SCOPE], const char *msg);
/* A press at (x, y) on the card: LABACT_*; *arg the preset or slot. *drag is set when a slider or a point of the envelope was taken. */
int soundlab_press(const struct wlcard *c, int x, int y, struct synth_patch *p, int *drag, int *arg);
/* The pointer moved while *drag (>= 0) is held: true when the patch changed. */
bool soundlab_drag(const struct wlcard *c, int x, int y, struct synth_patch *p, int drag);
/* where a control is, for tests: 0 preset, 1 slot (index k), 2 save, 3 close, 4 a wave of oscillator 1 (k), 5 the slider of parameter k */
void soundlab_at(const struct wlcard *c, int what, int k, int *x, int *y);

#endif
