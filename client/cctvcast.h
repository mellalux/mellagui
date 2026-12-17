#ifndef MELLAGUI_CCTVCAST_H
#define MELLAGUI_CCTVCAST_H

/*
 * A network camera's picture on a TV of the home network (Google Cast, tvcast.h). A TV cannot ask a camera for anything (DVRIP), so this computer
 * takes the camera's small stream, has ffmpeg make an HLS stream of it (H.264, 12 pictures a second, a second a segment, the camera's sound as AAC when it sends any) and serves that
 * over HTTP while it is shown: on port CCTV_CAST_PORT ($MELLAGUI_CCTV_CAST_PORT), under a random name, to the chosen TV's address only. A firewall
 * has to let the TV in there.
 *
 * It is a process of its own (`mellagui-cctv --cast CAMERA IP PORT TVNAME`): it says how it goes on its stdout, one line each - "playing", or
 * "error WHY" before it ends - and ends, stopping the TV, when its stdin is closed (the window closed), on SIGTERM and when the TV is done with it.
 */

#include "cctvrec.h"
#include "tvcast.h"

#define CCTV_CAST_PORT 8390

int cctv_cast_run(const struct cctv_target *camera, const struct tvcast_dev *tv, const char *ffmpeg);

#endif
