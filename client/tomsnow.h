/*
 * The weather on the desktop: `mellagui-tom --snow`, a pet-kind window (app id "mellagui.snow") over the whole screen under the panel, only painted (no input), under
 * the cats. While it snows: the falling flakes and the snow on the floor and on the windows that grows and melts away afterwards. While it rains: tomrain.h, in the same
 * window; both at once is sleet: half of each and no snow gathers. Opened only for a compositor that knows such a window (the read-only setting `tom-snow`).
 * Between it and the cats there are files in $XDG_RUNTIME_DIR, named mellagui-snow.$WAYLAND_DISPLAY.KIND:
 *   alive   touched by the cats every few seconds; the program goes when nobody has for SNOW_ALIVE_S
 *   lock    held by the program while it runs
 *   falls   written by the cats while the weather is snow (one digit: how hard, 1 .. 3); not touched for SNOW_ALIVE_S = it melts
 *   rains   the same for rain; not touched = it stops, the water dries
 */
#ifndef LM_TOMSNOW_H
#define LM_TOMSNOW_H

#include <stdbool.h>

#define SNOW_ALIVE_S 10

void snow_tend(int snow, int rain);             /* called by a cat every few seconds; how hard it does: 0 not at all, 1 .. 3 */
int snow_main(void);
int snow_shot(const char *file, float depth);   /* a picture of it at depth 0..1, to look at */
int rain_shot(const char *file, float secs, int strength);    /* ... and of the rain, `secs` after it began */

#endif
