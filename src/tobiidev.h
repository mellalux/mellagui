#ifndef LM_TOBIIDEV_H
#define LM_TOBIIDEV_H

#include <stdbool.h>
#include <stddef.h>

/* Is a Tobii Eye Tracker 4C plugged in? Only sysfs is read, the device is not opened. $MELLAGUI_TOBII_SYSFS = another folder of USB devices,
 * $MELLAGUI_TOBII_REPLAY (tobii.h: a made-up stream) counts as a tracker. */
bool lm_tobii_find(char *path, size_t cap);      /* its /dev/bus/usb/BBB/DDD */
bool lm_tobii_present(void);                     /* the same without the path, the answer is kept for 2 s */

#endif
