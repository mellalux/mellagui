/*
 * img.h - image decoders for mellagui-view and the wallpaper: PNG (own inflate, all colour types and bit depths, no interlacing),
 * JPEG (jpeg.c: baseline and progressive, EXIF orientation) and binary PPM (P6). Transparent pixels are composited over a grey checkerboard, the result is opaque XRGB8888.
 */
#ifndef MELLAGUI_IMG_H
#define MELLAGUI_IMG_H

#include <stddef.h>
#include <stdint.h>

#define LM_IMG_MAX_PIXELS (64u * 1024u * 1024u)

struct lm_image {
    int w, h;
    uint32_t *px;                   /* w * h, malloc'd */
};

/* Both return 0, or -1 with a short message in err. */
int lm_jpeg_decode(const uint8_t *data, size_t len, struct lm_image *img, char *err, size_t errsz);   /* jpeg.c */
int lm_img_load(const char *path, struct lm_image *img, char *err, size_t errsz);
int lm_img_decode(const uint8_t *data, size_t len, struct lm_image *img, char *err, size_t errsz);   /* PNG, JPEG or P6 by content */
/* lm_img_decode with the transparency kept (ARGB, not premultiplied). */
int lm_img_decode_alpha(const uint8_t *data, size_t len, struct lm_image *img, char *err, size_t errsz);
/* Like lm_img_load, but pixels are ARGB (alpha in the top byte, colour not premultiplied): a PNG keeps its transparency, a JPEG / PPM is
 * opaque. For the dock's icons. */
int lm_img_load_alpha(const char *path, struct lm_image *img, char *err, size_t errsz);
void lm_img_free(struct lm_image *img);
/* Turns / mirrors a picture the way EXIF orientation 2..8 says (1 and others: nothing); for a picture that is not a JPEG file of its own (the small one
 * a camera stores in its EXIF block). 0, or -1 when out of memory (the picture is as it was). jpeg.c */
int lm_img_orient(struct lm_image *img, int orientation);

/* A raw deflate stream (no zlib or gzip wrapper) into exactly `outlen` bytes; 0 = ok. */
int lm_inflate_raw(const uint8_t *in, size_t inlen, uint8_t *out, size_t outlen);
/* The first up to `outcap` bytes of a raw deflate stream (stops when the buffer is full); returns the count, or -1 for a broken stream. */
long lm_inflate_prefix(const uint8_t *in, size_t inlen, uint8_t *out, size_t outcap);

#endif
