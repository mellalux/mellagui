#ifndef MELLAGUI_WLWIN_H
#define MELLAGUI_WLWIN_H

/*
 * One software-drawn xdg-toplevel window on top of wlc, shared by the small
 * single-window clients (mellagui-calc, mellagui-run, mellagui-settings): registry
 * binding, xdg-shell boilerplate, a single wl_shm buffer that is redrawn on
 * request, keymap/modifier tracking and a few pixel-drawing helpers.
 *
 * Usage: fill in `ops`, call wlwin_connect(), look at the bound globals
 * (and any extra ones from ops->global), call wlwin_open(), then loop on
 * wlwin_step(). Ask for a repaint by setting `redraw`; ops->paint draws into
 * `pixels` (bw x bh, XRGB8888) with the helpers below.
 *
 * mellagui-term does not use this: it double-buffers and has its own protocol needs.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wlc.h"
#include "wlwatch.h"

struct wlwin;

struct wlwin_ops {
    /* Required: draw the whole window (pixels, bw, bh are valid). */
    void (*paint)(struct wlwin *w);
    /* Optional: a registry global the library does not know (bind it with wlc_bind(w->c, w->registry, ...)). */
    void (*global)(struct wlwin *w, uint32_t name, const char *iface, uint32_t version);
    /* Optional: when set, a wl_pointer / wl_keyboard is created and its events forwarded as they are
     * (the library has already handled wl_keyboard.keymap and .modifiers: see `mods`). */
    void (*pointer)(struct wlwin *w, uint32_t op, const union lm_arg *args);
    void (*keyboard)(struct wlwin *w, uint32_t op, const union lm_arg *args);
    /* Optional: the compositor asked the window to close. Return false to keep it open (unsaved work); default: close. */
    bool (*close)(struct wlwin *w);
    /* Optional: the menu of wlwin_menu() was answered: the entry chosen, or -1 when it closed without a choice. */
    void (*menu)(struct wlwin *w, int index);
    /* Optional: the pointer lock asked for with wlwin_lock_pointer began (true) or ended (false: the window lost the focus, Alt+Tab, a dialog of the
     * shell ...; a lock that was asked for comes back by itself when the conditions do). */
    void (*lock)(struct wlwin *w, bool locked);
    /* Optional: the pointer moved by (dx, dy) logical pixels. Sent while a lock was asked for (wlwin_lock_pointer), also while the lock is not active;
     * while it is active this is the only motion there is (the pointer stays where it was, there are no wl_pointer motion events). */
    void (*relative)(struct wlwin *w, double dx, double dy);
    /* Optional: mellagui_menu_v1 `ledges` (only mellagui-tom is sent them). */
    void (*ledges)(struct wlwin *w, const char *list);
    /* Optional: mellagui_menu_v1 `held` (only mellagui-tom is sent it). */
    void (*held)(struct wlwin *w, bool on, int x, int y);
    /* Optional: mellagui_menu_v1 `grip` (only mellagui-tom): how the hold that begins takes him, 0 the scruff, 1 the tail. */
    void (*grip)(struct wlwin *w, int how);
    /* Optional: mellagui_menu_v1 `mail` (only mellagui-tom): he carries a letter (0xRRGGBB, its seal) or no longer (-1). */
    void (*mail)(struct wlwin *w, int rgb);
    /* Optional: mellagui_menu_v1 `mood` and `ball` (only mellagui-tom). */
    void (*mood)(struct wlwin *w, int kind, int id);
    void (*ball)(struct wlwin *w, int x, int z);
    /* Optional: mellagui_menu_v1 `pointer` (only mellagui-tom is sent it). */
    void (*pet_pointer)(struct wlwin *w, int x, int y, bool over);
    /* Optional: mellagui_menu_v1 `crowd` (the cats for a mouse, the mice for a cat) and `caught` (only mellagui-tom). */
    void (*crowd)(struct wlwin *w, const char *list);
    void (*caught)(struct wlwin *w, int count);
    /* Optional: what the folder named in wlwin_watch_dir holds changed (a burst of changes is one call). Read the folder again and set `redraw`. */
    void (*watch)(struct wlwin *w);
    /* Optional: the compositor's theme or sizes changed (mellagui_menu_v1 `look`) and lm_theme / lm_metrics have been read again; the window is
     * painted anew by itself. Only a program that keeps colours or sizes in its own variables (a picture made once ...) needs this. */
    void (*look)(struct wlwin *w);
};

