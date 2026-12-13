#ifndef MELLAGUI_WLAREA_H
#define MELLAGUI_WLAREA_H

/*
 * A text area for the wlwin programs: UTF-8 text of many lines, wrapped to the width at blanks, a caret, typing, the usual keys, the clipboard, a click to put the
 * caret, scrolling that keeps the caret in view. The single line field is wltext.h; this is what a letter's body needs. (No selection yet: Ctrl+V pastes, Ctrl+C
 * copies the whole text, Ctrl+X cuts it all.)
 *
 *   struct wlarea a;  wlarea_init(&a);  wlarea_set(&a, "text");  ...  wlarea_free(&a);
 *   wlarea_key(&a, clip, ks, mods, width, visible_lines)     a key: true when the area took it (typing, Enter, BackSpace / Delete, arrows, Home / End, PageUp / PageDown,
 *                                                            Ctrl+Home / End, Ctrl+V / C / X)
 *   wlarea_click(&a, rel_x, rel_y, width)                    a click at a point of the text's box
 *   wlarea_wheel(&a, lines, width, visible_lines)            scroll
 *   wlarea_paint(&a, win, x, y, w, h, focus, fg, caret)      the text in the box, clipped
 *   wlarea_text(&a)                                          the text (NUL terminated)
 * Owner: wlarea.c.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wlclip;
struct wlwin;

struct wlarea_line {
    int off, len, next;                 /* the bytes shown, and where the next line starts (past a blank or a line end that was skipped) */
};

struct wlarea {
    char *text;
    size_t len, cap, cur;               /* bytes, room, the caret's byte */
    int top;                            /* the first line shown */
    int want_x;                         /* the column (pixels) Up / Down try to keep, -1 = the caret's own */
    struct wlarea_line *ln;
    int nln, lcap, lw;                  /* the lines made for width lw (0 = out of date) */
    size_t max;                         /* the most bytes the text may hold */
};

void wlarea_init(struct wlarea *a);
void wlarea_free(struct wlarea *a);
void wlarea_set(struct wlarea *a, const char *text);                       /* the caret goes to the end */
static inline const char *wlarea_text(const struct wlarea *a) { return a->text ? a->text : ""; }
bool wlarea_key(struct wlarea *a, struct wlclip *clip, uint32_t ks, uint32_t mods, int width, int visible);
void wlarea_click(struct wlarea *a, int rx, int ry, int width);
void wlarea_wheel(struct wlarea *a, int lines, int width, int visible);
void wlarea_paint(struct wlarea *a, struct wlwin *w, int x, int y, int bw, int bh, bool focus, uint32_t fg, uint32_t caret);
int wlarea_lines(struct wlarea *a, int width);                              /* how many lines the text takes at this width */

#endif
