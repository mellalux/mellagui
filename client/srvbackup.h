/*
 * srvbackup.h - mellagui-server's backups: a backup is ONE file of /etc/cron.d, mellagui-backup-NAME, that the program writes (through the Changes page like
 * any change) and cron runs: a gzip'd tar of one folder into another, a copy a day, the old ones taken away after so many days. The first comment line of
 * the file says what it is made of, and it is that line the program trusts (never the command below it): the window and the helper both build the command
 * from the fields with srv_backup_command, after checking them again. Nothing here reads a file or runs a program.
 *
 *   srv_backup_name_ok(name)           small letters, digits and - (24 at most)
 *   srv_backup_path_ok(path)           a full path of letters, digits, . _ - and / (no .., no //, not /)
 *   srv_backup_valid(b)                every field is right, the copies go below /mnt /media /srv /disks /data or /var/backups, and not into the folder itself
 *   srv_backup_command(b, cron, out)   the shell line (cron: with the percent signs cron wants a backslash before)
 *   srv_backup_text(b, &len)           the whole file for /etc/cron.d (malloc'd)
 *   srv_backup_parse(text, n, &b)      the fields of the first line "# mellagui-backup NAME SRC DEST HH:MM KEEP"; true when it is one and valid
 *   srv_backup_last(log, out, n)       the newest line of the log ("2026-12-07T03:30:01+02:00 ok"): "" when there is none
 */
#ifndef LM_SRVBACKUP_H
#define LM_SRVBACKUP_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_BACKUP_MAX 12

struct srv_backup {
    char name[32];
    char src[160], dest[160];
    int hour, minute, keep;             /* keep: days */
};

bool srv_backup_name_ok(const char *name);
bool srv_backup_path_ok(const char *path);
bool srv_backup_valid(const struct srv_backup *b);
void srv_backup_command(const struct srv_backup *b, bool cron, char *out, size_t n);
char *srv_backup_text(const struct srv_backup *b, size_t *len);
bool srv_backup_parse(const char *text, size_t n, struct srv_backup *out);
void srv_backup_last(const char *log, char *out, size_t n);

#define SRV_BACKUP_FILE_FMT "/etc/cron.d/mellagui-backup-%s"
#define SRV_BACKUP_LOG_FMT "/var/log/mellagui-backup-%s.log"

#endif
