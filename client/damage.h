/*
 * damage.h - which rows of a picture changed (for wl_surface.damage).
 *
 * The compositor copies from the client's buffer, and (on the GPU) uploads, only what the damage names; a program that says "everything" at every
 * commit makes it copy and upload the whole window for a blinking cursor. A program that keeps the picture the compositor already has can find
 * the rows that differ with lm_damage_rows(). Rows are whole (full width): the compositor then copies them in one piece.
 */
#ifndef LM_DAMAGE_H
#define LM_DAMAGE_H

#include <stdint.h>
#include <string.h>

#define LM_DAMAGE_RUNS 8                                /* at most this many rectangles: the last takes all the rest */
#define LM_DAMAGE_GAP  16                               /* changed rows closer than this (buffer rows) are one rectangle */

/* The rows of `now` that differ from `old` (two pictures of w x h pixels, stride w): [y0[i], y1[i]) for i < the result, which is at most
 * LM_DAMAGE_RUNS; 0 = the same picture. y0 / y1 must have LM_DAMAGE_RUNS places. */
static inline int lm_damage_rows(const uint32_t *now, const uint32_t *old, int w, int h, int *y0, int *y1)
{
    size_t row_bytes = (size_t)w * 4;
    int n = 0;
    for (int y = 0; y < h; y++) {
        if (!memcmp(now + (size_t)y * (size_t)w, old + (size_t)y * (size_t)w, row_bytes))
            continue;
        if (n > 0 && (y - y1[n - 1] < LM_DAMAGE_GAP || n == LM_DAMAGE_RUNS)) {
            y1[n - 1] = y + 1;
        } else {
            y0[n] = y;
            y1[n] = y + 1;
            n++;
        }
    }
    return n;
}

#endif
