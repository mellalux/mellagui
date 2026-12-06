/*
 * srvnfs.h - mellagui-server's NFS exports: the lines of /etc/exports read and changed as TEXT (comments, blank lines and the order stay; only the one line
 * is replaced, added or taken out). Nothing here reads or writes a file.
 *
 *   srv_nfs_parse(text, n, out, max)          the exports (a line "PATH CLIENT(OPTIONS) CLIENT ..."); how many
 *   srv_nfs_set_ro(text, n, line, ro, &len)   the line with `ro` / `rw` set in the options of EVERY client (a client without options gets "(ro)" / "(rw)")
 *   srv_nfs_set(text, n, line, path, who, &len)   the line with a new folder and clients (a client written without options gets the defaults)
 *   srv_nfs_add(text, n, path, who, &len)     a new line at the end (the clients without options get ro,sync,no_subtree_check)
 *   srv_nfs_remove(text, n, line, &len)       the text without the line
 *   srv_nfs_*_ok(...)                         what a folder and a list of clients may be
 *
 * A client that has no options is read AND WRITE for NFS, so for a client without "(...)" the state is rw. All the results are malloc'd.
 */
#ifndef LM_SRVNFS_H
#define LM_SRVNFS_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_NFS_MAX 48
#define SRV_NFS_DEFAULT_OPTS "ro,sync,no_subtree_check"

struct srv_nfs_export {
    char path[256];
    char who[200];                      /* the clients as written, one blank between */
    int ro;                             /* 1 every client read only, 0 every client read and write, -1 some of each */
    int lineno;                         /* its place in the file, 1 = the first line */
};

int srv_nfs_parse(const char *text, size_t n, struct srv_nfs_export *out, int max);
char *srv_nfs_set_ro(const char *text, size_t n, int lineno, int ro, size_t *len);
char *srv_nfs_set(const char *text, size_t n, int lineno, const char *path, const char *who, size_t *len);
char *srv_nfs_add(const char *text, size_t n, const char *path, const char *who, size_t *len);
char *srv_nfs_remove(const char *text, size_t n, int lineno, size_t *len);

bool srv_nfs_path_ok(const char *p);    /* a full path of letters, digits, . _ - and / (no ..) */
bool srv_nfs_who_ok(const char *w);     /* one to six clients: a name, an address, a network (192.168.1.0/24), * or @netgroup, each with (options) or without */

#endif
