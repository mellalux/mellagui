/*
 * tvlogo.h - the logos of mellagui-tv's channels: fetched by curl (client/tvlist.c's tvfetch, a few at a time and only those painted lately), kept on
 * disk (one file a logo, named by a hash of its address), decoded by img.c (PNG, JPEG, GIF, WebP, ICO, BMP, SVG ...) and made to fit a box.
 *
 * Nothing waits: tvlogo_get answers at once (a logo on disk is decoded then and there, one that is not is queued), tvlogo_poll starts and reaps the
 * fetches. A logo that cannot be had is remembered as an empty file for a day; a logo is fetched again after 60 days.
 */
#ifndef MELLAGUI_TVLOGO_H
#define MELLAGUI_TVLOGO_H

#include <stdbool.h>
#include <stdint.h>

struct tvlogo;

struct tvlogo_pic {
    const uint32_t *px;             /* straight ARGB, w * h, owned by the cache (good until the next tvlogo_get of another size or tvlogo_free) */
    int w, h;
    bool light;                     /* a light logo on a see-through ground: it wants a dark tile under it (a dark or opaque one a light tile) */
};

/* `dir` is made if it is not there; NULL = $XDG_CACHE_HOME/mellagui/tv/logos. */
struct tvlogo *tvlogo_new(const char *dir);
void tvlogo_free(struct tvlogo *t);
/* The logo of `url` (http(s), or the path of a local file) fitted into bw x bh pixels with its shape kept; false when there is none (yet).
 * A logo that is neither in memory nor on disk is queued to be fetched; a queued one not asked for again within 5 s is let go. */
bool tvlogo_get(struct tvlogo *t, const char *url, int bw, int bh, int64_t now_ms, struct tvlogo_pic *out);
/* Starts queued fetches (the newest asked first, TVLOGO_FETCHES at a time) and reaps the done ones; true when a logo came (or will never come):
 * what shows logos should be painted again. */
bool tvlogo_poll(struct tvlogo *t, int64_t now_ms);
/* Fetches run or wait: poll again soon. */
bool tvlogo_busy(const struct tvlogo *t);
/* Counts every logo that arrived (for a cache of what was painted). */
unsigned tvlogo_gen(const struct tvlogo *t);

#define TVLOGO_FETCHES 4

/* Fits a straight ARGB picture into at most bw x bh keeping its shape: area average when smaller, bilinear when larger (both over premultiplied
 * colours, so a see-through edge does not go dark). dst holds bw * bh; *dw x *dh is what was made. */
void tvlogo_fit(const uint32_t *src, int sw, int sh, int bw, int bh, uint32_t *dst, int *dw, int *dh);
/* A light picture on a see-through ground (most of its seen pixels light, and a part of it see-through). */
bool tvlogo_is_light(const uint32_t *px, int w, int h);

#endif
