/*
 * termcore.h - a terminal without a window: the screen and its scrollback, the xterm-compatible parser, the pty with the shell on it, what the
 * keys send, the selection's text, and the picture of the grid. mellagui-term puts it into windows with tabs; the file manager into a panel
 * under its panes (termpanel.h).
 *
 * A program is a `struct term` (what is on the screen; plain data apart from the line pointers, mellagui-term hands it to another window as it
 * is) and a `struct term_io` (the pty and what belongs to the program on its other side). term_feed() takes the program's output: replies go to
 * io->pty, a title (OSC 0 / 2) to io->title. Colours: lm_theme.
 */
#ifndef LM_TERMCORE_H
#define LM_TERMCORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define SCROLLBACK 1000
enum {
    ATTR_BOLD = 1, ATTR_UNDERLINE = 2, ATTR_REVERSE = 4, ATTR_DIM = 8, ATTR_ITALIC = 16,
    ATTR_WIDE = 32, ATTR_CONT = 64,         /* the left and the right cell of a character two cells wide */
};

struct cell {
    uint32_t cp;
    uint32_t fg, bg;
    uint8_t attr;
};

struct line {
    struct cell *cells;     /* cols entries (width at creation time) */
    int cols;
    bool wrapped;
};

enum pstate { P_GROUND, P_ESC, P_CSI, P_OSC, P_OSC_ESC, P_DCS, P_ESC_SKIP };

struct term {
    /* screen */
    int cols, rows;
    struct line *scr;           /* rows lines, active screen */
    struct line *main_scr, *alt_scr;
    bool alt_active;
    struct line *sb;            /* scrollback ring */
    int sb_count, sb_head;
    int view_off;               /* lines scrolled back (0 = live) */
    int cx, cy;
    bool wrap_pending;
    int top, bot;               /* scroll region, inclusive */
    uint32_t fg, bg;
    uint8_t attr;
    int saved_cx, saved_cy;
    uint32_t saved_fg, saved_bg;
    uint8_t saved_attr;
    bool autowrap, cursor_visible, app_cursor, bracketed, origin, insert;
    bool tabs[1024];
    /* parser */
    enum pstate ps;
    int params[32];
    int nparams;
    char priv_marker;
    char inter;
    char osc[512];
    int osc_len;
    uint32_t utf_cp;
    int utf_need;
    /* selection */
    bool sel_active, sel_dragging;
    int sel_x0, sel_y0, sel_x1, sel_y1;     /* absolute rows (scrollback aware) are kept view-relative */
};

#define KBD_DEPTH 8
enum { MOUSE_1000 = 1, MOUSE_1002 = 2, MOUSE_1003 = 4, MOUSE_SGR = 8, MOUSE_ON = MOUSE_1000 | MOUSE_1002 | MOUSE_1003 };
struct term_modes {
    uint8_t mouse;              /* mouse reporting (MOUSE_*) */
    uint8_t kbd[2][KBD_DEPTH], kbd_n[2];        /* the keyboard protocol's flag stack of the main and the other screen */
    pid_t pgrp;                 /* the foreground process group that asked: the modes go when it is gone (it crashed) */
};

struct term_io {
    int pty;
    struct term_modes m;        /* what the program asked for */
    uint32_t last_cp;           /* the last character printed (CSI b repeats it) */
    bool zwj;                   /* the last thing was a zero width joiner: the next emoji belongs to the one before */
    void (*title)(struct term_io *io, const char *s);   /* the program set its title (may be NULL) */
};

bool term_init(struct term *t, int cols, int rows);      /* false: no memory, nothing is allocated */
void term_free(struct term *t);
void term_resize(struct term *t, int cols, int rows);
void term_feed(struct term *t, struct term_io *io, const unsigned char *buf, size_t n);
void term_modes_check(struct term_io *io);              /* before looking at io->m: the modes of a program that died are dropped */

int term_spawn(const char *name, int cols, int rows, char *const *argv, const char *cwd, pid_t *child);
void term_write(int pty, const void *buf, size_t n);    /* all of it (waits for room) */

/* Keys: a key code (linux/input-event-codes.h) with LM_MOD_* bits. term_view_key: Shift+PageUp / PageDown / Home / End move in the scrollback
 * (true: it was one of those). term_key: what the key sends to the program; TERM_KEY_SENT when something went, TERM_KEY_REDRAW when the view
 * came back to the live screen or the selection went. */
enum { TERM_KEY_SENT = 1, TERM_KEY_REDRAW = 2 };
bool term_view_key(struct term *t, uint32_t code, uint32_t mods);
int term_key(struct term *t, struct term_io *io, uint32_t code, uint32_t mods);
void term_paste(const struct term *t, int pty, const char *buf, size_t len);   /* bracketed when the program asked for it */
/* The wheel for a program that watches the mouse (io->m.mouse): one report per 15 units of travel at the cell (col, row); *acc keeps the rest. */
void term_wheel(struct term_io *io, double *acc, double travel, int col, int row, uint32_t mods);

const struct cell *term_cell_at_view(const struct term *t, int row, int col);   /* with the view scrolled back; NULL: nothing there */
bool term_selected(const struct term *t, int row, int col);
char *term_selection_text(const struct term *t);        /* malloc'd; NULL without a selection */
/* The grid, cells of cell_w x cell_h pixels, its top left at (left, top) of an XRGB buffer with `stride` pixels a row (which must be big enough). */
void term_paint(const struct term *t, uint32_t *px, size_t stride, int left, int top, int cell_w, int cell_h, bool focused);

/*
 * Colours. A cell keeps the default colours and the 16 ANSI colours as what they ARE (TERM_FG, TERM_BG, TERM_ANSI | n), not as RGB, so a new
 * colour scheme recolours what is already on the screen and in the scrollback; the 256 colour cube and 24 bit colours are RGB (top byte 0).
 * term_rgb gives the RGB of one with the scheme in `term_scheme` (NULL = the desktop's theme: background, text-soft and the built-in ANSI 16).
 */
#define TERM_FG 0x01000000u
#define TERM_BG 0x02000000u
#define TERM_ANSI 0x04000000u

struct term_scheme {
    const char *name;               /* what the menu shows */
    const char *id;                 /* what terminal.conf keeps */
    uint32_t fg, bg, cursor;        /* cursor 0 = the reverse of the cell, as without a scheme */
    uint32_t ansi[16];
    bool light;                     /* a light background: the window around it takes the light look */
};

extern const struct term_scheme *term_scheme;
extern const struct term_scheme term_schemes[];
extern const int term_scheme_count;
uint32_t term_rgb(uint32_t c);
/* The scheme of that id, NULL when there is none (also for "desktop"). */
const struct term_scheme *term_scheme_find(const char *id);

#endif
