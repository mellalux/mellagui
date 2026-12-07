/*
 * srvdisk.h - mellagui-server's drives: what `lsblk -J -b` says (the disks and what lies on them) and what `smartctl -H -A -i` says about one
 * disk's health. Nothing here runs a program or reads a file.
 *
 *   srv_disk_parse(json, out, max)    the block devices in the order lsblk lists them, each with its depth (a disk 0, its partitions 1, what lies on
 *                                     a partition 2 ...); loop, ram and zram devices are left out; how many
 *   srv_disk_name_ok(name)            a disk name the helper takes (letters and digits)
 *   srv_part_size_ok(size)            what the helper takes as the size of a new partition
 *   srv_smart_parse(text, &out)       the health, temperature, hours, worn percentage and sector counts (-1 = the disk does not say)
 */
#ifndef LM_SRVDISK_H
#define LM_SRVDISK_H

#include <stdbool.h>
#include <stddef.h>

#define SRV_DISK_MAX 64

struct srv_blk {
    char name[32], type[16], model[64], fstype[24], label[48], mount[160];
    char uuid[48], partuuid[48], partlabel[48];
    unsigned long long size;            /* bytes */
    int depth;
    int rm, ro, rota;                   /* removable, read only, spinning */
    int nmount;                         /* how many places it is mounted at (mount holds the first) */
};

int srv_disk_parse(const char *json, struct srv_blk *out, int max);
bool srv_disk_name_ok(const char *name);
bool srv_part_size_ok(const char *size);    /* "max" (all that is free), or 1 to 7 digits and M, G or T: "500M", "20G", "1T" */

struct srv_smart {
    bool valid;                         /* the text had a health line or some figures */
    char health[16];                    /* PASSED, FAILED or "" */
    char model[64];
    int temp_c, used_pct;               /* -1 = not said */
    long long hours, realloc, pending;  /* power-on hours, reallocated sectors, sectors waiting to be reallocated; -1 = not said */
    char selftest[96];                  /* the newest self test of the disk's log: "Short offline: Completed without error" ("" = none logged) */
    long long selftest_hours;           /* the disk's power-on hours when that test ran (-1 = not said): hours - this = how long ago */
    bool selftest_running;
};

bool srv_smart_parse(const char *text, struct srv_smart *out);

#endif
