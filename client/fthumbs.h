/*
 * fthumbs.h - small copies of picture files for the file manager's icon view, made in a thread of their own (a big JPEG takes a moment) and
 * kept in memory (at most 64 MB; the ones not looked at for longest go first).
 *
 * The window's side: call fthumb_frame() at the start of a paint, then fthumb_get() for every picture that is visible. What was asked for in
 * the latest frame is made, in the order it was asked; what has scrolled away is not. While fthumb_busy() the loop should look often and
 * repaint when fthumb_fresh() says that a picture has arrived. All three are for ONE thread (the window's).
 */
#ifndef LM_FTHUMBS_H
#define LM_FTHUMBS_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#define FTHUMB_MAX_FILE (24 << 20)              /* a bigger file keeps its page icon */

void fthumb_frame(void);

/* The P x P straight ARGB picture of the file (`mtime` and `size` tell one version of it from another), or NULL: not made (yet), or the
 * file cannot be read as a picture. The pointer is good until the next fthumb_frame(). */
const uint32_t *fthumb_get(const char *path, time_t mtime, off_t size, int P);

bool fthumb_busy(void);
bool fthumb_fresh(void);                        /* true once for every batch of new pictures */
int fthumb_count(void);                         /* pictures held (tests) */

#endif
