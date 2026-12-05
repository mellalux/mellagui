/*
 * termpanel.h - a terminal inside a program's own window (the file manager's panel under its panes): one shell on termcore.h, drawn through
 * wlwin, with scrollback, mouse selection and a title strip. The program decides where it is, when it has the keyboard, and moves the text to
 * and from the clipboard.
 *
 * Following a folder: tp_follow() says which folder the program shows; tp_tick() takes the shell there by TYPING a `cd` - so only when the
 * shell itself is in the foreground (no program running in it) and nothing has been typed on its line since the last Enter or Ctrl+C. The line
 * is cleared first (Ctrl+E Ctrl+U) and the command starts with a space (kept out of the history of shells that do that). A folder whose name
 * holds control characters or is not UTF-8 is never typed.
 */
#ifndef LM_TERMPANEL_H
#define LM_TERMPANEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "wlwin.h"

#define TP_HEAD 20                      /* the height of the title strip */

struct termpanel;

enum { TP_OUT, TP_TITLE, TP_CLOSE, TP_GRID, TP_BAR };       /* what is at a point (tp_hit) */

struct termpanel *tp_new(void);

bool tp_running(const struct termpanel *p);
bool tp_start(struct termpanel *p, const char *dir);        /* a shell in `dir` (NULL: where we are) unless one runs already */
void tp_stop(struct termpanel *p);                          /* hangs the shell up */
int tp_fd(const struct termpanel *p);                       /* what to wait on, -1 without a shell */
/* Takes what the shell has printed; *changed when the picture did. False: the shell has ended (it is stopped). */
bool tp_read(struct termpanel *p, bool *changed);

/* Where the panel is (logical pixels): the title strip and the grid under it. The grid follows (the shell is told its size). */
void tp_place(struct termpanel *p, int x, int y, int w, int h);
void tp_paint(struct termpanel *p, struct wlwin *w, bool focused);
void tp_set_zoom(struct termpanel *p, int percent);         /* the size of the text */
int tp_zoom(const struct termpanel *p);

/* A key (linux code, LM_MOD_* bits) to the shell; Shift+PageUp / PageDown / Home / End move in the scrollback. True: repaint. */
bool tp_key(struct termpanel *p, uint32_t code, uint32_t mods);
void tp_paste(struct termpanel *p, const char *text, size_t len);
char *tp_selection(const struct termpanel *p);              /* malloc'd, NULL without one */
bool tp_has_selection(const struct termpanel *p);

int tp_hit(const struct termpanel *p, int x, int y);
/* The left button on the grid or the scroll bar went down / the pointer moved / it went up. tp_release gives the selected text (malloc'd) when
 * a selection was made. */
void tp_press(struct termpanel *p, int x, int y);
void tp_motion(struct termpanel *p, int x, int y);
char *tp_release(struct termpanel *p);
bool tp_dragging(const struct termpanel *p);
void tp_wheel(struct termpanel *p, double travel, int x, int y, uint32_t mods);

void tp_follow(struct termpanel *p, const char *dir);       /* the program shows `dir` now */
/* Call often. True while a `cd` is waiting for its moment (look again soon). */
bool tp_tick(struct termpanel *p, int64_t now_ms);

void tp_dump(const struct termpanel *p, FILE *f);           /* for the tests: place, grid, shell, the lines on the screen */

#endif
