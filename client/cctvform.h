#ifndef MELLAGUI_CCTVFORM_H
#define MELLAGUI_CCTVFORM_H

/*
 * The cards of the camera window that change the list of cameras: one with the fields of a camera (a new one or one that is there), the addresses found
 * on the network (opened from it) and the question before a camera is taken out. The card only collects what is wanted: the window writes the list and
 * makes or ends the connections.
 *
 * Everything typed stays until Save or Cancel (a click beside the card does nothing). Test makes ONE try of a login per press (cameras lock accounts);
 * a change in the fields ends a try that runs. The password is shown as stars until Show is pressed, and cannot be copied while it is.
 */

#include <stdio.h>

#include "cctvconf.h"
#include "cctvfind.h"
#include "wlcard.h"
#include "wlclip.h"
#include "wlwin.h"

enum { CCTVFORM_CLOSED, CCTVFORM_FIELDS, CCTVFORM_FIND, CCTVFORM_REMOVE };
/* What the window is to do after an event: nothing, close the card, keep `result` (the card stays until it is closed), take camera `at` out. */
enum { CCTVFORM_NOTHING, CCTVFORM_CANCEL, CCTVFORM_SAVE, CCTVFORM_REMOVE_IT };
enum { CCTVFORM_NAME, CCTVFORM_ADDRESS, CCTVFORM_PORT, CCTVFORM_USER, CCTVFORM_PASSWORD, CCTVFORM_N };

#define CCTVFORM_ROWS 8                     /* addresses that show at once */

struct cctv_form {
    int mode;
    int at;                                 /* the camera that is changed or removed, -1 = a new one */
    struct cctv_entry list[CCTV_MAX];       /* the cameras as they are */
    int n;
    char field[CCTVFORM_N][128];
    int focus;
    bool show;                              /* the password is readable */
    char msg[240];
    int msg_kind;                           /* 0 a word, 1 good, 2 wrong */
    struct cctv_try *trying;
    struct cctv_scan *scan;
    struct cctv_scan_status found;
    int sel, top;                           /* among the found addresses */
    int hot, down;                          /* buttons: 0.. = the card's, HOT_SHOW, HOT_FIND, HOT_ROW + i */
    struct wlcard card;
    struct cctv_entry result;
};

/* The fields of camera `at` of list[0..n-1]; -1 = a new camera. */
void cctvform_open(struct cctv_form *f, const struct cctv_entry *list, int n, int at);
void cctvform_open_remove(struct cctv_form *f, const struct cctv_entry *list, int n, int at);
void cctvform_close(struct cctv_form *f);
/* The result could not be kept: say why, the card stays. */
void cctvform_error(struct cctv_form *f, const char *text);

/* Something goes on that cctvform_tick() has to be asked about. */
bool cctvform_busy(const struct cctv_form *f);
/* Takes what a try or a look has to say: true when the card has to be painted again. */
bool cctvform_tick(struct cctv_form *f);

void cctvform_paint(struct cctv_form *f, struct wlwin *w);
int cctvform_key(struct cctv_form *f, struct wlwin *w, struct wlclip *clip, uint32_t ks);
/* (px, py): the pointer, as the window draws. *menu is set when the right-click menu of a field was opened. */
int cctvform_pointer(struct cctv_form *f, struct wlwin *w, uint32_t op, const union lm_arg *args, double px, double py, bool *menu);
void cctvform_menu(struct cctv_form *f, struct wlclip *clip, int index);
/* Lines for the window's dump (never the password). */
void cctvform_dump(const struct cctv_form *f, FILE *out);

#endif
