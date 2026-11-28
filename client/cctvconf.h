#ifndef MELLAGUI_CCTVCONF_H
#define MELLAGUI_CCTVCONF_H

/*
 * The list of cameras (cctv.conf), one a line:
 *
 *   # name    address[:port]   user    password ("-" = none)
 *
 * It holds passwords in clear: it is written for its owner only (0600), whole or not at all, and every line that is not the changed camera's (comments,
 * lines that are not understood) stays as it was.
 */

#include <stdbool.h>
#include <stddef.h>

#define CCTV_MAX 8

struct cctv_entry {
    char name[48], host[128], user[64], pass[96];
    int port;
};

/* One line (it is cut up). 1 = a camera, 0 = empty or a comment, -1 = not understood. */
int cctvconf_parse(char *line, struct cctv_entry *e);

/* The cameras of the file, at most CCTV_MAX; complaints about lines go to stderr. The number; `note` says why there are none ("" when there are some). */
int cctvconf_load(const char *path, struct cctv_entry *e, char *note, size_t cap);

bool cctvconf_same(const struct cctv_entry *a, const struct cctv_entry *b);
/* The same camera as far as the connection goes: address, port, user and password. */
bool cctvconf_same_login(const struct cctv_entry *a, const struct cctv_entry *b);

/* NULL when `e` can be kept in the list beside others[0..n-1] (others[skip] is the one it replaces, -1 = none), else what is wrong, in words.
 * `login_only`: only what a connection needs (not the name). */
const char *cctvconf_check(const struct cctv_entry *e, const struct cctv_entry *others, int n, int skip, bool login_only);

/* Change the file: `from` NULL = add `to`, `to` NULL = take `from` out, both = put `to` where `from` is. The folder is made when it is not there.
 * False with `err` when nothing was written (also when `from` is not in the file as given: somebody else changed it). */
bool cctvconf_save(const char *path, const struct cctv_entry *from, const struct cctv_entry *to, char *err, size_t errsz);

#endif
