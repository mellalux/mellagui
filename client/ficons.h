/*
 * ficons.h - the pictures of files and folders (the desktop's icons and the file manager's icon view): drawn by arithmetic into a P x P buffer
 * of straight ARGB (put on a window with wlwin_blit_px_over), so they are sharp at any size. The buffer must be cleared before.
 */
#ifndef LM_FICONS_H
#define LM_FICONS_H

#include <stdbool.h>
#include <stdint.h>

#include "img.h"

enum fic { FIC_IMAGE, FIC_VIDEO, FIC_AUDIO, FIC_ARCHIVE, FIC_PDF, FIC_CODE, FIC_TEXT, FIC_OTHER };

/* The colour of the band of a page icon. */
uint32_t ficon_colour(enum fic kind);

/* A folder in the colour `base`; base 0 = the yellow one of the desktop. */
void ficon_folder(uint32_t *buf, int P, uint32_t base);

/* A sheet of paper with a folded corner and a band of `colour` (the program writes the letters of the file's extension on the band, centred at
 * 0.5 P, from about 0.585 P down). */
void ficon_page(uint32_t *buf, int P, uint32_t colour, bool broken);

/* A picture's own small copy on a white card; `img` is straight ARGB (lm_img_load_alpha). */
void ficon_thumb(uint32_t *buf, int P, const struct lm_image *img);

/* The picture `src` (straight ARGB, sw x sh) laid into the box (ox, oy, bw, bh) of the icon, by averaging when it is shrunk. */
void ficon_blit_scaled(uint32_t *buf, int P, const uint32_t *src, int sw, int sh, int ox, int oy, int bw, int bh);

/* A pixel of straight ARGB laid over what is in the picture. */
void ficon_put_px(uint32_t *buf, int P, int x, int y, uint32_t rgb, double alpha);

#endif
