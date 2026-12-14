/*
 * mailcache - what mellagui-mail keeps of the mail on this computer, so that a folder shows at once and a letter that was read is not fetched again.
 *
 * $XDG_CACHE_HOME/mellagui/mail/<account>/ : "<folder>.list" (the headers of the newest messages, with the folder's UIDVALIDITY) and
 * "<folder>.<uidvalidity>.<uid>" (a whole message as the server sent it). The names are hashes; directories are 0700, files 0600, written to a temporary
 * one first. Everything here may fail or be missing: the server is the truth. Owner: mailcache.c.
 */
#ifndef MELLAGUI_MAILCACHE_H
#define MELLAGUI_MAILCACHE_H

#include <stddef.h>
#include <stdint.h>

#include "imap.h"

#define MC_LIMIT (200u * 1024 * 1024)

void mc_body_put(const char *account, const char *folder, uint32_t validity, uint32_t uid, const char *data, size_t len);
char *mc_body_get(const char *account, const char *folder, uint32_t validity, uint32_t uid, size_t *len);        /* malloc'd, NULL = not kept */
void mc_body_drop(const char *account, const char *folder, uint32_t validity, uint32_t uid);
void mc_list_put(const char *account, const char *folder, uint32_t validity, const struct imap_msg *m, int n);   /* the first 200 of them */
int mc_list_get(const char *account, const char *folder, uint32_t *validity, struct imap_msg **m);               /* how many; *m as imap_msg_from makes them */
void mc_folder_drop(const char *account, const char *folder);                   /* its list and every kept body */
void mc_forget(const char *account);                            /* all of an account */
void mc_trim(uint64_t limit);                                   /* the oldest files go until the rest fits */
int mc_selftest(void);                                          /* (works in a directory of its own under /tmp) */

#endif
