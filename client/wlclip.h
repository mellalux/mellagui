#ifndef MELLAGUI_WLCLIP_H
#define MELLAGUI_WLCLIP_H

/*
 * Text clipboard for the wlwin programs (the editor, the calculator): our own wl_data_source for copying and a reader for what
 * somebody else offered. Wire it up like this:
 *   - ops.global: call wlclip_global() (it binds wl_data_device_manager and ignores everything else);
 *   - after wlwin_open: wlclip_attach();
 *   - on every keyboard / pointer button event keep `serial` up to date (the compositor wants the serial of the input that
 *     caused the copy);
 *   - wlclip_copy() to offer text, wlclip_paste() to fetch the current selection (our own copy without a round trip).
 *   - wlclip_drag_files() starts a drag of files (text/uri-list) that other programs - a browser's page, another file manager -
 *     take a drop of; call it while the button is held (a press that moved), after `ptr_serial` got the press' serial.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wlwin.h"

struct wlclip {
    struct wlwin *win;
    uint32_t ddm, ddev, dsrc, offer, offer_pending;
    char offer_mimes[16][64];           /* the types of the selection offer */
    int n_offer_mimes;
    char pend_mimes[16][64];            /* the types of the offer that has just been introduced (a selection, or the offer of a drag over us) */
    int n_pend_mimes;
    char *out;                          /* what we offer */
    uint32_t serial;
    uint32_t ptr_serial;                /* the serial of the last pointer button event (a drag starts from it); 0 = use `serial` */
    /* files dragged over the window (wlclip_accept_drops) */
    void (*drop)(struct wlclip *c, char **paths, int n, double x, double y, void *data);
    void *drop_data;
    uint32_t drop_offer;
    double drop_x, drop_y;
    uint32_t drop_action;               /* what the compositor says a drop would do (wl_data_offer.action: LM_DND_ACTION_COPY / MOVE; Ctrl held = copy), valid in the `drop` callback */
    void (*drag_over)(struct wlclip *c, bool inside, double x, double y, void *data);   /* a drag is over the window (wlclip_accept_drops) */
    /* a drag in progress (wlclip_drag_files) */
    uint32_t drag_src, drag_surf, drag_pool, drag_buf;
    char *drag_uris, *drag_text;
    void *drag_map;
    size_t drag_map_size;
    uint32_t *drag_clean;               /* the icon as it was made (no badge), to put back when the action changes */
    int drag_iw, drag_ih, drag_k;       /* the icon's size in buffer pixels, and the buffer scale */
    uint32_t drag_action;               /* the action the badge shows: LM_DND_ACTION_COPY gets a green "+", anything else none */
    /* a drag of the program's own kind, between its windows (wlclip_drag_own / wlclip_accept_own) */
    const char *own_mime;
    void (*own_event)(struct wlclip *c, int ev, double x, double y, bool main_surface, void *data);
    void (*own_done)(struct wlclip *c, int how, void *data);
    void *own_data;
    bool own_source, own_dropped, own_target, own_on_main;     /* own_on_main: (files too) the drag is over the window, not a card window of it */
};

enum { WLCLIP_OWN_OVER, WLCLIP_OWN_LEAVE, WLCLIP_OWN_DROP };          /* what happens to a window that a drag of our kind is over */
enum { WLCLIP_OWN_TAKEN, WLCLIP_OWN_NOWHERE, WLCLIP_OWN_OFF };       /* how our drag ended: a window took it, it was let go on nothing, it was called off (Esc) */

void wlclip_global(struct wlclip *c, struct wlwin *w, uint32_t name, const char *iface, uint32_t ver);
void wlclip_attach(struct wlclip *c, struct wlwin *w);
void wlclip_copy(struct wlclip *c, const char *text);
/* The text of the selection (malloc'd, `*len` bytes, NUL terminated), or NULL when there is none. At most 1 MB. */
char *wlclip_paste(struct wlclip *c, size_t *len);
/* Whether the selection offers `mime` (an image/png for instance), and its bytes (malloc'd; NULL when it is not offered, longer than `maxlen`, or the
 * source does not finish within two seconds of silence). */
bool wlclip_has_mime(const struct wlclip *c, const char *mime);
uint8_t *wlclip_paste_mime(struct wlclip *c, const char *mime, size_t maxlen, size_t *len);
/* Start dragging files: `uris` is the text/uri-list text ("file:///a\r\nfile:///b\r\n"), `text` what a text/plain drop gets (the paths, a line each),
 * `label` the words on the little icon that follows the pointer (a name, "3 files"). The drag ends with the button; a drop is a copy.
 * Returns false when the compositor has no drag-and-drop or one is going on already. */
bool wlclip_drag_files(struct wlclip *c, const char *uris, const char *text, const char *label);
/* The same with a picture for the drag icon: `pic` is the file's icon, pw x ph pixels of straight ARGB in the buffer's own pixels (`scale` = the window's scale);
 * the icon hangs at the pointer with the name on a chip under it, and is drawn over every window (the compositor paints the drag icon above everything). */
bool wlclip_drag_files_pic(struct wlclip *c, const char *uris, const char *text, const char *label, const uint32_t *pic, int pw, int ph, int scale);
bool wlclip_dragging(const struct wlclip *c);
/* Drags between the windows of one program, of a kind of its own (`mime`, e.g. "application/x-app-tab"): no data travels, the program knows what it is
 * carrying. Every window that calls wlclip_accept_own takes such a drag: `event` is told while it is over the window (surface coordinates; main_surface
 * false = over one of its card windows) and when it is let go there. `done` tells the window the drag began in how it ended. */
void wlclip_accept_own(struct wlclip *c, const char *mime, void (*event)(struct wlclip *c, int ev, double x, double y, bool main_surface, void *data),
                       void (*done)(struct wlclip *c, int how, void *data), void *data);
/* Frees what the clipboard of a window holds (before its wlwin_destroy, in a program whose windows come and go). */
void wlclip_release(struct wlclip *c);
/* Starts one (while the button is held, like wlclip_drag_files); `label` is on the little icon at the pointer. */
bool wlclip_drag_own(struct wlclip *c, const char *label);
/* Take drops of files: a drag of text/uri-list over the window is accepted (copy) and, when it is let go, `drop` gets the local paths (malloc'd, `n` of them,
 * freed by the library) and where the pointer was (surface pixels). Without a call a drag over the window is refused. Needs wlclip_attach to have worked. */
/* `over` is told while an accepted drag is over the window: inside = true with its place at the enter and at every motion, false when it leaves or ends. Its own
 * drag (wlclip_drag_files) over its own window counts (the program moves its icons that way); at its drop `drop` gets the paths of that drag. */
void wlclip_drag_over(struct wlclip *c, void (*over)(struct wlclip *c, bool inside, double x, double y, void *data));
/* "file:///a%20b" -> "/a b" (a host name is skipped); false for anything that is not a local file. */
bool wlclip_uri_to_path(const char *uri, char *out, size_t n);
void wlclip_accept_drops(struct wlclip *c, void (*drop)(struct wlclip *c, char **paths, int n, double x, double y, void *data), void *data);

#endif
