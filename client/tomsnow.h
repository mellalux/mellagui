/*
 * The snow that lies on the desktop while it snows: `mellagui-tom --snow`, a pet-kind window (app id "mellagui.snow") over the whole screen under the panel, only painted
 * (no input), under the cats: the falling flakes, and the snow on the floor that grows while it snows and melts away afterwards. Opened only for a compositor that knows such a window (the read-only setting `tom-snow`).
 * Between it and the cats there are files in $XDG_RUNTIME_DIR, named mellagui-snow.$WAYLAND_DISPLAY.KIND:
 *   alive   touched by the cats every few seconds; the snow goes when nobody has for SNOW_ALIVE_S
 *   lock    held by the program while it runs
 *   falls   touched by the cats while the weather is snow; not touched for SNOW_ALIVE_S = it melts
 */
#ifndef LM_TOMSNOW_H
#define LM_TOMSNOW_H

#include <stdbool.h>

#define SNOW_ALIVE_S 10

void snow_tend(bool snowing);                   /* called by a cat every few seconds */
int snow_main(void);
int snow_shot(const char *file, float depth);   /* a picture of it at depth 0..1, to look at */

#endif
