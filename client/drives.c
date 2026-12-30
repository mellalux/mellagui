#include "drives.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "btctl.h"
#include "json.h"
#include "../src/lang.h"

#define OUT_MAX   (256 * 1024)
#define LSBLK_MS  5000
#define MOUNT_MS  60000
#define FLUSH_MS  600000            /* a slow stick writes what was copied to it for minutes */

static const char *program(const char *var, const char *def)
{
    const char *p = getenv(var);
    if (p && !strcmp(p, "none"))
        return NULL;
    return p && *p ? p : def;
}

const char *drives_udisksctl(void)
{
    return program("MELLAGUI_UDISKSCTL", "udisksctl");
}

/* A name for a menu line or a notification: no line breaks, tabs or other control characters. */
static void clean(char *dst, size_t n, const char *src)
{
    size_t o = 0;
    for (; *src && o + 1 < n; src++)
        dst[o++] = (unsigned char)*src < 32 || *src == 127 ? ' ' : *src;
    while (o && dst[o - 1] == ' ')
        o--;
    dst[o] = 0;
}

/* Does a line of fstab name this block device? */
static bool in_fstab(const char *fstab, const struct json *dev)
{
    static const struct { const char *column, *tag, *dir; } by[] = {
        { "path", "", "" },
        { "uuid", "UUID=", "/dev/disk/by-uuid/" },
        { "label", "LABEL=", "/dev/disk/by-label/" },
        { "partuuid", "PARTUUID=", "/dev/disk/by-partuuid/" },
        { "partlabel", "PARTLABEL=", "/dev/disk/by-partlabel/" },
    };
    for (const char *line = fstab; line && *line; line = strchr(line, '\n'), line = line ? line + 1 : NULL) {
        char spec[256];
        if (sscanf(line, " %255s", spec) != 1 || spec[0] == '#')
            continue;
        for (size_t i = 0; i < sizeof(by) / sizeof(by[0]); i++) {
            const char *value = json_str(dev, by[i].column, "");
            size_t t = strlen(by[i].tag), d = strlen(by[i].dir);
            if (!*value)
                continue;
            if ((!strncmp(spec, by[i].tag, t) && !strcmp(spec + t, value)) || (d && !strncmp(spec, by[i].dir, d) && !strcmp(spec + d, value)))
                return true;
        }
    }
    return false;
}

/* The first place the device is mounted at, "" when nowhere. */
static const char *mounted_at(const struct json *dev)
{
    const struct json *m = json_get(dev, "mountpoints");
    for (const struct json *c = m ? m->child : NULL; c; c = c->next)
        if (c->type == JSON_STR && c->str && *c->str)
            return c->str;
    return "";
}

/* Is something of this device (or of what is on it) part of the system? */
static bool system_uses(const struct json *dev, const char *fstab)
{
    const struct json *m = json_get(dev, "mountpoints");
    for (const struct json *c = m ? m->child : NULL; c; c = c->next)
        if (c->type == JSON_STR && c->str && *c->str && strncmp(c->str, "/media/", 7) && strncmp(c->str, "/run/media/", 11))
            return true;                                                    /* ("[SWAP]" too) */
    if (in_fstab(fstab, dev))
        return true;
    const struct json *kids = json_get(dev, "children");
    for (const struct json *c = kids ? kids->child : NULL; c; c = c->next)
        if (system_uses(c, fstab))
            return true;
    return false;
}

