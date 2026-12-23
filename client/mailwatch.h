/*
 * mailwatch - tells of new mail while the desktop runs, with Mail's window open or not: `mellagui-mail --watch`, a process without a window. It looks into
 * the INBOX of every account whose password it can have (the remembered file or pass-cmd), read only (EXAMINE, BODY.PEEK: nothing is marked read) - at once
 * where the server can IDLE, else once a minute - and shows a card by mellagui-notify. While the desktop card (mellagui-gadget mail) is there it also keeps the list of the unread ones for it, notifications or not.
 * One in a session (a lock in XDG_RUNTIME_DIR); it ends with the session, when mail.conf goes, or when there is
 * nothing to watch or the notifications are switched off. Owner: mailwatch.c.
 */
#ifndef MELLAGUI_MAILWATCH_H
#define MELLAGUI_MAILWATCH_H

#include <limits.h>
#include <stdbool.h>

#include "imap.h"

#define MW_ACCOUNTS 8

struct mw_acct {
    char name[80], host[220], user[200], pass_cmd[300];
    char pass_path[PATH_MAX];           /* the remembered password's file */
    int port;
    enum imap_security sec;
    int index;                          /* its place in mail.conf */
    uint32_t color;                     /* the account's colour mark as 0xRRGGBB (0 = none): the card of its notices wears it */
    bool oauth, google;                 /* a Microsoft / Google sign-in: the refresh token in `oauth_path` makes the access token that is the password */
    char client[96], tenant[48], secret[100], oauth_path[PATH_MAX];
};

/* The accounts as mail.conf has them now; *on = the notifications are wanted. Returns how many. */
typedef int (*mw_load_fn)(struct mw_acct *v, int max, bool *on);

/* The account's password (the remembered file, pass-cmd or an OAuth token made now); false = there is none. */
bool mw_password(const struct mw_acct *a, char *out, size_t n);

int mw_run(mw_load_fn load, const char *conf_path);     /* the watcher itself */
void mw_spawn(void);                                    /* start one beside this program, if none runs (it sees to that itself) */

#endif
