#ifndef MELLAGUI_MENU_H
#define MELLAGUI_MENU_H

/*
 * mellagui_menu_v1 (MellaGUI private): a program shows a small menu at the pointer, drawn by the compositor (wm.c, the same card as the dock
 * icon's menu), so it can reach beyond the program's own window: the right-click menu of a text field (Cut, Copy, Paste ...).
 *
 *   popup(entries)   the entries, one per line; a leading '~' shows an entry dim (it cannot be chosen); at most LM_MENU_MAX, 47 bytes each
 *   chosen(index)    the user chose that entry (the menu is gone)
 *   warp(x, y)       move the pointer to (x, y) of the surface it is over (surface pixels; only while that surface is this program's own): a program
 *                    whose window grows under the button that was pressed (a text size button at the window's edge) takes the pointer along, so the
 *                    button can be pressed again where it now is
 *   raise(surface)   bring the window of one of this program's own surfaces forward (its workspace is switched to, a minimized window comes back):
 *                    the single `mellagui-view` window, asked by a second start to show another picture, comes up without an xdg-activation token
 *   place(surface, x, y)   (since 2) where a CARD WINDOW of this program opens, from the top left corner of its parent window's content: a card is a
 *                    toplevel with a parent whose app id ends in ".card" (a dialog), ".panel" (a floating panel) or ".tool" (a panel that stays beside the program). The wm gives
 *                    it no frame, keeps it above its parent, lets the user drag it anywhere (xdg_toplevel.move) and never gives it the keyboard
 *                    (the parent keeps it). Once the user has moved it, `place` is not obeyed.
 *                    A mouse (app id "mellagui.mouse") that places itself at x <= LM_MOUSE_GONE_X (protocol.h) says that it got away: it is not moved, and
 *                    counts as one that got away when it ends (the score of the mouse hunt).
 *                    For Tom's window (app id "mellagui.tom", wm_pet.c) `x` is where along the floor it stands and `y` how high above it. Every such window is a cat of its own.
 *   perch(surface, on)   (since 3, Tom's window only) what he stands on, applied with the next `place`: 0 the floor (also while he is in the air),
 *                    or a window's id from `ledges` - `place` x is then from the window frame's left edge and y from its top, so he goes where the
 *                    window goes
 *   ledges(list)     (since 3, sent to Tom's program when it changes) the window tops he can stand on: "id,wx,x0,x1,top,wr,bottom,sides;..." - the window's id,
 *                    its frame's left edge, a stretch of its top that no other window covers, the height of that top above the floor, the frame's right
 *                    edge, the height of its bottom, and which sides are free to climb (1 left, 2 right; since 7 also 32: the line is the window's STATUS BAR - its bottom, inside it, listed with the id | LM_PET_STATUS (protocol.h),
 *                    after all the tops, a window STATUS_TALL high at least; `perch` takes that id too); x from the floor's left end. The window he is on is listed even with no footing left (x0 = x1 = 0, sides = 0): where it is, so that he falls from there
 *   held(on, x, y)   (since 3, to Tom's program) the user has taken him by the scruff with the left button: the compositor carries his window so that
 *                    LM_PET_SCRUFF_X, _Y (protocol.h) is at the pointer, and ignores `place` meanwhile. on = 1 while held (sent when it starts and as
 *                    he moves), 0 when let go; x, y as `place` has them for the floor, where the window is
 *   tail(surface, list)  (since 7, from Tom's program) where his tail is in his window: "x,y,w,h;..." (surface pixels, at most LM_PET_TAIL_MAX
 *                    rectangles, "" none), sent when it changes. A left press in one of them takes him BY THE TAIL: the window is carried with
 *                    LM_PET_TAIL_X, _Y at the pointer instead of the scruff
 *   grip(how)        (since 7, to Tom's program) how he is held, sent just before the first `held` of a hold: 0 by the scruff, 1 by the tail
 *   mail(rgb)        (since 8, to Tom's program) a new letter came and he is the one who brings it: an envelope in his mouth, its seal 0xRRGGBB (the
 *                    account's colour); -1: he no longer has it (opened, or three minutes are over)
 *   envelope(surface, x, y, w, h)  (since 8, from Tom's program) where that envelope is in his window, surface pixels (w = 0: not to be seen), sent
 *                    when it changes. A left press there opens the letter in Mail instead of picking him up
 *   mood(kind, id)   (since 9, to Tom's program) LM_PET_MOOD_* (protocol.h): 0 nothing in particular; 1 a camera has seen something move - he goes to the
 *                    nearest end of the screen and watches, a camera sign over him (its place is sent as `envelope`: a press there opens the camera);
 *                    2 the user has worked for long - he goes and lies on the footing `id` (the focused window's id | LM_PET_LAP, listed in his `ledges`)
 *   ball(x, z)       (since 9, to Tom's program) the disco ball: x its middle from the floor's left end, z how high its underside is; x = -1 there is none
 *   pointer(x, y, over)  (since 4, to Tom's program) where the pointer is: x from the floor's left end, y = how high above the floor; over = 1 when it
 *                    is on the cat himself (his input region) or a few pixels beside it, and nothing is over him. Sent as it moves (at most every 30 ms), not while he is not shown
 *   crowd(list)      (since 5, to Tom's and the mouse's program, with the ledges) the others of the hunt: "x,y,on,w;..." - for a cat the mice, for a mouse
 *                    the cats; x, y, on as that one's last `place` / `perch` (x from the floor's left end or the perched window's left edge, y above it),
 *                    w its window's width. Same `on` = the same footing, so the numbers can be compared at once. Sent when they change, at most
 *                    every 100 ms
 *   catch(surface)   (since 5, from Tom's program) he has pounced at his feet: the compositor looks for a mouse of the same footing close to his
 *                    mouth (CATCH_REACH x, CATCH_UP y); if there is one its window is closed, the count of the mice caught goes up and the cat is
 *                    answered with caught(count). No mouse near: nothing
 *   caught(count)    (since 5, to Tom's program) the pounce got a mouse; `count` = how many mice have been caught since the compositor started
 *   look(generation) (since 6, to every one of MellaGUI's programs) the configuration was read again and its colours ([theme]) or sizes ([windows],
 *                    [gadgets], [desktop]) are not what they were: the program reads them again from the same file (lm_theme_load_env) and
 *                    paints itself anew, so a theme chosen in the settings shows at once everywhere. `generation` only goes up (lm_theme_generation)
 *   closed()         the menu went away without a choice (a click elsewhere, Esc, another menu, the screen was locked)
 *
 * One menu at a time; a new popup closes the old one (which gets `closed`). Served only to MellaGUI's own programs (lm_settings_client_allowed);
 * the others get an inert object that answers `closed` at once. Owner: menu.c.
 */

