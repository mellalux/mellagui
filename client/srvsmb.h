/*
 * srvsmb.h - mellagui-server's shared folders: the sections of /etc/samba/smb.conf read and changed as TEXT (the file's own lines, comments and
 * order stay; only the lines of one key in one section are touched). Nothing here reads or writes a file.
 *
 *   srv_smb_parse(text, n, out, max)      the shares (every section but [global], [printers] and [print$]); how many
 *   srv_smb_set(text, n, share, key, v, &len)   the same text with the key of the share set to v (NULL: the key goes); malloc'd, NULL: no such share
 *   srv_smb_add(text, n, &share, &len)    the text with a new section at the end
 *   srv_smb_remove(text, n, share, &len)  the text without the section (and the blank lines above it)
 *   srv_smb_*_ok(...)                     what a name, a folder, a comment or a list of people may be
 *
 * Keys are told apart the way Samba does: case and blanks do not matter ("Read Only" = "readonly"), `writable` / `writeable` / `write ok` are
 * `read only` the other way round, `browsable` = `browseable`. A boolean is yes / no / true / false / 1 / 0.
 */
#ifndef LM_SRVSMB_H
#define LM_SRVSMB_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_SMB_MAX 64

struct srv_smb_share {
    char name[48], path[256], comment[100], users[160];
    int ro, guest, browse;              /* 1 yes, 0 no, -1 the file does not say (Samba's own default then) */
};

int srv_smb_parse(const char *text, size_t n, struct srv_smb_share *out, int max);
char *srv_smb_set(const char *text, size_t n, const char *share, const char *key, const char *value, size_t *len);
char *srv_smb_add(const char *text, size_t n, const struct srv_smb_share *s, size_t *len);
char *srv_smb_remove(const char *text, size_t n, const char *share, size_t *len);

bool srv_smb_name_ok(const char *n);        /* a name for a new share (letters, digits, . _ -; not one Samba keeps for itself) */
bool srv_smb_path_ok(const char *p);        /* a full path, no .. */
bool srv_smb_comment_ok(const char *c);
bool srv_smb_users_ok(const char *u);       /* names and @groups, blank separated; "" = everybody who may log in */

#endif
