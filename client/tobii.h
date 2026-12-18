#ifndef MELLAGUI_TOBII_H
#define MELLAGUI_TOBII_H

/*
 * tobii - what a Tobii Eye Tracker 4C (USB 2104:0127) sees of the eyes, read straight through usbfs: no vendor service, no libusb.
 *
 * A thread of its own owns the device: it claims interface 0, opens the session, says hello, subscribes to the gaze stream and parses it; it looks for the
 * tracker again every two seconds when it is not there. The one thing written into the tracker is a display area, when it has lost its own (without one it
 * gives no gaze; restore_area() in tobii.c); no calibration, no firmware. The protocol was
 * worked out by others (github.com/Aetherall/tobiifree); this is code of our own.
 *
 * Access: /dev/bus/usb/BBB/DDD must be writable. `make install` does not do it: put this line into /etc/udev/rules.d/60-tobii.rules, then
 * `udevadm control --reload && udevadm trigger --attr-match=idVendor=2104`:
 *     SUBSYSTEM=="usb", ATTR{idVendor}=="2104", ATTR{idProduct}=="0127", MODE="0660", GROUP="plugdev", TAG+="uaccess"
 * Only one program at a time can have the tracker.
 *
 * $MELLAGUI_TOBII_REPLAY = a file instead of the device (the tests): records of [u32 LE length][the bytes of one bulk IN transfer], played again and again.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum tobii_status { TOBII_STARTING, TOBII_ABSENT, TOBII_NO_ACCESS, TOBII_BUSY, TOBII_SILENT, TOBII_STREAMING };

struct tobii_eye {
    bool seen;                  /* the tracker has found the eye */
    bool gaze;                  /* ... and can tell where it looks */
    double box[3];              /* its place in the volume the tracker can see, each 0..1: x (1 = the user's left), y (0 = top), z (0 = near) */
    double dist_mm;             /* along the tracker's axis */
    double x_mm, y_mm;          /* ... and across it: x to the right, y up */
    double hit_x_mm, hit_y_mm;  /* with `gaze`: where its ray meets the tracker's plane */
    double az, el;              /* with `gaze`: which way it looks, degrees to the right and up in the tracker's frame (not calibrated) */
    double pupil_mm;            /* 0 = not measured */
};

struct tobii_state {
    enum tobii_status status;
    struct tobii_eye eye[2];    /* the user's left, right */
    int hz;                     /* gaze frames in the last second */
};

/* Parse one gaze notification's payload into the eyes of `s` (false: not one). */
bool tobii_parse_gaze(const uint8_t *p, size_t n, struct tobii_state *s);

void tobii_start(void);
void tobii_stop(void);          /* ends the session (the infrared lights go out) and the thread */
struct tobii_state tobii_get(void);

#endif
