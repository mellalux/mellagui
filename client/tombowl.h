/*
 * The food bowl of Tom the desktop cat: `mellagui-tom --bowl`, a small pet-kind window (app id "mellagui.bowl") on the floor, there only when the Smart Life
 * account has a pet feeder, and SEEN only while there is food in it or it was asked for from a cat's menu (the rest of the time the window is empty). It is the one that talks about the feeder: it asks `mellagui-smart --feeder` every few seconds, and food is in the bowl when the
 * feeder says it is feeding or reports another number of portions (the schedule, the phone). A click on the empty bowl fills it on the screen only: nothing
 * here ever tells the feeder to feed.
 * Between it and the cats there are files in $XDG_RUNTIME_DIR, named mellagui-bowl.$WAYLAND_DISPLAY.KIND:
 *   alive   touched by the cats every few seconds; the bowl goes when nobody has for BOWL_ALIVE_S
 *   lock    held by the program while it runs (one at a time, also while the account has no feeder and there is no window)
 *   food    written by it: the middle of the bowl along the floor while there is food in it, else 0
 *   eat     touched by a cat while it eats: the food gets less
 *   show    written by a cat whose menu's "Food bowl" was chosen: the bowl comes out, or goes away again
 *   fed     written by mellagui-smart when it has given a portion (tuya_note_feed): food at once, without waiting for the cloud to say so
 */
#ifndef LM_TOMBOWL_H
#define LM_TOMBOWL_H

#include <stdbool.h>
#include <stddef.h>

#define BOWL_W 112
#define BOWL_H 74
#define BOWL_ALIVE_S 10

bool bowl_path(char *out, size_t n, const char *kind);
int bowl_main(void);

#endif
