/*
 * The rain on the desktop, drawn into the same window as the snow (tomsnow.h): rain over the whole screen, water that gathers on the tops of the open windows, runs down
 * their sides and drips from their bottom corners, and puddles along the bottom of the screen. All coordinates are the window's logical pixels, y down; the floor is its bottom edge.
 */
#ifndef LM_TOMRAIN_H
#define LM_TOMRAIN_H

#include <stdbool.h>
#include <stdint.h>

void rain_ledges(const char *list, int high);                  /* mellagui_menu_v1 `ledges` (menu.h), as it came */
/* `strength` 0 = it is not raining, 1 light, 2 moderate, 3 heavy (now.txt's); `sleet` = snow falls with it: half the drops. False: nothing of it is left to be seen. */
bool rain_step(float dt, int strength, bool sleet, int span, int high);
void rain_paint(uint32_t *dst, int w, int h, float scale);      /* over what is in dst (premultiplied ARGB) */

#endif
