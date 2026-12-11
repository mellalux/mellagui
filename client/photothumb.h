/*
 * photothumb.h - the pictures of mellagui-photos, made by two threads of their own so that the window never waits for a big JPEG:
 *
 *  - small squares (PT_SIZE x PT_SIZE, the middle of the picture) for the grids. Kept on disk ($XDG_CACHE_HOME/mellagui/photos/thumbs/XX/HASH.jpg, the
 *    hash of the path, the time and the size: a changed file gets a new one) and in memory (the ones not looked at for longest go first). Until it is
 *    made, the small picture a camera stores in its EXIF block stands in for it (`final` false);
 *  - the big picture of the viewer, fitted into a size; the ones before and after are made ahead.
 *
 * The window's side (ONE thread), like fthumbs.h: pt_frame() at the start of a paint, pt_get() for every tile in view (what was asked for in the latest
 * frame is made, in the order it was asked); while pt_busy() the loop looks often and repaints when pt_fresh() says a picture arrived.
 */
#ifndef LM_PHOTOTHUMB_H
#define LM_PHOTOTHUMB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "img.h"

#define PT_SIZE 256

void pt_frame(void);
/* PT_SIZE x PT_SIZE XRGB, or NULL (not made yet, or not a picture: *failed). The pointer is good until the next pt_frame(). */
const uint32_t *pt_get(const char *path, int64_t mtime, int64_t size, bool *final, bool *failed);
/* The big picture fitted into maxw x maxh (never made bigger than it is), or NULL until it is made. `ahead`: only make it (the next one). */
const struct lm_image *pt_big(const char *path, int64_t mtime, int64_t size, int maxw, int maxh, bool ahead, bool *failed);
bool pt_busy(void);
bool pt_fresh(void);                    /* true once for every batch of new pictures */
int pt_made(void);                      /* squares made from a whole picture since the start (tests) */
int pt_from_disk(void);                 /* squares read from the disk cache (tests) */

/* For other threads (the faces): a picture that was decoded anyway becomes the square on disk, when there is none. */
void pt_store(const char *path, int64_t mtime, int64_t size, const struct lm_image *img);
void pt_cache_path(const char *path, int64_t mtime, int64_t size, char *out, size_t n);
uint64_t pt_hash(const char *path, int64_t mtime, int64_t size);

/* Helpers (any thread). */
bool pt_square(const struct lm_image *src, int size, uint32_t *out);      /* the middle square, averaged down (or up) to size x size */
bool pt_fit(const struct lm_image *src, int maxw, int maxh, struct lm_image *out);     /* a copy, averaged down to fit; out->px malloc'd */
/* The small picture of the file's EXIF block, turned the right way; false when there is none. */
bool pt_exif_thumb(const char *path, struct lm_image *out);
bool pt_save_jpeg(const char *path, const uint32_t *px, int w, int h, int quality);   /* through a .new file */
void pt_mkdirs(const char *dir);

#endif
