/*
 * drives.h - USB sticks, memory cards and external disks, through `lsblk` and `udisksctl` (udisks2): what there is, mounting, safe removal.
 *
 * A drive is listed only when it is one that can be pulled out (USB, memory card, or marked removable) AND nothing of it belongs to the system:
 * a drive with a volume in /etc/fstab, mounted anywhere but under /media or /run/media, or used as swap is left out whole, so an external disk
 * the computer was set up to use is never offered to be powered off.
 *
 * $MELLAGUI_LSBLK and $MELLAGUI_UDISKSCTL name other programs ("none": no drives at all), $MELLAGUI_FSTAB another fstab: the tests never touch
 * a real disk.
 */
#ifndef MELLAGUI_DRIVES_H
#define MELLAGUI_DRIVES_H

#include <stdbool.h>
#include <stddef.h>

#define DRIVES_MAX_DISKS 8
#define DRIVES_MAX_VOLS  16

struct drive_vol {
    char dev[64];               /* /dev/sdc1 */
    char id[128];               /* dev and file system UUID: another stick in the same place is another volume */
    char label[48];             /* the file system's label, else the drive's model; no control characters */
    char mount[256];            /* "" = not mounted */
    long long size;
    bool locked;                /* encrypted: listed, not mounted */
    int disk;                   /* index into disk[] */
};

struct drive_disk {
    char dev[64];               /* /dev/sdc */
    char name[48];              /* the model */
};

struct drives {
    struct drive_disk disk[DRIVES_MAX_DISKS];
    struct drive_vol vol[DRIVES_MAX_VOLS];
    int ndisks, nvols;
};

/* The udisksctl to run, NULL when switched off. */
const char *drives_udisksctl(void);
/* `json` is `lsblk -J -b -o DRIVES_COLUMNS`, `fstab` the text of /etc/fstab (NULL = none). False when the text is not that. */
#define DRIVES_COLUMNS "NAME,PATH,TYPE,FSTYPE,LABEL,UUID,PARTUUID,PARTLABEL,MOUNTPOINTS,RM,HOTPLUG,TRAN,SIZE,MODEL"
bool drives_parse(const char *json, const char *fstab, struct drives *out);
/* Asks the system (runs lsblk); an empty list when it cannot. */
void drives_read(struct drives *out);
/* The volume mounted at `path`, or -1. */
int drives_at(const struct drives *d, const char *path);
/* Mounts one volume (blocks). `msg`: the mount point, or why not. */
bool drives_mount(const struct drive_vol *v, char *msg, size_t n);
/* Unmounts every volume of the disk, then powers it off (blocks, as long as the last data takes to be written). `msg`: why not. */
bool drives_eject(const struct drives *d, int disk, char *msg, size_t n);

#endif
