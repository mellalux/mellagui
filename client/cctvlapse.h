#ifndef MELLAGUI_CCTVLAPSE_H
#define MELLAGUI_CCTVLAPSE_H

/*
 * A timelapse of a network camera. The one that makes it is a process without a window (mellagui-cctv --timelapse NAME --every SECONDS), so it goes on when
 * the window is closed. It watches the camera's main stream and keeps one KEY FRAME every so often - as the camera made it, nothing is decoded meanwhile -
 * in a file beside the recordings; when it is stopped, ffmpeg makes a video of them (25 pictures a second): NAME-lapse-DATE-TIME.mp4, and the file of
 * frames goes. It stops when told (SIGTERM), when the Wayland session is gone, after CCTV_LAPSE_LONGEST_S, when the disk will not take more or the camera
 * refuses the login. One for a camera at a time (a lock in $XDG_RUNTIME_DIR, which says how far it is). $MELLAGUI_CCTV_LAPSE_UNIT_MS = how long a "second"
 * of --every is (tests).
 */

#include <stdbool.h>

#include "cctvrec.h"

#define CCTV_LAPSE_LONGEST_S (48 * 3600)

/* The process's whole work. 0 = a video was made, 1 = not (another one runs, nothing was caught, ...). */
int cctv_lapse_run(const struct cctv_target *target, int every_s, const char *dir, const char *ffmpeg);

/* Is one being made of the camera called `name`? With how often, and how many pictures so far. */
bool cctv_lapse_running(const char *name, int *every_s, int *pictures);
/* Tell it to finish (it then makes the video by itself). */
void cctv_lapse_stop(const char *name);

#endif
