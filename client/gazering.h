#ifndef MELLAGUI_GAZERING_H
#define MELLAGUI_GAZERING_H

/*
 * gazering - the drop of water on the desktop that goes where the eyes look. The Eyes card (mellagui-gadget eyes) reads the tracker once (tobii.h) and
 * hands each look here; the compositor paints (settings key `gaze`). Without a saved calibration, or when asked, nine dots are looked at first; the fit
 * is kept in $XDG_CONFIG_HOME/mellagui/gaze.conf. Nothing here waits: gaze_tick() is called some thirty times a second.
 */
#include <stdbool.h>

#include "tobii.h"

#define GAZE_TERMS 6
#define GAZE_DOTS 9
#define GAZE_SAMPLES 100

enum gaze_stage { GAZE_OFF, GAZE_WAIT, GAZE_CAL, GAZE_ON };

struct gaze {
    enum gaze_stage stage;
    void (*send)(void *data, const char *key, const char *value);       /* a setting to the compositor */
    void *data;
    bool recal;
    double kx[GAZE_TERMS], ky[GAZE_TERMS];
    double since, x, y, seen, said;
    double on_at;                                                       /* since when the eyes rest on the dot (0 = not yet) */
    int from;                                                           /* this dot: the first sample since the eyes came to rest on it */
    int looks, eyes;                                                    /* this dot: looks taken, and of them with an eye seen (m: with a gaze) */
    int dot, n, m;                                                      /* calibration: the dot shown (-1 = the first, not measured), dots done, samples */
    double f[GAZE_DOTS][GAZE_TERMS], wx[GAZE_DOTS], wy[GAZE_DOTS], sx[GAZE_SAMPLES], sy[GAZE_SAMPLES];
};

void gaze_start(struct gaze *g, bool calibrate, double now);            /* now: seconds, monotonic */
void gaze_stop(struct gaze *g);
bool gaze_calibrated(void);                                            /* there is a saved calibration */
void gaze_tick(struct gaze *g, const struct tobii_state *s, double now);

#endif
