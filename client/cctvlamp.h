#ifndef MELLAGUI_CCTVLAMP_H
#define MELLAGUI_CCTVLAMP_H

/*
 * The camera's own lamp, on for a while: a thread with a session of its own sets "Camera.WhiteLight" WorkMode to KeepOpen and, when the time
 * given with cctv_lamp_keep has passed, puts back the mode there was. What there was is also written into a file (0600) before the lamp is touched
 * and removed when it is back, so that a lamp left on by a program that was killed is put back the next time.
 * A lamp that is on already is left alone, and so is one that somebody has switched otherwise meanwhile.
 */

#include <stdbool.h>

#include "cctvrec.h"

struct cctv_lamp;

/* On for `ms` from now; ms = 0: only put back what `state_file` says was there. NULL when no thread can be made. */
struct cctv_lamp *cctv_lamp_start(const struct cctv_target *target, const char *state_file, int ms);
/* On for `ms` from now. False when the thread has finished: start another one. */
bool cctv_lamp_keep(struct cctv_lamp *l, int ms);
/* Put back now. */
void cctv_lamp_off(struct cctv_lamp *l);
bool cctv_lamp_done(struct cctv_lamp *l);
/* What became of switching it on, told once: 1 = the camera took the order, -1 = it could not be switched on, 0 = nothing to tell (also when the
 * lamp was on already). Ask before cctv_lamp_free. */
int cctv_lamp_news(struct cctv_lamp *l);
/* Puts back, waits and frees. */
void cctv_lamp_free(struct cctv_lamp *l);

/* Between sunset and sunrise at this computer's place (smartsun.h); from 20 to 7 when that cannot be told. */
bool cctv_lamp_night(void);

#endif
