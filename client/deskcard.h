#ifndef MELLAGUI_DESKCARD_H
#define MELLAGUI_DESKCARD_H

/*
 * deskcard - a program puts its desktop card (mellagui-gadget NAME) on the desktop and takes it away: the music player's "now playing" card, the smart
 * home's electricity price card.
 *
 * On: gadgets/NAME.conf is written ($MELLAGUI_GADGET_DIR, else $XDG_CONFIG_HOME/mellagui/gadgets: the compositor starts the card at its next start-up) and
 * the card is started now as well (mellagui-gadget beside the program, else on PATH; in a session of its own, so it outlives the program). Off: the file
 * goes and the card gets SIGTERM. The card writes its pid into $XDG_RUNTIME_DIR/mellagui-NAME-card.pid (a pid that is not `mellagui-gadget NAME` any more
 * does not count).
 */

#include <stddef.h>

/* The card's process, 0 when it is not there. */
int deskcard_pid(const char *name);
/* `size` = "300x128". 0 = it was on and is off now, 1 = it is on now, 2 = it is on now but its file could not be written (it does not come back). */
int deskcard_toggle(const char *name, const char *size, const char *comment);
/* The pid file's path (the card writes it). */
void deskcard_pidfile(const char *name, char *out, size_t cap);

#endif
