/* The name under an icon (the launcher, mellagui-desktop, the icon view of mellagui-files): at most two lines, broken only between words. */
#pragma once

#include "font.h"

#include <stdio.h>
#include <string.h>

/* How many bytes of `s` go on a line of `room` pixels: all of it, else up to the last word boundary that fits (after a
 * blank, a dash or an underscore, before a dot). 0: the first word alone is wider than the line. */
static inline int label_break(const char *s, int room)
{
    int len = (int)strlen(s), fit = lm_font_fit(s, room);
    if (fit >= len)
        return len;
    for (int i = fit; i > 0; i--)
        if (s[i] == ' ' || s[i] == '.' || s[i - 1] == ' ' || s[i - 1] == '-' || s[i - 1] == '_')
            return i;
    return 0;
}

/* `s` in one line of `room` pixels, ending in ".." when it does not fit. */
static inline void label_cut(const char *s, int room, char *out, size_t n)
{
    if (lm_font_fit(s, room) >= (int)strlen(s))
        snprintf(out, n, "%s", s);
    else
        snprintf(out, n, "%.*s..", lm_font_fit(s, room - lm_font_text_width("..")), s);
}

/* Fills the lines (`n` bytes each) and returns how many there are. A word is never split over two lines: one that is
 * wider than a line is cut with ".." and the next line starts with the word after it. */
static inline int label_wrap(const char *s, int room, char *first, char *second, size_t n)
{
    int cut = label_break(s, room);
    if (cut == (int)strlen(s)) {
        snprintf(first, n, "%s", s);
        return 1;
    }
    const char *rest = s + cut;
    if (cut > 0) {
        int end = cut;
        while (end > 0 && s[end - 1] == ' ')
            end--;
        snprintf(first, n, "%.*s", end, s);
    } else {
        label_cut(s, room, first, n);
        rest = s + strcspn(s + 1, " -_.") + 1;          /* past the long word */
        rest += strspn(rest, "-_");
    }
    while (*rest == ' ')
        rest++;
    if (!*rest)
        return 1;
    label_cut(rest, room, second, n);
    return 2;
}
