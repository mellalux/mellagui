#ifndef MELLAGUI_CCTVFIND_H
#define MELLAGUI_CCTVFIND_H

/*
 * Two things the window does before a camera is in the list, each in a thread of its own so that the window never waits:
 *
 * a TRY of a login - exactly ONE, when it is asked for (cameras lock accounts after a few wrong ones);
 *
 * a LOOK over the local network for addresses where the camera port (34567) answers. Nothing is logged into and nothing is sent: a connection is opened
 * and closed. Only private IPv4 networks of this computer, at most 254 addresses of each (the /24 around its own). $MELLAGUI_CCTV_SCAN =
 * "ADDRESS/BITS[:PORT]" (BITS 24..32) says where to look instead (the tests).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cctvconf.h"

struct cctv_try;

struct cctv_try *cctv_try_start(const struct cctv_entry *e);
/* True when it is over: *good = the camera let us in; `msg` says how it went. */
bool cctv_try_done(struct cctv_try *t, bool *good, char *msg, size_t cap);
/* Gives it up (when it still runs) and frees it. */
void cctv_try_free(struct cctv_try *t);

#define CCTV_FOUND_MAX 64

struct cctv_scan;

struct cctv_scan_status {
    bool done;
    int n;
    char host[CCTV_FOUND_MAX][16];      /* in the order of the addresses */
    int port;                           /* the port that was looked at */
    char msg[160];                      /* why nothing could be looked at ("" = it could) */
    unsigned serial;                    /* goes up with every change */
};

struct cctv_scan *cctv_scan_start(void);
void cctv_scan_status(struct cctv_scan *s, struct cctv_scan_status *out);
void cctv_scan_free(struct cctv_scan *s);

#endif
