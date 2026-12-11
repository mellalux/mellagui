#ifndef MELLAGUI_SMBFS_H
#define MELLAGUI_SMBFS_H

/*
 * smbfs - the folders and files of a Windows share (a NAS, a router's disk) read in this process through libsmbclient, without mounting and
 * without a program a call: a listing is one request, a file is read in pieces where it is wanted (a sound file's tags are at its start and end).
 * Used by the music player, whose library may have folders like smb://[user@]host[:port]/share/dir (the file manager's way, smb.h, runs
 * smbclient for each operation and does not read parts of files).
 *
 * libsmbclient.so.0 (package smbclient / libsmbclient) is loaded when it is first wanted; $MELLAGUI_SMBLIB names another library (the tests' stand-in,
 * tests/fake_smblib.c). Its simple calls are not for threads: **only one thread may call smbfs_list / smbfs_open / smbfs_pread / smbfs_read_all**
 * (the music player's reader); smbfs_password and smbfs_split may be called from any thread.
 *
 * Who to be: the user of the address, empty = guest; the password of (host, user) given with smbfs_password for this run only (it is never written
 * anywhere by this module). A call blocks until the server answers or libsmbclient gives up (about 20 s).
 *
 * **SSH servers too**: sftp://[user@]host[:port]/path (the path from the server's root; `share` is "" then) are read the same way through ONE
 * `ssh -s HOST sftp` this module keeps (the SFTP protocol, version 3: opendir / readdir / stat / open / read in pieces / close), started again for
 * another server or when it has gone. Logging in as the file manager does (sftp.h): keys and the agent (BatchMode), or the password of
 * (host, user) through ssh's askpass - the program must answer `MELLAGUI_ASKPASS` with sftp_askpass_main(). $MELLAGUI_SSH names another ssh
 * (the tests' tests/fake_ssh.py). A refused login is SMBFS_AUTH, as for a share. The same one-thread rule holds.
 */

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct lm_image;

enum smbfs_code {
    SMBFS_OK = 0,
    SMBFS_NOLIB,                        /* libsmbclient is not there */
    SMBFS_AUTH,                         /* the server wants another user or password */
    SMBFS_GONE,                         /* no such share / folder / file */
    SMBFS_NET,                          /* the server does not answer */
    SMBFS_OTHER,
};

struct smbfs_where {
    bool sftp;                          /* sftp://: an SSH server, `share` is "" and `path` is from its root */
    char user[64], host[128], share[256];
    char path[PATH_MAX];                /* inside the share, without a / at either end ("" = its top) */
    int port;                           /* 0 = the usual one */
};

struct smbfs_ent {
    char name[256];
    bool dir;
    int64_t size, mtime;                /* (files only) */
};

struct smbfs_file;

/* Does it start with smb:// or sftp:// ? */
bool smbfs_is_url(const char *s);
bool smbfs_is_sftp(const char *s);      /* sftp:// */
/* smb://[user@]host[:port]/share[/path] or sftp://[user@]host[:port][/path] into its parts; false when it is not one (no host, no share for smb,
 * a name smb.h / sftp.h would refuse). */
bool smbfs_split(const char *url, struct smbfs_where *w);
/* The address again from the parts (user@ when there is one), without a / at the end. */
void smbfs_join(const struct smbfs_where *w, char *out, size_t n);

/* The password of `user` on `host` for this run (user "" = guest: none). */
void smbfs_password(const char *host, const char *user, const char *pass);
/* Is one known (also an empty one)? The password itself into out when out is not NULL. */
bool smbfs_get_password(const char *host, const char *user, char *out, size_t n);

/* The files and folders of the folder (no hidden . names). SMBFS_OK and *out (free()) or a code and a short reason in err. */
int smbfs_list(const char *url, struct smbfs_ent **out, int *n, char *err, size_t errsz);
/* A file to read pieces of (a little of its start and end is kept: tags are read in many small reads). NULL: *code and err say why. */
struct smbfs_file *smbfs_open(const char *url, int *code, char *err, size_t errsz);
int64_t smbfs_size(const struct smbfs_file *f);
ssize_t smbfs_pread(struct smbfs_file *f, void *buf, size_t n, uint64_t off);
void smbfs_close(struct smbfs_file *f);
/* Ends the SSH connection kept for sftp:// (also when the program ends: ssh is the program's child). */
void smbfs_end(void);
/* A whole small file (a picture): at most `max` bytes, else SMBFS_OTHER. */
int smbfs_read_all(const char *url, size_t max, uint8_t **data, size_t *len, char *err, size_t errsz);

int smbfs_selftest(void);               /* the parts that need no server */

#endif