static void add_volumes(struct drives *out, const struct json *dev, int disk, const char *model)
{
    static const char *const fs[] = { "vfat", "exfat", "ntfs", "ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "iso9660", "udf", "hfs", "hfsplus" };
    const char *type = json_str(dev, "fstype", ""), *path = json_str(dev, "path", "");
    bool locked = !strcmp(type, "crypto_LUKS"), known = locked;
    for (size_t i = 0; i < sizeof(fs) / sizeof(fs[0]); i++)
        known = known || !strcmp(type, fs[i]);
    if (known && !strncmp(path, "/dev/", 5) && out->nvols < DRIVES_MAX_VOLS) {
        struct drive_vol *v = &out->vol[out->nvols++];
        memset(v, 0, sizeof(*v));
        v->disk = disk;
        v->locked = locked;
        v->size = (long long)json_num(dev, "size", 0);
        snprintf(v->dev, sizeof(v->dev), "%s", path);
        snprintf(v->id, sizeof(v->id), "%.63s %.60s", path, json_str(dev, "uuid", ""));
        const char *label = json_str(dev, "label", "");
        clean(v->label, sizeof(v->label), *label ? label : model);
        clean(v->mount, sizeof(v->mount), mounted_at(dev));
        return;                                                             /* (an open LUKS volume's inside is not handled) */
    }
    const struct json *kids = json_get(dev, "children");
    for (const struct json *c = kids ? kids->child : NULL; c; c = c->next)
        add_volumes(out, c, disk, model);
}

bool drives_parse(const char *text, const char *fstab, struct drives *out)
{
    memset(out, 0, sizeof(*out));
    struct json *j = json_parse(text);
    const struct json *list = json_get(j, "blockdevices");
    if (!list) {
        json_free(j);
        return false;
    }
    for (const struct json *d = list->child; d && out->ndisks < DRIVES_MAX_DISKS; d = d->next) {
        const char *tran = json_str(d, "tran", ""), *path = json_str(d, "path", "");
        bool pluggable = !strcmp(tran, "usb") || !strcmp(tran, "mmc") || json_bool(d, "rm", false) || json_bool(d, "hotplug", false);
        if (strcmp(json_str(d, "type", ""), "disk") || !pluggable || strncmp(path, "/dev/", 5) || system_uses(d, fstab))
            continue;
        struct drive_disk *k = &out->disk[out->ndisks];
        snprintf(k->dev, sizeof(k->dev), "%s", path);
        clean(k->name, sizeof(k->name), json_str(d, "model", ""));
        if (!k->name[0])
            snprintf(k->name, sizeof(k->name), tr("USB drive"));
        int before = out->nvols;
        add_volumes(out, d, out->ndisks, k->name);
        if (out->nvols > before)
            out->ndisks++;                                                  /* (a card reader with no card in it is nothing) */
    }
    json_free(j);
    return true;
}

void drives_read(struct drives *out)
{
    memset(out, 0, sizeof(*out));
    const char *lsblk = program("MELLAGUI_LSBLK", "lsblk");
    if (!lsblk || !drives_udisksctl())
        return;
    char *text = malloc(OUT_MAX), *fstab = calloc(1, OUT_MAX);
    char *argv[] = { (char *)lsblk, "-J", "-b", "-o", DRIVES_COLUMNS, NULL };
    if (text && fstab && bt_run_cmd(argv, text, OUT_MAX, LSBLK_MS) == 0) {
        const char *file = getenv("MELLAGUI_FSTAB");
        FILE *f = fopen(file && *file ? file : "/etc/fstab", "r");
        if (f) {
            size_t got = fread(fstab, 1, OUT_MAX - 1, f);
            fstab[got] = 0;
            fclose(f);
        }
        drives_parse(text, fstab, out);
    }
    free(text);
    free(fstab);
}

int drives_at(const struct drives *d, const char *path)
{
    for (int i = 0; i < d->nvols; i++)
        if (d->vol[i].mount[0] && !strcmp(d->vol[i].mount, path))
            return i;
    return -1;
}

/* `udisksctl VERB -b DEV`; on failure `msg` is the last thing it said. */
static bool udisks(const char *verb, const char *dev, int ms, char *msg, size_t n)
{
    const char *prog = drives_udisksctl();
    char out[2048] = "";
    char *argv[] = { (char *)prog, (char *)verb, "-b", (char *)dev, "--no-user-interaction", NULL };
    int rc = prog ? bt_run_cmd(argv, out, sizeof(out), ms) : -1;
    size_t len = strlen(out);
    while (len && isspace((unsigned char)out[len - 1]))
        out[--len] = 0;
    const char *last = strrchr(out, '\n');
    clean(msg, n, last ? last + 1 : out);
    return rc == 0;
}

bool drives_mount(const struct drive_vol *v, char *msg, size_t n)
{
    char said[512];
    if (!udisks("mount", v->dev, MOUNT_MS, said, sizeof(said))) {
        snprintf(msg, n, "%s", said[0] ? said : tr("It could not be mounted"));
        return false;
    }
    const char *at = strstr(said, " at ");                                  /* "Mounted /dev/sdc1 at /media/me/STICK" */
    snprintf(msg, n, "%s", at ? at + 4 : "");
    size_t len = strlen(msg);
    if (len && msg[len - 1] == '.')
        msg[len - 1] = 0;
    return true;
}

bool drives_eject(const struct drives *d, int disk, char *msg, size_t n)
{
    if (disk < 0 || disk >= d->ndisks) {
        snprintf(msg, n, tr("The drive is not there any more"));
        return false;
    }
    for (int i = 0; i < d->nvols; i++)
        if (d->vol[i].disk == disk && d->vol[i].mount[0] && !udisks("unmount", d->vol[i].dev, FLUSH_MS, msg, n))
            return false;                                                   /* something still uses it: it stays powered */
    char said[512];
    udisks("power-off", d->disk[disk].dev, MOUNT_MS, said, sizeof(said));    /* (a card reader may refuse: everything is written and unmounted) */
    msg[0] = 0;
    return true;
}
