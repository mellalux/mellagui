/*
 * mailface - the three families a letter can ask for: the labels' own font (sans), a serif and a monospace one from the system.
 * mf_glyph() gives the same picture as lm_font_label_scaled() does (h = round(LM_FONT_H * scale), the baseline at the same place for the three);
 * a family that is not installed, or a character it lacks, is drawn with the labels' font. Owner: mailface.c.
 */
#ifndef MELLAGUI_MAILFACE_H
#define MELLAGUI_MAILFACE_H

#include <stdbool.h>
#include <stdint.h>

#include "font.h"

enum { MF_SANS, MF_SERIF, MF_MONO, MF_COUNT };

void mf_glyph(int face, uint32_t codepoint, double scale, bool bold, struct lm_font_glyph *out);   /* valid until the next call */
int mf_family(const char *css);                                 /* "Georgia, 'Times New Roman', serif" -> MF_SERIF */

#endif