#include <stdbool.h>
#include <stdint.h>

struct lm_server;
struct lm_menu;
struct lm_client;

struct lm_menu *lm_menu_create(struct lm_server *srv);
void lm_menu_destroy(struct lm_menu *m);

/* From wm.c: the user chose entry `index` / the menu was closed. */
void lm_menu_chosen(struct lm_server *srv, int index);
void lm_menu_closed(struct lm_server *srv);
/* From wm_pet.c: the `ledges` event to the objects of `client` (those of version 3 and up). */
void lm_menu_ledges(struct lm_server *srv, struct lm_client *client, const char *list);
void lm_menu_pointer(struct lm_server *srv, struct lm_client *client, int32_t x, int32_t y, bool over);
void lm_menu_held(struct lm_server *srv, struct lm_client *client, bool on, int32_t x, int32_t y);
void lm_menu_grip(struct lm_server *srv, struct lm_client *client, int32_t how);
void lm_menu_mail(struct lm_server *srv, struct lm_client *client, int32_t rgb);
void lm_menu_mood(struct lm_server *srv, struct lm_client *client, int32_t kind, int32_t id);
void lm_menu_ball(struct lm_server *srv, struct lm_client *client, int32_t x, int32_t z);
void lm_menu_crowd(struct lm_server *srv, struct lm_client *client, const char *list);
void lm_menu_caught(struct lm_server *srv, struct lm_client *client, int32_t count);
/* From main.c (reload_config): the `look` event to every one of MellaGUI's programs (version 6 and up). */
void lm_menu_look(struct lm_server *srv, uint32_t generation);

#endif
