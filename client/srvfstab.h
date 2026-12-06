/*
 * srvfstab.h - mellagui-server's mount table: /etc/fstab read and changed as TEXT (the file's comments and order stay; a line is added at the end or taken out
 * and nothing else is touched). Nothing here reads or writes a file.
 *
 *   srv_fstab_parse(text, n, out, max)       the lines that mount something (not comments, blank lines or lines with fewer than four fields); how many
 *   srv_fstab_matches(&line, &blk)           does the line's source name this block device (UUID=, LABEL=, PARTUUID=, PARTLABEL=, /dev/disk/by-*, /dev/NAME)
 *   srv_fstab_add(text, n, &blk, dir, &len)  the text with "UUID=... DIR TYPE defaults,nofail 0 2" at the end (malloc'd; NULL when the device has no UUID)
 *   srv_fstab_remove(text, n, lineno, &len)  the text without that line (malloc'd)
 *   srv_mount_dir_ok(dir)                    a place this program mounts at: below /mnt, /media, /srv, /disks or /data
 *   srv_mount_protected(dir)                 a place that holds the system: / /boot /boot/efi /usr /var /etc /home /opt /tmp, and what lies below them
 *   srv_mount_type_ok(type)                  a file system this program mounts
 *   srv_mount_dir_for(&blk, out, n)          the default place: /mnt/LABEL or /mnt/NAME
 */
#ifndef LM_SRVFSTAB_H
#define LM_SRVFSTAB_H

#include <stdbool.h>
#include <stddef.h>

#include "srvdisk.h"

#define SRV_FSTAB_MAX 64

struct srv_fstab_line {
    char spec[160], dir[160], type[24], opts[120];
    int lineno;                         /* its place in the file, 1 = the first line */
};

int srv_fstab_parse(const char *text, size_t n, struct srv_fstab_line *out, int max);
bool srv_fstab_matches(const struct srv_fstab_line *l, const struct srv_blk *b);
char *srv_fstab_add(const char *text, size_t n, const struct srv_blk *b, const char *dir, size_t *len);
char *srv_fstab_remove(const char *text, size_t n, int lineno, size_t *len);
bool srv_mount_dir_ok(const char *dir);
bool srv_mount_protected(const char *dir);
bool srv_mount_type_ok(const char *type);
void srv_mount_dir_for(const struct srv_blk *b, char *out, size_t n);

#endif