/* CARD WINDOWS: a part of the picture (a dialog card, a panel) that is a window of its own, so it can be dragged anywhere on the screen. The program
 * goes on drawing it from its paint and hit-testing it in the window's coordinates: see wlwin_pane_begin. */
enum { WLPANE_CARD, WLPANE_TOOL, WLPANE_SIDE, WLPANE_N };

struct wlpane {
    struct wlwin *win;
    bool used;                      /* painted in the picture being made */
    bool modal;                     /* the window behind it does not take clicks where it was first drawn */
    bool configured, busy, dirty;
    uint32_t surface, xsurface, toplevel, buffer;
    int x, y, w, h, r;              /* where its contents are drawn and hit (the window's coordinates), and the corner radius */
    int at_x, at_y;                 /* the place asked of the compositor (window pixels) */
    int sw, sh, scale;              /* size of `img` in buffer pixels */
    uint32_t *img, *last;           /* the picture being painted, and the one for the compositor (premultiplied ARGB) */
    bool through_set;               /* the surface was told to let the pointer through (wlwin_pane_through) */
    size_t cap;
};

struct wlwin {
    struct wlc *c;
    const struct wlwin_ops *ops;
    void *data;                     /* for the ops callbacks */
    uint32_t registry, compositor, shm, wm_base, seat, pointer, keyboard, menu;       /* menu: mellagui_menu_v1, 0 without it */
    uint32_t pconstraints, relmgr, lockobj, relobj;          /* zwp_pointer_constraints_v1, zwp_relative_pointer_manager_v1 (0 without them), the locked pointer and the relative pointer of wlwin_lock_pointer */
    bool pane_through[WLPANE_N];    /* wlwin_pane_through(): what is wanted of each pane */
    bool locked;                    /* the pointer lock is active right now (the compositor said `locked`) */
    uint32_t surface, xsurface, toplevel, pool, buffer;
    int w, h;                       /* size the compositor asked for (clamped to the minimum) */
    int bw, bh;                     /* the window's drawing area in LOGICAL pixels (what a program lays out in) */
    int inx;                        /* wlwin_set_inset(): the width of a rail at the left; bw is smaller by it, drawing is shifted right and pointer x left by it */
    double rpx, rpy;                /* the pointer in WINDOW pixels (not shifted by the inset), for a program's own rail */
    int pw, ph;                     /* size of `pixels`: bw * scale x bh * scale (= bw x bh unless the program asked for wlwin_hidpi) */
    int scale;                      /* the buffer's scale factor: 1, or the largest wl_output scale for a hidpi window */
    bool hidpi;                     /* wlwin_hidpi() was called: the program draws only through the wlwin_* calls */
    bool argb;                      /* wlwin_argb() was called: the buffer has an alpha channel (transparent corners); it is cleared before every paint */
    uint32_t out_id[8];             /* the wl_outputs bound, and the scale each announced */
    int out_scale[8], nout;
    int out_mode_w, out_mode_h;     /* the mode of the first output announced, in device pixels (0 until it is told) */
    uint32_t *pixels;
    struct wlwatch watch[2];        /* [0]: the program's folder (wlwin_watch_dir -> ops->watch), [1]: the Open / Save as list's (wlwin_watch_frame, wlpicker.h) */
    unsigned watch_hit;             /* bit 1: the folder of watch[1] changed and the list has not read it again yet */
    bool watch_seen;                /* wlwin_watch_frame was called while the picture was being painted */
    bool pointer_in;                /* the pointer is over the window */
    struct {                        /* set by a part of the program while it paints (the file list of a card), forgotten at the next picture: */
        void (*paint)(struct wlwin *w, void *arg);      /* drawn after ops->paint, on top of what it painted (in the card's window if one is open) */
        int (*tick)(void *arg);                         /* -1: nothing is awaited, 0: paint again now, else: ask again in this many ms */
        void *arg;
        int inx, iny;                                   /* the inset `paint` draws with */
    } over;
    uint32_t *last;                 /* the picture the compositor has (a copy of what was committed last), NULL: none yet; damage.h */
    size_t last_size;               /* its size in bytes (= map_size when it is valid) */
    size_t map_size;
    bool configured, running, buffer_busy, redraw;
    uint32_t mods;                  /* LM_MOD_* bits, from wl_keyboard.modifiers */
    int def_w, def_h, min_w, min_h;
    bool fixed_size;                /* maximized or fullscreen: the compositor decides the size, a program must not grow the window */
    bool want_fullscreen;           /* set before wlwin_open: the toplevel asks for full screen before its first commit */
    double zoom;                    /* the content's scale (wlwin_set_zoom; 0 or 1 = none): bw x bh is the window size divided by it */
    const char *name;               /* program name for messages, e.g. "mellagui-calc" */
    uint32_t cur_surface;           /* wlwin_cursor(): the cursor's own surface, the serial of the last pointer enter, the hotspot, and whether one is set */
    uint32_t cur_serial;
    int cur_hx, cur_hy;
    bool cur_set;
    uint32_t *cur_px;               /* the cursor's picture, premultiplied: it is put on the surface again at every enter (the compositor empties the surface when the pointer leaves) */
    int cur_w, cur_h;
    int card_dx, card_dy;           /* wlcard.h: how far the user moved the dialog card from the middle of the window; back to 0 when no card was painted */
    bool card_shown;                /* a card was painted since the last paint began (when not, the offset is forgotten: the next card opens in the middle) */
    bool card_drag;                 /* the card is being dragged by its title */
    const char *title_key;          /* see wlwin_open */
    char title_own[128];            /* (the title given to wlwin_open, English: what title_key points at unless the program says otherwise) */
    double card_gx, card_gy;        /* where the pointer took hold of it, from the card's corner */
    uint32_t menu_ver;              /* the bound version of mellagui_menu_v1 (2: card windows can be placed) */
    char app_id[56];
    struct wlpane pane[WLPANE_N];
    int cur_pane, on_pane;          /* the one being painted and the one the pointer is on (-1 = the window itself) */
    bool no_panes;                  /* set by a program whose cards stay inside its window (the desktop) */
    int iny;                        /* (while a pane is painted: the y its picture starts at, negated; inx likewise) */
    uint32_t *main_px;              /* (and the window's own drawing target, put aside) */
    int main_pw, main_ph, main_inx, main_iny;
    uint32_t button_serial;         /* of the last button press: a pane is carried with it */
    bool card_float;                /* set by a program while it draws a card that floats: the window stays in use, and the card keeps the place it was carried to */
};

