/* cctvwho.h - who is there: mellagui-cctv --whois CAMERA, a short-lived process of its own that the watcher starts when somebody comes. It looks at the
 * camera's BIG stream (the small one's faces are too small) until the faces say a name (cctvpeople.h) or the time is up, and writes one line:
 * the name, or "?" (faces seen, nobody known) or "-" (no face seen). Exit 0; 1 = it could not look; CCTV_WHO_REFUSED = the login was refused. */
#ifndef MELLAGUI_CCTVWHO_H
#define MELLAGUI_CCTVWHO_H

#include "cctvrec.h"

#define CCTV_WHO_MS 20000               /* how long it looks ($MELLAGUI_CCTV_WHO_MS) */
#define CCTV_WHO_FACES 14               /* so many faces without a name: nobody known */
#define CCTV_WHO_REFUSED 3

int cctv_who(const struct cctv_target *target, const char *people_dir, const char *ffmpeg);

#endif