/*
 * Connect, fetch the registry and bind compositor/shm/xdg_wm_base/wl_seat (plus whatever ops->global binds),
 * then wait for it with one roundtrip. Returns 0, or -1 (the error is on stderr) when the connection fails.
 * The caller may roundtrip again (e.g. for a value burst after binding a private global).
 */
int wlwin_connect(struct wlwin *w, const char *name, const struct wlwin_ops *ops, void *data);

/* Create the surface and the toplevel (title, app id, default and minimum size). Returns 0, or -1 with a message
 * when wl_compositor / wl_shm / xdg_wm_base are missing. */
/* (`title` is shown translated and follows a change of language; a program that makes its title later uses wlwin_set_title.) */
int wlwin_open(struct wlwin *w, const char *title, const char *app_id, int def_w, int def_h, int min_w, int min_h);

/* A title the program made itself (with a file's name ...), shown as it is: after a change of language it is the program that
 * makes it again, in its `look`. */
void wlwin_set_title(struct wlwin *w, const char *title);

/* One loop iteration: repaint if requested and possible, then wait up to timeout_ms (-1 = block) for events.
 * Returns false once the window should end (closed, or the connection died). */
bool wlwin_step(struct wlwin *w, int timeout_ms);

/* The same, waking also when `fd` has something to read (or has hung up): a program with a pty or a pipe besides its window. The caller reads it
 * (non-blocking). */
bool wlwin_step_fd(struct wlwin *w, int timeout_ms, int fd);

/* Watch a folder (NULL or "" stops): ops->watch is called once after a burst of changes in it (not in the folders below it). One folder; call again with
 * another to move the watch. A program with a poll of its own adds wlwin_watch_fd(w, 0) to it and takes wlwin_watch_timeout into its timeout. */
void wlwin_watch_dir(struct wlwin *w, const char *dir);
/* For a list that shows a folder only while it is painted (wlpicker.h): call it from the paint with the folder shown. The watch ends by itself with the
 * first picture that does not call it. wlwin_watch_hit() says (once) that the folder changed since the list was read: read it again. */
void wlwin_watch_frame(struct wlwin *w, const char *dir);
bool wlwin_watch_hit(struct wlwin *w);
int wlwin_watch_fd(const struct wlwin *w, int slot);               /* the descriptor of watch `slot` (0: wlwin_watch_dir, 1: the list), -1 when it is off */
int wlwin_watch_timeout(struct wlwin *w, int timeout_ms);    /* timeout_ms, or less when the end of a burst or `over.tick` is due sooner (-1 = for ever) */

void wlwin_destroy(struct wlwin *w);

/*
 * HiDPI. A program that calls this once (at the start of main) draws on a screen with a scale of 2 or more into a buffer
 * that many times as big, so its text and buttons are as sharp as the shell's: `bw` x `bh` stay the LOGICAL size
 * every layout counts in, and the wlwin_* drawing calls take logical coordinates and do the multiplying. Such a program
 * must NOT touch `pixels` itself (its stride is `pw`, its size `pw` x `ph`): it uses wlwin_round_fill / wlwin_dim /
 * wlwin_blit below. Without the call the buffer is bw x bh and the compositor enlarges it (soft, but nothing breaks).
 */
void wlwin_hidpi(void);                                  /* call it first in main(): it is a property of the program, every window it opens is hidpi */
/* A program that calls this (first in main) draws into a premultiplied ARGB buffer, cleared to transparent before every paint; wlwin_fill and
 * wlwin_round_fill keep the alpha right (a card with rounded corners over the desktop). */
void wlwin_argb(void);
/* Reads [theme] and [windows] again (what mellagui_menu_v1 `look` does before ops->look); a program with a loop of its own calls it on that event.
 * The same generation twice reads once. */
void wlwin_reload_look(uint32_t generation);
/* Ask the compositor to move / resize the window with the pointer that has the button down (the serial of the button event). `edges` are
 * LM_EDGE_* bits of xdg_toplevel.resize_edge (1 top, 2 bottom, 4 left, 8 right: LM_EDGE_*). */
/* The window takes no pointer input at all (an empty input region): what is under it gets the clicks. Applied with the next commit. */
void wlwin_input_through(struct wlwin *w);
/* mellagui_menu_v1 `place` for the program's own window (not a card): only a window the compositor has such a rule for obeys (mellagui-tom). */
void wlwin_place_self(struct wlwin *w, int x, int y);
/* The surface takes the pointer only in these rectangles (x, y, width, height each, surface pixels); applied with the next commit. n = 0: nowhere. */
void wlwin_input_rects(struct wlwin *w, const int (*r)[4], int n);
void wlwin_catch_self(struct wlwin *w);                  /* mellagui_menu_v1 `catch` (menu.h): he pounced, did he get a mouse? */
void wlwin_perch_self(struct wlwin *w, int on);
void wlwin_tail_self(struct wlwin *w, const char *list); /* mellagui_menu_v1 `tail` (menu.h): where the tail is, "x,y,w,h;..." surface pixels */          /* mellagui_menu_v1 `perch` (menu.h): applied with the next wlwin_place_self */
void wlwin_envelope_self(struct wlwin *w, int x, int y, int width, int height);   /* mellagui_menu_v1 `envelope` (menu.h); width 0: none */
void wlwin_move(struct wlwin *w, uint32_t serial);
void wlwin_resize(struct wlwin *w, uint32_t serial, uint32_t edges);

/* Show a menu at the pointer, drawn by the compositor (it may reach beyond the window): `entries` one per line, a leading '~' = dim. The answer
 * comes to ops->menu. False when the compositor has no such menu (the caller does the action some other way or does nothing). */
bool wlwin_menu(struct wlwin *w, const char *entries);
/* Move the pointer to (x, y) of this window (window pixels, as the rails count them), when it is over the window: a program whose window grows under the button
 * that was pressed (a text size button at the window's edge) takes the pointer along. Send it after the commit of the new size. Needs the compositor's
 * mellagui_menu_v1 (silently nothing without it). */
/* The pointer looks like this picture (straight ARGB, `cw` x `ch` logical pixels, hotspot hx, hy) while it is over the window; it is sent again at every enter.
 * Without a call the compositor's own arrow shows. Needs the window's pointer (an ops->pointer). */
void wlwin_cursor(struct wlwin *w, const uint32_t *argb, int cw, int ch, int hx, int hy);
void wlwin_warp_pointer(struct wlwin *w, int x, int y);
/* Lock the pointer to this window (a game: mouse look; a viewer that pans): it stays where it is and ops->relative gets its motion. The lock is PERSISTENT: it
 * starts when the window has both the pointer and the keyboard focus, ops->lock tells when, it ends by itself when the focus goes (the compositor's way out of a
 * program that grabbed the pointer) and comes back with it. `false` ends it for good. Returns false when the compositor has no pointer constraints or the window
 * has no pointer yet (the program then does without mouse look). */
bool wlwin_lock_pointer(struct wlwin *w, bool on);
/* Hide the pointer's picture (true: a locked pointer has nothing to show) or show it again (the picture of wlwin_cursor, else the compositor's own at the next enter). */
void wlwin_hide_cursor(struct wlwin *w, bool hide);
/* Bring this window forward (to the top, to the current workspace, out of the minimized state) and give it the focus. Needs the compositor's mellagui_menu_v1
 * (silently nothing without it): for a program that was asked by another one to show something. */
void wlwin_raise(struct wlwin *w);

/* The content of the window is drawn `percent` per cent as big as it is laid out (a gadget card whose contents can be made bigger or smaller):
 * a program still lays out in bw x bh and draws with the wlwin_* calls, but bw x bh is now the window's size divided by the zoom, and the pointer
 * coordinates the program gets are converted to match. Combine it with wlwin_request_size to make the window follow. */
void wlwin_set_zoom(struct wlwin *w, int percent);

/* Make the window this big (a program zooming its text): the next repaint uses a buffer of that size and the compositor
 * follows it. Ignored while `fixed_size`. Returns true when the size was changed. */
bool wlwin_request_size(struct wlwin *w, int width, int height);

/* ---- card windows ------------------------------------------------------------------------------------------------------- */

/* True when card windows work here (MellaGUI's compositor, and the program did not set no_panes; MELLAGUI_NO_PANES=1 switches them off). */
bool wlwin_panes(const struct wlwin *w);
/* Call from paint, after the window's own picture: what is drawn until wlwin_pane_end() goes into a window of its own, which opens with its top left corner
 * at (at_x, at_y) of the window and can be carried anywhere. (x, y, width, height) is the rectangle the program draws it in, in the window's coordinates;
 * pointer events on it arrive in those coordinates, wherever it has been carried. `modal`: a click on the window where the rectangle was first drawn counts as
 * a click outside it; a card that is not modal (a floating panel) keeps the place the user carried it to while the window lives. `edge` is the colour of its rim, `radius` that of its corners. A pane that a paint does not draw is closed. False (and nothing changes:
 * the drawing goes on in the window) when there are no card windows. WLPANE_TOOL is a panel that stays beside the program: it is carried by a press anywhere
 * on it, and the program gets no pointer events from it. WLPANE_SIDE is a tool panel that the program works with: the compositor treats it like WLPANE_TOOL
 * (beside the window, under the dialogs, its place remembered) but the pointer events come to the program in the rectangle's coordinates, and the program
 * carries it itself (wlwin_pane_move on a press on its title). */
bool wlwin_pane_begin(struct wlwin *w, int pane, int x, int y, int width, int height, int at_x, int at_y, int radius, uint32_t edge, bool modal);
void wlwin_pane_end(struct wlwin *w);
/* Is that pane a window on the screen now? */
bool wlwin_pane_shown(const struct wlwin *w, int pane);
/* Carry it with the pointer that has the button down. */
void wlwin_pane_move(struct wlwin *w, int pane);
/* A pane that the pointer goes through (an empty input region): a panel that may lie over the window while the window wants the pointer, e.g. a locked one.
 * Takes effect with the next picture. */
void wlwin_pane_through(struct wlwin *w, int pane, bool through);

/* ---- drawing (all clip to the buffer) ------------------------------------------------------------------------------ */

void wlwin_fill(struct wlwin *w, int x, int y, int width, int height, uint32_t rgb);
/* A box with rounded corners (a pill when r >= min(width, height) / 2), blended over what is there. */
void wlwin_round_fill(struct wlwin *w, int x, int y, int width, int height, int r, uint32_t rgb);
/* A coloured button as a bead of water (dark rim, light gathered towards the bottom, a small glint): the look of every MellaGUI program's coloured buttons.
 * Same arguments as wlwin_round_fill. */
void wlwin_drop(struct wlwin *w, int x, int y, int bw, int bh, int r, uint32_t rgb);
/* The same drop on a card with an alpha channel too (wlwin_drop paints those plain). */
void wlwin_card_drop(struct wlwin *w, int x, int y, int bw, int bh, int r, uint32_t rgb);
/* Everything drawn so far mixed with black: t = 0 nothing, 1 all black (a modal card dims the page behind it). */
void wlwin_dim(struct wlwin *w, double t);
/* An XRGB / ARGB picture of sw x sh pixels (stride in pixels) scaled to the logical rectangle (x, y, width, height). */
/* Room for a side rail (wlrail.h) at the left: the program goes on drawing and hit-testing in a drawing area that starts `left` pixels in (bw is that much
 * smaller, every wlwin_* call is shifted, pointer positions are too), and keeps the rail to itself: it paints it with wlrail_paint (which draws in window
 * pixels) and finds the pointer over it through w->rpx / w->rpy. Call before wlwin_open (the default and minimum width grow by `left`). */
void wlwin_set_inset(struct wlwin *w, int left);
/* A strip at the top of the window that is not part of the drawing area (a tab bar): bh is smaller by it, drawing is shifted down and the pointer's y up by it,
 * so the program paints the strip at negative y. Unlike the left inset it is taken from the window's height. Call it after wlwin_connect() (which clears the window), before
 * wlwin_open(). */
void wlwin_set_top(struct wlwin *w, int top);
/* The scale factor of the buffer (1 when the program is not hidpi or the screen is not scaled): a program that makes pictures for its window
 * (an image viewer, a camera) makes them wlwin_scale() times as big as their logical size and puts them with wlwin_blit_px. */
static inline int wlwin_scale(const struct wlwin *w) { return w->scale > 1 ? w->scale : 1; }
/* One character in a cell of cw x ch LOGICAL pixels (a text grid: an editor, a table), drawn at the buffer's scale: the glyph is rasterised for
 * cw * scale x ch * scale pixels, so the grid stays exact at any scale. */
void wlwin_cell(struct wlwin *w, int x, int y, uint32_t cp, int cw, int ch, uint32_t rgb, bool bold);
/* An opaque picture of sw x sh PHYSICAL pixels (stride in pixels) with its top left corner at the logical position (x, y), clipped to the rectangle
 * (cx, cy, cw, ch) (logical). */
void wlwin_blit_px(struct wlwin *w, int x, int y, const uint32_t *src, int sw, int sh, int stride, int cx, int cy, int cw, int ch);
/* The same for a picture with an alpha channel (straight ARGB, made at the buffer's own size): it is laid over what is there (cards with round corners, soft shadows). */
void wlwin_blit_px_over(struct wlwin *w, int x, int y, const uint32_t *src, int sw, int sh, int stride);
void wlwin_blit(struct wlwin *w, int x, int y, int width, int height, const uint32_t *src, int sw, int sh, int stride);
/* One glyph scaled up by `scale` (>= 1). */
void wlwin_glyph(struct wlwin *w, int x, int y, uint32_t cp, int scale, uint32_t rgb);
/* UTF-8 text; max_w > 0 stops before the first character that would not fit completely in that many pixels. */
/* A label: proportional when there is a font for it (font.h), so measure it with lm_font_text_width() * scale. */
void wlwin_text(struct wlwin *w, int x, int y, const char *s, int scale, uint32_t rgb, int max_w);
/* A label in the bold weight (headings); measure with lm_font_text_width_bold(). The bitmap font has one weight. */
void wlwin_text_bold(struct wlwin *w, int x, int y, const char *s, int scale, uint32_t rgb, int max_w);
/* Text at a fraction of the normal size (0.5 .. 1, e.g. 0.8 for fine print); the proportional font only - with the bitmap font it is the normal size. */
void wlwin_text_small(struct wlwin *w, int x, int y, const char *s, double size, uint32_t rgb, int max_w);
/* Text at any size (size x the normal line's height, 0.5 .. 8; the line is round(LM_FONT_H * size) high, from y), regular or bold, drawn
 * sharp at the buffer's scale; the bitmap font takes the nearest whole scale. wlwin_text_sized_w: how wide it is (logical pixels). */
void wlwin_text_sized(struct wlwin *w, int x, int y, const char *s, double size, bool bold, uint32_t rgb, int max_w);
int wlwin_text_sized_w(const struct wlwin *w, const char *s, double size, bool bold);
/* Darkens (or with 0xRRGGBB mixes towards) a rectangle: alpha 0 .. 255 of rgb over what is there. */
void wlwin_shade(struct wlwin *w, int x, int y, int width, int height, uint32_t rgb, int alpha);
/* Text in cells of LM_FONT_W * scale (tables, text fields): always one cell per character. */
void wlwin_text_cells(struct wlwin *w, int x, int y, const char *s, int scale, uint32_t rgb, int max_w);

#endif
